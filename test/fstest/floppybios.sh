#!/bin/bash
# Started from a hard disk with a floppy in the drive whose controller
# does not answer FLOPOS after its reset (`floppymute`, test builds only),
# as the laptop's did started from its card: the BIOS's way must read it.
#   mute   the inventory's FDD figures are this PC's count of the floppy;
#          then DECREASEMEHERE sees the floppy's FLOPOS (the BIOS asked,
#          FLOPOS's own way given up), and nothing is written to the disk
#   empty  then the floppy taken out: DECREASEMEHERE says the drive is
#          empty (the BIOS asked) and writes nothing
#   wakes  mute only until the BIOS has read it once: FLOPOS's own way is
#          tried again after that read, and reads the rest
# QEMU's floppy and BIOS, not the laptop's.
#   test/fstest/floppybios.sh [IMAGE]   a test build's image; ok or FAILED
set -euo pipefail
cd "$(dirname "$0")/../.."
export TMPDIR="${TMPDIR:-$PWD/build/tmp}"; mkdir -p "$TMPDIR"   # never the system's /tmp
work=$(mktemp -d); trap 'rm -rf "${work:?}"' EXIT
export MTOOLS_SKIP_CHECK=1
fail() { echo "FAILED: $1"; exit 1; }
img="${1:-dist/flopos.img}"
mode='\[hd\] disk 0: 16 sectors a block'
cp "$img" "$work/x.img"
truncate -s 64M "$work/hd.img"
python3 test/bench/bench.py --hd "$work/hd.img" "$work/x.img" "$work/i" "type:decreasemehere\n=>$mode" \
    'key:ret' 'type:f' 'type:y=>\[install\] disk 0' > "$work/i.txt" || fail "install: $(tr '\n' ' ' < "$work/i.txt")"
sum=$(md5sum < "$work/hd.img")
read -r free _ total < <(python3 test/fstest/room.py "$work/x.img")
fig="\\[inventory\\] drives: floppy $free free of $total,"
gone='\[disk\] the floppy controller does not answer FLOPOS \(read, '
for k in mute empty wakes; do
    cp "$work/hd.img" "$work/$k.hd"
    case $k in
        mute)  steps=('type:floppymute\n=>controller is mute' "type:inventory\n=>(?s)$gone.*$fig" 'key:esc'
                      'type:decreasemehere\n' 'key:ret=>\[install\] floppy: FLOPOS') ;;
        empty) steps=('type:floppymute\n' "type:inventory\n=>(?s)$gone.*$fig" 'key:esc' 'mon:eject -f floppy0'
                      'type:decreasemehere\n' 'key:ret=>\[install\] no floppy in the drive: nothing written') ;;
        wakes) steps=('type:floppymute\n' 'type:floppymute\n=>mute until the BIOS reads'
                      "type:inventory\n=>(?s)$gone.*the floppy, read by FLOPOS itself.*$fig" 'key:esc') ;;
    esac
    python3 test/bench/bench.py --boot-hd --hd "$work/$k.hd" "$work/x.img" "$work/$k" "${steps[@]}" > "$work/$k.txt" 2>&1 &
done
wait
for k in mute empty wakes; do
    grep -q FAILED "$work/$k.txt" && fail "$k: $(tr '\n' ' ' < "$work/$k.txt")"
    ! grep -a -q "\[wall\] app fault" "$work/$k/serial.log" || fail "$k: an app crashed"
    [ "$(md5sum < "$work/$k.hd")" = "$sum" ] || fail "$k: the disk was written"
done
[ "$(grep -a -c 'does not answer FLOPOS' "$work/wakes/serial.log")" = 1 ] || fail "wakes: FLOPOS gave the floppy up more than once"
echo ok
