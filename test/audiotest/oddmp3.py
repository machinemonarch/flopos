#!/usr/bin/env python3
"""mp3s with every odd property a downloaded one can have, and what FLOPOS
makes of each.

    test/audiotest/oddmp3.py [--make] [--qemu] [NAME ...]

--make: the files, from a few seconds of music-like sound made here
(chords, a beat, the sides apart), encoded with the PC's libmp3lame
(through ctypes) and tagged by hand, into build/audiotest/odd/.  Then
(always) each is decoded on this PC by the player's own decoder, built
by mp3speed.py (in stereo, and the way to the card), and checked
against libmpg123: its rate (half for 32 kHz and up), its length, and
that the music is the same (correlation 0.98 or more, at FLOPOS's rate).
--qemu: each also played in QEMU by a test build (dist/flopos.img, made
with EXTRA_CFLAGS="-DFLOPOS_TEST -DFLOPOS_AB -DFLOPOS_TEST_RERATE"; or
ODDMP3_IMAGE, another build's, its results kept apart by ODDMP3_TAG), off a CD, and the
player's wire lines kept: the rate the card was asked for and got, and
the [player] processor: line (QEMU's share, a before and after only).

Prints ok or FAILED, one line a file.  The files (no intensity stereo:
LAME never makes it):
  base     44.1 kHz 320 kbps CBR joint stereo (what plays well)
  yt48     48 kHz VBR (Xing header) joint stereo: youtube-dl from Opus
  yt48cbr  48 kHz 160 kbps CBR, LAME's Info header
  yt48tag  yt48 behind a 500 KB ID3v2.3 tag with a JPEG cover in it
  yt48mono 48 kHz mono 96 kbps
  r32      32 kHz 128 kbps
  r24      24 kHz 64 kbps (MPEG-2)
  r22      22.05 kHz 64 kbps (MPEG-2)
  r16      16 kHz 48 kbps (MPEG-2)
  r12      12 kHz 32 kbps (MPEG-2.5)
  r11      11.025 kHz 32 kbps (MPEG-2.5)
  r8       8 kHz 24 kbps (MPEG-2.5)
  lr       44.1 kHz 192 kbps plain stereo (left and right, not joint)
  tag500   base behind a 500 KB tag (cover picture)
  unsync   base behind an ID3v2.4 tag, unsynchronised, with an extended header and a footer
  ape      base with an APE tag and an ID3v1 tag at the end
  junk     base after 3000 bytes of junk (0xFF among them)
"""
import ctypes as C, math, os, struct, subprocess, sys
import numpy as np

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
OUT = os.path.join(ROOT, "build", "audiotest", "odd")
NICE = ["nice", "-n", "19", "ionice", "-c3"]
SECS = 24

# name: (rate, channels, mode (0 stereo, 1 joint, 3 mono), kbps or None for VBR, tag kind)
FILES = {
    "base": (44100, 2, 1, 320, None), "yt48": (48000, 2, 1, None, None), "yt48cbr": (48000, 2, 1, 160, None),
    "yt48tag": (48000, 2, 1, None, "big"), "yt48mono": (48000, 1, 3, 96, None), "r32": (32000, 2, 1, 128, None),
    "r24": (24000, 2, 1, 64, None), "r22": (22050, 2, 1, 64, None), "r16": (16000, 2, 1, 48, None),
    "r12": (12000, 2, 1, 32, None), "r11": (11025, 2, 1, 32, None), "r8": (8000, 1, 3, 24, None),
    "lr": (44100, 2, 0, 192, None), "tag500": (44100, 2, 1, 320, "big"), "unsync": (44100, 2, 1, 320, "unsync"),
    "ape": (44100, 2, 1, 320, "ape"), "junk": (44100, 2, 1, 320, "junk"),
}

def music(rate, secs=SECS):
    """Chords that change each second, a beat with a noise hit, bright
    overtones up to 11 kHz; left and right different."""
    t = np.arange(int(rate * secs)) / rate
    rng = np.random.default_rng(7)
    L, R = np.zeros_like(t), np.zeros_like(t)
    for s in range(secs):
        m = (t >= s) & (t < s + 1)
        root = 110 * 2 ** (rng.integers(0, 12) / 12)
        for k, h in enumerate((1, 1.25, 1.5, 2, 3, 5, 8, 13, 21, 34, 55, 89)):
            f = root * h
            if f > min(11000, rate * 0.45): continue
            a = 0.25 / (k + 1)
            L[m] += a * np.sin(2 * np.pi * f * t[m] + k)
            R[m] += a * np.sin(2 * np.pi * f * 1.003 * t[m] + 2 * k)
    beat = (t * 2) % 1
    hit = np.exp(-beat * 30) * rng.standard_normal(len(t)) * 0.3
    L += hit; R += 0.6 * hit
    pcm = np.stack([L, R], 1)
    pcm = pcm / np.abs(pcm).max() * 0.7
    return (pcm * 32767).astype(np.int16)

