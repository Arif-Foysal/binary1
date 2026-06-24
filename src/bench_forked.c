/*
 * bench_forked.c — Isolated per-variant measurement with randomized order
 * and pre-registered interference criteria.
 *
 * INTERFERENCE CRITERIA (pre-registered before any data collection):
 * 1. CPU frequency: Must remain within 1% of calibrated value (2.10 GHz)
 *    Source: /sys/devices/system/cpu/cpu0/cpufreq/scaling_cur_freq
 * 2. Context switches: Voluntary + involuntary context switches during
 *    each forked run, logged but no threshold applied yet (collect first)
 *    Source: /proc/self/status (Voluntary_Ctxt_Switches, nonvoluntary)
 * 3. Calibration microbenchmark: 1000-iteration binary search on a 1MB
 *    array. Mean and stddev established from 20 calibration runs before
 *    the experiment. Any forked run where this exceeds mean+3*stddev
 *    is flagged.
 *
 * Each variant runs in a fork()ed child process. The parent collects results.
 * Order is randomized via Fisher-Yates shuffle.
 * Array and queries are generated fresh in each child from shared seeds.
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
#include <sys/wait.h>
#include <sys/types.h>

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

/* === PRE-REGISTERED INTERFERENCE SIGNALS === */

/* Signal 1: Read CPU frequency from sysfs */
static double read_cpufreq_khz(void) {
    FILE *f = fopen("/sys/devices/system/cpu/cpu0/cpufreq/scaling_cur_freq", "r");
    if (!f) return -1.0;
    double khz;
    if (fscanf(f, "%lf", &khz) != 1) { fclose(f); return -1.0; }
    fclose(f);
    return khz;
}

/* Signal 2: Read context switch counts from /proc/self/status */
typedef struct { long vol; long nonvol; } ctxt_counts_t;
static ctxt_counts_t read_ctxt_switches(void) {
    ctxt_counts_t c = {-1, -1};
    FILE *f = fopen("/proc/self/status", "r");
    if (!f) return c;
    char line[256];
    while (fgets(line, sizeof(line), f)) {
        if (sscanf(line, "Voluntary_ctxt_switches: %ld", &c.vol) == 1) continue;
        if (sscanf(line, "nonvoluntary_ctxt_switches: %ld", &c.nonvol) == 1) continue;
    }
    fclose(f);
    return c;
}

/* === PCG32 PRNG (defined before calibration micro) === */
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

/* Signal 3: Calibration microbenchmark
 * Runs 1000 binary searches on a 1MB (128K int64) array.
 * Returns median cycle count over 5 repetitions. */
static uint64_t calibration_micro(void) {
    size_t n = 131072; /* 1MB */
    int64_t *arr = malloc(n * sizeof(int64_t));
    int64_t *queries = malloc(1000 * sizeof(int64_t));

    pcg32_t rng;
    pcg32_init(&rng, 99999);
    for (size_t i = 0; i < n; i++) arr[i] = (int64_t)pcg32_random(&rng);
    qsort(arr, n, sizeof(int64_t), cmp_int64);

    pcg32_init(&rng, 77777);
    for (int i = 0; i < 1000; i++) queries[i] = arr[pcg32_random(&rng) % n];

    uint64_t reps[5];
    for (int rep = 0; rep < 5; rep++) {
        uint64_t start = rdtsc_serialized();
        volatile int64_t sink = 0;
        for (int q = 0; q < 1000; q++) {
            sink += baseline_search(arr, n, queries[q]);
        }
        reps[rep] = rdtsc_serialized() - start;
        (void)sink;
    }

    free(arr);
    free(queries);

    /* Return median of 5 reps */
    for (int i = 1; i < 5; i++) {
        uint64_t key = reps[i]; int j = i - 1;
        while (j >= 0 && reps[j] > key) { reps[j+1] = reps[j]; j--; }
        reps[j+1] = key;
    }
    return reps[2];
}

/* Generate array and queries from seed. Caller frees both. */
static void generate_data(int64_t **arr_out, int64_t **q_out,
                          size_t n, size_t n_queries, uint64_t arr_seed, uint64_t q_seed) {
    int64_t *arr = malloc(n * sizeof(int64_t));
    int64_t *q = malloc(n_queries * sizeof(int64_t));
    pcg32_t rng;

    pcg32_init(&rng, arr_seed);
    for (size_t i = 0; i < n; i++) arr[i] = (int64_t)pcg32_random(&rng);
    qsort(arr, n, sizeof(int64_t), cmp_int64);

    pcg32_init(&rng, q_seed);
    for (size_t i = 0; i < n_queries; i++) {
        if (pcg32_random(&rng) % 2 == 0) q[i] = arr[pcg32_random(&rng) % n];
        else q[i] = (int64_t)pcg32_random(&rng);
    }

    *arr_out = arr;
    *q_out = q;
}

