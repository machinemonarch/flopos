#!/usr/bin/env python3
"""Where in the track it is, as the HUD's music bar shows it, for every
kind the player plays, in QEMU.

    test/audiotest/postest.py [--songs DIR] [CASE ...]     (no CASE: all)

Files are made here with GStreamer from three minutes of music-like sound
(chords and a beat): mp3 CBR with no count of its frames (its length a
guess: "~"), mp3 VBR with a Xing header, Ogg Vorbis and Opus (one long,
its end read apart for the length, one short, read whole), FLAC, WAV,
M4A (its index first; at the end; and ten minutes long) and AAC (ADTS: a guess); and tracker songs: tracklen.py's XM, whose
loop goes back to 7.7 s, and with --songs (fetch.py's), a real IT.
Each is put alone on a CD, played from the inventory, and the HUD
opened; a test build (build/x/dist/flopos.img, made with
EXTRA_CFLAGS="-DFLOPOS_TEST -DFLOPOS_AB") says the bar's time on the
wire ("[bar] 0:12 / 1:10").  Each must show a sane total (within a
second of GStreamer's or libopenmpt's own; a guess, with its "~", within
5%), the time going on a second at a time, and Ctrl-Shift-Right and
-Left jumping it ten seconds on and back.  One screenshot each, of the
HUD with the bar, in build/audiotest/postest/CASE/.  Prints ok or
FAILED, one line a case.
"""
import os, re, shutil, struct, subprocess, sys, time
import numpy as np

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
OUT = os.path.join(ROOT, "build", "audiotest", "postest")
IMG = os.environ.get("POSTEST_IMAGE") or os.path.join(ROOT, "build", "x", "dist", "flopos.img")
NICE = ["nice", "-n", "19", "ionice", "-c3"]
LOOPS = {}                               # a song's loop: where it goes back to (s)
SECS = 180                               # long enough for the steps on a crowded PC

# name: (file, GStreamer's encoder after the 44.1 kHz stereo source, a guess)
CASES = {
    "mp3-cbr":   ("a.mp3", "lamemp3enc target=bitrate bitrate=128 cbr=true", True),
    "mp3-xing":  ("b.mp3", "lamemp3enc target=quality quality=4 ! xingmux", False),
    "vorbis":    ("c.ogg", "vorbisenc quality=0.4 ! oggmux", False),
    "opus":      ("d.opus", "audioresample ! audio/x-raw,rate=48000 ! opusenc bitrate=128000 ! oggmux", False),
    "opus-short": ("e.opus", "audioresample ! audio/x-raw,rate=48000 ! opusenc bitrate=32000 ! oggmux", False),
    "flac":      ("f.flac", "flacenc", False),
    "wav":       ("g.wav", "audioresample ! audio/x-raw,channels=1,rate=22050 ! wavenc", False),
    "m4a":       ("h.m4a", "avenc_aac bitrate=96000 ! aacparse ! qtmux faststart=true", False),
    "m4a-end":   ("l.m4a", "avenc_aac bitrate=96000 ! aacparse ! qtmux", False),
    "m4a-long":  ("m.m4a", "avenc_aac bitrate=64000 ! aacparse ! qtmux", False),
    "aac":       ("i.aac", "avenc_aac bitrate=96000 ! aacparse ! audio/mpeg,stream-format=adts", True),
    "xm":        ("j.xm", None, False),
    "it":        ("k.it", None, False),
}

GST = """import gi, sys; gi.require_version('Gst','1.0'); from gi.repository import Gst; Gst.init(None)
p = Gst.parse_launch(sys.argv[1]); p.set_state(Gst.State.PLAYING)
m = p.get_bus().timed_pop_filtered(300 * Gst.SECOND, Gst.MessageType.EOS | Gst.MessageType.ERROR)
p.set_state(Gst.State.NULL)
sys.exit(0 if m and m.type == Gst.MessageType.EOS else 1)
"""

