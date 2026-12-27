#!/bin/bash
# The inventory's two drives, against this PC's own tools.  Started from
# the floppy, with a FAT32 card made by mkfs.fat; then from a hard disk
# decreasemehere made, with a floppy.  Each way: a file and a folder (one
# inside it) marked with Shift and copied over (C, Tab, P), from the
# floppy into a folder made there (N); a file too big for the floppy
# refused, a cut one (X) left where it was; things cut and moved both
# ways.  From the floppy: two marked apart, a name already there given a
# (2), a copy into its own folder too, a rename (M) to a name taken asked
# again, Del on a folder and a file marked apart (No first), then on the
# renamed one.  From the hard disk
# the floppy is swapped for another and a new folder asked for: it must
# not go on the new one before it has been looked at; then for a third,
# changed elsewhere, which R shows.  QEMU's empty CD
# drive is never in the list nor reached by Tab.  Every copy byte for
# byte, nothing where it must not be, the disk's room at the end as this
# PC counts it, fsck.fat on every disk.  Third, M renames a file
# 10 -> 255 -> 20 letters on the floppy and on a card.
#   test/fstest/drives.sh [IMAGE] [one|two|three]   prints ok or FAILED
set -euo pipefail
cd "$(dirname "$0")/../.."
export TMPDIR="${TMPDIR:-$PWD/build/tmp}"; mkdir -p "$TMPDIR"   # never the system's /tmp
work=$(mktemp -d); trap 'rm -rf "${work:?}"' EXIT
export MTOOLS_SKIP_CHECK=1
fail() { echo "FAILED: $1"; exit 1; }
img="${1:-dist/flopos.img}"
same() { cmp -s "$1" <(mtype -i "$2" "$3") || fail "$3 differs"; }
none() { ! mdir -i "$1" "$2" > /dev/null 2>&1 || fail "$2 is there and should not be"; }
crashed() { ! grep -q -a "\[wall\] app fault" "$1/serial.log" || fail "the inventory crashed"; }
room() {                                 # OUT CARD OFFSET: the disk's room, as last listed, is this PC's count
    local raw free total
    read -r raw free total < <(python3 test/fstest/room.py "$2" "$3")
    grep -a "\[inventory\] disk: .* bytes free" "$1/serial.log" | tail -1 | grep -q -E "disk: $free bytes free of $total([^0-9]|$)" \
        || fail "room: $(grep -a 'disk: .* bytes free' "$1/serial.log" | tail -1); this PC counts $free of $total"
}
mkdir -p "$work/src"
for f in a:5000 f1:20000 s:3000 m:4000 c1:30000 d:2000 l:50000 huge:400000 dl:60000 x:10000 big2:300000 z:9000 fs:7000; do
    head -c "${f#*:}" /dev/urandom > "$work/src/${f%%:*}"
done

