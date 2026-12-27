#!/bin/bash
# DECREASEMEHERE started from the hard disk it installed (Full Delulu from
# floppy OLD), with a floppy in the drive.  Promote me with floppy NEW (a
# newer FLOPOS: built with a higher number in src/kernel/gen/version.h):
# both numbers said, the system files the new floppy's, every file of the
# user's byte for byte as it was, fsck.fat clean, and it starts again as
# NEW.  No floppy in the drive, a floppy that is not FLOPOS's, and Full
# Delulu on the disk it runs from: each said, and the disk not touched.
# QEMU's PIIX disk, not the laptop's.
#   test/fstest/promote.sh OLD_IMAGE NEW_IMAGE [SIZE]     prints ok or FAILED
set -euo pipefail
cd "$(dirname "$0")/../.."
export TMPDIR="${TMPDIR:-$PWD/build/tmp}"; mkdir -p "$TMPDIR"   # never the system's /tmp
work=$(mktemp -d); trap 'rm -rf "${work:?}"' EXIT
export MTOOLS_SKIP_CHECK=1
old="${1:?OLD_IMAGE}"; new="${2:?NEW_IMAGE}"; size="${3:-64M}"
cp "$old" "$work/a.img"; cp "$new" "$work/b.img"
# the new floppy's STATE.BIN unlike any the disk could have, so the disk's is seen to stay
head -c "$(mtype -i "$work/b.img" ::STATE.BIN | wc -c)" /dev/urandom > "$work/b.img.state"
mcopy -o -i "$work/b.img" "$work/b.img.state" ::STATE.BIN
truncate -s "$size" "$work/hd.img"
fail() { echo "FAILED ($size): $1"; exit 1; }
mode='\[hd\] disk 0: 16 sectors a block, reads 32 bits a go'
ver() { mtype -i "$1" ::KERNEL.BIN | grep -a -o 'FLOPOS-VERSION [0-9.]*' | head -1 | cut -d' ' -f2; }
va=$(ver "$work/a.img"); vb=$(ver "$work/b.img")
[ -n "$va" ] && [ -n "$vb" ] && [ "$va" != "$vb" ] || fail "OLD and NEW must carry two different numbers ($va, $vb)"
head_sum() {                             # the MBR, the partition's reserved sectors and both FATs
    python3 - "$1" <<'EOF'
import hashlib, struct, sys
f = open(sys.argv[1], "rb"); f.seek(63 * 512); b = f.read(512)
res, spf = struct.unpack("<H", b[14:16])[0], struct.unpack("<I", b[36:40])[0]
f.seek(0); print(hashlib.md5(f.read((63 + res + 2 * spf) * 512)).hexdigest())
EOF
}
fsck() {
    dd if="$work/$1" of="$work/part-$1" bs=4M iflag=skip_bytes skip=32256 conv=sparse status=none
    fsck.fat -n "$work/part-$1" > "$work/fsck.txt" 2>&1 || fail "fsck.fat finds the partition broken: $(tr '\n' ' ' < "$work/fsck.txt")"
    rm -f "$work/part-$1"
}

# FLOPOS OLD on the disk, the user's things on it
python3 test/bench/bench.py --keep --hd "$work/hd.img" "$work/a.img" "$work/i" "type:decreasemehere\n=>$mode" \
    'key:ret' 'type:f' 'type:y=>\[install\] disk 0' > "$work/i.txt" || fail "install: $(tr '\n' ' ' < "$work/i.txt")"
part="$work/hd.img@@32256"
mkdir -p "$work/mine/Holiday pictures"
printf 'my note\r\n' > "$work/mine/NOTE.MD"
head -c 300000 /dev/urandom > "$work/mine/Holiday pictures/big.bin"
mcopy -s -i "$part" "$work/mine/NOTE.MD" "$work/mine/Holiday pictures" ::INVENTORY/
for f in BOOKMARK.TXT SITES.TXT; do      # the user's, at the size the floppy has them
    head -c "$(mtype -i "$part" "::$f" | wc -c)" /dev/urandom > "$work/$f"
    mcopy -o -i "$part" "$work/$f" "::$f"
