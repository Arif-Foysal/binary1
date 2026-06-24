#!/bin/bash
BENCH=/mnt/files/Developer/binary-search1/src/bench
RESULTS=/mnt/files/Developer/binary-search1/results
mkdir -p "$RESULTS"

echo "=== Final Comprehensive Benchmark ==="
echo "Hardware: $(lscpu | grep 'Model name' | sed 's/.*: *//')"
echo "L3: $(lscpu | grep 'L3' | head -1 | sed 's/.*: *//')"
echo ""

# Best w values from fine-grained sweep
W_VALUES="3,5,7,10,24"

for EXP in 20 22 24 25 26 27; do
    N=$((2**EXP))
    SIZE_MB=$((N * 8 / 1024 / 1024))
    echo "--- 2^${EXP} = ${N} elements (${SIZE_MB} MB) ---"
    $BENCH $N 200000 "$W_VALUES" 5 2>"$RESULTS/final_2${EXP}_stderr.txt" > "$RESULTS/final_2${EXP}.json"
    cat "$RESULTS/final_2${EXP}_stderr.txt"
    # Parse and display key results
    python3 -c "
import json
with open('$RESULTS/final_2${EXP}.json') as f:
    data = json.load(f)
base = data['variants'][0]['median_ns']
print(f'  Baseline: {base:.0f} ns')
for v in data['variants'][1:]:
    print(f'  {v[\"label\"]:>10}: {v[\"median_ns\"]:.0f} ns ({v[\"speedup_pct\"]:+.1f}%)')
"
    echo ""
done
echo "=== Final Benchmark Complete ==="
