"""Fixed-priority response-time analysis with release jitter and a wake-budget search.

Recurrence (Audsley et al. 1993; Tindell, Burns and Wellings 1994):
    w = C_i + B_i + sum_{j in hp(i)} ceil((w + J_j) / T_j) * C_j
    R_i = w + J_i, schedulable when R_i <= D_i.
A trial wake budget L is added to the release jitter of every task.
All times are integer nanoseconds so ceilings are exact.
"""
from dataclasses import dataclass, field
import json
import sys


# A task in the analysis. Times are whole nanoseconds, J is release jitter and B is blocking. check=False
# means the task only adds interference and is not checked itself (the tick, for example).
@dataclass
class Task:
    name: str
    C: int
    T: int
    D: int
    prio: int
    J: int = 0
    B: int = 0
    check: bool = True


# The outcome for one task: whether it fits, the busy window w, the response R (w plus the jitter, wake
# latency included) and how many iterations it took.
@dataclass
class Result:
    name: str
    ok: bool
    w: int
    R: int
    D: int
    iterations: int
    note: str = ""


# Ceiling division on integers.
def ceil_div(a, b):
    return -(-a // b)


# The usual response-time iteration for task i. The wake latency L is added to every task's release jitter,
# and we stop as soon as w settles or runs past the deadline.
def response(tasks, i, L, max_iter):
    t = tasks[i]
    hp = [u for u in tasks if u.prio > t.prio]
    J_i = t.J + L
    limit = t.D - J_i
    w = t.C + t.B
    if not t.check:
        return Result(t.name, True, w, w + J_i, t.D, 0, "interference only, not checked")
    for it in range(1, max_iter + 1):
        nxt = t.C + t.B + sum(ceil_div(w + u.J + L, u.T) * u.C for u in hp)
        if nxt > limit:
            return Result(t.name, False, nxt, nxt + J_i, t.D, it, "exceeds deadline budget")
        if nxt == w:
            return Result(t.name, True, w, w + J_i, t.D, it)
        w = nxt
    return Result(t.name, False, w, w + J_i, t.D, max_iter, "iteration limit")


# Checks the inputs (unique priorities, D no bigger than T), then analyses every task from the highest
# priority down.
def analyse(tasks, L=0, max_iter=10000):
    prios = [t.prio for t in tasks]
    if len(set(prios)) != len(prios):
        raise ValueError("priorities must be unique")
    for t in tasks:
        if t.D > t.T:
            raise ValueError(f"{t.name}: deadline greater than period breaks the model")
    order = sorted(range(len(tasks)), key=lambda k: -tasks[k].prio)
    return [response(tasks, k, L, max_iter) for k in order]


def max_budget(tasks, resolution, upper, max_iter=10000):
    """Largest L on the grid k * resolution, k = 0 .. upper // resolution, for which every task passes."""
    ok = lambda k: all(r.ok for r in analyse(tasks, k * resolution, max_iter))
    if not ok(0):
        return None, analyse(tasks, 0, max_iter), None
    lo, hi = 0, upper // resolution
    if ok(hi):
        return hi * resolution, analyse(tasks, hi * resolution, max_iter), None
    while hi - lo > 1:
        mid = (lo + hi) // 2
        if ok(mid):
            lo = mid
        else:
            hi = mid
    at = analyse(tasks, lo * resolution, max_iter)
    beyond = analyse(tasks, hi * resolution, max_iter)
    limiting = next((r.name for r in beyond if not r.ok), None)
    return lo * resolution, at, limiting


# A small task set worked out by hand, so the code can be checked against known answers.
def hand_check():
    ms = 1_000_000
    res = 10_000
    tasks = [Task("t1", 1 * ms, 4 * ms, 4 * ms, 3),
             Task("t2", 2 * ms, 6 * ms, 6 * ms, 2),
             Task("t3", 3 * ms, 13 * ms, 13 * ms, 1)]
    r0 = [r.R for r in analyse(tasks, 0)]
    assert r0 == [1 * ms, 3 * ms, 10 * ms], r0
    r2 = analyse(tasks, 2 * ms)
    assert [r.R for r in r2] == [3 * ms, 6 * ms, 12 * ms] and all(r.ok for r in r2), r2
    over = analyse(tasks, 2 * ms + 1)
    assert [r.name for r in over if not r.ok] == ["t2", "t3"], over
    L, at, limiting = max_budget(tasks, res, 5 * ms)
    assert L == 2 * ms and limiting == "t2", (L, limiting)
    return r0, L, at, limiting


# Reads a task file and converts its times to whole nanoseconds.
def load(path):
    spec = json.load(open(path))
    unit = {"ns": 1, "us": 1000, "ms": 1_000_000}[spec.get("unit", "us")]
    tasks = [Task(t["name"], int(t["C"] * unit), int(t["T"] * unit), int(t["D"] * unit), int(t["prio"]),
                  int(t.get("J", 0) * unit), int(t.get("B", 0) * unit), bool(t.get("check", True))) for t in spec["tasks"]]
    return tasks, unit, spec


def solve_deadline(tasks, name, target, resolution, d_max, max_iter=10000):
    """Smallest deadline for task `name`, on the resolution grid, whose wake budget L* reaches `target`."""
    k = next(i for i, t in enumerate(tasks) if t.name == name)
    first = -(-tasks[k].C // resolution) * resolution   # deadlines on whole multiples of the grid
    for d in range(first, d_max + 1, resolution):
        if d > tasks[k].T:
            break
        tasks[k].D = d
        L, _, limiting = max_budget(tasks, resolution, d_max, max_iter)
        if L is not None and L >= target:
            return d, L, limiting
    return None, None, None


# Command line: solve finds the smallest deadline that gives a target budget, --hand-check runs the check
# above, and otherwise we print every task's response and the largest wake latency the set can take.
def main(argv):
    if len(argv) >= 3 and argv[2] == "solve":
        tasks, unit, spec = load(argv[1])
        name, target = argv[3], int(float(argv[4]) * 1000)
        res = int(float(argv[5]) * 1000) if len(argv) > 5 else 1000
        d_max = int(float(argv[6]) * 1000) if len(argv) > 6 else 10_000_000
        d, L, limiting = solve_deadline(tasks, name, target, res, d_max)
        if d is None:
            print(f"no deadline up to {d_max / 1000:.0f} us gives L* >= {target / 1000:.1f} us")
            return 1
        print(f"smallest D for {name}: {d // 1000} us gives L* = {L / 1000:.3f} us (limiting task {limiting})")
        return 0
    if len(argv) >= 2 and argv[1] == "--hand-check":
        r0, L, at, limiting = hand_check()
        print("hand check: R at L=0 (ms):", [r / 1e6 for r in r0])
        print("hand check: L* (ms):", L / 1e6, "limiting:", limiting)
        print("hand check: R at L* (ms):", [r.R / 1e6 for r in at])
        return 0
    if len(argv) < 2:
        print("usage: rta.py taskset.json [resolution_us] [upper_us] | taskset.json solve TASK TARGET_US [res_us] [dmax_us] | --hand-check")
        return 2
    tasks, unit, spec = load(argv[1])
    res = int(float(argv[2]) * 1000) if len(argv) > 2 else 100
    upper = int(float(argv[3]) * 1000) if len(argv) > 3 else min(t.D for t in tasks)
    print(f"tasks: {[t.name for t in tasks]}  resolution {res} ns  search upper {upper} ns  iteration limit 10000")
    for r in analyse(tasks, 0):
        print(f"L=0  {r.name:10s} ok={r.ok}  R={r.R / 1000:.3f} us  D={r.D / 1000:.3f} us  iters={r.iterations} {r.note}")
    L, at, limiting = max_budget(tasks, res, upper)
    if L is None:
        print("task set fails at L=0")
        return 1
    for r in at:
        print(f"L*   {r.name:10s} ok={r.ok}  R={r.R / 1000:.3f} us  D={r.D / 1000:.3f} us  iters={r.iterations} {r.note}")
    if limiting is None:
        print(f"every task still passes at the search limit {upper / 1000:.3f} us: L* is at least that; "
              "raise the third argument to find the real limit")
    else:
        print(f"largest wake budget L* = {L / 1000:.3f} us; limiting task: {limiting}")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