/* Run one variant in an isolated context. Returns array of per-rep medians. */
static uint64_t *run_variant_isolated(size_t n, size_t n_queries, size_t n_reps,
                                       int w, uint64_t arr_seed, uint64_t q_seed) {
    int64_t *arr, *q;
    generate_data(&arr, &q, n, n_queries, arr_seed, q_seed);

    uint64_t *medians = calloc(n_reps, sizeof(uint64_t));
    for (size_t rep = 0; rep < n_reps; rep++) {
        uint64_t *lats = malloc(n_queries * sizeof(uint64_t));
        for (size_t qi = 0; qi < n_queries; qi++) {
            uint64_t s = rdtsc_serialized();
            int64_t r;
            if (w == 0) r = baseline_search(arr, n, q[qi]);
            else r = wavefront_search(arr, n, q[qi], w);
            uint64_t e = rdtsc_serialized();
            lats[qi] = e - s;
            (void)r;
        }
        qsort(lats, n_queries, sizeof(uint64_t), cmp_uint64);
        medians[rep] = lats[n_queries / 2];
        free(lats);
    }
    qsort(medians, n_reps, sizeof(uint64_t), cmp_uint64);
    free(arr);
    free(q);
    return medians;
}

/* Fisher-Yates shuffle */
static void shuffle(int *arr, int n) {
    for (int i = n - 1; i > 0; i--) {
        int j = rand() % (i + 1);
        int tmp = arr[i]; arr[i] = arr[j]; arr[j] = tmp;
    }
}

