#!/usr/bin/env python3
"""M4A: jumps land where the index says, and a file plays when read a
piece at a time, as off a disk, its index read where it lies.

    test/audiotest/m4atest.py [--long] [DIR]      (DIR: where to build; build/m4atest)
    test/audiotest/m4atest.py --big      only makes build/m4atest/big-end.m4a and bigmono-end.m4a

Files are made here with GStreamer (postest.py's music-like sound): AAC
at 44.1 kHz stereo and 22.05 kHz mono (aac.c halves the first, not the
second), each with its index first and at the end.  --long: three hours
of noise instead (22.05 kHz mono, 16 kbps; an index of about 1 MB, past
what the player holds at once), jumped to past two hours and to its end;
deleted after.  m4atest.c plays each whole, then as off a disk, then
jumped to several places; the samples must be the same as played from
the start (after a jump, from the second block on).  Prints ok or FAILED.

--big makes files with their index at the end for browzer's bench
(test/bench/site.py serves them as /m4a/...): nine minutes of the same sound,
big-end.m4a in stereo at 160 kbps (11 MB), bigmono-end.m4a in mono at 48 kbps
(3.5 MB, over browzer's 2 MB; heard.py matches a mono recording, while QEMU
plays stereo about 1% slow).
"""
import os, struct, subprocess, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import postest

ROOT = postest.ROOT
NICE = postest.NICE
MS = [0, 999, 10000, 12345, 61000, 95500, 178000]
FILES = {   # name: (GStreamer after the source, its rate)
    "st-first.m4a": ("avenc_aac bitrate=96000 aac-pns=false ! aacparse ! qtmux faststart=true", 44100),
    "st-end.m4a":   ("avenc_aac bitrate=96000 aac-pns=false ! aacparse ! qtmux", 44100),
    "mono-first.m4a": ("audioresample ! audio/x-raw,channels=1,rate=22050 ! avenc_aac bitrate=48000 aac-pns=false ! aacparse ! qtmux faststart=true", 22050),
    "mono-end.m4a":   ("audioresample ! audio/x-raw,channels=1,rate=22050 ! avenc_aac bitrate=48000 aac-pns=false ! aacparse ! qtmux", 22050),
}

BIG = {   # name: GStreamer between the long source and qtmux (index at the end)
    "big-end.m4a": "avenc_aac bitrate=160000",
    "bigmono-end.m4a": "audioresample ! audio/x-raw,channels=1,rate=22050 ! avenc_aac bitrate=48000 aac-pns=false",
}

def big(out):
    todo = [n for n in BIG if not os.path.exists(os.path.join(out, n))]
    if not todo: return 0
    wav, long_ = os.path.join(out, "source.wav"), os.path.join(out, "long.wav")
    if not os.path.exists(wav): postest.source(wav, postest.SECS)
    b = open(wav, "rb").read()
    pcm = b[44:] * 3                     # the 44-byte header source() writes, then the samples
    open(long_, "wb").write(b[:4] + struct.pack("<I", 36 + len(pcm)) + b[8:40] + struct.pack("<I", len(pcm)) + pcm)
    for name in todo:
        path = os.path.join(out, name)
        r = postest.gst("filesrc location=\"%s\" ! wavparse ! audioconvert ! %s ! aacparse ! qtmux"
                        " ! filesink location=\"%s\"" % (long_, BIG[name], path + ".part"))
        if r.returncode: os.remove(long_); print("FAILED: GStreamer made no %s" % name); return 1
        os.replace(path + ".part", path)
    os.remove(long_)
    print("ok")
    return 0

LONG = {
    "long-first.m4a": ("avenc_aac bitrate=16000 aac-pns=false ! aacparse ! qtmux faststart=true", 22050),
    "long-end.m4a":   ("avenc_aac bitrate=16000 aac-pns=false ! aacparse ! qtmux", 22050),
}
LONG_MS = [0, 61000, 7300000, 9999999, 10790000]
NOISE = "audiotestsrc wave=pink-noise volume=0.4 samplesperbuffer=22050 num-buffers=10800 ! audio/x-raw,rate=22050,channels=1"

def main():
    if sys.argv[1:] == ["--big"]:
        out = os.path.join(ROOT, "build", "m4atest")
        os.makedirs(out, exist_ok=True)
        return big(out)
    args = sys.argv[1:]
    long = args[:1] == ["--long"]
    if long: args = args[1:]
    out = args[0] if args else os.path.join(ROOT, "build", "m4atest")
    os.makedirs(out, exist_ok=True)
    exe = os.path.join(out, "m4atest")
    lib = os.path.join(ROOT, "src/apps/lib")
    srcs = ["test/audiotest/m4atest.c"] + [os.path.join(lib, f) for f in ("audio/mp4.c", "audio/aac.c", "bits/prefix.c", "dsp/dct.c", "dsp/mdct.c")]
    subprocess.check_call(NICE + ["gcc", "-O1", "-w", "-Isrc/apps/sdk"] + ["-I" + os.path.join(lib, d) for d in ("audio", "bits", "dsp")] + srcs + ["-lm", "-o", exe], cwd=ROOT)
    wav = os.path.join(out, "source.wav")
    if not long and not os.path.exists(wav): postest.source(wav, postest.SECS)
    made = {}
    for fn, (enc, rate) in (LONG if long else FILES).items():
        path = os.path.join(out, fn)
        src = NOISE if long else "filesrc location=\"%s\" ! wavparse ! audioconvert" % wav
        if postest.gst("%s ! %s ! filesink location=\"%s\"" % (src, enc, path)).returncode:
            print("FAILED: GStreamer made no %s" % fn); return 1
        made[fn] = (path, subprocess.Popen([exe, path, str(rate)] + [str(m) for m in (LONG_MS if long else MS)], stdout=subprocess.PIPE, text=True))
    bad = 0
    for fn, (path, p) in made.items():
        lines = p.communicate()[0].splitlines()
        if long: os.remove(path)
        want = len(LONG_MS if long else MS) + (1 if long else 2)
        for line in lines:
            if not line.startswith("ok"): print("FAILED %s: %s" % (fn, line))
            elif long: print("   %s: %s" % (fn, line))
        if p.returncode or len(lines) != want or (not long and ("end" in fn) != any("apart" in l for l in lines)): bad += 1
    print("ok" if not bad else "FAILED")
    return 1 if bad else 0

if __name__ == "__main__":
    sys.exit(main())
