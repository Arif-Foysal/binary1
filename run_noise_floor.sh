#!/bin/bash
# Noise floor test: run the same configuration (32MB, w=7) 10 times
# to measure run-to-run variance under controlled conditions.
BENCH=/mnt/files/Developer/binary-search1/src/bench
RESULTS=/mnt/files/Developer/binary-search1/results
mkdir -p "$RESULTS"

echo "=== Noise Floor Test ==="
echo "Running 32MB w=7 baseline vs wf_7, 10 reps, 10 iterations"
echo ""

for i in $(seq 1 10); do
    echo "--- Iteration $i/10 ---"
    $BENCH 4194304 200000 "7" 10 0 2>/dev/null > "$RESULTS/noise_floor_$i.json"
    # Extract key numbers
    python3 -c "
import json
with open('$RESULTS/noise_floor_$i.json') as f:
    d = json.load(f)
base = d['variants'][0]['median_ns']
wf = d['variants'][1]['median_ns']
speedup = d['variants'][1]['speedup_pct']
print(f'  baseline={base:.0f}ns  wf_7={wf:.0f}ns  speedup={speedup:+.1f}%  freq_cv={d[\"freq_stability_cv_pct\"]:.2f}%')
"
done

echo ""
echo "=== Aggregating across all 10 iterations ==="
python3 << 'PYEOF'
import json, statistics

baselines = []
wfs = []
speedups = []

for i in range(1, 11):
    with open(f"/mnt/files/Developer/binary-search1/results/noise_floor_{i}.json") as f:
        d = json.load(f)
    base = d['variants'][0]['median_ns']
    wf = d['variants'][1]['median_ns']
    spd = d['variants'][1]['speedup_pct']
    baselines.append(base)
    wfs.append(wf)
    speedups.append(spd)

print(f"Baseline:  mean={statistics.mean(baselines):.1f}ns  stddev={statistics.stdev(baselines):.1f}ns  "
      f"range=[{min(baselines):.0f}, {max(baselines):.0f}]  CV={statistics.stdev(baselines)/statistics.mean(baselines)*100:.2f}%")
print(f"WF_7:      mean={statistics.mean(wfs):.1f}ns  stddev={statistics.stdev(wfs):.1f}ns  "
      f"range=[{min(wfs):.0f}, {max(wfs):.0f}]  CV={statistics.stdev(wfs)/statistics.mean(wfs)*100:.2f}%")
print(f"Speedup:   mean={statistics.mean(speedups):.1f}%  stddev={statistics.stdev(speedups):.1f}%  "
      f"range=[{min(speedups):.1f}%, {max(speedups):.1f}%]")
print(f"")
print(f"Signal-to-noise: mean_speedup={statistics.mean(speedups):.1f}% / stddev={statistics.stdev(speedups):.1f}% = {statistics.mean(speedups)/statistics.stdev(speedups):.1f}x")
PYEOF
