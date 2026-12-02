#!/usr/bin/env python3
"""Turn run folders into the report's tables, figures and the DUT model file."""
import argparse
import json
import sys
from pathlib import Path

import numpy as np

from sleepsel import energy, parse, plots, power as pw, trials, wake
from sleepsel.parse import SEEED_HZ


def runs(root, *kinds, aborted=False):
    """Finished runs of the given kinds; with aborted=True, only the runs that hung or reset."""
    out = []
    for m in sorted(Path(root).glob("*/meta.json")):
        meta = json.loads(m.read_text())
        if meta.get("kind") not in kinds:
            continue
        done = bool(meta.get("finished")) and not meta.get("aborted")
        if done != aborted:
            out.append((m.parent, meta))
    return out


# Glues a list of arrays into one float array, and hands back an empty one when there is nothing to glue.
def cat(parts):
    parts = [np.asarray(p, float) for p in parts]
    return np.concatenate(parts) if parts else np.array([])


# Turns a list of dicts into a Markdown table, with floats printed to three decimals.
def table(rows, cols):
    head = "| " + " | ".join(cols) + " |\n| " + " | ".join("---" for _ in cols) + " |\n"
    fmt = lambda v: f"{v:.3f}" if isinstance(v, float) else str(v)
    return head + "".join("| " + " | ".join(fmt(r.get(c, "")) for c in cols) + " |\n" for r in rows)


# analyze.py wake builds the wake table. For each state it pulls together the timer-wake runs, with and
# without the advance, and the external-event runs, then works out the latency bound, the advance and the
# shortest sleep worth taking. It writes wake_table.md, wake_summary.json (which the model step reads) and the
# two wake figures.
def cmd_wake(a):
    out = Path(a.out)
    out.mkdir(parents=True, exist_ok=True)
    summary, rows, crows, xrows, prow, warn = {}, [], [], [], [], []
    ready_by_state, timer_by_state = {}, {}
    for st in range(4):
        twm = [(parse.read_dut(d / "dut.txt"), m) for d, m in runs(a.root, "wtimer") if m["state"] == st]
        plain = [(x, m) for x, m in twm if not m.get("advance")]
        advd = [(x, m) for x, m in twm if m.get("advance")]
        ex = [(parse.read_dut(d / "dut.txt"), d, m) for d, m in runs(a.root, "wext", "wbound") if m["state"] == st]
        hung = [m for _, m in runs(a.root, "wtimer", "wext", "wbound", aborted=True) if m.get("state") == st]
        if not (twm or ex):
            continue
        # Timer wakes without advance, every condition: the advance, minimum duration and timer statistics.
        sl = [wake.sleep_frame(x) for x, _ in plain]
        sl = [s[s["state"] == st] for s in sl]
        tsl = [s[(s["cause"] & wake.CAUSE_TIMER) != 0] for s in sl]
        svc = cat([s["timer_service_us"] for s in tsl])
        core = cat([s["timer_wake_us"] for s in tsl])
        entry = cat([s["entry_us"] for s in sl])
        rest = cat([s["restore_us"] for s in sl])
        task_ready = cat([x["job"].loc[x["job"]["task"] == 3, "d_start"] / x["hz"] * 1e6 for x, _ in plain])
        # Timer wakes with the advance applied: residual lateness of jobs whose wake came from a sleep in this state.
        res, adv_sleeps = [], 0
        for x, m in advd:
            s = wake.sleep_frame(x).sort_values("t_wake").reset_index(drop=True)
            j = wake.job_frame(x)
            j = j[j["task"] == 3]
            k = wake.sleep_before(s, j["t_rel_u"])
            kk = np.clip(k, 0, max(len(s) - 1, 0))
            ok = (k >= 0) & (s["state"].to_numpy()[kk] == st) & ((s["cause"].to_numpy()[kk] & wake.CAUSE_TIMER) != 0)
            res.append(j["d_start"].to_numpy()[ok] / x["hz"] * 1e6)
            n_in = int(((s["state"] == st) & ((s["cause"] & wake.CAUSE_TIMER) != 0)).sum())
            adv_sleeps += n_in
            if n_in < 0.9 * len(j):
                warn.append(f"{x['run']}: {n_in} timer-woken sleeps in {parse.STATE_NAMES[st]} for {len(j)} jobs. "
                            "The model marked the state unusable or too slow for these delays; rebuild it and rerun.")
        residual = cat(res)
        early = int((residual < 0).sum())
        # External wakes: from the edge to the ISR, to the task being ready and to the clocks being back, and
        # which part of the sleep each event landed in.
        evs = [wake.event_frame(x) for x, _, _ in ex]
        ev = cat([e["ready_us"] for e in evs])
        ev_isr = cat([e["isr_us"] for e in evs])
        ev_rest = cat([e["restored_us"] for e in evs])
        phases = {}
        for e in evs:
            for p, n in e["phase"].value_counts().items():
                phases[p] = phases.get(p, 0) + int(n)
        # Failures count errors, resets and hung runs, plus any wake we cannot explain in a quiet run
        # (background load makes extra wakes on purpose). Then we check that every event the logger fired
        # shows up on the DUT, either recorded or counted as lost.
        quiet = lambda m: m.get("condition", "quiet") != "bg"
        fails = sum(d["errors"] + d["resets"] + (d["other_wakes"] if quiet(m) else 0) for d, m in twm + [(x[0], x[2]) for x in ex])
        fails += len(hung)
        generated = sum(seeed_generated(folder) for _, folder, _ in ex)
        recorded = sum(len(d["ev"]) for d, _, _ in ex)
        accounted = recorded + sum(d["ev_lost"] + d["drop_ev"] for d, _, _ in ex)
        conds = sorted({m.get("condition", "quiet") for _, m in twm} | {m.get("condition", "quiet") for _, _, m in ex})
        # The same numbers split by condition, so a run under background load never hides inside the quiet
        # ones.
        for cond in conds:
            pick = lambda xs: [x for x, m in xs if m.get("condition", "quiet") == cond]
            tv = cat([s.loc[(s["state"] == st) & ((s["cause"] & wake.CAUSE_TIMER) != 0), "timer_service_us"]
                      for s in map(wake.sleep_frame, pick(plain))])
            rv = cat([r for r, (x, m) in zip(res, advd) if m.get("condition", "quiet") == cond])
            esel = [e for e, (_, _, m) in zip(evs, ex) if m.get("condition", "quiet") == cond]
            evv = cat([e["ready_us"] for e in esel])
            for kind, v in (("timer, no advance", tv), ("timer residual, advance", rv), ("external", evv)):
                if len(v):
                    s_ = wake.stats(v)
                    crows.append({"state": parse.STATE_NAMES[st], "source": kind, "condition": cond, "n": s_.n,
                                  "median us": s_.median, "p95 us": s_.p95, "max us": s_.max})
        # Cross-check against the logger: for every event, the DUT's edge-to-completion time should match the
        # logger's own EVENT to DONE time.
        for d, folder, m in ex:
            cc = wake.cross_check(d, parse.read_seeed(folder / "seeed.txt"))
            if not len(cc):
                if len(d["ev"]):
                    xrows.append({"run": folder.name, "state": parse.STATE_NAMES[st], "events": len(d["ev"]),
                                  "matched": "pairing failed: no EVENT edges line up with the DUT's events"})
            else:
                dd = cc["diff_us"].to_numpy()
                dev = np.abs(dd - np.median(dd))
                moved = cc.attrs.get("shift", 0)
                xrows.append({"run": folder.name, "state": parse.STATE_NAMES[st], "events": len(d["ev"]),
                              "matched": f"{len(cc)} (pairs moved by {moved} events)" if moved else len(cc),
                              "Seeeduino clock ppm": cc.attrs["ppm"],
                              "mean DUT minus Seeeduino us": float(np.mean(dd)),
                              "median DUT minus Seeeduino us": float(np.median(dd)),
                              "p95 deviation from median us": float(np.percentile(dev, 95)), "max deviation from median us": float(dev.max())})
        if evs:
            allev = __import__("pandas").concat(evs)
            for ph, g in allev.groupby("phase"):
                s_, r_ = wake.stats(g["ready_us"]), wake.stats(g["restored_us"])
                prow.append({"state": parse.STATE_NAMES[st], "phase": ph, "n": s_.n,
                             "edge to ISR median us": float(g["isr_us"].median()), "edge to ready median us": s_.median,
                             "edge to ready p95 us": s_.p95, "edge to ready max us": s_.max,
                             "edge to restored median us": r_.median, "edge to restored max us": r_.max})
        # The numbers the model needs. The latency bound (from the external wakes when there are any) and the
        # advance are each the largest measurement plus the timing uncertainty, with the margin on top. The
        # shortest useful sleep is the worst entry plus the worst core wake-up plus the worst restore.
        lost = sum(d["ev_lost"] for d, _, _ in ex)
        s_svc, s_ev = wake.stats(svc), wake.stats(ev)
        bound = wake.engineering_bound(ev if len(ev) else svc, a.uncertainty_us, a.margin)
        adv = wake.engineering_bound(svc, a.uncertainty_us, a.margin) if len(svc) else 0.0
        min_h = float(np.nanmax(entry) + np.nanmax(core) + np.nanmax(rest)) if len(entry) and len(core) else float("nan")
        summary[st] = {
            "timer_samples": s_svc.n, "timer_service_us": s_svc.__dict__,
            "timer_core_resume_us": wake.stats(core).__dict__, "entry_us": wake.stats(entry).__dict__,
            "restore_us": wake.stats(rest).__dict__, "timer_task_start_us": wake.stats(task_ready).__dict__,
            "ext_samples": s_ev.n, "ext_ready_us": s_ev.__dict__, "ext_isr_us": wake.stats(ev_isr).__dict__,
            "ext_restored_us": wake.stats(ev_rest).__dict__, "phases": phases,
            "failed_wakes": int(fails), "aborted_runs": len(hung), "lost_events": int(lost), "generated": int(generated),
            "recorded": int(recorded), "latency_bound_us": bound, "advance_us": adv, "min_h_us": min_h,
            "timer_residual_us": wake.stats(residual).__dict__, "early_releases": early,
            "advance_sleeps_in_state": adv_sleeps,
            "residual_bound_us": wake.engineering_bound(np.maximum(residual, 0.0), a.uncertainty_us, a.margin) if len(residual) else float("nan"),
            "uncertainty_us": a.uncertainty_us, "margin": a.margin,
        }
        ready_by_state[st] = ev
        timer_by_state[st] = svc
        s_isr, s_tr, s_en, s_rs, s_er = (wake.stats(ev_isr), wake.stats(task_ready), wake.stats(entry), wake.stats(rest),
                                         wake.stats(ev_rest))
        rows.append({"state": parse.STATE_NAMES[st], "entry median": s_en.median, "entry max": s_en.max,
                     "restore median": s_rs.median, "restore max": s_rs.max,
                     "timer n": s_svc.n, "timer median": s_svc.median,
                     "timer p95": s_svc.p95, "timer max": s_svc.max, "timer range": s_svc.range,
                     "timer task median": s_tr.median, "timer task max": s_tr.max,
                     "ext n": s_ev.n, "ext edge-to-ISR median": s_isr.median, "ext edge-to-ISR max": s_isr.max,
                     "ext edge-to-restored max": s_er.max, "ext median": s_ev.median,
                     "ext p95": s_ev.p95, "ext max": s_ev.max, "ext range": s_ev.range, "fails": fails,
                     "lost": lost, "generated": generated, "recorded": recorded,
                     "unaccounted": (generated - accounted) if generated else "no Seeeduino count",
                     "bound": bound, "advance": adv, "min H": min_h, "advance-run sleeps in state": adv_sleeps,
                     "residual n": len(residual), "residual max": summary[st]["timer_residual_us"]["max"],
                     "residual bound": summary[st]["residual_bound_us"], "early releases": early})
    (out / "wake_summary.json").write_text(json.dumps(summary, indent=2))
    md = "".join(f"WARNING {w}\n\n" for w in warn)
    md += table(rows, list(rows[0].keys())) if rows else "no data\n"
    if crows:
        md += "\n## By condition\n" + table(crows, list(crows[0]))
    if prow:
        md += "\n## External events by phase\n" + table(prow, list(prow[0]))
    if xrows:
        xrows = [{**{c: "" for c in max(xrows, key=len)}, **r} for r in xrows]
        md += ("\n## Capture validity: DUT edge-to-completion minus Seeeduino edge-to-DONE (converted to DUT time), "
               "paired by time\n" + table(xrows, list(xrows[0])))
    (out / "wake_table.md").write_text(md)
    if ready_by_state:
        plots.wake_ecdf(ready_by_state, "Physical edge to task ready (us)",
                        "External-event wake: edge to task ready, all phases", out / "fig_wake_external.png")
    if timer_by_state:
        plots.wake_ecdf(timer_by_state, "Programmed wake to restoration complete (us)",
                        "Timer wake: compare match to full run service", out / "fig_wake_timer.png")
    print((out / "wake_table.md").read_text())


