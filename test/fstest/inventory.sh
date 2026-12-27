#!/bin/bash
# The inventory against this PC's own tools: the drive lines' figures for
# the floppy, a FAT32 card made by mkfs.fat (FLOPOS started from the
# floppy) and a CD; Tab from FDD to HDD to CD and Shift-Tab back, the
# CD never a row in the list; X refused on the CD; files off the CD onto
# the floppy, byte for byte: P on the empty line after the only folder
# puts one at the top, P on the folder into it, its per cent on the wire
# a tenth at a time; one too big for the floppy refused before anything
# is written, its progress line and the reason in red; and Ctrl-Left in
# a folder while a sound plays is the music's, never up out of the
# folder.  What a folder holds and what a sound is, under the list.
# Then a folder of small files refused up front on a card of 4 KB
# clusters, where it would fit counted in 512-byte pieces.  Esc during a
# copy asks first: Y stops it at once, the file it was on not kept (a big
# one stopped halfway: gone, its room free again, its name free for the
# next copy); Esc again and it goes on to the end.  Looking about while
# one goes (Tab, into a folder and back), Del and P refused; Enter on a
# document asks first, N and it goes on; W and Y leave once it has
# stopped; a folder move stopped partway, nothing taken back; one big
# file's move stopped halfway: all of it still where it was.
#   test/fstest/inventory.sh [IMAGE]          prints ok or FAILED
set -euo pipefail
cd "$(dirname "$0")/../.."
export TMPDIR="${TMPDIR:-$PWD/build/tmp}"; mkdir -p "$TMPDIR"   # never the system's /tmp
work=$(mktemp -d); trap '[ -n "${KEEP:-}" ] && echo "kept $work" || rm -rf "${work:?}"' EXIT   # KEEP=1: the disks and logs stay
export MTOOLS_SKIP_CHECK=1
fail() { echo "FAILED: $1"; exit 1; }
free() { mdir -i "$1" :: | awk '/bytes free/ { gsub(/ /, "", $0); sub(/bytesfree/, "", $0); print }'; }
cp "${1:-dist/flopos.img}" "$work/x.img"
mdel -i "$work/x.img" ::ROOM.BIN ::OWL.APP             # room for the sound and the copy: no scripts, no books here
mkdir -p "$work/iso/FILES"
python3 - "$work" <<'EOF'
import math, os, struct, sys
d = sys.argv[1]
n = 11025 * 6
pcm = bytes(int(128 + 60 * math.sin(i * 2 * math.pi * 440 / 11025)) & 0xFF for i in range(n))
open(os.path.join(d, "a.wav"), "wb").write(b"RIFF" + struct.pack("<I", 36 + n) + b"WAVEfmt " +
    struct.pack("<IHHIIHH", 16, 1, 1, 11025, 11025, 1, 8) + b"data" + struct.pack("<I", n) + pcm)
open(os.path.join(d, "iso", "FILES", "small.txt"), "wb").write(os.urandom(5000))
open(os.path.join(d, "iso", "FILES", "mid.bin"), "wb").write(os.urandom(100000))
open(os.path.join(d, "iso", "FILES", "big.bin"), "wb").write(os.urandom(1600000))   # more than a floppy holds
EOF
mmd -i "$work/x.img" ::INVENTORY/MUSIC
mcopy -i "$work/x.img" "$work/a.wav" ::INVENTORY/MUSIC/a.wav
genisoimage -quiet -J -r -o "$work/cd.iso" "$work/iso"
truncate -s 48M "$work/card.img"                      # MBR, one FAT32 partition (0x0C) at 1 MB, an INVENTORY
printf 'label: dos\nstart=2048, type=c, bootable\n' | sfdisk -q "$work/card.img"
mkfs.fat -F 32 -s 1 -n CARD --offset 2048 "$work/card.img" $(( (48 * 2048 - 2048) / 2 )) > /dev/null
mmd -i "$work/card.img@@1M" ::INVENTORY
read -r raw cfree ctotal < <(python3 test/fstest/room.py "$work/card.img" 1048576)   # FLOPOS leaves the last cluster alone
[ "$raw" = "$(free "$work/card.img@@1M")" ] || fail "room.py counts $raw bytes free on the card, mdir $(free "$work/card.img@@1M")"
read -r raw ffree ftotal < <(python3 test/fstest/room.py "$work/x.img")   # the last cluster counted only if free
want="floppy $ffree free of 1457664, disk $cfree free of $ctotal, CD $(stat -c%s "$work/cd.iso")"

