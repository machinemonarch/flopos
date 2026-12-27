#!/bin/bash
# The inventory's room on a card, FLOPOS started from the floppy, against
# this PC's count (room.py, itself checked against mdir): the drive line
# and the HDD's figures when first looked at, after a file copied onto it
# and after one removed; then fsck.fat.  KIND is the card:
#   fat12      32 MB of FAT12 at sector 63, as installers before 1.50 made it
#   fat32      512 MB of FAT32 whose FSInfo keeps no count (0xFFFFFFFF)
#   fat32-8g   8 GB of FAT32: more than 4 GB of bytes
#   fat16      512 MB of FAT16: not read, so no HDD at all
#   fat16-12   FAT16 of 4090 clusters behind a FAT12 partition type: not
#              read as FAT12 (its table is not one)
#   test/fstest/cards.sh KIND [IMAGE]       prints ok or FAILED
set -euo pipefail
cd "$(dirname "$0")/../.."
export TMPDIR="${TMPDIR:-$PWD/build/tmp}"; mkdir -p "$TMPDIR"   # never the system's /tmp
work=$(mktemp -d); trap 'rm -rf "${work:?}"' EXIT
export MTOOLS_SKIP_CHECK=1
kind="${1:?KIND}"
fail() { echo "FAILED ($kind): $1"; exit 1; }
free() { mdir -i "$1" :: | awk '/bytes free/ { gsub(/ /, "", $0); sub(/bytesfree/, "", $0); print }'; }
cp "${2:-dist/flopos.img}" "$work/x.img"
mdel -i "$work/x.img" ::ROOM.BIN
head -c 40000 /dev/urandom > "$work/a.bin"
head -c 700000 /dev/urandom > "$work/c.bin"
mcopy -i "$work/x.img" "$work/a.bin" ::INVENTORY/a.bin
card() {                                 # SIZE TYPE SECTOR KB MKFS-OPTIONS...  (KB 0: to the end)
    local size="$1" type="$2" at="$3" kb="$4"; shift 4
    truncate -s "$size" "$work/card.img"
    printf 'label: dos\nstart=%s, type=%s\n' "$at" "$type" | sfdisk -q "$work/card.img"
    [ "$kb" = 0 ] && kb=$(( ($(stat -c%s "$work/card.img") / 512 - at) / 2 ))
    mkfs.fat "$@" -n CARD --offset "$at" "$work/card.img" "$kb" > /dev/null 2>&1
    off=$(( at * 512 ))
}
case "$kind" in
    fat12)    card 32M 1 63 32700 -F 12 -s 16 -f 2 -r 512 ;;        # 65400 sectors: 4083 clusters, FATs of 12
    fat32)    card 512M c 2048 0 -F 32 ;;
    fat32-8g) card 8G c 2048 0 -F 32 ;;
    fat16)    card 512M 6 2048 0 -F 16 ;;
    fat16-12) card 16M 1 63 0 -F 16 -s 1 -f 2 -r 512             # then cut to 4090 clusters, FATs of 16 sectors
              python3 - "$work/card.img" "$off" <<'EOF'
import struct, sys
f = open(sys.argv[1], "r+b"); off = int(sys.argv[2])
f.seek(off); b = bytearray(f.read(512))
res = struct.unpack("<H", b[14:16])[0]
struct.pack_into("<H", b, 22, 16)
struct.pack_into("<H", b, 19, res + 2 * 16 + 32 + 4090)
struct.pack_into("<I", b, 32, 0)
f.seek(off); f.write(b)
f.seek(off + (res + 16) * 512); f.write(b"\xf8\xff\xff\xff")     # the second FAT's first two entries
EOF
              ;;
    *) fail "no such kind" ;;