# ---- 1: from the floppy, a FAT32 card beside it -----------------------------
one() {
    cp "$img" "$work/x.img"
    mdel -i "$work/x.img" ::ROOM.BIN                       # room for the copies (the big ones still too big)
    mcopy -i "$work/x.img" "$work/src/a" "::INVENTORY/A long floppy name.txt"
    mmd -i "$work/x.img" ::INVENTORY/FDIR ::INVENTORY/FDIR/SUB ::INVENTORY/MV
    mcopy -i "$work/x.img" "$work/src/f1" ::INVENTORY/FDIR/f1.bin
    mcopy -i "$work/x.img" "$work/src/s" ::INVENTORY/FDIR/SUB/s.bin
    mcopy -i "$work/x.img" "$work/src/m" ::INVENTORY/MV/m.bin
    truncate -s 48M "$work/card.img"
    printf 'label: dos\nstart=2048, type=c\n' | sfdisk -q "$work/card.img"
    mkfs.fat -F 32 -s 1 -n CARD --offset 2048 "$work/card.img" $(( (48 * 2048 - 2048) / 2 )) > /dev/null
    card="$work/card.img@@1M"
    mmd -i "$card" ::INVENTORY ::INVENTORY/CDIR "::INVENTORY/CDIR/Deeper one"
    mcopy -i "$card" "$work/src/c1" ::INVENTORY/CDIR/c1.bin
    mcopy -i "$card" "$work/src/d" "::INVENTORY/CDIR/Deeper one/d.bin"
    mcopy -i "$card" "$work/src/l" "::INVENTORY/Card file with a long name.bin"
    mcopy -i "$card" "$work/src/huge" ::INVENTORY/huge.bin
    local bs=key:backspace,backspace,backspace,backspace
    python3 test/bench/bench.py --keep --hd "$work/card.img" "$work/x.img" "$work/a" \
        'type:inventory\n=>\[inventory\] / 3 things' 'key:tab=>\[inventory\] disk: / 3 things' \
        'key:shift-down=>\[inventory\] marked 2' 'key:c=>pending: 1 file and 1 folder ready to copy from HDD' \
        'key:tab=>\[inventory\] / 3 things' 'key:n' 'type:From card\n=>\[inventory\] /From card 0 things' \
        'key:p=>\[inventory\] ok: Copied 1 file and 1 folder to FDD:/From card\.' \
        'key:tab=>\[inventory\] disk: / 3 things' 'key:end' 'key:c=>pending: 1 file ready to copy from HDD' \
        'key:tab=>\[inventory\] /From card 2 things' 'key:p=>\[inventory\] no: There is not room' \
        'key:backspace=>\[inventory\] / 4 things' 'key:home' 'key:shift-up=>\[inventory\] marked 1' 'key:end' \
        'key:shift-end=>\[inventory\] marked 2' 'key:c=>pending: 1 file and 1 folder ready to copy from FDD' \
        'key:tab=>\[inventory\] disk: / 3 things' 'key:p=>\[inventory\] ok: Copied 1 file and 1 folder to HDD\.' \
        'key:tab=>\[inventory\] / 4 things' 'key:down,down' 'key:x=>pending: 1 folder ready to move from FDD' \
        'key:tab=>\[inventory\] disk: / 5 things' 'key:p=>\[inventory\] ok: Moved to HDD\.' \
        'key:down,down' 'key:x=>pending: 1 file ready to move from HDD' 'key:tab=>\[inventory\] / 3 things' \
        'key:p=>\[inventory\] ok: Moved to FDD\.' 'key:up' 'key:c=>pending: 1 file ready to copy from FDD' \
        'key:tab=>\[inventory\] disk: / 5 things' \
        'key:p=>\[inventory\] ok: Copied to HDD as A long floppy name \(2\)\.txt: that name was taken\.' \
        'key:end' 'key:c' 'key:p=>\[inventory\] ok: Copied to HDD as (HUGE|huge) \(2\)\.(BIN|bin): that name was taken\.' \
        'key:end' 'key:up' 'key:m' "$bs" "$bs" 'type:.bin\n=>\[inventory\] taken: (HUGE|huge)\.bin' \
        "$bs" 'type:-two.bin\n=>\[inventory\] ok: Renamed\.' \
        'key:home' 'key:shift-up=>\[inventory\] marked 1' 'key:end' 'key:shift-end=>\[inventory\] marked 2' \
        'key:delete=>ask: Remove 1 file and 1 folder and all in them for good' 'key:n=>\[inventory\] nothing removed' \
        'key:delete=>ask: Remove 1 file and 1 folder' 'key:y=>\[inventory\] ok: Removed 1 file and 1 folder\.' \
        'key:end' 'key:delete=>ask: Remove (HUGE|huge)-two\.bin for good' 'key:y=>\[inventory\] ok: Removed (HUGE|huge)-two\.bin\.' \
        'key:esc' > "$work/a.txt" \
        || fail "from the floppy: $(grep -v '^ok' "$work/a.txt" | tr '\n' ' ')"
    crashed "$work/a"
    same "$work/src/c1" "$work/x.img" "::INVENTORY/From card/CDIR/c1.bin"
    same "$work/src/d" "$work/x.img" "::INVENTORY/From card/CDIR/Deeper one/d.bin"
    same "$work/src/l" "$work/x.img" "::INVENTORY/From card/Card file with a long name.bin"
    same "$work/src/l" "$work/x.img" "::INVENTORY/Card file with a long name.bin"     # moved here
    none "$card" "::INVENTORY/Card file with a long name.bin"
    none "$work/x.img" "::INVENTORY/From card/huge.bin"
    same "$work/src/a" "$work/x.img" "::INVENTORY/A long floppy name.txt"            # copied, so still here
    same "$work/src/f1" "$card" ::INVENTORY/FDIR/f1.bin
    same "$work/src/s" "$card" ::INVENTORY/FDIR/SUB/s.bin
    same "$work/src/a" "$card" "::INVENTORY/A long floppy name.txt"
    same "$work/src/a" "$card" "::INVENTORY/A long floppy name (2).txt"
    same "$work/src/m" "$card" ::INVENTORY/MV/m.bin
    none "$work/x.img" ::INVENTORY/MV
    for f in CDIR huge.bin "huge (2).bin" huge-two.bin; do none "$card" "::INVENTORY/$f"; done
    room "$work/a" "$work/card.img" 1048576
    fsck.fat -n "$work/x.img" > /dev/null 2>&1 || fail "fsck.fat finds the floppy broken"
    dd if="$work/card.img" of="$work/cpart.img" bs=512 skip=2048 status=none
    fsck.fat -n "$work/cpart.img" > /dev/null 2>&1 || fail "fsck.fat finds the card broken"
}

