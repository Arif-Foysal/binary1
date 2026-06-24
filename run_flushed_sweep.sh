#!/bin/bash
BENCH=/mnt/files/Developer/binary-search1/src/bench
RESULTS=/mnt/files/Developer/binary-search1/results
mkdir -p "$RESULTS"

echo "=== Flushed + Warm Sweep ==="
for EXP in 20 22 24 25 26 27; do
    N=$((2**EXP))
    SIZE_MB=$((N * 8 / 1024 / 1024))
    echo "--- 2^${EXP} = ${N} elements (${SIZE_MB} MB) ---"
    $BENCH $N 100000 "2,4,8,16,32" 3 2>"$RESULTS/flushed_2${EXP}_stderr.txt" > "$RESULTS/flushed_2${EXP}.json"
    cat "$RESULTS/flushed_2${EXP}_stderr.txt"
    echo ""
done
echo "=== Done ==="
