#include "search.h"

int64_t baseline_search(const int64_t *arr, size_t n, int64_t target) {
    size_t lo = 0;
    size_t hi = n;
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

int64_t branchless_binary_search(const int64_t *arr, size_t n, int64_t target) {
    const int64_t *base = arr;
    size_t n_remaining = n;
    while (n_remaining > 1) {
        size_t half = n_remaining / 2;
        size_t mid_index = (n_remaining - 1) / 2;
        int64_t val = base[mid_index];
        base = (val < target) ? base + half : base;
        n_remaining -= half;
    }
    if (n_remaining > 0 && base[0] == target)
        return (int64_t)(base - arr);
    return -1;
}
