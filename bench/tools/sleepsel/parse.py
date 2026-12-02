"""Readers for the DUT dump, the Seeeduino log and run metadata."""
import json
import zlib
from pathlib import Path

import numpy as np
import pandas as pd

# ATmega328P Timer1 at clk/1. This is the nominal rate only: the board's clock source can be several
# thousand ppm off, so anything longer than a few microseconds is converted with a ratio measured
# against the DUT's crystal (see pair_times).
SEEED_HZ = 16_000_000
STATE_NAMES = {0: "S0 run-WFI", 1: "S1 idle-132", 2: "S2 PLL-off", 3: "S3 low-V", 4: "awake"}
POLICY_NAMES = {0: "LIGHT", 1: "ENERGY-ONLY", 2: "DEADLINE-AWARE", 3: "FORCED"}

SLEEP_COLS = ["t_dec", "d_wake", "d_wakeat", "d_wfi", "d_rest", "h_us", "state", "policy", "eligible", "cause"]
JOB_COLS = ["t_rel", "d_start", "d_end", "seq", "task", "fl"]
EV_COLS = ["t_edge", "d_isr", "d_ready", "d_start", "d_end", "seq", "fl", "state"]
JOB_VALID, JOB_COLD = 0x1, 0x2
EV_VALID, EV_LOST_BEFORE, EV_COLD = 0x1, 0x2, 0x4


def signed32(series):
    """Durations are stored as unsigned 32-bit count differences; a start one count before its nominal
    release must read as -1, not as 4294967295."""
    v = series.astype("int64")
    return ((v + (1 << 31)) % (1 << 32)) - (1 << 31)


# Raised when a DUT dump is cut short or its CRC does not match.
class DumpError(Exception):
    pass


# Reads a DUT dump. It finds the block from H to C, checks the CRC, then turns the records into tables of
# sleeps, jobs and events, with the per-state totals and the extra result lines alongside.
def read_dut(path):
    text = Path(path).read_text(errors="replace")
    lines = [l for l in text.replace("\r", "").split("\n")]
    try:
        h = next(i for i, l in enumerate(lines) if l.startswith("H,"))
        c = next(i for i, l in enumerate(lines) if l.startswith("C,") and i > h)
    except StopIteration:
        raise DumpError(f"{path}: no H..C block")
    body = "".join(l + "\r\n" for l in lines[h:c])
    want = int(lines[c].split(",")[1], 16)
    got = zlib.crc32(body.encode("ascii")) & 0xFFFFFFFF
    if want != got:
        raise DumpError(f"{path}: CRC mismatch {want:08x} != {got:08x}")
    head = lines[h].split(",")
    out = {
        "run": head[1], "hz": int(head[2]),
        "n_sleep": int(head[3]), "drop_sleep": int(head[4]),
        "n_job": int(head[5]), "drop_job": int(head[6]),
        "n_ev": int(head[7]), "drop_ev": int(head[8]), "ev_lost": int(head[9]),
        "resid": {}, "sleeps": {},
    }
    rows = {"S": [], "J": [], "E": []}
    for l in lines[h + 1:c]:
        if not l:
            continue
        f = l.split(",")
        if f[0] == "R":
            s = int(f[1])
            out["sleeps"][s] = int(f[2])
            out["resid"][s] = (int(f[3]) << 32) + int(f[4])
        elif f[0] == "W":
            out["other_wakes"], out["errors"] = int(f[1]), int(f[2])
        elif f[0] in rows:
            rows[f[0]].append([int(x) for x in f[1:]])
    out["sleep"] = pd.DataFrame(rows["S"], columns=SLEEP_COLS)
    out["job"] = pd.DataFrame(rows["J"], columns=JOB_COLS)
    out["ev"] = pd.DataFrame(rows["E"], columns=EV_COLS)
    for col in ("d_start", "d_end"):
        out["job"][col] = signed32(out["job"][col])
    for col in ("d_isr", "d_ready", "d_start", "d_end"):
        out["ev"][col] = signed32(out["ev"][col])
    for df in (out["sleep"], out["job"], out["ev"]):
        df.attrs["hz"] = out["hz"]
    extra = [l for l in lines[c + 1:] if l.startswith(("Y,", "D,", "G,", "K,", "T,"))]
    extra += [l for l in lines[:h] if l.startswith(("Y,", "D,", "G,", "K,", "T,"))]
    out["extra"] = extra
    out["resets"] = sum(1 for l in lines if l.startswith("Cronus sleepsel") or l.strip() == "READY")
    return out


