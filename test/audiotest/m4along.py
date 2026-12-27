#!/usr/bin/env python3
"""A three-hour M4A off a card, in QEMU: it plays at its start, after a
jump past two hours, and to its end, the HUD's bar showing the time right.

    test/audiotest/m4along.py [IMAGE]     (a test build: build/x/dist/flopos.img)

Made here with GStreamer: three hours of noise, AAC at 22.05 kHz mono and
16 kbps, its index first (about 1 MB: twice what the player holds at
once).  It goes on a FAT32 card (as mkfs.fat makes one), is played from
the inventory with the HUD open (a test build says the bar's time on the
wire: "[bar] 0:12 / 180:00"), and Ctrl-Shift-Right is pressed until the
bar is past two hours; stopped and played again there, it must go on
from where it stopped; then to its last minute, and it must play out and
stop.  The time must go on a second at a time at the start
and after each jump, the total stay 180:00, and nothing break.  The card
and the song are deleted after.  Prints ok or FAILED.
"""
import os, re, shutil, subprocess, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import postest

ROOT, NICE = postest.ROOT, postest.NICE
NOISE = ("audiotestsrc wave=pink-noise volume=0.4 samplesperbuffer=22050 num-buffers=10800 ! audio/x-raw,rate=22050,channels=1 "
         "! avenc_aac bitrate=16000 aac-pns=false ! aacparse ! qtmux faststart=true ! filesink location=\"%s\"")

def main():
    img = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, "build", "x", "dist", "flopos.img"))
    out = os.path.join(ROOT, "build", "audiotest", "m4along")
    shutil.rmtree(out, ignore_errors=True); os.makedirs(out)
    song, card = os.path.join(out, "long.m4a"), os.path.join(out, "card.img")
    try:
        if postest.gst(NOISE % song).returncode: print("FAILED: GStreamer made no song"); return 1
        subprocess.run(["truncate", "-s", "48M", card], check=True)
        subprocess.run(["sfdisk", "-q", card], input=b"label: dos\nstart=2048, type=c\n", check=True)
        subprocess.run(["mkfs.fat", "-F", "32", "-s", "1", "-n", "CARD", "--offset", "2048", card, str((48 * 2048 - 2048) // 2)],
                       check=True, stdout=subprocess.DEVNULL)
        env = dict(os.environ, MTOOLS_SKIP_CHECK="1")
        subprocess.run(["mmd", "-i", card + "@@1M", "::INVENTORY"], check=True, env=env)
        subprocess.run(["mcopy", "-i", card + "@@1M", song, "::INVENTORY/Long noise.m4a"], check=True, env=env)
        steps = [r"type:inventory\n=>\[inventory\] /", r"key:tab=>\[inventory\] disk: / 1 things[\s\S]*inside Long noise\.m4a",
                 r"key:ret=>\[player\] kind AAC", r"key:ctrl-shift-f10=>\[bar\] 0:\d\d / 180:00", "wait:5",
                 r"repeat:ctrl-shift-right=>\[bar\] 1[2-7]\d:\d\d / 180:00", "wait:5",
                 r"key:ctrl-s=>\[bar\] stopped", r"key:ctrl-spc=>\[bar\] 1[2-7]\d:\d\d / 180:00", "wait:5",
                 r"repeat:ctrl-shift-right=>\[bar\] 179:[0-4]\d / 180:00", "wait:90"]   # it plays out: the bar goes
        r = subprocess.run(NICE + [sys.executable, os.path.join(ROOT, "test/bench/bench.py"), "--hd", card, img, "b"] + steps,
                           cwd=out, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        log = open(os.path.join(out, "b", "serial.log"), "rb").read().decode("latin-1")
        why = [l for l in r.stdout.splitlines() if l.startswith("FAILED")]
        if re.search(r"\[player\] (fault|unread)|\[wall\] app fault|\[player\] stopped:", log): why.append("the player broke or stopped")
        bars = re.findall(r"\[bar\] (\d+):(\d\d) / (\d+):(\d\d)", log)
        pos = [int(m) * 60 + int(s) for m, s, _, _ in bars]
        if any((int(a), int(b)) != (180, 0) for _, _, a, b in bars): why.append("a total other than 180:00")
        runs, run = [], [pos[0]] if pos else []          # the stretches between jumps, each a second at a time
        for a, b in zip(pos, pos[1:]):
            if b - a == 1: run.append(b)
            elif b != a: runs.append(run); run = [b]
        runs.append(run)
        played = [r for r in runs if len(r) >= 3]
        if not played or played[0][0] > 60: why.append("no play at the start: %s" % pos[:8])
        if not any(r[0] >= 7200 for r in played): why.append("no play past two hours")
        if not played or played[-1][-1] != 10799: why.append("no play to the end")
        elif "[player] processor" in log[log.rindex("[bar] "):]: why.append("it played on past the end")
        print("ok" if not why else "FAILED: " + "; ".join(why))
        if played: print("   played from %s" % ", ".join("%d:%02d (%d s)" % (r[0] // 60, r[0] % 60, len(r)) for r in played))
        return 1 if why else 0
    finally:
        for f in (song, card):
            if os.path.exists(f): os.remove(f)

if __name__ == "__main__":
    sys.exit(main())
