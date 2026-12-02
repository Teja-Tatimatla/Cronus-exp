"""Report figures. Palette: fixed categorical order, one hue per state, neutral text and grid."""
import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt
import numpy as np

STATE_COLOR = {0: "#257de0", 1: "#f47230", 2: "#00b894", 3: "#f2a600", 4: "#6a4ce2"}
RUNNING = "#b8b8b8"
TEXT, TEXT2, GRID = "#191919", "#666666", "#e3e3e3"
STATE_LABEL = {0: "S0 run-WFI", 1: "S1 idle-132", 2: "S2 PLL-off", 3: "S3 low-V", 4: "awake (spin)"}


# One look for every figure.
def style():
    plt.rcParams.update({
        "font.size": 10, "axes.titlesize": 11, "axes.labelsize": 10,
        "axes.edgecolor": TEXT2, "axes.labelcolor": TEXT, "xtick.color": TEXT2, "ytick.color": TEXT2,
        "text.color": TEXT, "axes.grid": True, "grid.color": GRID, "grid.linewidth": 0.8,
        "axes.spines.top": False, "axes.spines.right": False, "lines.linewidth": 2,
        "legend.frameon": False, "savefig.dpi": 200, "savefig.bbox": "tight",
    })


# Saves the figure as a PNG and as a PDF, since the report uses the PDF.
def save(fig, path):
    fig.savefig(path)
    fig.savefig(str(path).rsplit(".", 1)[0] + ".pdf")
    plt.close(fig)


# The energy figure. On the left the measured points and the fitted lines, and on the right each deeper state
# minus S0, where the crossings are easy to see.
def energy_vs_duration(fits, crossings, path):
    style()
    fig, (ax, dx) = plt.subplots(1, 2, figsize=(11, 4.4))
    hmin = min(f.H.min() for f in fits.values())
    lows = [x.lo for x in crossings if x.kind == "crossing" and np.isfinite(x.lo) and x.lo > 0]
    hmin = min([hmin] + [0.8 * v for v in lows])
    hmax = max(f.H.max() for f in fits.values())
    grid = np.geomspace(hmin, hmax, 200)
    for s in sorted(fits):
        f = fits[s]
        c = STATE_COLOR[s]
        ax.errorbar(f.H * 1e3, f.E * 1e6, yerr=f.E_u * 1e6, fmt="o", ms=4, color=c, elinewidth=1, capsize=0,
                    label=STATE_LABEL[s])
        ax.plot(grid * 1e3, f.predict(grid) * 1e6, color=c, lw=1.5, alpha=0.9)
        if 0 in fits and s != 0:
            dx.plot(grid * 1e3, (f.predict(grid) - fits[0].predict(grid)) * 1e6, color=c, lw=1.5,
                    label=f"{STATE_LABEL[s]} minus S0")
    for x in crossings:
        if x.kind == "crossing" and np.isfinite(x.H):
            dx.axvspan(max(x.lo, hmin) * 1e3, min(x.hi, hmax) * 1e3, color=STATE_COLOR[x.deeper], alpha=0.12, lw=0)
            dx.axvline(x.H * 1e3, color=STATE_COLOR[x.deeper], lw=1, ls="--")
    ax.set_xscale("log")
    ax.set_yscale("log")
    ax.set_xlabel("Idle opportunity H (ms)")
    ax.set_ylabel("Energy per idle period (uJ)")
    ax.set_title("Measured energy and linear fits")
    ax.legend(loc="upper left")
    dx.axhline(0, color=TEXT2, lw=1)
    dx.set_yscale("symlog", linthresh=1.0)
    dx.set_xscale("log")
    dx.set_xlabel("Idle opportunity H (ms)")
    dx.set_ylabel("Energy difference to S0 (uJ, symmetric log)")
    dx.set_title("Below zero, the deeper state saves energy")
    dx.legend(loc="lower left")
    save(fig, path)


# Cumulative distribution of the wake times of each state, on a log axis since the states differ by orders of
# magnitude.
def wake_ecdf(series_by_state, xlabel, title, path):
    style()
    fig, ax = plt.subplots(figsize=(7.5, 4.2))
    for s in sorted(series_by_state):
        x = np.sort(np.asarray(series_by_state[s], float))
        if len(x) == 0:
            continue
        y = np.arange(1, len(x) + 1) / len(x)
        ax.step(x, y, where="post", color=STATE_COLOR[s], label=f"{STATE_LABEL[s]} (n={len(x)})")
    ax.set_xscale("log")
    ax.set_xlabel(xlabel)
    ax.set_ylabel("Fraction of wakes")
    ax.set_ylim(0, 1.02)
    ax.set_title(title)
    ax.legend(loc="lower right")
    save(fig, path)


