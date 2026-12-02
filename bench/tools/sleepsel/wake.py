"""Wake-latency statistics, event-phase classification and the engineering latency bound."""
from dataclasses import dataclass

import numpy as np
import pandas as pd

from .parse import EV_COLD, SEEED_HZ, align_to, pair_times, unwrap32

CAUSE_TIMER, CAUSE_CAPTURE, CAUSE_OTHER, CAUSE_ERROR = 1, 2, 4, 8


# The summary numbers of one set of measurements.
@dataclass
class Stats:
    n: int
    median: float
    p95: float
    max: float
    min: float
    range: float


# Stats of x, with NaNs left out. An empty set gives NaNs all round.
def stats(x):
    x = np.asarray(x, float)
    x = x[np.isfinite(x)]
    if len(x) == 0:
        return Stats(0, *(float("nan"),) * 5)
    return Stats(len(x), float(np.median(x)), float(np.percentile(x, 95)), float(x.max()), float(x.min()),
                 float(x.max() - x.min()))


# The sleep records with absolute times, plus the durations we use, in microseconds: entry, restore, how late
# the core woke, the whole timer service, and the time actually asleep.
def sleep_frame(dut):
    s = dut["sleep"].copy()
    hz = dut["hz"]
    s["t_dec_u"] = unwrap32(s["t_dec"])
    s["t_wfi"] = s["t_dec_u"] + s["d_wfi"]
    s["t_wake"] = s["t_dec_u"] + s["d_wake"]
    s["t_rest"] = s["t_wake"] + s["d_rest"]
    s["t_wakeat"] = s["t_dec_u"] + s["d_wakeat"]
    s["entry_us"] = s["d_wfi"] / hz * 1e6
    s["restore_us"] = s["d_rest"] / hz * 1e6
    s["timer_wake_us"] = (s["d_wake"] - s["d_wakeat"]) / hz * 1e6
    s["timer_service_us"] = (s["d_wake"] + s["d_rest"] - s["d_wakeat"]) / hz * 1e6
    s["slept_us"] = (s["d_wake"] - s["d_wfi"]) / hz * 1e6
    return s


def job_frame(dut):
    """Job records with release, start and end on the sleep frame's unwrapped count scale."""
    j = dut["job"].copy()
    if not len(j):
        for c in ("t_rel_u", "t_start_u", "t_end_u"):
            j[c] = []
        return j
    end = unwrap32((j["t_rel"].astype("int64") + j["d_end"]) % (1 << 32))
    ref = dut["sleep"]["t_dec"].iloc[0] if len(dut["sleep"]) else end.iloc[0]
    j["t_end_u"] = align_to(end, ref)
    j["t_rel_u"] = j["t_end_u"] - j["d_end"]
    j["t_start_u"] = j["t_rel_u"] + j["d_start"]
    return j


def sleep_before(s, t):
    """Index into s (sorted by t_wake) of the last sleep that woke before each time in t, or -1."""
    return np.searchsorted(s["t_wake"].to_numpy(), np.asarray(t), side="left") - 1


# Timer-woken sleeps, summarized per state.
def timer_wakes(dut):
    s = sleep_frame(dut)
    t = s[(s["cause"] & CAUSE_TIMER) != 0]
    return {st: {"core_resume_us": stats(g["timer_wake_us"]), "service_us": stats(g["timer_service_us"]),
                 "restore_us": stats(g["restore_us"]), "entry_us": stats(g["entry_us"])}
            for st, g in t.groupby("state")}


# The event records in microseconds from the edge, each one tagged with the part of the sleep it landed in.
def event_frame(dut, gap_us=50.0):
    hz = dut["hz"]
    e = dut["ev"].copy()
    s = sleep_frame(dut)
    e["t_edge_u"] = unwrap32(e["t_edge"])
    for col in ("d_isr", "d_ready", "d_start", "d_end"):
        e[col.replace("d_", "") + "_us"] = e[col] / hz * 1e6
    if len(s):
        e["t_edge_u"] = align_to(e["t_edge_u"], s["t_dec"].iloc[0])
    e["cold"] = (e["fl"] & EV_COLD) != 0
    phase, restored = [], []
    starts = s["t_dec_u"].to_numpy()
    order = np.argsort(starts)
    starts = starts[order]
    wfi = s["t_wfi"].to_numpy()[order]
    wake = s["t_wake"].to_numpy()[order]
    rest = s["t_rest"].to_numpy()[order]
    sst = s["state"].to_numpy()[order]
    gap = gap_us * 1e-6 * hz
    # pre-entry: arrived awake with nothing left to run but the idle path, so the sleep decision came
    # straight after its own job; inside a stay-awake decision it is simply awake.
    for t, d_end in zip(e["t_edge_u"].to_numpy(), e["d_end"].to_numpy()):
        k = np.searchsorted(starts, t, side="right") - 1
        p, r = "awake", float("nan")
        if k >= 0 and t < rest[k] and sst[k] < 4:
            p = "entry" if t < wfi[k] else ("sleep" if t < wake[k] else "restore")
            r = (rest[k] - t) / hz * 1e6
        elif k + 1 < len(starts) and starts[k + 1] - (t + d_end) <= gap and not (k >= 0 and t < rest[k]):
            p = "pre-entry"
        phase.append(p)
        restored.append(r)
    e["phase"] = phase
    e["restored_us"] = restored
    return e