# ---- 2: from a hard disk decreasemehere made, a floppy beside it ------------
two() {
    local part="$work/hd.img@@32256" mode='\[hd\] disk 0: 16 sectors a block'
    cp "$img" "$work/y.img"
    truncate -s 64M "$work/hd.img"
    python3 test/bench/bench.py --hd "$work/hd.img" "$work/y.img" "$work/b" "type:decreasemehere\n=>$mode" \
        'key:ret' 'type:f' 'type:y=>\[install\] disk 0' > "$work/b.txt" || fail "install: $(tr '\n' ' ' < "$work/b.txt")"
    mmd -i "$part" ::INVENTORY/DDIR
    mcopy -i "$part" "$work/src/x" ::INVENTORY/DDIR/x.bin
    mcopy -i "$part" "$work/src/dl" "::INVENTORY/Disk file with a long name.bin"
    mcopy -i "$part" "$work/src/big2" ::INVENTORY/big2.bin
    cp "$img" "$work/z.img"
    mdel -i "$work/z.img" ::ROOM.BIN
    cp "$img" "$work/other.img"                     # the same boot sector: only the change line tells
    cp "$work/other.img" "$work/third.img"           # changed on another computer: R shows it
    mmd -i "$work/third.img" ::INVENTORY/ELSEWHERE
    mcopy -i "$work/third.img" "$work/src/a" ::INVENTORY/elsewhere.txt
    mmd -i "$work/z.img" ::INVENTORY/ZDIR
    mcopy -i "$work/z.img" "$work/src/z" ::INVENTORY/ZDIR/z.bin
    mcopy -i "$work/z.img" "$work/src/fs" "::INVENTORY/Floppy song name.txt"
    python3 test/bench/bench.py --keep --boot-hd --hd "$work/hd.img" "$work/z.img" "$work/c" \
        'type:inventory\n=>\[inventory\] / 3 things' 'key:tab=>\[inventory\] floppy: / 2 things' \
        'key:shift-down=>\[inventory\] marked 2' 'key:c=>pending: 1 file and 1 folder ready to copy from FDD' \
        'key:tab=>\[inventory\] / 3 things' 'key:p=>\[inventory\] ok: Copied 1 file and 1 folder to HDD\.' \
        'key:home' 'key:c=>pending: 1 folder ready to copy from HDD' 'key:tab=>\[inventory\] floppy: / 2 things' \
        'key:p=>\[inventory\] ok: Copied to FDD\.' \
        'key:tab=>\[inventory\] / 5 things' 'key:home' 'key:down,down' 'key:x=>pending: 1 file ready to move from HDD' \
        'key:tab=>\[inventory\] floppy: / 3 things' 'key:p=>\[inventory\] no: There is not room' \
        'key:tab=>\[inventory\] / 5 things' 'key:home' 'key:down,down,down' 'key:x=>pending: 1 file ready to move from HDD' \
        'key:tab=>\[inventory\] floppy: / 3 things' 'key:p=>\[inventory\] ok: Moved to FDD\.' \
        "mon:change floppy0 $(realpath --relative-to=. "$work/other.img") raw" 'key:n' 'type:Made after\n=>\[inventory\] no: Another floppy' \
        'key:n' 'type:Made after\n=>\[inventory\] ok' \
        "mon:change floppy0 $(realpath --relative-to=. "$work/third.img") raw" 'key:r=>\[inventory\] floppy: / 2 things' \
        'key:tab=>\[inventory\] disk: [0-9]+ bytes free' 'key:esc' > "$work/c.txt" \
        || fail "from the hard disk: $(grep -v '^ok' "$work/c.txt" | tr '\n' ' ')"
    crashed "$work/c"
    same "$work/src/z" "$part" ::INVENTORY/ZDIR/z.bin
    same "$work/src/fs" "$part" "::INVENTORY/Floppy song name.txt"
    same "$work/src/x" "$work/z.img" ::INVENTORY/DDIR/x.bin
    same "$work/src/dl" "$work/z.img" "::INVENTORY/Disk file with a long name.bin"
    none "$part" "::INVENTORY/Disk file with a long name.bin"                      # moved
    none "$work/z.img" ::INVENTORY/big2.bin
    same "$work/src/big2" "$part" ::INVENTORY/big2.bin                              # no room: it stays
    none "$work/z.img" "::INVENTORY/Made after"
    mdir -i "$work/other.img" "::INVENTORY/Made after" > /dev/null 2>&1 || fail "the folder is not on the new floppy"
    room "$work/c" "$work/hd.img" 32256
    for f in z.img other.img; do fsck.fat -n "$work/$f" > /dev/null 2>&1 || fail "fsck.fat finds $f broken"; done
    dd if="$work/hd.img" of="$work/hpart.img" bs=4M iflag=skip_bytes skip=32256 conv=sparse status=none
    fsck.fat -n "$work/hpart.img" > /dev/null 2>&1 || fail "fsck.fat finds the hard disk broken"
}