int main(int argc, char **argv) {
    if (argc < 5) {
        fprintf(stderr, "Usage: %s <N> <n_queries> <n_reps> <w_vals comma-separated> [n_iterations]\n", argv[0]);
        return 1;
    }

    size_t n = atol(argv[1]);
    size_t n_queries = atol(argv[2]);
    size_t n_reps = atol(argv[3]);
    int n_iter = (argc > 5) ? atoi(argv[5]) : 1;

    /* Parse w values */
    int w_vals[64];
    int n_w = 0;
    char *tok = strtok(argv[4], ",");
    while (tok && n_w < 64) {
        w_vals[n_w++] = atoi(tok);
        tok = strtok(NULL, ",");
    }

    /* Pin to core 0 */
    cpu_set_t cpuset; CPU_ZERO(&cpuset); CPU_SET(0, &cpuset);
    sched_setaffinity(0, sizeof(cpuset), &cpuset);
    detect_cpu_freq();
    fprintf(stderr, "Pinned to core 0, freq=%.2f GHz, N=%zu, queries=%zu, reps=%zu, variants=%d, iterations=%d\n",
            cpu_freq_ghz, n, n_queries, n_reps, n_w, n_iter);

    /* === CALIBRATION PHASE (pre-registered) === */
    fprintf(stderr, "\n=== CALIBRATION ===\n");

    /* Calibrate CPU frequency from sysfs (this is the reference for drop detection) */
    double sysfs_freq_khz = read_cpufreq_khz();
    fprintf(stderr, "sysfs frequency at calibration: %.0f kHz (%.2f GHz)\n",
            sysfs_freq_khz, sysfs_freq_khz / 1e6);
    fprintf(stderr, "rdtsc-measured TSC rate: %.2f GHz (constant, for cycle-to-ns conversion)\n", cpu_freq_ghz);

    /* Calibrate context switches (baseline) */
    ctxt_counts_t ctxt_before = read_ctxt_switches();
    fprintf(stderr, "Initial context switches: vol=%ld nonvol=%ld\n", ctxt_before.vol, ctxt_before.nonvol);

    /* Calibrate microbenchmark: 20 runs to establish mean and stddev */
    fprintf(stderr, "Calibrating microbenchmark (20 runs)...\n");
    double cal_values[20];
    for (int i = 0; i < 20; i++) {
        cal_values[i] = (double)calibration_micro();
    }
    /* Compute mean and stddev */
    double cal_mean = 0, cal_stddev = 0;
    for (int i = 0; i < 20; i++) cal_mean += cal_values[i];
    cal_mean /= 20;
    for (int i = 0; i < 20; i++) cal_stddev += (cal_values[i] - cal_mean) * (cal_values[i] - cal_mean);
    cal_stddev = sqrt(cal_stddev / 20);
    fprintf(stderr, "Microbenchmark calibration: mean=%.0f cycles, stddev=%.0f cycles\n", cal_mean, cal_stddev);
    fprintf(stderr, "Threshold (mean+3*stddev): %.0f cycles\n", cal_mean + 3 * cal_stddev);

    /* Pre-registered plan: collect all signals, do NOT filter on them.
     * The full dataset will be reported with all signals attached.
     * Analysis of which iterations are "clean" will be done post-hoc
     * with the same criteria available to the reader. */
    fprintf(stderr, "\nPre-registered plan: collect all interference signals, no filtering.\n");
    fprintf(stderr, "Signals logged per forked run:\n");
    fprintf(stderr, "  1. CPU frequency from sysfs (kHz)\n");
    fprintf(stderr, "  2. Context switch delta (voluntary + involuntary)\n");
    fprintf(stderr, "  3. Calibration microbenchmark (cycles)\n");
    fprintf(stderr, "  4. Wall-clock time for forked run (ms)\n");
    fprintf(stderr, "No iteration will be excluded. Full data reported.\n");

    srand((unsigned)time(NULL));

    /* Output JSON array of iterations */
    printf("[\n");
    for (int iter = 0; iter < n_iter; iter++) {
        fprintf(stderr, "\n--- Iteration %d/%d ---\n", iter + 1, n_iter);

        /* Randomize order */
        int order[64];
        for (int i = 0; i < n_w; i++) order[i] = i;
        shuffle(order, n_w);

        fprintf(stderr, "Order: ");
        for (int i = 0; i < n_w; i++) fprintf(stderr, "w=%d(pos=%d) ", w_vals[order[i]], i);
        fprintf(stderr, "\n");

        /* Run each variant in a fork()ed child */
        for (int idx = 0; idx < n_w; idx++) {
            int w = w_vals[order[idx]];
            int pos = idx;

            fprintf(stderr, "  w=%d (pos=%d)...\n", w, pos);
            fflush(stderr);

            /* Capture pre-fork context switches and wall-clock time */
            ctxt_counts_t pre_ctxt = read_ctxt_switches();
            struct timespec wall_start, wall_end;
            clock_gettime(CLOCK_MONOTONIC, &wall_start);

            int pipefd[2];
            pipe(pipefd);

            pid_t pid = fork();
            if (pid == 0) {
                close(pipefd[0]);
                uint64_t *meds = run_variant_isolated(n, n_queries, n_reps, w, 42, 12345);
                write(pipefd[1], meds, n_reps * sizeof(uint64_t));
                close(pipefd[1]);
                free(meds);
                _exit(0);
            } else {
                close(pipefd[1]);
                uint64_t *meds = malloc(n_reps * sizeof(uint64_t));
                read(pipefd[0], meds, n_reps * sizeof(uint64_t));
                close(pipefd[0]);
                waitpid(pid, NULL, 0);
                clock_gettime(CLOCK_MONOTONIC, &wall_end);

                /* Capture post-fork interference signals */
                double post_freq = read_cpufreq_khz();
                ctxt_counts_t post_ctxt = read_ctxt_switches();
                double micro_val = (double)calibration_micro();

                /* Wall-clock time for the forked run */
                double wall_ms = (double)(wall_end.tv_sec - wall_start.tv_sec) * 1000.0 +
                                 (double)(wall_end.tv_nsec - wall_start.tv_nsec) / 1e6;

                uint64_t med = meds[n_reps / 2];
                uint64_t mn = meds[0], mx = meds[n_reps - 1];
                double med_ns = med / cpu_freq_ghz;

                long ctxt_delta = (post_ctxt.vol + post_ctxt.nonvol) - (pre_ctxt.vol + pre_ctxt.nonvol);

                fprintf(stderr, "    w=%d median=%luc (%.1fns) [%lu,%lu] wall=%.0fms micro=%.0fc ctxt_delta=%ld\n",
                        w, (unsigned long)med, med_ns,
                        (unsigned long)mn, (unsigned long)mx, wall_ms, micro_val, ctxt_delta);

                printf("  {\"iter\": %d, \"w\": %d, \"pos\": %d, \"med_cyc\": %lu, "
                       "\"min_cyc\": %lu, \"max_cyc\": %lu, \"med_ns\": %.1f, "
                       "\"freq_khz\": %.0f, \"micro_cyc\": %.0f, "
                       "\"ctxt_delta\": %ld, \"wall_ms\": %.1f, \"rep_cycles\": [",
                       iter, w, pos, (unsigned long)med,
                       (unsigned long)mn, (unsigned long)mx, med_ns,
                       post_freq, micro_val, ctxt_delta, wall_ms);
                for (size_t r = 0; r < n_reps; r++) {
                    printf("%lu", (unsigned long)meds[r]);
                    if (r < n_reps - 1) printf(",");
                }
                printf("]}%s\n", (iter < n_iter - 1 || idx < n_w - 1) ? "," : "");

                free(meds);
            }
        }
    }
    printf("]\n");

    return 0;
}
