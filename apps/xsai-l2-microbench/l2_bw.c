#include <platform.h>

#include <stdio.h>
#include <string.h>

#include "ame.h"

#ifndef MB_WORKING_SET_BYTES
#define MB_WORKING_SET_BYTES (128 * 1024)
#endif

#ifndef MB_REPETITIONS
#define MB_REPETITIONS 32
#endif

#ifndef MB_MODE
#define MB_MODE "all"
#endif

#define TILE_M 128
#define TILE_K 64
#define TILE_N 128

#define CUTE_AB_TILE_BYTES (TILE_M * TILE_K)
/* CUTE's INT8 MQMA accumulator is stored as one 32-bit value per C element. */
#define CUTE_C_TILE_BYTES (TILE_M * TILE_N * 4)

#if MB_WORKING_SET_BYTES < CUTE_AB_TILE_BYTES * 2
#error "MB_WORKING_SET_BYTES must hold one A/B CUTE tile pair"
#endif

#if MB_WORKING_SET_BYTES < CUTE_C_TILE_BYTES
#error "MB_WORKING_SET_BYTES must hold one CUTE C tile"
#endif

#if MB_WORKING_SET_BYTES % (CUTE_AB_TILE_BYTES * 2) != 0
#error "MB_WORKING_SET_BYTES must be divisible by 16 KiB"
#endif

#if MB_WORKING_SET_BYTES % CUTE_C_TILE_BYTES != 0
#error "MB_WORKING_SET_BYTES must be divisible by 64 KiB"
#endif

#define CPU_WORDS (MB_WORKING_SET_BYTES / sizeof(uint64_t))
#define CUTE_READ_SLOTS (MB_WORKING_SET_BYTES / (CUTE_AB_TILE_BYTES * 2))
#define CUTE_WRITE_SLOTS (MB_WORKING_SET_BYTES / CUTE_C_TILE_BYTES)

extern void microbench_consume(const void *address, uint64_t value);

/* These buffers must live in DRAM, not in the AM image's tiny flash.  Each
 * stream is independently 64B-aligned; bank placement is configurable later
 * once the HBL2 bank-index function is exposed by RTL. */
static uint64_t *cpu_data;
static int8_t *cute_a;
static int8_t *cute_b;
static int32_t *cute_c;

static int mode_needs_cpu(void) {
  return strcmp(MB_MODE, "all") == 0 || strcmp(MB_MODE, "cpu-read") == 0 ||
         strcmp(MB_MODE, "cpu-write") == 0;
}

static int mode_needs_cute_read(void) {
  return strcmp(MB_MODE, "all") == 0 || strcmp(MB_MODE, "cute-read") == 0;
}

static int mode_needs_cute_write(void) {
  return strcmp(MB_MODE, "all") == 0 || strcmp(MB_MODE, "cute-write") == 0;
}

typedef struct {
  uint64_t cpu_read_bytes;
  uint64_t cpu_write_bytes;
  uint64_t cute_read_bytes;
  uint64_t cute_write_bytes;
} traffic_bytes;

typedef void (*bench_fn)(void);

static void configure_i8_tile(void) {
  int ignored;
  AME_SET_I8();
  MSETTILEM(ignored, TILE_M);
  MSETTILEK(ignored, TILE_K);
  MSETTILEN(ignored, TILE_N);
}

static void *alloc_aligned_64(size_t bytes) {
  void *raw = malloc(bytes + 63);
  if (!raw)
    return NULL;
  uintptr_t aligned = ((uintptr_t)raw + 63U) & ~(uintptr_t)63U;
  return (void *)aligned;
}

static int allocate_data(void) {
  if (mode_needs_cpu()) {
    cpu_data = alloc_aligned_64(MB_WORKING_SET_BYTES);
    if (!cpu_data)
      return 0;
  }
  if (mode_needs_cute_read()) {
    cute_a = alloc_aligned_64(CUTE_READ_SLOTS * CUTE_AB_TILE_BYTES);
    cute_b = alloc_aligned_64(CUTE_READ_SLOTS * CUTE_AB_TILE_BYTES);
    if (!cute_a || !cute_b)
      return 0;
  }
  if (mode_needs_cute_write()) {
    cute_c = alloc_aligned_64(CUTE_WRITE_SLOTS * CUTE_C_TILE_BYTES);
    if (!cute_c)
      return 0;
  }
  return 1;
}

static uint64_t cpu_read_stream(void) {
  uint64_t sum0 = 0;
  uint64_t sum1 = 0;
  uint64_t sum2 = 0;
  uint64_t sum3 = 0;

  for (size_t i = 0; i < CPU_WORDS; i += 4) {
    sum0 += cpu_data[i + 0];
    sum1 += cpu_data[i + 1];
    sum2 += cpu_data[i + 2];
    sum3 += cpu_data[i + 3];
  }
  uint64_t sum = sum0 + sum1 + sum2 + sum3;
  microbench_consume(cpu_data, sum);
  return sum;
}

static void cpu_write_stream(void) {
  for (size_t i = 0; i < CPU_WORDS; i += 4) {
    uint64_t value = (uint64_t)i * 0x9e3779b97f4a7c15ULL;
    cpu_data[i + 0] = value;
    cpu_data[i + 1] = value + 1;
    cpu_data[i + 2] = value + 2;
    cpu_data[i + 3] = value + 3;
  }
  microbench_consume(cpu_data, cpu_data[CPU_WORDS - 1]);
}

