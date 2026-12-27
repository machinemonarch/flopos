#!/bin/bash
# browzer's Ctrl-S, against this PC's own tools.  Started from the
# floppy, with a FAT32 card made by mkfs.fat beside it, browzer saves from
# the test site (test/bench/site.py, its own copy on port 8160): 3 MB,
# refused on the floppy for room and saved to the card (Tab); a name from
# Content-Disposition, and its UTF-8 form; a redirect; the same name twice
# (2); a ../ and drive-letter name kept in the folder; a .BIN and an .APP
# refused; a page with no ending (.html from its type); a chunked page; a
# new folder (N) saved into; a slow one stopped with esc and one whose
# line drops, nothing left of either; 3 MB chunked onto the floppy, which
# runs out of room halfway (nothing left), and onto the card while a tone
# plays, which plays on; 2.5 MB with no length, till the line closes; one over https from a server whose
# certificate does not name it, refused, and one from one it does.  Every file byte for
# byte, nothing where it must not be, fsck.fat on both disks.
#   test/fstest/save.sh [IMAGE]          (a test image; a copy of it is made
#                                         to trust the site's https) prints ok or FAILED
set -euo pipefail
cd "$(dirname "$0")/../.."
export TMPDIR="${TMPDIR:-$PWD/build/tmp}"; mkdir -p "$TMPDIR"   # never the system's /tmp
work=$(mktemp -d)
site=
trap '[ -n "$site" ] && kill "$site" 2>/dev/null; [ -n "${KEEP:-}" ] && echo "kept $work" || rm -rf "${work:?}"' EXIT   # KEEP=1: the disks and logs stay
export MTOOLS_SKIP_CHECK=1 LC_ALL=C.UTF-8
fail() { echo "FAILED: $1"; exit 1; }
img="${1:-dist/flopos.img}"
same() { cmp -s "$1" <(mtype -i "$2" "$3") || fail "$3 differs"; }
none() { ! mdir -i "$1" "$2" > /dev/null 2>&1 || fail "$2 is there and should not be"; }

python3 -I test/bench/site.py 8160 > /dev/null 2>&1 & site=$!
python3 -I - "$work" <<'EOF'
import importlib.util, os, sys
out = sys.argv[1]
spec = importlib.util.spec_from_file_location("site_", os.path.join("test", "bench", "site.py"))
sys.argv = ["site.py", "8160"]
m = importlib.util.module_from_spec(spec); spec.loader.exec_module(m)
for name, n, seed in (("big", 3 << 20, 1), ("report", 5000, 2), ("utf", 700, 3), ("moved", 1234, 4), ("same", 900, 5), ("secret", 800, 6)):
    open(os.path.join(out, name), "wb").write(m.save_body(n, seed))
open(os.path.join(out, "bigchunk"), "wb").write(m.save_body(3 << 20, 10))
open(os.path.join(out, "nolen"), "wb").write(m.save_body(2621440 + 123, 11))
open(os.path.join(out, "noext"), "wb").write(b"<title>no ending</title><p>A page.</p>")
open(os.path.join(out, "chunked"), "wb").write(("<title>chunked</title>" + "<p>A line of the page.</p>" * 300).encode())
EOF

