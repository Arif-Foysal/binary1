#!/bin/bash
# Run PMU counters for all search variants
# Usage: sudo ./run_perf.sh
# Saves output to ../results/perf_results.txt

cd "$(dirname "$0")"

OUT="../results/perf_results.txt"
N=4194304
Q=50000
R=2

echo "=== Wavefront Bucketing — PMU Counter Experiment ===" > "$OUT"
echo "N=$N, queries=$Q, reps=$R" >> "$OUT"
echo "" >> "$OUT"

for variant in "0:baseline" "7:wf_prefetch_7" "d7:wf_demand_7" "-2:eytzinger" "-1:branchless"; do
    v=$(echo "$variant" | cut -d: -f1)
    name=$(echo "$variant" | cut -d: -f2)

    echo "--- $name ---" >> "$OUT"
    perf stat -e instructions,cycles,cache-misses,cache-references \
                -e L1-dcache-load-misses,L1-dcache-loads,branch-misses \
                -e stalled-cycles-backend,stalled-cycles-frontend \
                taskset -c 0 ./bench_review "$N" "$Q" "$R" "$v" -- 1 \
        >> "$OUT" 2>&1
    echo "" >> "$OUT"
done

echo "Done. Results saved to $OUT"
