#include "search.h"
#include <stdlib.h>

static void eytzinger_build_rec(const int64_t *sorted, int64_t *eyt,
                                 size_t *idx, size_t node, size_t n) {
    if (node > n)
        return;
    eytzinger_build_rec(sorted, eyt, idx, 2 * node, n);
    eyt[node] = sorted[(*idx)++];
    eytzinger_build_rec(sorted, eyt, idx, 2 * node + 1, n);
}

int64_t *eytzinger_build(const int64_t *sorted, size_t n) {
    int64_t *eyt = malloc((n + 1) * sizeof(int64_t));
    if (!eyt)
        return NULL;
    size_t idx = 0;
    eytzinger_build_rec(sorted, eyt, &idx, 1, n);
    return eyt;
}

int64_t eytzinger_search(const int64_t *eyt, size_t n, int64_t target) {
    size_t i = 1;
    while (i <= n) {
        size_t child = 2 * i;
        if (child <= n)
            __builtin_prefetch((const void *)&eyt[child], 0, 0);
        if (eyt[i] == target)
            return (int64_t)i;
        if (eyt[i] < target)
            i = child + 1;
        else
            i = child;
    }
    return -1;
}
