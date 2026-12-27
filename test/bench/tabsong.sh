#!/bin/bash
# browzer: a song opened from a page goes on playing when another tab is
# opened and the first one comes back: the tab's page (the words about the
# song) is drawn again from what was kept, and nothing is fetched again.
# Three songs: one for the music player (300 KB), one browzer plays itself
# (1000 KB), one past 2 MB (borrowed memory).  One machine each, at once.
#   test/bench/tabsong.sh [IMAGE] [OUT]     prints ok or FAILED for each song
set -uo pipefail
cd "$(dirname "$0")/../.."
export TMPDIR="${TMPDIR:-$PWD/build/tmp}"; mkdir -p "$TMPDIR" build/songs
img="${1:-dist/flopos.img}"
out="${2:-build/tabsong}"
for kb in 300 1000 3000; do
    nice -n 19 ionice -c3 python3 test/bench/bench.py "$img" "$out-$kb" --site build/songs \
        "/big/$kb.xm=>\[page\]|\[player\] loaded|\[audio\] decoding took" \
        "wait:4" "key:shift-t" "key:n" "wait:2" "key:shift-t" "key:left" \
        "key:ret=>tab: " "wait:6" "key:esc" > "$out-$kb.log" 2>&1 &
done
wait
for kb in 300 1000 3000; do
    log="$out-$kb/serial.log"
    back=$(grep -a -n "tab: " "$log" | tail -n 1)
    line=${back%%:*}
    if ! echo "$back" | grep -q "drawn again from what was kept"; then echo "FAILED  $kb KB: ${back#*:}"; continue; fi
    # after coming back: no page fetched, no song loaded or borrowed again
    if tail -n +"$line" "$log" | grep -a -q "\[page\] [0-9]\|\[player\] loaded\|borrowed [0-9]* KB\|\[web\] "; then
        echo "FAILED  $kb KB: something was fetched or loaded again"; continue
    fi
    echo "ok      $kb KB"
done
