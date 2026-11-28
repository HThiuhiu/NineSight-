"""
evt_gpd.py - estimate extreme latency percentiles with Extreme Value Theory (peaks over threshold).

=================================== THE MATHS ===================================

1) Pickands-Balkema-de Haan theorem:
   Let X be the latency. For a high enough threshold u, the EXCESS Y = X - u (given X > u)
   converges to a Generalized Pareto Distribution (GPD):

        P(Y <= y | X > u)  ≈  H(y; ξ, σ) = 1 - (1 + ξ·y/σ)^(-1/ξ)      (ξ ≠ 0)
                                          = 1 - exp(-y/σ)              (ξ = 0)

   - σ > 0 : scale, the "width" of the tail (in ns).
   - ξ     : shape, how heavy the tail is:
        ξ > 0  heavy tail (Pareto-like, no upper bound), common with queueing or stalls;
        ξ = 0  exponential tail;
        ξ < 0  bounded tail with upper end x_max = u - σ/ξ   (e.g. stalls capped at 500 ms).

2) Join the GPD tail to the empirical body:
   Let ζ_u = P(X > u) ≈ n_u / n   (the share of samples above the threshold). For x > u:

        P(X > x) = P(X > u) · P(X > x | X > u)  =  ζ_u · (1 + ξ·(x-u)/σ)^(-1/ξ)

3) Invert it to get the quantile x_p (e.g. p = 0.99999). Set P(X > x_p) = 1 - p:

        1 - p = ζ_u · (1 + ξ·(x_p - u)/σ)^(-1/ξ)
   =>   x_p   = u + (σ/ξ) · [ ((1 - p)/ζ_u)^(-ξ) - 1 ]          (ξ ≠ 0)
        x_p   = u - σ · ln((1 - p)/ζ_u)                         (ξ → 0)

   Valid only when 1 - p < ζ_u: the target percentile must lie INSIDE the fitted tail.

4) The parameters are fitted by maximum likelihood (scipy.stats.genpareto.fit) on the
   excesses y_i = x_i - u, with loc fixed at 0 (u is already subtracted). Log-likelihood:

        ℓ(ξ, σ) = -n_u·ln σ - (1 + 1/ξ) · Σ ln(1 + ξ·y_i/σ)

   Note that scipy calls the shape c (c = ξ).

5) TIME DEPENDENCE - why open-loop latencies are NOT i.i.d.:
   A stall of length D gives every request that arrives during it a latency of about
   D, D - Δ, D - 2Δ, ... (a "ramp"). So the exceedances come in CLUSTERS. Consequences:
     (a) The estimates of ζ_u, ξ, σ for the MARGINAL distribution stay consistent. A percentile
         is a property of the marginal, so the fit still uses every exceedance.
     (b) But the real AMOUNT OF INFORMATION is the number of independent clusters n_c, not n_u.
         10,000 consecutive samples that hold 2 stalls tell you 2 stall lengths; no method can
         extrapolate correctly from that.
     (c) Confidence intervals need a BLOCK bootstrap (resample whole consecutive blocks), which
         keeps the cluster structure. An i.i.d. point bootstrap gives intervals that are too narrow.

   Runs declustering (Smith & Weissman 1994): two exceedances belong to the same cluster if
   fewer than r observations below the threshold lie between them. Extremal index:
   θ̂ = n_c / n_u  ∈ (0, 1], and 1/θ̂ ≈ the mean cluster size (θ = 1 means no clustering).

Reference: Coles (2001), "An Introduction to Statistical Modeling of Extreme Values", ch. 4-5.
"""

from __future__ import annotations

import argparse
import sys
from dataclasses import dataclass, field

import numpy as np
from scipy.stats import genpareto

# The default Windows console (cp1252) cannot print the symbols ξ, σ, ζ.
if hasattr(sys.stdout, "reconfigure"):
    sys.stdout.reconfigure(encoding="utf-8")

TARGETS = [0.99, 0.999, 0.9999, 0.99999]
MIN_CLUSTERS = 30  # below this, the EVT extrapolation is not trusted (a rule of thumb)


@dataclass
class GpdFit:
    u: float        # threshold (ns)
    xi: float       # shape ξ
    sigma: float    # scale σ (ns)
    zeta_u: float   # P(X > u)
    n: int          # number of samples
    n_u: int        # number of samples above the threshold


@dataclass
class Clusters:
    n_clusters: int
    theta: float              # extremal index θ̂ = n_c / n_u
    maxima: np.ndarray        # maximum of each cluster
    spans: np.ndarray         # number of observations each cluster covers


