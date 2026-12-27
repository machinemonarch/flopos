#!/bin/bash
# FAT32 card images, made by this PC's own tools (mkfs.fat -F 32, mtools):
# the system's files from a FLOPOS floppy in the top folder, an INVENTORY.
#
#   test/fstest/fat32.sh OUT.img [SIZE_KB] [SECTORS_PER_CLUSTER] [LEFT_KB]
#       an image for test/fstest/fstest.py; LEFT_KB: a filler file in the
#       top folder leaves only that much room (the full-disk case)
#   test/fstest/fat32.sh --read
#       files put into the inventory by mtools (long names, a folder, one
#       file in pieces) read back by FLOPOS's own code: prints ok or FAILED
#
# SIZE_KB 40000 and 1 sector a cluster by default: about 79,000 clusters,
# FAT32 by the count, a table of 620 sectors.
set -euo pipefail
cd "$(dirname "$0")/../.."
export TMPDIR="${TMPDIR:-$PWD/build/tmp}"; mkdir -p "$TMPDIR"   # never the system's /tmp
floppy=dist/flopos.img

make_img() {                             # OUT SIZE_KB SPC LEFT_KB
    local out="$1" kb="$2" spc="$3" left="$4" work
    work=$(mktemp -d)
    rm -f "$out"
    mkfs.fat -F 32 -s "$spc" -n FLOPOS -C "$out" "$kb" > /dev/null
    mcopy -n -i "$floppy" ::KERNEL.BIN ::HELP.TXT ::STATE.BIN "$work/"
    mcopy -i "$out" "$work/KERNEL.BIN" "$work/HELP.TXT" "$work/STATE.BIN" ::
    mmd -i "$out" ::INVENTORY
    if [ "$left" -gt 0 ]; then
        local free
        free=$(mdir -i "$out" :: | awk '/bytes free/ { gsub(/ /, "", $0); sub(/bytesfree/, "", $0); print }')
        head -c $(( free - left * 1024 )) /dev/zero > "$work/FILLER.BIN"
        mcopy -i "$out" "$work/FILLER.BIN" ::
    fi
    rm -rf "${work:?}"
}

if [ "${1:-}" != "--read" ]; then
    make_img "${1:?OUT.img}" "${2:-40000}" "${3:-1}" "${4:-0}"
    exit 0
fi

work=$(mktemp -d); trap 'rm -rf "${work:?}"' EXIT
img="$work/r.img"
make_img "$img" 40000 1 410                # nearly full: the last file must take the hole too
python3 test/fstest/fstest.py "$img" --ops 0 --cuts 0 > /dev/null    # builds build/fstest/fstest
mmd -i "$img" "::INVENTORY/Holiday pictures from Skåne"
python3 - "$work" <<'EOF'
import os, sys
d = sys.argv[1]
def fill(n, seed):
    x, out = seed, bytearray(n)
    for i in range(n):
        x = (x * 1103515245 + 12345) & 0xFFFFFFFF
        out[i] = (x >> 16) & 0xFF
    return bytes(out)
for name, n, seed in [("a.txt", 1, 1), ("NOTES.MD", 513, 2), ("Mixed Case Notes.txt", 70000, 3), ("big.bin", 300000, 4),
                      ("piece1.bin", 5000, 5), ("piece2.bin", 5000, 6)]:
    open(os.path.join(d, name), "wb").write(fill(n, seed))
EOF
for f in a.txt NOTES.MD "Mixed Case Notes.txt" piece1.bin piece2.bin; do mcopy -i "$img" "$work/$f" "::INVENTORY/$f"; done
mcopy -i "$img" "$work/big.bin" "::INVENTORY/Holiday pictures from Skåne/big.bin"
mdel -i "$img" ::INVENTORY/piece1.bin                     # a hole, so the next file is in pieces
free=$(mdir -i "$img" :: | awk '/bytes free/ { gsub(/ /, "", $0); sub(/bytesfree/, "", $0); print }')
head -c $(( free - 512 )) /dev/urandom > "$work/pieces.bin"     # all the room there is but a cluster: the hole too
mcopy -i "$img" "$work/pieces.bin" "::INVENTORY/pieces.bin"
# what FLOPOS reads, against this PC's own sums (å is 0x86 in FLOPOS's names)
out=$(printf '%s\n' "read a.txt" "read notes.md" "read mixed%20case%20notes.txt" "read Holiday%20pictures%20from%20Sk%86ne/BIG.BIN" \
      "read piece2.bin" "read pieces.bin" | build/fstest/fstest "$img")
want=$(python3 - "$work" <<'EOF'
import os, sys
d = sys.argv[1]
def summ(b):
    h = 2166136261
    for c in b: h = ((h ^ c) * 16777619) & 0xFFFFFFFF
    return h
for f in ["a.txt", "NOTES.MD", "Mixed Case Notes.txt", "big.bin", "piece2.bin", "pieces.bin"]:
    b = open(os.path.join(d, f), "rb").read()
    print("ok %d %d" % (len(b), summ(b)))
EOF
)
pieces=$(mshowfat -i "$img" ::INVENTORY/pieces.bin)
if [ "$out" = "$want" ] && [[ "$pieces" == *">"*">"* ]] && fsck.fat -n "$img" > /dev/null; then echo ok
else echo FAILED; echo "$out"; echo "--- wanted"; echo "$want"; echo "$pieces"; fi