# A box plot of the event response under each policy, with the deadline drawn in.
def response_vs_deadline(by_policy, deadline_us, title, path):
    style()
    fig, ax = plt.subplots(figsize=(7.5, 4.2))
    names = list(by_policy)
    data = [np.asarray(by_policy[n], float) for n in names]
    ax.boxplot(data, vert=False, widths=0.5, showfliers=True, flierprops={"markersize": 2, "markeredgecolor": TEXT2},
               medianprops={"color": TEXT}, boxprops={"color": TEXT2}, whiskerprops={"color": TEXT2},
               capprops={"color": TEXT2})
    ax.set_yticks(range(1, len(names) + 1), names)
    ax.axvline(deadline_us, color="#dc3c3d", lw=1.5)
    ax.text(deadline_us, len(names) + 0.45, " deadline", color=TEXT, va="bottom", ha="left")
    ax.set_xlabel("Event-to-completion response (us)")
    ax.set_title(title)
    save(fig, path)


def response_ratio(data, title, path):
    """data: {(policy, task): responses divided by deadlines}. One box per task and policy; 1.0 is the deadline."""
    style()
    order = {"light": 0, "energy": 1, "deadline": 2}
    keys = sorted(data, key=lambda k: (k[1], order.get(k[0], 9)))
    fig, ax = plt.subplots(figsize=(7.5, 0.42 * len(keys) + 1.4))
    vals = [np.clip(np.asarray(data[k], float), 1e-4, None) for k in keys]
    ax.boxplot(vals, vert=False, widths=0.55, showfliers=True, flierprops={"markersize": 2, "markeredgecolor": TEXT2},
               medianprops={"color": TEXT}, boxprops={"color": TEXT2}, whiskerprops={"color": TEXT2},
               capprops={"color": TEXT2})
    ax.set_yticks(range(1, len(keys) + 1), [f"{t}, {p}" for p, t in keys])
    ax.invert_yaxis()
    ax.set_xscale("log")
    ax.axvline(1.0, color="#dc3c3d", lw=1.5)
    ax.text(1.0, 0.02, "deadline ", color=TEXT, va="bottom", ha="right", transform=ax.get_xaxis_transform())
    ax.set_xlabel("Response / deadline (log scale)")
    ax.set_title(title)
    save(fig, path)


def policy_comparison(rows, path):
    """rows: list of dicts with keys label, p_mean_W, p_u_W, resid_state0..4, resid_running."""
    style()
    fig, (a, b) = plt.subplots(1, 2, figsize=(10, 4.2), gridspec_kw={"width_ratios": [1, 1.2]})
    labels = [r["label"] for r in rows]
    y = np.arange(len(rows))
    err = [np.hypot(r.get("p_mean_W sd", 0.0), r.get("p_u_W", 0.0)) * 1e3 for r in rows]
    a.barh(y, [r["p_mean_W"] * 1e3 for r in rows], xerr=err, color="#8a8a8a",
           height=0.6, error_kw={"elinewidth": 1, "ecolor": TEXT})
    a.set_yticks(y, labels)
    a.grid(axis="y", visible=False)
    a.set_axisbelow(True)
    a.invert_yaxis()
    a.set_xlabel("Mean board power (mW)")
    a.set_title("Mean power, three trials (bar: trial spread and meter noise)")
    left = np.zeros(len(rows))
    for s in range(5):
        v = np.array([r.get(f"resid_state{s}", 0.0) for r in rows])
        if v.sum() == 0:
            continue
        b.barh(y, v, left=left, color=STATE_COLOR[s], height=0.6, label=STATE_LABEL[s], edgecolor="white", lw=1)
        left += v
    run = np.array([r.get("resid_running", 0.0) for r in rows])
    b.barh(y, run, left=left, color=RUNNING, height=0.6, label="running", edgecolor="white", lw=1)
    b.set_yticks(y, [""] * len(rows))
    b.grid(axis="y", visible=False)
    b.set_axisbelow(True)
    b.invert_yaxis()
    b.set_xlim(0, 1)
    b.set_xlabel("Fraction of trial time")
    b.set_title("State residency")
    b.legend(loc="lower center", bbox_to_anchor=(0.5, -0.42), ncol=3)
    save(fig, path)
