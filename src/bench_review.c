#include "search.h"
#include "platform.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <stdint.h>
#include <stdbool.h>
#include <unistd.h>
#include <sys/wait.h>
#include <sys/types.h>

/* ================================================================
 * Variant types: encodes algorithm + parameters
 * ================================================================ */
typedef enum {
    VARIANT_BASELINE = 0,
    VARIANT_BRANCHLESS,
    VARIANT_EYTZINGER,
    VARIANT_WAVEFRONT_PREFETCH,
    VARIANT_WAVEFRONT_DEMAND,
} variant_type_t;

/* Return a descriptive label for a variant */
static const char *variant_label(variant_type_t t, int w) {
    switch (t) {
        case VARIANT_BASELINE:           return "baseline";
        case VARIANT_BRANCHLESS:         return "branchless";
        case VARIANT_EYTZINGER:          return "eytzinger";
        case VARIANT_WAVEFRONT_PREFETCH: {
            static char buf[32];
            snprintf(buf, sizeof(buf), "wav_prefetch_%d", w);
            return buf;
        }
        case VARIANT_WAVEFRONT_DEMAND: {
            static char buf[32];
            snprintf(buf, sizeof(buf), "wav_demand_%d", w);
            return buf;
        }
        default: return "unknown";
    }
}

/* ================================================================
 * Timing helpers — portable (RDTSC on x86, clock_gettime on ARM)
 * ================================================================ */

/* ================================================================
 * PCG32 PRNG (deterministic, seeded)
 * ================================================================ */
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

/* ================================================================
 * Data generation
 * ================================================================ */
static void generate_data(int64_t **arr_out, int64_t **q_out,
                           size_t n, size_t n_queries) {
    int64_t *arr = malloc(n * sizeof(int64_t));
    int64_t *q = malloc(n_queries * sizeof(int64_t));
    pcg32_t rng;

    pcg32_init(&rng, 42);
    for (size_t i = 0; i < n; i++) arr[i] = (int64_t)pcg32_random(&rng);
    qsort(arr, n, sizeof(int64_t), cmp_int64);

    pcg32_init(&rng, 12345);
    for (size_t i = 0; i < n_queries; i++) {
        if (pcg32_random(&rng) % 2 == 0) q[i] = arr[pcg32_random(&rng) % n];
        else q[i] = (int64_t)pcg32_random(&rng);
    }

    *arr_out = arr;
    *q_out = q;
}

/* ================================================================
 * Run one variant — returns sorted per-query latencies for one rep.
 * num_results is set to n_queries on success, or 0 on error.
 * Caller must free the returned array.
 * ================================================================ */
static uint64_t *run_variant_rep(size_t n, size_t n_queries,
                                  variant_type_t variant, int w,
                                  const int64_t *sorted_arr,
                                  const int64_t *search_arr,
                                  const int64_t *queries,
                                  size_t *num_results) {
    uint64_t *lats = malloc(n_queries * sizeof(uint64_t));
    if (!lats) { *num_results = 0; return NULL; }

    for (size_t qi = 0; qi < n_queries; qi++) {
        uint64_t s = timer_start();
        int64_t r;
        switch (variant) {
            case VARIANT_BASELINE:
                r = baseline_search(search_arr, n, queries[qi]);
                break;
            case VARIANT_BRANCHLESS:
                r = branchless_binary_search(search_arr, n, queries[qi]);
                break;
            case VARIANT_EYTZINGER:
                r = eytzinger_search(search_arr, n, queries[qi]);
                break;
            case VARIANT_WAVEFRONT_PREFETCH:
                r = wavefront_search(search_arr, n, queries[qi], w);
                break;
            case VARIANT_WAVEFRONT_DEMAND:
                r = wavefront_demand_load(search_arr, n, queries[qi], w);
                break;
            default:
                r = -1;
                break;
        }
        uint64_t e = timer_stop();
        lats[qi] = e - s;
        /* Verify correctness: the returned index must point to the target value */
        if (r >= 0 && (size_t)r >= n) {
            fprintf(stderr, "ERROR: out-of-bounds index %ld at query %zu\n",
                    (long)r, qi);
        } else if (r >= 0 && search_arr[r] != queries[qi]) {
            fprintf(stderr, "ERROR: mismatch at query %zu: got %ld (val=%ld), expected %ld\n",
                    qi, (long)r, (long)search_arr[r], (long)queries[qi]);
        } else if (r < 0) {
            /* Not found: verify the value is actually not in the array */
            int64_t expected = baseline_search(sorted_arr, n, queries[qi]);
            if (expected >= 0) {
                fprintf(stderr, "ERROR: false negative at query %zu: expected %ld\n",
                        qi, (long)expected);
            }
        }
    }

    qsort(lats, n_queries, sizeof(uint64_t), cmp_uint64);
    *num_results = n_queries;
    return lats;
}

