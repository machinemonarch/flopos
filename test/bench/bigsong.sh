#!/bin/bash
# browzer: a song past 2 MB plays from memory borrowed from the system (the
# script room's, idle while no page runs scripts), and nothing else changed:
# a small song still goes to the music player, a middling one plays in
# browzer, a stream plays, a page's scripts and a playing song are never
# taken from, and what cannot be played is refused at once as before.
# Against the test site's /big/ pages (test/bench/site.py), one machine.
#   test/bench/bigsong.sh [IMAGE] [OUT]     prints ok or FAILED for each step;
#   OUT/shot-N.png are the pages that say why a file was not opened.
set -uo pipefail
cd "$(dirname "$0")/../.."
export TMPDIR="${TMPDIR:-$PWD/build/tmp}"; mkdir -p "$TMPDIR" build/songs
img="${1:-dist/flopos.img}"
out="${2:-build/bigsong}"
B='borrowed [0-9]+ KB, wiped in [0-9]+ ms'
P='\[audio\] decoding took'              # browzer's own sound is playing
nice -n 19 ionice -c3 python3 test/bench/bench.py "$img" "$out" --site build/songs \
    "/big/page=>none of them run" \
    "key:j=>\[shown\] a script ran" \
    "/big/3000.xm=>$B[\s\S]*$P" 'shot:' \
    "/big/page=>Scripts wait while the big song plays[\s\S]*$P" 'shot:' \
    "key:s=>gave it back, wiped in [0-9]+ ms" \
    "key:r=>\[room\] loaded[\s\S]*\[shown\] a script ran" \
    "key:j=>scripts off for" \
    "/big/8000.xm=>application/octet-stream" 'shot:' \
    "/save/big.dat=>application/octet-stream" 'shot:' \
    "/big/nolen/3500.xm=>$B[\s\S]*$B[\s\S]*$P" \
    "/big/6500.xm=>gave it back[\s\S]*borrowed 7168 KB, wiped in [0-9]+ ms[\s\S]*$P" \
    "/big/300.xm=>gave it back[\s\S]*\[player\] loaded" 'shot:' \
    "/big/1000.xm=>$P" 'shot:' \
    "/big/stream.mp3=>\[browzer\] gathering [0-9]+ KB first[\s\S]*\[browzer\] [1-9][0-9]* s played" \
    "key:esc"
echo "--- the wire's lines about it:"
grep -a "borrowed\|gave it back\|\[room\] loaded\|\[player\] loaded\|Scripts wait" "$out/serial.log"