done
printf 'something of mine at the top\r\n' > "$work/MINE.TXT"
mcopy -i "$part" "$work/MINE.TXT" ::
mkdir "$work/before"; mcopy -s -n -i "$part" ::/ "$work/before/"
sum=$(head_sum "$work/hd.img")
n=$(find "$work/before/INVENTORY" -mindepth 1 -maxdepth 1 | wc -l)

# refused, nothing written: no floppy, a floppy not FLOPOS's, Full Delulu on itself
mkfs.fat -C -n PLAIN "$work/plain.img" 1440 > /dev/null
mcopy -i "$work/plain.img" "$work/MINE.TXT" ::
for k in empty plain self; do
    cp "$work/hd.img" "$work/$k.hd"
    case $k in
        empty) fl=b.img; steps=('mon:eject -f floppy0' 'type:decreasemehere\n' 'key:ret=>\[install\] no floppy in the drive: nothing written') ;;
        plain) fl=plain.img; steps=('type:decreasemehere\n' "key:ret=>\\[install\\] the floppy is not FLOPOS's: nothing written") ;;
        self)  fl=b.img; steps=('type:decreasemehere\n' 'key:ret=>\[install\] floppy: FLOPOS' 'type:f=>\[install\] Full Delulu refused') ;;
    esac
    python3 test/bench/bench.py --boot-hd --hd "$work/$k.hd" "$work/$fl" "$work/$k" "${steps[@]}" > "$work/$k.txt" 2>&1 &
done
wait
for k in empty plain self; do
    grep -q FAILED "$work/$k.txt" && fail "$k: $(tr '\n' ' ' < "$work/$k.txt")"
    [ "$(head_sum "$work/$k.hd")" = "$sum" ] || fail "$k: the disk's tables were written"
    mkdir "$work/$k.got"; mcopy -s -n -i "$work/$k.hd@@32256" ::/ "$work/$k.got/"
    diff -r -x STATE.BIN "$work/before" "$work/$k.got" > /dev/null || fail "$k: a file on the disk changed"
done

# Promote me from the disk itself, the newer floppy in the drive
python3 test/bench/bench.py --boot-hd --hd "$work/hd.img" "$work/b.img" "$work/p" 'type:decreasemehere\n' \
    "key:ret=>\\[install\\] floppy: FLOPOS ${vb//./\\.}, disk 0: FLOPOS ${va//./\\.}" \
    'type:p=>\[install\] disk 0 made new' 'key:ret' "type:inventory\\n=>\\[inventory\\] / $n things" 'key:esc' \
    > "$work/p.txt" || fail "Promote me from the disk: $(tr '\n' ' ' < "$work/p.txt")"
mkdir "$work/want" "$work/got"
mcopy -s -n -i "$work/b.img" ::/ "$work/want/"
rm -rf "${work:?}/want/INVENTORY"; cp -r "$work/before/INVENTORY" "$work/want/"
for f in JOURNAL.TXT BOOKMARK.TXT SITES.TXT STATE.BIN MINE.TXT; do cp "$work/before/$f" "$work/want/$f"; done
mcopy -s -n -i "$part" ::/ "$work/got/"
# STATE.BIN stays the disk's, not the floppy's (FLOPOS may count a start in it)
cmp -s "$work/got/STATE.BIN" "$work/b.img.state" && fail "STATE.BIN is the floppy's"
cp "$work/got/STATE.BIN" "$work/want/STATE.BIN"
diff -r "$work/want" "$work/got" > "$work/diff.txt" || fail "after Promote me: $(head -c 300 "$work/diff.txt" | tr '\n' ' ')"
fsck hd.img
python3 test/bench/bench.py --boot-hd --hd "$work/hd.img" "$work/b.img" "$work/q" "type:inventory\n=>\[inventory\] / $n things" \
    'key:esc' > "$work/q.txt" || fail "from the disk promoted: $(tr '\n' ' ' < "$work/q.txt")"
echo ok
