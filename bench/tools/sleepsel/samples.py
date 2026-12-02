"""Sample sizes: the central limit theorem for what is reported as a mean, order statistics for the
latency bound, which is a maximum.

Means. A window's mean power, a trial's energy and its energy per job are averages of many meter updates
or jobs, so by the central limit theorem their random error is close to normal, with standard error
sigma / sqrt(n_eff). The periodic workload correlates successive updates; with a lag-1 autocorrelation rho
the effective count is n_eff = n (1 - rho) / (1 + rho), the AR(1) approximation. Across a few windows or
trials the spread s is itself an estimate, so intervals use Student's t with k - 1 degrees of freedom,
not z. Only random error shrinks as n grows: the meter's scale and offset do not, and neither does
rounding that every update repeats.

Maximum. The engineering latency bound is the largest latency measured. For n independent wakes from one
distribution, the chance that the largest of them is at or above a fraction p of all wakes is 1 - p^n,
whatever the distribution (Wilks 1941). The observed maximum therefore covers p = alpha^(1/n) of wakes
with confidence 1 - alpha, and covering p at confidence 1 - alpha takes n >= ln(alpha) / ln(p) wakes.
"""
import math

import numpy as np

# Student's t quantiles for 1 to 30 degrees of freedom: 0.975 (two-sided 95 %) and 0.80 (80 % power).
T975 = [12.706, 4.303, 3.182, 2.776, 2.571, 2.447, 2.365, 2.306, 2.262, 2.228, 2.201, 2.179, 2.160, 2.145, 2.131,
        2.120, 2.110, 2.101, 2.093, 2.086, 2.080, 2.074, 2.069, 2.064, 2.060, 2.056, 2.052, 2.048, 2.045, 2.042]
T80 = [1.376, 1.061, 0.978, 0.941, 0.920, 0.906, 0.896, 0.889, 0.883, 0.879, 0.876, 0.873, 0.870, 0.868, 0.866,
       0.865, 0.863, 0.862, 0.861, 0.860, 0.859, 0.858, 0.858, 0.857, 0.856, 0.856, 0.855, 0.855, 0.854, 0.854]
Z = {0.975: 1.959964, 0.80: 0.841621}


def t_q(p, dof):
    """Student's t quantile, p 0.975 or 0.80: the table to 30 degrees of freedom, then the Cornish-Fisher
    series (Abramowitz and Stegun 26.7.5), within 0.001 of the exact value there."""
    if dof <= 30:
        return {0.975: T975, 0.80: T80}[p][max(int(dof), 1) - 1]
    z, v = Z[p], float(dof)
    return z + (z ** 3 + z) / (4 * v) + (5 * z ** 5 + 16 * z ** 3 + 3 * z) / (96 * v * v)


def lag1(x):
    """Lag-1 autocorrelation of a series."""
    x = np.asarray(x, float)
    x = x - x.mean()
    d = float(np.dot(x, x))
    return float(np.dot(x[:-1], x[1:]) / d) if len(x) > 2 and d > 0 else 0.0


def n_eff(n, rho):
    """Effective number of independent values among n with lag-1 autocorrelation rho (AR(1))."""
    rho = min(max(rho, 0.0), 0.99)
    return n * (1.0 - rho) / (1.0 + rho)


def half_width(s, k):
    """95 % confidence half-width of the mean of k values whose spread is s."""
    return t_q(0.975, k - 1) * s / math.sqrt(k) if k > 1 and np.isfinite(s) else float("inf")


def count_for_half_width(s, target, k_min=3, k_max=200):
    """Fewest values (at least k_min) whose mean has a 95 % half-width of at most target; None past k_max."""
    for k in range(max(k_min, 2), k_max + 1):
        if half_width(s, k) <= target:
            return k
    return None


def mdd(s, n):
    """Smallest difference between the means of two groups of n trials each that a two-sided test at 5 %
    finds with 80 % power: (t_0.975 + t_0.80) s sqrt(2 / n), 2n - 2 degrees of freedom."""
    if n < 2 or not np.isfinite(s):
        return float("inf")
    v = 2 * n - 2
    return (t_q(0.975, v) + t_q(0.80, v)) * s * math.sqrt(2.0 / n)


def trials_for(s, delta, n_min=3, n_max=200):
    """Fewest trials per policy (at least n_min) for which mdd(s, n) <= delta; None past n_max."""
    for n in range(max(n_min, 2), n_max + 1):
        if mdd(s, n) <= delta:
            return n
    return None


def coverage(n, alpha=0.05):
    """Fraction of all wakes at or below the largest of n independent ones, with confidence 1 - alpha."""
    return alpha ** (1.0 / n) if n > 0 else 0.0


def wakes_for(p, alpha=0.05):
    """Wakes needed for the largest to cover a fraction p of all wakes with confidence 1 - alpha."""
    return math.ceil(math.log(alpha) / math.log(p))
