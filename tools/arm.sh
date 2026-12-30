#!/bin/sh
set -eu
ulimit -c 0
mkdir -p build/arm dist
cmake -S . -B build/arm -DCMAKE_TOOLCHAIN_FILE=cmake/sp16plugins-unit.cmake
cmake --build build/arm -j2
so="build/arm/Palette.clap"
prefix=/opt/sp16/toolchain/bin/arm-linux-gnueabi-
${prefix}strip --strip-unneeded -o "dist/Palette.clap" "$so"
so="dist/Palette.clap"
sha256sum "$so"
${prefix}readelf -A "$so"
${prefix}nm -D --defined-only "$so"
if command -v sp16-check-glibc >/dev/null; then sp16-check-glibc "$so"; fi
${prefix}readelf -V "$so" >build/arm/versions
if grep -E 'Name: GLIBC_(2\.(1[4-9]|[2-9][0-9])|[3-9][0-9]*\.|PRIVATE)' build/arm/versions; then exit 1; fi
grep -oE 'GLIBC_[0-9.]+' build/arm/versions|sort -Vu|tail -1
if [ -e build/sp16plugins-check ]; then
    cp "$so" /tmp/Palette.clap
    qemu-arm -cpu cortex-a9 -L /opt/sp16/sysroot build/sp16plugins-check --unit -j 2 --timeout 600 /tmp/Palette.clap
fi
if [ -f tools/verify-arm.sh ]; then sh tools/verify-arm.sh; fi