# External wakes, summarized per state and phase.
def ext_wakes(dut):
    e = event_frame(dut)
    return {(st, ph): {"isr_us": stats(g["isr_us"]), "ready_us": stats(g["ready_us"]),
                       "start_us": stats(g["start_us"]), "end_us": stats(g["end_us"])}
            for (st, ph), g in e.groupby(["state", "phase"])}


def engineering_bound(delays_us, uncertainty_us, margin=0.25):
    """Largest measured eligible event-to-service delay plus timing uncertainty, times (1 + margin)."""
    d = np.asarray(delays_us, float)
    d = d[np.isfinite(d)]
    return float((d.max() + uncertainty_us) * (1.0 + margin)) if len(d) else float("nan")


def cross_check(dut, seeed, tol_us=50.0):
    """Pair each DUT event with the Seeeduino's EVENT edge of the same physical event by time, fitting the
    two clocks' ratio, then compare the DUT's edge-to-completion with the Seeeduino's edge-to-DONE
    converted to DUT time. Returns one row per paired event, DUT minus Seeeduino (us), and the
    Seeeduino clock's offset from the DUT's in ppm (attrs["ppm"])."""
    cols = ["i", "dut_end_us", "seeed_end_us", "diff_us"]
    cap = seeed["cap"]
    edges = np.sort(cap[cap["ch"] == 0]["t"].to_numpy()).astype(float) / SEEED_HZ
    dones = np.sort(cap[cap["ch"] == 1]["t"].to_numpy()).astype(float) / SEEED_HZ
    e = event_frame(dut)
    empty = pd.DataFrame([], columns=cols)
    empty.attrs["ppm"] = float("nan")
    if not len(e) or len(edges) < 3:
        return empty
    td = e["t_edge_u"].to_numpy().astype(float) / dut["hz"]
    order = np.argsort(td)
    ia, ib, slope, _ = pair_times(td[order], edges, tol_s=tol_us * 1e-6)
    if not len(ia):
        return empty

    # Pairs the DUT's events with the logger's edges moved by shift events, and gives both edge-to-completion
    # times for each pair.
    def rows_for(shift):
        rows = []
        for i, j in zip(order[ia], ib + shift):
            if not 0 <= j < len(edges):
                continue
            kd = int(np.searchsorted(dones, edges[j]))
            nxt = edges[j + 1] if j + 1 < len(edges) else np.inf
            if kd >= len(dones) or dones[kd] >= nxt:
                continue
            ext = (dones[kd] - edges[j]) / slope * 1e6
            rows.append((int(i), e["end_us"].iloc[i], ext, e["end_us"].iloc[i] - ext))
        return rows

    # How much the DUT minus logger differences scatter, as a median absolute deviation.
    def spread(rows):
        d = np.array([r[3] for r in rows])
        return float(np.median(np.abs(d - np.median(d)))) if len(d) >= 3 else np.inf

    # A perfectly regular train (a single-offset pilot) cannot be aligned by its timing at all. The same
    # physical event gives the same completion time on both sides, a neighbour does not: keep a pairing
    # moved by up to three events only when its differences spread less than half as much.
    rows0 = rows_for(0)
    base = spread(rows0)
    shift, best = 0, base
    for s in (-3, -2, -1, 1, 2, 3):
        r = rows_for(s)
        sp = spread(r)
        if len(r) >= 0.9 * len(rows0) and sp < 0.5 * base and sp < best:
            shift, best = s, sp
    rows = rows_for(shift) if shift else rows0
    out = pd.DataFrame(rows, columns=cols)
    out.attrs["ppm"] = (slope - 1.0) * 1e6
    out.attrs["shift"] = shift
    return out
