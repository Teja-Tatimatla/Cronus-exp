#!/usr/bin/env python3
"""Campaign runner for the deadline-aware sleep-selection project.

Drives the DUT (Cronus, app sleepsel, LPUART6 at 921600) and the Seeeduino logger
(ATmega328P, 1 000 000 baud through the board's USB-serial chip). Every run writes dut.txt,
seeed.txt and meta.json into its own folder. meta.json is written when the run starts, with
"finished": null, and completed at the end; a run that hangs or resets keeps its folder with
"aborted" set, so analyze.py failures can list it.
"""
import argparse
import bisect
import hashlib
import json
import threading
import time
from pathlib import Path

import serial

INA_CAL = 40960
INA_CFG = 0x01FF
SEEED_BAUD = 1_000_000
SEEED_LINE_MAX = 95        # the sketch keeps LINE_MAX - 1 characters and refuses longer lines
SEEED_BOUNDS = 64          # offsets the sketch keeps for bound mode
TRACE_AHEAD = 40           # trace entries kept waiting on the board, which holds 63
TRACE_FIRST_K = 20         # the sketch calibrates its clock on the first SYNC intervals
MIN_OFFSET_US = 100        # the SYNC or SLEEP interrupt's own work, any interrupt it waits for, the 16 us arming lead


class Seeed:
    """The logger. Every command is one line answered by OK, sent only after the previous OK: the sketch
    needs about 130 us per line, so lines sent back to back at 1 Mbaud would overrun its input ring."""

    # Opens the port, starts the reader thread and waits for the sketch to say it is ready.
    def __init__(self, port):
        self.s = serial.Serial(port, SEEED_BAUD, timeout=0.05)
        self.f = None
        self.lock = threading.Lock()
        self.ok = threading.Event()
        self.ready = threading.Event()
        self.alive = True
        self.replies = []
        self.cur = None
        self.q_count = 0
        self.restarts = 0
        threading.Thread(target=self._rx, daemon=True).start()
        # Opening the port resets an ATmega328P board (DTR); the bootloader waits about a second, then
        # the sketch prints R,ready. A board that did not reset answers `time` instead.
        if not self.ready.wait(4.0):
            try:
                self.cmd("time", timeout=1.0)
            except TimeoutError:
                raise SystemExit(f"no answer from the Seeeduino on {port}: check the port, the board's "
                                 "3V3 switch and that seeeduino_logger.ino is flashed")
            self.ready.set()

    # The reader thread. Every line goes into the run's log file, an OK wakes up the command waiting for it, Q
    # lines are counted (they are SYNC pulses), an R,ready in the middle of a session counts as a restart, and
    # the logger's replies are kept and printed.
    def _rx(self):
        buf = b""
        while self.alive:
            # Whatever has arrived, at least one byte: read(4096) would hold each OK until 4096 bytes
            # or the timeout, and lockstep commands would crawl at one per timeout.
            data = self.s.read(max(1, self.s.in_waiting))
            if not data:
                continue
            buf += data
            *lines, buf = buf.split(b"\n")
            for raw in lines:
                t = raw.decode(errors="replace").strip()
                with self.lock:
                    if self.f:
                        self.f.write(t + "\n")
                if t == "OK":
                    self.ok.set()
                elif t.startswith("Q,"):
                    self.q_count += 1
                elif t == "R,ready":
                    if self.ready.is_set():
                        # a restart in the middle of the session: its clock, logging and trace start again
                        self.restarts += 1
                        print("seeed: the board restarted (R,ready)")
                    self.ready.set()
                elif t[:2] in ("A,", "S,", "F,", "B,", "E,", "N,"):
                    self.replies.append(t)
                    cur = self.cur
                    if cur is not None:
                        cur.append(t)
                    print("seeed:", t)

    # From now on everything the logger prints goes into this file. None stops the logging.
    def log_to(self, path):
        with self.lock:
            if self.f:
                self.f.close()
            self.f = open(path, "w") if path else None

    def cmd(self, line, timeout=3.0, retries=2):
        """Send one line and wait for its OK; return the reply lines. A line the board received damaged
        (E,rx_lost) is sent again; any other E line raises."""
        if len(line) > SEEED_LINE_MAX:
            raise ValueError(f"seeeduino line of {len(line)} characters; the sketch keeps {SEEED_LINE_MAX}")
        for attempt in range(retries + 1):
            if line.startswith(("trace", "zero", "clear")):
                self.q_count = 0
            self.cur = []
            self.ok.clear()
            self.s.write((line + "\n").encode())
            if not self.ok.wait(timeout):
                # The newline may have arrived damaged: the board then still holds the line open. A bare
                # newline closes it; a damaged line answers E,rx_lost and OK and is sent again. No answer
                # at all means the board never had the line, or ran it and its OK was lost: stop.
                self.cur = []
                self.s.write(b"\n")
                if not self.ok.wait(1.0):
                    self.cur = None
                    raise TimeoutError(f"seeeduino: no OK for {line!r}")
            got, self.cur = self.cur, None
            if "E,rx_lost" in got and attempt < retries:
                continue
            errs = [r for r in got if r.startswith("E,")]
            if errs:
                raise RuntimeError(f"seeeduino refused {line!r}: {errs[0]}")
            return got

    def bound(self, offsets):
        """bound, then bound+ lines, each within the line limit; checks the running count of offsets."""
        if not 0 < len(offsets) <= SEEED_BOUNDS:
            raise ValueError(f"{len(offsets)} offsets; the sketch keeps 1 to {SEEED_BOUNDS}")
        bad = [o for o in offsets if not MIN_OFFSET_US <= o <= 65535]
        if bad:
            raise ValueError(f"offsets {bad[:4]} outside {MIN_OFFSET_US}..65535 us")
        lines, cur, n = [], "bound", 0
        for o in offsets:
            tok = f" {o}"
            if len(cur) + len(tok) > SEEED_LINE_MAX:
                lines.append((cur, n))
                cur = "bound+"
            cur += tok
            n += 1
        lines.append((cur, n))
        for text, want in lines:
            got = self.cmd(text)
            if f"B,{want}" not in got:
                raise RuntimeError(f"seeeduino answered {got} to {text[:20]}..., expected B,{want}")


