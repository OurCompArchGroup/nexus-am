# xsai-blas test cases as an AM image. xsai-blas builds its libraries with
# CMake; this app only puts a main() in front of them for the AM runtime.
#
#   make ARCH=riscv64-xs TOOLCHAIN=LLVM [MODE=perf] [KERNEL=name] [CASE=id]
#
# The image lands in build/xsai-blas-test-$(ARCH).{elf,bin,txt}.

NAME = xsai-blas-test
SRCS = main.c

XSAI_BLAS_HOME ?= $(abspath $(AM_HOME)/../xsai-blas)

# Case selection; an AM image has no command line.
MODE   ?= test
KERNEL ?=
CASE   ?=

# Perf instrumentation, forwarded to the xsai-blas test-case library.
HPM             ?= OFF
HPM_PROFILE     ?= memstall
PERFCCT_MARKERS ?= OFF
DEBUG_INFO      ?= OFF

# The selection is compiled into main.o, so each one gets its own objects.
DST_DIR = $(APP_DIR)/build/$(ARCH)/$(MODE)-kernel$(if $(KERNEL),$(KERNEL),all)-case$(if $(CASE),$(CASE),all)/

include $(AM_HOME)/Makefile.app

CFLAGS += -DXSAI_BLAS_TEST_MODE=\"$(MODE)\"
ifneq ($(KERNEL),)
  CFLAGS += -DXSAI_BLAS_TEST_KERNEL=\"$(KERNEL)\"
endif
ifneq ($(CASE),)
  CFLAGS += -DXSAI_BLAS_TEST_CASE=\"$(CASE)\"
endif
INC_DIR += $(XSAI_BLAS_HOME)/test/include

# One CMake build per instrumentation setting, so images never share objects
# built with different flags.
XSAI_BLAS_BUILD := $(XSAI_BLAS_HOME)/build/am-test-$(ARCH)-hpm$(HPM)-$(HPM_PROFILE)-perfcct$(PERFCCT_MARKERS)-debug$(DEBUG_INFO)
XSAI_BLAS_LIBS := $(XSAI_BLAS_BUILD)/xsai-blas-tests.a \
                  $(XSAI_BLAS_BUILD)/xsai-blas-$(ARCH).a

RISCV_GCC ?= $(firstword $(wildcard $(RISCV)/bin/riscv64-unknown-linux-gnu-gcc $(RISCV)/bin/riscv64-linux-gnu-gcc))
ifeq ($(RISCV_GCC),)
  $(error RISCV must contain riscv64-unknown-linux-gnu-gcc or riscv64-linux-gnu-gcc for libgcc)
endif
LINK_FILES += $(XSAI_BLAS_LIBS) $(shell $(RISCV_GCC) -print-libgcc-file-name)

xsai-blas:
	@cd $(XSAI_BLAS_HOME) && cmake --preset am-xsai -B $(XSAI_BLAS_BUILD) \
	  -DXSAI_BLAS_AM_HOME=$(AM_HOME) \
	  -DXSAI_BLAS_ARCH_SUFFIX=$(ARCH) -DXSAI_BLAS_OUTPUT_SUFFIX=$(ARCH) \
	  -DXSAI_BLAS_BUILD_TEST_CASES=ON \
	  -DXSAI_BLAS_TEST_HPM=$(HPM) \
	  -DXSAI_BLAS_TEST_HPM_PROFILE=$(HPM_PROFILE) \
	  -DXSAI_BLAS_TEST_PERFCCT_MARKERS=$(PERFCCT_MARKERS) \
	  -DXSAI_BLAS_ENABLE_DEBUG_INFO=$(DEBUG_INFO) \
	  > /dev/null
	@cmake --build $(XSAI_BLAS_BUILD) -j

image: xsai-blas

.PHONY: xsai-blas
