/*
 * bench.c — Rigorous microbenchmark for wavefront bucketing.
 *
 * Pin to a core via sched_setaffinity. Report min/max/stddev across reps.
 * Uses rdtsc with lfence serialization for cycle-accurate timing.
 *
 * Usage: ./bench [array_size] [n_queries] [w_values] [reps] [core]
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
static double freq_stability_pct = 0.0; /* coefficient of variation of freq measurements */

static void detect_cpu_freq(void) {
    /* Take 10 calibration measurements to assess frequency stability */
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
    /* Median of the 10 measurements */
    /* Simple insertion sort for 10 elements */
    for (int i = 1; i < 10; i++) {
        double key = freqs[i];
        int j = i - 1;
        while (j >= 0 && freqs[j] > key) {
            freqs[j+1] = freqs[j];
            j--;
        }
        freqs[j+1] = key;
    }
    cpu_freq_ghz = freqs[4]; /* median of 10 */
    /* Compute coefficient of variation */
    double sum = 0, sum2 = 0;
    for (int i = 0; i < 10; i++) { sum += freqs[i]; sum2 += freqs[i] * freqs[i]; }
    double mean = sum / 10.0;
    double var = sum2 / 10.0 - mean * mean;
    freq_stability_pct = (sqrt(fabs(var)) / mean) * 100.0;
    fprintf(stderr, "Detected CPU freq: %.2f GHz (CV=%.2f%%)\n",
            cpu_freq_ghz, freq_stability_pct);
}

static int pin_to_core(int core) {
    cpu_set_t cpuset;
    CPU_ZERO(&cpuset);
    CPU_SET(core, &cpuset);
    int ret = sched_setaffinity(0, sizeof(cpuset), &cpuset);
    if (ret != 0) {
        fprintf(stderr, "Warning: sched_setaffinity failed\n");
        return -1;
    }
    /* Verify */
    cpu_set_t verify;
    sched_getaffinity(0, sizeof(verify), &verify);
    if (!CPU_ISSET(core, &verify)) {
        fprintf(stderr, "Warning: core pin verification failed\n");
        return -1;
    }
    fprintf(stderr, "Pinned to core %d\n", core);
    return 0;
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
    rng->state = 0;
    rng->inc = (seed << 1u) | 1u;
    pcg32_random(rng);
    rng->state += seed;
    pcg32_random(rng);
}

static int cmp_uint64(const void *a, const void *b) {
    uint64_t va = *(const uint64_t *)a;
    uint64_t vb = *(const uint64_t *)b;
    return (va > vb) - (va < vb);
}

static int cmp_int64(const void *a, const void *b) {
    int64_t va = *(const int64_t *)a;
    int64_t vb = *(const int64_t *)b;
    return (va > vb) - (va < vb);
}

static double percentile(uint64_t *sorted, size_t n, double p) {
    if (n == 0) return 0.0;
    size_t idx = (size_t)(p * (double)(n - 1) / 100.0);
    if (idx >= n) idx = n - 1;
    return (double)sorted[idx];
}

/* Variant types */
enum { V_BASELINE, V_WAVEFRONT, V_RECURSIVE, V_PREFETCH_AHEAD };

typedef struct {
    int variant_type;
    int w;
    int w2;
    int depth;
    uint64_t *medians;
    size_t n_reps;
    int correct_total;
    char label[64];
} variant_t;

static int64_t run_search(const int64_t *arr, size_t n, int64_t target,
                           const variant_t *v) {
    switch (v->variant_type) {
        case V_BASELINE:       return baseline_search(arr, n, target);
        case V_WAVEFRONT:      return wavefront_search(arr, n, target, v->w);
        case V_RECURSIVE:      return wavefront_recursive(arr, n, target, v->w, v->w2);
        case V_PREFETCH_AHEAD: return wavefront_prefetch_ahead(arr, n, target, v->w, v->depth);
        default: return baseline_search(arr, n, target);
    }
}