# The DUT's console. One command at a time, and every command ends with an OK.
class Dut:
    def __init__(self, port, baud):
        self.s = serial.Serial(port, baud, timeout=0.05)
        self.pending = b""
        self.wlock = threading.Lock()

    # The complete lines that have arrived so far. A half-received line waits for the next call.
    def _lines(self):
        data = self.s.read(65536)
        if data:
            self.pending += data
        *lines, self.pending = self.pending.split(b"\n")
        return [l.decode(errors="replace").rstrip("\r") for l in lines]

    # Sends one command line, after throwing away anything still unread.
    def send(self, line):
        self.s.reset_input_buffer()
        self.pending = b""
        with self.wlock:
            self.s.write((line + "\n").encode())

    def background(self, hz):
        """Stream newlines at hz: each byte is one LPUART6 receive interrupt on the DUT, and the
        command task discards empty lines, so this is interrupt load with no other effect."""
        stop = threading.Event()

        def run():
            period = 1.0 / hz
            nxt = time.perf_counter()
            while not stop.is_set():
                nxt += period
                with self.wlock:
                    self.s.write(b"\n")
                time.sleep(max(0.0, nxt - time.perf_counter()))

        threading.Thread(target=run, daemon=True).start()
        return stop

    # Collects lines until the OK that ends a command. tick runs between reads so a long run can keep the
    # logger fed, and sink gets a copy of every line.
    def wait_ok(self, timeout, tick=None, sink=None):
        out, end = [], time.time() + timeout
        while time.time() < end:
            for l in self._lines():
                if sink:
                    sink.write(l + "\n")
                if l == "OK":
                    return out
                out.append(l)
            if tick:
                tick()
        raise TimeoutError("dut: no OK")

    # Sends a command and waits for its OK. An ERR line means the board refused it, so we stop right there.
    def cmd(self, line, timeout=10.0):
        self.send(line)
        out = self.wait_ok(timeout)
        for l in out:
            if l.startswith("ERR"):
                raise RuntimeError(f"dut rejected {line!r}: {l}")
        return out


