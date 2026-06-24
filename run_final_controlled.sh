#!/bin/bash
# Full array-size sweep with variance reporting (10 reps)
BENCH=/mnt/files/Developer/binary-search1/src/bench
RESULTS=/mnt/files/Developer/binary-search1/results
mkdir -p "$RESULTS"

echo "=== Full array-size sweep, 10 reps, pinned to core 0 ==="
echo ""

for EXP in 20 22 24 25 26 27; do
    N=$((2**EXP))
    SIZE_MB=$((N * 8 / 1024 / 1024))
    echo "--- 2^${EXP} = ${N} elements (${SIZE_MB} MB) ---"
    $BENCH $N 200000 "3,5,7,10,24" 10 0 2>"$RESULTS/final_controlled_2${EXP}_stderr.txt" > "$RESULTS/final_controlled_2${EXP}.json"
    cat "$RESULTS/final_controlled_2${EXP}_stderr.txt"
    python3 -c "
import json
with open('$RESULTS/final_controlled_2${EXP}.json') as f:
    d = json.load(f)
base = d['variants'][0]['median_ns']
print(f'  Baseline: {base:.0f} ns (CV={d[\"freq_stability_cv_pct\"]:.2f}%)')
for v in d['variants'][1:]:
    print(f'  {v[\"label\"]:>10}: {v[\"median_ns\"]:.0f} ns ({v[\"speedup_pct\"]:+.1f}%) [{v[\"speedup_range\"][0]:+.1f}, {v[\"speedup_range\"][1]:+.1f}] std={v[\"stddev_ns\"]:.1f}ns')
"
    echo ""
done
echo "=== Array-size sweep complete ==="
