"""Policy-trial metrics: energy, jobs, deadline misses, responses, residency, wake and prediction failures."""
import numpy as np
import pandas as pd

from . import power as pw
from .parse import JOB_COLD, JOB_VALID, SEEED_HZ, pair_times
from .wake import CAUSE_CAPTURE, CAUSE_ERROR, CAUSE_OTHER, event_frame, job_frame, sleep_frame

PHASES = ["pre-entry", "entry", "sleep", "restore", "awake"]



# The periodic jobs of a run in microseconds, with their response, execution time and whether they missed
# their deadline.
def periodic_jobs(dut, deadlines_us):
    j = job_frame(dut)
    hz = dut["hz"]
    j = j[j["task"] < 3].copy()
    j["start_us"] = j["d_start"] / hz * 1e6
    j["resp_us"] = j["d_end"] / hz * 1e6
    j["exec_us"] = (j["d_end"] - j["d_start"]) / hz * 1e6
    j["D_us"] = j["task"].map(deadlines_us)
    j["valid"] = (j["fl"] & JOB_VALID) != 0
    j["cold"] = (j["fl"] & JOB_COLD) != 0
    j["miss"] = j["resp_us"] > j["D_us"]
    return j


# The same for the external events, timed from the edge.
def sporadic_jobs(dut, d_ext_us):
    e = event_frame(dut)
    e["valid"] = (e["fl"] & 1) == 1
    e["miss"] = e["end_us"] > d_ext_us
    e["exec_us"] = e["end_us"] - e["start_us"]
    return e


# What the model says a sleep of h_s seconds in this state costs.
def model_energy(model, state, h_s):
    m = model.get(str(state)) or model.get(state)
    if not m:
        return float("nan")
    return m["a_nj"] * 1e-9 + m["p_uw"] * 1e-6 * h_s


def implementable(model, state, h_s, budget_us=None):
    """Would the policy have been allowed this state for a sleep of h_s seconds?"""
    m = model.get(str(state)) or model.get(state)
    if not m or not m["usable"]:
        return False
    if h_s * 1e6 < m["min_h_us"] or h_s * 1e6 <= m["adv_us"]:
        return False
    return budget_us is None or m["lat_us"] <= budget_us


def sync_fit(dut, seeed):
    """The DUT's p0 job starts (DUT seconds) paired with the Seeeduino's SYNC timestamps (its seconds):
    every SYNC pulse is a p0 job start. Returns the starts, the SYNC times, the pairs, the line
    Seeeduino = slope * DUT + intercept, and the problems found: pulses that do not pair, counts that
    differ (a loose SYNC wire, a glitch), a logger that restarted during the run."""
    j = job_frame(dut)
    j0 = np.sort(j.loc[j["task"] == 0, "t_start_u"].to_numpy().astype(float)) / dut["hz"]
    q = seeed["sync"].to_numpy().astype(float) / SEEED_HZ
    ia, ib, slope, icpt = pair_times(j0, q)
    late = 0
    if np.isfinite(slope):
        # A SYNC stamp delayed by another interrupt (a DONE capture or an event edge just before it) sits off
        # the line through the others by the delay; the job start and its pulse share everything else.
        r = q[ib] - (slope * j0[ia] + icpt)
        late = int((np.abs(r - np.median(r)) > 2e-6).sum())
    problems = []
    if seeed.get("resets"):
        problems.append(f"the Seeeduino restarted {seeed['resets']} time(s) during the run")
    if not np.isfinite(slope):
        problems.append(f"{len(q)} SYNC pulses do not pair with the DUT's {len(j0)} p0 jobs")
    else:
        if len(q) != len(j0):
            problems.append(f"{len(q)} SYNC pulses for {len(j0)} p0 jobs")
        elif len(ia) != len(j0):
            problems.append(f"only {len(ia)} of {len(j0)} p0 jobs pair with a SYNC pulse")
    return {"j0": j0, "q": q, "ia": ia, "ib": ib, "slope": slope, "intercept": icpt, "problems": problems, "late": late}


def sync_ratio(dut, seeed):
    """Seeeduino seconds per DUT second over a run, from its SYNC pulses; None when they do not pair."""
    slope = sync_fit(dut, seeed)["slope"]
    return slope if np.isfinite(slope) else None


