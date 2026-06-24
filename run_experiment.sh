#!/bin/bash
# Phase 1: Array size sweep
# Tests: 1M, 4M, 16M, 32M, 64M, 128M elements
# w values: 2, 4, 8, 16, 32
# 200K queries per variant for statistical stability

BENCH=/mnt/files/Developer/binary-search1/src/bench
RESULTS=/mnt/files/Developer/binary-search1/results
mkdir -p "$RESULTS"

echo "=== Phase 1: Array Size Sweep ==="
echo "Hardware: $(lscpu | grep 'Model name' | sed 's/.*: *//')"
echo "L3 Cache: $(lscpu | grep 'L3' | head -1)"
echo ""

for EXP in 20 22 24 25 26 27; do
    N=$((2**EXP))
    SIZE_MB=$((N * 8 / 1024 / 1024))
    echo "--- Array size: 2^${EXP} = ${N} elements (${SIZE_MB} MB) ---"
    $BENCH $N 200000 "2,4,8,16,32" > "$RESULTS/sweep_2${EXP}.json" 2>&1
    echo ""
done

echo "=== Phase 1 Complete ==="