esac
p="$work/card.img@@$off"
[ "$kind" = fat16-12 ] && mlabel -i "$p" ::CARD           # its top folder was moved: the name again
mmd -i "$p" ::INVENTORY
mcopy -i "$p" "$work/c.bin" ::INVENTORY/c.bin
if [ "$kind" = fat32 ]; then                       # the FSInfo sector's count: not known
    fsi=$(od -An -tu2 -j $(( off + 48 )) -N2 "$work/card.img" | tr -d ' ')
    printf '\xff\xff\xff\xff' | dd of="$work/card.img" bs=1 seek=$(( off + fsi * 512 + 488 )) conv=notrunc status=none
fi
read -r raw cfree ctotal < <(python3 test/fstest/room.py "$work/card.img" "$off")
[ "$raw" = "$(free "$p")" ] || fail "room.py counts $raw bytes free, mdir $(free "$p")"

if [ "${kind#fat16}" != "$kind" ]; then           # not read: no HDD, nothing on it changed
    python3 test/bench/bench.py --keep --hd "$work/card.img" "$work/x.img" "$work/a" \
        'type:inventory\n=>\[inventory\] drives: floppy [0-9]+ free of 1457664, disk 0 free of 0,' 'key:tab' 'key:esc' > "$work/a.txt" \
        || fail "$(grep -v '^ok' "$work/a.txt" | tr '\n' ' ')"
    ! grep -q -a "\[inventory\] disk:" "$work/a/serial.log" || fail "the HDD was reached"
else
    python3 test/bench/bench.py --keep --hd "$work/card.img" "$work/x.img" "$work/a" \
        "type:inventory\n=>\[inventory\] drives: floppy [0-9]+ free of 1457664, disk $cfree free of $ctotal," \
        "key:tab=>\[inventory\] disk: $cfree bytes free of $ctotal\r?\n" \
        'key:tab=>\[inventory\] / 1 things' 'key:c=>pending: 1 file ready to copy from FDD' \
        'key:tab=>\[inventory\] disk: / 1 things' 'key:p=>\[inventory\] ok: Copied to HDD\.' > "$work/a.txt" \
        || fail "$(grep -v '^ok' "$work/a.txt" | tr '\n' ' ')"
    read -r raw cfree ctotal < <(python3 test/fstest/room.py "$work/card.img" "$off")
    grep -a "\[inventory\] disk: .* bytes free" "$work/a/serial.log" | tail -1 | grep -q -E "disk: $cfree bytes free of $ctotal([^0-9]|$)" \
        || fail "after the copy: $(grep -a 'disk: .* bytes free' "$work/a/serial.log" | tail -1); this PC counts $cfree of $ctotal"
    python3 test/bench/bench.py --keep --hd "$work/card.img" "$work/x.img" "$work/b" \
        'type:inventory\n=>\[inventory\] / 1 things' 'key:tab=>\[inventory\] disk: / 2 things' 'key:end' \
        'key:delete=>ask: Remove' 'key:y=>\[inventory\] ok: Removed' 'key:esc' > "$work/b.txt" \
        || fail "$(grep -v '^ok' "$work/b.txt" | tr '\n' ' ')"
    read -r raw cfree ctotal < <(python3 test/fstest/room.py "$work/card.img" "$off")
    grep -a "\[inventory\] disk: .* bytes free" "$work/b/serial.log" | tail -1 | grep -q -E "disk: $cfree bytes free of $ctotal([^0-9]|$)" \
        || fail "after the removal: $(grep -a 'disk: .* bytes free' "$work/b/serial.log" | tail -1); this PC counts $cfree of $ctotal"
    cmp -s "$work/a.bin" <(mtype -i "$p" ::INVENTORY/a.bin) || fail "the copy differs"
    ! mdir -i "$p" ::INVENTORY/c.bin > /dev/null 2>&1 || fail "c.bin is still there"
fi
! grep -q -a "\[wall\] app fault" "$work/a/serial.log" || fail "the inventory crashed"
dd if="$work/card.img" of="$work/part.img" bs=4M iflag=skip_bytes skip="$off" conv=sparse status=none
fsck.fat -n "$work/part.img" > "$work/fsck.txt" 2>&1 || fail "fsck.fat finds the card broken: $(tr '\n' ' ' < "$work/fsck.txt")"
echo ok