# The whole bench: the DUT, the logger and the folder the runs go into.
class Bench:
    # With a frozen task spec, its task commands go out before every run, so every run uses the same tasks.
    def __init__(self, a):
        self.dut = Dut(a.dut, a.baud)
        self.seeed = Seeed(a.seeed)
        self.root = Path(a.data)
        self.root.mkdir(parents=True, exist_ok=True)
        self.ina_addr = a.ina_addr
        self.task_cmds = []
        if a.spec:
            spec = json.loads(Path(a.spec).read_text())
            self.task_cmds = [f"task {t['slot']} {t['period_ms']} {t['iters']} {t['seed']}" for t in spec["dut_tasks"]]

    # A fresh run folder named after the time it started.
    def folder(self, name):
        d = self.root / f"{time.strftime('%Y%m%d-%H%M%S')}_{name}"
        d.mkdir(parents=True)
        return d

    # Sets up the INA219 through the logger, with the calibration and configuration we always use.
    def ina(self):
        self.seeed.cmd(f"ina {self.ina_addr} {INA_CAL} {INA_CFG}")

    # One run from start to finish. meta.json is written first, so even a run that hangs leaves a record. Then
    # the logger is cleared, zeroed and starts logging, the DUT gets its setup commands and the run command,
    # and once the DUT says OK we stop the logger, collect the DUT's dump and complete meta.json. If anything
    # goes wrong the run is marked aborted and its folder stays.
    def run(self, name, dut_cmds, run_cmd, run_timeout, meta, seeed_cmds=(), tick=None, seeed_after=(), bg_hz=0,
            seeed_stop_s=None):
        d = self.folder(name)
        dut_cmds = self.task_cmds + list(dut_cmds)
        restarts = self.seeed.restarts
        meta.update(name=name, dut_cmds=list(dut_cmds), run_cmd=run_cmd, bg_hz=bg_hz,
                    seeed_cmds=[c if isinstance(c, str) else "bound " + " ".join(map(str, c))
                                for c in list(seeed_cmds) + list(seeed_after)],
                    started=time.strftime("%Y-%m-%d %H:%M:%S"), finished=None)
        (d / "meta.json").write_text(json.dumps(meta, indent=2))
        log = open(d / "dut.txt", "w", buffering=1)
        bg = None
        try:
            self.seeed.log_to(d / "seeed.txt")
            self.seeed.cmd("clear")
            self.seeed.cmd("zero")
            for c in seeed_cmds:
                self.seeed.cmd(c)
            self.seeed.cmd("log 1")
            time.sleep(0.5)
            for c in dut_cmds:
                for l in self.dut.cmd(c):
                    log.write(l + "\n")
            self.dut.send(run_cmd)
            sent = time.time()
            bg = self.dut.background(bg_hz) if bg_hz else None
            if seeed_after:
                time.sleep(0.15)
                for c in seeed_after:
                    if isinstance(c, (list, tuple)):
                        self.seeed.bound(list(c))
                    else:
                        self.seeed.cmd(c)
            stopped = [seeed_stop_s is None]

            # Runs while we wait for the DUT: give up if the logger restarted, stop its events on time and
            # feed it more of the trace.
            def tick_all():
                if self.seeed.restarts != restarts:
                    raise RuntimeError("the Seeeduino restarted during the run (R,ready): its clock, logging and "
                                       "trace started again from zero")
                if not stopped[0] and time.time() - sent >= seeed_stop_s:
                    self.seeed.cmd("stop")
                    stopped[0] = True
                if tick and not stopped[0]:
                    tick()

            self.dut.wait_ok(run_timeout, tick=tick_all, sink=log)
            if bg:
                bg.set()
            time.sleep(0.3)
            tick_all()
            self.seeed.cmd("stat")
            self.seeed.cmd("log 0")
            self.dut.send(f"dump {name}")
            self.dut.wait_ok(600, sink=log)
        except (TimeoutError, RuntimeError, ValueError, serial.SerialException) as e:
            meta["aborted"] = f"{type(e).__name__}: {e}"
            (d / "meta.json").write_text(json.dumps(meta, indent=2))
            print(f"run aborted, folder kept: {d}\n  {meta['aborted']}\n  power-cycle the DUT, then repeat the run")
            raise SystemExit(2)
        finally:
            if bg:
                bg.set()
            log.close()
            try:
                self.seeed.cmd("stop")
                self.seeed.cmd("log 0")
            except (TimeoutError, serial.SerialException):
                pass
            self.seeed.log_to(None)
        meta.update(seeed_replies=self.seeed.replies[-4:], finished=time.strftime("%Y-%m-%d %H:%M:%S"))
        (d / "meta.json").write_text(json.dumps(meta, indent=2))
        print("saved", d)
        return d