python3 test/bench/bench.py --keep --hd "$work/card.img" --cd "$work/cd.iso" "$work/x.img" "$work/a" \
    'type:inventory\n=>\[inventory\] / 1 things[\s\S]*inside MUSIC: .1 thing inside' \
    'key:ret=>\[inventory\] /MUSIC 1 things[\s\S]*inside [aA]\.[wW][aA][vV]: .0:06, 11\.025 kHz, mono, 8-bit' 'key:ret=>a file handed' \
    'key:ctrl-left' 'key:ctrl-right' 'key:backspace=>\[inventory\] / 1 things' \
    'key:tab=>\[inventory\] disk: / 0 things' 'key:tab=>\[inventory\] CD: 1 things' 'key:backspace' \
    'key:ret=>\[inventory\] CD:/FILES 3 things' 'key:x=>\[inventory\] no: A CD can only be read' \
    'key:end' 'key:c=>pending: 1 file ready to copy from CD:/FILES' 'key:tab=>\[inventory\] / 1 things' \
    'key:up' 'key:down' 'key:p=>\[inventory\] ok: Copied to FDD\.' 'key:shift-tab=>\[inventory\] CD:/FILES 3 things' \
    'key:c=>pending: 1 file ready to copy from CD:/FILES' 'key:tab=>\[inventory\] / 2 things' \
    'key:p=>\[inventory\] progress: 0%\r?\n\[inventory\] stopped at: Copying big\.bin from CD to FDD\.\.\. 0%\r?\n\[inventory\] no: There is not room on FDD for that: it needs' \
    'key:shift-tab=>\[inventory\] CD:/FILES 3 things' 'key:home' 'key:down' 'key:c=>pending: 1 file ready to copy from CD:/FILES' \
    'key:tab=>\[inventory\] / 2 things' 'key:home' 'key:p=>\[inventory\] ok: Copied to FDD:/MUSIC\.' \
    'key:esc' > "$work/a.txt" \
    || fail "$(grep -v '^ok' "$work/a.txt" | tr '\n' ' ')"
grep -q -E "\[inventory\] drives: $want" "$work/a/serial.log" \
    || fail "drive lines: $(grep -a -m1 'drives:' "$work/a/serial.log"); wanted $want"
! grep -q -a "\[wall\] app fault" "$work/a/serial.log" || fail "the inventory crashed"
cmp -s "$work/iso/FILES/small.txt" <(mtype -i "$work/x.img" ::INVENTORY/small.txt) || fail "the copy off the CD differs"
cmp -s "$work/iso/FILES/mid.bin" <(mtype -i "$work/x.img" ::INVENTORY/MUSIC/mid.bin) || fail "the copy into MUSIC differs"
! mdir -i "$work/x.img" ::INVENTORY/big.bin > /dev/null 2>&1 || fail "the copy too big left something"
pct=$(grep -a -o "progress: [0-9]*%" "$work/a/serial.log" | sed 's/progress: //' | tr '\n' ' ')
case "$pct" in "0% 100% 0% 0% "*"100% ") [ "$(wc -w <<< "$pct")" -ge 8 ] ;; *) false ;; esac \
    || fail "the per cent on the wire (small, too big, mid): $pct"
fsck.fat -n "$work/x.img" > /dev/null 2>&1 || fail "fsck.fat finds the floppy broken"