/* ================================================================
 * Percentile helpers
 * ================================================================ */
static double percentile(const uint64_t *sorted_data, size_t n, double p) {
    if (n == 0) return 0.0;
    double rank = (p / 100.0) * (double)(n - 1);
    size_t lo = (size_t)floor(rank);
    size_t hi = (size_t)ceil(rank);
    if (lo == hi) return (double)sorted_data[lo];
    return (double)sorted_data[lo] * (1.0 - (rank - floor(rank))) +
           (double)sorted_data[hi] * (rank - floor(rank));
}

/* ================================================================
 * Main
 * ================================================================ */
int main(int argc, char **argv) {
    if (argc < 4) {
        fprintf(stderr,
          "Usage: %s <N> <n_queries> <n_reps> "
          "[variant:w ...] [n_iterations]\n\n",
          argv[0]);
        fprintf(stderr, "  Variant formats:\n");
        fprintf(stderr, "    0          baseline\n");
        fprintf(stderr, "    -1         branchless binary search\n");
        fprintf(stderr, "    -2         Eytzinger (BFS) layout\n");
        fprintf(stderr, "    N          wavefront_search(N) using prefetch\n");
        fprintf(stderr, "    dN         wavefront_demand_load(N)\n");
        fprintf(stderr, "  Example: %s 4194304 100000 10 0 -1 -2 7 d7 -- 5\n", argv[0]);
        return 1;
    }

    size_t n = atol(argv[1]);
    size_t n_queries = atol(argv[2]);
    size_t n_reps = atol(argv[3]);
    int n_variants = 0;
    int n_iter = 1;

/* Parse variants from argv[4..] */
/* Variant tokens: "0" (baseline), "-1" (branchless), "-2" (eytzinger),
   N (2..100, wavefront prefetch), dN (2..32, wavefront demand).
   Use "-- <N>" at the end to specify number of iterations. */
int var_w[64];
variant_type_t var_type[64];
int parsed = 0;

for (int i = 4; i < argc; i++) {
    const char *token = argv[i];
    bool parsed_as_variant = false;

    /* "--" separator: next arg is n_iter */
    if (strcmp(token, "--") == 0) {
        if (i + 1 < argc) {
            char *end = NULL;
            long last = strtol(argv[i + 1], &end, 10);
            if (end != argv[i + 1] && *end == '\0' && last >= 1 && last <= 1000) {
                n_iter = (int)last;
                break;
            }
        }
        fprintf(stderr, "Expected iteration count after '--'\n");
        return 1;
    }

    if (token[0] == 'd' && token[1] != '\0') {
        /* demand-load wavefront: dN */
        char *end = NULL;
        long w = strtol(token + 1, &end, 10);
        if (end != token + 1 && *end == '\0' && w >= 2 && w <= 32) {
            var_type[parsed] = VARIANT_WAVEFRONT_DEMAND;
            var_w[parsed] = (int)w;
            parsed++;
            parsed_as_variant = true;
        }
    } else {
        char *end = NULL;
        long val = strtol(token, &end, 10);
        if (end != token && *end == '\0') {
            if (val == 0) {
                var_type[parsed] = VARIANT_BASELINE;
                var_w[parsed] = 0;
                parsed++; parsed_as_variant = true;
            } else if (val == -1) {
                var_type[parsed] = VARIANT_BRANCHLESS;
                var_w[parsed] = 0;
                parsed++; parsed_as_variant = true;
            } else if (val == -2) {
                var_type[parsed] = VARIANT_EYTZINGER;
                var_w[parsed] = 0;
                parsed++; parsed_as_variant = true;
            } else if (val >= 2 && val <= 100) {
                var_type[parsed] = VARIANT_WAVEFRONT_PREFETCH;
                var_w[parsed] = (int)val;
                parsed++; parsed_as_variant = true;
            }
            /* val = 1 is not a valid variant — could be n_iter */
        }
    }

    if (!parsed_as_variant) {
        fprintf(stderr, "Unknown variant token: %s\n", token);
        return 1;
    }

    if (parsed >= 64) break;
}
    n_variants = parsed;

    if (n_variants == 0) {
        fprintf(stderr, "No variants specified\n");
        return 1;
    }

    /* Pin to core 0 (hint on macOS) */
    pin_core(0);

    fprintf(stderr, "Pinned to core 0, N=%zu, queries=%zu, reps=%zu, variants=%d, iterations=%d\n",
            n, n_queries, n_reps, n_variants, n_iter);

    /* Pre-generate sorted array (shared across iterations for Eytzinger build) */
    int64_t *sorted_arr = NULL;
    int64_t *eyt_arr = NULL;
    int64_t *queries = NULL;

    srand((unsigned)time(NULL));

    /* Output JSON array */
    printf("[\n");
    for (int iter = 0; iter < n_iter; iter++) {

        fprintf(stderr, "\n--- Iteration %d/%d ---\n", iter + 1, n_iter);

        /* Fresh array + queries per iteration */
        int64_t *iter_sorted;
        int64_t *iter_queries;
        generate_data(&iter_sorted, &iter_queries, n, n_queries);

        /* Build Eytzinger layout once per iteration */
        int64_t *iter_eyt = eytzinger_build(iter_sorted, n);
        if (!iter_eyt) {
            fprintf(stderr, "Failed to build Eytzinger array\n");
            free(iter_sorted);
            free(iter_queries);
            continue;
        }

        /* Randomize variant order */
        int order[64];
        for (int i = 0; i < n_variants; i++) order[i] = i;
        for (int i = n_variants - 1; i > 0; i--) {
            int j = rand() % (i + 1);
            int t = order[i]; order[i] = order[j]; order[j] = t;
        }

        for (int vi = 0; vi < n_variants; vi++) {
            int idx = order[vi];
            variant_type_t vt = var_type[idx];
            int w = var_w[idx];
            const char *label = variant_label(vt, w);

            fprintf(stderr, "  %s (pos=%d) ", label, vi);

            /* Determine which array to search */
            const int64_t *search_arr = (vt == VARIANT_EYTZINGER) ? iter_eyt : iter_sorted;

            /* Accumulate per-query latencies across reps */
            size_t total_queries = n_queries * n_reps;
            uint64_t *all_lats = malloc(total_queries * sizeof(uint64_t));
            size_t written = 0;

            for (size_t rep = 0; rep < n_reps; rep++) {
                size_t nres = 0;
                uint64_t *rep_lats = run_variant_rep(n, n_queries, vt, w,
                                                     iter_sorted, search_arr,
                                                     iter_queries, &nres);
                if (rep_lats && nres > 0) {
                    memcpy(all_lats + written, rep_lats, nres * sizeof(uint64_t));
                    written += nres;
                    free(rep_lats);
                }
            }
            qsort(all_lats, written, sizeof(uint64_t), cmp_uint64);

            double p50 = percentile(all_lats, written, 50);
            double p90 = percentile(all_lats, written, 90);
            double p99 = percentile(all_lats, written, 99);
            double mean = 0;
            double stddev = 0;
            for (size_t i = 0; i < written; i++) mean += (double)all_lats[i];
            mean /= (double)written;
            for (size_t i = 0; i < written; i++) {
                double dev = (double)all_lats[i] - mean;
                stddev += dev * dev;
            }
            stddev = sqrt(stddev / (double)written);

            fprintf(stderr,
                "p50=%.0f p90=%.0f p99=%.0f mean=%.0f stddev=%.0f [%lu samples]\n",
                p50, p90, p99, mean, stddev,
                (unsigned long)written);

            printf(" {\"iter\": %d, \"variant\": \"%s\", \"w\": %d, "
                   "\"p50_cyc\": %.0f, \"p90_cyc\": %.0f, \"p99_cyc\": %.0f, "
                   "\"mean_cyc\": %.0f, \"stddev_cyc\": %.0f, "
                   "\"n_samples\": %lu}%s\n",
                   iter, label, w,
                   p50, p90, p99, mean, stddev,
                   (unsigned long)written,
                   (iter < n_iter - 1 || vi < n_variants - 1) ? "," : "");

            free(all_lats);
        }

        free(iter_sorted);
        free(iter_queries);
        free(iter_eyt);
    }
    printf("]\n");

    if (sorted_arr) free(sorted_arr);
    if (eyt_arr) free(eyt_arr);
    if (queries) free(queries);

    return 0;
}