def lame(rate, ch, mode, kbps):
    lib = C.CDLL("libmp3lame.so.0")
    lib.lame_init.restype = C.c_void_p
    g = C.c_void_p(lib.lame_init())
    for f, v in (("lame_set_in_samplerate", rate), ("lame_set_out_samplerate", rate), ("lame_set_num_channels", 2),
                 ("lame_set_mode", mode), ("lame_set_quality", 2), ("lame_set_bWriteVbrTag", 1)):
        getattr(lib, f)(g, v)
    if kbps: lib.lame_set_VBR(g, 0); lib.lame_set_brate(g, kbps)
    else: lib.lame_set_VBR(g, 4); lib.lame_set_VBR_q(g, 2)          # VBR, as youtube-dl's ffmpeg asks (-q:a 2)
    if lib.lame_init_params(g) < 0: sys.exit("FAILED: lame will not take %d Hz, mode %d" % (rate, mode))
    pcm = music(rate)
    if ch == 1: pcm = np.stack([pcm.mean(1)] * 2, 1).astype(np.int16)
    buf = C.create_string_buffer(len(pcm) * 2 + 7200)
    n = lib.lame_encode_buffer_interleaved(g, pcm.ctypes.data_as(C.c_void_p), len(pcm), buf, len(buf))
    m = lib.lame_encode_flush(g, C.byref(buf, n), len(buf) - n)
    data = bytearray(buf.raw[:n + m])
    tag = C.create_string_buffer(8192)
    k = lib.lame_get_lametag_frame(g, tag, 8192)
    if k: data[:k] = tag.raw[:k]                                  # the Xing/Info frame in front, filled in
    lib.lame_close(g)
    return bytes(data)

def syncsafe(n): return bytes([(n >> 21) & 127, (n >> 14) & 127, (n >> 7) & 127, n & 127])

def id3_big():
    """ID3v2.3: a title, and a 500 KB 'JPEG' cover (APIC) as youtube-dl's --embed-thumbnail puts."""
    rng = np.random.default_rng(1)
    jpg = b"\xff\xd8\xff\xe0\x00\x10JFIF\x00" + rng.integers(0, 256, 500000, dtype=np.uint8).tobytes() + b"\xff\xd9"
    def frame(i, body): return i + struct.pack(">I", len(body)) + b"\x00\x00" + body
    body = frame(b"TIT2", b"\x00Some Artist - test") + frame(b"APIC", b"\x00image/jpeg\x00\x03\x00" + jpg)
    return b"ID3\x03\x00\x00" + syncsafe(len(body)) + body

def id3_unsync():
    """ID3v2.4, unsynchronised (0xFF followed by 0x00 in it), an extended header, a footer."""
    body = b"\x00\x00\x00\x06\x01\x00"                            # extended header: 6 bytes, no flags (v2.4)
    t = b"\x03title \xff\xe0 with a false sync"
    t = t.replace(b"\xff", b"\xff\x00")
    body += b"TIT2" + syncsafe(len(t)) + b"\x00\x00" + t + b"\x00" * 64
    head = b"ID3\x04\x00\xd0" + syncsafe(len(body))
    return head + body, b"3DI\x04\x00\xd0" + syncsafe(len(body))

def make(name):
    rate, ch, mode, kbps, tag = FILES[name]
    a = lame(rate, ch, mode, kbps)
    if tag == "big": a = id3_big() + a
    elif tag == "unsync": h, f = id3_unsync(); a = h + f + a
    elif tag == "junk":
        rng = np.random.default_rng(3)
        j = bytearray(rng.integers(0, 256, 3000, dtype=np.uint8).tobytes())
        for i in range(0, 3000, 97): j[i] = 0xFF
        a = bytes(j) + a
    elif tag == "ape":
        items = b"".join(struct.pack("<II", len(v), 0) + k + b"\x00" + v for k, v in ((b"Title", b"test"), (b"Artist", b"Some Artist")))
        foot = lambda flags: b"APETAGEX" + struct.pack("<IIII", 2000, len(items) + 32, 2, flags) + b"\x00" * 8
        a = a + foot(0xA0000000) + items + foot(0x80000000) + b"TAG" + b"test".ljust(125, b"\x00")
    open(os.path.join(OUT, name + ".mp3"), "wb").write(a)

