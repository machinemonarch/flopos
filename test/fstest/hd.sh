#!/bin/bash
# FLOPOS put on a blank hard disk by decreasemehere (Full Delulu), then
# started from it:
# one FAT32 partition over the whole disk, every file landed whole (WRITE
# MULTIPLE), the disk must start and load apps (READ MULTIPLE, 32 bits a
# go), a document saved there and a file over 512 KB copied off a CD must
# be on the disk, its free room as this PC counts it and close to the
# disk's size.  Then decreasemehere again, from a newer floppy (Promote
# me): the user's files, the journal and an 8 KB STATE.BIN from before
# 1.49 kept, the system the new floppy's, the FAT clean.  Then Full Delulu
# over it: asked twice, nothing but the floppy's files left.  QEMU's PIIX
# disk, not the laptop's.
#   test/fstest/hd.sh [IMAGE] [SIZE]   SIZE as truncate takes it (64M by
#                                      default; 512M, 4G, 8G); prints ok or FAILED
set -euo pipefail
cd "$(dirname "$0")/../.."
export TMPDIR="${TMPDIR:-$PWD/build/tmp}"; mkdir -p "$TMPDIR"   # never the system's /tmp
work=$(mktemp -d); trap 'rm -rf "${work:?}"' EXIT
export MTOOLS_SKIP_CHECK=1
cp "${1:-dist/flopos.img}" "$work/x.img"
size="${2:-64M}"
truncate -s "$size" "$work/hd.img"
part="$work/hd.img@@32256"
fail() { echo "FAILED ($size): $1"; exit 1; }
mode='\[hd\] disk 0: 16 sectors a block, reads 32 bits a go'
fsck() {                                 # the partition, from sector 63 to the disk's end, judged by this PC
    dd if="$work/hd.img" of="$work/part.img" bs=4M iflag=skip_bytes skip=32256 conv=sparse status=none
    fsck.fat -n "$work/part.img" > "$work/fsck.txt" 2>&1 || fail "fsck.fat finds the partition broken: $(tr '\n' ' ' < "$work/fsck.txt")"
    rm -f "$work/part.img"
}

python3 test/bench/bench.py --keep --hd "$work/hd.img" "$work/x.img" "$work/a" "type:decreasemehere\n=>$mode" \
    'key:ret' 'type:f' 'type:y=>\[install\] disk 0' > "$work/a.txt" || fail "install: $(tr '\n' ' ' < "$work/a.txt")"
python3 - "$work/hd.img" <<'EOF' || fail "the partition does not cover the disk as FAT32"
import os, struct, sys
f = open(sys.argv[1], "rb"); mbr = f.read(512); f.seek(63 * 512); bs = f.read(512)
disk = os.path.getsize(sys.argv[1]) // 512
kind, start, size = mbr[446 + 4], *struct.unpack("<II", mbr[446 + 8:446 + 16])
ok = kind == 0x0C and start == 63 and size == disk - 63 and bs[82:90] == b"FAT32   " and struct.unpack("<I", bs[32:36])[0] == size
sys.exit(0 if ok else 1)
EOF
fsck
mkdir "$work/fl" "$work/hd" "$work/iso"
mcopy -s -n -i "$work/x.img" ::/ "$work/fl/"
mcopy -s -n -i "$part" ::/ "$work/hd/"
diff -r "$work/fl" "$work/hd" > /dev/null || fail "the files on the hard disk differ from the floppy's"

head -c 600000 /dev/urandom > "$work/iso/big.bin"
genisoimage -quiet -J -r -o "$work/cd.iso" "$work/iso"
python3 test/bench/bench.py --boot-hd --hd "$work/hd.img" --cd "$work/cd.iso" "$work/x.img" "$work/b" 'type:scribe note.md\n' \
    'type:hello there' 'key:ctrl-s=>saved' 'key:esc' 'type:remember\n=>Kept|Already' \
    'type:inventory\n=>\[inventory\] / 1 things' 'key:tab=>\[inventory\] CD: 1 things' 'key:c=>pending: 1 file ready to copy from CD' \
    'key:shift-tab=>\[inventory\] / 1 things' 'key:p=>\[inventory\] ok' 'key:esc' > "$work/b.txt" \
    || fail "from the hard disk: $(tr '\n' ' ' < "$work/b.txt")"
