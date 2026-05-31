#include <stdint.h>
#include <string.h>
#include "ame.h"
#include <klib.h>

typedef struct {
    const char *name;
    int M;
    int K;
    int N;
    int stride_bytes;
} load_only_case_t;

typedef struct {
    const char *name;
    int M;
    int N;
    int stride_bytes;
} c_load_only_case_t;

typedef struct {
    const char *name;
    int M;
    int K;
    int N;
} load_edge_case_t;

#define AB_TEST_STRIDE_BYTES 64
#define C_TEST_STRIDE_BYTES (AME_TILE_N * (int)sizeof(int32_t))

#define AB_EDGE_K_MAX 0
#define AB_EDGE_K_MAX_MINUS_1 -1
#define AB_EDGE_K_HALF -2
#define AB_EDGE_K_HALF_PLUS_1 -3

// DefaultMatrixConfig currently enables 8-bit and 16-bit source loads. Keep
// 32-bit A/B load cases available for configs that enable 32-bit source decode.
#ifndef AME_RUN_AB32_LOAD_TESTS
#define AME_RUN_AB32_LOAD_TESTS 0
#endif

static int ame_dtype_bytes(int dtype_bits) {
    return dtype_bits / 8;
}

static const char *ame_dtype_name(int dtype_bits) {
    switch (dtype_bits) {
        case 8: return "int8";
        case 16: return "int16";
        case 32: return "int32";
        default: return "unknown";
    }
}

static const char *ame_ab_load_type_name(int dtype_bits, int is_float) {
    switch (dtype_bits) {
        case 8: return "int8";
        case 16: return is_float ? "fp16" : "int16";
        case 32: return is_float ? "fp32" : "int32";
        default: return "unknown";
    }
}

static int ame_max_int(int a, int b) {
    return a > b ? a : b;
}

static int ame_min_int(int a, int b) {
    return a < b ? a : b;
}

static int ame_resolve_edge_k(int k_spec, int max_k) {
    if (k_spec > 0) {
        return ame_min_int(k_spec, max_k);
    }

    switch (k_spec) {
        case AB_EDGE_K_MAX:
            return max_k;
        case AB_EDGE_K_MAX_MINUS_1:
            return ame_max_int(1, max_k - 1);
        case AB_EDGE_K_HALF:
            return ame_max_int(1, max_k / 2);
        case AB_EDGE_K_HALF_PLUS_1:
            return ame_min_int(max_k, ame_max_int(1, max_k / 2 + 1));
        default:
            return 1;
    }
}

static void ame_ab_load_a(int dtype_bits, const void *src, int stride_bytes) {
    switch (dtype_bits) {
        case 8:
            MLAE8(tr0, src, stride_bytes);
            break;
        case 16:
            MLAE16(tr0, src, stride_bytes);
            break;
        case 32:
            MLAE32(tr0, src, stride_bytes);
            break;
        default:
            printf("  [FAIL] unsupported A load dtype bits=%d\n", dtype_bits);
            break;
    }
}

static void ame_ab_load_b(int dtype_bits, const void *src, int stride_bytes) {
    switch (dtype_bits) {
        case 8:
            MLBE8(tr1, src, stride_bytes);
            break;
        case 16:
            MLBE16(tr1, src, stride_bytes);
            break;
        case 32:
            MLBE32(tr1, src, stride_bytes);
            break;
        default:
            printf("  [FAIL] unsupported B load dtype bits=%d\n", dtype_bits);
            break;
    }
}

static void ame_c_load(int dtype_bits, const void *src, int stride_bytes) {
    switch (dtype_bits) {
        case 8:
            MLCE8(acc0, src, stride_bytes);
            break;
        case 16:
            MLCE16(acc0, src, stride_bytes);
            break;
        case 32:
            MLCE32(acc0, src, stride_bytes);
            break;
        default:
            printf("  [FAIL] unsupported C load dtype bits=%d\n", dtype_bits);
            break;
    }
}

