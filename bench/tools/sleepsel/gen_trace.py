"""Prerecorded external-event trace for task set B.

Each 100 ms hyperperiod gets one event aligned with the release burst
(synchronous on even hyperperiods, near-synchronous on odd ones) and one
asynchronous event whose phase sweeps the hyperperiod with a prime step.
Events closer than the declared minimum inter-arrival time are dropped and counted.
Times are microseconds from the first release (tick0); the Seeeduino schedules
event (k, off) at off DUT microseconds after the k-th SYNC pulse (p0 job start), converting to its own
clock with the ratio it measures from the SYNC period. It needs FIRST_K SYNC intervals for that, so no
event is placed before SYNC FIRST_K. An event less than LEAD_US after a SYNC is anchored to the previous
SYNC instead (off + p0), because the Seeeduino needs that much notice; synchronous events therefore land
on the release itself, not after it. The last END_MARGIN_US of the trial get no event: run.py stops the
Seeeduino 0.2 s before the trial ends, timed on the host, and an event near that moment would be fired
in some trials and not in others.
"""
from pathlib import Path
import argparse
import json


LEAD_US = 100
FIRST_K = 20
END_MARGIN_US = 1_000_000


# Builds the event list. Every hyperperiod gets one event at or right next to the release burst and one that
# sweeps across the hyperperiod. Each event then becomes a SYNC number and an offset for the logger. Events
# that come too close together, or that the logger could not place, are dropped and counted.
def make(duration_s, t_min_us, p0_us=20_000, hyper_us=100_000, near_us=(5, 20, 50, 100, 200, 500),
         sweep_step_us=7_919, sweep_lo_us=10_000, sweep_span_us=80_000):
    events, dropped = [], 0
    for h in range(int(duration_s * 1e6) // hyper_us):
        base = h * hyper_us
        if h % 2 == 0:
            a = base
        else:
            d = near_us[(h // 2) % len(near_us)]
            sign = 1 if (h // (2 * len(near_us))) % 2 == 0 else -1
            a = base + 40_000 + sign * d
        b = base + sweep_lo_us + (h * sweep_step_us) % sweep_span_us
        for t in sorted((a, b)):
            if events and t - events[-1] < t_min_us:
                dropped += 1
                continue
            events.append(t)
    pairs, kept = [], []
    for t in events:
        if t >= duration_s * 1e6 - END_MARGIN_US:
            dropped += 1
            continue
        k, off = divmod(t, p0_us)
        if off < LEAD_US:
            k, off = k - 1, off + p0_us
        if k < FIRST_K:
            dropped += 1
            continue
        pairs.append((k, off))
        kept.append(t)
    return kept, pairs, dropped


# Writes the trace file that run.py feeds to the logger.
def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--duration", type=float, default=120.0)
    ap.add_argument("--tmin-us", type=int, default=10_000)
    ap.add_argument("--p0-us", type=int, default=20_000, help="p0's period in the taskspec, microseconds")
    ap.add_argument("--out", default="trace_B.json")
    a = ap.parse_args()
    if not 0 < a.p0_us <= 65535:
        ap.error("--p0-us must be 1..65535: the Seeeduino keeps the trace period in 16 bits")
    events, pairs, dropped = make(a.duration, a.tmin_us, p0_us=a.p0_us)
    Path(a.out).parent.mkdir(parents=True, exist_ok=True)
    json.dump({"duration_s": a.duration, "t_min_us": a.tmin_us, "p0_us": a.p0_us, "dropped": dropped,
               "events_us": events, "pairs": pairs}, open(a.out, "w"))
    print(f"{len(pairs)} events, {dropped} dropped for spacing, for falling before SYNC {FIRST_K} or in the last second, "
          f"written to {a.out}")


if __name__ == "__main__":
    main()
