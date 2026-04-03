python ./generate_data.py --mode=e4m3
make ARCH=riscv64-xs TOOLCHAIN=LLVM RVV_ENABLE=yes FP8=E4M3
rm -rf build.e4m3
mv build build.e4m3
