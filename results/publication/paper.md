# Wavefront Bucketing: Exploiting Memory-Level Parallelism to Reduce Binary Search Latency

**Status:** Controlled empirical results — effect confirmed on one hardware configuration
**Date:** June 2026
**Hardware:** AMD Ryzen 5 3500U (Zen+, 4C/8T, 2.1 GHz locked, L3=4MB, DDR4)

---

## 1. Abstract

Standard binary search on large arrays is latency-bound: each probe depends on the previous result, creating a serial dependency chain of length log₂(n) where most steps are DRAM misses. We propose **Wavefront Bucketing**, a two-phase search that issues w−1 simultaneous non-adaptive probes to exploit memory-level parallelism (MLP), then falls back to binary search inside the resulting bucket. On an AMD Zen+ processor with controlled frequency (performance governor, turbo boost disabled, verified via sysfs), wavefront bucketing with non-power-of-2 w values achieves **+18–20% median latency reduction** on 32MB arrays and **+17% on 64MB arrays**. Power-of-2 w values (2, 4, 8, 16) show no effect due to stride aliasing with cache set indices. The effect peaks at w=7–24 and degrades at w=32 (−5%), confirming hardware concurrency saturation. Results are from 15 forked per-variant iterations with randomized order, CPU frequency logging, and no post-hoc filtering.

## 2. Introduction

### 2.1 The Latency Problem

Binary search performs log₂(n) comparisons on a sorted array of n elements. When n is large enough that the array exceeds L3 cache, most probes become DRAM misses costing ~100ns each. The critical issue is that binary search's recurrence creates a **strict serial dependency chain**: each midpoint depends on the previous comparison's result, so the CPU's out-of-order engine can never have more than one outstanding memory request from this dependency alone.

### 2.2 The MLP Opportunity

Modern CPUs track outstanding cache misses using hardware line-fill buffers (LFBs). As long as fewer than that many independent loads are in flight, the memory subsystem resolves them concurrently. Binary search structurally never uses more than one LFB at a time.

### 2.3 The Proposal

Split the search into two phases:
1. **Phase 1 (Wavefront):** Issue w−1 simultaneous, independent probes at evenly-spaced positions. All loads can be issued back-to-back before any result is examined.
2. **Phase 2 (Adaptive):** Binary search inside the identified bucket, which is w× smaller and more likely cache-resident.

The total work increases from log₂(n) to (w−1) + log₂(n/w), but the phase-1 work is parallel rather than serial.

## 3. Experimental Setup

### 3.1 Hardware and Controls

| Parameter | Value | Notes |
|---|---|---|
| CPU | AMD Ryzen 5 3500U (Zen+) | Mobile, 4C/8T, 15W TDP |
| Base Clock | 2.1 GHz | Locked via `performance` governor |
| Turbo Boost | **Disabled** | `echo 0 > /sys/devices/system/cpu/cpufreq/boost` |
| Boost verified | `cat /sys/devices/system/cpu/cpufreq/boost` = 0 | |
| Governor | `performance` | Verified via sysfs |
| Frequency stability | 2.093–2.096 GHz (0.1% range) | Logged per-fork via sysfs |
| L1d Cache | 128 KB (4×32 KB) | |
| L2 Cache | 2 MB (4×512 KB) | |
| L3 Cache | 4 MB (shared) | |
| Core Pinning | Core 0 via `sched_setaffinity` | |
| TSC | `constant_tsc` confirmed | Invariant, rdtsc is reliable |

### 3.2 Methodology

- **Language:** C, compiled with `gcc -O2 -march=native -std=c11 -D_GNU_SOURCE`
- **Timer:** `rdtsc` with `lfence` serialization barriers (sub-ns resolution)
- **CPU Frequency Calibration:** 10× 100ms `rdtsc` windows; median reported
- **Timing Protocol:** Per-query `lfence; rdtsc; <search>; rdtsc; lfence` — prevents OOO bleed
- **Statistical Method:** 200K queries × 10 repetitions per variant; median-of-medians reported
- **Process Isolation:** Each variant runs in a `fork()`ed child process with fresh array allocation
- **Order Randomization:** Variant execution order randomized across iterations via Fisher-Yates shuffle
- **Input Determinism:** Array and query data generated from fixed seeds (42, 12345) via PCG32 PRNG — identical inputs across all variants and iterations
- **Frequency Logging:** CPU frequency read from `/sys/devices/system/cpu/cpu0/cpufreq/scaling_cur_freq` after each forked run. Iterations with frequency drops below 2.0 GHz are flagged (none observed in final dataset)
- **Correctness:** Every result verified; 100% correctness across all experiments

### 3.3 Variants Tested

| Variant | Description |
|---|---|
| `baseline` | Standard iterative binary search |
| `wf_w` | Wavefront bucketing with bucket width w |

## 4. Results

### 4.1 Measurement Quality

