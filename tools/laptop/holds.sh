#!/usr/bin/env bash
# How often does the resting sound card whistle?  N times over: the CD's
# second mp3 played a few seconds and stopped, the card left to go quiet
# (it is held still about 5 s after a stop), then 8 s of line-in measured
# at 11,046 Hz.  One line a round: the tone's level and how far it stands
# over its neighbourhood.  The shell's tune is turned off first and on
# again after, or it would drown everything.
#
#   tools/laptop/holds.sh [N]        laptop at the shell, wire running,
#                                    a CD with a folder of mp3s in the drive
set -uo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/../.."
R="nice python3 tools/laptop/rig.py"
n="${1:-5}"
out=logs/holds; mkdir -p "$out"

$R type 'quiet\r' --secs 3 >/dev/null
$R type 'inventory\r' --secs 12 >/dev/null
for k in '\t' '\t' '\r' '\x1b[B'; do $R type "$k" --secs 5 >/dev/null; done
for i in $(seq 1 "$n"); do
    $R type '\r' --secs 9 >/dev/null          # play
    $R type 's' --secs 9 >/dev/null           # stop, and the card goes quiet
    timeout 60 $R listen 8 "$out/hold-$i.wav" >/dev/null 2>&1 || { echo "FAILED: recording $i"; continue; }
    echo "hold $i: $(python3 tools/laptop/sound/tone.py "$out/hold-$i.wav" 11046 | tail -1 | cut -d: -f2-)"
done
$R type '\x1b' --secs 3 >/dev/null
timeout 40 $R shell >/dev/null && $R type 'sound\r' --secs 3 >/dev/null && echo "ok: back at the shell, tune on" || echo "FAILED: no shell"