# A card of 4 KB clusters with 40 KB free, and a folder of twelve 1000-byte
# files: counted in 512s it fits (13 KB), counted as the card keeps files
# (a cluster each, one for the folder: 52 KB) it does not.  Refused before
# anything is written.
cp "${1:-dist/flopos.img}" "$work/y.img"
mdel -i "$work/y.img" ::ROOM.BIN
mmd -i "$work/y.img" ::INVENTORY/MANY
for i in $(seq 1 12); do head -c 1000 /dev/urandom > "$work/f$i"; mcopy -i "$work/y.img" "$work/f$i" "::INVENTORY/MANY/f$i.bin"; done
truncate -s 8M "$work/c4k.img"
printf 'label: dos\nstart=63, type=1\n' | sfdisk -q "$work/c4k.img"
mkfs.fat -F 12 -s 8 -n CARD --offset 63 "$work/c4k.img" $(( (8 * 2048 - 63) / 2 )) > /dev/null
mmd -i "$work/c4k.img@@32256" ::INVENTORY
read -r raw cfree ctotal < <(python3 test/fstest/room.py "$work/c4k.img" 32256)
head -c $(( cfree - 40960 )) /dev/zero > "$work/filler"
mcopy -i "$work/c4k.img@@32256" "$work/filler" ::INVENTORY/filler.bin
read -r raw cfree ctotal < <(python3 test/fstest/room.py "$work/c4k.img" 32256)
[ "$cfree" = 40960 ] || fail "the 4 KB card has $cfree bytes free, not 40960"
python3 test/bench/bench.py --keep --hd "$work/c4k.img" "$work/y.img" "$work/b" \
    'type:inventory\n=>\[inventory\] / 1 things' 'key:c=>pending: 1 folder ready to copy from FDD' \
    'key:tab=>\[inventory\] disk: / 1 things' \
    'key:p=>\[inventory\] stopped at: Copying MANY from FDD to HDD\.\.\. 0%\r?\n\[inventory\] no: There is not room on HDD for that: it needs 52 KiB, 40 KiB is free' \
    'key:esc' 'key:esc' > "$work/b.txt" \
    || fail "the 4 KB card: $(grep -v '^ok' "$work/b.txt" | tr '\n' ' ')"
! mdir -i "$work/c4k.img@@32256" ::INVENTORY/MANY > /dev/null 2>&1 || fail "the refused copy left MANY on the card"

# Esc while a folder of sixty files is copied off a CD onto a card: the
# box asks, Y, and it stops at once, the file going not kept.  One big
# file, Esc and Y halfway: stopped before its next tenth, nothing of it
# on the card, the card's room as before.  Then Esc and Esc again while
# it is copied once more, under its own name: the box goes, the copy goes
# on to the end.  Every file there whole, as many as the line says, the
# card unbroken.
# At the laptop's pace (--slow), for the keys to come mid-copy.
mkdir -p "$work/iso2/SIXTY"
python3 - "$work/iso2" <<'PY'
import os, sys
for i in range(60): open(os.path.join(sys.argv[1], "SIXTY", "part %02d.bin" % i), "wb").write(os.urandom(300000))
open(os.path.join(sys.argv[1], "big.bin"), "wb").write(os.urandom(16000000))
PY
genisoimage -quiet -J -r -o "$work/cd2.iso" "$work/iso2"
truncate -s 48M "$work/card2.img"
printf 'label: dos\nstart=2048, type=c\n' | sfdisk -q "$work/card2.img"
mkfs.fat -F 32 -s 1 -n CARD --offset 2048 "$work/card2.img" $(( (48 * 2048 - 2048) / 2 )) > /dev/null
mmd -i "$work/card2.img@@1M" ::INVENTORY
python3 test/bench/bench.py --slow --keep --hd "$work/card2.img" --cd "$work/cd2.iso" "$work/x.img" "$work/c" \
    'type:inventory\n=>\[inventory\] / ' 'key:tab=>\[inventory\] disk: / 0 things' \
    'key:tab=>\[inventory\] CD: 2 things' 'key:home' 'key:c=>pending: 1 folder ready to copy from CD' 'key:tab=>\[inventory\] / ' 'key:tab=>\[inventory\] disk: / 0 things' \
    'key:p=>\[inventory\] progress: [1-9]0%' \
    'key:esc,y=>\[inventory\] ask: Stop it\?[\s\S]*esc: stopping now[\s\S]*\[inventory\] ok: Stopped: [0-9]+ of 60 files copied\.( The unfinished copy was removed\.)?\r?\n' \
    'key:tab=>\[inventory\] CD: 2 things' 'key:end' 'key:c=>pending: 1 file ready to copy from CD' 'key:tab=>\[inventory\] / ' 'key:tab=>\[inventory\] disk: / 1 things' \
    'key:p=>\[inventory\] progress: [1-9]0%' \
    'key:esc,y=>\[inventory\] ask: Stop it\?[\s\S]*esc: stopping now[\s\S]*\[inventory\] ok: Stopped: 0 of 1 files copied\. The unfinished copy was removed\.\r?\n[\s\S]*\[inventory\] disk: / 1 things' \
    'key:tab=>\[inventory\] CD: 2 things' 'key:end' 'key:c=>pending: 1 file ready to copy from CD' 'key:tab=>\[inventory\] / ' 'key:tab=>\[inventory\] disk: / 1 things' \
    'key:p=>\[inventory\] progress: [1-9]0%' 'key:esc,esc=>\[inventory\] ask: Stop it\?[\s\S]*ask: no, going on[\s\S]*\[inventory\] ok: Copied to HDD\.' \
    'key:esc' > "$work/c.txt" \
    || fail "Esc while copying: $(grep -v '^ok' "$work/c.txt" | tr '\n' ' ')"
