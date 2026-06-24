#!/usr/bin/env python3
"""Statistical tests for wavefront bucketing.

Usage:
    python3 statistical_test.py ../results/review_comparison.json

Output:
    - Median speedup per iteration (raw)
    - Sign test p-value (probability all N iterations show same direction by chance)
    - Bootstrap 95% CI for median across iterations
    - Effect size (rank-biserial correlation)
"""

import json
import sys
import numpy as np
from math import floor, ceil

def sign_test_p(n_successes, n_trials, p_success=0.5):
    """Exact binomial sign test p-value (two-sided).
    Returns probability of observing >= n_successes or <= n_failures.
    """
    from math import comb
    p = 0.0
    for k in range(n_successes, n_trials + 1):
        p += comb(n_trials, k) * (p_success ** k) * ((1 - p_success) ** (n_trials - k))
    # two-sided: double the one-sided tail
    return min(1.0, 2.0 * p)

def bootstrap_median_ci(values, n_resample=100_000, alpha=0.05):
    """Bootstrap CI for the median of per-iteration medians."""
    rng = np.random.default_rng(42)
    a = np.array(values)
    medians = np.sort(
        np.median(rng.choice(a, size=(len(a), n_resample), replace=True), axis=0)
    )
    lo = int(floor(n_resample * alpha / 2))
    hi = int(ceil(n_resample * (1 - alpha / 2))) - 1
    return float(medians[lo]), float(medians[hi])

def main():
    if len(sys.argv) < 2:
        print(f"Usage: {sys.argv[0]} <review_comparison.json>")
        sys.exit(1)

    with open(sys.argv[1]) as f:
        data = json.load(f)

    # Group by variant; each iteration gives one median latency
    from collections import defaultdict
    variant_medians = defaultdict(list)

    for record in data:
        v = record["variant"]
        w = record["w"]
        label = v if w == 0 else f"{v}_{w}"
        variant_medians[label].append(record["p50_cyc"])

    baseline_label = "baseline"
    if baseline_label not in variant_medians:
        print("ERROR: no baseline data found")
        sys.exit(1)

    baseline_medians = np.array(variant_medians[baseline_label])
    b_overall = np.median(baseline_medians)

    print(f"{'Variant':<25s} {'Reps':>4s} {'Med(cyc)':>8s} {'Speedup':>8s} "
          f"{'p(sign)':>8s} {'d':>6s} {'95% CI':>16s}")
    print("-" * 85)

    for label in sorted(variant_medians.keys()):
        if label == baseline_label:
            continue
        treated = np.array(variant_medians[label])
        n_reps = len(treated)
        t_overall = np.median(treated)
        speedup_pct = (b_overall - t_overall) / b_overall * 100

        # Sign test: how many reps show speedup vs baseline's median?
        n_faster = int(np.sum(treated < b_overall))
        n_slower = int(np.sum(treated > b_overall))
        # Exact ties ignored
        n_eff = n_faster + n_slower
        # p-value: probability that all or all-but-n_faster go in same direction by chance
        if n_faster > 0 and n_slower == 0:
            p_val = sign_test_p(n_faster, n_eff)
        elif n_slower > 0 and n_faster == 0:
            p_val = sign_test_p(n_slower, n_eff)
        else:
            n_extreme = max(n_faster, n_slower)
            p_val = sign_test_p(n_extreme, n_eff)

        # Bootstrap CI for median across iterations
        ci_lo, ci_hi = bootstrap_median_ci(treated)

        # Effect size: rank-biserial on the per-rep medians
        gt = sum(1 for ti in treated for bi in baseline_medians if ti < bi)
        lt = sum(1 for ti in treated for bi in baseline_medians if ti > bi)
        d = (gt - lt) / (len(treated) * len(baseline_medians))

        ci_str = f"[{ci_lo:.0f}, {ci_hi:.0f}]"
        p_str = f"{p_val:.2e}" if p_val > 1e-99 else "<1e-99"

        print(f"{label:<25s} {n_reps:>4d} {t_overall:>8.0f} {speedup_pct:>+7.1f}% "
              f"{p_str:>8s} {d:>+6.3f} {ci_str:>16s}")

    print()
    print(f"Baseline overall median: {b_overall:.0f}  (across {len(baseline_medians)} iterations)")
    print("p(sign)  →  exact binomial sign test (two-sided)")
    print("           probability that all iterations show effect by chance")
    print("d        →  rank-biserial correlation (+ = variant is faster)")

if __name__ == "__main__":
    main()