static uint32_t ame_prng_next(uint32_t *state) {
    uint32_t x = *state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *state = x;
    return x;
}

static void fill_i8_full_random_pattern(void *buf, int rows, int stride_bytes, int seed) {
    int8_t *p = (int8_t *)buf;
    uint32_t state = (uint32_t)seed;
    for (int r = 0; r < rows; r++) {
        for (int c = 0; c < stride_bytes; c++) {
            int idx = r * stride_bytes + c;
            uint8_t v = (uint8_t)(ame_prng_next(&state) & 0xffu);
            p[idx] = (int8_t)(v == 0 ? 1 : v);
        }
    }
}

static void fill_i32_full_random_pattern(void *buf, int rows, int cols, int stride_bytes, int seed) {
    uint8_t *p = (uint8_t *)buf;
    uint32_t state = (uint32_t)seed;
    for (int r = 0; r < rows; r++) {
        for (int c = 0; c < cols; c++) {
            int32_t *slot = (int32_t *)(p + r * stride_bytes + c * (int)sizeof(int32_t));
            int32_t v = (int32_t)ame_prng_next(&state);
            *slot = (v == 0 ? 1 : v);
        }
    }
}

static void ame_sync_reset_token(void) {
    asm volatile("msyncreset tok0" ::: "memory");
}

static void ame_release_and_wait(void) {
    asm volatile("mrelease tok0" ::: "memory");
    int acquire_target = 1;
    asm volatile("macquire %0,tok0" :: "r"(acquire_target) : "memory");
}

static void clear_load_regs_for_supported_types(const void *zero_a, const void *zero_b,
                                                const char *reason) {
    const int ab_dtype_bits = 8;
    const int ab_bytes = ame_dtype_bytes(ab_dtype_bits);
    const int max_k = AME_TILE_K / ab_bytes;
    int tmp;

    ame_sync_reset_token();
    MSETTILEM(tmp, AME_TILE_M);
    MSETTILEK(tmp, max_k);
    MSETTILEN(tmp, AME_TILE_N);

    printf("  [LOAD-CLEAR] %s: tr0 A 128x%d, tr1 B %dx128, A/B=%s\n",
           reason, max_k, max_k, ame_dtype_name(ab_dtype_bits));

    MLAE8(tr0, zero_a, max_k * ab_bytes);
    MLBE8(tr1, zero_b, max_k * ab_bytes);
    ame_release_and_wait();
}

static void clear_c_acc_for_i32(const void *zero_c, const char *reason) {
    const int c_dtype_bits = 32;
    const int c_bytes = ame_dtype_bytes(c_dtype_bits);
    const int stride_bytes = AME_TILE_N * c_bytes;
    int tmp;

    ame_sync_reset_token();
    MSETTILEM(tmp, AME_TILE_M);
    MSETTILEK(tmp, 1);
    MSETTILEN(tmp, AME_TILE_N);
    MZERO_ACC(acc0);

    printf("  [C-CLEAR] %s: acc0 C 128x128, C=%s, stride=%d bytes\n",
           reason, ame_dtype_name(c_dtype_bits), stride_bytes);

    MLCE32(acc0, zero_c, stride_bytes);
    ame_release_and_wait();
}

