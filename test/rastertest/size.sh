#!/bin/bash
# The raster library built as an app builds it (32 bits, no C library):
# each file's code and data, and the sum.  Warnings shown.
#     test/rastertest/size.sh [OUTDIR]
set -euo pipefail
cd "$(dirname "$0")/../.."
out="${1:-build/raster/size}"
mkdir -p "$out"
flags="-m32 -std=gnu99 -ffreestanding -nostdlib -nostdinc -fno-pie -fno-pic -fno-builtin -fno-common -O2 -march=i386 -mtune=pentium -mno-mmx -mno-sse -mno-sse2 -mno-80387 -msoft-float -fno-asynchronous-unwind-tables -fno-unwind-tables -fstack-protector-strong -mstack-protector-guard=global -fomit-frame-pointer -fno-tree-loop-distribute-patterns -Wall -Wextra -Wno-unused-parameter -Wno-array-bounds -Isrc/apps/sdk"
objs=()
for f in src/apps/lib/raster/*.c; do
    o="$out/$(basename "$f" .c).o"
    nice -n 19 gcc $flags -c "$f" -o "$o"
    objs+=("$o")
done
size -t "${objs[@]}"
