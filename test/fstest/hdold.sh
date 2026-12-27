#!/bin/bash
# Promote me on a disk with FLOPOS and the user's things on it: one an
# installer before 1.50 made (32 MB of FAT12 at sector 63; OLD a floppy
# built from an older commit), or one today's Full Delulu made (OLD -,
# FAT32 over the whole disk).  After it every file of the user's is as it
# was, byte for byte, the system files are the new floppy's, the
# partition keeps its size, fsck.fat finds it clean, and it starts.
# QEMU's PIIX disk, not the laptop's.
#   test/fstest/hdold.sh NEW_IMAGE OLD_IMAGE|- SIZE     prints ok or FAILED
set -euo pipefail
cd "$(dirname "$0")/../.."
export TMPDIR="${TMPDIR:-$PWD/build/tmp}"; mkdir -p "$TMPDIR"   # never the system's /tmp
work=$(mktemp -d); trap 'rm -rf "${work:?}"' EXIT
export MTOOLS_SKIP_CHECK=1
new="${1:?NEW_IMAGE}"; old="${2:?OLD_IMAGE or -}"; size="${3:?SIZE}"
cp "$new" "$work/x.img"
truncate -s "$size" "$work/hd.img"
part="$work/hd.img@@32256"
fail() { echo "FAILED ($size $old): $1"; exit 1; }
mode='\[hd\] disk 0: 16 sectors a block, reads 32 bits a go'
fsck() {                                 # the partition as the MBR has it, judged by this PC
    dd if="$work/hd.img" of="$work/part.img" bs=512 skip=63 count="$psize" status=none
    fsck.fat -n "$work/part.img" > "$work/fsck.txt" 2>&1 || fail "fsck.fat finds the partition broken: $(tr '\n' ' ' < "$work/fsck.txt")"
    rm -f "$work/part.img"
}
psize_now() { od -An -tu4 -j $(( 446 + 12 )) -N4 "$work/hd.img" | tr -d ' '; }

# the install, then the user's things put on by this PC
if [ "$old" = - ]; then
    python3 test/bench/bench.py --keep --hd "$work/hd.img" "$work/x.img" "$work/a" "type:decreasemehere\n=>$mode" \
        'key:ret' 'type:f' 'type:y=>\[install\] disk 0' > "$work/a.txt" || fail "Full Delulu: $(tr '\n' ' ' < "$work/a.txt")"
else
    cp "$old" "$work/o.img"
    python3 test/bench/bench.py --keep --hd "$work/hd.img" "$work/o.img" "$work/a" "type:decreasemehere\n=>$mode" \
        'key:ret' 'type:y=>\[install\] disk 0' > "$work/a.txt" || fail "the old install: $(tr '\n' ' ' < "$work/a.txt")"
    [ "$(psize_now)" = 65400 ] || fail "the old installer did not make 32 MB"
fi
psize=$(psize_now)
mkdir -p "$work/mine/Holiday pictures"
printf 'my note\r\n' > "$work/mine/NOTE.MD"
head -c 300000 /dev/urandom > "$work/mine/Holiday pictures/big.bin"
head -c 70000 /dev/urandom > "$work/mine/Mixed Case Notes.txt"
mcopy -s -i "$part" "$work/mine/NOTE.MD" "$work/mine/Holiday pictures" "$work/mine/Mixed Case Notes.txt" ::INVENTORY/
for f in JOURNAL.TXT BOOKMARK.TXT SITES.TXT STATE.BIN; do   # the user's, at the size the floppy has them
    n=$(mtype -i "$part" "::$f" | wc -c)
    head -c "$n" /dev/urandom > "$work/$f"
    mcopy -o -i "$part" "$work/$f" "::$f"
done
printf 'the first floppies wrote these\r\n' > "$work/WRITE1.MD"
printf 'something of mine at the top\r\n' > "$work/MINE.TXT"
mcopy -i "$part" "$work/WRITE1.MD" "$work/MINE.TXT" ::
mkdir "$work/before"
mcopy -s -n -i "$part" ::/ "$work/before/"

# what the disk must hold after: the new floppy's system, the user's things as they were
printf 'a newer readme\r\n' > "$work/readme"
mcopy -o -i "$work/x.img" "$work/readme" ::README.TXT
mkdir "$work/want" "$work/got"
mcopy -s -n -i "$work/x.img" ::/ "$work/want/"
rm -rf "${work:?}/want/INVENTORY"
cp -r "$work/before/INVENTORY" "$work/want/"
for f in JOURNAL.TXT BOOKMARK.TXT STATE.BIN SITES.TXT WRITE1.MD MINE.TXT; do cp "$work/before/$f" "$work/want/$f"; done

python3 test/bench/bench.py --keep --hd "$work/hd.img" "$work/x.img" "$work/c" "type:decreasemehere\n=>$mode" \
    'key:ret' 'type:p=>\[install\] disk 0 made new: ' > "$work/c.txt" || fail "Promote me: $(tr '\n' ' ' < "$work/c.txt")"
[ "$(psize_now)" = "$psize" ] || fail "the partition changed its size"
mcopy -s -n -i "$part" ::/ "$work/got/"
diff -r "$work/want" "$work/got" > "$work/diff.txt" || fail "after Promote me: $(head -c 300 "$work/diff.txt" | tr '\n' ' ')"
fsck
n=$(find "$work/want/INVENTORY" -mindepth 1 -maxdepth 1 | wc -l)
python3 test/bench/bench.py --boot-hd --hd "$work/hd.img" "$work/x.img" "$work/d" "type:inventory\n=>\[inventory\] / $n things" \
    'key:esc' > "$work/d.txt" || fail "from the disk promoted: $(tr '\n' ' ' < "$work/d.txt")"
echo ok
