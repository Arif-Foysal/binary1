#ifndef SEARCH_H
#define SEARCH_H

#include <stdint.h>
#include <stddef.h>

/* Standard iterative binary search. */
int64_t baseline_search(const int64_t *arr, size_t n, int64_t target);

/* Branchless binary search (no data-dependent branches in loop). */
int64_t branchless_binary_search(const int64_t *arr, size_t n, int64_t target);

/* Wavefront bucketing — single level, uses __builtin_prefetch (T0 hint). */
int64_t wavefront_search(const int64_t *arr, size_t n, int64_t target, int w);

/* Wavefront bucketing — demand-load variant: replaces prefetches with
   volatile demand loads to force MLP regardless of prefetch semantics. */
int64_t wavefront_demand_load(const int64_t *arr, size_t n, int64_t target, int w);

/* Wavefront bucketing — recursive (applies wavefront inside the bucket too). */
int64_t wavefront_recursive(const int64_t *arr, size_t n, int64_t target,
                            int w_outer, int w_inner);

/* Wavefront with prefetch-ahead: prefetches the first few binary search
   steps of each possible bucket after issuing the wavefront probes. */
int64_t wavefront_prefetch_ahead(const int64_t *arr, size_t n, int64_t target,
                                  int w, int prefetch_depth);

/* === Eytzinger (BFS) layout search === */

/* Build Eytzinger (BFS) layout from a sorted array.
   Caller must free the returned array. */
int64_t *eytzinger_build(const int64_t *sorted, size_t n);

/* Search an Eytzinger-layout array (1-indexed).
   Returns 0-based index on match, -1 on not found. */
int64_t eytzinger_search(const int64_t *eyt, size_t n, int64_t target);

#endif /* SEARCH_H */
