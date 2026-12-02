#!/usr/bin/env python3
"""Logic-analyzer cross-checks for the Seeeduino time reference and the GPIO markers.

events:  pairs every EVENT rising edge with the next DONE rising edge in a sigrok VCD capture
         and in the Seeeduino log of the same run, aligns the two sequences by their gaps, fits the
         ratio of the two clocks, and prints the per-event difference of the edge-to-DONE times with
         the Seeeduino's converted to the analyzer's clock. The spread about the median is what
         counts: the median holds fixed delays (pin drivers, the ATmega's capture synchronizer).
markers: counts the ISR pulses the analyzer saw inside each DONE-high frame of the `marker`
         command (200 pulses at 600 MHz, then 200 at 132 MHz). A pulse shorter than one
         sample is seen only when a sample lands inside it, so seen / 200 x sample period
         estimates the pulse width.

Capture with, for example:
  sigrok-cli -d fx2lafw --config samplerate=24m --time 8s -C D0,D3,D4 -O vcd -o la.vcd
"""
import argparse
import re
import sys

import numpy as np

from sleepsel.parse import SEEED_HZ, read_seeed

UNITS = {"s": 1.0, "ms": 1e-3, "us": 1e-6, "ns": 1e-9, "ps": 1e-12, "fs": 1e-15}


def read_vcd(path):
    """Return ({name: rising-edge times in s}, {name: falling-edge times in s}, sample rate in Hz or None).

    sigrok writes the sample rate in the header comment ("... at 24 MHz") and a $timescale that is only the
    time unit of the timestamps (1 ns at MHz rates), so the two are read separately."""
    names, scale, header = {}, 1e-9, True
    rate = None
    rise, fall, level = {}, {}, {}
    t = 0
    with open(path) as f:
        text = f.read().split()
    i = 0
    while i < len(text):
        tok = text[i]
        if header:
            if tok == "at" and i + 2 < len(text) and text[i + 2] in ("Hz", "kHz", "MHz", "GHz"):
                rate = float(text[i + 1]) * {"Hz": 1, "kHz": 1e3, "MHz": 1e6, "GHz": 1e9}[text[i + 2]]
            if tok == "$timescale":
                j = i + 1
                spec = []
                while text[j] != "$end":
                    spec.append(text[j])
                    j += 1
                m = re.fullmatch(r"([0-9.]+)([a-z]+)", "".join(spec))
                scale = float(m.group(1)) * UNITS[m.group(2)]
                i = j
            elif tok == "$var":
                ident, name = text[i + 3], text[i + 4]
                names[ident] = name
                rise[name], fall[name], level[name] = [], [], None
                i += 5
            elif tok == "$enddefinitions":
                header = False
            i += 1
            continue
        if tok.startswith("#"):
            t = int(tok[1:])
        elif tok[0] in "01" and tok[1:] in names:
            name = names[tok[1:]]
            v = tok[0] == "1"
            if level[name] is not None and v != level[name]:
                (rise if v else fall)[name].append(t * scale)
            level[name] = v
        i += 1
    return ({k: np.array(v) for k, v in rise.items()}, {k: np.array(v) for k, v in fall.items()}, rate)


# Pairs each edge with the first DONE that comes before the next edge. Edges without one are skipped.
def pair(edges, dones):
    out = []
    for k, t in enumerate(edges):
        nxt = edges[k + 1] if k + 1 < len(edges) else np.inf
        j = np.searchsorted(dones, t)
        if j < len(dones) and dones[j] < nxt:
            out.append((t, dones[j] - t))
    return np.array(out).reshape(-1, 2)


def align(a, b, probe=8):
    """Shift k so that the gaps of a[i] match the gaps of b[i + k]."""
    ga, gb = np.diff(a), np.diff(b)
    best, best_k = np.inf, 0
    for k in range(-len(ga) + probe, len(gb) - probe + 1):
        lo = max(0, -k)
        hi = min(len(ga), len(gb) - k)
        if hi - lo < probe:
            continue
        err = np.median(np.abs(ga[lo:hi] - gb[lo + k:hi + k]))
        if err < best:
            best, best_k = err, k
    return best_k, best