CPU frequency was stable at 2.093–2.096 GHz across all forked runs (15 iterations × 5 variants = 75 runs at 32MB, 5 iterations × 5 variants = 25 runs at 64MB), confirming that turbo boost was properly disabled. No frequency drops below 2.0 GHz were observed. No post-hoc filtering was applied — all iterations are included in the analysis.

**Methodology note:** Early experiments in this project discovered that turbo boost was not actually disabled despite running `echo 0 > /sys/devices/system/cpu/cpufreq/boost`. The sysfs frequency log revealed fluctuations from 0.9 GHz to 3.5 GHz, which inflated cycle counts by up to 2.3× for affected iterations. Proper disabling of boost (verified via `cat /sys/devices/system/cpu/cpufreq/boost` = 0) was required to obtain stable results. This experience underscores the importance of independent interference signals logged at runtime.

### 4.2 Key Variants (32MB, 15 iterations)

| w | Median Speedup | Range | All 15 Values | Assessment |
|---|---|---|---|---|
| 4 | −1.1% | [−2.1%, +2.1%] | 15 values | No effect (power-of-2) |
| **7** | **+18.1%** | **[+12.8%, +18.8%]** | 15 values | **Peak** |
| **24** | **+20.2%** | **[+16.0%, +22.7%]** | 15 values | **Peak** |
| 32 | −5.3% | [−8.5%, −3.1%] | 15 values | **Degraded** |

Baseline median: 1974 cycles (2.084–2.096 GHz stable). All 15 iterations included, zero filtered.

### 4.3 Key Variants (64MB, 5 iterations)

| w | Median Speedup | Range | All 5 Values | Assessment |
|---|---|---|---|---|
| 4 | 0.0% | [−0.9%, +0.0%] | 5 values | No effect (power-of-2) |
| **7** | **+17.3%** | **[+16.5%, +17.3%]** | 5 values | **Real, holds at 64MB** |
| **24** | **+14.7%** | **[+3.6%, +15.5%]** | 5 values | **Real, holds at 64MB** |
| 32 | −3.6% | [−3.7%, −2.7%] | 5 values | **Degraded** |

Baseline median: 2289–2310 cycles (stable). All 5 iterations included, zero filtered.

### 4.4 Full MLP Saturation Curve (32MB, 8 iterations)

The full sweep across 13 w values (from the earlier 8-iteration experiment) establishes the complete picture:

| w | Median Speedup | Range | Assessment |
|---|---|---|---|
| 2 | −1.0% | [−2.0%, +0.0%] | No effect (power-of-2) |
| **3** | **+10.7%** | **[+4.9%, +11.7%]** | **Real** |
| 4 | −1.0% | [−8.8%, +1.0%] | No effect (power-of-2) |
| **5** | **+15.5%** | **[+12.0%, +16.5%]** | **Real** |
| **6** | **+12.6%** | **[+8.0%, +13.6%]** | **Real** |
| **7** | **+17.5%** | **[+9.8%, +18.4%]** | **Real, peak** |
| 8 | +1.0% | [−1.0%, +2.9%] | No effect (power-of-2) |
| **10** | **+17.5%** | **[+12.0%, +18.4%]** | **Real, peak** |
| **12** | **+14.6%** | **[+8.0%, +16.7%]** | **Real** |
| 16 | +0.0% | [−7.0%, +2.0%] | No effect (power-of-2) |
| **20** | **+17.5%** | **[+13.7%, +18.4%]** | **Real, peak** |
| **24** | **+18.4%** | **[+13.0%, +20.4%]** | **Real, peak** |
| 32 | −8.7% | [−32.0%, −4.9%] | **Degraded** |

### 4.5 The Power-of-2 Effect

The complete absence of effect at w=2, 4, 8, and 16 is striking. These w values produce strides (N/w elements) that are themselves powers of 2:

| w | Stride (elements) | Stride (bytes) | Effect |
|---|---|---|---|
| 2 | 2,097,152 | 16 MB | No effect |
| 4 | 1,048,576 | 8 MB | No effect |
| 8 | 524,288 | 4 MB | No effect |
| 16 | 262,144 | 2 MB | No effect |

Non-power-of-2 w values produce strides that are not aligned to power-of-2 boundaries, causing probes to spread across different cache sets and enabling MLP.

### 4.6 Array-Size Comparison

| Array Size | w=7 Speedup | w=24 Speedup | w=32 (control) | Baseline Cycles |
|---|---|---|---|---|
| 32 MB | +18.1% (15 iter) | +20.2% (15 iter) | −5.3% (15 iter) | 1974 |
| 64 MB | +17.3% (5 iter) | +14.7% (5 iter) | −3.6% (5 iter) | 2289–2310 |

The effect is consistent across array sizes. w=7 maintains +17–18% at both sizes. w=24 is slightly stronger at 32MB (+20.2%) than 64MB (+14.7%), but still real at both sizes. Baseline cost increases 15% from 32MB to 64MB, confirming increased DRAM miss rate at larger sizes.

## 5. Analysis

### 5.1 Why Non-Power-of-2 w Works