static void run_load_only_case(const load_only_case_t *tc, const void *A, const void *B,
                               int dtype_bits, int is_float) {
    const int stride_bytes = AB_TEST_STRIDE_BYTES;
    const char *dtype_name = ame_ab_load_type_name(dtype_bits, is_float);
    int tmp;

    printf("  [LOAD] case=%s A/B=%s\n", tc->name, dtype_name);
    printf("         A -> tr0: %dx%d, stride=%d bytes\n", tc->M, tc->K, stride_bytes);
    printf("         B -> tr1: logical %dx%d, memory B^T %dx%d, stride=%d bytes\n",
           tc->K, tc->N, tc->N, tc->K, stride_bytes);

    ame_sync_reset_token();
    MSETTILEM(tmp, tc->M);
    MSETTILEK(tmp, tc->K);
    MSETTILEN(tmp, tc->N);

    ame_ab_load_a(dtype_bits, A, stride_bytes);
    printf("         A矩阵成功load到 tr0\n");
    ame_ab_load_b(dtype_bits, B, stride_bytes);
    printf("         B矩阵成功load到 tr1\n");
    ame_release_and_wait();

    printf("  [PASS] LOAD sequence emitted for %s; difftest checks register contents when enabled.\n", tc->name);

}

static void run_c_load_only_case(const c_load_only_case_t *tc, const void *C,
                                 int dtype_bits) {
    const int c_bytes = ame_dtype_bytes(dtype_bits);
    const int stride_bytes = AME_TILE_N * c_bytes;
    int tmp;

    printf("  [C-LOAD] case=%s C=%s\n", tc->name, ame_dtype_name(dtype_bits));
    printf("           C -> acc0: %dx%d, stride=%d bytes\n", tc->M, tc->N, stride_bytes);

    ame_sync_reset_token();
    MSETTILEM(tmp, tc->M);
    MSETTILEK(tmp, 1);
    MSETTILEN(tmp, tc->N);
    MZERO_ACC(acc0);

    ame_c_load(dtype_bits, C, stride_bytes);
    printf("           C矩阵成功load到 acc0\n");
    ame_release_and_wait();

    printf("  [PASS] C-LOAD sequence emitted for %s; difftest checks accumulator contents when enabled.\n",
           tc->name);

}