# ---- 3: renames (M) of 10 -> 255 -> 20 letters, on the floppy and a card ----
# 255 letters take 21 entries, more than the old name's sector holds: the
# new name goes into the folder's free room (it grows), the old is struck.
three() {
    local x255 bs4 bs249 long="Short1$(printf 'x%.0s' $(seq 245)).txt" card="$work/rcard.img@@1M" n d to
    x255="type:$(printf 'x%.0s' $(seq 245)).txt\n=>\[inventory\] ok: Renamed\."
    bs4="key:$(printf 'backspace,%.0s' 1 2 3)backspace"
    bs249="key:$(printf 'backspace,%.0s' $(seq 248))backspace"
    cp "$img" "$work/r.img"
    mcopy -i "$work/r.img" "$work/src/a" "::INVENTORY/Short1.txt"
    truncate -s 48M "$work/rcard.img"
    printf 'label: dos\nstart=2048, type=c\n' | sfdisk -q "$work/rcard.img"
    mkfs.fat -F 32 -s 1 -n CARD --offset 2048 "$work/rcard.img" $(( (48 * 2048 - 2048) / 2 )) > /dev/null
    mmd -i "$card" ::INVENTORY
    mcopy -i "$card" "$work/src/s" "::INVENTORY/Short1.txt"
    # Each run renames on the floppy, then Tab, on the card; the disks are judged after each.
    for n in 255 20; do
        if [ $n = 255 ]; then set -- "$bs4" "$x255"; else set -- "$bs249" 'type:-is-twenty.txt\n=>\[inventory\] ok: Renamed\.'; fi
        python3 test/bench/bench.py --keep --hd "$work/rcard.img" "$work/r.img" "$work/r$n" \
            'type:inventory\n=>\[inventory\] / 1 things' 'key:home' 'key:m' "$@" \
            'key:tab=>\[inventory\] disk: / 1 things' 'key:home' 'key:m' "$@" 'key:esc' > "$work/r$n.txt" \
            || fail "renames to $n letters: $(grep -v '^ok' "$work/r$n.txt" | tr '\n' ' ')"
        crashed "$work/r$n"
        [ $n = 255 ] && to="$long" || to="Short1-is-twenty.txt"
        same "$work/src/a" "$work/r.img" "::INVENTORY/$to"
        same "$work/src/s" "$card" "::INVENTORY/$to"
        for d in "$work/r.img" "$card"; do
            [ "$(mdir -b -i "$d" ::INVENTORY | wc -l)" = 1 ] || fail "not one name in the folder after the rename to $n letters"
        done
        fsck.fat -n "$work/r.img" > /dev/null 2>&1 || fail "fsck.fat finds the floppy broken after the rename to $n letters"
        dd if="$work/rcard.img" of="$work/rpart.img" bs=512 skip=2048 status=none
        fsck.fat -n "$work/rpart.img" > /dev/null 2>&1 || fail "fsck.fat finds the card broken after the rename to $n letters"
    done
}

case "${2:-both}" in
    one) one ;;
    two) two ;;
    three) three ;;
    *) ( one ) & a=$!; ( two ) & b=$!; ( three ) & c=$!; r=0
       wait $a || r=1; wait $b || r=1; wait $c || r=1; [ $r = 0 ] || exit 1 ;;
esac
echo ok
