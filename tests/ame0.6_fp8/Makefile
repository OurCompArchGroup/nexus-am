NAME = ame_fp8_test
SRCS = test.c ame.c

override ARCH := riscv64-xs
override TOOLCHAIN := LLVM
override RVV_ENABLE := yes
override OBJDUMP_FLAGS := --mattr=+matrix-xuantie-0.6
MARCH ?= rv64gc_zba_zbb_zbc_zbs_zbkb_zbkc_zbkx_zknd_zkne_zknh_zkr_zksed_zksh_zkt_zame
# FP8 format selection: E4M3 (default) or E5M2
# Usage: make FP8=E4M3  or  make FP8=E5M2
FP8 ?= INVALID

ifeq ($(FP8),E4M3)
    CFLAGS += -DE4M3
else ifeq ($(FP8),E5M2)
    CFLAGS += -DE5M2
else
    $(error FP8 must be either E4M3 or E5M2)
endif

CFLAGS += -Wno-unused-function -Wno-unknown-pragmas -Wno-unused-variable -Wno-implicit-function-declaration -Wno-int-conversion
CFLAGS += -Xclang -target-feature -Xclang +matrix-xuantie-0.6
# CFLAGS += -D_FORTIFY_SOURCE=0 -fno-builtin -mcmodel=medany

ifeq ($(TOOLCHAIN), LLVM)
	CFLAGS += --target=riscv64-unknown-linux-gnu
# 	CFLAGS += -mllvm --riscv-v-vector-bits-min=128
	ifeq ($(RVV_ENABLE), yes)
		MARCH := rv64gcv_zvl128b_zba_zbb_zbc_zbs_zbkb_zbkc_zbkx_zknd_zkne_zknh_zkr_zksed_zksh_zkt_zame
	else
		CFLAGS += -fno-vectorize
	endif
else
	ifeq ($(RVV_ENABLE), yes)
		MARCH := rv64gcv_zvl128b_zba_zbb_zbc_zbs_zbkb_zbkc_zbkx_zknd_zkne_zknh_zkr_zksed_zksh_zkt_zame
		CFLAGS += -ftree-vectorize
	endif
endif
include $(AM_HOME)/Makefile.app
