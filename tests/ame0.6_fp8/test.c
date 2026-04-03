// #include <stdio.h>
#include <stdint.h>
// #include <stdlib.h>
#include <string.h>
// math.h may not be available in bare-metal environment
// #include <math.h>
#include "ame.h"
#include <klib.h>

// Include offline-generated test data
#include "test_data.h"

// AME GEMM function declaration
extern void ggml_ame_gemm_tile_fp8_f32_bT(
    const uint8_t * A,      // FP8 input
    const uint8_t * B,      // FP8 input (transposed)
    float * C               // FP32 output
);

// FP8 format string for display
#if defined(TEST_FP8_MODE_E4M3)
    #define FP8_FORMAT_STR "E4M3"
#elif defined(TEST_FP8_MODE_E5M2)
    #define FP8_FORMAT_STR "E5M2"
#else
    #define FP8_FORMAT_STR "UNKNOWN"
#endif

// Compare two floats with tolerance (bare-metal implementation, no libm dependency)
#define EPSILON 1e-5

static inline float my_fabsf(float x) {
    union { float f; uint32_t i; } u = {x};
    u.i &= 0x7FFFFFFFU;  // Clear sign bit
    return u.f;
}

int float_equal(float a, float b) {
    float diff = my_fabsf(a - b);
    if (diff < EPSILON) return 1;
    // Relative error
    float max_val = my_fabsf(a) > my_fabsf(b) ? my_fabsf(a) : my_fabsf(b);
    if (max_val > 1e-6f && diff / max_val < 1e-4f) return 1;
    return 0;
}

// Print float details (hex + IEEE 754 decomposition)
void print_float_detail(const char *name, float val) {
    union { float f; uint32_t i; } u = {val};
    uint32_t sign = (u.i >> 31) & 0x1;
    uint32_t exp = (u.i >> 23) & 0xFF;
    uint32_t mant = u.i & 0x7FFFFF;
    
    printf("    %s:\n", name);
    printf("      Value: %.9e (%.6f)\n", val, val);
    printf("      Hex: 0x%08X\n", u.i);
    printf("      IEEE754: sign=%u, exp=%u (0x%02X), mant=0x%06X\n", sign, exp, exp, mant);
    
    // Parse float type
    if (exp == 0xFF) {
        if (mant == 0) {
            printf("      Type: %sInfinity\n", sign ? "-" : "+");
        } else {
            printf("      Type: NaN\n");
        }
    } else if (exp == 0) {
        if (mant == 0) {
            printf("      Type: %sZero\n", sign ? "-" : "+");
        } else {
            // Subnormal: (-1)^sign * 2^(-126) * (mant / 2^23)
            float sub_val = (float)mant / (1 << 23) * 1.17549435e-38f;
            printf("      Type: Subnormal (value ~= %.9e)\n", sign ? -sub_val : sub_val);
        }
    } else {
        // Normal: (-1)^sign * 2^(exp-127) * (1 + mant/2^23)
        float norm_val = (1.0f + (float)mant / (1 << 23));
        int exp_val = (int)exp - 127;
        // Use loop to compute 2^exp_val to avoid large shifts
        float pow2 = 1.0f;
        if (exp_val >= 0) {
            for (int i = 0; i < exp_val; i++) pow2 *= 2.0f;
        } else {
            for (int i = 0; i < -exp_val; i++) pow2 *= 0.5f;
        }
        norm_val *= pow2;
        printf("      Type: Normal (value ~= %.9e)\n", sign ? -norm_val : norm_val);
    }
}

int main() {
    const int M = TEST_M;  // 128
    const int K = TEST_K;  // 64
    const int N = TEST_N;  // 128
    
    INIT();
    printf("Testing AME GEMM (FP8 %s): C(%dx%d) = A(%dx%d) * B^T(%dx%d)\n", FP8_FORMAT_STR, M, N, M, K, N, K);
    
    // Execute AME FP8 GEMM computation
    ggml_ame_gemm_tile_fp8_f32_bT(test_A_fp8, test_B_fp8, test_C_fp32);
    
    // Verify results against golden reference
    printf("Verifying results against golden reference...\n");
    int errors = 0;
    int first_err_idx = -1;
    float first_err_golden = 0;
    float first_err_result = 0;
    
    for (int m = 0; m < M; m++) {
        for (int n = 0; n < N; n++) {
            int idx = m * N + n;
            if (!float_equal(test_C_fp32[idx], test_golden[idx])) {
                if (errors == 0) {
                    first_err_idx = idx;
                    first_err_golden = test_golden[idx];
                    first_err_result = test_C_fp32[idx];
                }
                errors++;
                printf("  [ERR] C[%d,%d]:\n", m, n);
                print_float_detail("Result", test_C_fp32[idx]);
                print_float_detail("Golden", test_golden[idx]);
                printf("    Diff: %.6f (%.9e)\n", 
                       my_fabsf(test_C_fp32[idx] - test_golden[idx]),
                       my_fabsf(test_C_fp32[idx] - test_golden[idx]));
            }
        }
    }
    
    if (errors == 0) {
        printf("\n[PASS] All %d elements match golden reference!\n", M * N);
        return 0;
    } else {
        printf("\n[FAIL] %d errors found.\n", errors);
        printf("\nFirst mismatch details (index %d):\n", first_err_idx);
        print_float_detail("AME Result", first_err_result);
        print_float_detail("Golden Ref", first_err_golden);
        return 1;
    }
}
