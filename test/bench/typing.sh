#!/bin/bash
# browzer's boxes on a page: Tab onto one and the letters go into it, q and
# h too; Enter is a new line in a text area and Ctrl+Enter sends it; Enter
# sends a one-line box; after Esc the letter keys are browzer's again (r
# reloads).  Against the test site (test/bench/site.py, its own copy on
# port 8166, and https on 8167: never 8160 or 8150 and the one above
# each, which other tests take).
#   test/bench/typing.sh [IMAGE]          prints ok or FAILED
set -euo pipefail
cd "$(dirname "$0")/../.."
export TMPDIR="${TMPDIR:-$PWD/build/tmp}"; mkdir -p "$TMPDIR"
work=$(mktemp -d)
site=
trap '[ -n "$site" ] && kill "$site" 2>/dev/null; rm -rf "${work:?}"' EXIT
img="${1:-dist/flopos.img}"
python3 -I test/bench/site.py 8166 > /dev/null 2>&1 & site=$!
P=http://10.0.2.2:8166/form/boxes
if python3 test/bench/bench.py "$img" "$work/out" \
    "$P=>\[page\] 200, \d+ links: form boxes" 'key:tab=>\[pick\]' 'type:qh\ncd' \
    'key:ctrl-ret=>links: echo /audit/echo/area\?t=qh%0(D%0)?Acd' \
    "$P=>links: form boxes" 'key:tab' 'key:tab=>\[pick\] 2' 'type:xy\n=>links: echo /audit/echo/line\?q=xy' \
    "$P=>links: form boxes" 'key:tab=>\[pick\]' 'key:esc' 'key:r=>links: form boxes' > "$work/log" 2>&1; then
    echo ok
else
    cat "$work/log"; echo "--- the wire, last lines:"; tail -n 30 "$work/out/serial.log" 2>/dev/null; echo FAILED
fi
