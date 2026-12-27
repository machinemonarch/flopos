#!/bin/bash
# browzer: the page moves while a picture is still coming.  A long page
# with one picture that takes 12 seconds to arrive (site.py:
# /pics/slowpage): Page Down and Page Up pressed meanwhile move the page at
# once (the wire says so each time), and the picture is drawn after, as if
# nothing had been pressed.
# Against the test site (test/bench/site.py, its own copy on port 8158).
#   test/bench/picscroll.sh [IMAGE] [PORT]  prints ok or FAILED
set -euo pipefail
cd "$(dirname "$0")/../.."
export TMPDIR="${TMPDIR:-$PWD/build/tmp}"; mkdir -p "$TMPDIR"
work=$(mktemp -d)
site=
trap '[ -n "$site" ] && kill "$site" 2>/dev/null; [ -n "${KEEP:-}" ] && echo "kept $work" || rm -rf "${work:?}"' EXIT   # KEEP=1: the logs stay
img="${1:-dist/flopos.img}"
port="${2:-8158}"
python3 -I test/bench/site.py "$port" > /dev/null 2>&1 & site=$!
H=http://10.0.2.2:$port
mkdir -p "$work/out"; ln -s /dev/null "$work/out/sound.wav"   # the sound is not wanted
# the last step's picture must be drawn after that step began: the keys before it were pressed while it came
# --real: the guest waits as long as a real clock, or it would give the slow picture up between two of its pieces
if python3 test/bench/bench.py --real "$img" "$work/out" \
    "$H/pics/slowpage=>\[page\] 200" 'key:pgdn=>\[browzer\] moved while a picture came' \
    'key:pgup=>\[browzer\] moved while a picture came[\s\S]*\[picture\] drawn' > "$work/log" 2>&1; then
    echo ok
else
    cat "$work/log"; echo "--- the wire, last lines:"; tail -n 20 "$work/out/serial.log" 2>/dev/null; echo FAILED
fi
