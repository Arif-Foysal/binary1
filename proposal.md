# Wavefront Bucketing: Exploiting Memory-Level Parallelism to Break Binary Search's Latency Bound

**Author:** [Your name]
**Status:** Draft proposal — weekend-scale experiment
**Target:** Empirical falsification/confirmation, not a paper

## 1. Summary

Standard binary search on a large, cache-unfriendly array is bound by *latency*, not by comparison count: each probe address depends on the previous probe's result, so the CPU can never have more than one outstanding memory request in flight. Modern memory controllers can service many independent requests concurrently — a property called memory-level parallelism (MLP) — but binary search never exploits it. This proposal describes **Wavefront Bucketing**, a two-phase search that fires off several independent, non-adaptive probes at once to use that idle concurrency, then falls back to ordinary binary search inside the much smaller bucket that results. The goal is a falsifiable weekend experiment, not a publishable result: either some bucket width `w` measurably beats plain binary search on a big array, or it doesn't.

## 2. Problem Statement

### 2.1 The complexity model is blind to latency

Binary search on a sorted array of `n` elements does `log2(n)` comparisons in the worst case — a bound on the *count* of operations. That bound says nothing about *time*, because it implicitly assumes every comparison costs the same. On real hardware that assumption breaks down once `n` is large enough that the array no longer fits in cache (roughly the L2/L3 size, often tens of megabytes): most probes become cache misses, each costing on the order of 100–300 CPU cycles of pure wait while the data is fetched from main memory (DRAM latency).

### 2.2 The dependency chain prevents overlap

The deeper issue isn't that misses happen — it's that they happen *one at a time, with no overlap*. Binary search's recurrence is:

```
mid_i = (lo_i + hi_i) / 2
result_i = compare(array[mid_i], target)
lo_{i+1}, hi_{i+1} = update(lo_i, hi_i, result_i)
```

`mid_{i+1}` cannot be computed until `result_i` is known, and `result_i` cannot be known until `array[mid_i]` has actually arrived from memory. This is a strict serial dependency chain of length `log2(n)`. Even though the memory subsystem could, in principle, be working on several requests simultaneously, binary search structurally never gives it more than one request to work on.

### 2.3 Hardware has unused concurrency sitting idle

Out-of-order CPU cores track outstanding cache misses using a small number of hardware buffers (often called line-fill buffers, or LFBs) — typically on the order of 10–20 per core on common x86 chips. As long as fewer than that many independent loads are in flight, the memory subsystem can resolve them largely in parallel, so the *wall-clock* cost of N independent misses can be much closer to the cost of *one* miss than to N misses. Binary search, by construction, never uses more than one of those buffers at a time, leaving the rest of that capacity completely idle.

## 3. Proposed Approach

### 3.1 Mechanism

Split the search into two phases:

**Phase 1 — Wavefront (non-adaptive, parallel).** Choose a bucket width `w`. Issue `w − 1` independent reads simultaneously:

```
probe[i] = array[i * n / w]   for i = 1 .. w-1
```

None of these addresses depend on each other, so all `w − 1` loads can be issued back-to-back before any result is examined, letting the memory subsystem resolve them concurrently instead of sequentially. Once all results are back, a single pass over the `w − 1` probe values identifies which `n/w`-sized bucket contains the target.

**Phase 2 — Adaptive (sequential).** Run ordinary binary search inside that bucket. Because the bucket is roughly `w` times smaller than the original array, it is far more likely to already be cache-resident, so its remaining comparisons are cheap and the usual `log2(n)` analysis is no longer fighting cache misses.

### 3.2 Why this isn't just "more comparisons"

The total number of elements touched (`w − 1` in phase 1, plus `log2(n/w)` in phase 2) can exceed `log2(n)`. That is intentional and is the entire bet of this proposal: it trades a small amount of *extra work* for a large reduction in *wall-clock latency*, because the extra work in phase 1 is parallel rather than serial.

### 3.3 Choosing `w`

`w` should track the hardware's real concurrent-miss capacity (the LFB count or similar), not the cache-line size — that's the parameter most existing wide-fanout search structures (k-ary search trees, B-trees) tune for, but for a different reason (minimizing block transfers, a bandwidth concern, not a latency concern). This proposal treats `w` as an empirically-tuned constant, found by sweeping values rather than derived analytically, since the real LFB count and effective concurrency are machine-specific and not reliably documented per-SKU.

## 4. Hypothesis