! grep -q -a "\[wall\] app fault" "$work/c/serial.log" || fail "the inventory crashed"
said=$(grep -a -o "ok: Stopped: [0-9]* of 60" "$work/c/serial.log" | grep -o '[0-9]*' | head -1)
have=$(mdir -b -i "$work/card2.img@@1M" ::INVENTORY/SIXTY 2> /dev/null | wc -l)
[ "$have" = "$said" ] && [ "$have" -gt 0 ] && [ "$have" -lt 60 ] || fail "SIXTY holds $have files; the line said $said"
# The big file stopped halfway: at most one more tenth after Y, the card's
# room after it what it was before it, and the copy after it under the
# file's own name (nothing of the stopped one was in the way).
tr -d '\r' < "$work/c/serial.log" | awk '
    /\[inventory\] disk: [0-9]+ bytes free/ { room = $3; if (stopped == 1) { after = room; stopped = 2 } }
    /pending: 1 file ready to copy from CD/ && !before { before = room }
    /\[inventory\] esc: stopping now/ { if (before && !stopped) esc = 1 }
    esc == 1 && /\[inventory\] progress:/ { tenths++ }
    /ok: Stopped: 0 of 1 files copied/ { stopped = 1; esc = 2 }
    END { exit !(stopped == 2 && before == after && tenths <= 1) }' \
    || fail "the big file stopped halfway: the card's room or its per cent after Y are not as they should be"
! grep -q -a "that name was taken" "$work/c/serial.log" || fail "the stopped copy left its name taken"
mdir -b -i "$work/card2.img@@1M" ::INVENTORY/SIXTY | while read -r f; do
    cmp -s "$work/iso2/SIXTY/$(basename "$f")" <(mtype -i "$work/card2.img@@1M" "$f") || echo "$f"
done | grep -q . && fail "a file in SIXTY is not whole"
cmp -s "$work/iso2/big.bin" <(mtype -i "$work/card2.img@@1M" ::INVENTORY/big.bin) || fail "big.bin, Esc twice, not copied whole"
dd if="$work/card2.img" of="$work/c2part.img" bs=512 skip=2048 status=none
fsck.fat -n "$work/c2part.img" > /dev/null 2>&1 || fail "fsck.fat finds the card broken after the stopped copies"

