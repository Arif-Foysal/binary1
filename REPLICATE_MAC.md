# Wavefront Bucketing — macOS Replication Guide

**Purpose:** Reproduce the wavefront bucketing experiments on a Mac (Intel or Apple Silicon) to verify cross-platform generalizability.

**Prerequisites:**
- macOS 13 (Ventura) or later
- Xcode Command Line Tools (`xcode-select --install`)
- Python 3.9+ with `numpy`, `scipy`, `matplotlib`
- Check CPU: `sysctl -n machdep.cpu.brand_string` (Intel) or `sysctl -n hw.optional.arm64` (Apple Silicon)

---

## Step 1: Build the Portable Benchmarks

The source uses `#ifdef __APPLE__` guards. Build with:

```bash
cd /path/to/binary-search1/src

# Choose flags based on architecture
if [ "$(uname -m)" = "arm64" ]; then
    ARCH="-mcpu=native"
else
    ARCH="-march=native"
fi

# Build all targets
clang -O2 $ARCH -Wall -Wextra -std=c11 -lm \
    -o bench_review bench_review.c baseline.c wavefront.c eytzinger.c \
    -D_GNU_SOURCE  # no-op on macOS, harmless

clang -O2 $ARCH -Wall -Wextra -std=c11 -lm \
    -o bench_alignment bench_alignment.c baseline.c wavefront.c eytzinger.c \
    -D_GNU_SOURCE
```

Expected: two binaries `bench_review` and `bench_alignment`.

### Expected Warnings (safe to ignore):
- `'sched_setaffinity' is only available on macOS 14.0 or newer` — on Apple Silicon, core pinning is a hint, not guaranteed. The binary will still run.
- `'MAP_HUGETLB' is not defined` — huge page test is Linux-only, will be skipped at runtime.

---

## Step 2: Verify Core Pinning Works

Apple Silicon cannot pin to a specific core the same way Linux does. The `pthread_setaffinity_np` call is available on macOS 14+ but is only a **hint** to the scheduler.

To verify isolation quality:

```bash
# Run a quick sanity check (10 reps of w=7, 32MB, 100K queries)
./bench_review baseline 0 wav_prefetch 7 eytzinger 0 -- 100000 3

# Check the per-iteration cycle counts. If stddev across 3 iterations
# is >10% of mean, the scheduler is migrating threads.
# In that case, set number of active cores:
sudo nvram boot-args="serverperfmode=1 $(nvram boot-args 2>/dev/null | sed 's/.*boot-args//')"  # reboot required
# Or use: caffeinate -dis utility to prevent sleep/boost interference
```

**On Intel Macs** with macOS 14+, `pthread_setaffinity_np` works reliably.

---

## Step 3: Reproduce Key Experiments

### 3a. Variant Comparison (Table 7 equivalent)

```bash
# 32 MB, 100K queries, 5 reps
./bench_review baseline 0 branchless 0 wav_prefetch 7 wav_prefetch 24 wav_demand 7 wav_demand 24 eytzinger 0 -- 100000 3
```

Expected output (Apple M-series example, exact values will differ):
```
baseline:      median=XXXX cyc
wav_prefetch7: median=YYYY cyc  (+XX.X%)
eytzinger:     median=ZZZZ cyc  (+XX.X%)
```

**Record the speedup percentages.** On Apple Silicon, DRAM latency is lower (~80-120ns vs ~100-140ns on Zen+), so absolute cycle counts will differ, but the *relative* speedup pattern should hold.

### 3b. Saturation Curve (Table 3 equivalent)

```bash
for w in 0 3 4 5 6 7 8 10 12 16 20 24 32; do
    ./bench_review baseline $w -- 100000 3
done
```

### 3c. Array Size Effect (Table 5 equivalent)

Create arrays of different sizes (requires changing `N` in source, or build a size-sweep binary):

```bash
# Quick: run at 16MB, 32MB, 64MB by editing N in bench_review.c
# Search for "N = 4194304" and replace with desired size, rebuild.
```

---

## Step 4: Statistical Analysis

After completing Step 3a, the raw JSON output can be analyzed:

```bash
python3 ../analysis/statistical_test.py review_comparison.json
```

This prints:
- **Mann-Whitney U p-values** (baseline vs each variant)
- **Bootstrap 95% CIs** for median speedup
- **Effect size** (Cohen's d / rank-biserial correlation)

If any variant shows p > 0.05, the result is not statistically significant on this platform.

---

## Step 5: What to Report

When you have results, paste the following into the paper discussion:

```
On Apple <Mx/Intel> (<CPU name>, <# cores>, <GB RAM>):
  Baseline median:  <N> cycles
  WF Prefetch w=7:  <N> cycles (+<X>%, p=<p-value>)
  Eytzinger:        <N> cycles (+<X>%)
  Power-of-2 blindness observed? Yes/No
  Optimal w range:  <min>--<max>
```

---

## Notes & Limitations

| Feature | Linux (Zen+) | macOS |
|---------|-------------|-------|
| Core pinning | `sched_setaffinity` (hard) | `pthread_setaffinity_np` (hint on AS, hard on Intel) |
| Frequency lock | `cpufreq` + `boost` sysfs | Not available (Apple power mgmt) |
| PMU counters | `perf_event_open` | Not available (requires System Trace) |
| Huge pages | `MAP_HUGETLB` + THP | Not available (Apple uses 16KB pages) |
| DRAM latency | ~100-140 ns | ~80-120 ns (M-series unified memory) |

**If speedup is absent or very different on macOS:**
1. Try increasing `N` to 64MB or 128MB — unified memory on Apple Silicon has higher bandwidth but may not show the same bank-level parallelism bottleneck.
2. Run with `caffeinate -dis` to prevent sleep/power transitions.
3. Report negative results honestly — null results on different architectures are valuable for the paper.

---

## Files

- `src/bench_review.c` — main benchmark (portable)
- `src/bench_alignment.c` — alignment/huge page test (huge pages skipped on macOS)
- `src/baseline.c`, `src/wavefront.c`, `src/eytzinger.c` — search implementations (no syscall deps)
- `analysis/statistical_test.py` — bootstrap CI + Mann-Whitney U
- `results/publication/wavefront-bucketing.tex` — LaTeX paper