def seeed_stat(folder):
    """The Seeeduino's closing stat line: events generated, events late, log lines dropped, input bytes
    lost, SYNC count, trace entries skipped."""
    p = Path(folder) / "seeed.txt"
    if not p.exists():
        return None
    last = None
    keys = ("generated", "late", "drops", "input_lost", "syncs", "skipped", "cal_n", "scale", "twi_fail")
    for l in p.read_text(errors="replace").splitlines():
        f = l.strip().split(",")
        if f[0] == "S" and len(f) >= 7:
            try:
                last = dict(zip(keys, map(int, f[1:len(keys) + 1])))
            except ValueError:
                pass
    return last


def trace_of(d, m):
    """The trace a boundary run replayed: the copy run.py keeps in its meta.json, else the file it names,
    with a warning, since that file may have been regenerated after the run."""
    if m.get("trace_data"):
        return m["trace_data"]
    p = m.get("trace")
    if p and Path(p).exists():
        print(f"warning: {d.name} keeps no copy of its trace; using {p} as it is now", file=sys.stderr)
        return json.loads(Path(p).read_text())
    if p:
        print(f"warning: {d.name}: its trace {p} is missing; the run is left out of the boundary table", file=sys.stderr)
    return None


# How many events the logger fired in a run. Its closing stat line says so, and for a log without one we count
# the EVENT edges it captured instead.
def seeed_generated(folder):
    st = seeed_stat(folder)
    if st is not None:
        return st["generated"]
    cap = parse.read_seeed(Path(folder) / "seeed.txt")["cap"]
    return int((cap["ch"] == 0).sum())


# The INA219 setup from the command line, with the offset and gain corrections from its calibration.
def meter_from(a):
    return pw.Meter(r_shunt=a.r_shunt, gain=a.gain, offset_uv=a.offset_uv)


# One energy window as a data point. The DUT's Y line gives the number of cycles and how long the window
# really took, the meter gives the mean power between the two SYNC pulses, and from those we get the energy
# per cycle and how much of the window was spent asleep.
def cycle_point(d, meta, meter):
    dut = parse.read_dut(d / "dut.txt")
    seeed = parse.read_seeed(d / "seeed.txt")
    y = next(l for l in dut["extra"] if l.startswith("Y,")).split(",")
    n, counts = int(y[4]), int(y[5])
    conv = pw.convert(seeed["power"], meter)
    t0, t1 = pw.sync_bounds(seeed, 0, 1)
    w = pw.window(conv, t0, t1, meter)
    total = counts / dut["hz"]
    st = meta["state"]
    s_idx = {"run": None, "spin": None}.get(st, int(st) if st not in ("run", "spin") else None)
    resid = dut["resid"].get(s_idx, 0) / dut["hz"] if s_idx is not None else 0.0
    return {"state": st, "n": n, "total_s": total, "H_s": total / max(n, 1), "p_W": w.p_mean, "p_u_W": w.p_sem,
            "updates": w.n, "E_J": w.p_mean * total, "E_u_J": w.energy_u * total / max(w.t1 - w.t0, 1e-9),
            "resid_s": resid, "residency": resid / total if total else float("nan"), "v_bus_V": w.v_mean,
            "model": meta.get("model"), "run": d.name}


# analyze.py energy builds the energy tables. Every power and sweep window becomes a point, each state gets a
# fit of E = A + P H, every pair of states gets its break-even point, and the validation windows get the
# five-point check. It also draws the energy figure.
def cmd_energy(a):
    out = Path(a.out)
    out.mkdir(parents=True, exist_ok=True)
    meter = meter_from(a)
    pts = [cycle_point(d, m, meter) for d, m in runs(a.root, "power", "sweep")]
    used = sorted({str(p["model"]) for p in pts})
    if len(used) > 1:
        print("WARNING power and sweep runs used different wake models:", ", ".join(used))
    wake_sum = json.loads(Path(a.wake).read_text()) if a.wake else {}
    windows = [p for p in pts if p["total_s"] >= 29.5 and (p["H_s"] >= 0.5 or p["state"] in ("run", "spin"))]
    # Steady power per state, from the long windows only: at least 29.5 s, with cycles of half a second or
    # more.
    prow = []
    for st in sorted({p["state"] for p in windows}, key=str):
        ws = [p for p in windows if p["state"] == st]
        pm = np.array([p["p_W"] for p in ws])
        vb = np.array([p["v_bus_V"] for p in ws])
        prow.append({"state": st, "windows": len(ws), "updates/window (min)": min(p["updates"] for p in ws),
                     "mean power mW": float(pm.mean() * 1e3), "spread mW": float(pm.std(ddof=1) * 1e3) if len(pm) > 1 else 0.0,
                     "bus V min": float(vb.min()), "bus V max": float(vb.max()),
                     "residency (min)": min(p["residency"] for p in ws) if st not in ("run", "spin") else 1.0})
    # A line needs at least three different cycle lengths. The transition energy is worked out against each
    # guess we have for the power while awake, which shows how much that guess matters.
    fits, crossings, trans = {}, [], {}
    for st in range(4):
        ps = [p for p in pts if p["state"] == str(st)]
        if len({round(p["H_s"], 6) for p in ps}) >= 3:
            fits[st] = energy.fit_state(st, [p["H_s"] for p in ps], [p["E_J"] / p["n"] for p in ps],
                                        [max(p["E_u_J"] / p["n"], 1e-12) for p in ps])
            spin = [p["p_W"] for p in pts if p["state"] == "spin"]
            awake = {"own steady power": fits[st].P}
            if 0 in fits:
                awake["S0 steady power"] = fits[0].P
            if spin:
                awake["spin power"] = float(np.mean(spin))
            trans[st] = {k: energy.transition_energy(st, [p["n"] for p in ps], [p["E_J"] for p in ps],
                                                     [p["E_u_J"] for p in ps], [p["resid_s"] for p in ps],
                                                     [p["total_s"] for p in ps], fits[st].P, v)
                         for k, v in awake.items()}
    for lo_st in sorted(fits):
        for hi_st in sorted(fits):
            if hi_st <= lo_st:
                continue
            t_min = wake_sum.get(str(hi_st), {}).get("min_h_us", 0.0) * 1e-6
            crossings.append(energy.crossing(fits[lo_st], fits[hi_st], t_min))
    frows = [{"state": parse.STATE_NAMES[s], "A uJ": f.A * 1e6, "A u uJ": f.A_u * 1e6, "P mW": f.P * 1e3,
              "P u mW": f.P_u * 1e3, "points": f.n} for s, f in fits.items()]
    crows = [{"pair": f"S{x.lighter} vs S{x.deeper}", "kind": x.kind, "H* ms": x.H * 1e3, "5% ms": x.lo * 1e3,
              "95% ms": x.hi * 1e3, "min physical ms": x.t_min_deeper * 1e3, "feasible": x.feasible, "note": x.note}
             for x in crossings]
    trows = [{"state": parse.STATE_NAMES[s], "awake time charged at": k, "E_tr uJ": t.e_tr * 1e6,
              "u uJ": t.e_tr_u * 1e6, "upper95 uJ": t.upper95 * 1e6, "resolved": t.resolved}
             for s, d in trans.items() for k, t in d.items()]
    # The five-point check. At each validation length we compare the measured deeper minus lighter energy with
    # what the two fits predict, and ask whether the sign agrees and whether the gap is within 2u.
    vpts = {}
    for d, m in runs(a.root, "validate"):
        st = str(m["state"])
        if not st.isdigit() or int(st) not in fits:
            continue
        p = cycle_point(d, m, meter)
        vpts.setdefault(int(m["h_us"]), {})[int(st)] = p
    vrows = []
    for h_us, byst in sorted(vpts.items()):
        for lo_st in sorted(byst):
            for hi_st in sorted(byst):
                if hi_st <= lo_st:
                    continue
                pl, ph = byst[lo_st], byst[hi_st]
                el, eh = pl["E_J"] / pl["n"], ph["E_J"] / ph["n"]
                ul, uh = pl["E_u_J"] / pl["n"], ph["E_u_J"] / ph["n"]
                m_d = float(fits[hi_st].predict(ph["H_s"]) - fits[lo_st].predict(pl["H_s"]))
                vrows.append({"pair": f"S{lo_st} vs S{hi_st}", "H ms": h_us / 1e3,
                              "measured lighter uJ": el * 1e6, "measured deeper uJ": eh * 1e6,
                              "measured deeper minus lighter uJ": (eh - el) * 1e6, "u uJ": float(np.hypot(ul, uh)) * 1e6,
                              "model deeper minus lighter uJ": m_d * 1e6,
                              "same sign": bool(np.sign(eh - el) == np.sign(m_d)),
                              "within 2u": bool(abs((eh - el) - m_d) <= 2 * np.hypot(ul, uh))})
    # Write it all out: the Markdown tables, a JSON copy for the model step, and the figure.
    md = "## Steady power\n" + (table(prow, list(prow[0])) if prow else "none\n")
    md += "\n## Linear model E = A + P H\n" + (table(frows, list(frows[0])) if frows else "none\n")
    md += "\n## Crossings\n" + (table(crows, list(crows[0])) if crows else "none\n")
    md += "\n## Transition energy, residency-corrected regression (sensitivity to the awake-power assumption)\n" + (table(trows, list(trows[0])) if trows else "none\n")
    md += "\n## Five-point check of the model at durations around each crossing\n" + (table(vrows, list(vrows[0])) if vrows else "none\n")
    (out / "energy_tables.md").write_text(md)
    (out / "energy_summary.json").write_text(json.dumps({
        "fits": {s: {"A_J": f.A, "A_u_J": f.A_u, "P_W": f.P, "P_u_W": f.P_u, "n": f.n} for s, f in fits.items()},
        "crossings": [x.__dict__ for x in crossings], "transitions": {s: {k: t.__dict__ for k, t in d.items()} for s, d in trans.items()},
        "meter": pw.meter_record(meter, pw.convert(parse.read_seeed(runs(a.root, "power", "sweep")[0][0] / "seeed.txt")["power"], meter)) if pts else {},
        "points": pts}, indent=2, default=float))
    if fits:
        plots.energy_vs_duration(fits, crossings, out / "fig_energy_vs_duration.png")
    print(md)


