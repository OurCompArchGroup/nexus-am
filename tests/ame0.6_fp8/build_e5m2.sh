python ./generate_data.py --mode=e5m2
make ARCH=riscv64-xs TOOLCHAIN=LLVM RVV_ENABLE=yes FP8=E5M2
rm -rf build.e5m2
mv build build.e5m2