static int run_generated_ab_edge_cases(const void *A, const void *B,
                                       const void *zero_a, const void *zero_b,
                                       int dtype_bits, int is_float) {
    static const load_edge_case_t edge_cases[] = {
        {"edge_m001_k001_n001", 1, 1, 1},
        {"edge_m002_k001_n001", 2, 1, 1},
        {"edge_m007_k001_n001", 7, 1, 1},
        {"edge_m008_k001_n001", 8, 1, 1},
        {"edge_m009_k001_n001", 9, 1, 1},
        {"edge_m015_k001_n001", 15, 1, 1},
        {"edge_m016_k001_n001", 16, 1, 1},
        {"edge_m017_k001_n001", 17, 1, 1},
        {"edge_m031_k001_n001", 31, 1, 1},
        {"edge_m032_k001_n001", 32, 1, 1},
        {"edge_m033_k001_n001", 33, 1, 1},
        {"edge_m063_k001_n001", 63, 1, 1},
        {"edge_m064_k001_n001", 64, 1, 1},
        {"edge_m065_k001_n001", 65, 1, 1},
        {"edge_m095_k001_n001", 95, 1, 1},
        {"edge_m096_k001_n001", 96, 1, 1},
        {"edge_m097_k001_n001", 97, 1, 1},
        {"edge_m127_k001_n001", 127, 1, 1},
        {"edge_m128_k001_n001", 128, 1, 1},

        {"edge_m001_k001_n007", 1, 1, 7},
        {"edge_m001_k001_n008", 1, 1, 8},
        {"edge_m001_k001_n009", 1, 1, 9},
        {"edge_m001_k001_n015", 1, 1, 15},
        {"edge_m001_k001_n016", 1, 1, 16},
        {"edge_m001_k001_n017", 1, 1, 17},
        {"edge_m001_k001_n031", 1, 1, 31},
        {"edge_m001_k001_n032", 1, 1, 32},
        {"edge_m001_k001_n033", 1, 1, 33},
        {"edge_m001_k001_n063", 1, 1, 63},
        {"edge_m001_k001_n064", 1, 1, 64},
        {"edge_m001_k001_n065", 1, 1, 65},
        {"edge_m001_k001_n095", 1, 1, 95},
        {"edge_m001_k001_n096", 1, 1, 96},
        {"edge_m001_k001_n097", 1, 1, 97},
        {"edge_m001_k001_n127", 1, 1, 127},
        {"edge_m001_k001_n128", 1, 1, 128},

        {"edge_m007_k007_n007", 7, 7, 7},
        {"edge_m008_k008_n008", 8, 8, 8},
        {"edge_m009_k007_n009", 9, 7, 9},
        {"edge_m015_k015_n015", 15, 15, 15},
        {"edge_m016_k016_n016", 16, 16, 16},
        {"edge_m017_k015_n017", 17, 15, 17},
        {"edge_m031_k015_n031", 31, 15, 31},
        {"edge_m032_k016_n032", 32, 16, 32},
        {"edge_m033_k015_n033", 33, 15, 33},
        {"edge_m063_kHALF_n063", 63, AB_EDGE_K_HALF, 63},
        {"edge_m064_kHALF1_n064", 64, AB_EDGE_K_HALF_PLUS_1, 64},
        {"edge_m065_kHALF_n065", 65, AB_EDGE_K_HALF, 65},
        {"edge_m095_kMAX1_n095", 95, AB_EDGE_K_MAX_MINUS_1, 95},
        {"edge_m096_kMAX_n096", 96, AB_EDGE_K_MAX, 96},
        {"edge_m097_kMAX1_n097", 97, AB_EDGE_K_MAX_MINUS_1, 97},
        {"edge_m127_kMAX_n127", 127, AB_EDGE_K_MAX, 127},
        {"edge_m128_kMAX_n128", 128, AB_EDGE_K_MAX, 128},
        {"edge_m127_kMAX_n001", 127, AB_EDGE_K_MAX, 1},
        {"edge_m001_kMAX_n127", 1, AB_EDGE_K_MAX, 127},
        {"edge_m128_kMAX_n001", 128, AB_EDGE_K_MAX, 1},
        {"edge_m001_kMAX_n128", 1, AB_EDGE_K_MAX, 128},
    };
    const int max_k = AB_TEST_STRIDE_BYTES / ame_dtype_bytes(dtype_bits);
    const int num_cases = sizeof(edge_cases) / sizeof(edge_cases[0]);

    printf("  [LOAD-GEN] %d generated edge cases for %s, max legal K per 64B row=%d\n",
           num_cases, ame_ab_load_type_name(dtype_bits, is_float), max_k);

    for (int i = 0; i < num_cases; i++) {
        load_only_case_t tc = {
            edge_cases[i].name,
            edge_cases[i].M,
            ame_resolve_edge_k(edge_cases[i].K, max_k),
            edge_cases[i].N,
            AB_TEST_STRIDE_BYTES,
        };
        run_load_only_case(&tc, A, B, dtype_bits, is_float);
        clear_load_regs_for_supported_types(zero_a, zero_b, "after generated edge case");
    }

    return num_cases;
}