# Looking about while a folder is copied off a CD onto a card: Tab to the
# CD, Enter on a document there (the box asks; N, and the copy goes on),
# into a folder there and back, Tab round to the card; Del and P refused
# with the line; W (to scribe) asks, Y stops it at once and only then
# leaves.  Every file there whole, as many as the line says.
rm -f "$work/cd2.iso" "$work/card2.img" "$work/c2part.img"; rm -rf "$work/iso2"
mkdir -p "$work/iso3/SIXTY"
python3 - "$work/iso3" <<'PY'
import os, sys
for i in range(60): open(os.path.join(sys.argv[1], "SIXTY", "part %02d.bin" % i), "wb").write(os.urandom(500000))
open(os.path.join(sys.argv[1], "note.txt"), "w").write("A note.\n")
PY
genisoimage -quiet -J -r -o "$work/cd3.iso" "$work/iso3"
truncate -s 48M "$work/card3.img"
printf 'label: dos\nstart=2048, type=c\n' | sfdisk -q "$work/card3.img"
mkfs.fat -F 32 -s 1 -n CARD --offset 2048 "$work/card3.img" $(( (48 * 2048 - 2048) / 2 )) > /dev/null
mmd -i "$work/card3.img@@1M" ::INVENTORY
python3 test/bench/bench.py --slow --keep --hd "$work/card3.img" --cd "$work/cd3.iso" "$work/x.img" "$work/d" \
    'type:inventory\n=>\[inventory\] / ' 'key:tab=>\[inventory\] disk: / 0 things' \
    'key:tab=>\[inventory\] CD: 2 things' 'key:home' 'key:c=>pending: 1 folder ready to copy from CD' 'key:tab=>\[inventory\] / ' 'key:tab=>\[inventory\] disk: / 0 things' \
    'key:p=>\[inventory\] progress: [1-9]0%' \
    'key:tab=>\[inventory\] CD: 2 things' 'key:end' 'key:ret,n=>\[inventory\] ask: A copy is going: leave\?[\s\S]*ask: no, going on' \
    'key:home' 'key:ret=>\[inventory\] CD:/SIXTY 60 things' 'key:backspace=>\[inventory\] CD: 2 things' \
    'key:tab=>\[inventory\] / ' 'key:tab=>\[inventory\] disk: / 1 things' \
    'key:delete=>\[inventory\] no: A copy is going: wait for it to finish\.' 'key:p=>\[inventory\] no: A copy is going: wait for it to finish\.' \
    'key:w,y=>\[inventory\] ask: A copy is going: leave\?[\s\S]*leaving: stopping now\r?\n[\s\S]*\[inventory\] ok: Stopped: [0-9]+ of 60 files copied\.( The unfinished copy was removed\.)?\r?\n[\s\S]*\[app\] SCRIBE' \
    'key:esc=>\[inventory\] disk: / 1 things' 'key:esc' > "$work/d.txt" \
    || fail "looking about while copying: $(grep -v '^ok' "$work/d.txt" | tr '\n' ' ')"
! grep -q -a "\[wall\] app fault" "$work/d/serial.log" || fail "the inventory crashed"
awk '/\[inventory\] ask: no, going on/ { no = 1 } /\[inventory\] CD:\/SIXTY 60 things/ { seen = no } seen && /\[inventory\] progress:/ { going = 1 } /\[inventory\] leaving:/ { exit !going }' "$work/d/serial.log" \
    || fail "the copy did not go on after N, while the CD was looked at"
said=$(grep -a -o "ok: Stopped: [0-9]* of 60" "$work/d/serial.log" | grep -o '[0-9]*' | head -1)
have=$(mdir -b -i "$work/card3.img@@1M" ::INVENTORY/SIXTY 2> /dev/null | wc -l)
[ "$have" = "$said" ] && [ "$have" -gt 0 ] && [ "$have" -lt 60 ] || fail "SIXTY holds $have files after leaving; the line said $said"
mdir -b -i "$work/card3.img@@1M" ::INVENTORY/SIXTY | while read -r f; do
    cmp -s "$work/iso3/SIXTY/$(basename "$f")" <(mtype -i "$work/card3.img@@1M" "$f") || echo "$f"
done | grep -q . && fail "a file in SIXTY is not whole after leaving"
dd if="$work/card3.img" of="$work/c3part.img" bs=512 skip=2048 status=none
fsck.fat -n "$work/c3part.img" > /dev/null 2>&1 || fail "fsck.fat finds the card broken after leaving mid-copy"
rm -f "$work/cd3.iso" "$work/card3.img" "$work/c3part.img"; rm -rf "$work/iso3"

