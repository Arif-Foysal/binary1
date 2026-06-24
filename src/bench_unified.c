/*
 * bench_unified.c — Single-process experiment to resolve all open questions.
 *
 * Tests: w-sweep at 32MB + alignment test (w=4,8,16 at power-of-2 vs non-power-of-2)
 * All in one process, back-to-back, same conditions.
 */

#include "search.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <math.h>
#include <stdint.h>
#include <x86intrin.h>
#include <sched.h>
#include <unistd.h>

static inline uint64_t rdtsc_serialized(void) {
    _mm_lfence();
    uint64_t t = __rdtsc();
    _mm_lfence();
    return t;
}

static double cpu_freq_ghz = 0.0;

static void detect_cpu_freq(void) {
    double freqs[10];
    for (int trial = 0; trial < 10; trial++) {
        struct timespec ts_start, ts_end;
        clock_gettime(CLOCK_MONOTONIC, &ts_start);
        uint64_t tsc_start = __rdtsc();
        while (1) {
            clock_gettime(CLOCK_MONOTONIC, &ts_end);
            double elapsed = (double)(ts_end.tv_sec - ts_start.tv_sec) +
                             (double)(ts_end.tv_nsec - ts_start.tv_nsec) / 1e9;
            if (elapsed >= 0.1) break;
        }
        uint64_t tsc_end = __rdtsc();
        clock_gettime(CLOCK_MONOTONIC, &ts_end);
        double elapsed = (double)(ts_end.tv_sec - ts_start.tv_sec) +
                         (double)(ts_end.tv_nsec - ts_start.tv_nsec) / 1e9;
        freqs[trial] = (double)(tsc_end - tsc_start) / elapsed / 1e9;
    }
    for (int i = 1; i < 10; i++) {
        double key = freqs[i]; int j = i - 1;
        while (j >= 0 && freqs[j] > key) { freqs[j+1] = freqs[j]; j--; }
        freqs[j+1] = key;
    }
    cpu_freq_ghz = freqs[4];
}

typedef struct { uint64_t state; uint64_t inc; } pcg32_t;
static uint32_t pcg32_random(pcg32_t *rng) {
    uint64_t oldstate = rng->state;
    rng->state = oldstate * 6364136223846793005ULL + (rng->inc | 1);
    uint32_t xorshifted = (uint32_t)(((oldstate >> 18u) ^ oldstate) >> 27u);
    uint32_t rot = (uint32_t)(oldstate >> 59u);
    return (xorshifted >> rot) | (xorshifted << ((-rot) & 31));
}
static void pcg32_init(pcg32_t *rng, uint64_t seed) {
    rng->state = 0; rng->inc = (seed << 1u) | 1u;
    pcg32_random(rng); rng->state += seed; pcg32_random(rng);
}
static int cmp_uint64(const void *a, const void *b) {
    uint64_t va = *(const uint64_t *)a, vb = *(const uint64_t *)b;
    return (va > vb) - (va < vb);
}
static int cmp_int64(const void *a, const void *b) {
    int64_t va = *(const int64_t *)a, vb = *(const int64_t *)b;
    return (va > vb) - (va < vb);
}

/* Run one variant, return array of per-rep median cycles (caller frees) */
static uint64_t *run_variant(const int64_t *arr, size_t n,
                              const int64_t *queries, size_t n_queries,
                              int w, size_t n_reps) {
    uint64_t *medians = calloc(n_reps, sizeof(uint64_t));
    for (size_t rep = 0; rep < n_reps; rep++) {
        uint64_t *lats = malloc(n_queries * sizeof(uint64_t));
        for (size_t q = 0; q < n_queries; q++) {
            uint64_t s = rdtsc_serialized();
            int64_t r;
            if (w == 0) r = baseline_search(arr, n, queries[q]);
            else r = wavefront_search(arr, n, queries[q], w);
            uint64_t e = rdtsc_serialized();
            lats[q] = e - s;
            (void)r;
        }
        qsort(lats, n_queries, sizeof(uint64_t), cmp_uint64);
        medians[rep] = lats[n_queries / 2];
        free(lats);
    }
    qsort(medians, n_reps, sizeof(uint64_t), cmp_uint64);
    return medians;
}

