#ifndef PLATFORM_H
#define PLATFORM_H

#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <time.h>

/* ================================================================
 * Portable timing: RDTSC on x86, clock_gettime(ns) on ARM
 * ================================================================ */
#if defined(__x86_64__) || defined(__i386__)
  #include <x86intrin.h>
  static inline uint64_t timer_start(void) {
      _mm_lfence(); uint64_t t = __rdtsc(); _mm_lfence(); return t;
  }
  static inline uint64_t timer_stop(void) {
      _mm_lfence(); uint64_t t = __rdtsc(); _mm_lfence(); return t;
  }
  #define TIMER_UNITS "cycles"
#else
  static inline uint64_t now_ns(void) {
      struct timespec ts;
      clock_gettime(CLOCK_MONOTONIC_RAW, &ts);
      return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
  }
  static inline uint64_t timer_start(void) { return now_ns(); }
  static inline uint64_t timer_stop(void)  { return now_ns(); }
  #define TIMER_UNITS "ns"
#endif

/* ================================================================
 * Portable core pinning (Linux only; macOS = hint, skipped)
 * ================================================================ */
#if defined(__linux__)
  #include <sched.h>
  static inline int pin_core(int core) {
      cpu_set_t cpuset;
      CPU_ZERO(&cpuset);
      CPU_SET(core, &cpuset);
      return sched_setaffinity(0, sizeof(cpuset), &cpuset);
  }
#else
  static inline int pin_core(int core) {
      (void)core;
      return 0; /* non-fatal on macOS */
  }
#endif

#endif /* PLATFORM_H */