# analyze.py model turns the wake summary and the energy fits into the model file the DUT loads. Each state
# gets a usable flag, its minimum sleep, advance and latency bound, and its A and P, all as whole
# microseconds, nanojoules and microwatts. S0 is always usable since it is the fallback.
def cmd_model(a):
    w = json.loads(Path(a.wake).read_text())
    e = json.loads(Path(a.energy).read_text())["fits"] if a.energy else {}
    states = {}
    lat_key = "residual_bound_us" if a.latency == "timer" else "latency_bound_us"
    for st in range(4):
        ws, es = w.get(str(st)), e.get(str(st))
        # Without --energy (the provisional advance model of step 16) a state needs only its wake data;
        # with --energy it also needs a fit, or the policies could not price it.
        usable = int(bool(ws and (es or not a.energy) and np.isfinite(ws[lat_key])))
        states[str(st)] = {
            "usable": usable if st else 1,
            "min_h_us": int(np.ceil(ws["min_h_us"])) if ws and np.isfinite(ws["min_h_us"]) else 0,
            "adv_us": int(np.ceil(ws["advance_us"])) if ws and st else 0,
            "lat_us": int(np.ceil(ws[lat_key])) if ws and np.isfinite(ws[lat_key]) else 0,
            "a_nj": int(round(es["A_J"] * 1e9)) if es else 0,
            "p_uw": int(round(es["P_W"] * 1e6)) if es else 0,
        }
    model = {"states": states, "budget_us": a.budget_us, "latency": a.latency}
    Path(a.out).write_text(json.dumps(model, indent=2))
    print(json.dumps(model, indent=2))