int main(int argc, char **argv) {
    size_t n_reps = 10;
    size_t n_queries = 200000;

    /* Pin to core 0 */
    cpu_set_t cpuset; CPU_ZERO(&cpuset); CPU_SET(0, &cpuset);
    sched_setaffinity(0, sizeof(cpuset), &cpuset);
    detect_cpu_freq();
    fprintf(stderr, "Pinned to core 0, freq=%.2f GHz\n", cpu_freq_ghz);

    /* === PART 1: 32MB full w-sweep === */
    size_t n32 = 4194304;
    int w_vals[] = {0, 2, 3, 4, 5, 6, 7, 8, 10, 12, 16, 20, 24, 32};
    int n_w = 14;

    int64_t *arr32 = malloc(n32 * sizeof(int64_t));
    pcg32_t rng; pcg32_init(&rng, 42);
    for (size_t i = 0; i < n32; i++) arr32[i] = (int64_t)pcg32_random(&rng);
    qsort(arr32, n32, sizeof(int64_t), cmp_int64);

    int64_t *q32 = malloc(n_queries * sizeof(int64_t));
    pcg32_init(&rng, 12345);
    for (size_t i = 0; i < n_queries; i++) {
        if (pcg32_random(&rng) % 2 == 0) q32[i] = arr32[pcg32_random(&rng) % n32];
        else q32[i] = (int64_t)pcg32_random(&rng);
    }

    /* Warm up */
    { volatile int64_t sink = 0;
      for (size_t i = 0; i < 1000; i++) sink += baseline_search(arr32, n32, q32[i]); }

    fprintf(stderr, "\n=== PART 1: 32MB w-sweep ===\n");
    printf("{\n  \"part1_32mb_sweep\": [\n");

    uint64_t *base_medians = run_variant(arr32, n32, q32, n_queries, 0, n_reps);
    uint64_t base_med = base_medians[n_reps / 2];

    for (int wi = 0; wi < n_w; wi++) {
        int w = w_vals[wi];
        fprintf(stderr, "  w=%d...\n", w);
        uint64_t *meds = run_variant(arr32, n32, q32, n_queries, w, n_reps);
        uint64_t med = meds[n_reps / 2];
        uint64_t mn = meds[0], mx = meds[n_reps - 1];
        double med_ns = med / cpu_freq_ghz;
        double mn_ns = mn / cpu_freq_ghz;
        double mx_ns = mx / cpu_freq_ghz;
        double spd = (double)((int64_t)base_med - (int64_t)med) / (double)base_med * 100;
        double spd_lo = (double)((int64_t)base_med - (int64_t)mx) / (double)base_med * 100;
        double spd_hi = (double)((int64_t)base_med - (int64_t)mn) / (double)base_med * 100;

        printf("    {\"w\": %d, \"med_cyc\": %lu, \"min_cyc\": %lu, \"max_cyc\": %lu, "
               "\"med_ns\": %.1f, \"min_ns\": %.1f, \"max_ns\": %.1f, "
               "\"speedup\": %.1f, \"speedup_range\": [%.1f, %.1f], \"rep_cycles\": [",
               w, (unsigned long)med, (unsigned long)mn, (unsigned long)mx,
               med_ns, mn_ns, mx_ns, spd, spd_lo, spd_hi);
        for (size_t r = 0; r < n_reps; r++) {
            printf("%lu", (unsigned long)meds[r]);
            if (r < n_reps - 1) printf(",");
        }
        printf("]}%s\n", wi < n_w - 1 ? "," : "");
        free(meds);
    }
    free(base_medians);
    printf("  ],\n");

    /* === PART 2: Alignment test — w=4,8,16 at 5 array sizes === */
    fprintf(stderr, "\n=== PART 2: Alignment test ===\n");
    size_t test_sizes[] = {4000000, 4194304, 5000000, 6000000, 8388608};
    int n_sizes = 5;
    int test_w[] = {4, 8, 16};
    int n_test_w = 3;

    printf("  \"part2_alignment\": [\n");
    for (int si = 0; si < n_sizes; si++) {
        size_t n = test_sizes[si];
        fprintf(stderr, "  N=%zu...\n", n);

        int64_t *arr = malloc(n * sizeof(int64_t));
        pcg32_init(&rng, 42);
        for (size_t i = 0; i < n; i++) arr[i] = (int64_t)pcg32_random(&rng);
        qsort(arr, n, sizeof(int64_t), cmp_int64);

        int64_t *q = malloc(n_queries * sizeof(int64_t));
        pcg32_init(&rng, 12345);
        for (size_t i = 0; i < n_queries; i++) {
            if (pcg32_random(&rng) % 2 == 0) q[i] = arr[pcg32_random(&rng) % n];
            else q[i] = (int64_t)pcg32_random(&rng);
        }

        /* Baseline for this size */
        uint64_t *bmeds = run_variant(arr, n, q, n_queries, 0, n_reps);
        uint64_t bmed = bmeds[n_reps / 2];

        printf("    {\"n\": %zu, \"baseline_cyc\": %lu, \"variants\": [", n, (unsigned long)bmed);
        for (int ti = 0; ti < n_test_w; ti++) {
            int w = test_w[ti];
            uint64_t *meds = run_variant(arr, n, q, n_queries, w, n_reps);
            uint64_t med = meds[n_reps / 2];
            uint64_t mn = meds[0], mx = meds[n_reps - 1];
            double spd = (double)((int64_t)bmed - (int64_t)med) / (double)bmed * 100;
            double spd_lo = (double)((int64_t)bmed - (int64_t)mx) / (double)bmed * 100;
            double spd_hi = (double)((int64_t)bmed - (int64_t)mn) / (double)bmed * 100;

            printf("{\"w\":%d,\"med_cyc\":%lu,\"min_cyc\":%lu,\"max_cyc\":%lu,"
                   "\"speedup\":%.1f,\"range\":[%.1f,%.1f],\"rep_cycles\":[",
                   w, (unsigned long)med, (unsigned long)mn, (unsigned long)mx,
                   spd, spd_lo, spd_hi);
            for (size_t r = 0; r < n_reps; r++) {
                printf("%lu", (unsigned long)meds[r]);
                if (r < n_reps - 1) printf(",");
            }
            printf("]}%s", ti < n_test_w - 1 ? "," : "");
            free(meds);
        }
        printf("]}%s\n", si < n_sizes - 1 ? "," : "");
        free(bmeds);
        free(arr);
        free(q);
    }
    printf("  ]\n}\n");

    free(arr32);
    free(q32);
    return 0;
}
