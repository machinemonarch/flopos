#!/bin/bash
# browzer: a page that does not come says why, in technical words and then in
# human ones (httpcode.c).  An answer code with nothing after it gets such a
# page; a site's own error page is left as it is, and the status line explains
# the code; no answer at all is explained by its kind (no such name, nobody
# there, hung up, sent round for ever).  And what browzer is busy with stands
# on the status line in cyan, and goes dim when it is done.  Against the local
# site's /answer/ addresses (site.py), four emulators at once.
#   test/bench/errorpages.sh [IMAGE] [SHOTS]     prints ok or FAILED
# IMAGE has the wire on (make ... WIRE=1).  SHOTS: a folder for a picture of each.
# Needs python3's PIL for the colours.
set -uo pipefail
cd "$(dirname "$0")/../.."
export TMPDIR="${TMPDIR:-$PWD/build/tmp}"; mkdir -p "$TMPDIR"
img="${1:-dist/flopos.img}"
work="${2:-}"; shots=
if [ -n "$work" ]; then mkdir -p "$work"; shots=--shots
else work=$(mktemp -d); fi
python3 -I test/bench/site.py 8150 > /dev/null 2>&1 & site=$!      # one for all four
trap 'kill $site 2>/dev/null; [ -n "$shots" ] || rm -rf "${work:?}"' EXIT
sleep 0.5

go() {  # NAME, then bench.py's options and steps
    local d="$work/$1"; shift; mkdir -p "$d"
    timeout 600 python3 -I test/bench/bench.py "$img" "$d" $shots "$@" > "$d/log" 2>&1 || { cat "$d/log"; return 1; }
}
says='\[page\] explained:'
go codes '/answer/404=>'"$says"' 404 Not Found' \
         '/answer/403/own=>\[page\] 403, 0 links: own words' \
         '/answer/500/bin=>'"$says"' 500 Internal Server Error' \
         '/plain=>\[page\] 200' & a=$!
go odd   '/answer/204=>'"$says"' 204 No Content' \
         '/answer/200=>'"$says"' 200' \
         '/answer/499=>'"$says"' 499' \
         '/answer/999=>'"$says"' 999' \
         '/answer/302=>'"$says"' 302' & b=$!
go none  '/answer/none=>'"$says"' Connection closed' \
         '/answer/half=>'"$says"' Connection closed' \
         '/answer/loop=>'"$says"' Too many redirects' \
         'http://10.0.2.2:9/=>'"$says"' Connection failed' \
         'http://nobody.invalid/=>'"$says"' DNS lookup failed' \
         '/plain=>\[page\] 200' & c=$!
# A page whose styles never come: busy, then stopped by Esc, then a page that is done.
go busy --real '/plain=>\[page\] 200' '/esc/styles=>\[web\] 200' 'shot:' 'key:esc=>\[page\] 200' '/plain=>\[page\] 200' 'wait:2' 'shot:' & d=$!
bad=0
for p in $a $b $c $d; do wait $p || bad=1; done
grep -aq '\[page\] explained: 403' "$work/codes/serial.log" && { echo "a site's own error page was replaced"; bad=1; }
python3 -I - "$work/busy/shot-2.png" "$work/busy/shot-6.png" <<'E' || bad=1
import sys
from PIL import Image
def cyan(path):                        # letters in PAL_CYAN (mood.c) on the status line, clear of the frame's sides
    p = Image.open(path).convert("RGB"); w, h = p.size
    return sum(1 for q in p.crop((12, h * 94 // 100, w - 16, h * 96 // 100)).getdata() if q[0] < 40 and q[1] > 235 and q[2] > 235)
busy, done = (cyan(f) for f in sys.argv[1:])
if busy < 100 or done > busy // 10: sys.exit("the status line's cyan: %d dots while busy, %d when done" % (busy, done))
E
[ $bad = 0 ] && echo ok || { echo FAILED; exit 1; }