static void run_variant_once(const int64_t *arr, size_t n,
                              const int64_t *queries, size_t n_queries,
                              variant_t *v, int rep_idx) {
    uint64_t *latencies = (uint64_t *)malloc(n_queries * sizeof(uint64_t));
    if (!latencies) { fprintf(stderr, "OOM\n"); exit(1); }
    int correct = 0;

    for (size_t q = 0; q < n_queries; q++) {
        uint64_t start = rdtsc_serialized();
        int64_t result = run_search(arr, n, queries[q], v);
        uint64_t end = rdtsc_serialized();
        latencies[q] = end - start;
        if (result == -1 || (result >= 0 && result < (int64_t)n && arr[result] == queries[q]))
            correct++;
    }

    qsort(latencies, n_queries, sizeof(uint64_t), cmp_uint64);
    v->medians[rep_idx] = (uint64_t)percentile(latencies, n_queries, 50.0);
    v->correct_total += correct;
    free(latencies);
}

int main(int argc, char **argv) {
    size_t n = 16 * 1024 * 1024;
    size_t n_queries = 200000;
    int w_values[] = {2, 3, 4, 5, 6, 7, 8, 10, 12, 16, 20, 24, 32};
    int n_w = 13;
    size_t n_reps = 10;
    int core = 0;

    if (argc > 1) n = (size_t)atol(argv[1]);
    if (argc > 2) n_queries = (size_t)atol(argv[2]);
    if (argc > 3) {
        char *tok = strtok(argv[3], ",");
        n_w = 0;
        while (tok && n_w < 32) { w_values[n_w++] = atoi(tok); tok = strtok(NULL, ","); }
    }
    if (argc > 4) n_reps = (size_t)atol(argv[4]);
    if (n_reps < 1) n_reps = 1;
    if (argc > 5) core = atoi(argv[5]);

    /* Pin to core first */
    pin_to_core(core);
    detect_cpu_freq();

    fprintf(stderr, "Array: %zu elements (%zu MB)\n", n, n * sizeof(int64_t) / (1024*1024));
    fprintf(stderr, "Queries: %zu, Reps: %zu\n", n_queries, n_reps);

    /* Allocate and fill sorted array */
    int64_t *arr = (int64_t *)malloc(n * sizeof(int64_t));
    if (!arr) { fprintf(stderr, "OOM\n"); return 1; }
    pcg32_t rng;
    pcg32_init(&rng, 42);
    for (size_t i = 0; i < n; i++) arr[i] = (int64_t)pcg32_random(&rng);
    qsort(arr, n, sizeof(int64_t), cmp_int64);

    /* Generate queries */
    int64_t *queries = (int64_t *)malloc(n_queries * sizeof(int64_t));
    if (!queries) { fprintf(stderr, "OOM\n"); free(arr); return 1; }
    pcg32_init(&rng, 12345);
    for (size_t i = 0; i < n_queries; i++) {
        if (pcg32_random(&rng) % 2 == 0)
            queries[i] = arr[pcg32_random(&rng) % n];
        else
            queries[i] = (int64_t)pcg32_random(&rng);
    }

    /* Warm up */
    fprintf(stderr, "Warming up...\n");
    { volatile int64_t sink = 0;
      for (size_t i = 0; i < 1000 && i < n_queries; i++)
          sink += baseline_search(arr, n, queries[i]); }

    /* Build variant list: baseline + wavefront sweep */
    int n_variants = 1 + n_w;
    variant_t *variants = calloc(n_variants, sizeof(variant_t));
    int vi = 0;

    variants[vi].variant_type = V_BASELINE;
    variants[vi].w = 0;
    snprintf(variants[vi].label, 64, "baseline");
    variants[vi].medians = calloc(n_reps, sizeof(uint64_t));
    variants[vi].n_reps = n_reps;
    vi++;

    for (int i = 0; i < n_w; i++) {
        variants[vi].variant_type = V_WAVEFRONT;
        variants[vi].w = w_values[i];
        snprintf(variants[vi].label, 64, "wf_%d", w_values[i]);
        variants[vi].medians = calloc(n_reps, sizeof(uint64_t));
        variants[vi].n_reps = n_reps;
        vi++;
    }
    n_variants = vi;

    /* Run all variants, interleaved by repetition */
    fprintf(stderr, "\nRunning %d variants x %zu reps (pinned to core %d)...\n",
            n_variants, n_reps, core);
    for (size_t rep = 0; rep < n_reps; rep++) {
        fprintf(stderr, "  Rep %zu/%zu\n", rep + 1, n_reps);
        for (int i = 0; i < n_variants; i++) {
            run_variant_once(arr, n, queries, n_queries, &variants[i], rep);
        }
    }

    /* Compute stats for each variant */
    double baseline_median_ns = 0;

    /* Output JSON */
    printf("{\n");
    printf("  \"array_size\": %zu,\n", n);
    printf("  \"array_bytes\": %zu,\n", n * sizeof(int64_t));
    printf("  \"n_queries\": %zu,\n", n_queries);
    printf("  \"n_reps\": %zu,\n", n_reps);
    printf("  \"cpu_freq_ghz\": %.3f,\n", cpu_freq_ghz);
    printf("  \"freq_stability_cv_pct\": %.2f,\n", freq_stability_pct);
    printf("  \"core_pinned\": %d,\n", core);
    printf("  \"variants\": [\n");

    for (int i = 0; i < n_variants; i++) {
        /* Sort medians for percentile computation */
        qsort(variants[i].medians, n_reps, sizeof(uint64_t), cmp_uint64);

        uint64_t med = (uint64_t)percentile(variants[i].medians, n_reps, 50.0);
        uint64_t min = variants[i].medians[0];
        uint64_t max = variants[i].medians[n_reps - 1];
        double median_ns = (double)med / cpu_freq_ghz;
        double min_ns = (double)min / cpu_freq_ghz;
        double max_ns = (double)max / cpu_freq_ghz;

        /* Compute stddev */
        double sum = 0, sum2 = 0;
        for (size_t r = 0; r < n_reps; r++) {
            double val = (double)variants[i].medians[r] / cpu_freq_ghz;
            sum += val;
            sum2 += val * val;
        }
        double mean = sum / (double)n_reps;
        double variance = sum2 / (double)n_reps - mean * mean;
        double stddev = sqrt(fabs(variance));

        if (i == 0) baseline_median_ns = median_ns;

        double speedup = (baseline_median_ns - median_ns) / baseline_median_ns * 100;
        double speedup_min = (baseline_median_ns - max_ns) / baseline_median_ns * 100;
        double speedup_max = (baseline_median_ns - min_ns) / baseline_median_ns * 100;

        printf("    {\"label\": \"%s\", \"median_ns\": %.1f, "
               "\"min_ns\": %.1f, \"max_ns\": %.1f, "
               "\"stddev_ns\": %.1f, "
               "\"speedup_pct\": %.1f, "
               "\"speedup_range\": [%.1f, %.1f], "
               "\"correct\": %d, "
               "\"rep_cycles\": [",
               variants[i].label, median_ns, min_ns, max_ns, stddev,
               speedup, speedup_min, speedup_max,
               variants[i].correct_total);
        for (size_t r = 0; r < n_reps; r++) {
            printf("%lu", (unsigned long)variants[i].medians[r]);
            if (r < n_reps - 1) printf(", ");
        }
        printf("]}%s\n", i < n_variants - 1 ? "," : "");
    }
    printf("  ]\n}\n");

    /* Cleanup */
    for (int i = 0; i < n_variants; i++) free(variants[i].medians);
    free(variants);
    free(arr);
    free(queries);
    return 0;
}