static void run_load_only_suite(const load_only_case_t *cases, int num_cases,
                                int dtype_bits, int is_float) {
    const int full_ab_bytes = AME_TILE_M * AB_TEST_STRIDE_BYTES;
    const char *dtype_name = ame_ab_load_type_name(dtype_bits, is_float);
    void *A = malloc(full_ab_bytes);
    void *B = malloc(full_ab_bytes);
    void *zero_a = malloc(full_ab_bytes);
    void *zero_b = malloc(full_ab_bytes);

    if (!A || !B || !zero_a || !zero_b) {
        printf("[FAIL] LOAD backing-buffer allocation failed\n");
        free(A);
        free(B);
        free(zero_a);
        free(zero_b);
        return;
    }

    fill_i8_full_random_pattern(A, AME_TILE_M, AB_TEST_STRIDE_BYTES,
                                0x12345678 ^ (dtype_bits << 8) ^ is_float);
    fill_i8_full_random_pattern(B, AME_TILE_N, AB_TEST_STRIDE_BYTES,
                                0x87654321 ^ (dtype_bits << 8) ^ is_float);
    memset(zero_a, 0, full_ab_bytes);
    memset(zero_b, 0, full_ab_bytes);

    printf("\nStarting AME load-only tests (%d cases, backing A/B 128x64 bytes, dtype=%s, stride=64B, non-zero random padding)\n",
           num_cases, dtype_name);
    clear_load_regs_for_supported_types(zero_a, zero_b, "before suite");
    for (int i = 0; i < num_cases; i++) {
        run_load_only_case(&cases[i], A, B, dtype_bits, is_float);
        clear_load_regs_for_supported_types(zero_a, zero_b, "after case");
    }
    run_generated_ab_edge_cases(A, B, zero_a, zero_b, dtype_bits, is_float);
    printf("Finished AME load-only tests\n\n");

    free(A);
    free(B);
    free(zero_a);
    free(zero_b);
}

static void run_c_load_only_suite(const c_load_only_case_t *cases, int num_cases,
                                  int dtype_bits) {
    const int stride_bytes = AME_TILE_N * ame_dtype_bytes(dtype_bits);
    const int full_c_bytes = AME_TILE_M * stride_bytes;
    const int full_zero_c_bytes = AME_TILE_M * C_TEST_STRIDE_BYTES;
    void *C = malloc(full_c_bytes);
    void *zero_c = malloc(full_zero_c_bytes);

    if (!C || !zero_c) {
        printf("[FAIL] C-LOAD backing-buffer allocation failed\n");
        free(C);
        free(zero_c);
        return;
    }

    if (dtype_bits == 32) {
        fill_i32_full_random_pattern(C, AME_TILE_M, AME_TILE_N, stride_bytes, 0x31415926);
    } else {
        fill_i8_full_random_pattern(C, AME_TILE_M, stride_bytes, 0x31415926 ^ (dtype_bits << 8));
    }
    memset(zero_c, 0, full_zero_c_bytes);

    printf("\nStarting AME C load-only tests (%d cases, backing C 128x128 %s, stride=%dB, non-zero random padding)\n",
           num_cases, ame_dtype_name(dtype_bits), stride_bytes);
    for (int i = 0; i < num_cases; i++) {
        clear_c_acc_for_i32(zero_c, "before case");
        run_c_load_only_case(&cases[i], C, dtype_bits);
        clear_c_acc_for_i32(zero_c, "after case");
    }
    printf("Finished AME C load-only tests\n\n");

    free(C);
    free(zero_c);
}