@dataclass
class EvtReport:
    fit: GpdFit
    clusters: Clusters
    estimates: dict[float, float]
    ci: dict[float, tuple[float, float]] = field(default_factory=dict)
    warnings: list[str] = field(default_factory=list)


# ------------------------------------------------------------------------------- I/O

def load_raw(path: str) -> np.ndarray:
    """Read the raw CSV written by open_loop --raw-out. The last column is latency_ns; rows are
    already sorted by intended send time."""
    d = np.loadtxt(path, delimiter=",", skiprows=1, dtype=np.float64, ndmin=2)
    return d[:, -1]


# ------------------------------------------------------------------------------- GPD core

def fit_gpd(samples: np.ndarray, tail_fraction: float = 0.05) -> GpdFit:
    """Peaks over threshold: u = the (1 - tail_fraction) quantile; fit a GPD to the excesses by MLE."""
    x = np.asarray(samples, dtype=np.float64)
    n = x.size
    u = float(np.quantile(x, 1.0 - tail_fraction))
    excess = x[x > u] - u                     # y_i = x_i - u  (> 0)
    n_u = excess.size
    if n_u < 30:
        raise ValueError(f"Too few points above the threshold ({n_u}); use more samples or a larger tail_fraction.")
    xi, _loc, sigma = genpareto.fit(excess, floc=0.0)  # MLE, scipy: c ≡ ξ
    return GpdFit(u=u, xi=float(xi), sigma=float(sigma), zeta_u=n_u / n, n=n, n_u=n_u)


def gpd_quantile(fit: GpdFit, p: float) -> float:
    """x_p = u + (σ/ξ)·[((1-p)/ζ_u)^(-ξ) - 1]   (or the log form when ξ ≈ 0)."""
    tail_prob = 1.0 - p
    if tail_prob >= fit.zeta_u:
        raise ValueError(f"p={p} is not in the fitted tail (need 1-p < ζ_u={fit.zeta_u:.4g}).")
    ratio = tail_prob / fit.zeta_u
    if abs(fit.xi) < 1e-9:
        return fit.u - fit.sigma * np.log(ratio)
    return fit.u + (fit.sigma / fit.xi) * (ratio ** (-fit.xi) - 1.0)


# ------------------------------------------------------------------------------- dependence

def decluster_runs(x: np.ndarray, u: float, run_gap: int = 100) -> Clusters:
    """Runs declustering: exceedances fewer than run_gap observations apart form one cluster.

    x must be in TIME ORDER (open_loop sorts its raw output by intended send time).
    """
    idx = np.flatnonzero(x > u)
    if idx.size == 0:
        return Clusters(0, float("nan"), np.empty(0), np.empty(0))
    # A cluster ends where two consecutive exceedances are at least run_gap apart.
    breaks = np.flatnonzero(np.diff(idx) >= run_gap) + 1
    groups = np.split(idx, breaks)
    maxima = np.array([x[g].max() for g in groups])
    spans = np.array([g[-1] - g[0] + 1 for g in groups])
    return Clusters(len(groups), len(groups) / idx.size, maxima, spans)


def block_bootstrap_ci(x: np.ndarray, ps: list[float], tail_fraction: float, block_len: int,
                       n_boot: int = 200, alpha: float = 0.05, seed: int = 0) -> dict[float, tuple[float, float]]:
    """Moving-block bootstrap (Künsch 1989): join randomly chosen consecutive blocks of length block_len.

    A block longer than a cluster resamples each stall WHOLE, so the dependence structure survives.
    CI = the [α/2, 1-α/2] percentiles of the x_p estimates over the bootstrap samples.
    """
    rng = np.random.default_rng(seed)
    n = x.size
    block_len = int(min(max(block_len, 1), n))
    n_blocks = int(np.ceil(n / block_len))
    est = {p: [] for p in ps}
    for _ in range(n_boot):
        starts = rng.integers(0, n - block_len + 1, size=n_blocks)
        xb = np.concatenate([x[s:s + block_len] for s in starts])[:n]
        try:
            fb = fit_gpd(xb, tail_fraction)
        except ValueError:
            continue
        for p in ps:
            if 1 - p < fb.zeta_u:
                est[p].append(gpd_quantile(fb, p))
    lo, hi = 100 * alpha / 2, 100 * (1 - alpha / 2)
    return {p: (float(np.percentile(v, lo)), float(np.percentile(v, hi))) for p, v in est.items() if v}


# ------------------------------------------------------------------------------- threshold diagnostics