def source(path, secs):
    """Chords that change every two seconds, a beat, the sides apart: 16-bit stereo WAV."""
    r = 44100; t = np.arange(r * secs) / r
    notes = [220, 261.6, 329.6, 392, 293.7, 349.2]
    x = np.zeros((len(t), 2))
    for k in range(secs // 2 + 1):
        s = slice(k * 2 * r, (k + 1) * 2 * r)
        f = notes[k % len(notes)]
        x[s, 0] += 0.2 * np.sin(2 * np.pi * f * t[s]) + 0.1 * np.sin(2 * np.pi * f * 1.5 * t[s])
        x[s, 1] += 0.2 * np.sin(2 * np.pi * f * 1.25 * t[s]) + 0.1 * np.sin(2 * np.pi * f * 2 * t[s])
    beat = np.exp(-((t % 0.5) * 30)) * np.random.default_rng(7).uniform(-0.3, 0.3, len(t))
    x += beat[:, None]
    pcm = (np.clip(x, -1, 1) * 30000).astype("<i2").tobytes()
    h = b"RIFF" + struct.pack("<I", 36 + len(pcm)) + b"WAVEfmt " + struct.pack("<IHHIIHH", 16, 1, 2, r, r * 4, 4, 16)
    open(path, "wb").write(h + b"data" + struct.pack("<I", len(pcm)) + pcm)

def gst(*args):
    return subprocess.run(NICE + [sys.executable, "-c", GST] + list(args), capture_output=True, text=True)

def make(name, songs):
    """The case's file, and how long it truly is (s)."""
    fn, enc, _ = CASES[name]
    d = os.path.join(OUT, name); iso = os.path.join(d, "iso")
    shutil.rmtree(d, ignore_errors=True); os.makedirs(iso)
    path = os.path.join(iso, fn)
    if name == "xm":
        sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
        import tracklen
        open(path, "wb").write(tracklen.made()["restart.xm"])
    elif name == "it":
        src = os.path.join(songs or "", "33994.it")
        if not songs or not os.path.exists(src): return None, None
        shutil.copy(src, path)
    else:
        secs = {"opus-short": 60, "m4a-long": 600}.get(name, SECS)
        wav = os.path.join(OUT, "source%d.wav" % secs)
        if not os.path.exists(wav): source(wav, secs)
        if gst("filesrc location=\"%s\" ! wavparse ! audioconvert ! %s ! filesink location=\"%s\"" % (wav, enc, path)).returncode:
            return None, None
    if fn.endswith((".xm", ".it")):
        sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
        import tracklen
        true, loop = tracklen.openmpt(path)
        LOOPS[name] = loop or 0.0
    else:
        out = os.path.join(d, "decoded.wav")       # GStreamer's own decoding, counted
        gst("filesrc location=\"%s\" ! decodebin ! audioconvert ! audio/x-raw,format=S16LE,channels=1 ! wavenc ! filesink location=\"%s\"" % (path, out))
        b = open(out, "rb").read() if os.path.exists(out) else b""
        true = (len(b) - 44) / 2 / struct.unpack("<I", b[24:28])[0] if len(b) > 44 else 0
    subprocess.run(["genisoimage", "-quiet", "-J", "-r", "-o", os.path.join(d, "cd.iso"), iso], check=True)
    return path, true

def run(name):
    d = os.path.join(OUT, name)
    steps = [r"type:inventory\n=>\[inventory\] /", r"key:tab=>\[inventory\] CD: \d+ things",
             "key:end", r"key:ret=>\[player\] (kind|play )", r"key:ctrl-shift-f10=>\[bar\] \d+:\d\d / ~?\d+:\d\d",
             "wait:2", r"key:ctrl-shift-right=>\[player\] jump", "wait:3", r"key:ctrl-shift-left=>\[player\] jump", "wait:2", "shot:"]
    return subprocess.Popen(NICE + [sys.executable, os.path.join(ROOT, "test/bench/bench.py"), "--slow", "--cd", os.path.join(d, "cd.iso"),
                                    IMG, "b"] + steps, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
                            cwd=d)              # "b" relative: QEMU's screendump splits a path on its spaces

def secs(m): return int(m[0]) * 60 + int(m[1])

def judge(name, true, said):
    """From the [bar] lines: the total, the time going on, the jumps."""
    log = open(os.path.join(OUT, name, "b", "serial.log"), "rb").read().decode("latin-1")
    bars = re.findall(r"\[bar\] (\d+):(\d\d) / (~?)(\d+):(\d\d)", log)
    if not bars: return "no [bar] line with a total: " + " | ".join(re.findall(r"\[bar\] [^\n]*", log)[-3:])
    guess = CASES[name][2]
    pos = [secs(b[:2]) for b in bars]
    total, tilde = secs(bars[-1][3:]), bars[-1][2] == "~"
    why = []
    if tilde != guess: why.append("total %s'~'" % ("without " if guess else "with "))
    if abs(total - true) > (max(2, true * 0.05) if guess else 1.5): why.append("total %d s, truly %.1f s" % (total, true))
    if name in LOOPS and LOOPS[name] < true:  # a song past its end: on from its loop, as shown
        lo, n = LOOPS[name], true - LOOPS[name]
        fold = lambda t: t if t < true else lo + (t - true) % n
        # the bar shows whole seconds: a jump to within 1.5 s of the end may land past it and loop
        wrap = lambda a, b: b < a and a + 10 >= true - 1.5 and abs(b - fold(max(a + 10, true))) <= 2
        steps = [10 + b - fold(max(a + 10, true)) if wrap(a, b) else b - a for a, b in zip(pos, pos[1:])]
    else: steps = [b - a for a, b in zip(pos, pos[1:])]
    if steps.count(1) < 3: why.append("the time does not go on a second at a time: %s" % pos[:20])
    if not any(8 <= s <= 12 for s in steps): why.append("no jump of ten seconds on: %s" % pos)
    if not any(-12 <= s <= -8 or (s < 0 and b <= 1) for s, b in zip(steps, pos[1:])):   # back from under ten: to the start
        why.append("no jump of ten seconds back: %s" % pos)
    return "; ".join(why)

def main():
    args, songs = sys.argv[1:], None
    if args[:1] == ["--songs"]: songs, args = args[1], args[2:]
    names = args or list(CASES)
    os.makedirs(OUT, exist_ok=True)
    if not os.path.exists(IMG): sys.exit("FAILED: no test build at %s" % IMG)
    made = {}
    for n in names:
        path, true = make(n, songs)
        if path is None: print("--  %s: not made (no song, or GStreamer could not)" % n); continue
        made[n] = true
    bad, live = 0, {}
    queue = list(made)
    while queue or live:                 # six at a time: each its own QEMU
        while queue and len(live) < 6: n = queue.pop(0); live[n] = run(n)
        for n, p in list(live.items()):
            if p.poll() is None: continue
            out = p.communicate()[0]; del live[n]
            why = judge(n, made[n], out)
            shot = [os.path.join(OUT, n, l.split(None, 1)[1]) for l in out.splitlines() if l.startswith("shot")]
            bad += bool(why)
            print("%s %s (truly %.1f s)%s%s" % ("FAILED" if why else "ok", n, made[n], ": " + why if why else "",
                                               "  " + shot[0] if shot else ""))
        if live: time.sleep(1)
    print("ok" if not bad else "FAILED")
    return 1 if bad else 0

if __name__ == "__main__":
    sys.exit(main())
