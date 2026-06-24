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
#include <sys/mman.h>

/* Timing — uses timer_start/timer_stop from platform.h */

/* PCG32 PRNG */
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

/* Generate sorted array + queries (caller must free) */
static void generate_data(int64_t **arr_out, int64_t **q_out,
                           size_t n, size_t n_queries,
                           uint64_t arr_seed, uint64_t q_seed) {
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

/* Allocate sorted array with a specific alignment offset.
   Returns pointer to array data (at aligned_base + offset_bytes).
   The actual allocation starts at aligned_base.
   Sets alloc_base to the mmap/malloc base for later free. */
static int64_t *alloc_aligned(size_t n, size_t offset_bytes, void **alloc_base) {
    size_t total = n * sizeof(int64_t) + offset_bytes + 4096;
    void *base = malloc(total);
    if (!base) return NULL;
    uintptr_t base_u = (uintptr_t)base;
    uintptr_t aligned = (base_u + 4095) & ~(uintptr_t)4095;
    uintptr_t data = aligned + offset_bytes;
    *alloc_base = base;
    return (int64_t *)data;
}

/* Allocate with huge pages using mmap + MAP_HUGETLB (Linux only).
   Returns actual data pointer; sets alloc_base for later munmap.
   Writes a warning to stderr if huge pages are not available. */
#ifdef __linux__
static int64_t *alloc_hugepage(size_t n, void **alloc_base) {
    size_t size = n * sizeof(int64_t);
    size_t page_size = 2 * 1024 * 1024;
    size_t alloc_size = ((size + page_size - 1) / page_size) * page_size;

    void *map = mmap(NULL, alloc_size, PROT_READ | PROT_WRITE,
                     MAP_PRIVATE | MAP_ANONYMOUS | MAP_HUGETLB,
                     -1, 0);
    if (map == MAP_FAILED) {
        perror("MAP_HUGETLB failed");
        fprintf(stderr, "Huge pages not available, falling back to malloc\n");
        *alloc_base = NULL;
        int64_t *arr = malloc(size);
        return arr;
    }
    volatile int64_t *v = (volatile int64_t *)map;
    for (size_t i = 0; i < alloc_size / sizeof(int64_t); i++) v[i] = 0;
    *alloc_base = (void *)map;
    return (int64_t *)map;
}
#else
static int64_t *alloc_hugepage(size_t n, void **alloc_base) {
    (void)n; *alloc_base = NULL;
    fprintf(stderr, "MAP_HUGETLB not available on this platform\n");
    return NULL;
}
#endif

/* Allocate with transparent huge page hint via madvise(MADV_HUGEPAGE) (Linux only) */
#ifdef __linux__
static int64_t *alloc_thp(size_t n, void **alloc_base) {
    size_t size = n * sizeof(int64_t);
    void *base = NULL;
    int ret = posix_memalign(&base, 2 * 1024 * 1024, size);
    if (ret || !base) {
        perror("posix_memalign for THP");
        *alloc_base = NULL;
        int64_t *arr = malloc(size);
        return arr;
    }
    madvise(base, size, MADV_HUGEPAGE);
    volatile int64_t *v = (volatile int64_t *)base;
    for (size_t i = 0; i < size / sizeof(int64_t); i++) v[i] = 0;
    *alloc_base = base;
    return (int64_t *)base;
}
#else
static int64_t *alloc_thp(size_t n, void **alloc_base) {
    (void)n;
    *alloc_base = NULL;
    int64_t *arr = malloc(n * sizeof(int64_t));
    return arr;
}
#endif



/* ================================================================
 * Main
 * ================================================================ */
int main(int argc, char **argv) {
    if (argc < 4) {
        fprintf(stderr, "Usage:\n");
        fprintf(stderr, "  %s alignment <N> <n_queries> <n_reps>\n", argv[0]);
        fprintf(stderr, "  %s hugepage  <N> <n_queries> <n_reps>\n", argv[0]);
        fprintf(stderr, "  %s thp       <N> <n_queries> <n_reps>\n", argv[0]);
        return 1;
    }

    char *mode = argv[1];
    size_t n = atol(argv[2]);
    size_t n_queries = atol(argv[3]);
    size_t n_reps = atol(argv[4]);

    /* Pin to core 0 (hint on macOS) */
    pin_core(0);

    /* Fixed seeds for reproducibility */
    uint64_t arr_seed = 42;
    uint64_t q_seed = 12345;

    if (strcmp(mode, "alignment") == 0) {
        /* Test alignment offsets: 0, 64, 128, 192, 256 bytes */
        int offsets[] = {0, 64, 128, 192, 256};
        int n_offsets = sizeof(offsets) / sizeof(offsets[0]);

        printf("[\n");
        for (int oi = 0; oi < n_offsets; oi++) {
            int off = offsets[oi];
            fprintf(stderr, "\n--- Alignment offset %d bytes ---\n", off);

            /* Generate data */
            int64_t *arr_data, *queries;
            generate_data(&arr_data, &queries, n, n_queries, arr_seed, q_seed);

            /* Allocate aligned array */
            void *alloc_base = NULL;
            int64_t *aligned_arr = alloc_aligned(n, (size_t)off, &alloc_base);
            if (!aligned_arr) {
                fprintf(stderr, "Allocation failed\n");
                free(arr_data); free(queries);
                continue;
            }
            /* Copy sorted data to aligned array */
            memcpy(aligned_arr, arr_data, n * sizeof(int64_t));
            free(arr_data);

            /* Run baseline */
            fprintf(stderr, "  Baseline... ");
            double base_med = 0;
            {
                uint64_t *lats = malloc(n_queries * n_reps * sizeof(uint64_t));
                size_t written = 0;
                for (size_t rep = 0; rep < n_reps; rep++) {
                    for (size_t qi = 0; qi < n_queries; qi++) {
                        uint64_t s = timer_start();
                        baseline_search(aligned_arr, n, queries[qi]);
                        uint64_t e = timer_stop();
                        lats[written++] = e - s;
                    }
                }
                qsort(lats, written, sizeof(uint64_t), cmp_uint64);
                if (written % 2 == 0)
                    base_med = (double)(lats[written/2 - 1] + lats[written/2]) / 2.0;
                else
                    base_med = (double)lats[written/2];
                free(lats);
                fprintf(stderr, "%.0f cyc\n", base_med);
            }

            /* Run wavefront w=7 */
            fprintf(stderr, "  Wavefront w=7... ");
            double wf_med = 0;
            {
                uint64_t *lats = malloc(n_queries * n_reps * sizeof(uint64_t));
                size_t written = 0;
                for (size_t rep = 0; rep < n_reps; rep++) {
                    for (size_t qi = 0; qi < n_queries; qi++) {
                        uint64_t s = timer_start();
                        wavefront_search(aligned_arr, n, queries[qi], 7);
                        uint64_t e = timer_stop();
                        lats[written++] = e - s;
                    }
                }
                qsort(lats, written, sizeof(uint64_t), cmp_uint64);
                if (written % 2 == 0)
                    wf_med = (double)(lats[written/2 - 1] + lats[written/2]) / 2.0;
                else
                    wf_med = (double)lats[written/2];
                free(lats);
                fprintf(stderr, "%.0f cyc\n", wf_med);
            }

            double speedup = (base_med - wf_med) / base_med * 100.0;
            fprintf(stderr, "  Speedup: +%.1f%%\n", speedup);

            printf(" {\"mode\": \"alignment\", \"offset_bytes\": %d, "
                   "\"base_cyc\": %.0f, \"wf_cyc\": %.0f, "
                   "\"speedup_pct\": %.1f}%s\n",
                   off, base_med, wf_med, speedup,
                   (oi < n_offsets - 1) ? "," : "");

            free(alloc_base);
            free(queries);
        }
        printf("]\n");

    } else if (strcmp(mode, "hugepage") == 0 || strcmp(mode, "thp") == 0) {
        bool use_thp = (strcmp(mode, "thp") == 0);

        printf("[\n");

        /* Test 1: Regular malloc baseline */
        fprintf(stderr, "\n--- Baseline (malloc) ---\n");
        {
            int64_t *arr_data, *queries;
            generate_data(&arr_data, &queries, n, n_queries, arr_seed, q_seed);
            double base_med = 0, wf_med = 0;

            fprintf(stderr, "  Baseline... ");
            {
                uint64_t *lats = malloc(n_queries * n_reps * sizeof(uint64_t));
                size_t written = 0;
                for (size_t rep = 0; rep < n_reps; rep++) {
                    for (size_t qi = 0; qi < n_queries; qi++) {
                        uint64_t s = timer_start();
                        baseline_search(arr_data, n, queries[qi]);
                        uint64_t e = timer_stop();
                        lats[written++] = e - s;
                    }
                }
                qsort(lats, written, sizeof(uint64_t), cmp_uint64);
                base_med = (written % 2 == 0)
                    ? (double)(lats[written/2 - 1] + lats[written/2]) / 2.0
                    : (double)lats[written/2];
                free(lats);
                fprintf(stderr, "%.0f cyc\n", base_med);
            }

            fprintf(stderr, "  Wavefront w=7... ");
            {
                uint64_t *lats = malloc(n_queries * n_reps * sizeof(uint64_t));
                size_t written = 0;
                for (size_t rep = 0; rep < n_reps; rep++) {
                    for (size_t qi = 0; qi < n_queries; qi++) {
                        uint64_t s = timer_start();
                        wavefront_search(arr_data, n, queries[qi], 7);
                        uint64_t e = timer_stop();
                        lats[written++] = e - s;
                    }
                }
                qsort(lats, written, sizeof(uint64_t), cmp_uint64);
                wf_med = (written % 2 == 0)
                    ? (double)(lats[written/2 - 1] + lats[written/2]) / 2.0
                    : (double)lats[written/2];
                free(lats);
                fprintf(stderr, "%.0f cyc (speedup +%.1f%%)\n",
                        wf_med, (base_med - wf_med) / base_med * 100.0);
            }

            printf(" {\"mode\": \"malloc\", \"base_cyc\": %.0f, \"wf_cyc\": %.0f, "
                   "\"speedup_pct\": %.1f},\n",
                   base_med, wf_med, (base_med - wf_med) / base_med * 100.0);

            free(arr_data); free(queries);
        }

        /* Test 2: Huge pages */
        if (!use_thp) {
            fprintf(stderr, "\n--- Huge Pages (MAP_HUGETLB) ---\n");
            void *hp_base = NULL;
            int64_t *hp_arr = alloc_hugepage(n, &hp_base);

            if (hp_arr) {
                int64_t *arr_data, *queries;
                generate_data(&arr_data, &queries, n, n_queries, arr_seed, q_seed);
                memcpy(hp_arr, arr_data, n * sizeof(int64_t));
                free(arr_data);

                double base_med = 0, wf_med = 0;

                fprintf(stderr, "  Baseline... ");
                {
                    uint64_t *lats = malloc(n_queries * n_reps * sizeof(uint64_t));
                    size_t written = 0;
                    for (size_t rep = 0; rep < n_reps; rep++) {
                        for (size_t qi = 0; qi < n_queries; qi++) {
                            uint64_t s = timer_start();
                            baseline_search(hp_arr, n, queries[qi]);
                            uint64_t e = timer_stop();
                            lats[written++] = e - s;
                        }
                    }
                    qsort(lats, written, sizeof(uint64_t), cmp_uint64);
                    base_med = (written % 2 == 0)
                        ? (double)(lats[written/2 - 1] + lats[written/2]) / 2.0
                        : (double)lats[written/2];
                    free(lats);
                    fprintf(stderr, "%.0f cyc\n", base_med);
                }

                fprintf(stderr, "  Wavefront w=7... ");
                {
                    uint64_t *lats = malloc(n_queries * n_reps * sizeof(uint64_t));
                    size_t written = 0;
                    for (size_t rep = 0; rep < n_reps; rep++) {
                        for (size_t qi = 0; qi < n_queries; qi++) {
                            uint64_t s = timer_start();
                            wavefront_search(hp_arr, n, queries[qi], 7);
                            uint64_t e = timer_stop();
                            lats[written++] = e - s;
                        }
                    }
                    qsort(lats, written, sizeof(uint64_t), cmp_uint64);
                    wf_med = (written % 2 == 0)
                        ? (double)(lats[written/2 - 1] + lats[written/2]) / 2.0
                        : (double)lats[written/2];
                    free(lats);
                    fprintf(stderr, "%.0f cyc (speedup +%.1f%%)\n",
                            wf_med, (base_med - wf_med) / base_med * 100.0);
                }

                printf(" {\"mode\": \"hugepage\", \"base_cyc\": %.0f, \"wf_cyc\": %.0f, "
                       "\"speedup_pct\": %.1f},\n",
                       base_med, wf_med, (base_med - wf_med) / base_med * 100.0);

                free(queries);
                if (hp_base) munmap(hp_base, ((n * sizeof(int64_t) + (2*1024*1024) - 1) / (2*1024*1024)) * (2*1024*1024));
            }
        } else {
            /* THP variant */
            fprintf(stderr, "\n--- Transparent Huge Pages (madvise) ---\n");
            void *thp_base = NULL;
            int64_t *thp_arr = alloc_thp(n, &thp_base);

            if (thp_arr) {
                int64_t *arr_data, *queries;
                generate_data(&arr_data, &queries, n, n_queries, arr_seed, q_seed);
                memcpy(thp_arr, arr_data, n * sizeof(int64_t));
                free(arr_data);

                double base_med = 0, wf_med = 0;

                fprintf(stderr, "  Baseline... ");
                {
                    uint64_t *lats = malloc(n_queries * n_reps * sizeof(uint64_t));
                    size_t written = 0;
                    for (size_t rep = 0; rep < n_reps; rep++) {
                        for (size_t qi = 0; qi < n_queries; qi++) {
                            uint64_t s = timer_start();
                            baseline_search(thp_arr, n, queries[qi]);
                            uint64_t e = timer_stop();
                            lats[written++] = e - s;
                        }
                    }
                    qsort(lats, written, sizeof(uint64_t), cmp_uint64);
                    base_med = (written % 2 == 0)
                        ? (double)(lats[written/2 - 1] + lats[written/2]) / 2.0
                        : (double)lats[written/2];
                    free(lats);
                    fprintf(stderr, "%.0f cyc\n", base_med);
                }

                fprintf(stderr, "  Wavefront w=7... ");
                {
                    uint64_t *lats = malloc(n_queries * n_reps * sizeof(uint64_t));
                    size_t written = 0;
                    for (size_t rep = 0; rep < n_reps; rep++) {
                        for (size_t qi = 0; qi < n_queries; qi++) {
                            uint64_t s = timer_start();
                            wavefront_search(thp_arr, n, queries[qi], 7);
                            uint64_t e = timer_stop();
                            lats[written++] = e - s;
                        }
                    }
                    qsort(lats, written, sizeof(uint64_t), cmp_uint64);
                    wf_med = (written % 2 == 0)
                        ? (double)(lats[written/2 - 1] + lats[written/2]) / 2.0
                        : (double)lats[written/2];
                    free(lats);
                    fprintf(stderr, "%.0f cyc (speedup +%.1f%%)\n",
                            wf_med, (base_med - wf_med) / base_med * 100.0);
                }

                printf(" {\"mode\": \"thp\", \"base_cyc\": %.0f, \"wf_cyc\": %.0f, "
                       "\"speedup_pct\": %.1f}\n",
                       base_med, wf_med, (base_med - wf_med) / base_med * 100.0);

                free(queries);
                free(thp_base);
            }
        }

        printf("]\n");
    } else {
        fprintf(stderr, "Unknown mode: %s\n", mode);
        return 1;
    }

    return 0;
}