# Turns a model file into the DUT's model commands, one per state, plus the wake budget if the file has one.
def load_model(path):
    m = json.loads(Path(path).read_text())
    cmds = [f"model {s} {v['usable']} {v['min_h_us']} {v['adv_us']} {v['lat_us']} {v['a_nj']} {v['p_uw']}"
            for s, v in sorted(m["states"].items())]
    return cmds, m.get("budget_us")


# The command line. Each step picks its folder name, the DUT and logger commands and the metadata, then hands
# them to Bench.run.
def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--dut", required=True)
    ap.add_argument("--seeed", required=True)
    ap.add_argument("--baud", type=int, default=921600)
    ap.add_argument("--data", default="data")
    ap.add_argument("--ina-addr", type=lambda x: int(x, 0), default=0x45,
                    help="meter address; the DFRobot SEN0291 answers at 0x45 with both A0 and A1 switches at 1")
    ap.add_argument("--spec", help="frozen task spec; its task commands are sent before every run")
    sub = ap.add_subparsers(dest="step", required=True)
    sub.add_parser("setup")
    sub.add_parser("stateregs", help="snapshot each state's clock, PLL, voltage and GPC registers at its WFI point")
    p = sub.add_parser("tasks")
    p.add_argument("spec")
    p = sub.add_parser("cycle")
    p.add_argument("state")
    p.add_argument("h_us", type=int)
    p.add_argument("w_ms", type=int)
    p.add_argument("--model")
    p = sub.add_parser("power")
    p.add_argument("state")
    p.add_argument("--windows", type=int, default=3)
    p.add_argument("--w-ms", type=int, default=35000)
    p.add_argument("--model")
    p = sub.add_parser("sweep")
    p.add_argument("state")
    p.add_argument("h_us", nargs="+", type=int)
    p.add_argument("--w-ms", type=int, default=35000)
    p.add_argument("--model")
    p.add_argument("--validate", action="store_true", help="label the windows as model checks; the fit leaves them out")
    p = sub.add_parser("tktest")
    p.add_argument("state", type=int)
    p.add_argument("--period-ms", type=int, default=7)
    p.add_argument("--seconds", type=int, default=30)
    p.add_argument("--events", type=int, default=150)
    p = sub.add_parser("wtimer")
    p.add_argument("state", type=int)
    p.add_argument("--n", type=int, default=300, help="299 wakes let the largest cover 99 %% of wakes at 95 %% confidence")
    p.add_argument("--bg-hz", type=float, default=0)
    p.add_argument("--model", help="model file whose advance is applied; measures residual lateness")
    p = sub.add_parser("wext")
    p.add_argument("state", type=int)
    p.add_argument("--n", type=int, default=300, help="299 wakes let the largest cover 99 %% of wakes at 95 %% confidence")
    p.add_argument("--min-us", type=int, default=5000)
    p.add_argument("--max-us", type=int, default=25000)
    p.add_argument("--set", dest="tset", choices=["X", "B"], default="X")
    p.add_argument("--bg-hz", type=float, default=0)
    p.add_argument("--tag", default="")
    p = sub.add_parser("wbound")
    p.add_argument("state", type=int)
    p.add_argument("--period-ms", type=int, default=5)
    p.add_argument("--offsets-us", type=int, nargs="+", required=True)
    p.add_argument("--seconds", type=int, default=12)
    p.add_argument("--gap-us", type=int, default=0)
    p.add_argument("--set", dest="tset", choices=["X", "B"], default="X")
    p.add_argument("--bg-hz", type=float, default=0)
    p.add_argument("--tag", default="")
    p = sub.add_parser("trial")
    p.add_argument("set", choices=["A", "B"])
    p.add_argument("policy", choices=["light", "energy", "deadline"])
    p.add_argument("--model", required=True)
    p.add_argument("--trace")
    p.add_argument("--seconds", type=int, default=125)
    p.add_argument("--index", type=int, default=1)
    p.add_argument("--pilot", action="store_true", help="label the run as a pilot; analyze.py trials skips it")
    p = sub.add_parser("btrial", help="set B boundary trial: replays the boundary trace from analyze.py btrace")
    p.add_argument("policy", choices=["light", "energy", "deadline"])
    p.add_argument("--model", required=True)
    p.add_argument("--trace", help="frozen/btrace_B.json; required unless --pilot")
    p.add_argument("--seconds", type=int, default=60)
    p.add_argument("--index", type=int, default=1)
    p.add_argument("--pilot", action="store_true", help="no external events; records this policy's entry and wake "
                                                         "times for analyze.py btrace (kind bpilot)")
    a = ap.parse_args()
    if a.step == "btrial" and not a.pilot and not a.trace:
        ap.error("btrial needs --trace frozen/btrace_B.json (or --pilot)")
    if a.step == "trial" and a.set == "B" and not a.trace:
        ap.error("set B trials need --trace frozen/trace_B.json")
    b = Bench(a)

    if a.step == "setup":
        # setup records what the board is running: the build and register info, the busy-loop calibration, the
        # marker timing and the critical sections, plus an I2C scan from the logger.
        d = b.folder("setup")
        lines = []
        for c in ("info", "cal", "marker", "crit"):
            lines += b.dut.cmd(c, timeout=20.0)
        (d / "info.txt").write_text("\n".join(lines) + "\n")
        b.seeed.log_to(d / "seeed.txt")
        b.seeed.cmd("scan")
        b.ina()
        b.seeed.log_to(None)
        print("saved", d)
        return

    if a.step == "stateregs":
        # stateregs arms one register snapshot per state, then runs a short cycle in each state so the
        # snapshot is taken at its WFI.
        d = b.folder("stateregs")
        lines = b.dut.cmd("set N") + b.dut.cmd("snap")
        for st in range(4):
            try:
                lines += b.dut.cmd(f"cycle {st} 1000 200", timeout=10.0)
            except RuntimeError as e:
                lines.append(f"skipped state {st}: {e}")
        lines += b.dut.cmd("regs")
        (d / "regs.txt").write_text("\n".join(lines) + "\n")
        (d / "meta.json").write_text(json.dumps({"kind": "stateregs"}, indent=2))
        print("saved", d)
        return

    # Every step below sends the wake model to the DUT first.
    model_cmds, budget = load_model(a.model) if getattr(a, "model", None) else ([], None)
    base = model_cmds + ([f"budget {budget}"] if budget is not None else [])
    if not model_cmds and a.step in ("cycle", "power", "sweep"):
        # No model given: say so explicitly, so no advance left in DUT RAM by an earlier run applies.
        base = [f"model {s} 1 0 0 0 0 0" for s in range(4)]
    elif not model_cmds and isinstance(getattr(a, "state", None), int):
        base = [f"model {a.state} 1 0 0 0 0 0"]

    if a.step == "tasks":
        # tasks just sends the task commands and prints what the DUT says back.
        spec = json.loads(Path(a.spec).read_text())
        for t in spec["dut_tasks"]:
            print(b.dut.cmd(f"task {t['slot']} {t['period_ms']} {t['iters']} {t['seed']}"))
    elif a.step in ("cycle", "power", "sweep"):
        # Energy windows. cycle is a single window, power repeats a long one and sweep goes through a list of
        # cycle lengths.
        b.ina()
        if a.step == "cycle":
            jobs = [(a.state, a.h_us, a.w_ms)]
        elif a.step == "power":
            h = 0 if a.state in ("run", "spin") else 1_000_000
            jobs = [(a.state, h, a.w_ms)] * a.windows
        else:
            jobs = [(a.state, h, a.w_ms) for h in a.h_us]
        kind = "validate" if getattr(a, "validate", False) else a.step
        for i, (st, h, w) in enumerate(jobs):
            b.run(f"{kind}_{st}_{h}us_{i}", base + ["set N", "policy forced 0"], f"cycle {st} {h} {w}",
                  w / 1000 + 30, {"kind": kind, "state": st, "h_us": h, "w_ms": w, "model": a.model,
                                  "model_cmds": [c for c in base if c.startswith("model")]})
    elif a.step == "wtimer":
        # Timer wakes in one forced state, optionally with the advance applied or with background serial load.
        b.ina()
        bg = f"_bg{int(a.bg_hz)}" if a.bg_hz else ""
        adv = "_adv" if a.model else ""
        b.run(f"wtimer_s{a.state}{adv}{bg}", base + ["set N", f"policy forced {a.state}"], f"wtimer {a.n}", a.n * 0.05 + 30,
              {"kind": "wtimer", "state": a.state, "n": a.n, "condition": "bg" if a.bg_hz else "quiet",
               "advance": bool(a.model), "model": a.model}, bg_hz=a.bg_hz)
    elif a.step == "tktest":
        # The software-timer check, with random external events going on at the same time.
        b.ina()
        gap = int(a.seconds * 1e6 / max(a.events, 1))
        b.run(f"tktest_s{a.state}", base + ["set X", f"policy forced {a.state}", "evto 0"],
              f"tktest {a.period_ms} {a.seconds * 1000}", a.seconds + 30,
              {"kind": "tktest", "state": a.state, "period_ms": a.period_ms, "seconds": a.seconds},
              seeed_after=[f"rand {min(a.events, 255)} {gap // 2} {gap * 3 // 2} 4242"],
              seeed_stop_s=a.seconds - 0.2)
    elif a.step in ("wext", "wbound"):
        # External wakes. wext fires events at random gaps and wbound aims them at fixed offsets after each
        # wake.
        b.ina()
        cond = a.tag if a.tag in ("cold", "warm") else ("bg" if a.bg_hz else ("tasks" if a.tset == "B" else "quiet"))
        suffix = (f"_{a.tset}" if a.tset != "X" else "") + (f"_bg{int(a.bg_hz)}" if a.bg_hz else "") + (f"_{a.tag}" if a.tag else "")
        if a.step == "wext":
            ms = int(a.n * a.max_us / 1000) + 1000
            b.run(f"wext_s{a.state}{suffix}", base + [f"set {a.tset}", f"policy forced {a.state}", "evto 0"],
                  f"trial {ms}", ms / 1000 + 30,
                  {"kind": "wext", "state": a.state, "n": a.n, "set": a.tset, "condition": cond, "tag": a.tag},
                  seeed_after=[f"rand {a.n} {a.min_us} {a.max_us} 12345"], bg_hz=a.bg_hz)
        else:
            b.run(f"wbound_s{a.state}{suffix}", base + [f"set {a.tset}", f"policy forced {a.state}", f"evto {a.period_ms}"],
                  f"trial {a.seconds * 1000}", a.seconds + 30,
                  {"kind": "wbound", "state": a.state, "offsets_us": a.offsets_us, "period_ms": a.period_ms,
                   "set": a.tset, "condition": cond, "tag": a.tag, "gap_us": a.gap_us,
                   "offsets_unit": "Seeeduino us"},
                  seeed_cmds=[f"gap {a.gap_us}"], seeed_after=[list(a.offsets_us)], bg_hz=a.bg_hz,
                  seeed_stop_s=a.seconds - 0.2)
    elif a.step in ("trial", "btrial"):
        # Policy trials. For set B the logger replays a prerecorded event trace: the first entries go over
        # before the run, and tick keeps it topped up as the SYNC pulses go by.
        b.ina()
        tset = getattr(a, "set", "B")
        dut_cmds = base + [f"set {tset}", f"policy {a.policy}", "evto 0"]
        seeed_cmds, tick = [], None
        if a.pilot:
            kind = "bpilot" if a.step == "btrial" else "pilot"
        else:
            kind = a.step
        meta = {"kind": kind, "set": tset, "policy": a.policy, "seconds": a.seconds, "model": a.model}
        if a.trace and not (a.step == "btrial" and a.pilot):
            tr = json.loads(Path(a.trace).read_text())
            pairs = sorted((int(k), int(o)) for k, o in tr["pairs"])
            if not 0 < int(tr.get("p0_us", 20000)) <= 65535:
                raise SystemExit(f"{a.trace}: p0_us {tr.get('p0_us')} does not fit the sketch's 16-bit trace period (1..65535 us)")
            bad = [(k, o) for k, o in pairs if k < TRACE_FIRST_K or not MIN_OFFSET_US <= o <= 65535]
            if bad:
                raise SystemExit(f"{a.trace}: {len(bad)} entries the sketch cannot place, first {bad[0]}; "
                                 f"k must be at least {TRACE_FIRST_K} and offsets {MIN_OFFSET_US}..65535 us. "
                                 "Regenerate the trace with the current tools.")
            raw = Path(a.trace).read_bytes()
            meta["trace"] = str(Path(a.trace).resolve())
            meta["trace_sha256"] = hashlib.sha256(raw).hexdigest()
            meta["trace_data"] = tr   # the analysis replays this copy, not a file that may change later
            meta["trace_events"] = len(pairs)
            first = min(TRACE_AHEAD, len(pairs))
            seeed_cmds = [f"trace {int(tr.get('p0_us', 20000))}"] + [f"e {k} {o}" for k, o in pairs[:first]]
            ks = [k for k, _ in pairs]
            state = {"i": first}

            # Feeds the trace to the logger a few entries at a time while the run goes on.
            def tick():
                # The board numbers SYNC pulses from 0 after `trace`; its Q lines count them here. Entries for
                # SYNC pulses already seen have been used, so keep TRACE_AHEAD of the rest on the board.
                seen = bisect.bisect_right(ks, b.seeed.q_count - 1)
                sent = 0
                while state["i"] < len(pairs) and state["i"] - seen < TRACE_AHEAD and sent < 8:
                    k, o = pairs[state["i"]]
                    b.seeed.cmd(f"e {k} {o}")
                    state["i"] += 1
                    sent += 1
        b.run(f"{kind}_{tset}_{a.policy}_{a.index}", dut_cmds, f"trial {a.seconds * 1000}", a.seconds + 60, meta,
              seeed_cmds=seeed_cmds, tick=tick, seeed_stop_s=a.seconds - 0.2)

if __name__ == "__main__":
    main()
