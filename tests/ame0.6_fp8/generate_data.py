#!/usr/bin/env python3
"""
Generate FP8 format test data and golden reference results (FP32)
Supports both E4M3 and E5M2 formats

Usage:
    python3 generate_data.py --mode=e4m3  # Generate E4M3 data
    python3 generate_data.py --mode=e5m2  # Generate E5M2 data
"""
import struct
import random
import argparse

# Matrix dimensions (from ame.h)
M = 128
K = 64
N = 128

# ============================================================================
# FP8 E4M3 Conversion Functions
# ============================================================================
def float_to_fp8_e4m3(val):
    """Convert float to FP8 E4M3"""
    u = struct.unpack('>I', struct.pack('>f', float(val)))[0]
    
    sign = (u >> 31) & 0x01
    exp = (u >> 23) & 0xFF
    mant = u & 0x7FFFFF
    
    fp8_sign = sign << 7
    
    if exp == 0xFF:
        return fp8_sign | 0x7F
    
    if exp == 0:
        return fp8_sign
    
    new_exp = exp - 127 + 7
    
    if new_exp > 15 or (new_exp == 15 and (mant >> 20) == 7):
        return fp8_sign | 0x7E
    
    if new_exp <= 0:
        return fp8_sign
    
    final_exp = (new_exp & 0x0F) << 3
    final_mant = (mant >> 20) & 0x07
    
    return fp8_sign | final_exp | final_mant

def fp8_e4m3_to_float(val):
    """Convert FP8 E4M3 to float"""
    sign = (val >> 7) & 0x01
    exp = (val >> 3) & 0x0F
    mant = val & 0x07
    
    f_sign = sign << 31
    
    if exp == 0x0F and mant == 0x07:
        return struct.unpack('>f', struct.pack('>I', f_sign | 0x7FC00000))[0]
    
    if exp == 0:
        if mant == 0:
            return struct.unpack('>f', struct.pack('>I', f_sign))[0]
        subnormal_map = {
            1: f_sign | (118 << 23),
            2: f_sign | (119 << 23),
            3: f_sign | (119 << 23) | (1 << 22),
            4: f_sign | (120 << 23),
            5: f_sign | (120 << 23) | (1 << 21),
            6: f_sign | (120 << 23) | (1 << 22),
            7: f_sign | (120 << 23) | (1 << 22) | (1 << 21),
        }
        return struct.unpack('>f', struct.pack('>I', subnormal_map[mant]))[0]
    
    f_exp = exp - 7 + 127
    f_mant = mant << 20
    
    u = f_sign | (f_exp << 23) | f_mant
    return struct.unpack('>f', struct.pack('>I', u))[0]

# ============================================================================
# FP8 E5M2 Conversion Functions
# ============================================================================
def float_to_fp8_e5m2(val):
    """Convert float to FP8 E5M2"""
    u = struct.unpack('>I', struct.pack('>f', float(val)))[0]
    
    sign = (u >> 31) & 0x01
    exp = (u >> 23) & 0xFF
    mant = u & 0x7FFFFF
    
    fp8_sign = sign << 7
    
    # Infinity or NaN
    if exp == 0xFF:
        fp8_exp = 0x1F << 2
        fp8_mant = 0x01 if mant != 0 else 0x00
        return fp8_sign | fp8_exp | fp8_mant
    
    # Zero or subnormal
    if exp == 0:
        return fp8_sign
    
    # Compute new exponent (FP32 Bias 127 -> E5M2 Bias 15)
    new_exp = exp - 127 + 15
    
    # Overflow -> Infinity
    if new_exp >= 31:
        return fp8_sign | (0x1F << 2)
    
    # Underflow -> Zero
    if new_exp <= 0:
        return fp8_sign
    
    # Normal case
    final_exp = (new_exp & 0x1F) << 2
    final_mant = (mant >> 21) & 0x03
    
    return fp8_sign | final_exp | final_mant

