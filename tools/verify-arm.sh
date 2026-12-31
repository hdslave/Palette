#!/bin/sh
# Run the actual deliverable in a local container directory. This keeps the
# 32-bit guest independent of host mount inode sizes and directory semantics.
set -eu
ulimit -c 0
work=$PWD
run="qemu-arm -cpu cortex-a9 -L /opt/sp16/sysroot"
probe=$work/build/arm/probe
so="$work/dist/Palette.clap"
scratch=$(mktemp -d)
cd "$scratch"
python3 -B "$work/tests/fixtures.py"
# Optional local FLAC fixture when the cross image lacks a command-line encoder.
if [ ! -f build/stick/Samples/Sample.flac ] && [ -f "$work/build/stick/Samples/Sample.flac" ]; then
    for file in Sample.flac Compressed.sfz Long.flac Longest.sfz; do
        cp "$work/build/stick/Samples/$file" build/stick/Samples/
    done
fi
$run "$probe" "$so"
cp build/*.raw "$work/build/arm/"
# Optional instrumentation. Stock builds need only the test above.
[ -f "$work/build/qemu-count.c" ] && [ -f "$work/build/qemu-plugin.h" ] || exit 0
cc -shared -O2 -fPIC -I"$work/build" "$work/build/qemu-count.c" -o count.so
nm=/opt/sp16/toolchain/bin/arm-linux-gnueabi-nm
markers=$("$nm" "$probe"|awk '$3=="bench_begin"{b=$1}$3=="bench_end"{e=$1}END{print "begin="b",end="e}')
if [ -f "$work/build/cache.c" ]; then cc -shared -O2 -fPIC -I"$work/build" "$work/build/cache.c" -o cache.so; fi
for side in fast reference; do
    if [ "$side" = reference ]; then
        cmake -S "$work" -B ref -DCMAKE_TOOLCHAIN_FILE="$work/cmake/sp16plugins-unit.cmake" -DPALETTE_REFERENCE=ON
        cmake --build ref --target Palette -j2
        so="ref/Palette.clap"
    fi
    cp "$so" ./test.clap
    for scene in solo octet unity dense sf2 split seam sweep split2 split3 split4 split7 split15 filter decay; do
        log="$work/build/arm/$scene.$side.log"
        $run -plugin "./count.so,$markers" "$probe" ./test.clap "$scene" >"$log" 2>&1 || { cat "$log"; exit 1; }
        cat "$log"
        grep -q 'calls 192' "$log"
        grep "^$scene " "$log" >"$scene.$side"
        if [ "$side" = reference ]; then cmp "$scene.fast" "$scene.reference"; fi
    done
    if [ -f cache.so ]; then
        for pad in A AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA; do
            PAD="$pad" $run -plugin "./cache.so,$markers" "$probe" ./test.clap dense
        done
    fi
done
echo 'PASS matched ARM audio hashes for all fifteen scenes'