static void cute_begin_read(void) {
  MSYNCRESET();
  configure_i8_tile();
  asm volatile("fence rw, rw" ::: "memory");
  for (size_t slot = 0; slot < CUTE_READ_SLOTS; ++slot) {
    MLAE8(tr0, &cute_a[slot * CUTE_AB_TILE_BYTES], TILE_K);
    MLBE8(tr1, &cute_b[slot * CUTE_AB_TILE_BYTES], TILE_K);
  }
  MRELEASE();
}

static void cute_begin_write(void) {
  MSYNCRESET();
  configure_i8_tile();
  MZERO_ACC(acc0);
  for (size_t slot = 0; slot < CUTE_WRITE_SLOTS; ++slot)
    MSCE32(acc0, &cute_c[slot * TILE_M * TILE_N],
           TILE_N * (int)sizeof(int32_t));
  MRELEASE();
}

static void cute_wait(void) {
  int token = 1;
  MACQUIRE(token);
}

static void run_cpu_read(void) { (void)cpu_read_stream(); }

static void run_cpu_write(void) { cpu_write_stream(); }

static void run_cute_read(void) {
  cute_begin_read();
  cute_wait();
}

static void run_cute_write(void) {
  cute_begin_write();
  cute_wait();
}

static void initialize_data(void) {
  if (cpu_data) {
    for (size_t i = 0; i < CPU_WORDS; ++i)
      cpu_data[i] = (uint64_t)i * 0x100000001b3ULL;
  }
  if (cute_a && cute_b) {
    for (size_t slot = 0; slot < CUTE_READ_SLOTS; ++slot) {
      for (size_t i = 0; i < CUTE_AB_TILE_BYTES; ++i) {
        cute_a[slot * CUTE_AB_TILE_BYTES + i] = (int8_t)(i + slot * 3);
        cute_b[slot * CUTE_AB_TILE_BYTES + i] = (int8_t)(i * 5 + slot);
      }
    }
  }
  if (cute_c)
    memset(cute_c, 0, CUTE_WRITE_SLOTS * CUTE_C_TILE_BYTES);

  /* Populate the CPU path while naturally leaving only the last part in L1D.
   * CUTE modes do their own untimed warmup in measure(), which avoids making a
   * CPU-only experiment depend on CUTE availability. */
  if (cpu_data)
    (void)cpu_read_stream();
}

static uint64_t total_bytes(traffic_bytes traffic) {
  return traffic.cpu_read_bytes + traffic.cpu_write_bytes +
         traffic.cute_read_bytes + traffic.cute_write_bytes;
}

static void measure(const char *name, bench_fn fn, traffic_bytes per_run) {
  fn(); /* warmup: excludes instruction-cache and CUTE setup cold effects */

  unsigned long start = perf_clock();
  for (int repeat = 0; repeat < MB_REPETITIONS; ++repeat)
    fn();
  unsigned long end = perf_clock();

  const unsigned long cycles = end - start;
  const uint64_t bytes_per_run = total_bytes(per_run);
  const uint64_t total = bytes_per_run * MB_REPETITIONS;
  const double bytes_per_cycle =
      cycles == 0 ? 0.0 : (double)total / (double)cycles;

  printf("[l2-microbench] mode=%-15s cycles=%lu runs=%d "
         "cpu-r=%llu cpu-w=%llu cute-r=%llu cute-w=%llu "
         "payload/run=%llu B/cycle=%.4f\n",
         name, cycles, MB_REPETITIONS,
         (unsigned long long)per_run.cpu_read_bytes,
         (unsigned long long)per_run.cpu_write_bytes,
         (unsigned long long)per_run.cute_read_bytes,
         (unsigned long long)per_run.cute_write_bytes,
         (unsigned long long)bytes_per_run, bytes_per_cycle);
}

typedef struct {
  const char *name;
  bench_fn fn;
  traffic_bytes traffic;
} bench_case;

static const bench_case cases[] = {
    {"cpu-read", run_cpu_read, {.cpu_read_bytes = MB_WORKING_SET_BYTES}},
    {"cpu-write", run_cpu_write, {.cpu_write_bytes = MB_WORKING_SET_BYTES}},
    {"cute-read", run_cute_read, {.cute_read_bytes = MB_WORKING_SET_BYTES}},
    {"cute-write", run_cute_write, {.cute_write_bytes = MB_WORKING_SET_BYTES}},
};

static void print_usage(void) {
  printf("[l2-microbench] invalid build-time MODE=%s\n", MB_MODE);
  printf("  valid MODE values: cpu-read cpu-write cute-read cute-write all\n");
}

int main(void) {
  INIT();
  if (!allocate_data()) {
    printf("[l2-microbench] allocation failed\n");
    return 1;
  }
  initialize_data();

  const char *requested = MB_MODE;
  if (strcmp(requested, "all") == 0) {
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
      measure(cases[i].name, cases[i].fn, cases[i].traffic);
    return 0;
  }

  for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
    if (strcmp(requested, cases[i].name) == 0) {
      measure(cases[i].name, cases[i].fn, cases[i].traffic);
      return 0;
    }
  }

  print_usage();
  return 2;
}
