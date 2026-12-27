#!/bin/bash
# browzer: one connection a site.  A page of pictures over https comes
# down ONE connection, the page and every picture (the wire says "[web] 1
# connection for 6 requests", and one handshake); the same page from a
# server that hangs up after each answer (?shut), and from one that says
# it will not and does (?drop: each picture is asked down the kept
# connection, finds it closed, and is asked again down a new one), still
# shows every picture.  A picture that says it is too big is not waited
# for; a style sheet longer than is kept is read to its end, and the short
# one after it and the picture come down the same connection.  Then what else uses the connection or steps round it: a form sent
# and its answer, a script fetched and run, a file saved with Ctrl+S.
# The connections after the first go on from the server's tickets (the
# wire says "resumed"), but a picture asked for without cookies, from
# another site's page, never goes on from a ticket of one with them.
# Against the test site (test/bench/site.py, its own copy on
# port 8184, and https on 8185).
#   test/bench/keepalive.sh [IMAGE]        prints ok or FAILED
set -euo pipefail
cd "$(dirname "$0")/../.."
export TMPDIR="${TMPDIR:-$PWD/build/tmp}"; mkdir -p "$TMPDIR"
work=$(mktemp -d)
site=
trap '[ -n "$site" ] && kill "$site" 2>/dev/null; [ -n "${KEEP:-}" ] && echo "kept $work" || rm -rf "${work:?}"' EXIT   # KEEP=1: the logs stay
img="${1:-dist/flopos.img}"
python3 -I -c "import sys; sys.path.insert(0, 'test/bench'); import testca; testca.image(sys.argv[1], sys.argv[2])" "$img" "$work/x.img"   # trusts the site's https
MTOOLS_SKIP_CHECK=1 mdel -i "$work/x.img" ::OWL.APP 2> /dev/null || true   # room for the save, however full the image is
python3 -I test/bench/site.py 8184 > /dev/null 2>&1 & site=$!
S=https://10.0.2.2.nip.io:8185 H=http://10.0.2.2:8184
wire="$work/out/serial.log"
mkdir -p "$work/out"; ln -s /dev/null "$work/out/sound.wav"   # the sound is not wanted: minutes of silence fill the disk
count() { grep -a -c "$1" "$wire" || true; }
if python3 test/bench/bench.py "$work/x.img" "$work/out" \
    "$S/pics/page=>\[web\] 1 connection for 6 requests" \
    "$S/pics/page?shut=>\[web\] 5 connections for 6 requests" \
    "$S/pics/page?drop=>\[web\] 6 connections for 11 requests" \
    "$H/pics/hugepage=>\[shown\].*too big a picture" \
    "$H/pics/bigsheet=>\[web\] 1 connection for 4 requests" \
    "$H/js/postform=>links: post form" 'key:tab=>\[pick\]' 'key:ret=>links: posted' \
    "$H/js/basic=>none of them run" 'key:j=>ran app\.js(.|\n)*not fetched, another site(.|\n)*\[shown\] \* item three' \
    "$H/pics/other=>\[tls\] 10\.0\.2\.2\.nip\.io: (?![^\n]*resumed)[^\n]*handshake(.|\n)*\[picture\] drawn" \
    "$H/save/link/report=>\[page\] 200" 'key:tab=>\[pick\]' 'key:ctrl-s=>\[save\] Save to: FDD:/' \
    'key:p=>\[save\] Saved Report 2026\.pdf to FDD:/' > "$work/log" 2>&1 \
    && [ "$(count '^\[picture\] drawn')" = 17 ] && [ "$(count 'the kept connection had closed')" = 5 ] \
    && [ "$(count '^\[tls\] 10\.0\.2\.2\.nip\.io.*handshake')" = 13 ] \
    && [ "$(count '^\[tls\] 10\.0\.2\.2\.nip\.io.*resumed')" = 11 ]; then   # 1, 5, 6, 1: the ?shut page itself comes down the connection still open; all but the first and the last resumed
    echo ok
else
    cat "$work/log"; echo "--- the wire, last lines:"; tail -n 40 "$wire" 2>/dev/null; echo FAILED
fi
grep -a "^\[web\] [0-9]* connection" "$wire" 2>/dev/null || true
