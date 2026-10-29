#include <stdint.h>

/*
 * Kept in a separate translation unit so the compiler cannot prove that a
 * benchmark stream has no observable result and remove its loads or stores.
 */
__attribute__((noinline)) void microbench_consume(const void *address,
                                                  uint64_t value) {
  asm volatile("" : : "r"(address), "r"(value) : "memory");
}
