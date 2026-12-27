#!/usr/bin/env bash
# pdfdrawtest.sh -- the PDF page renderer (src/apps/lib/pdfdraw) on this PC.
#
#   test/pdfdrawtest/pdfdrawtest.sh            size, then build and compare (pagecompare.py)
#   test/pdfdrawtest/pdfdrawtest.sh size       only its size, at -Os and as apps are built (-O2)
#   test/pdfdrawtest/pdfdrawtest.sh build      only the host tool, build/pdfdraw/pdfdraw
#
# Prints ok or FAILED.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
root="$(cd "$here/../.." && pwd)"
out="$root/build/pdfdraw"
libs=(pdfdraw pdf raster jpeg)
mkdir -p "$out/obj"
inc=(-I"$root/src/apps/sdk")
for l in "${libs[@]}"; do inc+=(-I"$root/src/apps/lib/$l"); done

appflags=(-m32 -std=gnu99 -ffreestanding -nostdlib -nostdinc -fno-pie -fno-pic -fno-builtin -fno-common
          -march=i386 -mtune=pentium -mno-mmx -mno-sse -mno-sse2 -mno-80387 -msoft-float
          -fno-asynchronous-unwind-tables -fno-unwind-tables -fstack-protector-strong
          -mstack-protector-guard=global -fomit-frame-pointer -fno-tree-loop-distribute-patterns
          -Wall -Wextra -Wno-unused-parameter -Werror "${inc[@]}")

measure() {
    local f o objs=()
    rm -f "$out"/obj/*.o
    for f in "$root"/src/apps/lib/pdfdraw/*.c; do
        o="$out/obj/$(basename "${f%.c}").o"
        nice -n 19 gcc "${appflags[@]}" "${OPT:--Os}" -c "$f" -o "$o"
        objs+=("$o")
    done
    # only the other libraries and what crt.c gives may be called
    ld -m elf_i386 -r -o "$out/pdfdraw.o" "${objs[@]}"
    if nm -u "$out/pdfdraw.o" | grep -v -E ' (memset|memcpy|memmove|__stack_chk_fail|__stack_chk_guard|(pdf|pd|r|rf|rg|rp|rm|rs14|jpeg)_[a-z0-9_]+)$' | grep -q ' U '; then
        echo "FAILED  size: pdfdraw calls out:"; nm -u "$out/pdfdraw.o"; exit 1
    fi
    objcopy -O binary -j .text -j .rodata -j .rodata.str1.1 -j .rodata.str1.4 "$out/pdfdraw.o" "$out/pdfdraw.bin"
    packed=$(python3 -I -c 'import sys, zlib; print(len(zlib.compress(open(sys.argv[1], "rb").read(), 9)))' "$out/pdfdraw.bin")
    size -t "${objs[@]}" | awk -v o="${OPT:--Os}" -v z="$packed" \
        'END { printf "ok  size (%s): pdfdraw %d bytes of code and tables, %d of data, %d zeroed; %d packed\n", o, $1, $2, $3, z }'
}

host() {
    local src=()
    for l in "${libs[@]}"; do src+=("$root"/src/apps/lib/$l/*.c); done
    nice -n 19 gcc -O1 -g -fno-omit-frame-pointer -fsanitize=address,undefined -fno-sanitize-recover=undefined \
        -fno-sanitize=signed-integer-overflow,shift -Wall -Wno-unused-parameter "${inc[@]}" -I"$root/src/kernel" \
        -o "$out/pdfdraw" "$here/pdfdraw.c" "$root/test/pdftest/kinflate.c" "$root/src/kernel/inflate.c" "${src[@]}"
}

case "${1:-all}" in
size)  measure; OPT=-O2 measure ;;
build) host ;;
*)     measure; OPT=-O2 measure; host; nice -n 19 python3 -I "$here/pagecompare.py" ;;
esac