static void run_ab_load_samples(void) {
    static const load_only_case_t cases_i8[] = {
        // Manual single load testcase. Edit this one line when narrowing a failure.
        {"ab_i8_manual_stride064_15x1x1", 15, 1, 1, 64},

        // Keep row stride at 64B. CUTE issues 64B memory beats, so sub-64B
        // strides intentionally test unsupported address precision rather than tail masks.
        {"ab_i8_tail_stride064_15x1x1", 15, 1, 1, 64},

        // A row sweep with small/tail K and B kept scalar.
        {"ab_i8_tail_stride064_1x1x1", 1, 1, 1, 64},
        {"ab_i8_tail_stride064_2x1x1", 2, 1, 1, 64},
        {"ab_i8_tail_stride064_3x1x1", 3, 1, 1, 64},
        {"ab_i8_tail_stride064_7x1x1", 7, 1, 1, 64},
        {"ab_i8_tail_stride064_8x1x1", 8, 1, 1, 64},
        {"ab_i8_tail_stride064_9x1x1", 9, 1, 1, 64},
        {"ab_i8_tail_stride064_16x1x1", 16, 1, 1, 64},
        {"ab_i8_tail_stride064_31x1x1", 31, 1, 1, 64},
        {"ab_i8_tail_stride064_32x1x1", 32, 1, 1, 64},
        {"ab_i8_tail_stride064_63x1x1", 63, 1, 1, 64},
        {"ab_i8_tail_stride064_64x1x1", 64, 1, 1, 64},
        {"ab_i8_tail_stride064_127x1x1", 127, 1, 1, 64},
        {"ab_i8_tail_stride064_128x1x1", 128, 1, 1, 64},

        // B row sweep with A kept scalar.
        {"ab_i8_tail_stride064_1x1x2", 1, 1, 2, 64},
        {"ab_i8_tail_stride064_1x1x3", 1, 1, 3, 64},
        {"ab_i8_tail_stride064_1x1x7", 1, 1, 7, 64},
        {"ab_i8_tail_stride064_1x1x8", 1, 1, 8, 64},
        {"ab_i8_tail_stride064_1x1x9", 1, 1, 9, 64},
        {"ab_i8_tail_stride064_1x1x15", 1, 1, 15, 64},
        {"ab_i8_tail_stride064_1x1x16", 1, 1, 16, 64},
        {"ab_i8_tail_stride064_1x1x31", 1, 1, 31, 64},
        {"ab_i8_tail_stride064_1x1x32", 1, 1, 32, 64},
        {"ab_i8_tail_stride064_1x1x63", 1, 1, 63, 64},
        {"ab_i8_tail_stride064_1x1x64", 1, 1, 64, 64},
        {"ab_i8_tail_stride064_1x1x127", 1, 1, 127, 64},
        {"ab_i8_tail_stride064_1x1x128", 1, 1, 128, 64},

        // // K tail and no-tail sweep with both A/B multi-row active.
        {"ab_i8_tail_stride064_2x2x2", 2, 2, 2, 64},
        {"ab_i8_tail_stride064_3x3x3", 3, 3, 3, 64},
        {"ab_i8_tail_stride064_7x7x7", 7, 7, 7, 64},
        {"ab_i8_tail_stride064_8x8x8", 8, 8, 8, 64},
        {"ab_i8_tail_stride064_9x15x9", 9, 15, 9, 64},
        {"ab_i8_tail_stride064_15x16x15", 15, 16, 15, 64},
        {"ab_i8_tail_stride064_16x31x16", 16, 31, 16, 64},
        {"ab_i8_tail_stride064_17x32x17", 17, 32, 17, 64},
        {"ab_i8_tail_stride064_31x47x31", 31, 47, 31, 64},
        {"ab_i8_tail_stride064_32x48x32", 32, 48, 32, 64},
        {"ab_i8_tail_stride064_47x62x47", 47, 62, 47, 64},
        {"ab_i8_tail_stride064_48x63x48", 48, 63, 48, 64},
        {"ab_i8_notail_stride064_63x64x63", 63, 64, 63, 64},
        {"ab_i8_tail_stride064_127x63x127", 127, 63, 127, 64},
    };

    static const load_only_case_t cases_16[] = {
        {"ab_16_manual_stride064_15x1x1", 15, 1, 1, 64},

        // Same shape style as int8, but K is capped at 32 elements per 64B row.
        {"ab_16_tail_stride064_1x1x1", 1, 1, 1, 64},
        {"ab_16_tail_stride064_2x1x1", 2, 1, 1, 64},
        {"ab_16_tail_stride064_3x1x1", 3, 1, 1, 64},
        {"ab_16_tail_stride064_7x1x1", 7, 1, 1, 64},
        {"ab_16_tail_stride064_8x1x1", 8, 1, 1, 64},
        {"ab_16_tail_stride064_16x1x1", 16, 1, 1, 64},
        {"ab_16_tail_stride064_31x1x1", 31, 1, 1, 64},
        {"ab_16_tail_stride064_32x1x1", 32, 1, 1, 64},
        {"ab_16_tail_stride064_63x1x1", 63, 1, 1, 64},
        {"ab_16_tail_stride064_128x1x1", 128, 1, 1, 64},

        {"ab_16_tail_stride064_1x1x2", 1, 1, 2, 64},
        {"ab_16_tail_stride064_1x1x3", 1, 1, 3, 64},
        {"ab_16_tail_stride064_1x1x7", 1, 1, 7, 64},
        {"ab_16_tail_stride064_1x1x8", 1, 1, 8, 64},
        {"ab_16_tail_stride064_1x1x16", 1, 1, 16, 64},
        {"ab_16_tail_stride064_1x1x31", 1, 1, 31, 64},
        {"ab_16_tail_stride064_1x1x32", 1, 1, 32, 64},
        {"ab_16_tail_stride064_1x1x63", 1, 1, 63, 64},
        {"ab_16_tail_stride064_1x1x128", 1, 1, 128, 64},

        {"ab_16_tail_stride064_2x2x2", 2, 2, 2, 64},
        {"ab_16_tail_stride064_3x3x3", 3, 3, 3, 64},
        {"ab_16_tail_stride064_7x7x7", 7, 7, 7, 64},
        {"ab_16_tail_stride064_8x8x8", 8, 8, 8, 64},
        {"ab_16_tail_stride064_9x15x9", 9, 15, 9, 64},
        {"ab_16_tail_stride064_15x16x15", 15, 16, 15, 64},
        {"ab_16_tail_stride064_16x31x16", 16, 31, 16, 64},
        {"ab_16_notail_stride064_17x32x17", 17, 32, 17, 64},
        {"ab_16_tail_stride064_31x31x31", 31, 31, 31, 64},
        {"ab_16_notail_stride064_32x32x32", 32, 32, 32, 64},
        {"ab_16_tail_stride064_63x31x63", 63, 31, 63, 64},
        {"ab_16_notail_stride064_127x32x127", 127, 32, 127, 64},
    };

#if AME_RUN_AB32_LOAD_TESTS
    static const load_only_case_t cases_32[] = {
        {"ab_32_manual_stride064_15x1x1", 15, 1, 1, 64},

        // Same shape style as int8, but K is capped at 16 elements per 64B row.
        {"ab_32_tail_stride064_1x1x1", 1, 1, 1, 64},
        {"ab_32_tail_stride064_2x1x1", 2, 1, 1, 64},
        {"ab_32_tail_stride064_3x1x1", 3, 1, 1, 64},
        {"ab_32_tail_stride064_7x1x1", 7, 1, 1, 64},
        {"ab_32_tail_stride064_8x1x1", 8, 1, 1, 64},
        {"ab_32_tail_stride064_16x1x1", 16, 1, 1, 64},
        {"ab_32_tail_stride064_31x1x1", 31, 1, 1, 64},
        {"ab_32_tail_stride064_32x1x1", 32, 1, 1, 64},
        {"ab_32_tail_stride064_63x1x1", 63, 1, 1, 64},
        {"ab_32_tail_stride064_128x1x1", 128, 1, 1, 64},

        {"ab_32_tail_stride064_1x1x2", 1, 1, 2, 64},
        {"ab_32_tail_stride064_1x1x3", 1, 1, 3, 64},
        {"ab_32_tail_stride064_1x1x7", 1, 1, 7, 64},
        {"ab_32_tail_stride064_1x1x8", 1, 1, 8, 64},
        {"ab_32_tail_stride064_1x1x16", 1, 1, 16, 64},
        {"ab_32_tail_stride064_1x1x31", 1, 1, 31, 64},
        {"ab_32_tail_stride064_1x1x32", 1, 1, 32, 64},
        {"ab_32_tail_stride064_1x1x63", 1, 1, 63, 64},
        {"ab_32_tail_stride064_1x1x128", 1, 1, 128, 64},

        {"ab_32_tail_stride064_2x2x2", 2, 2, 2, 64},
        {"ab_32_tail_stride064_3x3x3", 3, 3, 3, 64},
        {"ab_32_tail_stride064_7x7x7", 7, 7, 7, 64},
        {"ab_32_tail_stride064_8x8x8", 8, 8, 8, 64},
        {"ab_32_tail_stride064_9x15x9", 9, 15, 9, 64},
        {"ab_32_notail_stride064_15x16x15", 15, 16, 15, 64},
        {"ab_32_tail_stride064_16x15x16", 16, 15, 16, 64},
        {"ab_32_notail_stride064_17x16x17", 17, 16, 17, 64},
        {"ab_32_tail_stride064_31x15x31", 31, 15, 31, 64},
        {"ab_32_notail_stride064_32x16x32", 32, 16, 32, 64},
        {"ab_32_tail_stride064_63x15x63", 63, 15, 63, 64},
        {"ab_32_notail_stride064_127x16x127", 127, 16, 127, 64},
    };
#endif

    
    run_load_only_suite(cases_16, sizeof(cases_16) / sizeof(cases_16[0]), 16, 0);
    run_load_only_suite(cases_16, sizeof(cases_16) / sizeof(cases_16[0]), 16, 1);
#if AME_RUN_AB32_LOAD_TESTS
    run_load_only_suite(cases_32, sizeof(cases_32) / sizeof(cases_32[0]), 32, 0);
    run_load_only_suite(cases_32, sizeof(cases_32) / sizeof(cases_32[0]), 32, 1);
#else
    printf("\nSkipping A/B int32/fp32 load tests: set AME_RUN_AB32_LOAD_TESTS=1 only with RTL configs that enable 32-bit source load decode.\n");
#endif
    run_load_only_suite(cases_i8, sizeof(cases_i8) / sizeof(cases_i8[0]), 8, 0);
}