# Everything one trial adds to the comparison: the energy over the trial, jobs and misses per task, the
# external response, where the events landed, the residency per state, and checks on the SYNC pulses and the
# wakes.
def summary(dut, seeed, meter, deadlines_us, d_ext_us=None, trial_ms=None, model=None, generated=None, budget_us=None):
    out = {"run": dut["run"]}
    conv = pw.convert(seeed["power"], meter)
    sf = sync_fit(dut, seeed)
    out["sync_problem"] = "; ".join(sf["problems"])
    out["sync_late_stamps"] = sf["late"]
    nan = float("nan")
    energy = nan
    if np.isfinite(sf["slope"]) and not seeed.get("resets"):
        # The window runs from the first p0 job start to the last, both from the DUT's own records, mapped
        # onto the Seeeduino's clock through the line fitted to the SYNC pulses: a pulse lost or added cannot
        # change its length. (On a perfectly regular train, pulses missing at the very start can shift it by
        # whole periods; the energy then changes by well under 0.1 %, and the count mismatch is reported.)
        # Its length, and so the energy, is taken on the DUT's crystal: the Seeeduino's clock can be several
        # thousand ppm off.
        slope, icpt = sf["slope"], sf["intercept"]
        t0, t1 = slope * sf["j0"][0] + icpt, slope * sf["j0"][-1] + icpt
        w = pw.window(conv, t0, t1, meter)
        k = 1.0 / slope
        # Statistical uncertainty of this window; the meter's scale error (CAL_REL) is the same for every
        # policy on this bench, so it is reported once, separately, and cancels in policy differences.
        cal = float(np.hypot(meter.r_tol, meter.gain_tol))
        energy, energy_u = w.energy * k, w.energy_u * k
        e_cal = abs(energy) * cal
        out.update(window_s=(t1 - t0) * k, seeed_clock_ppm=(slope - 1.0) * 1e6,
                   updates=w.n, p_mean_W=w.p_mean, p_u_W=w.p_sem, p_cal_W=abs(w.p_mean) * cal,
                   energy_J=energy, energy_u_J=float(np.sqrt(max(energy_u ** 2 - e_cal ** 2, 0.0))), energy_cal_J=e_cal)
    else:
        # No line through the SYNC pulses, or a logger that restarted (its clock and its logging start
        # again from zero): this run has no energy.
        out.update(window_s=nan, seeed_clock_ppm=nan, updates=0, p_mean_W=nan, p_u_W=nan, p_cal_W=nan,
                   energy_J=nan, energy_u_J=nan, energy_cal_J=nan)

    j = periodic_jobs(dut, deadlines_us)
    jobs_ok = int((j["valid"] & ~j["miss"]).sum())
    out.update(periodic_jobs=len(j), periodic_invalid=int((~j["valid"]).sum()), periodic_misses=int(j["miss"].sum()),
               early_releases=int((j["start_us"] < 0).sum()))
    for t, g in j.groupby("task"):
        out[f"task{t}_jobs"] = len(g)
        out[f"task{t}_resp_p95_us"] = float(np.percentile(g["resp_us"], 95))
        out[f"task{t}_resp_max_us"] = float(g["resp_us"].max())
        out[f"task{t}_lateness_max_us"] = float(g["start_us"].max())
        out[f"task{t}_exec_max_warm_us"] = float(g.loc[~g["cold"], "exec_us"].max()) if (~g["cold"]).any() else float("nan")
        out[f"task{t}_exec_max_cold_us"] = float(g.loc[g["cold"], "exec_us"].max()) if g["cold"].any() else float("nan")

    if d_ext_us is not None and len(dut["ev"]):
        e = sporadic_jobs(dut, d_ext_us)
        lost = dut["ev_lost"] + dut["drop_ev"]
        if generated is not None:
            lost = max(lost, generated - len(e))
        out.update(events=len(e), events_lost=int(lost), events_invalid=int((~e["valid"]).sum()),
                   event_misses=int(e["miss"].sum()),
                   e2c_p95_us=float(np.percentile(e["end_us"], 95)), e2c_max_us=float(e["end_us"].max()),
                   failed_service=int((e["miss"] | ~e["valid"]).sum() + lost))
        for st, g in e.groupby("state"):
            for ph in PHASES:
                out[f"phase_S{int(st)}_{ph}"] = int((g["phase"] == ph).sum())
        jobs_ok += int((e["valid"] & ~e["miss"]).sum())
    out["valid_jobs"] = jobs_ok
    out["energy_per_job_J"] = (energy / jobs_ok) if jobs_ok else float("nan")

    if trial_ms:
        total = trial_ms * 1e-3 * dut["hz"]
        for st, r in dut["resid"].items():
            out[f"resid_state{st}"] = r / total
        out["resid_running"] = max(0.0, 1.0 - sum(out[f"resid_state{st}"] for st in dut["resid"]))

    sl = sleep_frame(dut)
    out["sleeps"] = len(sl)
    out["wake_other"] = int(((sl["cause"] & CAUSE_OTHER) != 0).sum())
    out["wake_errors"] = int(((sl["cause"] & CAUSE_ERROR) != 0).sum())
    if model and budget_us is not None:
        lat = {int(k): v["lat_us"] for k, v in model.items()}
        deep = sl[sl["state"] < 4]
        out["ineligible_sleeps"] = int(sum(lat.get(int(s), 0) > budget_us for s in deep["state"]))
    early = sl[((sl["cause"] & CAUSE_CAPTURE) != 0) & (sl["state"] > 0) & (sl["state"] < 4)]
    policy = int(sl["policy"].mode().iloc[0]) if len(sl) else -1
    out["early_wakes"] = len(early)
    if len(early):
        actual = (early["d_wake"] + early["d_rest"]) / dut["hz"]
        out["prediction_error_median_us"] = float(np.median(early["h_us"] - actual * 1e6))
        if model:
            # Penalty against the cheapest state the same policy could have used had it known the actual
            # duration: usable, entered and left within it, and (deadline-aware) inside the budget.
            pen = []
            for st, a in zip(early["state"], actual):
                ok = [model_energy(model, k, a) for k in range(4)
                      if implementable(model, k, a, budget_us if policy == 2 else None)]
                pen.append(model_energy(model, int(st), a) - min(ok) if ok else 0.0)
            out["early_wake_penalty_J"] = float(np.nansum(pen))
    return out


# Mean and trial-to-trial standard deviation of each key.
def spread(rows, keys):
    df = pd.DataFrame(rows)
    return {k: (float(df[k].mean()), float(df[k].std(ddof=1)) if len(df) > 1 else 0.0) for k in keys if k in df}