def fp8_e5m2_to_float(val):
    """Convert FP8 E5M2 to float"""
    sign = (val >> 7) & 0x01
    exp = (val >> 2) & 0x1F
    mant = val & 0x03
    
    f_sign = sign << 31
    
    # Infinity or NaN
    if exp == 0x1F:
        if mant == 0:
            return struct.unpack('>f', struct.pack('>I', f_sign | 0x7F800000))[0]
        else:
            return struct.unpack('>f', struct.pack('>I', f_sign | 0x7FC00000))[0]
    
    # Zero or subnormal
    if exp == 0:
        if mant == 0:
            return struct.unpack('>f', struct.pack('>I', f_sign))[0]
        # Subnormal number mapping
        if mant == 1:
            u = f_sign | (111 << 23)  # 2^-16
        elif mant == 2:
            u = f_sign | (112 << 23)  # 2^-15
        else:  # mant == 3
            u = f_sign | (112 << 23) | (1 << 22)  # 1.5 * 2^-15
        return struct.unpack('>f', struct.pack('>I', u))[0]
    
    # Normal case
    f_exp = exp - 15 + 127
    f_mant = mant << 21
    
    u = f_sign | (f_exp << 23) | f_mant
    return struct.unpack('>f', struct.pack('>I', u))[0]

# ============================================================================
# Format Configuration
# ============================================================================
FP8_FORMATS = {
    'e4m3': {
        'name': 'E4M3',
        'max_val': 448.0,  # Maximum normal value
        'to_fp8': float_to_fp8_e4m3,
        'to_float': fp8_e4m3_to_float,
    },
    'e5m2': {
        'name': 'E5M2',
        'max_val': 57344.0,  # Maximum normal value (approx 5.7e4)
        'to_fp8': float_to_fp8_e5m2,
        'to_float': fp8_e5m2_to_float,
    },
}

def generate_array_initializer(name, data, dtype="uint8_t", values_per_line=8):
    """Generate C array initializer code"""
    lines = [f"static {dtype} {name}[] __attribute__((aligned(64))) = {{"]
    for i in range(0, len(data), values_per_line):
        chunk = data[i:i+values_per_line]
        if dtype == "uint8_t":
            line = ", ".join(f"0x{v:02X}" for v in chunk)
        elif dtype == "float":
            line = ", ".join(f"{v:.9e}f" for v in chunk)
        elif dtype == "int32_t":
            line = ", ".join(f"{v}" for v in chunk)
        lines.append("    " + line + ",")
    lines.append("};")
    return "\n".join(lines)

