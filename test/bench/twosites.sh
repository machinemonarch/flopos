#!/bin/bash
# browzer: a page on one server and its pictures on another cost one
# handshake each, once.  The page's connection is set aside while the
# pictures come, and taken back for the next page (conn.c): the wire says
# "[web] 0 connections for 3 requests" for every load after the first.
# One set aside for longer than a quarter of a minute is asked whether it
# is still there, and is (the 17 s wait); one whose server hung up
# meanwhile (?late, 2 s after its answer) is called again, once, and the
# page and its pictures still come.  The emulator's clock keeps real time
# here (--real), so the waits are what they say.
# Against two copies of the test site (test/bench/site.py): the page from
# one (https on 8163), its pictures from the other (https on 8165).
#   test/bench/twosites.sh [IMAGE]         prints ok or FAILED
set -euo pipefail
cd "$(dirname "$0")/../.."
export TMPDIR="${TMPDIR:-$PWD/build/tmp}"; mkdir -p "$TMPDIR"
work=$(mktemp -d)
site=
trap 'kill $site 2>/dev/null; [ -n "${KEEP:-}" ] && echo "kept $work" || rm -rf "${work:?}"' EXIT   # KEEP=1: the logs stay
img="${1:-dist/flopos.img}"
python3 -I -c "import sys; sys.path.insert(0, 'test/bench'); import testca; testca.image(sys.argv[1], sys.argv[2])" "$img" "$work/x.img"   # trusts the site's https
python3 -I test/bench/site.py 8162 > /dev/null 2>&1 & site=$!
python3 -I test/bench/site.py 8164 > /dev/null 2>&1 & site="$site $!"
T=https://10.0.2.2.nip.io:8163/pics/two/8165
wire="$work/out/serial.log"
mkdir -p "$work/out"; ln -s /dev/null "$work/out/sound.wav"   # the sound is not wanted
count() { grep -a -c "$1" "$wire" || true; }
if python3 test/bench/bench.py --real "$work/x.img" "$work/out" \
    "$T=>\[web\] 2 connections for 3 requests" \
    "$T=>\[web\] 0 connections for 3 requests" \
    "wait:17" \
    "$T=>\[web\] 0 connections for 3 requests" \
    "$T?late=>\[web\] 0 connections for 3 requests" \
    "wait:4" \
    "$T=>\[web\] 1 connection for 3 requests" \
    "$T=>\[web\] 0 connections for 3 requests" > "$work/log" 2>&1 \
    && [ "$(count '^\[picture\] drawn')" = 12 ] && [ "$(count 'the kept connection had closed')" = 0 ] \
    && [ "$(count '^\[tls\] 10\.0\.2\.2\.nip\.io.*handshake')" = 3 ] \
    && [ "$(count '^\[conn\] .*still open, \(1[5-9]\|[2-9][0-9]\|1[01][0-9]\) s idle')" -ge 1 ]; then
    echo ok
else
    cat "$work/log"; echo "--- the wire, last lines:"; tail -n 40 "$wire" 2>/dev/null; echo FAILED
fi
grep -a "^\[web\] [0-9]* connection\|^\[conn\]" "$wire" 2>/dev/null || true
