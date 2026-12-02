"""Linear energy model E_s(H) = A_s + P_s * H, crossings and transition-energy regression."""
from dataclasses import dataclass, field

import numpy as np


# One state's fit of E = A + P H: the two terms, their covariance, how far the points scatter around the line,
# and the points themselves.
@dataclass
class Fit:
    state: int
    A: float
    P: float
    cov: np.ndarray
    n: int
    resid_sd: float
    H: np.ndarray = field(repr=False)
    E: np.ndarray = field(repr=False)
    E_u: np.ndarray = field(repr=False)

    # Standard errors of A and P, straight from the covariance.
    @property
    def A_u(self):
        return float(np.sqrt(self.cov[0, 0]))

    @property
    def P_u(self):
        return float(np.sqrt(self.cov[1, 1]))

    # The energy of one idle period of length H, according to the fit.
    def predict(self, H):
        return self.A + self.P * np.asarray(H)


def fit_state(state, H, E, E_u):
    """Weighted least squares of per-cycle energy E (J) on wall-time opportunity H (s)."""
    H, E, E_u = map(lambda a: np.asarray(a, dtype=float), (H, E, E_u))
    if len(H) < 3:
        raise ValueError("need at least three durations to fit A and P")
    w = 1.0 / np.maximum(E_u, 1e-15) ** 2
    X = np.column_stack([np.ones_like(H), H])
    Wm = np.diag(w)
    XtWX = X.T @ Wm @ X
    beta = np.linalg.solve(XtWX, X.T @ Wm @ E)
    r = E - X @ beta
    dof = max(len(H) - 2, 1)
    chi2 = float((w * r ** 2).sum() / dof)
    cov = np.linalg.inv(XtWX) * max(chi2, 1.0)
    return Fit(state, float(beta[0]), float(beta[1]), cov, len(H), float(np.sqrt((r ** 2).sum() / dof)), H, E, E_u)


# Where two states' lines cross: the break-even H with its 5 to 95 % range, the shortest sleep the deeper
# state can physically manage, and whether the crossing can actually be reached.
@dataclass
class Crossing:
    lighter: int
    deeper: int
    kind: str
    H: float
    lo: float
    hi: float
    t_min_deeper: float
    feasible: bool
    note: str


def crossing(light, deep, t_min_deeper, n_mc=20000, seed=1):
    """Duration above which the deeper state uses less energy, with a 90 % Monte Carlo band."""
    dP = light.P - deep.P
    dA = deep.A - light.A
    if dP <= 0:
        return Crossing(light.state, deep.state, "never", float("inf"), float("inf"), float("inf"),
                        t_min_deeper, False, "deeper state's steady power is not lower; it never pays off")
    if dA <= 0:
        return Crossing(light.state, deep.state, "always", 0.0, 0.0, 0.0, t_min_deeper, True,
                        "deeper state is cheaper for every implementable duration")
    H = dA / dP
    rng = np.random.default_rng(seed)
    a = rng.multivariate_normal([light.A, light.P], light.cov, n_mc)
    b = rng.multivariate_normal([deep.A, deep.P], deep.cov, n_mc)
    num = b[:, 0] - a[:, 0]
    den = a[:, 1] - b[:, 1]
    good = den > 0
    hs = np.where(good & (num > 0), num / np.where(good, den, 1), np.where(num <= 0, 0.0, np.inf))
    lo, hi = np.percentile(hs, [5, 95])
    feasible = H >= t_min_deeper
    note = "" if feasible else "predicted crossing is shorter than the state's minimum entry+exit duration"
    return Crossing(light.state, deep.state, "crossing", float(H), float(lo), float(hi), t_min_deeper, feasible, note)


# A state's transition energy from the residency-corrected regression, its uncertainty, and whether the data
# resolves it at all.
@dataclass
class Transition:
    state: int
    e_tr: float
    e_tr_u: float
    intercept: float
    upper95: float
    resolved: bool


def transition_energy(state, n_cycles, e_window, e_window_u, t_resid, t_total, p_sleep, p_awake):
    """Residual energy after charging residency at steady sleep power and the rest at awake power,
    regressed on the number of transitions in a fixed observation window."""
    n = np.asarray(n_cycles, float)
    E = np.asarray(e_window, float)
    Eu = np.asarray(e_window_u, float)
    tr = np.asarray(t_resid, float)
    tt = np.asarray(t_total, float)
    resid = E - p_sleep * tr - p_awake * (tt - tr)
    w = 1.0 / np.maximum(Eu, 1e-15) ** 2
    X = np.column_stack([np.ones_like(n), n])
    XtWX = X.T @ np.diag(w) @ X
    beta = np.linalg.solve(XtWX, X.T @ np.diag(w) @ resid)
    r = resid - X @ beta
    dof = max(len(n) - 2, 1)
    chi2 = float((w * r ** 2).sum() / dof)
    cov = np.linalg.inv(XtWX) * max(chi2, 1.0)
    e_tr, e_tr_u = float(beta[1]), float(np.sqrt(cov[1, 1]))
    upper = e_tr + 1.645 * e_tr_u
    return Transition(state, e_tr, e_tr_u, float(beta[0]), upper, abs(e_tr) > 2 * e_tr_u)