def main():
    parser = argparse.ArgumentParser(description='Generate FP8 test data', 
                                     usage='%(prog)s --mode={e4m3|e5m2} [options]')
    parser.add_argument('--mode', choices=['e4m3', 'e5m2'], required=True,
                        help='FP8 format: e4m3 or e5m2 (required)')
    parser.add_argument('--seed', type=int, default=42,
                        help='Random seed (default: 42)')
    parser.add_argument('--output', type=str, default='test_data.h',
                        help='Output filename (default: test_data.h)')
    args = parser.parse_args()
    
    random.seed(args.seed)
    
    # Get format configuration
    fmt = FP8_FORMATS[args.mode]
    fmt_name = fmt['name']
    max_val = fmt['max_val']
    to_fp8 = fmt['to_fp8']
    to_float = fmt['to_float']
    
    print(f"Generating FP8 {fmt_name} test data...")
    print(f"  Mode: {args.mode}")
    print(f"  FP8 range: [-{max_val}, {max_val}]")
    print(f"  Seed: {args.seed}")
    print(f"  Output: {args.output}")
    print()
    
    # Helper function: truncate value to float32 precision, simulating C float behavior
    def to_f32(x):
        return struct.unpack('>f', struct.pack('>f', float(x)))[0]
    
    # Use 90% of range to avoid complete saturation
    value_range = max_val * 0.9
    
    print("Generating matrix A (M x K = {} x {})...".format(M, K))
    A_fp32 = [random.uniform(-value_range, value_range) for _ in range(M * K)]
    A_fp8 = [to_fp8(v) for v in A_fp32]
    
    print("Generating matrix B (N x K = {} x {})...".format(N, K))
    B_fp32 = [random.uniform(-value_range, value_range) for _ in range(N * K)]
    B_fp8 = [to_fp8(v) for v in B_fp32]
    
    # Matrix C initialized with random values (using float32 to simulate C float)
    print("Generating matrix C (M x N = {} x {}) with random init...".format(M, N))
    C_range = max_val * 2  # C range is larger than AB
    C_fp32 = [to_f32(random.uniform(-C_range, C_range)) for _ in range(M * N)]
    
    # Compute golden reference result (using float32 to simulate C float behavior)
    print(f"Computing golden reference result (FP8 {fmt_name} multiplication)...")
    print("  Using float32 (single precision) to match C float behavior")
    
    # Convert FP8 back to FP32 for computation, using float32 precision
    A_converted = [to_f32(to_float(v)) for v in A_fp8]
    B_converted = [to_f32(to_float(v)) for v in B_fp8]
    C_golden = [to_f32(v) for v in C_fp32]
    
    # Matrix multiplication: C[m,n] = C_init[m,n] + sum_k(A[m,k] * B[n,k])
    # Truncate to float32 after each operation to simulate C behavior
    for m in range(M):
        for n in range(N):
            sum_val = 0.0
            for k in range(K):
                a_val = A_converted[m * K + k]
                b_val = B_converted[n * K + k]
                # Simulate C float operation: (float)(sum + a * b)
                sum_val = to_f32(sum_val + to_f32(a_val * b_val))
            C_golden[m * N + n] = to_f32(C_golden[m * N + n] + sum_val)
    
    print("Generating C code...")
    
    with open(args.output, "w") as f:
        f.write(f"// Auto-generated test data for FP8 {fmt_name} GEMM test\n")
        f.write(f"// Mode: {args.mode}, Matrix dimensions: M={M}, K={K}, N={N}\n")
        f.write(f"// Generated with seed={args.seed}\n")
        f.write(f"// FP8 range: [-{max_val:.1f}, {max_val:.1f}]\n\n")
        f.write("#include <stdint.h>\n\n")
        f.write(f"#define TEST_FP8_MODE_{fmt_name}\n")
        f.write(f"#define TEST_M {M}\n")
        f.write(f"#define TEST_K {K}\n")
        f.write(f"#define TEST_N {N}\n\n")
        
        f.write(f"// Matrix A: {M} x {K} (FP8 {fmt_name})\n")
        f.write(generate_array_initializer("test_A_fp8", A_fp8, "uint8_t", 16) + "\n\n")
        
        f.write(f"// Matrix A: {M} x {K} (FP32, converted from FP8 for debug)\n")
        f.write(generate_array_initializer("test_A_fp32", A_converted, "float", 8) + "\n\n")
        
        f.write(f"// Matrix B: {N} x {K} (FP8 {fmt_name}, transposed storage)\n")
        f.write(generate_array_initializer("test_B_fp8", B_fp8, "uint8_t", 16) + "\n\n")
        
        f.write(f"// Matrix B: {N} x {K} (FP32, converted from FP8 for debug)\n")
        f.write(generate_array_initializer("test_B_fp32", B_converted, "float", 8) + "\n\n")
        
        f.write(f"// Matrix C: {M} x {N} (FP32, random initialization)\n")
        f.write(generate_array_initializer("test_C_fp32", C_fp32, "float", 8) + "\n\n")
        
        f.write(f"// Golden reference result: {M} x {N} (FP32)\n")
        f.write(generate_array_initializer("test_golden", C_golden, "float", 8) + "\n")
    
    print(f"\nDone! Generated {args.output}")
    
    print("\nStatistics:")
    print("  A_fp8 range: [{}, {}]".format(min(A_fp8), max(A_fp8)))
    print("  B_fp8 range: [{}, {}]".format(min(B_fp8), max(B_fp8)))
    print("  Golden range: [{:.6f}, {:.6f}]".format(min(C_golden), max(C_golden)))

if __name__ == "__main__":
    main()