def mpg123(path):
    """libmpg123's samples (stereo, the file's own rate)."""
    lib = C.CDLL("libmpg123.so.0")
    lib.mpg123_init()
    lib.mpg123_new.restype = C.c_void_p
    h = C.c_void_p(lib.mpg123_new(None, None))
    lib.mpg123_open(h, path.encode())
    rate, chans, enc = C.c_long(), C.c_int(), C.c_int()
    lib.mpg123_getformat(h, C.byref(rate), C.byref(chans), C.byref(enc))
    buf = C.create_string_buffer(1 << 16)
    got, out = C.c_size_t(), []
    while True:
        r = lib.mpg123_read(h, buf, len(buf), C.byref(got))
        out.append(buf.raw[:got.value])
        if r != 0: break
    lib.mpg123_close(h); lib.mpg123_delete(h)
    x = np.frombuffer(b"".join(out), np.int16).astype(float)
    return rate.value, chans.value, x.reshape(-1, chans.value) if chans.value else x

def check(name, exe):
    f = os.path.join(OUT, name + ".mp3")
    raw = os.path.join(OUT, name + ".raw")
    two = FILES[name][1] == 2
    r = subprocess.run(NICE + [exe] + (["--stereo"] if two else []) + [f, raw])
    if r.returncode: return "FAILED: the decoder stopped (%d)" % r.returncode
    ours = np.fromfile(raw, np.int16).astype(float).reshape(-1, 2 if two else 1)
    rate, chans, ref = mpg123(f)
    half = 2 if rate >= 32000 else 1
    want = rate // half
    if abs(len(ours) - SECS * want) > 2500: return "FAILED: %.2f s, not %d (at %d)" % (len(ours) / want, SECS, want)
    ref = ref.mean(1) if ref.ndim == 2 else ref
    if half == 2:                                       # FLOPOS keeps under a quarter of the rate: so the reference
        F = np.fft.rfft(ref); F[len(F) // 2:] = 0; ref = np.fft.irfft(F, len(ref))[::2]
    me = ours.mean(1)
    n = min(len(me), len(ref)) - 4000
    a, b = me[:n] - me[:n].mean(), ref[:n] - ref[:n].mean()          # lined up by cross-correlation (FFT)
    x = np.fft.irfft(np.fft.rfft(b, 2 * n) * np.conj(np.fft.rfft(a, 2 * n)), 2 * n)
    L = int(np.argmax(np.concatenate([x[-3000:], x[:3001]]))) - 3000
    best = (np.corrcoef(me[4000:n - 4000], ref[4000 + L:n - 4000 + L])[0, 1], L)
    res = ("ok" if best[0] >= 0.98 else "FAILED") + ": %d Hz, made at %d, %.2f s, correlation %.4f" % (rate, want, len(ours) / want, best[0])
    if want in (22050, 24000):                          # and the way to the card: rerate.c, 481 or 230 places
        P = 230 if want == 24000 else 481
        cr = os.path.join(OUT, name + ".card.raw")
        r = subprocess.run(NICE + [exe] + (["--stereo"] if two else []) + ["--card"] + (["--p230"] if P == 230 else []) + [f, cr])
        card = np.fromfile(cr, np.int16).astype(float).reshape(-1, 2 if two else 1)[:, 0]
        src = ours[:len(ours) // (P - 1) * (P - 1), 0]  # whole runs of P - 1, so the ratio is exact
        k = len(src) * P // (P - 1)                     # the frames in, at the card's true rate (FFT resampling)
        F = np.fft.rfft(src); G = np.zeros(k // 2 + 1, complex); G[:len(F)] = F
        up = np.fft.irfft(G, k) * k / len(src)
        m = min(len(up), len(card)) - 2000
        def low(x):                                     # both under 80% of the half rate: rerate.c is flat to there
            X = np.fft.rfft(x[:m + 2000]); X[int(len(X) * 0.8):] = 0; return np.fft.irfft(X, m + 2000)
        up, card = low(up), low(card)
        c = max((np.corrcoef(card[2000:m], up[2000 + L:m + L])[0, 1], L) for L in range(-12, 13))
        res += "; to the card (%d places) %d frames for %d, correlation %.5f" % (P, len(card), len(src), c[0])
        if r.returncode or abs(len(card) - k) > 2 * P or c[0] < 0.9999: res = "FAILED" + res[res.index(":"):]
    return res

def main():
    args = sys.argv[1:]
    mk, qemu, folder = "--make" in args, "--qemu" in args, "--folder" in args
    names = [a for a in args if not a.startswith("--")] or list(FILES)
    os.makedirs(OUT, exist_ok=True)
    if mk:
        for n in names: make(n)
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    import mp3speed
    mp3speed.OUT = os.path.join(OUT, "exe"); os.makedirs(mp3speed.OUT, exist_ok=True)
    exe = mp3speed.build(ROOT, "after")
    bad = 0
    for n in names:
        res = check(n, exe)
        bad += not res.startswith("ok")
        print("%-9s %s" % (n, res))
    if qemu: bad += play(names)
    if folder: bad += folders()
    sys.exit(1 if bad else 0)

def folders():
    """A folder of two on a CD, one after the other: 44.1 then 48 kHz, and 48 then 44.1 (the
    card set again between them, after the first has played out). QEMU's clock runs ahead."""
    import re, shutil
    img = os.environ.get("ODDMP3_IMAGE") or os.path.join(ROOT, "dist", "flopos.img")
    procs, bad = [], 0
    for name, pair in (("ab", ("base", "yt48")), ("ba", ("yt48", "base"))):
        d = os.path.join(OUT, "f-" + name)
        shutil.rmtree(d, ignore_errors=True); os.makedirs(os.path.join(d, "iso"))
        for i, n in enumerate(pair): shutil.copy(os.path.join(OUT, n + ".mp3"), os.path.join(d, "iso", "ab"[i] + ".mp3"))   # after the tracks: T before a
        subprocess.run(["genisoimage", "-quiet", "-J", "-r", "-o", os.path.join(d, "cd.iso"), os.path.join(d, "iso")], check=True)
        cmd = NICE + [sys.executable, os.path.join(ROOT, "test/bench/bench.py"), "--cd", os.path.join(d, "cd.iso"), img, os.path.join(d, "b"),
                      r"type:inventory\n=>\[inventory\] /", r"key:tab=>\[inventory\] CD: \d+ things",
                      "key:end", "key:up", r"key:ret=>\[player\] kind", r"key:shift=>\[player\] (play|next)  +file 02(.|\n)*\[player\] kind(.|\n)*\[player\] kind"]
        procs.append((name, pair, d, subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)))
    for name, pair, d, p in procs:
        out = p.communicate()[0]
        log = open(os.path.join(d, "b", "serial.log"), "rb").read().decode("latin-1")
        cards = re.findall(r"\[player\] kind tag[^\n]*card (\d+)/", log)
        want = ["22050" if n == "base" else "24000" for n in pair]
        ok = cards[:2] == want and "FAILED" not in out and "unread" not in log
        bad += not ok
        print("folder %s %s: cards %s, wanted %s" % ("+".join(pair), "ok" if ok else "FAILED", cards, want))
    return bad

def play(names):
    """Each file off a CD, in QEMU, at the laptop's speed: the card's rate and the player's share."""
    import re, shutil, tempfile
    img = os.environ.get("ODDMP3_IMAGE") or os.path.join(ROOT, "dist", "flopos.img")   # another build's, to compare
    tag = "-" + os.environ["ODDMP3_TAG"] if os.environ.get("ODDMP3_TAG") else ""
    procs = []
    for n in names:
        d = os.path.join(OUT, "q-" + n + tag)
        shutil.rmtree(d, ignore_errors=True); os.makedirs(os.path.join(d, "iso"))
        shutil.copy(os.path.join(OUT, n + ".mp3"), os.path.join(d, "iso", "a.mp3"))
        subprocess.run(["genisoimage", "-quiet", "-J", "-r", "-o", os.path.join(d, "cd.iso"), os.path.join(d, "iso")], check=True)
        cmd = NICE + [sys.executable, os.path.join(ROOT, "test/bench/bench.py"), "--slow", "--cd", os.path.join(d, "cd.iso"), img, os.path.join(d, "b"),
                      r"type:inventory\n=>\[inventory\] /", r"key:tab=>\[inventory\] CD: \d+ things",
                      "key:end", r"key:ret=>\[player\] (kind|play )", r"wait:25"]
        procs.append((n, d, cmd))
    bad, run, outs = 0, [], {}
    for n, d, cmd in procs:                             # 8 at a time
        run.append((n, subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)))
        if len(run) >= int(os.environ.get("ODDMP3_AT_ONCE", "8")) or n == procs[-1][0]:
            for m, p in run: outs[m] = p.communicate()[0]
            run = []
    for n, d, cmd in procs:
        out = outs[n]
        log = open(os.path.join(d, "b", "serial.log"), "rb").read().decode("latin-1") if os.path.exists(os.path.join(d, "b", "serial.log")) else ""
        kind = [" ".join(k[14:] for k in re.findall(r"\[player\] kind[^\n]*", log)[-2:])] if "[player] kind" in log else []
        card = re.findall(r"\[audio\] (?:ess|sb16): 16 bits at \d+", log)
        cpu = re.findall(r"\[player\] processor: player \d+%[^,]*", log)
        ok = (bool(kind) or bool(tag)) and "FAILED" not in out
        bad += not ok
        print("%-9s %s QEMU: %s | %s | %s" % (n, "ok" if ok else "FAILED", kind[-1] if kind else "no kind line",
                                             card[-1] if card else "no card line", "; ".join(c[19:] for c in cpu[-2:]) or "no processor line"))
    return bad

if __name__ == "__main__":
    main()
