NAME := l2-microbench
SRCS := $(wildcard *.c)

# Borrows platform.h and the AME instruction macros (ame.h) from xsai-blas.
ifeq ($(strip $(AM_HOME)),)
  $(error AM_HOME is not set; export AM_HOME to a nexus-am checkout)
endif
XSAI_BLAS_ROOT ?= $(abspath $(AM_HOME)/../xsai-blas)
ifeq ($(strip $(ARCH)),)
  $(error ARCH is not set; for example ARCH=riscv64-xs)
endif
ifeq ($(strip $(TOOLCHAIN)),)
  $(error TOOLCHAIN is not set; for example TOOLCHAIN=LLVM)
endif
ifeq ($(wildcard $(AM_HOME)/Makefile.app),)
  $(error AM_HOME does not point to a nexus-am checkout: $(AM_HOME))
endif

# The CUTE instructions below use the AME extension directly.
MARCH ?= rv64gc_zba_zbb_zbc_zbs_zbkb_zbkc_zbkx_zknd_zkne_zknh_zkr_zksed_zksh_zkt_zame

# Makefile.compile builds AM in a recursive make. MARCH is local to this
# benchmark and must be exported with the common root-level settings.
export MARCH

# Keep all benchmark data below the nominal 1 MiB HBL2 capacity while making
# each individual stream much larger than L1D.  Override at build time, e.g.
# `make WORKING_SET_KIB=256`.
WORKING_SET_KIB ?= 128
REPETITIONS ?= 32
MODE ?= all

# AM's bare-metal runtime calls main(void), so the mode must be fixed when the
# image is built rather than passed through argv at run time.  Keep generated
# objects and binaries configuration-specific to avoid reusing stale images.
DST_DIR := $(CURDIR)/build/$(ARCH)-$(MODE)-ws$(WORKING_SET_KIB)-r$(REPETITIONS)
BINARY := $(CURDIR)/build/$(NAME)-$(ARCH)-$(MODE)-ws$(WORKING_SET_KIB)-r$(REPETITIONS)

override RUNTIME := am
CC_OPT ?= -O3

INC_DIR += $(XSAI_BLAS_ROOT)/platform/include
INC_DIR += $(XSAI_BLAS_ROOT)/kernel/riscv64/common
CFLAGS += -DRUNTIME_AM
CFLAGS += -DMB_WORKING_SET_BYTES=$(shell expr $(WORKING_SET_KIB) \* 1024)
CFLAGS += -DMB_REPETITIONS=$(REPETITIONS)
CFLAGS += -DMB_MODE=\"$(MODE)\"
# `msettile*` is recognized by LLVM behind this target feature.  The raw AME
# instructions in ame.h still use the project-specific `zame` ISA extension.
CFLAGS += -Xclang -target-feature -Xclang +matrix-xuantie-0.6

include $(AM_HOME)/Makefile.app

# Makefile.app appends CC_OPT=-O3 to CFLAGS.  Keep these options after that
# include: otherwise -O3 re-enables LLVM vectorization.  CPU cases must use
# scalar Load/Store Units, not RVV segment loads.
CFLAGS += -fno-vectorize -fno-slp-vectorize

# The AM app makefile does not track Makefile/CFLAGS changes for app objects.
# Rebuild this tiny benchmark on each invocation so a different compiler
# configuration can never silently reuse a previous binary.
FORCE:
$(OBJS): FORCE

.PHONY: help image FORCE

help:
	@echo "L2/HBL2 microbench targets:"
	@echo "  make image ARCH=riscv64-xs TOOLCHAIN=LLVM MODE=cpu-read"
	@echo "  Modes: cpu-read cpu-write cute-read cute-write all"