# analyze.py trials is the policy comparison. Every trial is summarized, the trials of each task set and
# policy are averaged, and the report's tables and figures come out of that.
def cmd_trials(a):
    out = Path(a.out)
    out.mkdir(parents=True, exist_ok=True)
    spec = json.loads(Path(a.taskspec).read_text())
    meter = meter_from(a)
    models = {}
    for spec_model in (a.model or []):
        mj = json.loads(Path(spec_model).read_text())
        models[mj.get("latency", "external")] = mj
    rows, resp, ratio, bplace = [], {}, {}, {}
    # One summary per trial, priced with the model of its own task set: the timer model for set A and the
    # external-event one for set B.
    for d, m in runs(a.root, "trial", "btrial"):
        tset = m["set"]
        dl = {t["slot"]: t["D_us"] for t in spec["sets"][tset] if t["slot"] < 3}
        d_ext = next((t["D_us"] for t in spec["sets"][tset] if t["slot"] == 3), None)
        dut = parse.read_dut(d / "dut.txt")
        seeed = parse.read_seeed(d / "seeed.txt")
        mj = models.get("timer" if tset == "A" else "external")
        r = trials.summary(dut, seeed, meter, dl, d_ext, m["seconds"] * 1000, mj["states"] if mj else None,
                           generated=seeed_generated(d) or None, budget_us=mj.get("budget_us") if mj else None)
        r.update(set=tset, policy=m["policy"], kind=m["kind"], label=f"{tset} {m['policy']}", folder=d.name)
        rows.append(r)
        tr = trace_of(d, m) if m["kind"] == "btrial" else None
        if tr is not None:
            ef = wake.event_frame(dut)
            for pl, ph, st in zip(placement(dut, tr), ef["phase"], ef["state"]):
                if pl and pl["policy"] == m["policy"]:
                    b = bplace.setdefault((m["policy"], pl["boundary"]), {"offsets": set(), "events": 0, "states": set(),
                                                                          **{x: 0 for x in trials.PHASES}})
                    b["offsets"].add(pl["sweep_us"])
                    b["events"] += 1
                    b["states"].add(int(st))
                    b[ph] += 1
        key = (m["kind"], tset)
        j = trials.periodic_jobs(dut, dl)
        for t, g in j.groupby("task"):
            ratio.setdefault(key, {}).setdefault((m["policy"], f"p{t}"), []).extend((g["resp_us"] / g["D_us"]).tolist())
        if d_ext is not None and len(dut["ev"]):
            e = trials.sporadic_jobs(dut, d_ext)
            resp.setdefault(key, {}).setdefault(m["policy"], []).extend(e["end_us"].tolist())
            ratio.setdefault(key, {}).setdefault((m["policy"], "ext"), []).extend((e["end_us"] / d_ext).tolist())
    keys = ["energy_J", "p_mean_W", "energy_per_job_J", "valid_jobs", "periodic_jobs", "periodic_invalid", "events",
            "events_invalid", "periodic_misses", "event_misses", "e2c_p95_us", "e2c_max_us", "events_lost",
            "failed_service", "early_releases", "early_wakes", "wake_other", "wake_errors", "ineligible_sleeps",
            "early_wake_penalty_J", "prediction_error_median_us", "energy_u_J", "energy_cal_J", "p_u_W", "p_cal_W"]
    # Average the trials of each set and policy. The sd columns are the spread from trial to trial.
    groups = sorted({(r["kind"], r["set"], r["policy"]) for r in rows})
    agg = []
    for (k, s_, p) in groups:
        grp = [r for r in rows if (r["kind"], r["set"], r["policy"]) == (k, s_, p)]
        sp = trials.spread(grp, keys + [c for c in grp[0] if c.startswith("resid")])
        row = {"run": k, "set": s_, "policy": p, "trials": len(grp), "label": f"{s_} {p}" + (" (boundary)" if k == "btrial" else ""),
               "with energy": sum(1 for g in grp if np.isfinite(g.get("energy_J", float("nan")))),
               "SYNC problems": sum(1 for g in grp if g.get("sync_problem")),
               "late SYNC stamps": int(sum(g.get("sync_late_stamps", 0) for g in grp))}
        row.update({c: v[0] for c, v in sp.items()})
        row.update({c + " sd": v[1] for c, v in sp.items() if c in keys})
        for c in ("periodic_misses", "event_misses", "events_lost", "failed_service", "early_releases", "wake_errors"):
            if c in grp[0]:
                row[c + " total"] = int(sum(g.get(c, 0) for g in grp))
        agg.append(row)
    cols = ["run", "set", "policy", "trials", "with energy", "SYNC problems", "late SYNC stamps", "energy_J", "energy_J sd", "energy_u_J", "energy_cal_J", "p_mean_W", "p_mean_W sd",
            "energy_per_job_J", "energy_per_job_J sd", "valid_jobs", "periodic_jobs", "periodic_invalid", "events",
            "events_invalid", "periodic_misses total", "event_misses total", "e2c_p95_us", "e2c_max_us", "events_lost total",
            "failed_service total", "early_releases total", "early_wakes", "prediction_error_median_us",
            "early_wake_penalty_J", "ineligible_sleeps", "wake_other", "wake_errors total"]
    cols += sorted({c for r in agg for c in r if c.startswith("resid") and not c.endswith(" sd")})
    md = ("Means over trials; sd is the trial spread; energy_u_J is the statistical meter uncertainty of one trial; "
          "energy_cal_J is the meter's scale error, common to every policy on this bench.\n\n")
    md += table(agg, [c for c in cols if any(c in r for r in agg)])
    probs = [{"run": r["folder"], "label": r["label"], "problem": r["sync_problem"]} for r in rows if r.get("sync_problem")]
    if probs:
        md += ("\n## Runs whose SYNC pulses do not match the DUT's p0 jobs\n"
               "Energy comes from the DUT's first and last p0 job mapped through the pulses that do pair; a run with no "
               "pairing or a logger restart has none. In a trace run, every event after a lost or extra SYNC is one "
               "period off: repeat the run.\n\n" + table(probs, ["run", "label", "problem"]))
    # Responses per task: max over trials of each trial's p95 and maximum.
    # The worst response of each task over the trials.
    rrows = []
    for (k, s_, p) in groups:
        grp = [r for r in rows if (r["kind"], r["set"], r["policy"]) == (k, s_, p)]
        e = {"run": k, "set": s_, "policy": p}
        for t in sorted({c.split("_")[0] for g in grp for c in g if c.startswith("task") and c.endswith("_jobs")}):
            e[f"{t} jobs"] = int(sum(g.get(f"{t}_jobs", 0) for g in grp))
            e[f"{t} resp p95 us"] = max(g.get(f"{t}_resp_p95_us", float("nan")) for g in grp)
            e[f"{t} resp max us"] = max(g.get(f"{t}_resp_max_us", float("nan")) for g in grp)
        if any("events" in g for g in grp):
            e["ext events"] = int(sum(g.get("events", 0) for g in grp))
            e["ext resp p95 us"] = max(g.get("e2c_p95_us", float("nan")) for g in grp)
            e["ext resp max us"] = max(g.get("e2c_max_us", float("nan")) for g in grp)
        rrows.append(e)
    if rrows:
        md += "\n## Response per task (edge or release to completion), worst trial\n" + table(rrows, ["run", "set", "policy"] + sorted({c for r in rrows for c in r} - {"run", "set", "policy"}))
    # External events by the phase of the sleep they hit, per policy and state.
    # Which part of a sleep the external events landed in, split by the state they found the board in.
    phrows = []
    for (k, s_, p) in groups:
        grp = [r for r in rows if (r["kind"], r["set"], r["policy"]) == (k, s_, p)]
        sts = sorted({c.split("_")[1] for g in grp for c in g if c.startswith("phase_")})
        for st in sts:
            e = {"run": k, "set": s_, "policy": p, "state": st}
            for ph in trials.PHASES:
                e[ph] = int(sum(g.get(f"phase_{st}_{ph}", 0) for g in grp))
            phrows.append(e)
    if phrows:
        md += "\n## External events by phase and by the state they found, all trials of each policy\n"
        md += table(phrows, ["run", "set", "policy", "state"] + trials.PHASES)
    if bplace:
        brows = [{"policy": p, "aimed at": b, "distinct offsets": len(v["offsets"]), "events": v["events"],
                  **{x: v[x] for x in trials.PHASES}} for (p, b), v in sorted(bplace.items())]
        md += ("\n## Boundary trials: events aimed at each policy's own boundaries, by the phase they landed in\n"
               "Each offset sweep straddles its boundary; 'entry' sweeps start 25 us before the decision, 'wake' sweeps 15 us before the wake.\n")
        md += table(brows, list(brows[0]))
    # The first job after a deep sleep (cold) against the others (warm), and the latest start.
    ecols = sorted({c for r in rows for c in r if c.endswith(("_exec_max_warm_us", "_exec_max_cold_us", "_lateness_max_us"))})
    erows = []
    for (k, s_, p) in groups:
        grp = [r for r in rows if (r["kind"], r["set"], r["policy"]) == (k, s_, p)]
        e = {"run": k, "set": s_, "policy": p}
        for c in ecols:
            vals = [g[c] for g in grp if c in g and np.isfinite(g[c])]
            e[c] = max(vals) if vals else float("nan")
        erows.append(e)
    if erows:
        md += "\n## Execution time after a deep wake (cold) against other jobs (warm), and start lateness, max over trials\n"
        md += table(erows, list(erows[0]))
    # Save the tables and the raw rows, then draw the policy and response figures.
    (out / "trials_table.md").write_text(md)
    (out / "trials_raw.json").write_text(json.dumps(rows, indent=2, default=float))
    if agg:
        plots.policy_comparison([r for r in agg if r["run"] == "trial"], out / "fig_policy_comparison.png")
    for (kind, tset), byp in resp.items():
        d_ext = next(t["D_us"] for t in spec["sets"][tset] if t["slot"] == 3)
        plots.response_vs_deadline(byp, d_ext, f"Task set {tset} sporadic task, {kind}",
                                   out / f"fig_response_{kind}_{tset}.png")
    for (kind, tset), data in ratio.items():
        plots.response_ratio(data, f"Task set {tset}, {kind}: response divided by deadline, every job",
                             out / f"fig_response_ratio_{kind}_{tset}.png")
    print((out / "trials_table.md").read_text())


def cmd_drift(a):
    """GPT2 interval against the Seeeduino interval between the two SYNC pulses of each cycle run.

    The Seeeduino's clock ratio to the DUT drifts slowly with temperature, much more if the board
    clocks the ATmega328P from a ceramic resonator than from a crystal. Each run is therefore
    compared with the awake reference windows on either side of it in time (the mean of the nearest
    one before and the nearest one after), not with one ratio for the whole session."""
    rows = []
    for d, m in runs(a.root, "power", "sweep", "cycle"):
        dut = parse.read_dut(d / "dut.txt")
        s = parse.read_seeed(d / "seeed.txt")["sync"]
        y = next((l for l in dut["extra"] if l.startswith("Y,")), None)
        if y is None or len(s) < 2:
            continue
        f = y.split(",")
        n, counts = int(f[4]), int(f[5])
        t_dut = counts / dut["hz"] + 2e-6
        t_ref = (s.iloc[-1] - s.iloc[0]) / SEEED_HZ
        rows.append({"run": d.name, "state": str(m["state"]), "h_us": m.get("h_us"), "transitions": n,
                     "DUT s": t_dut, "Seeeduino s": t_ref, "ratio ppm": (t_dut / t_ref - 1.0) * 1e6, "hz": dut["hz"]})
    rows.sort(key=lambda r: r["run"])          # folder names start with the run's start time
    is_ref = lambda r: r["state"] in ("spin", "run")
    if not any(is_ref(r) for r in rows):
        is_ref = lambda r: r["state"] == "0"
    refs = [(i, r["ratio ppm"]) for i, r in enumerate(rows) if is_ref(r)]
    spread = (max(p for _, p in refs) - min(p for _, p in refs)) if refs else float("nan")
    for i, r in enumerate(rows):
        before = [p for j, p in refs if j < i]
        after = [p for j, p in refs if j > i]
        near = before[-1:] + after[:1]
        base = float(np.mean(near)) if near else float("nan")
        r["reference ppm"] = base
        r["vs reference ppm"] = r["ratio ppm"] - base
        expect = r["Seeeduino s"] * (1.0 + base * 1e-6)
        r["lost counts per transition"] = (expect - r["DUT s"]) * r.pop("hz") / max(r["transitions"], 1)
    out = Path(a.out)
    out.mkdir(parents=True, exist_ok=True)
    md = (f"reference windows: {len(refs)}, spread of their ratios {spread:.3f} ppm; each run is compared with the "
          "mean of the nearest reference window before it and the nearest after it\n\n")
    md += table(rows, list(rows[0])) if rows else "no cycle runs\n"
    (out / "drift_table.md").write_text(md)
    print(md)


