"""Small nonparametric statistics helpers (numpy only)."""
import numpy as np


def wilcoxon_signed_rank(x, y):
    """Paired Wilcoxon signed-rank test (normal approximation with continuity
    correction). Returns z and two-sided p-value."""
    x = np.asarray(x, dtype=float)
    y = np.asarray(y, dtype=float)
    d = x - y
    d = d[~np.isnan(d)]
    d = d[d != 0]
    n = len(d)
    if n == 0:
        return 0.0, 1.0
    ranks = np.empty(n)
    absd = np.abs(d)
    order = np.argsort(absd, kind="mergesort")
    absd_s = absd[order]
    i = 0
    while i < n:
        j = i
        while j + 1 < n and absd_s[j + 1] == absd_s[i]:
            j += 1
        ranks[order[i:j + 1]] = (i + j + 2) / 2.0
        i = j + 1
    W = ranks[d > 0].sum()
    mu = n * (n + 1) / 4.0
    # tie correction
    _, inv, cnt = np.unique(absd, return_inverse=True, return_counts=True)
    sigma = np.sqrt(n * (n + 1) * (2 * n + 1) / 24.0
                    - np.sum(cnt ** 3 - cnt) / 48.0)
    if sigma == 0:
        return 0.0, 1.0
    z = (W - mu - np.sign(W - mu) * 0.5) / sigma
    p = 2 * (1 - _norm_cdf(abs(z)))
    return z, p


def _norm_cdf(z):
    # Abramowitz-Stegun 7.1.26 approximation
    t = 1.0 / (1.0 + 0.2316419 * abs(z))
    pdf = np.exp(-z * z / 2) / np.sqrt(2 * np.pi)
    cdf = 1 - pdf * (0.319381530 * t - 0.356563782 * t ** 2
                     + 1.781477937 * t ** 3 - 1.821255978 * t ** 4
                     + 1.330274429 * t ** 5)
    return cdf if z >= 0 else 1 - cdf


def cliffs_delta(x, y):
    """Cliff's delta effect size: fraction of x_i > y_j minus fraction
    x_i < y_j (ties count half both ways)."""
    x = np.asarray(x, dtype=float)
    y = np.asarray(y, dtype=float)
    nx, ny = len(x), len(y)
    if nx == 0 or ny == 0:
        return np.nan
    greater = less = 0.0
    # use sorted counting for O(n log n)
    xs = np.sort(x)
    for v in y:
        greater += np.searchsorted(xs, v, side="left")          # x < v
        less += nx - np.searchsorted(xs, v, side="right")       # x > v
    return (less - greater) / (nx * ny)


def bootstrap_ci(vals, stat=np.median, n_boot=2000, alpha=0.05, seed=42):
    """Bootstrap percentile CI of `stat` over `vals`."""
    vals = np.asarray(vals, dtype=float)
    vals = vals[~np.isnan(vals)]
    if len(vals) == 0:
        return (np.nan, np.nan)
    rng = np.random.default_rng(seed)
    boots = np.empty(n_boot)
    for i in range(n_boot):
        s = rng.choice(vals, size=len(vals), replace=True)
        boots[i] = stat(s)
    return np.percentile(boots, [100 * alpha / 2, 100 * (1 - alpha / 2)])


def spearman(x, y):
    """Spearman rank correlation (rho, p-value via t approximation)."""
    x = np.asarray(x, dtype=float)
    y = np.asarray(y, dtype=float)
    mask = ~(np.isnan(x) | np.isnan(y))
    x, y = x[mask], y[mask]
    n = len(x)
    if n < 3:
        return np.nan, np.nan
    rx = _rankdata(x)
    ry = _rankdata(y)
    rho = np.corrcoef(rx, ry)[0, 1]
    if abs(rho) >= 1.0:
        p = 0.0
    else:
        t = rho * np.sqrt((n - 2) / (1 - rho ** 2))
        # normal approximation (valid for n > ~10)
        p = 2 * (1 - _norm_cdf(abs(t)))
    return rho, p


def _rankdata(a):
    """Average ranks."""
    n = len(a)
    order = np.argsort(a, kind="mergesort")
    ranks = np.empty(n)
    a_s = a[order]
    i = 0
    while i < n:
        j = i
        while j + 1 < n and a_s[j + 1] == a_s[i]:
            j += 1
        ranks[order[i:j + 1]] = (i + j + 2) / 2.0
        i = j + 1
    return ranks


def summarize_paired(x, y, label_x="x", label_y="y"):
    """Paired summary: median, mean, bootstrap CI of median difference,
    Wilcoxon p, Cliff's delta."""
    d = np.asarray(x, dtype=float) - np.asarray(y, dtype=float)
    d = d[~np.isnan(d)]
    z, p = wilcoxon_signed_rank(x, y)
    lo, hi = bootstrap_ci(d, stat=np.median)
    delta = cliffs_delta(y, x)  # positive = y smaller than x
    return {
        f"median_{label_x}": float(np.median(x)),
        f"mean_{label_x}": float(np.mean(x)),
        f"median_{label_y}": float(np.median(y)),
        f"mean_{label_y}": float(np.mean(y)),
        "median_diff_ci": [float(lo), float(hi)],
        "wilcoxon_z": float(z),
        "wilcoxon_p": float(p),
        "cliffs_delta": float(delta),
        "n": int(len(d)),
    }
