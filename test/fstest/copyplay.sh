#!/bin/bash
# Long names, choosing where a copy goes, and playing and opening from
# either drive, against this PC's own tools.
#   one: started from the floppy, a FAT32 card beside it and a Rock Ridge
#        CD: a 113-letter name copied off the CD to the card and to the
#        floppy (C, Tab through FDD, HDD and CD, P), X refused on the
#        CD, a name with ':' copied as '_', a folder
#        (a 230-letter name and a folder with a dot inside) to the card,
#        a copy begun and left (Esc), one from the card to the floppy, then
#        a 1.5 MB XM played off the card.
#   two: started from a card decreasemehere made, a plain floppy beside
#        it and a Joliet CD: a 616 KB mp3 played off the floppy, a
#        document on the floppy opened in scribe and saved there, a PDF on
#        it opened in owl, each coming back to the floppy, and a name with
#        a, a and o off the CD onto the floppy.
# Every copy byte for byte under its name (mtools), fsck.fat on every disk.
#   test/fstest/copyplay.sh [IMAGE] [one|two]          prints ok or FAILED
set -euo pipefail
cd "$(dirname "$0")/../.."
export TMPDIR="${TMPDIR:-$PWD/build/tmp}"; mkdir -p "$TMPDIR"   # never the system's /tmp
work=$(mktemp -d); trap 'rm -rf "${work:?}"' EXIT
export MTOOLS_SKIP_CHECK=1
fail() { echo "FAILED: $1"; exit 1; }
img="${1:-dist/flopos.img}"
same() { cmp -s "$1" <(mtype -i "$2" "$3") || fail "$3 differs or is not there"; }
none() { ! mdir -i "$1" "$2" > /dev/null 2>&1 || fail "$2 is there and should not be"; }
crashed() { ! grep -q -a "\[wall\] app fault\|\[player\] fault" "$1/serial.log" || fail "an app or the player crashed"; }
long="Practical.Workshop.Manual.Made.Simple.10.Strategies.for.Repairing.Bicycles,.Brakes.Gears.Wheels.and.Chains.pdf"
huge="$(printf 'Very%.0s' {1..10}) long name $(printf 'abcdefghij%.0s' {1..17}) ends.bin"   # 230 letters
[ ${#long} = 110 ] && [ ${#huge} = 230 ] || fail "the test's own names"
mkdir -p "$work/src"
python3 - "$work/src" <<'EOF'
import os, random, struct, sys
d = sys.argv[1]
rnd = random.Random(3)
for name, n in (("long", 60000), ("colon", 3000), ("lvl", 9000), ("huge", 20000), ("vol", 7000), ("x", 4000), ("blab", 5000)):
    open(os.path.join(d, name), "wb").write(bytes(rnd.getrandbits(8) for _ in range(n)))
sys.path.insert(0, os.path.join(os.getcwd(), "test", "audiotest"))
import seektest                                          # its song, and a 1.4 MB sample beside it
big = [rnd.randint(-100, 100) for _ in range(1400000)]
s = bytearray(seektest.song())
s[72:74] = struct.pack("<H", struct.unpack("<H", s[72:74])[0] + 1)   # one instrument more
open(os.path.join(d, "big.xm"), "wb").write(bytes(s) + seektest.instr(big, 0, 0, 0))
import oddmp3                                            # 22 s at 224 kbps: 616 KB
music = oddmp3.music
oddmp3.music = lambda rate, secs=22: music(rate, 22)
open(os.path.join(d, "song.mp3"), "wb").write(oddmp3.lame(44100, 2, 1, 224))
EOF
[ "$(stat -c%s "$work/src/big.xm")" -gt 1400000 ] && [ "$(stat -c%s "$work/src/song.mp3")" -gt 600000 ] || fail "the test's own songs"
card() {                                                # a FAT32 card as mkfs.fat makes one
    truncate -s 48M "$1"
    printf 'label: dos\nstart=2048, type=c\n' | sfdisk -q "$1"
    mkfs.fat -F 32 -s 1 -n CARD --offset 2048 "$1" $(( (48 * 2048 - 2048) / 2 )) > /dev/null
}
fsck_card() {
    dd if="$1" of="$1.part" bs=4M iflag=skip_bytes skip="$2" conv=sparse status=none
    fsck.fat -n "$1.part" > /dev/null 2>&1 || fail "fsck.fat finds $(basename "$1") broken"
}

# ---- one: from the floppy -----------------------------------------------------
one() {
    local w="$work/one" wiz="Wizwars - Telstar Arcade"
    mkdir -p "$w/iso/$wiz/Vol.2"
    cp "$work/src/long" "$w/iso/$long"
    cp "$work/src/colon" "$w/iso/a:b.txt"
    cp "$work/src/lvl" "$w/iso/$wiz/Level 1.dat"
    cp "$work/src/huge" "$w/iso/$wiz/$huge"
    cp "$work/src/vol" "$w/iso/$wiz/Vol.2/inside.dat"
    genisoimage -quiet -r -o "$w/cd.iso" "$w/iso" 2> /dev/null
    cp "$img" "$w/x.img"
    mdel -i "$w/x.img" ::ROOM.BIN                          # room for the copies: no scripts here
    mmd -i "$w/x.img" ::INVENTORY/NOTES
    card "$w/card.img"
    local c="$w/card.img@@1M"
    mmd -i "$c" ::INVENTORY ::INVENTORY/Music
    mcopy -i "$c" "$work/src/x" ::INVENTORY/Music/x.txt
    mcopy -i "$c" "$work/src/big.xm" "::INVENTORY/zebra song.xm"   # last in the list
    python3 test/bench/bench.py --keep --hd "$w/card.img" --cd "$w/cd.iso" "$w/x.img" "$w/a" \
        'type:inventory\n=>\[inventory\] / 1 things' 'key:tab=>\[inventory\] disk: / 2 things' \
        'key:tab=>\[inventory\] CD: [0-9]+ things' \
        'key:down=>inside Practical' 'key:c=>pending: 1 file ready to copy from CD' \
        'key:tab=>\[inventory\] / 1 things' 'key:tab=>\[inventory\] disk: / 2 things' \
        'key:p=>\[inventory\] ok: Copied to HDD\.' \
        'key:tab=>\[inventory\] CD: [0-9]+ things' 'key:down' \
        'key:c=>pending: 1 file ready to copy from CD' 'key:tab=>\[inventory\] / 1 things' \
        'key:p=>\[inventory\] ok: Copied to FDD\.' \
        'key:tab=>\[inventory\] disk: / 3 things' 'key:tab=>\[inventory\] CD: [0-9]+ things' 'key:end' \
        'key:x=>\[inventory\] no: A CD can only be read' 'key:c=>pending: 1 file ready to copy from CD' \
        'key:tab=>\[inventory\] / 2 things' 'key:tab=>\[inventory\] disk: / 3 things' \
        "key:p=>ok: Copied as a_b\\.txt, since a name can't have : in it" \
        'key:tab=>\[inventory\] CD: [0-9]+ things' 'key:home' \
        'key:c=>pending: 1 folder ready to copy from CD' 'key:tab=>\[inventory\] / 2 things' \
        'key:tab=>\[inventory\] disk: / 4 things' \
        "key:p=>ok: Copied; 1 name inside changed, since a folder's name has no dot" \
        'key:home' 'key:c=>pending: 1 folder ready to copy from HDD' 'key:esc=>pending: none' \
        'key:c' 'key:tab=>\[inventory\] CD: [0-9]+ things' 'key:tab=>\[inventory\] / 2 things' \
        'key:home' 'key:ret=>\[inventory\] /NOTES 0 things' \
        'key:p=>\[inventory\] ok: Copied to FDD:/NOTES\.' \
        'key:tab=>\[inventory\] disk: / 5 things' 'key:end=>inside zebra song\.xm' \
        'key:ret=>a file handed to the player[\s\S]*\[player\] processor: ' 'key:s' 'key:esc' \
        > "$w/a.txt" || fail "from the floppy: $(grep -v '^ok' "$w/a.txt" | tr '\n' ' ')"
    crashed "$w/a"
    ! grep -q -a "\[player\] stopped:" "$w/a/serial.log" || fail "the XM stopped: $(grep -a -m1 'stopped:' "$w/a/serial.log")"
    same "$work/src/long" "$c" "::INVENTORY/$long"
    same "$work/src/long" "$w/x.img" "::INVENTORY/$long"
    same "$work/src/colon" "$c" "::INVENTORY/a_b.txt"
    same "$work/src/lvl" "$c" "::INVENTORY/$wiz/Level 1.dat"
    same "$work/src/huge" "$c" "::INVENTORY/$wiz/$huge"
    same "$work/src/vol" "$c" "::INVENTORY/$wiz/Vol_2/inside.dat"
    same "$work/src/x" "$w/x.img" ::INVENTORY/NOTES/Music/x.txt
    same "$work/src/x" "$c" ::INVENTORY/Music/x.txt                    # a copy: the card's stays
    mdir -i "$c" ::INVENTORY | grep -q -F "$long" || fail "the card's listing does not have the long name whole"
    fsck.fat -n "$w/x.img" > /dev/null 2>&1 || fail "fsck.fat finds the floppy broken"
    fsck_card "$w/card.img" 1048576
}

# ---- two: from a card decreasemehere made -----------------------------------------
two() {
    local w="$work/two" mode='\[hd\] disk 0: 16 sectors a block' blab="Blåbär och ölkrus.txt"
    mkdir -p "$w/iso"
    cp "$work/src/blab" "$w/iso/$blab"
    genisoimage -quiet -J -o "$w/cd.iso" "$w/iso" 2> /dev/null
    cp "$img" "$w/y.img"
    truncate -s 64M "$w/hd.img"
    python3 test/bench/bench.py --hd "$w/hd.img" "$w/y.img" "$w/b" "type:decreasemehere\n=>$mode" \
        'key:ret' 'type:f' 'type:y=>\[install\] disk 0' > "$w/b.txt" || fail "install: $(tr '\n' ' ' < "$w/b.txt")"
    mformat -i "$w/f.img" -C -f 1440 ::
    mmd -i "$w/f.img" ::INVENTORY
    mcopy -i "$w/f.img" "$work/src/song.mp3" ::INVENTORY/song.mp3
    printf 'Old line.\n' > "$w/readme"
    mcopy -i "$w/f.img" "$w/readme" "::INVENTORY/Read me.md"
    python3 -I test/pdftest/mkpdfs.py "$w/pdfs" > /dev/null
    mcopy -i "$w/f.img" "$w/pdfs/differences.pdf" "::INVENTORY/book.pdf"
    python3 test/bench/bench.py --keep --boot-hd --hd "$w/hd.img" --cd "$w/cd.iso" "$w/f.img" "$w/c" \
        'type:inventory\n=>\[inventory\] / 0 things' 'key:tab=>\[inventory\] CD: [0-9]+ things' \
        'key:tab=>\[inventory\] floppy: / 3 things' \
        'key:end=>inside (song|SONG)\.(mp3|MP3)' \
        'key:ret=>a file handed to the player[\s\S]*\[player\] processor: [\s\S]*\[player\] processor: ' \
        'key:s' \
        'key:home' 'key:ret=>\[owl\] opened' 'key:esc=>\[inventory\] floppy: / 3 things' \
        'key:down' 'key:ret=>\[app\] SCRIBE' 'key:end' 'type:New line.' 'key:ctrl-s=>\[scribe\] saved' \
        'key:esc=>\[inventory\] floppy: / 3 things' \
        'key:tab=>\[inventory\] / 0 things' 'key:tab=>\[inventory\] CD: [0-9]+ things' \
        'key:c=>pending: 1 file ready to copy from CD' 'key:tab=>\[inventory\] floppy: / 3 things' \
        'key:p=>\[inventory\] ok: Copied to FDD\.' \
        'key:esc' > "$w/c.txt" || fail "from the card: $(grep -v '^ok' "$w/c.txt" | tr '\n' ' ')"
    crashed "$w/c"
    ! grep -q -a "\[player\] stopped:" "$w/c/serial.log" || fail "the mp3 stopped: $(grep -a -m1 'stopped:' "$w/c/serial.log")"
    mtype -i "$w/f.img" "::INVENTORY/Read me.md" | grep -q "New line" || fail "scribe's save is not on the floppy"
    same "$work/src/blab" "$w/f.img" "::INVENTORY/$blab"
    same "$work/src/song.mp3" "$w/f.img" ::INVENTORY/song.mp3
    fsck.fat -n "$w/f.img" > /dev/null 2>&1 || fail "fsck.fat finds the floppy broken"
    fsck_card "$w/hd.img" 32256
}

case "${2:-both}" in
    one) one ;;
    two) two ;;
    *) ( one ) & a=$!; ( two ) & b=$!; r=0
       wait $a || r=1; wait $b || r=1; [ $r = 0 ] || exit 1 ;;
esac
echo ok