def cmd_timers(a):
    """Software-timer callbacks and delays after early wakes: count, lateness and drift per tktest run."""
    rows = []
    for d, m in runs(a.root, "tktest"):
        dut = parse.read_dut(d / "dut.txt")
        j = dut["job"]
        j = j[j["task"] == 4]
        if not len(j):
            continue
        late = j["d_start"].to_numpy() / dut["hz"] * 1e6
        t = parse.unwrap32(j["t_rel"]).to_numpy() / dut["hz"]
        slope = float(np.polyfit(t - t[0], late, 1)[0]) if len(t) > 2 else float("nan")
        e = wake.sleep_frame(dut)
        early = int(((e["cause"] & wake.CAUSE_CAPTURE) != 0).sum())
        # tktest traces for the trial plus a 20 ms lead and a 50 ms tail (sleepsel_cmd.c).
        expect = int((m["seconds"] * 1000 + 70) // m["period_ms"])
        rows.append({"run": d.name, "state": m["state"], "callbacks": len(j), "expected": expect,
                     "early wakes": early, "lateness min us": float(late.min()), "lateness median us": float(np.median(late)),
                     "lateness max us": float(late.max()), "lateness drift us per s": slope, "resets": dut["resets"]})
    md = table(rows, list(rows[0])) if rows else "no tktest runs\n"
    out = Path(a.out)
    out.mkdir(parents=True, exist_ok=True)
    (out / "timers_table.md").write_text(md)
    print(md)


# The largest execution time and start lateness of each periodic task in the given runs, with cold jobs kept
# separate. The deadlines are set huge because we only want the timing here.
def observed(root, kinds):
    acc = {}
    for d, m in runs(root, *kinds):
        dut = parse.read_dut(d / "dut.txt")
        j = trials.periodic_jobs(dut, {0: 1e12, 1: 1e12, 2: 1e12})
        for t, g in j.groupby("task"):
            r = acc.setdefault(f"p{t}", {"jobs": 0, "exec max us": 0.0, "exec max cold us": 0.0,
                                          "start lateness min us": float("inf"), "start lateness max us": 0.0,
                                          "start lateness max LIGHT us": 0.0})
            r["jobs"] += len(g)
            r["start lateness min us"] = min(r["start lateness min us"], float(g["start_us"].min()))
            r["exec max us"] = max(r["exec max us"], float(g["exec_us"].max()))
            if g["cold"].any():
                r["exec max cold us"] = max(r["exec max cold us"], float(g.loc[g["cold"], "exec_us"].max()))
            r["start lateness max us"] = max(r["start lateness max us"], float(g["start_us"].max()))
            if m.get("policy") == "light":
                r["start lateness max LIGHT us"] = max(r["start lateness max LIGHT us"], float(g["start_us"].max()))
        if len(dut["ev"]):
            e = wake.event_frame(dut)
            r = acc.setdefault("ext", {"jobs": 0, "exec max us": 0.0, "exec max cold us": 0.0,
                                       "start lateness min us": float("inf"), "start lateness max us": 0.0,
                                       "start lateness max LIGHT us": 0.0})
            r["start lateness min us"] = min(r["start lateness min us"], float(e["start_us"].min()))
            r["jobs"] += len(e)
            r["exec max us"] = max(r["exec max us"], float((e["end_us"] - e["start_us"]).max()))
            if e["cold"].any():
                r["exec max cold us"] = max(r["exec max cold us"],
                                            float((e.loc[e["cold"], "end_us"] - e.loc[e["cold"], "start_us"]).max()))
            r["start lateness max us"] = max(r["start lateness max us"], float(e["start_us"].max()))
    return acc


def cmd_observed(a):
    """Largest observed execution time, start lateness and response per task, for engineering bounds."""
    acc = observed(a.root, a.kinds)
    rows = [{"task": k, **v} for k, v in sorted(acc.items())]
    md = table(rows, list(rows[0])) if rows else "no runs\n"
    out = Path(a.out)
    out.mkdir(parents=True, exist_ok=True)
    name = f"observed_{'_'.join(a.kinds)}.md"
    (out / name).write_text(md)
    print(md)
    print("written to", out / name)


def cmd_rtaspec(a):
    """Engineering bounds from the pilot runs, the wake summary and the crit probe; writes the RTA inputs and the task spec."""
    acc = observed(a.root, ["pilot"])
    w = json.loads(Path(a.wake).read_text())
    pilot = json.loads(Path(a.pilot_spec).read_text())
    info = Path(a.setup).read_text().splitlines()
    z = next(l for l in info if l.startswith("Z,")).split(",")[1:]
    m, u = 1.0 + a.margin, a.uncertainty_us
    eng = lambda v: (v + u) * m
    s0 = w["0"]
    c_sw = eng(s0["timer_task_start_us"]["max"])
    handler = 0.0
    for d, meta in runs(a.root, "pilot"):
        dut = parse.read_dut(d / "dut.txt")
        if len(dut["ev"]):
            handler = max(handler, float(((dut["ev"]["d_ready"] - dut["ev"]["d_isr"]) / dut["hz"] * 1e6).max()))
    b = eng(max(int(v) for v in z) / a.cpu_mhz)
    period = {t["slot"]: t["period_ms"] * 1000 for t in pilot["dut_tasks"]}
    lines = [f"switch and tick cost C_sw = ({s0['timer_task_start_us']['max']:.3f} + {u}) x {m} = {c_sw:.3f} us",
             f"blocking B = (max crit {max(int(v) for v in z)} cycles / {a.cpu_mhz} MHz + {u}) x {m} = {b:.3f} us",
             f"capture handler, ready minus ISR, max over pilots = {handler:.3f} us"]
    tick = {"name": "tick", "C": round(c_sw, 3), "T": 1000, "D": 1000, "prio": 99, "J": 0, "B": 0, "check": False}

    # One periodic task for the analysis. C is the worst observed execution time, cold or warm, plus the
    # uncertainty, times the margin, plus two context switches. T and D are both the period.
    def ctask(slot, prio):
        o = acc[f"p{slot}"]
        c = eng(max(o["exec max us"], o["exec max cold us"])) + 2 * c_sw
        lines.append(f"p{slot}: C = ({max(o['exec max us'], o['exec max cold us']):.3f} + {u}) x {m} + 2 C_sw = {c:.3f} us, "
                     f"T = D = {period[slot]:.0f} us")
        return {"name": f"p{slot}", "C": round(c, 3), "T": period[slot], "D": period[slot], "prio": prio, "J": 0, "B": round(b, 3)}
    set_a = [tick, ctask(0, 4), ctask(1, 3), ctask(2, 2)]
    oe = acc["ext"]
    c_ext = eng(oe["exec max us"]) + 2 * c_sw + eng(handler)
    lines.append(f"ext: C = ({oe['exec max us']:.3f} + {u}) x {m} + 2 C_sw + handler bound = {c_ext:.3f} us, "
                 f"T = {a.t_min_us} us, D = {a.d_ext_us} us")
    ext = {"name": "ext", "C": round(c_ext, 3), "T": a.t_min_us, "D": a.d_ext_us, "prio": 5, "J": 0, "B": round(b, 3)}
    set_b = [tick, ext, ctask(0, 4), ctask(1, 3)]
    out = Path(a.frozen)
    out.mkdir(parents=True, exist_ok=True)
    (out / "rta_A.json").write_text(json.dumps({"unit": "us", "tasks": set_a}, indent=1))
    (out / "rta_B.json").write_text(json.dumps({"unit": "us", "tasks": set_b}, indent=1))
    spec = {"dut_tasks": pilot["dut_tasks"], "t_min_us": a.t_min_us,
            "sets": {"A": [{"slot": s, "D_us": period[s]} for s in (0, 1, 2)],
                     "B": [{"slot": 0, "D_us": period[0]}, {"slot": 1, "D_us": period[1]}, {"slot": 3, "D_us": a.d_ext_us}]}}
    (out / "taskspec.json").write_text(json.dumps(spec, indent=1))
    (out / "bounds.md").write_text("\n".join(lines) + "\n")
    print("\n".join(lines))
    print(f"wrote {out}/rta_A.json, rta_B.json, taskspec.json, bounds.md")


IRQ_NAMES = {25: "LPUART6", 41: "GPR_IRQ", 101: "GPT2"}


def cmd_stateregs(a):
    """Decode the register snapshots taken at each state's WFI point into the state table's clock and power rows."""
    files = sorted(Path(a.root).glob("*_stateregs/regs.txt"))
    if not files:
        raise SystemExit("no stateregs run in " + a.root)
    regs = {}
    for l in files[-1].read_text().splitlines():
        f = l.strip().split(",")
        if f[0] == "V" and len(f) == 4:
            regs.setdefault(int(f[1]), {})[f[2]] = int(f[3], 16)
    rows, raw = [], []
    for st, r in sorted(regs.items()):
        cbcdr, cbcmr, cacrr, pll, clpcr = r["CCM_CBCDR"], r["CCM_CBCMR"], r["CCM_CACRR"], r["PLL_ARM"], r["CCM_CLPCR"]
        pll_on = not ((pll >> 12) & 1)
        pll_mhz = 24.0 * (pll & 0x7F) / 2.0 if pll_on else 0.0
        if (cbcdr >> 25) & 1:
            # CBCMR PERIPH_CLK2_SEL: 0 pll3_sw_clk, 1 osc_clk, 2 pll2_bypass_clk (the 24 MHz reference)
            src_name, src = "periph_clk2", {0: 480.0, 1: 24.0, 2: 24.0}.get((cbcmr >> 12) & 3, float("nan"))
        else:
            pre = (cbcmr >> 18) & 3
            src_name = {0: "PLL2", 1: "PLL2 PFD2", 2: "PLL2 PFD0", 3: "PLL1 / ARM_PODF"}[pre]
            src = {0: 528.0, 3: pll_mhz / ((cacrr & 7) + 1)}.get(pre, float("nan"))
        ahb = src / (((cbcdr >> 10) & 7) + 1)
        ipg = ahb / (((cbcdr >> 8) & 3) + 1)
        unmasked = [irq for n in range(4) for irq in range(32 * n, 32 * n + 32)
                    if not (r[f"GPC_IMR{n + 1}"] >> (irq - 32 * n)) & 1]
        rows.append({"state": parse.STATE_NAMES[st], "AHB source": src_name, "AHB MHz": ahb, "IPG MHz": ipg,
                     "CLPCR mode": {0: "RUN", 1: "WAIT", 2: "STOP"}.get(clpcr & 3, "?"),
                     "core clock gated by CCM": bool((clpcr >> 5) & 1),
                     "ARM PLL": f"{pll_mhz:.0f} MHz, locked" if pll_on and (pll >> 31) & 1 else ("powered down" if not pll_on else "unlocked"),
                     "VDD_SOC V": 0.8 + 0.025 * (r["DCDC_REG3"] & 0x1F), "DC_OK": bool((r["DCDC_REG0"] >> 31) & 1),
                     "GPC wake sources": ", ".join(IRQ_NAMES.get(i, str(i)) for i in unmasked),
                     "SLEEPDEEP": bool((r["SCB_SCR"] >> 2) & 1), "GPT2 WAITEN": bool((r["GPT2_CR"] >> 3) & 1)})
        raw.append({"state": parse.STATE_NAMES[st], **{k: f"0x{v:08x}" for k, v in r.items()}})
    md = f"Snapshots from {files[-1]}\n\n## Decoded, at the WFI point\n" + table(rows, list(rows[0]))
    md += "\n## Raw registers\n" + table(raw, list(raw[0]))
    out = Path(a.out)
    out.mkdir(parents=True, exist_ok=True)
    (out / "state_registers.md").write_text(md)
    print(md)


def cmd_failures(a):
    """Every run with a dropped record, lost or unaccounted event, reset, sleep error, unexpected wake,
    invalid job, deadline miss or Seeeduino scheduling problem: the failure records for the report."""
    spec = json.loads(Path(a.taskspec).read_text()) if a.taskspec else None
    rows, checked = [], 0
    for m in sorted(Path(a.root).glob("*/meta.json")):
        d, meta = m.parent, json.loads(m.read_text())
        kind = meta.get("kind")
        if kind in ("setup", "stateregs") or not (d / "dut.txt").exists():
            continue
        checked += 1
        issues = []
        if meta.get("aborted") or not meta.get("finished"):
            rows.append({"run": d.name, "kind": kind,
                         "issues": "run aborted (hang or reset): " + str(meta.get("aborted", "no closing record"))})
            continue
        try:
            dut = parse.read_dut(d / "dut.txt")
        except parse.DumpError as e:
            rows.append({"run": d.name, "kind": kind, "issues": f"dump unreadable: {e}"})
            continue
        for k, label in (("drop_sleep", "sleep records dropped"), ("drop_job", "job records dropped"),
                         ("drop_ev", "event records dropped"), ("ev_lost", "events lost in the ring"),
                         ("resets", "resets"), ("errors", "sleeps returned an error")):
            if dut.get(k):
                issues.append(f"{label} {dut[k]}")
        if dut.get("other_wakes") and meta.get("condition") != "bg":
            issues.append(f"unexpected wakes {dut['other_wakes']}")
        dup = int(dut["ev"]["t_edge"].duplicated().sum()) if len(dut["ev"]) else 0
        if dup:
            issues.append(f"duplicate edge times {dup}")
        bad_jobs = int(((dut["job"]["fl"] & 1) == 0).sum()) if len(dut["job"]) else 0
        bad_ev = int(((dut["ev"]["fl"] & 1) == 0).sum()) if len(dut["ev"]) else 0
        if bad_jobs:
            issues.append(f"invalid job results {bad_jobs}")
        if bad_ev:
            issues.append(f"invalid event-job results {bad_ev}")
        if int((dut["job"]["d_start"] < 0).sum()) if len(dut["job"]) else 0:
            issues.append(f"jobs started before their nominal release {int((dut['job']['d_start'] < 0).sum())}")
        st = seeed_stat(d)
        if st is not None:
            gen = st["generated"]
            if gen:
                gap = gen - len(dut["ev"]) - dut["ev_lost"] - dut["drop_ev"]
                if gap:
                    issues.append(f"generated minus recorded events {gap}")
            bad = {k: st[k] for k in ("late", "drops", "input_lost", "skipped") if st[k]}
            if bad:
                issues.append("Seeeduino " + ", ".join(f"{k} {v}" for k, v in bad.items()))
        elif (d / "seeed.txt").exists() and kind not in ("power", "sweep", "cycle", "validate"):
            issues.append("Seeeduino stat line missing")
        if (d / "seeed.txt").exists():
            errs = [l.strip() for l in (d / "seeed.txt").read_text(errors="replace").splitlines() if l.startswith("E,")]
            if errs:
                issues.append(f"Seeeduino errors {len(errs)} ({errs[0]})")
            sd = parse.read_seeed(d / "seeed.txt")
            if sd["resets"]:
                issues.append(f"Seeeduino restarted {sd['resets']} time(s) during the run (R,ready)")
            pwr = sd["power"]
            if len(pwr):
                bad_rd, ovf = int((pwr["rc"] != 0).sum()), int(((pwr["bus"] & 1) != 0).sum())
                if bad_rd:
                    issues.append(f"meter updates with a failed read {bad_rd} of {len(pwr)} (left out of every window)")
                if ovf:
                    issues.append(f"meter updates with the overflow flag {ovf} (left out of every window)")
            if st is not None and st.get("twi_fail"):
                issues.append(f"meter reads failed {st['twi_fail']} times")
            if kind in ("trial", "btrial", "pilot", "bpilot") and len(dut["job"]):
                sf = trials.sync_fit(dut, sd)
                issues += [p for p in sf["problems"] if "restarted" not in p]
                if sf["late"]:
                    issues.append(f"SYNC stamps more than 2 us off the line through the others {sf['late']} of {len(sf['ia'])}: "
                                  "another interrupt delayed them, and trace events anchored on them moved with them")
                if st is not None and st["syncs"] != len(sf["j0"]):
                    issues.append(f"stat counts {st['syncs']} SYNC pulses for {len(sf['j0'])} p0 jobs")
                if meta.get("trace_events"):
                    p0_us = (meta.get("trace_data") or {}).get("p0_us", 20000)
                    if len(sf["q"]) > 1 and np.isfinite(sf["slope"]):
                        per = np.diff(sf["q"]) / sf["slope"] * 1e6 / p0_us
                        odd = int(((per < 0.5) | (per > 1.5)).sum())
                        if odd:
                            issues.append(f"{odd} SYNC intervals far from one p0 period: a missed or extra SYNC moves every "
                                          "later trace event by a period")
                    if st is not None and st.get("cal_n") is not None and st["cal_n"] < 16:
                        issues.append(f"the Seeeduino never matched its clock to SYNC (cal_n {st['cal_n']}): trace offsets "
                                      "ran on its raw clock")
        if spec and kind in ("trial", "btrial"):
            tset = meta["set"]
            dl = {t["slot"]: t["D_us"] for t in spec["sets"][tset] if t["slot"] < 3}
            j = trials.periodic_jobs(dut, dl)
            if int(j["miss"].sum()):
                issues.append(f"periodic deadline misses {int(j['miss'].sum())}")
            d_ext = next((t["D_us"] for t in spec["sets"][tset] if t["slot"] == 3), None)
            if d_ext is not None and len(dut["ev"]):
                e = trials.sporadic_jobs(dut, d_ext)
                if int(e["miss"].sum()):
                    issues.append(f"event deadline misses {int(e['miss'].sum())}")
        if issues:
            rows.append({"run": d.name, "kind": kind, "issues": "; ".join(issues)})
    md = f"runs checked: {checked}; runs with a failure record: {len(rows)}\n\n" + (table(rows, ["run", "kind", "issues"]) if rows else "none\n")
    out = Path(a.out)
    out.mkdir(parents=True, exist_ok=True)
    (out / "failures.md").write_text(md)
    print(md)


def cmd_offsets(a):
    """Offsets for RUN wbound, aimed at the wake one evto period after the one the Seeeduino sees.

    The Seeeduino timestamps each SLEEP fall (a wake) in its INT1 interrupt and cannot fire an event
    sooner than about 40 us later (the interrupt's own work plus a 16 us arming lead; run.py asks for
    at least 100 us), too late for a short restoration. wbound wakes the DUT on its timer every evto period on the 1 ms tick grid, so the
    next wake comes exactly one period after the one seen. Offsets of one period plus or minus a few
    microseconds land on that next wake and its restoration; one period plus the restoration and the
    awake gap lands on the entry that follows. Both sweeps also reach into steady sleep.

    The Seeeduino counts an offset on its own clock, which can be several thousand ppm off: across one
    period that is tens of microseconds, more than a sweep step. The pilot's SLEEP falls, paired with the
    DUT's own wake times, give the clock ratio, and the offsets printed are in Seeeduino microseconds."""
    d = Path(a.run)
    dut = parse.read_dut(d / "dut.txt")
    meta = json.loads((d / "meta.json").read_text())
    P = float(meta.get("period_ms", 5)) * 1000.0
    s = wake.sleep_frame(dut).sort_values("t_dec_u").reset_index(drop=True)
    s["gap_us"] = (s["t_dec_u"].shift(-1) - s["t_rest"]) / dut["hz"] * 1e6
    sel = s[(s["state"] == a.state) & ((s["cause"] & wake.CAUSE_TIMER) != 0)].dropna(subset=["gap_us"])
    if len(sel) < 3:
        raise SystemExit("pilot run has fewer than three timer-woken sleeps in that state")
    R, E, gap = float(sel["restore_us"].median()), float(sel["entry_us"].median()), float(sel["gap_us"].median())
    ratio, paired = 1.0, 0
    if (d / "seeed.txt").exists():
        falls = parse.read_seeed(d / "seeed.txt")["sleepfall"].to_numpy().astype(float) / SEEED_HZ
        wakes = np.sort(s.loc[s["state"] < 4, "t_wake"].to_numpy().astype(float)) / dut["hz"]
        ia, _, slope, _ = parse.pair_times(wakes, falls)
        if np.isfinite(slope):
            ratio, paired = slope, len(ia)
    n = a.per_boundary
    sweeps = {"wake and restoration": P + np.linspace(-15.0, R + 15.0, n),
              "pre-entry and entry": P + R + gap + np.linspace(-25.0, E + 25.0, n)}
    offs = sorted({int(round(v * ratio)) for vals in sweeps.values() for v in vals})
    if len(offs) > 64:
        raise SystemExit(f"{len(offs)} offsets; the Seeeduino keeps 64. Lower --per-boundary.")
    if paired:
        print(f"Seeeduino clock against the DUT: {(ratio - 1.0) * 1e6:+.0f} ppm, from {paired} SLEEP falls paired with wakes")
    else:
        print("WARNING no SLEEP fall in the pilot's seeed.txt paired with a DUT wake; the offsets assume the "
              "nominal 16 MHz and can be off by tens of microseconds")
    print(f"evto period {P:.0f} us; restoration median {R:.2f} us, entry median {E:.2f} us, "
          f"restoration end to next decision {gap:.2f} us (DUT time)")
    print(f"next wake at +{P:.0f} us, its restoration ends at +{P + R:.1f}, the next entry runs "
          f"+{P + R + gap:.1f} to +{P + R + gap + E:.1f} us (DUT time)")
    for k, vals in sweeps.items():
        print(f"{k}: {len({int(round(v * ratio)) for v in vals})} distinct offsets, {vals[0]:.1f} to {vals[-1]:.1f} us DUT time")
    print(f"integer offsets in Seeeduino microseconds ({len(offs)} of 64):")
    print(" ".join(map(str, offs)))


def bpilot_targets(d, long_us):
    """Per p0 period class (k mod 5): when the first decision after SYNC_k starts, how long its entry takes,
    and when the last long timer-woken sleep before SYNC_k+1 wakes and how long its restoration takes."""
    dut = parse.read_dut(d / "dut.txt")
    hz = dut["hz"]
    s = wake.sleep_frame(dut).sort_values("t_dec_u").reset_index(drop=True)
    j = wake.job_frame(dut)
    j0 = j[j["task"] == 0].sort_values("t_start_u")
    sync, ks = j0["t_start_u"].to_numpy(), j0["seq"].to_numpy().astype(int)
    dec = s["t_dec_u"].to_numpy()
    ent, wk = {c: [] for c in range(5)}, {c: [] for c in range(5)}
    for i in range(len(sync) - 1):
        if ks[i + 1] != ks[i] + 1:
            continue
        c, a0, a1 = ks[i] % 5, sync[i], sync[i + 1]
        q = int(np.searchsorted(dec, a0, side="right"))
        if q < len(s) and dec[q] < a1 and s.at[q, "state"] < 4:
            ent[c].append(((dec[q] - a0) / hz * 1e6, s.at[q, "entry_us"], int(s.at[q, "state"])))
        sel = s[(s["t_wake"] > a0) & (s["t_wake"] < a1) & ((s["cause"] & wake.CAUSE_TIMER) != 0)
                & (s["slept_us"] > long_us) & (s["state"] < 4)]
        if len(sel):
            r = sel.iloc[-1]
            wk[c].append(((r["t_wake"] - a0) / hz * 1e6, r["restore_us"], int(r["state"])))

    # The typical entry or wake point in one of the five p0 frames of the hyperperiod: the median offset and
    # duration, the state seen most often and how much the offset moves around. Fewer than five samples is too
    # few to say.
    def med(v):
        if len(v) < 5:
            return None
        v = np.array(v, float)
        st = int(np.bincount(v[:, 2].astype(int)).argmax())
        return {"off_us": float(np.median(v[:, 0])), "dur_us": float(np.median(v[:, 1])), "state": st,
                "n": len(v), "off_spread_us": float(np.percentile(v[:, 0], 95) - np.percentile(v[:, 0], 5))}

    ratio = float("nan")
    if (d / "seeed.txt").exists():
        q = parse.read_seeed(d / "seeed.txt")["sync"].to_numpy().astype(float) / SEEED_HZ
        ratio = parse.pair_times(np.sort(sync.astype(float)) / hz, q)[2]
    return {"entry": {c: med(v) for c, v in ent.items()}, "wake": {c: med(v) for c, v in wk.items()}}, ratio


TRACE_FIRST_K = 20      # the sketch calibrates its clock on the first SYNC intervals; no events before
TRACE_MIN_OFF_US = 100  # the INT0 interrupt's own work, any interrupt it waits for, the 16 us arming lead


def cmd_btrace(a):
    """Boundary trace for set B. One bpilot run per policy gives that policy's entry and wake times after each
    SYNC; events are aimed at them with offset sweeps, the three policies' events are interleaved, and every
    policy then replays the same trace. Offsets are DUT microseconds after SYNC k: in trace mode the
    sketch measures its own clock against the SYNC period and converts them itself."""
    pil = {}
    for d, m in runs(a.root, "bpilot"):
        pil[m["policy"]] = d
    if not pil:
        raise SystemExit("no bpilot runs: RUN btrial <policy> --model frozen/model_B.json --pilot first")
    spec = json.loads(Path(a.taskspec).read_text())
    p0 = next(t["period_ms"] for t in spec["dut_tasks"] if t["slot"] == 0) * 1000
    targets, ratios, lines = {}, [], []
    for pol, d in sorted(pil.items()):
        t, r = bpilot_targets(d, a.long_us)
        targets[pol] = t
        ratios.append(r)
        for b in ("entry", "wake"):
            for c, v in t[b].items():
                if v:
                    lines.append(f"{pol:8s} {b:5s} class {c}: +{v['off_us']:.1f} us after SYNC, lasts {v['dur_us']:.2f} us, "
                                 f"state S{v['state']}, n {v['n']}, 5-95% spread {v['off_spread_us']:.1f} us")
    ratio = float(np.nanmedian(ratios)) if ratios and np.isfinite(ratios).any() else float("nan")
    pols = sorted(targets)
    n = a.per_boundary
    sweep = {p: {"entry": np.linspace(-25.0, np.nanmedian([v["dur_us"] for v in targets[p]["entry"].values() if v] or [0]) + 25.0, n),
                 "wake": np.linspace(-15.0, np.nanmedian([v["dur_us"] for v in targets[p]["wake"].values() if v] or [0]) + 15.0, n)}
             for p in pols}
    # The last second gets no event: run.py stops the Seeeduino 0.2 s before the trial ends, timed on the
    # host, and an event near that moment would fire in some trials and not in others.
    K = int((a.seconds - 1.0) * 1e6 // p0)
    ev, early = [], 0
    for k in range(TRACE_FIRST_K, K - 1, 2):
        slot, c = (k - TRACE_FIRST_K) // 2, k % 5
        i = (slot // len(pols)) % n
        for b, p in (("entry", pols[slot % len(pols)]), ("wake", pols[(slot + 1) % len(pols)])):
            t = targets[p][b].get(c)
            if t:
                off, kk = int(round(t["off_us"] + sweep[p][b][i])), k
                if off < TRACE_MIN_OFF_US:
                    # Too soon after SYNC k for the Seeeduino: the same instant, counted from SYNC k-1.
                    off, kk = off + p0, k - 1
                if kk < TRACE_FIRST_K or off > 65535:
                    early += 1
                    continue
                ev.append({"k": kk, "off_us": off, "policy": p, "boundary": b,
                           "sweep_us": round(float(sweep[p][b][i]), 2), "state": t["state"]})
    ev.sort(key=lambda e: (e["k"], e["off_us"]))
    kept, dropped = [], 0
    for e in ev:
        if kept and (e["k"] * p0 + e["off_us"]) - (kept[-1]["k"] * p0 + kept[-1]["off_us"]) < spec["t_min_us"]:
            dropped += 1
            continue
        kept.append(e)
    out = {"duration_s": a.seconds, "t_min_us": spec["t_min_us"], "p0_us": p0, "offsets": "DUT us after SYNC k",
           "dropped": dropped + early, "targets": targets, "events": kept, "pairs": [[e["k"], e["off_us"]] for e in kept]}
    Path(a.out_trace).parent.mkdir(parents=True, exist_ok=True)
    Path(a.out_trace).write_text(json.dumps(out, indent=1))
    print("\n".join(lines))
    per = {}
    for e in kept:
        per.setdefault((e["policy"], e["boundary"]), set()).add(e["sweep_us"])
    for (p, b), v in sorted(per.items()):
        cnt = sum(1 for e in kept if (e["policy"], e["boundary"]) == (p, b))
        print(f"{p:8s} {b:5s}: {cnt} events over {len(v)} distinct offsets")
    print(f"{len(kept)} events in {a.seconds} s, {dropped} dropped for the {spec['t_min_us']} us minimum gap, "
          f"{early} outside the Seeeduino's reach; Seeeduino clock against the DUT {(ratio - 1.0) * 1e6:+.0f} ppm "
          f"(the sketch removes this itself in trace mode); written to {a.out_trace}")


def placement(dut, tr):
    """Pair each recorded event with the trace event that produced it: (policy, boundary, sweep_us) or None."""
    j = wake.job_frame(dut)
    j0 = j[j["task"] == 0]
    sync = dict(zip(j0["seq"].astype(int), j0["t_start_u"]))
    hz = dut["hz"]
    exp = [(sync[e["k"]] + e["off_us"] * hz / 1e6, e) for e in tr.get("events", []) if e["k"] in sync]
    if not exp:
        return [None] * len(dut["ev"])
    t_exp = np.array([t for t, _ in exp])
    order = np.argsort(t_exp)
    t_exp = t_exp[order]
    evs = [exp[i][1] for i in order]
    out = []
    for t in wake.event_frame(dut)["t_edge_u"].to_numpy():
        q = int(np.clip(np.searchsorted(t_exp, t), 1, len(t_exp) - 1))
        q = q if abs(t_exp[q] - t) < abs(t_exp[q - 1] - t) else q - 1
        out.append(evs[q] if abs(t_exp[q] - t) < 100e-6 * hz else None)
    return out


def cmd_samples(a):
    """How many samples, from the data itself. Steady power: each window's mean is an average of hundreds of
    meter updates, normal by the central limit theorem; the effective count comes from the lag-1
    autocorrelation; the spread of the windows gives the windows needed for a target half-width (Student's t).
    Trials: the smallest difference between two policies that n trials resolve, and the trials needed for a
    target difference. Wakes: the bound is a maximum, so its sample size comes from order statistics: the
    largest of n wakes covers alpha^(1/n) of all wakes with confidence 1 - alpha."""
    from sleepsel import samples as smp
    out = Path(a.out)
    out.mkdir(parents=True, exist_ok=True)
    meter = meter_from(a)
    nan = float("nan")
    md = ["# How many samples\n",
          "Means (central limit theorem): standard error sigma/sqrt(n_eff), n_eff = n (1 - rho)/(1 + rho) for lag-1 "
          "autocorrelation rho; across k windows or trials, 95 % half-width t(0.975, k-1) s/sqrt(k). Two policies, n "
          "trials each: smallest difference found at 5 % with 80 % power (t(0.975, 2n-2) + t(0.80, 2n-2)) s sqrt(2/n). "
          "Maximum (order statistics, any distribution): the largest of n independent wakes covers p = 0.05^(1/n) of "
          "all wakes with 95 % confidence; p takes n >= ln 0.05 / ln p wakes (299 for 99 %, 2995 for 99.9 %). Random "
          "error only: the meter's scale (1.1 %) and a rounding every update repeats do not shrink with n.\n"]
    # Steady power: one row per window, one per state
    wrows, by_state = [], {}
    upd = pw.T_SHUNT_128 + pw.T_BUS_12
    for d, m in runs(a.root, "power"):
        seeed = parse.read_seeed(d / "seeed.txt")
        try:
            t0, t1 = pw.sync_bounds(seeed, 0, 1)
        except ValueError:
            continue
        conv = pw.convert(seeed["power"], meter)
        sel = conv[(conv["t_s"] - upd >= t0) & (conv["t_s"] <= t1) & (conv["rc"] == 0) & (~conv["ovf"])]
        if len(sel) < 3:
            continue
        pv = sel["p"].to_numpy()
        rho = smp.lag1(pv)
        ne = smp.n_eff(len(pv), rho)
        sd = float(pv.std(ddof=1))
        step_w = meter.current_res * meter.gain * float(sel["v_bus"].mean())
        steady = float(sel["i"].std(ddof=1)) < meter.current_res * meter.gain
        wrows.append({"window": d.name, "state": str(m["state"]), "updates": len(pv), "lag-1 rho": rho, "n_eff": ne,
                      "mean mW": pv.mean() * 1e3, "sd of updates mW": sd * 1e3,
                      "random SE mW": sd / np.sqrt(ne) * 1e3 if ne > 0 else nan,
                      "rounding mW": step_w / np.sqrt(12 * (1 if steady else len(pv))) * 1e3,
                      "rounding": "the same in every update" if steady else "averages down"})
        by_state.setdefault(str(m["state"]), []).append(float(pv.mean()))
    srows = []
    for st, means in sorted(by_state.items()):
        k, mu = len(means), float(np.mean(means))
        sw = float(np.std(means, ddof=1)) if k > 1 else nan
        need = smp.count_for_half_width(sw, a.power_pct / 100 * abs(mu)) if k > 1 else None
        srows.append({"state": st, "windows": k, "mean mW": mu * 1e3, "spread of windows mW": sw * 1e3,
                      "95 % half-width mW": smp.half_width(sw, k) * 1e3,
                      f"windows for +-{a.power_pct:g} %": need if need else ("more than 200" if k > 1 else "")})
    if wrows:
        md += ["\n## Steady-power windows\n", table(wrows, list(wrows[0])),
               "\n## Steady power per state: the windows needed\n", table(srows, list(srows[0]))]
    # Trials: energy and energy per job, per kind, set and policy
    if a.taskspec:
        spec = json.loads(Path(a.taskspec).read_text())
        groups = {}
        for d, m in runs(a.root, "trial", "btrial"):
            tset = m["set"]
            dl = {t["slot"]: t["D_us"] for t in spec["sets"][tset] if t["slot"] < 3}
            d_ext = next((t["D_us"] for t in spec["sets"][tset] if t["slot"] == 3), None)
            r = trials.summary(parse.read_dut(d / "dut.txt"), parse.read_seeed(d / "seeed.txt"), meter, dl, d_ext,
                               m["seconds"] * 1000)
            groups.setdefault((m["kind"], tset, m["policy"]), []).append(r)
        trows = []
        for (k, tset, pol), rs in sorted(groups.items()):
            for key, label, scale in (("energy_J", "energy, J", 1.0), ("energy_per_job_J", "energy per job, uJ", 1e6)):
                v = np.array([r.get(key, nan) for r in rs], float)
                v = v[np.isfinite(v)]
                n = len(v)
                mu = float(v.mean()) if n else nan
                s_ = float(v.std(ddof=1)) if n > 1 else nan
                ok = n > 1 and np.isfinite(mu) and mu != 0
                need = smp.trials_for(s_, a.diff_pct / 100 * abs(mu)) if ok else None
                trows.append({"run": k, "set": tset, "policy": pol, "quantity": label, "trials": n,
                              "mean": mu * scale, "sd": s_ * scale,
                              "smallest difference found, %": smp.mdd(s_, n) / abs(mu) * 100 if ok else nan,
                              f"trials for {a.diff_pct:g} %": need if need else ("more than 200" if ok else "")})
        if trows:
            md += ["\n## Trials per policy\n", table(trows, list(trows[0]))]
    # Wakes: coverage of the observed maximum, per state, source and condition
    krows = []
    for st in range(4):
        src = {}
        for d, m in runs(a.root, "wext", "wbound"):
            if m.get("state") == st:
                e = wake.event_frame(parse.read_dut(d / "dut.txt"))
                key = ("external", m.get("condition", "quiet"), m["kind"])
                src.setdefault(key, []).append(e["ready_us"].to_numpy())
        for d, m in runs(a.root, "wtimer"):
            if m.get("state") == st and not m.get("advance"):
                s_ = wake.sleep_frame(parse.read_dut(d / "dut.txt"))
                v = s_.loc[(s_["state"] == st) & ((s_["cause"] & wake.CAUSE_TIMER) != 0), "timer_service_us"].to_numpy()
                src.setdefault(("timer", m.get("condition", "quiet"), "wtimer"), []).append(v)
        for (source, cond, kind), parts in sorted(src.items()):
            v = cat(parts)
            n = len(v)
            if n:
                aimed = kind == "wbound"   # events placed at chosen phases: not a random sample, no coverage claim
                krows.append({"state": parse.STATE_NAMES[st], "source": source, "condition": cond, "runs": kind, "wakes": n,
                              "max us": float(np.max(v)),
                              "share covered at 95 %": "aimed, not sampled" if aimed else smp.coverage(n),
                              "wakes for 99 %": "" if aimed else smp.wakes_for(0.99),
                              "wakes for 99.9 %": "" if aimed else smp.wakes_for(0.999)})
    if krows:
        md += ["\n## Wakes: how much of the distribution the observed maximum covers\n", table(krows, list(krows[0]))]
    text = "\n".join(md)
    (out / "samples.md").write_text(text)
    print(text)


# The command line. The meter options are shared, and each subcommand is one step of the analysis.
def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--root", default="data")
    ap.add_argument("--out", default="results")
    ap.add_argument("--r-shunt", type=float, default=0.010, help="shunt in ohms; DFRobot SEN0291: 0.010")
    ap.add_argument("--gain", type=float, default=1.0)
    ap.add_argument("--offset-uv", type=float, default=0.0)
    sub = ap.add_subparsers(dest="cmd", required=True)
    p = sub.add_parser("wake")
    p.add_argument("--uncertainty-us", type=float, default=0.5)
    p.add_argument("--margin", type=float, default=0.25)
    p = sub.add_parser("energy")
    p.add_argument("--wake")
    p = sub.add_parser("model")
    p.add_argument("--wake", required=True)
    p.add_argument("--energy")
    p.add_argument("--budget-us", type=int, required=True)
    p.add_argument("--model-out", dest="out_model", default="model.json")
    p.add_argument("--latency", choices=["external", "timer"], default="external",
                   help="external: edge-to-ready bound (mixed set B); timer: residual lateness with advance (timer-only set A)")
    sub.add_parser("drift")
    sub.add_parser("stateregs")
    p = sub.add_parser("failures")
    p.add_argument("--taskspec")
    sub.add_parser("timers")
    p = sub.add_parser("observed")
    p.add_argument("--kinds", nargs="+", default=["pilot"])
    p = sub.add_parser("rtaspec")
    p.add_argument("--wake", required=True)
    p.add_argument("--pilot-spec", required=True)
    p.add_argument("--setup", required=True, help="info.txt of the setup run, for the crit probe's Z line")
    p.add_argument("--t-min-us", type=int, default=10000)
    p.add_argument("--d-ext-us", type=int, required=True)
    p.add_argument("--uncertainty-us", type=float, default=0.5)
    p.add_argument("--margin", type=float, default=0.25)
    p.add_argument("--cpu-mhz", type=float, default=600.0)
    p.add_argument("--frozen", default="frozen")
    p = sub.add_parser("offsets")
    p.add_argument("run")
    p.add_argument("--state", type=int, required=True)
    p.add_argument("--per-boundary", type=int, default=32)
    p = sub.add_parser("btrace")
    p.add_argument("--taskspec", default="frozen/taskspec.json")
    p.add_argument("--out-trace", default="frozen/btrace_B.json")
    p.add_argument("--seconds", type=int, default=60)
    p.add_argument("--per-boundary", type=int, default=32)
    p.add_argument("--long-us", type=float, default=1000.0, help="sleeps shorter than this are top-ups, not the wake target")
    p = sub.add_parser("samples")
    p.add_argument("--taskspec", help="also size the trials")
    p.add_argument("--power-pct", type=float, default=1.0, help="target 95 %% half-width of a state's steady power")
    p.add_argument("--diff-pct", type=float, default=2.0, help="difference between two policies to resolve")
    p = sub.add_parser("trials")
    p.add_argument("--taskspec", required=True)
    p.add_argument("--model", nargs="+", help="model_A.json and model_B.json; each applies to its own task set")
    a = ap.parse_args()
    if a.cmd == "model":
        a.out = a.out_model
    # Run the step that was asked for.
    {"wake": cmd_wake, "energy": cmd_energy, "model": cmd_model, "trials": cmd_trials, "offsets": cmd_offsets,
     "btrace": cmd_btrace,
     "drift": cmd_drift, "observed": cmd_observed, "timers": cmd_timers, "rtaspec": cmd_rtaspec,
     "stateregs": cmd_stateregs, "failures": cmd_failures, "samples": cmd_samples}[a.cmd](a)


if __name__ == "__main__":
    main()
