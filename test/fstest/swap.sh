#!/bin/bash
# A floppy swapped while FLOPOS runs (QEMU's monitor), then `reboot` or
# `bye`: nothing at all may be written to any floppy but the one FLOPOS
# started from; the goodbye asks for that one back (Enter) or leaves
# unsaved (Esc).  Each case its own QEMU:
#   none            no swap: the journal on the first floppy, as always
#   flopos          to another FLOPOS floppy (its own number, its two
#                   files elsewhere); Esc: it stays as it was
#   same            the same number (floppies written before numbers were
#                   given) but other settings: Esc, it stays as it was
#   back            to another, then the first one back and Enter: the
#                   journal on the first, the other untouched
#   plain           to a plain FAT12 floppy; plain-bye the same with `bye`
#   flopos-noline, plain-noline   the change line ignored (`floppyline`,
#                   test builds only; NOLINE=0 skips them): the check by
#                   the disk's own sectors
#   test/fstest/swap.sh [IMAGE]      a test build's image; ok or FAILED per case
set -euo pipefail
cd "$(dirname "$0")/../.."
export TMPDIR="${TMPDIR:-$PWD/build/tmp}"; mkdir -p "$TMPDIR"   # never the system's /tmp
img="$(realpath "${1:-dist/flopos.img}")"
work=$(mktemp -d); trap 'rm -rf "${work:?}"' EXIT
word=zorblax

