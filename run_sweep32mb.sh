#!/bin/bash
# Full w-sweep at 32MB with variance reporting (10 reps)
BENCH=/mnt/files/Developer/binary-search1/src/bench
RESULTS=/mnt/files/Developer/binary-search1/results
mkdir -p "$RESULTS"

echo "=== Full w-sweep at 32MB, 10 reps, pinned to core 0 ==="
$BENCH 4194304 200000 "2,3,4,5,6,7,8,10,12,16,20,24,32" 10 0 2>"$RESULTS/sweep32mb_stderr.txt" > "$RESULTS/sweep32mb_controlled.json"
cat "$RESULTS/sweep32mb_stderr.txt"

python3 << 'PYEOF'
import json
with open("/mnt/files/Developer/binary-search1/results/sweep32mb_controlled.json") as f:
    d = json.load(f)
base = d['variants'][0]['median_ns']
print(f"\nBaseline: {base:.0f} ns (freq_cv={d['freq_stability_cv_pct']:.2f}%)")
print(f"{'Variant':>12} {'Median':>8} {'Min':>8} {'Max':>8} {'StdDev':>8} {'Speedup':>8} {'Range':>16}")
print("-" * 80)
for v in d['variants']:
    spd = v['speedup_pct']
    rng = f"[{v['speedup_range'][0]:+.1f}, {v['speedup_range'][1]:+.1f}]"
    print(f"{v['label']:>12} {v['median_ns']:>7.0f}ns {v['min_ns']:>7.0f}ns {v['max_ns']:>7.0f}ns {v['stddev_ns']:>7.1f}ns {spd:>+7.1f}% {rng:>16}")
PYEOF