# A folder of 150 files moved off the floppy onto a card, Esc once at the
# first tenth: what was moved is in both places, whole, nothing taken
# back; the floppy keeps all of it.  Then one file of 350 KB moved, Esc
# and Y while it goes: nothing of it on the card, all of it still on the
# floppy.
cp "${1:-dist/flopos.img}" "$work/z.img"
mdel -i "$work/z.img" ::ROOM.BIN ::BROWZER.APP ::OWL.APP   # room for the big file: neither is opened here
mkdir -p "$work/mv"
for i in $(seq -w 1 150); do head -c 1000 /dev/urandom > "$work/mv/M$i.BIN"; done
head -c 350000 /dev/urandom > "$work/lone.bin"
mmd -i "$work/z.img" ::INVENTORY/MOVE
mcopy -i "$work/z.img" "$work"/mv/* ::INVENTORY/MOVE/
mcopy -i "$work/z.img" "$work/lone.bin" ::INVENTORY/LONE.BIN
truncate -s 48M "$work/card4.img"
printf 'label: dos\nstart=2048, type=c\n' | sfdisk -q "$work/card4.img"
mkfs.fat -F 32 -s 1 -n CARD --offset 2048 "$work/card4.img" $(( (48 * 2048 - 2048) / 2 )) > /dev/null
mmd -i "$work/card4.img@@1M" ::INVENTORY
python3 test/bench/bench.py --slow --keep --hd "$work/card4.img" "$work/z.img" "$work/e" \
    'type:inventory\n=>\[inventory\] / 2 things' 'key:home' 'key:x=>pending: 1 folder ready to move from FDD' \
    'key:tab=>\[inventory\] disk: / 0 things' 'key:p=>\[inventory\] progress: [1-9]0%' \
    'key:esc,y=>\[inventory\] ask: Stop it\?[\s\S]*\[inventory\] ok: Stopped: 0 of 1 moved; the rest stay where they were\.' \
    'key:tab=>\[inventory\] / 2 things' 'key:end' 'key:x=>pending: 1 file ready to move from FDD' \
    'key:tab=>\[inventory\] disk: / 1 things' 'now:p=>\[inventory\] progress: [1-9]' \
    'key:esc,y=>\[inventory\] ask: Stop it\?[\s\S]*\[inventory\] ok: Stopped: 0 of 1 moved; the rest stay where they were\. The unfinished copy was removed\.' \
    'key:esc' > "$work/e.txt" \
    || fail "a move stopped: $(grep -v '^ok' "$work/e.txt" | tr '\n' ' ')"
! grep -q -a "\[wall\] app fault" "$work/e/serial.log" || fail "the inventory crashed"
have=$(mdir -b -i "$work/card4.img@@1M" ::INVENTORY/MOVE 2> /dev/null | wc -l)
[ "$have" -gt 0 ] && [ "$have" -lt 150 ] || fail "the stopped move left $have of 150 on the card"
[ "$(mdir -b -i "$work/z.img" ::INVENTORY/MOVE | wc -l)" = 150 ] || fail "the stopped move took files off the floppy"
! mdir -i "$work/card4.img@@1M" ::INVENTORY/LONE.BIN > /dev/null 2>&1 || fail "the big file's move, stopped halfway, left something on the card"
cmp -s "$work/lone.bin" <(mtype -i "$work/z.img" ::INVENTORY/LONE.BIN) || fail "the big file's move, stopped halfway, changed it on the floppy"
for f in "$work"/mv/*; do
    cmp -s "$f" <(mtype -i "$work/z.img" "::INVENTORY/MOVE/$(basename "$f")") || echo "floppy $(basename "$f")"
done | grep -q . && fail "a file on the floppy changed after the stopped move"
mdir -b -i "$work/card4.img@@1M" ::INVENTORY/MOVE | while read -r f; do
    cmp -s "$work/mv/$(basename "$f")" <(mtype -i "$work/card4.img@@1M" "$f") || echo "$f"
done | grep -q . && fail "a file moved onto the card is not whole"
fsck.fat -n "$work/z.img" > /dev/null 2>&1 || fail "fsck.fat finds the floppy broken after the stopped move"
dd if="$work/card4.img" of="$work/c4part.img" bs=512 skip=2048 status=none
fsck.fat -n "$work/c4part.img" > /dev/null 2>&1 || fail "fsck.fat finds the card broken after the stopped move"
echo ok