# The FLOPOS one: its journal and settings moved to the end, a file of its
# own where they were (as writefloppy's carrying over can leave them).
cp "$img" "$work/flopos.img"
mdel -i "$work/flopos.img" ::BOOKMARK.TXT ::SITES.TXT ::OWL.TXT ::OWL.APP   # the last files: room at the end of a full test build
mcopy -n -i "$work/flopos.img" ::JOURNAL.TXT ::STATE.BIN "$work/"
mdel -i "$work/flopos.img" ::JOURNAL.TXT ::STATE.BIN
holes=$(python3 - "$work/flopos.img" <<'EOF'
import sys                               # free clusters below the last used one: the filler takes them all
b = open(sys.argv[1], "rb").read()
fat, n = b[512:512 + 9 * 512], (2880 - 33) + 2
used = [c for c in range(2, n) if (fat[c * 3 // 2] | fat[c * 3 // 2 + 1] << 8) >> (4 * (c & 1)) & 0xFFF]
u = set(used)
print(sum(1 for c in range(2, max(used)) if c not in u))
EOF
)
head -c $(( holes * 512 )) /dev/urandom > "$work/FILLER.BIN"
mcopy -i "$work/flopos.img" "$work/FILLER.BIN" "$work/JOURNAL.TXT" "$work/STATE.BIN" ::
[ "$(mshowfat -i "$work/flopos.img" ::JOURNAL.TXT | grep -o '<' | wc -l)" = 1 ] || { echo "FAILED  setup: the journal is in pieces"; exit 1; }
serial() { printf "$2" | dd of="$1" bs=1 seek=39 count=4 conv=notrunc status=none; }   # IMG BYTES
cp "$work/flopos.img" "$work/same.img"
serial "$work/flopos.img" '\x11\x22\x33\x44'                       # another floppy: another number
python3 - "$work/same.img" <<'PY'
import sys, subprocess                   # its settings: seven boots, so not this session's
f = sys.argv[1]
st = bytearray(subprocess.run(["mtype", "-i", f, "::STATE.BIN"], capture_output=True, check=True).stdout)
st[0:8] = b"FLOPST\0\0"; st[8:12] = (1).to_bytes(4, "little"); st[20:24] = (7).to_bytes(4, "little")
open(f + ".st", "wb").write(st)
subprocess.run(["mcopy", "-o", "-i", f, f + ".st", "::STATE.BIN"], check=True)
PY
# The plain one: somebody else's file, filling most of it.
mformat -i "$work/plain.img" -C -f 1440 -v OTHER ::
head -c 1200000 /dev/urandom > "$work/DATA.BIN"
mcopy -i "$work/plain.img" "$work/DATA.BIN" ::

# Every sector of BEFORE and AFTER that differs, outside the named files.
changed_outside() {                      # BEFORE AFTER NAME...
    python3 - "$@" <<'EOF'
import sys
before, after, names = open(sys.argv[1], "rb").read(), open(sys.argv[2], "rb").read(), sys.argv[3:]
b = after
spc, res, nfat, rootn, spf = b[13], b[14] | b[15] << 8, b[16], b[17] | b[18] << 8, b[22] | b[23] << 8
root, data = res + nfat * spf, res + nfat * spf + (rootn * 32 + 511) // 512
fat = b[res * 512:(res + spf) * 512]
def nxt(c):
    v = fat[c * 3 // 2] | fat[c * 3 // 2 + 1] << 8
    return v >> 4 if c & 1 else v & 0xFFF
allowed = set()
for i in range(rootn):
    e = b[root * 512 + i * 32:root * 512 + i * 32 + 32]
    n = (e[0:8].decode("latin-1").strip() + "." + e[8:11].decode("latin-1").strip())
    if e[0] in (0, 0xE5) or n not in names: continue
    c = e[26] | e[27] << 8
    while 2 <= c < 0xFF0:
        allowed.update(range(data + (c - 2) * spc, data + (c - 1) * spc)); c = nxt(c)
bad = [s for s in range(len(after) // 512) if s not in allowed and before[s * 512:s * 512 + 512] != after[s * 512:s * 512 + 512]]
print(" ".join(map(str, bad[:12])) + (" ..." if len(bad) > 12 else ""))
EOF
}

run_case() {                             # NAME SWAP_TO(none|flopos|same|plain) NOLINE(0|1) LEAVE(reboot|bye) BACK(0|1)
    local name=$1 to=$2 noline=$3 leave=$4 back=${5:-0} d="$work/$1" why="" left
    local -a steps=()
    mkdir -p "$d"
    cp "$img" "$d/a.img"
    [ "$to" = none ] || cp "$work/$to.img" "$d/b.img"
    [ "$noline" = 0 ] || steps+=('type:floppyline\n=>change line is ignored')
    steps+=("type:$word\\n=>here> " 'wait:3')                 # the journal has a line not yet written down
    [ "$to" = none ] || steps+=("mon:change floppy0 $(realpath --relative-to=. "$d/b.img") raw" 'wait:3')
    if [ "$to" = none ]; then steps+=("type:$leave\\n=>your answer:")
    elif [ "$back" = 1 ]; then steps+=("type:$leave\\n=>leave unsaved" "mon:change floppy0 $(realpath --relative-to=. "$d/a.img") raw" 'wait:3' 'key:ret=>your answer:')
    else steps+=("type:$leave\\n=>leave unsaved" 'key:esc' 'wait:4'); fi
    nice -n 19 ionice -c3 python3 test/bench/bench.py --keep "$d/a.img" "$d/out" "${steps[@]}" > "$d/bench.txt" 2>&1 || true
    grep -q FAILED "$d/bench.txt" && why="a step failed: $(grep -m1 FAILED "$d/bench.txt")"
    [ "$to" = none ] || cmp -s "$work/$to.img" "$d/b.img" || why="$why; the other floppy was written: $(changed_outside "$work/$to.img" "$d/b.img" | head -c 80)"
    if [ "$to" = none ] || [ "$back" = 1 ]; then
        mtype -i "$d/a.img" ::JOURNAL.TXT | grep -q "$word" || why="$why; the first floppy's journal does not hold the session"
        left=$(changed_outside "$img" "$d/a.img" JOURNAL.TXT STATE.BIN)
        [ -z "$left" ] || why="$why; sectors changed outside the journal and settings: $left"
    else
        cmp -s "$img" "$d/a.img" || why="$why; the first floppy was written while it was out"
    fi
    if [ -z "$why" ]; then echo "ok      $name"; else echo "FAILED  $name: ${why#; }"; fi
}

run_case none none 0 reboot &
run_case flopos flopos 0 reboot &
run_case same same 0 reboot &
run_case back flopos 0 reboot 1 &
run_case plain plain 0 reboot &
run_case plain-bye plain 0 bye &
if [ "${NOLINE:-1}" = 1 ]; then
run_case flopos-noline flopos 1 reboot &
run_case plain-noline plain 1 reboot &
fi
wait