class _Unwrap:
    """The sketch prints 32-bit Timer1 counts, which wrap every 268 s. Lines leave the board within
    milliseconds of their timestamps, so in file order a count more than half a wrap below the latest
    one starts a new wrap, and one more than half a wrap above it is a late line from the previous wrap."""

    def __init__(self):
        self.wraps = 0
        self.last = None

    # Unwraps one count: a big step down starts a new wrap and a big step up is a late line from the previous
    # one.
    def __call__(self, v):
        if not 0 <= v < (1 << 32):
            raise ValueError(v)
        u = v + (self.wraps << 32)
        if self.last is not None:
            if u < self.last - (1 << 31):
                self.wraps += 1
                u += 1 << 32
            elif u > self.last + (1 << 31):
                u -= 1 << 32
        if self.last is None or u > self.last:
            self.last = u
        return u


def read_seeed(path):
    """P (power), X (0 = EVENT edge, the compare time it was scheduled for; 1 = DONE capture),
    Q (SYNC) and L (SLEEP fall) lines, with every timestamp unwrapped to int64 counts, and the number of
    R,ready lines: each is a restart of the logger in the middle of the run, its clock and logging with it."""
    p, x, q, l = [], [], [], []
    resets = 0
    unwrap = _Unwrap()
    for line in Path(path).read_text(errors="replace").splitlines():
        f = line.strip().split(",")
        try:
            if f[0] == "P" and len(f) >= 7:
                p.append([unwrap(int(f[1])), int(f[2]), int(f[3]), int(f[4]), int(f[5]), int(f[6])])
            elif f[0] == "X" and len(f) >= 3:
                x.append([int(f[1]), unwrap(int(f[2]))])
            elif f[0] == "Q" and len(f) >= 3:
                q.append(unwrap(int(f[2])))
            elif f[0] == "L" and len(f) >= 3:
                l.append(unwrap(int(f[2])))
            elif f[0] == "R":
                resets += 1
        except (ValueError, IndexError):
            continue
    return {
        "power": pd.DataFrame(p, columns=["t", "bus", "shunt", "current", "power", "rc"]),
        "cap": pd.DataFrame(x, columns=["ch", "t"]),
        "sync": pd.Series(q, dtype="int64"),
        "sleepfall": pd.Series(l, dtype="int64"),
        "resets": resets,
    }


