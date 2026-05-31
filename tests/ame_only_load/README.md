# ame_only_load Load Mask Test

`ame_only_load` is a bare-metal AME load-only test. Its current purpose is not to
check a GEMM numerical result, but to stress whether A/B/C matrix-register
byte masks really suppress invalid tail bytes when the memory side returns a
full 64-byte beat.

## What This Test Covers

The test emits three kinds of AME load instructions:

| Path | Instruction | Register | Element type | Backing memory |
| --- | --- | --- | --- | --- |
| A load | `MLAE8/16/32(tr0, A, stride)` | tile register `tr0` | int8, int16, fp16, optional int32/fp32 | `128 x 64` bytes |
| B load | `MLBE8/16/32(tr1, B, stride)` | tile register `tr1` | int8, int16, fp16, optional int32/fp32 | `128 x 64` bytes, logical `B^T` |
| C load | `MLCE32(acc0, C, stride)` | accumulator `acc0` | int32 | `128 x 128` int32 |

The test relies on RTL/NEMU difftest to compare matrix-register writes. The C
program only emits instruction sequences and synchronization points.

## Memory Model

The important test setup is that the backing buffers are fully populated with
non-zero deterministic pseudo-random data before any case runs:

```text
A: 128 rows x 64 bytes,  stride = 64B
B: 128 rows x 64 bytes,  stride = 64B
C: 128 rows x 512 bytes, stride = 512B = 128 * sizeof(int32_t)
```

This intentionally differs from a tail-safe buffer that only initializes the
valid logical elements and leaves padding as zero. With non-zero data in the
whole 64-byte memory beat, an incorrect byte mask is much easier to detect:
invalid tail bytes will write visible random values into MatrixReg instead of
silently writing zero.

The pseudo-random generator is deterministic, so a failing case is repeatable.
Zero values are remapped to `1` to avoid accidental all-zero padding.

## Case Structure

Two case descriptors drive the test:

| Struct | Fields | Meaning |
| --- | --- | --- |
| `load_only_case_t` | `name, M, K, N, stride_bytes` | A/B load case. A is `M x K`; B is logical `K x N`, stored as `N x K`. |
| `c_load_only_case_t` | `name, M, N, stride_bytes` | C int32 accumulator load case, logically `M x N`. |

The current runner forces the actual stride used by the instruction path:

```text
A/B actual stride = 64B
C actual stride   = 512B
```

The `stride_bytes` field in case names is kept as documentation of the intended
case shape. The runtime path uses the constants so all cases exercise the same
full-beat backing-memory model.

The A/B suite runs int8, int16, and fp16 by default. The int32/fp32 A/B cases
are present in `test.c`, but are guarded by `AME_RUN_AB32_LOAD_TESTS` because
the current `DefaultMatrixConfig` does not enable 32-bit source-load decode.
Enable them only with a matching RTL config:

```bash
make -C nexus-am/tests/ame_only_load TOOLCHAIN=LLVM AME_CFLAGS=-DAME_RUN_AB32_LOAD_TESTS=1
```

## A/B Load Flow

Each A/B case runs this sequence:

1. Reset AME token state with `msyncreset tok0`.
2. Configure tile dimensions:
   ```c
   MSETTILEM(tmp, tc->M);
   MSETTILEK(tmp, tc->K);
   MSETTILEN(tmp, tc->N);
   ```
3. Emit A load:
   ```c
   MLAE8/MLAE16/MLAE32(tr0, A, 64);
   ```
4. Emit B load:
   ```c
   MLBE8/MLBE16/MLBE32(tr1, B, 64);
   ```
5. Wait for AME completion using `mrelease tok0` and `macquire`.
6. Clear A/B registers with full-size zero loads before the next case.

For A, the logical layout is `M x K`. For B, the hardware load path expects the
right-hand matrix in transposed memory order, so the backing buffer is treated
as `N x K` while software logs it as logical `K x N`.

## C Load Flow

Each C case runs this sequence:

1. Clear `acc0` using `MZERO_ACC(acc0)`.
2. Configure:
   ```c
   MSETTILEM(tmp, tc->M);
   MSETTILEK(tmp, 1);
   MSETTILEN(tmp, tc->N);
   ```
3. Emit C load:
   ```c
   MLCE32(acc0, C, 512);
   ```
4. Wait for AME completion.
5. Clear C accumulator with a full `128 x 128` zero load before and after each
   case.

The C path uses a 512-byte row stride because a full C row is 128 int32 values.
CUTE still fetches memory in 64-byte beats internally; the larger stride keeps
rows non-overlapping while preserving full non-zero data in each beat.

## Why The Clear Steps Exist

The suite clears registers around cases to make mask failures local to the case
being tested:

| Clear function | What it does |
| --- | --- |
| `clear_load_regs_for_supported_types` | Loads full-zero A/B buffers into `tr0` and `tr1`. |
| `clear_c_acc_for_i32` | Zeros `acc0`, then loads a full-zero C buffer. |

This is intentionally expensive in RTL simulation. It prevents a later case
from passing because stale data happened to match the expected masked-off area.

## What A Mask Failure Looks Like

For a tail case such as `K = 1` on A/B or `N = 1` on C, the memory request still
returns a full 64-byte beat. Only the valid bytes should be written into the
MatrixReg entry; the remaining bytes should be masked off.

If the hardware mask is wrong, difftest should observe non-zero random bytes in
the bank write data or in the reference MatrixReg state where zero/stale data
was expected.

## Running

From the repository root:

```bash
make loadtestcase
```

The top-level target does three things:

1. Cleans `nexus-am/tests/ame_only_load`.
2. Builds the AM binary with the LLVM toolchain.
3. Runs RTL emulation through `make run-emu` with the generated payload.

Useful knobs:

```bash
make loadtestcase DIFF=1
make loadtestcase AME_TEST_LOG=0
```

`DIFF=1` enables difftest checking. `AME_TEST_LOG=0` reduces simulator logging
from the top-level run script, but unconditional RTL `printf`s still cost time.

## Efficiency Notes

This test is deliberately heavy because each case can trigger multiple 64-byte
loads plus full clear operations. For quick mask debugging, temporarily narrow
the case arrays to one or two representative cases:

```text
A/B:  M=1, K=1, N=1 and the dtype-specific max-tail K case
C:    M=1, N=1 and M=1, N=63
```

Those cases already exercise low-tail and high-tail byte masks while keeping
the runtime much shorter than the full sweep.