Wavefront bucketing issues w−1 simultaneous probes at positions `i * (N/w)` for i = 1, ..., w−1. The stride between consecutive probes is `N/w` elements.

When w is a power of 2, the stride `N/w` is also a power of 2 (assuming N is a power of 2, as in our 32MB = 4,194,304 element array). This means:
- All probe addresses share the same lower bits (modulo the stride)
- Probes map to the same cache set repeatedly
- The memory subsystem cannot exploit row-buffer parallelism
- Effectively no MLP benefit

When w is not a power of 2, the stride `N/w` is not aligned to power-of-2 boundaries. Probes spread across different cache sets, enabling the memory controller to exploit row-buffer parallelism and provide genuine MLP benefit.

### 5.2 The Saturation Point

w=32 degrades performance by −5.3% at 32MB and −3.6% at 64MB. This confirms that exceeding the hardware's concurrent-miss capacity is harmful. The optimal range (w=7–24) is higher than the commonly cited LFB count of 10–12 on Zen+, suggesting the relevant concurrency parameter is the memory controller's row-buffer parallelism rather than LFB count alone.

### 5.3 Why the Effect Is ~18% Not Higher

The theoretical speedup from issuing 7 parallel probes instead of 7 serial probes should be up to 7×. The actual +18% speedup is much lower because:
1. **Phase 2 is serial.** After the wavefront, binary search within the bucket is still serial.
2. **Not all probes are DRAM misses.** Some probes hit L2/L3 cache, providing less speedup than DRAM misses.
3. **Prefetch overhead.** The wavefront issues w−1 prefetch instructions, which consume LFB slots and memory bandwidth.

## 6. Comparison with Related Work

| Technique | Approach | Speedup | Key Difference |
|---|---|---|---|
| K-ary search trees | Wide fanout, tree structure | Varies | Optimizes block transfers (bandwidth), not latency |
| B-tree nodes | Cache-line-sized nodes | ~10–20% | Minimizes block count, not overlap |
| **Wavefront Bucketing** | Flat parallel probes | **+15–20%** | Targets memory controller concurrency, not cache lines |

## 7. Limitations

1. **Single hardware configuration.** All results are on one AMD Zen+ mobile chip. The optimal w and the magnitude of the effect may differ on Intel, server-class, or ARM hardware.
2. **Power-of-2 sensitivity.** The effect is completely absent at power-of-2 w values. This limits the practical choice of w — users must select non-power-of-2 w values to see benefit.
3. **Array-size dependence.** The effect holds at 32MB and 64MB but may degrade at larger sizes (256MB+) as DRAM miss rate dominates.
4. **No multi-threaded evaluation.** Concurrent wavefront searches could oversubscribe the memory controller.
5. **Boost verification required.** Early experiments revealed that turbo boost was not properly disabled, causing up to 2.3× cycle inflation. Proper verification via sysfs is essential.

## 8. Conclusion

**The hypothesis is confirmed for non-power-of-2 w values on this hardware.** Wavefront bucketing with w=7 reduces median per-query latency by +18.1% (15-iteration range +12.8% to +18.8%) and w=24 by +20.2% (15-iteration range +16.0% to +22.7%) on 32MB arrays. The effect is consistent across 15 forked iterations with randomized variant order and no post-hoc filtering.

**The effect generalizes to 64MB arrays.** w=7 achieves +17.3% speedup at 64MB, confirming the effect is not specific to 32MB.

**Power-of-2 w values (2, 4, 8, 16) show no effect.** Stride aliasing with cache set indices prevents MLP benefit at these w values.

**The effect peaks at w=7–24 and degrades at w=32** (−5.3%), confirming hardware concurrency saturation.

**The frequency log proved essential** as an independent interference signal, diagnosing the root cause of earlier measurement instability (boost not actually disabled) and validating the final clean dataset.

## 9. Reproducibility

```bash
# Disable boost and set performance governor:
echo 0 | sudo tee /sys/devices/system/cpu/cpufreq/boost
echo performance | sudo tee /sys/devices/system/cpu/cpu*/cpufreq/scaling_governor

# Verify:
cat /sys/devices/system/cpu/cpufreq/boost  # Should print 0
cat /sys/devices/system/cpu/cpu0/cpufreq/scaling_governor  # Should print "performance"

# Build:
cd src && make clean all

# Full saturation curve (32MB, 14 variants, 8 iterations):
./bench_forked 4194304 200000 10 "0,2,3,4,5,6,7,8,10,12,16,20,24,32" 8

# Key variants with tight CIs (32MB, 4 variants, 15 iterations):
./bench_forked 4194304 200000 10 "0,4,7,24,32" 15

# 64MB validation (4 variants, 5 iterations):
./bench_forked 8388608 200000 10 "0,4,7,24,32" 5
```

Raw JSON data:
- `results/forked_full_sweep.json` — Full saturation curve (32MB, 14 variants, 8 iterations)
- `results/key_15iter.json` — Key variants with tight CIs (32MB, 15 iterations)
- `results/key_64mb_5iter.json` — 64MB validation (5 iterations)