__attribute__((unused)) static void run_c_load_only_samples(void) {
    static const c_load_only_case_t cases[] = {
        // C tail stress with a full 128-column row stride: isolate M/N tail masks.
        {"c_tail_1x1", 1, 1, 512},
        {"c_tail_2x1", 2, 1, 512},
        {"c_tail_2x2", 2, 2, 512},
        {"c_tail_3x1", 3, 1, 512},
        {"c_tail_3x2", 3, 2, 512},
        {"c_tail_3x3", 3, 3, 512},
        {"c_tail_7x1", 7, 1, 512},
        {"c_tail_7x7", 7, 7, 512},
        {"c_tail_8x7", 8, 7, 512},
        {"c_tail_8x8", 8, 8, 512},
        {"c_tail_15x1", 15, 1, 512},
        {"c_tail_15x15", 15, 15, 512},
        {"c_tail_16x15", 16, 15, 512},
        {"c_tail_16x16", 16, 16, 512},
        {"c_tail_31x1", 31, 1, 512},
        {"c_tail_31x31", 31, 31, 512},
        {"c_tail_32x31", 32, 31, 512},
        {"c_tail_32x32", 32, 32, 512},
        {"c_tail_63x1", 63, 1, 512},
        {"c_tail_63x63", 63, 63, 512},
        {"c_tail_64x63", 64, 63, 512},
        {"c_tail_64x64", 64, 64, 512},
        {"c_tail_127x1", 127, 1, 512},
        {"c_tail_127x127", 127, 127, 512},
        {"c_notail_128x128", 128, 128, 512},
    };

    run_c_load_only_suite(cases, sizeof(cases) / sizeof(cases[0]), 8);
    run_c_load_only_suite(cases, sizeof(cases) / sizeof(cases[0]), 32);
    run_c_load_only_suite(cases, sizeof(cases) / sizeof(cases[0]), 16);
    
}

int main() {
    INIT();
    run_ab_load_samples();
    run_c_load_only_samples();

    return 0;
}