# la_check events: pairs EVENT and DONE edges in both the analyzer capture and the logger's log, lines the two
# up, and compares their edge-to-DONE times one event at a time.
def cmd_events(a):
    rise, _, rate = read_vcd(a.vcd)
    scale = 1.0 / (rate or a.samplerate)
    la = pair(rise[a.event], rise[a.done])
    cap = read_seeed(a.seeed)["cap"]
    se_ev = np.sort(cap[cap["ch"] == 0]["t"].to_numpy()) / SEEED_HZ
    se_dn = np.sort(cap[cap["ch"] == 1]["t"].to_numpy()) / SEEED_HZ
    se = pair(se_ev, se_dn)
    if len(la) < 10 or len(se) < 10:
        sys.exit(f"too few paired events: analyzer {len(la)}, Seeeduino {len(se)}")
    k, gap_err = align(la[:, 0], se[:, 0])
    rows = [(i, la[i, 1], se[i + k, 1]) for i in range(len(la)) if 0 <= i + k < len(se)]
    t_la = np.array([la[i, 0] for i, _, _ in rows])
    t_se = np.array([se[i + k, 0] for i, _, _ in rows])
    # Analyzer seconds per Seeeduino second: the Seeeduino's clock can be thousands of ppm off, which on
    # a millisecond edge-to-DONE time is microseconds, so its intervals are converted before comparing.
    slope = np.polyfit(t_se, t_la, 1)[0] if len(rows) > 2 else 1.0
    d = np.array([(x - y * slope) * 1e6 for _, x, y in rows])
    dev = np.abs(d - np.median(d))
    print(f"analyzer sample period {scale * 1e9:.2f} ns; Seeeduino tick {1e9 / SEEED_HZ:.2f} ns")
    print(f"matched {len(d)} events (shift {k}, median gap mismatch {gap_err * 1e6:.3f} us); "
          f"analyzer clock against Seeeduino {(slope - 1.0) * 1e6:.1f} ppm")
    print(f"edge-to-DONE, analyzer minus Seeeduino: median {np.median(d):.3f} us, "
          f"p95 |d - median| {np.percentile(dev, 95):.3f} us, max |d - median| {dev.max():.3f} us")
    print(f"expected bound from resolution alone: {(2 * scale + 2 / SEEED_HZ) * 1e6:.3f} us")


# la_check markers: counts how many of the 200 ISR pulses in each DONE frame the analyzer caught, which tells
# us how wide a pulse is.
def cmd_markers(a):
    rise, fall, rate = read_vcd(a.vcd)
    scale = 1.0 / (rate or a.samplerate)
    frames = list(zip(rise[a.done], fall[a.done]))
    isr = rise[a.isr]
    if len(frames) < 2:
        sys.exit(f"{len(frames)} DONE frames in the capture; the marker command makes two. Start the capture "
                 "first, wait a second, then send marker; or lengthen the capture.")
    for n, (t0, t1) in enumerate(frames[:2]):
        seen = int(((isr > t0) & (isr < t1)).sum())
        clock = "600 MHz" if n == 0 else "132 MHz"
        print(f"frame {n + 1} ({clock}): {seen} of 200 pulses seen; width estimate "
              f"{seen / 200 * scale * 1e9:.1f} ns (sample period {scale * 1e9:.2f} ns)")


# Two subcommands, events and markers, with defaults that match our wiring.
def main():
    ap = argparse.ArgumentParser()
    sub = ap.add_subparsers(dest="cmd", required=True)
    p = sub.add_parser("events")
    p.add_argument("vcd")
    p.add_argument("seeed", help="seeed.txt of the run captured by the analyzer")
    p.add_argument("--event", default="D0")
    p.add_argument("--done", default="D4")
    p.add_argument("--samplerate", type=float, default=24e6, help="used only if the VCD comment lacks 'at <rate>'")
    p = sub.add_parser("markers")
    p.add_argument("vcd")
    p.add_argument("--isr", default="D3")
    p.add_argument("--done", default="D4")
    p.add_argument("--samplerate", type=float, default=24e6, help="used only if the VCD comment lacks 'at <rate>'")
    a = ap.parse_args()
    {"events": cmd_events, "markers": cmd_markers}[a.cmd](a)


if __name__ == "__main__":
    main()
