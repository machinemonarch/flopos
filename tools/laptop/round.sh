#!/usr/bin/env bash
# Pieces for a test round on the real laptop, to be sourced by a round
# script.  Needs the wire running (tools/laptop/wire.py) and the laptop at
# FLOPOS's shell; recordings need the laptop's line out in the PC's line in.
#
#   source tools/laptop/round.sh
#   to_shell                     # Esc out of whatever it is in, to the shell
#   push_boot                    # dist/flopos.img over the wire; waits for the boot when it restarts
#   say_after 'cmd\r' PATTERN N  # type a command, print the wire's lines matching PATTERN
#                                  until N of them came (60 s at most)
#   record SECS OUT.wav [--at 'S:keys' ...]   # line-in, keys typed at seconds S
#   play_cd_mp3                  # inventory: the CD, its first folder, the second file, enter
#
# Every step prints ok or FAILED.  Results go in logs/ unless OUT says.
set -uo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/../.."
R="nice python3 tools/laptop/rig.py"

to_shell() {     # Esc out, one level at a time; browzer's "Leave?" answered
    local k
    for k in 1 2 3 4; do
        timeout 25 $R shell >/dev/null 2>&1 && { echo "ok: at the shell"; return 0; }
        $R type '\x1b' --secs 2 >/dev/null
        if $R look 2>/dev/null | grep -aq "Leave browzer?"; then $R type 'y' --secs 3 >/dev/null; fi
    done
    timeout 60 $R shell >/dev/null && echo "ok: at the shell" || { echo "FAILED: no shell"; return 1; }
}

push_boot() {
    local out L
    out=$(timeout 400 nice python3 tools/laptop/push.py 2>&1 | tail -1)
    case "$out" in ok*) ;; *) echo "FAILED: push: $out"; return 1;; esac
    if [ "$out" = ok ]; then                     # the kernel changed: it restarts
        sleep 5; L=$(wc -l < logs/serial.log)
        timeout 200 bash -c "until tail -n +$L logs/serial.log | grep -aqE '\[boot\]   (boot [0-9]+|nothing kept)'; do sleep 3; done" \
            || { echo "FAILED: no boot after the push"; return 1; }
    fi
    timeout 150 $R shell >/dev/null || { echo "FAILED: no shell after the push"; return 1; }
    echo "ok: pushed ($out)"
}

say_after() {   # $1 keys, $2 pattern, $3 how many
    local L; L=$(wc -l < logs/serial.log)
    $R type "$1" --secs 2 >/dev/null
    timeout 60 bash -c "until [ \$(tail -n +$L logs/serial.log | grep -acE '$2') -ge ${3:-1} ]; do sleep 2; done" \
        || echo "FAILED: no '$2' on the wire"
    tail -n +$L logs/serial.log | grep -aE "$2" | head -"${3:-1}" | cut -c1-200
}

record() {      # $1 seconds, $2 wav, then --at 'S:keys' ...
    local secs=$1 out=$2; shift 2
    timeout $((secs + 40)) $R listen "$secs" "$out" "$@" >/dev/null 2>&1 \
        && echo "ok: recorded $out" || echo "FAILED: recording $out"
}

play_cd_mp3() {
    $R type 'inventory\r' --secs 12 >/dev/null
    $R type '\r' --secs 5 >/dev/null
    $R type '\r' --secs 5 >/dev/null
    $R type '\x1b[B' --secs 1 >/dev/null
    $R type '\r' --secs 1 >/dev/null
}
