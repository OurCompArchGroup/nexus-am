# ame0.6 fp8 e4m3 e5m2 Test

Bare-metal functional test for the AME 0.6 matrix extension ISA, compiled with the LLVM toolchain targeting `riscv64-xs`.

Supports both FP8 E4M3 and E5M2 formats.

## Build

### Quick Build (using helper scripts)

```bash
# Build for FP8 E4M3
./build_e4m3.sh

# Build for FP8 E5M2
./build_e5m2.sh
```

Build artifacts are placed under `build.<type>/`:

- `ame_fp8_test-riscv64-xs.elf` — ELF executable
- `ame_fp8_test-riscv64-xs.bin` — raw binary for loading into a simulator or FPGA
- `ame_fp8_test-riscv64-xs.txt` — disassembly output

## Run

Set `XS_PROJECT_ROOT` to the project root directory (`xsai-env-316/`) before running:

```bash
export XS_PROJECT_ROOT=/path/to/xsai-env-316
```

### Run on NEMU

```bash
make run-nemu
```

### Run on EMU (RTL simulation)

```bash
make run-emu
```

### Run on QEMU

```bash
make run-qemu
```

Each target delegates to the corresponding goal in `XS_PROJECT_ROOT`, passing the compiled `.bin` as the payload.
