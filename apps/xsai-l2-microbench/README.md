# HBL2 microbench

This bare-metal benchmark measures payload throughput for the four traffic
directions that matter to the first component Roofline model:

```text
CPU read, CPU write, CUTE read, CUTE write
```

The benchmark measures each path independently. These standalone cases provide
the four single-path ceilings needed by the current component Roofline model;
CPU+CUTE contention experiments are a separate future study.

## Build and run

Run from this directory after loading the shared XSAI environment.  The
benchmark enables both the project AME extension and LLVM's Xuantie matrix
assembler feature, matching the existing AME GEMM tile build:

```sh
make run-emu TOOLCHAIN=LLVM MODE=cpu-read REPETITIONS=1 LOG=1
make run-emu TOOLCHAIN=LLVM MODE=cute-read REPETITIONS=1 LOG=1
make run-emu TOOLCHAIN=LLVM MODE=cute-write LOG=1
```

`MODE` is a build-time setting: the AM bare-metal runtime invokes `main(void)`
and cannot pass a reliable `argv` to the application.  The output path embeds
`MODE`, working-set size, and repeat count, so changing any of them builds a
separate image.  Set `LOG=1` for RTL runs; otherwise the standard RTL runner
intentionally suppresses the target's stdout.

The CPU cases deliberately disable LLVM loop and SLP vectorization.  They
measure scalar CPU Load/Store traffic; a separate RVV benchmark should be
added if vector-memory throughput is needed.

The default working set is 128 KiB per stream.  It is intended to exceed L1D
while keeping the aggregate benchmark data below the nominal 1 MiB HBL2
capacity.  Buffers are allocated dynamically in target DRAM so they do not
inflate the 32 KiB bare-metal flash image.  A concrete `MODE` allocates only
the streams it uses; `MODE=all` allocates all four source-level streams.
Increase it only after checking the target cache geometry:

```sh
make clean
make image WORKING_SET_KIB=256 MODE=cute-read
```

Each result reports useful payload bytes per cycle, for example:

```text
[l2-microbench] mode=cute-write ... cpu-r=0 cpu-w=0 cute-r=0 cute-w=131072
                 payload/run=131072 B/cycle=...
```

For a CUTE read, `WORKING_SET_KIB` is the combined A+B input payload (half A,
half B); for a CUTE write it is the combined FP32 C payload. Each mode reports
only the payload belonging to its own path.

Each `cute-write` repetition currently performs `MZERO_ACC(acc0)` followed by
the `MSCE32` stores, because a store-only task group does not complete on the
current CUTE implementation. Therefore its reported rate is the end-to-end
throughput of C-tile initialization plus writeback, not a pure steady-state
`acc0 -> HBL2` store-path bandwidth. A pure store microbenchmark needs CUTE
task-controller support for reusing an accumulator state across task groups.

`payload/run` is a source-level useful-data count.  It does not yet include
cache-line fill, write-allocate, coherence, or writeback amplification.  Use
the CUTE `amu_mem_{rd,wr}_32B_req` counters and future HBL2 bank counters to
replace it with boundary-accurate ROI bytes.

The current address layout is aligned but does not claim a specific HBL2 bank
mapping. If contention or same-bank/different-bank behavior becomes relevant,
add a separate benchmark after the bank-index function is verified from the
coupled-L2 RTL or hardware counters.

NEMU is useful only for checking that the AME sequence terminates.  Its matrix
timing model is not a bandwidth model; use `run-emu ... LOG=1` and the reported
cycle interval for Roofline measurements.
