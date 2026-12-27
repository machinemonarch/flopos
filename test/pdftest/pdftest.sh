#!/usr/bin/env bash
# pdftest.sh -- the PDF library (src/apps/lib/pdf) on this PC.
#
#   test/pdftest/pdftest.sh            build, make the test PDFs, check them all
#   test/pdftest/pdftest.sh size       only the library's size, built as an app is
#   test/pdftest/pdftest.sh one F.pdf  print what one file's pages say
#
# Builds into build/pdftest/: the library as apps are built (32-bit, no C
# library) to measure it, and for this PC with the memory checker to test
# it.  Prints ok or FAILED.  See pdftest.c and pdfcheck.py.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
root="$(cd "$here/../.." && pwd)"
out="$root/build/pdftest"
lib="$root/src/apps/lib/pdf"
mkdir -p "$out/obj"

appflags=(-m32 -std=gnu99 -ffreestanding -nostdlib -nostdinc -fno-pie -fno-pic -fno-builtin -fno-common
          ${OPT:--O2} -march=i386 -mtune=pentium -mno-mmx -mno-sse -mno-sse2 -mno-80387 -msoft-float
          -fno-asynchronous-unwind-tables -fno-unwind-tables -fstack-protector-strong
          -mstack-protector-guard=global -fomit-frame-pointer -fno-tree-loop-distribute-patterns
          -Wall -Wextra -Wno-unused-parameter -Werror -I"$root/src/apps/sdk" -I"$lib")

measure() {
    local f o
    for f in "$lib"/*.c; do
        o="$out/obj/$(basename "${f%.c}").o"
        gcc "${appflags[@]}" -c "$f" -o "$o"
    done
    # no call may leave the library but to what crt.c gives
    ld -m elf_i386 -r -o "$out/pdf.o" "$out"/obj/*.o
    if nm -u "$out/pdf.o" | grep -v -E ' (memset|memcpy|memmove|__stack_chk_fail|__stack_chk_guard)$' | grep -q ' U '; then
        echo "FAILED  size: the library calls out:"; nm -u "$out/pdf.o"; exit 1
    fi
    size -t "$out"/obj/*.o | awk 'END { printf "ok  size: %d bytes of code and tables, %d of data, %d zeroed\n", $1, $2, $3 }'
}

host() {
    gcc -O1 -g -fno-omit-frame-pointer -fsanitize=address,undefined -fno-sanitize-recover=undefined \
        -Wall -Wno-unused-parameter -I"$root/src/apps/sdk" -I"$lib" -I"$root/src/kernel" \
        -o "$out/pdftest" "$here/pdftest.c" "$here/kinflate.c" "$root/src/kernel/inflate.c" "$lib"/*.c
}

case "${1:-all}" in
size) measure ;;
one)  host; "$out/pdftest" "${2:?a PDF file}" ;;
*)    measure; host; python3 -I "$here/pdfcheck.py" "$out" ;;
esac