def mean_residual_life(x: np.ndarray, thresholds: np.ndarray) -> np.ndarray:
    """e(u) = E[X - u | X > u]. For a GPD tail, e(u) = (σ_u0 + ξ·u)/(1 - ξ): LINEAR in u.
    Pick u where the plot starts to be straight."""
    return np.array([np.mean(x[x > u] - u) if np.any(x > u) else np.nan for u in thresholds])


def shape_stability(x: np.ndarray, tail_fractions: np.ndarray) -> np.ndarray:
    """ξ̂ at each threshold. If the GPD holds above u0, ξ stays the same for every u > u0:
    pick a threshold in the region where ξ is stable."""
    out = []
    for f in tail_fractions:
        try:
            out.append(fit_gpd(x, float(f)).xi)
        except ValueError:
            out.append(np.nan)
    return np.array(out)


# ------------------------------------------------------------------------------- pipeline

def analyze(x: np.ndarray, tail_fraction: float = 0.05, run_gap: int = 100,
            n_boot: int = 200, ps: list[float] | None = None) -> EvtReport:
    ps = ps or TARGETS
    fit = fit_gpd(x, tail_fraction)
    cl = decluster_runs(x, fit.u, run_gap)
    estimates = {p: gpd_quantile(fit, p) for p in ps if 1 - p < fit.zeta_u}
    rep = EvtReport(fit=fit, clusters=cl, estimates=estimates)

    if cl.n_clusters < MIN_CLUSTERS:
        rep.warnings.append(
            f"only {cl.n_clusters} independent extreme events (< {MIN_CLUSTERS}): the sample is too dense in "
            f"time, do NOT trust the extrapolation. Sample more sparsely over a longer period.")
    if n_boot > 0:
        # Blocks twice as long as the longest cluster, so a stall is never cut in half.
        block = int(max(2 * (cl.spans.max() if cl.spans.size else 1), run_gap, x.size // 50))
        rep.ci = block_bootstrap_ci(x, list(estimates), tail_fraction, block, n_boot)
    return rep


def describe(fit: GpdFit) -> str:
    kind = "heavy tail" if fit.xi > 0.05 else ("bounded tail" if fit.xi < -0.05 else "≈ exponential")
    s = (f"u = {fit.u/1e6:.3f} ms | ξ = {fit.xi:+.4f} ({kind}) | σ = {fit.sigma/1e6:.3f} ms | "
         f"ζ_u = {fit.zeta_u:.4f} ({fit.n_u}/{fit.n})")
    if fit.xi < 0:
        s += f" | x_max = u - σ/ξ = {(fit.u - fit.sigma / fit.xi)/1e6:.3f} ms"
    return s


def print_report(rep: EvtReport, x: np.ndarray, label: str = "") -> None:
    print(f"[EVT{(' ' + label) if label else ''}] n = {x.size} samples")
    print("  " + describe(rep.fit))
    print(f"  independent clusters n_c = {rep.clusters.n_clusters}, extremal index θ̂ = {rep.clusters.theta:.4f} "
          f"(mean cluster size ≈ {1/rep.clusters.theta:.0f})")
    for p, est in rep.estimates.items():
        emp = np.quantile(x, p) if (1 - p) * x.size >= 1 else float("nan")
        ci = rep.ci.get(p)
        ci_s = f" [95% CI {ci[0]/1e6:8.2f} – {ci[1]/1e6:8.2f}]" if ci else ""
        print(f"  p{p*100:<8g}: GPD = {est/1e6:9.3f} ms{ci_s} | empirical = {emp/1e6:9.3f} ms")
    for w in rep.warnings:
        print("  WARNING: " + w)


def main() -> None:
    ap = argparse.ArgumentParser(description="Fit a GPD to the latency tail and estimate extreme percentiles")
    ap.add_argument("raw_csv", help="raw CSV written by open_loop --raw-out")
    ap.add_argument("--sample-size", type=int, default=10_000, help="use only the first N samples")
    ap.add_argument("--tail-fraction", type=float, default=0.05, help="top share of the data used as the tail")
    ap.add_argument("--run-gap", type=int, default=100, help="the r parameter of runs declustering")
    ap.add_argument("--bootstrap", type=int, default=200, help="number of block-bootstrap rounds (0 = off)")
    args = ap.parse_args()

    x = load_raw(args.raw_csv)[: args.sample_size]
    print_report(analyze(x, args.tail_fraction, args.run_gap, args.bootstrap), x)


if __name__ == "__main__":
    main()