For arrays significantly larger than L3 cache, there exists a bucket width `w*` (expected to be in the range of roughly 8–32, tracking typical line-fill-buffer counts) such that Wavefront Bucketing has lower median per-query latency than plain binary search, despite touching more total memory locations. The speedup should grow as the array size increases relative to cache, and should degrade or disappear once `w` exceeds the hardware's real concurrent-miss capacity, since beyond that point phase 1's probes stop overlapping and start queuing.

## 5. Experimental Plan

### 5.1 Setup
- Language: C, compiled with `-O2`, no auto-vectorization tricks that would obscure the memory-access pattern.
- Data: a sorted array of `int64`, sized well beyond L3 cache — 64M to 256M elements (512MB–2GB), to guarantee most probes are genuine DRAM accesses rather than cache hits.
- Query set: ~1,000,000 independently generated random targets, run in randomized order per trial to avoid any unintended sequential locality from the query stream itself.

### 5.2 Implementation variants
1. **Baseline** — standard recursive/iterative binary search.
2. **Wavefront(w)** — phase 1 implemented with explicit prefetch intrinsics (e.g. `__builtin_prefetch`) issued for all `w − 1` probe addresses *before* any result is read, followed by a comparison pass, followed by standard binary search on the resulting bucket. Sweep `w ∈ {2, 4, 8, 16, 32, 64}`.

### 5.3 Metrics
- Median and p99 wall-clock latency per query (microbenchmark timing, not just total throughput, since the claim is about per-query tail latency).
- Hardware counters via `perf stat -e cache-misses,cycles,instructions` to separately confirm whether cycles-per-query actually drop even when instructions-per-query rise.

### 5.4 Success / failure criteria
- **Confirms the idea:** some `w` in the swept range beats baseline median latency by a measurable margin (target: >15%, to be clearly outside noise), and the cycles-per-query metric drops even though more memory locations are touched — directly evidencing latency-hiding rather than an artifact of compiler optimization.
- **Falsifies the idea:** no `w` beats baseline, or any apparent speedup disappears under `perf stat` cycle counting (suggesting a measurement artifact rather than real overlap).
- **Partially confirms / scopes the idea:** speedup exists but only for a narrow array-size range, or only on specific hardware — still useful, but narrows the claim from "general technique" to "technique for X conditions."

## 6. Risks and Limitations

- **Bandwidth/cache-pollution cost.** Phase 1 always touches `w − 1` cache lines even though only one of them is actually useful to the query — this is a deliberate trade of bandwidth for latency, and is a bad trade under bandwidth pressure or heavy cache contention.
- **Contention under concurrency.** If many threads run this simultaneously, everyone issuing wide non-adaptive bursts at once can oversubscribe the very memory-controller concurrency the technique depends on, collapsing the expected overlap back toward serial latency. The single-threaded experiment in Section 5 will not detect this — it would need a follow-up multi-threaded variant.
- **No benefit when already cache-resident.** For arrays that fit in L2/L3, there is no latency to hide, so the extra phase-1 work is pure overhead with no offsetting gain.
- **Machine-specific tuning.** The optimal `w` is tied to undocumented or poorly documented hardware parameters (LFB count, memory controller queue depth) and may not transfer cleanly across CPU generations or vendors.

## 7. Related Work and Honest Novelty

This is a direct descendant of k-ary search trees and wide-fanout B-tree-style nodes — Brodal & Fagerberg's work on cache-oblivious search trees already studies fanout choices motivated by minimizing memory-block transfers. The novel piece in this proposal is narrow and specific: choosing the branching factor to match the hardware's *concurrent-outstanding-miss* limit (a latency-hiding target) rather than the cache-line size (a bandwidth target), and using a genuinely flat, simultaneously-issued probe burst rather than a recursive multi-level tree structure. This proposal does not claim a new asymptotic result — it claims a specific, falsifiable constant-factor latency win under specific hardware conditions.

## 8. Timeline (single weekend)

- **Hour 0–2:** Implement baseline binary search and timing harness; confirm stable, low-noise timing methodology on the target machine.
- **Hour 2–5:** Implement Wavefront(w) with explicit prefetching; verify correctness against baseline on small arrays before measuring performance.
- **Hour 5–8:** Sweep `w` and array sizes; collect latency and `perf stat` data.
- **Hour 8–10:** Analyze results against the success/failure criteria in Section 5.4; write up findings (confirmed / falsified / scoped).

## 9. Future Work (if confirmed)

- Multi-threaded contention study (Risk #2 above).
- Recursive wavefronts (apply the same two-phase idea inside phase 2's bucket, rather than falling back to plain binary search).
- Auto-tuning `w` at runtime via a short hardware micro-benchmark at program startup, rather than a hardcoded constant.
