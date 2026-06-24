#include "search.h"

static inline void prefetch(const int64_t *addr) {
    __builtin_prefetch(addr, 0, 0);
}

int64_t wavefront_search(const int64_t *arr, size_t n, int64_t target, int w) {
    if (w <= 1) {
        return baseline_search(arr, n, target);
    }

    size_t stride = n / (size_t)w;

    /* Phase 1: Issue w-1 simultaneous prefetches */
    for (int i = 1; i < w; i++) {
        prefetch(&arr[i * stride]);
    }

    /* Read probed values and identify bucket */
    int64_t prev_val = arr[0];
    int bucket = 0;

    for (int i = 1; i < w; i++) {
        int64_t val = arr[i * stride];
        if (target >= prev_val && target < val) {
            bucket = i - 1;
            goto found_bucket;
        }
        prev_val = val;
    }
    bucket = w - 1;

found_bucket:
    /* Phase 2: Binary search within the bucket */
    size_t bucket_lo = (size_t)bucket * stride;
    size_t bucket_hi = (bucket == w - 1) ? n : (size_t)(bucket + 1) * stride;

    size_t lo = bucket_lo;
    size_t hi = bucket_hi;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        int64_t val = arr[mid];
        if (val < target) {
            lo = mid + 1;
        } else if (val > target) {
            hi = mid;
        } else {
            return (int64_t)mid;
        }
    }
    return -1;
}

int64_t wavefront_recursive(const int64_t *arr, size_t n, int64_t target,
                            int w_outer, int w_inner) {
    if (w_outer <= 1) {
        return wavefront_search(arr, n, target, w_inner);
    }
    if (w_inner <= 1) {
        return wavefront_search(arr, n, target, w_outer);
    }

    size_t outer_stride = n / (size_t)w_outer;

    /* Phase 1: Outer wavefront — issue w_outer-1 prefetches */
    for (int i = 1; i < w_outer; i++) {
        prefetch(&arr[i * outer_stride]);
    }

    /* Identify outer bucket */
    int64_t prev_val = arr[0];
    int bucket = 0;
    for (int i = 1; i < w_outer; i++) {
        int64_t val = arr[i * outer_stride];
        if (target >= prev_val && target < val) {
            bucket = i - 1;
            goto found_outer;
        }
        prev_val = val;
    }
    bucket = w_outer - 1;

found_outer:
    size_t bucket_lo = (size_t)bucket * outer_stride;
    size_t bucket_hi = (bucket == w_outer - 1) ? n : (size_t)(bucket + 1) * outer_stride;
    size_t bucket_n = bucket_hi - bucket_lo;

    /* Phase 2: Inner wavefront within the bucket */
    size_t inner_stride = bucket_n / (size_t)w_inner;
    if (inner_stride == 0) {
        inner_stride = 1;
    }

    for (int i = 1; i < w_inner; i++) {
        prefetch(&arr[bucket_lo + i * inner_stride]);
    }

    prev_val = arr[bucket_lo];
    int inner_bucket = 0;
    for (int i = 1; i < w_inner; i++) {
        int64_t val = arr[bucket_lo + i * inner_stride];
        if (target >= prev_val && target < val) {
            inner_bucket = i - 1;
            goto found_inner;
        }
        prev_val = val;
    }
    inner_bucket = w_inner - 1;

found_inner:
    size_t inner_lo = bucket_lo + (size_t)inner_bucket * inner_stride;
    size_t inner_hi = (inner_bucket == w_inner - 1) ? bucket_hi
                       : bucket_lo + (size_t)(inner_bucket + 1) * inner_stride;

    /* Phase 3: Final binary search in the smallest bucket */
    size_t lo = inner_lo;
    size_t hi = inner_hi;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        int64_t val = arr[mid];
        if (val < target) {
            lo = mid + 1;
        } else if (val > target) {
            hi = mid;
        } else {
            return (int64_t)mid;
        }
    }
    return -1;
}

int64_t wavefront_demand_load(const int64_t *arr, size_t n, int64_t target, int w) {
    if (w <= 1)
        return baseline_search(arr, n, target);

    size_t stride = n / (size_t)w;

    /* Phase 1: Issue w-1 true demand loads to force MLP.
       The volatile array prevents dead-code elimination and
       forces independent load instructions. */
    volatile int64_t probes[32];
    for (int i = 1; i < w; i++)
        probes[i - 1] = arr[i * stride];

    /* Identify bucket using the already-loaded values (cache hits) */
    int64_t prev_val = arr[0];
    int bucket = 0;
    for (int i = 1; i < w; i++) {
        int64_t val = probes[i - 1];
        if (target >= prev_val && target < val) {
            bucket = i - 1;
            goto found_dl;
        }
        prev_val = val;
    }
    bucket = w - 1;

found_dl:
    /* Phase 2: Binary search within bucket */
    size_t bucket_lo = (size_t)bucket * stride;
    size_t bucket_hi = (bucket == w - 1) ? n : (size_t)(bucket + 1) * stride;
    size_t lo = bucket_lo, hi = bucket_hi;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        int64_t val = arr[mid];
        if (val < target)
            lo = mid + 1;
        else if (val > target)
            hi = mid;
        else
            return (int64_t)mid;
    }
    return -1;
}

int64_t wavefront_prefetch_ahead(const int64_t *arr, size_t n, int64_t target,
                                  int w, int prefetch_depth) {
    if (w <= 1) {
        return baseline_search(arr, n, target);
    }

    size_t stride = n / (size_t)w;

    /* Phase 1: Issue w-1 simultaneous prefetches for wavefront probes */
    for (int i = 1; i < w; i++) {
        prefetch(&arr[i * stride]);
    }

    /* Read probed values and identify bucket */
    int64_t prev_val = arr[0];
    int bucket = 0;
    for (int i = 1; i < w; i++) {
        int64_t val = arr[i * stride];
        if (target >= prev_val && target < val) {
            bucket = i - 1;
            goto found_bucket_pa;
        }
        prev_val = val;
    }
    bucket = w - 1;

found_bucket_pa:
    /* Phase 2: Binary search with prefetch-ahead.
       For each step, prefetch midpoints of both possible sub-ranges
       before reading the current midpoint. This overlaps the next
       DRAM access with the current comparison. */
    size_t lo = (size_t)bucket * stride;
    size_t hi = (bucket == w - 1) ? n : (size_t)(bucket + 1) * stride;

    for (int depth = 0; depth < prefetch_depth && (hi - lo) > 1; depth++) {
        size_t mid = lo + (hi - lo) / 2;
        if (mid > lo) {
            size_t child_mid = lo + (mid - lo) / 2;
            prefetch(&arr[child_mid]);
        }
        if (mid + 1 < hi) {
            size_t child_mid = mid + 1 + (hi - mid - 1) / 2;
            prefetch(&arr[child_mid]);
        }
        int64_t val = arr[mid];
        if (val < target) {
            lo = mid + 1;
        } else if (val > target) {
            hi = mid;
        } else {
            return (int64_t)mid;
        }
    }

    /* Finish with standard binary search */
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        int64_t val = arr[mid];
        if (val < target) {
            lo = mid + 1;
        } else if (val > target) {
            hi = mid;
        } else {
            return (int64_t)mid;
        }
    }
    return -1;
}