python3 -I -c "import sys; sys.path.insert(0, 'test/bench'); import testca; testca.image(sys.argv[1], sys.argv[2])" "$img" "$work/x.img"   # trusts the site's https
mdel -i "$work/x.img" ::OWL.APP 2> /dev/null || true   # room for the saves, however full the image is (owl is not used here)
truncate -s 48M "$work/card.img"
printf 'label: dos\nstart=2048, type=c\n' | sfdisk -q "$work/card.img"
mkfs.fat -F 32 -s 1 -n CARD --offset 2048 "$work/card.img" $(( (48 * 2048 - 2048) / 2 )) > /dev/null
card="$work/card.img@@1M"
mmd -i "$card" ::INVENTORY
H=http://10.0.2.2:8160
s='key:ctrl-s=>\[save\] Save to:'
mkdir -p "$work/a"; ln -s /dev/null "$work/a/sound.wav"   # the sound is not wanted: 40 minutes of it fill gigabytes
python3 test/bench/bench.py --keep --hd "$work/card.img" "$work/x.img" "$work/a" \
    "$H/save/link/big.dat=>\[page\] 200" 'key:tab=>\[pick\]' "$s FDD:/" 'key:p=>\[save\] Not saved: There is not room' \
    "$s FDD:/" 'key:tab=>\[save\] Save to: HDD:/' 'key:p=>\[save\] Saved big\.dat to HDD:/' \
    "$H/save/link/report=>\[page\] 200" 'key:tab=>\[pick\]' "$s HDD:/" 'key:tab=>\[save\] Save to: FDD:/' \
    'key:p=>\[save\] Saved Report 2026\.pdf to FDD:/' \
    "$H/save/link/utf=>\[page\] 200" 'key:tab=>\[pick\]' "$s" 'key:p=>\[save\] Saved .r notes\.txt to FDD:/' \
    "$H/save/link/go=>\[page\] 200" 'key:tab=>\[pick\]' "$s" 'key:p=>\[save\] Saved moved here\.txt to FDD:/' \
    "$H/save/link/same.txt=>\[page\] 200" 'key:tab=>\[pick\]' "$s" 'key:ret=>\[save\] Saved same\.txt to FDD:/' \
    "$s" 'key:p=>\[save\] Saved same \(2\)\.txt to FDD:/' \
    "$H/save/link/sneaky=>\[page\] 200" 'key:tab=>\[pick\]' "$s" 'key:p=>\[save\] Saved secret\.txt to FDD:/' \
    "$H/save/link/kernel=>\[page\] 200" 'key:tab=>\[pick\]' "$s" 'key:p=>\[save\] Not saved: FLOPOS never keeps a downloaded \.BIN file' \
    "$H/save/link/tool.app=>\[page\] 200" 'key:tab=>\[pick\]' "$s" 'key:p=>\[save\] Not saved: FLOPOS never keeps a downloaded \.APP file' \
    "$H/save/noext=>\[page\] 200" "$s" 'key:p=>\[save\] Saved noext\.html to FDD:/' \
    "$H/save/chunked=>\[page\] 200" "$s" 'key:n' 'type:Got\n=>\[save\] Save to: FDD:/Got' \
    'key:p=>\[save\] Saved chunked\.html to FDD:/Got' \
    "$s FDD:/Got" 'key:backspace=>\[save\] Save to: FDD:/   enter saves here, down picks one of its 1 folder' 'key:esc=>\[save\] Not saved\.' \
    "$H/save/link/slow.dat=>\[page\] 200" 'key:tab=>\[pick\]' "$s FDD:/" 'key:tab=>\[save\] Save to: HDD:/' \
    'key:p=>\[web\] 10\.0\.2\.2: ms' 'key:esc=>\[save\] Stopped: nothing was kept\.' \
    "$H/save/link/drop.dat=>\[page\] 200" 'key:tab=>\[pick\]' "$s HDD:/" 'key:p=>\[save\] The connection dropped: nothing was kept\.' \
    "$H/save/link/tls-report=>\[page\] 200" 'key:tab=>\[pick\]' "$s HDD:/" \
    'key:p=>\[save\] Not saved: It could not prove' \
    "$H/save/link/nip-report=>\[page\] 200" 'key:tab=>\[pick\]' "$s HDD:/" \
    'key:p=>\[save\] Saved Report 2026\.pdf to HDD:/' \
    "$H/save/link/bigchunk.dat=>\[page\] 200" 'key:tab=>\[pick\]' "$s HDD:/" 'key:tab=>\[save\] Save to: FDD:/' \
    'key:p=>\[save\] Not saved: The disk ran out of room\.' \
    "$H/save/link/nolen.dat=>\[page\] 200" 'key:tab=>\[pick\]' "$s FDD:/" 'key:tab=>\[save\] Save to: HDD:/' \
    'key:p=>\[save\] Saved nolen\.dat to HDD:/' > "$work/a.txt" \
    || fail "$(grep -v '^ok' "$work/a.txt" | tr '\n' ' ')"
# The tone in real time (--real), or the guest's racing clock plays it out
# before the save starts; s stopping it afterwards says it played on.
mkdir -p "$work/b"; ln -s /dev/null "$work/b/sound.wav"
python3 test/bench/bench.py --real --keep --hd "$work/card.img" "$work/x.img" "$work/b" \
    "$H/save/tune.wav=>\[audio\] decoding" "$H/save/link/bigchunk.dat=>\[page\] 200" 'key:tab=>\[pick\]' "$s FDD:/" \
    'key:tab=>\[save\] Save to: HDD:/' 'key:ctrl-s=>\[save\] Saved bigchunk\.dat to HDD:/' \
    'key:s=>\[browzer\] s: the music stopped' > "$work/b.txt" \
    || fail "$(grep -v '^ok' "$work/b.txt" | tr '\n' ' ')"
! grep -q -a "\[wall\] app fault" "$work/a/serial.log" "$work/b/serial.log" || fail "browzer crashed"
f="$work/x.img"
same "$work/report" "$f" "::INVENTORY/Report 2026.pdf"
same "$work/utf" "$f" "::INVENTORY/år notes.txt"
same "$work/moved" "$f" "::INVENTORY/moved here.txt"
same "$work/same" "$f" "::INVENTORY/same.txt"
same "$work/same" "$f" "::INVENTORY/same (2).txt"
same "$work/secret" "$f" "::INVENTORY/secret.txt"
same "$work/noext" "$f" "::INVENTORY/noext.html"
same "$work/chunked" "$f" "::INVENTORY/Got/chunked.html"
for n in big.dat bigchunk.dat KERNEL.BIN tool.app x.txt; do none "$f" "::INVENTORY/$n"; done
cmp -s <(mtype -i "$img" ::KERNEL.BIN) <(mtype -i "$f" ::KERNEL.BIN) || fail "the system's KERNEL.BIN changed"
[ "$(mdir -b -i "$f" ::INVENTORY | wc -l)" = 8 ] || fail "the floppy's INVENTORY holds something else: $(mdir -b -i "$f" ::INVENTORY | tr '\n' ' ')"
same "$work/big" "$card" ::INVENTORY/big.dat
same "$work/report" "$card" "::INVENTORY/Report 2026.pdf"
same "$work/bigchunk" "$card" ::INVENTORY/bigchunk.dat
same "$work/nolen" "$card" ::INVENTORY/nolen.dat
for n in slow.dat drop.dat; do none "$card" "::INVENTORY/$n"; done
[ "$(mdir -b -i "$card" ::INVENTORY | wc -l)" = 4 ] || fail "the card's INVENTORY holds something else: $(mdir -b -i "$card" ::INVENTORY | tr '\n' ' ')"
fsck.fat -n "$f" > /dev/null 2>&1 || fail "fsck.fat finds the floppy broken"
dd if="$work/card.img" of="$work/cpart.img" bs=512 skip=2048 status=none
fsck.fat -n "$work/cpart.img" > /dev/null 2>&1 || fail "fsck.fat finds the card broken"
echo ok
