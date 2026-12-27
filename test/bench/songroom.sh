#!/bin/bash
# The music player's big song and a page's scripts: a tracker song of up to
# about 1 MB has a megabyte of its own, so the scripts start while it plays
# and it starts while they run; a bigger song borrows the script room's
# memory, as before, and stops when a page wants it.  Songs on a made CD,
# started in the inventory; the page is the test site's /big/page.
#   test/bench/songroom.sh [IMAGE] [OUT]     three machines at once; ok or FAILED each
set -uo pipefail
cd "$(dirname "$0")/../.."
export TMPDIR="${TMPDIR:-$PWD/build/tmp}"; mkdir -p "$TMPDIR" build/songs
img="${1:-dist/flopos.img}"
out="${2:-build/songroom}"
mkdir -p "$out/disc/SONGS"
python3 - "$out/disc/SONGS" <<'EOF' || { echo "FAILED  the songs were not made"; exit 1; }
import importlib.util, os, sys
out, sys.argv = sys.argv[1], sys.argv[:1]     # site.py reads its port there
spec = importlib.util.spec_from_file_location("benchsite", os.path.join("test", "bench", "site.py"))
m = importlib.util.module_from_spec(spec); spec.loader.exec_module(m)
for name, kb in (("A300.XM", 300), ("B900.XM", 900), ("C1500.XM", 1500)):
    p = os.path.join(out, name)
    if not os.path.exists(p): open(p, "wb").write(m.made_song(kb))
EOF
genisoimage -quiet -o "$out/cd.iso" -V SONGS "$out/disc" || { echo "FAILED  the disc was not made"; exit 1; }
page="type:browzer http://10.0.2.2:8150/big/page\\n=>none of them run"
on='\[room\] loaded[\s\S]*\[shown\] a script ran'
plays='\[player\] processor: player [1-9]'
own='a big song, 9[0-9][0-9] KB: in its own megabyte'
# one test site for the three (the first bench.py to end would take its own away under the others)
site=""; pids=""
if python3 -c 'import socket,sys; sys.exit(socket.socket().connect_ex(("127.0.0.1", 8150)) == 0)'; then
    python3 -I test/bench/site.py 8150 build/songs > /dev/null 2>&1 & site=$!
    sleep 1
fi
run() { nice -n 19 ionice -c3 python3 test/bench/bench.py "$img" "$out/$1" --site build/songs --cd "$out/cd.iso" "${@:2}" > "$out/$1.log" 2>&1; }

# 1: the 900 KB song plays; the scripts start; it plays on.
run first 'type:inventory CD:/SONGS/B900.XM\n=>\[inventory\]' "key:ret=>$own" "wait:3" \
    'key:esc=>here> ' "$page" "key:j=>$on[\s\S]*$plays" "key:esc" & pids="$pids $!"
# 2: the scripts run; the next song on the disc (the HUD's Ctrl-Right) is the 900 KB one; it plays.
run second 'type:inventory CD:/SONGS/A300.XM\n=>\[inventory\]' 'key:ret=>handed to the player' "wait:3" \
    'key:esc=>here> ' "$page" "key:j=>$on" "key:ctrl-shift-f10" "wait:1" \
    "key:ctrl-right=>$own[\s\S]*$plays" "key:ctrl-shift-f10" "wait:2" "key:esc" & pids="$pids $!"
# 3: the 1,500 KB song borrows the room's memory, and stops when a page's scripts start (as before).
run third 'type:inventory CD:/SONGS/C1500.XM\n=>\[inventory\]' "key:ret=>a big song, 1[0-9][0-9][0-9] KB: in the script room" "wait:3" \
    'key:esc=>here> ' "$page" "key:j=>a page's scripts take the big song's memory[\s\S]*$on" "wait:3" "key:esc" & pids="$pids $!"
wait $pids
[ -n "$site" ] && kill "$site" 2>/dev/null
bad() { grep -a -c "scripts take the big song\|no memory for it\|\[player\] stopped\|\[player\] fault\|\[room\] stopped\|\[room\] fault" "$out/$1/serial.log"; }
for t in first second; do
    if grep -q "FAILED\|failed" "$out/$t.log" || ! grep -q "^ok" "$out/$t.log"; then echo "FAILED  $t: $(grep -m1 FAILED "$out/$t.log")"
    elif [ "$(bad $t)" != 0 ]; then echo "FAILED  $t: $(grep -a -m1 "scripts take\|no memory\|stopped\|fault" "$out/$t/serial.log")"
    else echo "ok      $t: the song and the scripts, both"; fi
done
if grep -q "FAILED\|failed" "$out/third.log" || ! grep -q "^ok" "$out/third.log"; then echo "FAILED  third: $(grep -m1 FAILED "$out/third.log")"
else echo "ok      third: a bigger song stops for the scripts, as before"; fi