def pair_times(a, b, tol_s=50e-6, max_ratio_err=0.01):
    """Pair two sorted time series (seconds, each on its own clock) that record mostly the same physical
    events, either side possibly missing some. b's clock may differ from a's by up to max_ratio_err.

    Returns (ia, ib, slope, intercept): index arrays of the pairs and the least-squares line
    b = slope * a + intercept through them, or empty arrays and nan when the series do not pair: fewer
    than three pairs, fewer than half of the shorter series, or a ratio further than max_ratio_err from 1."""
    a, b = np.asarray(a, float), np.asarray(b, float)
    none = (np.array([], int), np.array([], int), float("nan"), float("nan"))
    if len(a) < 3 or len(b) < 3:
        return none

    # Index of b's event closest to time t.
    def nearest(t):
        k = int(np.searchsorted(b, t))
        c = [x for x in (k - 1, k) if 0 <= x < len(b)]
        return min(c, key=lambda x: abs(b[x] - t))

    # Starting offset: a candidate pairs one of a's first events with one of b's and maps a's first 50
    # events onto b's clock, with a tolerance that grows with the distance from the candidate pair since
    # the ratio is not known yet. It scores the events that land within b's span but on no event of b:
    # events of a that fall before b starts may simply be missing from b. The candidates are the first 32
    # events of each series and every event within that much time of its series' start, so a run of extra
    # or missing events at the start of either series cannot hide the right one. Of the candidates with the
    # fewest misses, the one whose matches lie closest to a straight line wins: on a nearly regular train
    # an alignment shifted by one event matches as well as the right one, but pairs the jitter of two
    # different events (a job start and its SYNC pulse share theirs). Residuals within a factor 1.5 of the
    # best cannot be told apart; of those, the one that matches the most events wins, then the alignment
    # nearest to pairing the two first events.
    def fits(t, o, t_ref):
        return abs(b[nearest(t + o)] - (t + o)) <= tol_s + max_ratio_err * abs(t - t_ref)

    a50 = a[:50]
    need = max(3, min(20, len(a50) // 2))

    # Scores one candidate offset: how many of a's first 50 events land inside b but match nothing, how close
    # to a straight line the matches are, and how many matched. None means too few to judge.
    def score(o, t_ref):
        t = a50 + o
        tol = tol_s + max_ratio_err * np.abs(a50 - t_ref)
        k = np.clip(np.searchsorted(b, t), 1, len(b) - 1)
        near = np.where(np.abs(b[k - 1] - t) <= np.abs(b[k] - t), b[k - 1], b[k])
        ok = np.abs(near - t) <= tol
        inside = (t >= b[0] - tol) & (t <= b[-1] + tol)
        if inside.sum() < need or ok.sum() < 3:
            return None
        x, y = a50[ok] - a50[ok][0], near[ok]
        rms = float(np.sqrt(np.mean((y - np.polyval(np.polyfit(x, y, 1), x)) ** 2)))
        return int((inside & ~ok).sum()), rms, int(ok.sum())

    span = max(a[min(31, len(a) - 1)] - a[0], b[min(31, len(b) - 1)] - b[0]) * (1 + max_ratio_err) + tol_s
    na = min(len(a), 64, max(32, int(np.searchsorted(a, a[0] + span, "right"))))
    nb = min(len(b), 64, max(32, int(np.searchsorted(b, b[0] + span, "right"))))
    cands = []
    for i0 in range(na):
        for j0 in range(nb):
            sc = score(b[j0] - a[i0], a[i0])
            if sc is not None:
                cands.append((sc[0], sc[1], sc[2], i0, j0))
    if not cands:
        return none
    fewest = min(c[0] for c in cands)
    rmin = min(c[1] for c in cands if c[0] == fewest)
    _, _, _, i0, j0 = min((c for c in cands if c[0] == fewest and c[1] <= 1.5 * rmin + 1e-12),
                          key=lambda c: (-c[2], abs(c[3] - c[4]), c[3] + c[4]))
    o, t_ref = b[j0] - a[i0], a[i0]
    i0 = next((i for i in range(len(a)) if fits(a[i], o, t_ref)), None)
    if i0 is None:
        return none
    ia, ib = [i0], [nearest(a[i0] + o)]
    slope = 1.0
    for i in range(i0 + 1, len(a)):
        il, jl = ia[-1], ib[-1]
        base = a[il] - a[ia[0]]
        err = max(2e-4, min(max_ratio_err, 4 * tol_s / base)) if base > 0 else max_ratio_err
        pred = b[jl] + slope * (a[i] - a[il])
        j = nearest(pred)
        if j <= jl or abs(b[j] - pred) > tol_s + err * (a[i] - a[il]):
            continue
        ia.append(i)
        ib.append(j)
        if a[i] - a[ia[0]] > 0:
            slope = (b[j] - b[ib[0]]) / (a[i] - a[ia[0]])
    if len(ia) < max(3, min(len(a), len(b)) // 2):
        return none
    ia, ib = np.array(ia), np.array(ib)
    slope, intercept = np.polyfit(a[ia] - a[ia[0]], b[ib], 1)
    if abs(slope - 1.0) > max_ratio_err:
        return none
    return ia, ib, float(slope), float(intercept - slope * a[ia[0]])


def unwrap32(series):
    """Unwrap a monotonic 32-bit counter series into int64."""
    v = series.astype("int64").to_numpy()
    out = v.copy()
    wraps = 0
    for i in range(1, len(v)):
        if v[i] < v[i - 1] - (1 << 31):
            wraps += 1
        out[i] = v[i] + (wraps << 32)
    return pd.Series(out, index=series.index)


def align_to(u, ref):
    """Shift an unwrapped 32-bit series by whole wraps so that its first value lies within half a wrap of ref."""
    if not len(u):
        return u
    k = round((int(u.iloc[0]) - int(ref)) / float(1 << 32))
    return u - k * (1 << 32)


# A run's meta.json.
def read_meta(path):
    return json.loads(Path(path).read_text())