grep -q -E "$mode" "$work/b/serial.log" || fail "no READ MULTIPLE line when started from the hard disk"
[ "$(mtype -i "$part" ::INVENTORY/NOTE.MD | head -c 11)" = "hello there" ] || fail "the document is not on the hard disk"
cmp -s "$work/iso/big.bin" <(mtype -i "$part" ::INVENTORY/big.bin) || fail "the file copied off the CD differs"
mfree=$(mdir -i "$part" :: | awk '/bytes free/ { gsub(/ /, "", $0); sub(/bytesfree/, "", $0); print }')
read -r raw free total < <(python3 test/fstest/room.py "$work/hd.img" 32256)   # free: the last cluster left alone
[ "$raw" = "$mfree" ] || fail "room.py counts $raw bytes free, mdir $mfree"
grep -a "disk: .* bytes free" "$work/b/serial.log" | tail -1 | grep -q -E "disk: $free bytes free of $total([^0-9]|$)" \
    || fail "free room: $(grep -a 'disk: .* bytes free' "$work/b/serial.log" | tail -1); this PC counts $free of $total"
grep -a "drives: " "$work/b/serial.log" | tail -1 | grep -q -E "disk [0-9]+ free of $total," \
    || fail "drive line: $(grep -a 'drives: ' "$work/b/serial.log" | tail -1); this PC counts $total in all"
disk=$(stat -c%s "$work/hd.img")
[ "$free" -ge $(( disk / 100 * 97 - 3 * 1048576 )) ] || fail "free room $free of a $disk-byte disk: not the whole disk"
fsck

# a newer floppy over it: the user's things kept, an old-sized STATE.BIN too
mcopy -n -i "$part" ::STATE.BIN "$work/st"
{ head -c 24 "$work/st"; head -c $(( 8192 - 24 - 448 )) /dev/zero; tail -c 448 "$work/st"; } > "$work/state8k"
mcopy -o -i "$part" "$work/state8k" ::STATE.BIN
mcopy -n -i "$part" ::JOURNAL.TXT "$work/journal"
mcopy -n -i "$part" ::INVENTORY/NOTE.MD "$work/note"
printf 'a newer readme\r\n' > "$work/readme"
mcopy -o -i "$work/x.img" "$work/readme" ::README.TXT
python3 test/bench/bench.py --keep --hd "$work/hd.img" "$work/x.img" "$work/c" "type:decreasemehere\n=>$mode" \
    'key:ret' 'type:p=>\[install\] disk 0 made new' > "$work/c.txt" || fail "made new: $(tr '\n' ' ' < "$work/c.txt")"
for f in STATE.BIN:state8k JOURNAL.TXT:journal INVENTORY/NOTE.MD:note INVENTORY/big.bin:iso/big.bin README.TXT:readme; do
    cmp -s "$work/${f#*:}" <(mtype -i "$part" "::${f%%:*}") || fail "after making it new, ${f%%:*} is not as it should be"
done
mcopy -n -i "$part" ::KERNEL.BIN "$work/k2"
cmp -s "$work/k2" <(mtype -i "$work/x.img" ::KERNEL.BIN) || fail "after making it new, the kernel is not the floppy's"
fsck
python3 test/bench/bench.py --boot-hd --hd "$work/hd.img" "$work/x.img" "$work/d" 'type:inventory\n=>\[inventory\] / 2 things' \
    'key:esc' > "$work/d.txt" || fail "from the hard disk made new: $(tr '\n' ' ' < "$work/d.txt")"

# Full Delulu over FLOPOS: the user's things go, the floppy's come
python3 test/bench/bench.py --keep --hd "$work/hd.img" "$work/x.img" "$work/e" "type:decreasemehere\n=>$mode" \
    'key:ret' 'type:f' 'type:y' 'type:y=>\[install\] disk 0: FAT32' > "$work/e.txt" || fail "Full Delulu over FLOPOS: $(tr '\n' ' ' < "$work/e.txt")"
rm -rf "${work:?}/fl" "${work:?}/hd"; mkdir "$work/fl" "$work/hd"
mcopy -s -n -i "$work/x.img" ::/ "$work/fl/"
mcopy -s -n -i "$part" ::/ "$work/hd/"
diff -r "$work/fl" "$work/hd" > /dev/null || fail "after Full Delulu over FLOPOS, the files differ from the floppy's"
fsck
echo ok
