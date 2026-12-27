#!/usr/bin/env python3
"""Panning in the tracker: small songs made here, one per format, played on
this PC through FLOPOS's own tracker (render.c, 16-bit stereo) and the
left and right measured, a stretch at a time, against what the format's
spec says.  With libopenmpt (and numpy) at hand, the same songs are played
through it too, and it must put each stretch on the same side.

    test/audiotest/pantest.py [DIR]       (DIR: where to build; build/pantest)

Each stretch is a note held on one channel, the others silent, and the
pan it should have, 0 (left) .. 128 (the middle) .. 256 (right):
  0      left only: the right exactly nothing
  256    right only
  128    both sides the same, sample for sample
  else   right over left as FLOPOS plays it, within 2%: the side a voice
         is towards at full, the other less as it is further over (p/128
         left of the middle, 128/(256-p) right of it); MOD's then mixed a
         quarter into each other (75/25)
libopenmpt pans in straight proportion (right/left = p/(256-p)), so its
pan is worked back from that and must be within 3 of the same, except
for MOD (its own defaults: the side only) and for songs marked mono,
which it plays in stereo all the same (theirs is the spec's word: S3M's
master volume bit 7, IT's flags bit 0).
"""
import os, struct, subprocess, sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
RATE, ROW = 22050, 6 * 441               # speed 6, tempo 125: a row is 2646 frames
SEG = 8                                  # rows to a stretch

def wave(n=3200):                        # a square wave, 32 to a cycle, at half height
    return bytes(((64 if (i // 16) & 1 else -64) & 255) for i in range(n))

def rl(p):                               # right/left for a pan 0..256, FLOPOS's way
    return p / 128 if p < 128 else 128 / (256 - p) if p < 256 else float("inf")

def modx(p):                             # and after MOD's 75/25
    l = 1.0 if p <= 128 else (256 - p) / 128
    r = 1.0 if p >= 128 else p / 128
    return (0.75 * r + 0.25 * l) / (0.75 * l + 0.25 * r)

# ---- MOD ------------------------------------------------------------------
def make_mod(segs):
    """segs: (channel, effect, parameter) a stretch; 4 channels, 1 pattern."""
    smp = wave()
    h = b"pantest".ljust(20, b"\0")
    h += b"square".ljust(22, b"\0") + struct.pack(">HBBHH", len(smp) // 2, 0, 64, 0, len(smp) // 2)
    for _ in range(30): h += bytes(22) + struct.pack(">HBBHH", 0, 0, 0, 0, 1)
    h += bytes([1, 127]) + bytes(128) + b"M.K."
    rows = [[bytes(4)] * 4 for _ in range(64)]
    for k, (ch, eff, par) in enumerate(segs):
        r = k * SEG
        for c in range(4):
            if c == ch: rows[r][c] = bytes([0x00 | (428 >> 8), 428 & 255, 0x10 | eff, par])
            else: rows[r][c] = bytes([0, 0, 0x0C, 0])         # C00: silent
    return h + b"".join(b"".join(r) for r in rows) + smp

# ---- S3M ------------------------------------------------------------------
def make_s3m(chset, segs, stereo=True, pantab=None):
    """chset: each channel's setting; segs: (channel, effect letter or None, parameter)."""
    nch = len(chset)
    smp = bytes((b ^ 0x80) for b in wave())   # unsigned, as ffi 2 says
    pat = bytearray()
    for r in range(64):
        k, first = divmod(r, SEG)
        if first == 0 and k < len(segs):
            ch, let, par = segs[k]
            for c in range(nch):
                if c == ch:
                    w = c | 32 | (128 if let else 0)
                    pat += bytes([w, 0x50, 1])
                    if let: pat += bytes([ord(let) - 64, par])
                else: pat += bytes([c | 32, 254, 0])           # ^^: cut
        pat += b"\0"
    ordn, insn, patn = 2, 1, 1
    base = 96 + ordn
    ins_at = (base + 2 * (insn + patn) + 32 + 15) // 16 * 16
    pat_at = ins_at + 80
    smp_at = (pat_at + 2 + len(pat) + 15) // 16 * 16
    h = bytearray(96)
    h[0:7] = b"pantest"; h[28] = 0x1A; h[29] = 16
    struct.pack_into("<HHHHHH", h, 32, ordn, insn, patn, 0, 0x1320, 2)
    h[44:48] = b"SCRM"; h[48] = 64; h[49] = 6; h[50] = 125
    h[51] = (0x80 if stereo else 0) | 0x30; h[52] = 0; h[53] = 252 if pantab else 0
    for c in range(32): h[64 + c] = chset[c] if c < nch else 255
    out = bytearray(h) + bytes([0, 255])
    out += struct.pack("<HH", ins_at // 16, pat_at // 16)
    out += bytes(pantab or [0] * 32).ljust(32, b"\0")
    out = out.ljust(ins_at, b"\0")
    ins = bytearray(80)
    ins[0] = 1; ins[13] = (smp_at // 16) >> 16; struct.pack_into("<H", ins, 14, (smp_at // 16) & 0xFFFF)
    struct.pack_into("<III", ins, 16, len(smp), 0, len(smp)); ins[28] = 64; ins[31] = 1
    struct.pack_into("<I", ins, 32, 8363); ins[76:80] = b"SCRS"
    out += ins
    out += struct.pack("<H", len(pat)) + pat
    return bytes(out.ljust(smp_at, b"\0")) + smp

# ---- XM -------------------------------------------------------------------
def xm_instr(pan, penv=None):
    """One sample at pan 0..255; penv: the pan envelope's points (tick, value)."""
    smp = wave()
    d, last = bytearray(), 0
    for b in smp:
        v = b - 256 if b > 127 else b
        d.append((v - last) & 255); last = v
    h = bytearray(263)
    struct.pack_into("<I", h, 0, 263); h[4:8] = b"inst"; h[26] = 0
    struct.pack_into("<HI", h, 27, 1, 40)
    if penv:
        for k, (t, v) in enumerate(penv): struct.pack_into("<HH", h, 177 + 4 * k, t, v)
        h[226] = len(penv); h[234] = 1
    s = struct.pack("<IIIBbBBbB", len(smp), 0, len(smp), 64, 0, 1, pan, 0, 0) + bytes(22)
    return bytes(h) + s + bytes(d)

def make_xm(segs, instrs):
    """segs: rows of a stretch: [(instrument, volume column, effect, parameter) for row 0, then row 1 ...]."""
    nch = 2
    cells = bytearray()
    for r in range(64):
        k, i = divmod(r, SEG)
        for c in range(nch):
            if c == 0 and k < len(segs) and i < len(segs[k]):
                ins, vc, eff, par = segs[k][i]
                cells += bytes([49 if i == 0 else 0, ins if i == 0 else 0, vc, eff, par])
            elif c == 1 or (c == 0 and k >= len(segs) and i == 0):
                cells += bytes([0, 0, 0x10 if i == 0 else 0, 0, 0])
            else: cells += bytes(5)
    h = bytearray(b"Extended Module: " + b"pantest".ljust(20, b"\0") + b"\x1a" + b"pantest".ljust(20, b"\0"))
    h += struct.pack("<HIHHHHHHHH", 0x104, 276, 1, 0, nch, 1, len(instrs), 1, 6, 125) + bytes(256)
    p = struct.pack("<IBHH", 9, 0, 64, len(cells)) + cells
    return bytes(h) + p + b"".join(instrs)

# ---- IT -------------------------------------------------------------------
def it_env(points, on=True):             # points: (tick, value), value as stored
    e = bytearray(82)
    if points:
        e[0] = 1 if on else 0; e[1] = len(points)
        for k, (t, v) in enumerate(points): struct.pack_into("<bH", e, 6 + 3 * k, v, t)
    return bytes(e)

def it_instr(sample, dfp=None, pps=0, ppc=60, penv=None):
    h = bytearray(554)
    h[0:4] = b"IMPI"; h[17] = 0; h[24] = 128
    h[22] = pps & 255; h[23] = ppc
    h[25] = 128 if dfp is None else dfp
    struct.pack_into("<H", h, 28, 0x214)
    for j in range(120): h[64 + 2 * j] = j; h[65 + 2 * j] = sample
    h[386:468] = it_env(penv) if penv else bytes(82)
    return bytes(h)

def it_sample(dfp=None):
    s = bytearray(80)
    s[0:4] = b"IMPS"; s[17] = 64; s[18] = 1 | 16; s[19] = 64; s[46] = 1
    s[47] = 0 if dfp is None else 128 | dfp
    n = len(wave())
    struct.pack_into("<IIII", s, 48, n, 0, n, 8363)
    return s                             # the data's place is put in later

def make_it(chpan, segs, instrs, samples, stereo=True):
    """segs: stretches, each rows of (channel, note, instrument, volume column or None, letter or None, parameter)."""
    pats = []
    for half in range(2):
        d = bytearray()
        for r in range(64):
            k, i = divmod(half * 64 + r, SEG)
            if i == 0 and k < len(segs):
                ch0 = segs[k][0][0]
                for c in range(len(chpan)):
                    if c != ch0: d += bytes([(c + 1) | 128, 1, 254])
            if k < len(segs) and i < len(segs[k]):
                ch, note, ins, vc, let, par = segs[k][i]
                m = (1 | 2 if note else 0) | (4 if vc is not None else 0) | (8 if let else 0)
                if m:
                    d += bytes([(ch + 1) | 128, m])
                    if note: d += bytes([note, ins])
                    if vc is not None: d += bytes([vc])
                    if let: d += bytes([ord(let) - 64, par])
            d += b"\0"
        pats.append(struct.pack("<HH4x", len(d), 64) + d)
    ordn, insn, smpn, patn = 3, len(instrs), len(samples), 2
    h = bytearray(192)
    h[0:4] = b"IMPM"; h[4:11] = b"pantest"
    struct.pack_into("<HHHHHHHH", h, 30, 0, ordn, insn, smpn, patn, 0x214, 0x214, (1 if stereo else 0) | 4 | 8)
    h[48] = 128; h[49] = 48; h[50] = 6; h[51] = 125; h[52] = 128
    for c in range(64):
        h[64 + c] = chpan[c] if c < len(chpan) else 128 | 32
        h[128 + c] = 64
    head = bytes(h) + bytes([0, 1, 255])
    at = len(head) + 4 * (insn + smpn + patn)
    offs, blob = [], bytearray()
    for x in instrs: offs.append(at + len(blob)); blob += x
    smp_off = []
    for x in samples: smp_off.append(at + len(blob)); offs.append(at + len(blob)); blob += x
    for x in pats: offs.append(at + len(blob)); blob += x
    data_at = at + len(blob)
    for k, so in enumerate(smp_off):
        struct.pack_into("<I", blob, so - at + 72, data_at + k * len(wave()))
    return head + struct.pack("<%dI" % len(offs), *offs) + bytes(blob) + wave() * len(samples)

# ---- the songs and their wants --------------------------------------------
def songs():
    t = []
    # MOD: LRRL, then 8xx (here 00..80, as none goes past 80) and E8x
    t.append(("lrrl.mod", make_mod([(0, 0, 0), (1, 0, 0), (2, 0, 0), (3, 0, 0),
                                    (0, 8, 0x80), (0, 0xE, 0x8F), (0, 8, 0x40), (1, 8, 0x00)]),
              [0, 256, 256, 0, 256, 256, 128, 0]))
    # MOD: 8xx as 00..FF, as one goes past 80
    t.append(("pan8.mod", make_mod([(0, 8, 0x80), (0, 8, 0xFF), (1, 8, 0x40), (2, 0xE, 0x80)]),
              [128, 256, 64, 0]))
    # S3M: channel settings L1 R1 L2; S8x, Xxx (0..80, A4 surround)
    t.append(("chans.s3m", make_s3m([0, 8, 1], [(0, None, 0), (1, None, 0), (0, "S", 0x80), (0, "S", 0x8F),
                                                (0, "X", 0x40), (0, "X", 0x80), (0, "X", 0xA4), (2, "X", 0x00)]),
              [51, 205, 0, 256, 128, 256, 128, 0]))
    t.append(("pantab.s3m", make_s3m([0, 0, 8], [(0, None, 0), (1, None, 0), (2, None, 0)],
                                     pantab=[0x20, 0x2F, 0x07]),
              [0, 256, 205]))
    t.append(("mono.s3m", make_s3m([0, 8], [(0, None, 0), (0, "S", 0x8F)], stereo=False, pantab=[0x20, 0x2F]),
              ["M", "M"]))
    # XM: sample pan, 8xx, volume column pan and slides, P, pan envelope
    ins = [xm_instr(0), xm_instr(128), xm_instr(128, [(0, 48), (100, 48)])]
    t.append(("pans.xm", make_xm([[(1, 0, 0, 0)], [(2, 0, 0, 0)], [(2, 0, 8, 0xFF)], [(2, 0xC0, 0, 0)],
                                  [(2, 0xC4, 0, 0)], [(2, 0, 0x19, 0x40)], [(3, 0, 0, 0)], [(2, 0xD8, 0, 0)]], ins),
              [0, 128, 256, 0, 64, 148, 192, 88]))
    # IT: channel pans (0, 64, 32, surround, 16); instrument and sample pans; X, S8x,
    # the volume column's pan; P and its fine form; pan envelope; pitch-pan separation
    smps = [it_sample(), it_sample(64)]
    ins = [it_instr(1), it_instr(1, dfp=0), it_instr(1, penv=[(0, 16), (100, 16)]), it_instr(2),
           it_instr(1, dfp=32, pps=8, ppc=60)]
    N = 60
    segs = [[(0, N, 1, None, None, 0)], [(1, N, 1, None, None, 0)], [(2, N, 1, None, None, 0)],
            [(3, N, 1, None, None, 0)], [(4, N, 1, None, None, 0)], [(2, N, 2, None, None, 0)],
            [(2, N, 4, None, None, 0)], [(2, N, 1, None, "X", 0)],
            [(2, N, 1, None, "S", 0x8F)], [(2, N, 1, 160, None, 0)], [(2, N, 1, 128, None, 0)],
            [(2, N, 1, None, "X", 0x80), (2, 0, 0, None, "P", 0x04)],
            [(2, N, 1, None, "X", 0x80), (2, 0, 0, None, "P", 0xF2)],
            [(2, N, 3, None, "X", 0x80)], [(2, 72, 5, None, None, 0)]]
    t.append(("pans.it", make_it([0, 64, 32, 100, 16], segs, ins, smps),
              [0, 256, 128, 128, 64, 0, 256, 0, 256, 128, 0, 208, 136, 192, 176]))
    t.append(("mono.it", make_it([0, 64], [[(0, N, 1, None, None, 0)], [(1, N, 1, None, "X", 0xFF)]],
                                 [it_instr(1)], [it_sample()], stereo=False),
              ["M", "M"]))
    return t

# ---- measuring ------------------------------------------------------------
def frames(path):
    d = open(path, "rb").read()[44:]
    v = struct.unpack("<%dh" % (len(d) // 2), d)
    return v[0::2], v[1::2]

def stretch(l, r, k):                    # rows 2..7 of stretch k: past any slide's first row
    a, b = (k * SEG + 2) * ROW, (k * SEG + SEG) * ROW
    return l[a:b], r[a:b]

def rms(x): return (sum(v * v for v in x) / max(1, len(x))) ** 0.5

def judge(want, mod, l, r):
    L, R = rms(l), rms(r)
    if L + R < 50: return False, "silent"
    if want in ("M", 128):
        return max(abs(x - y) for x, y in zip(l, r)) <= 1, "R/L %.4f" % (R / L if L else 99)
    if not mod and want == 0: return R == 0, "R/L %.4f" % (R / L if L else 99)
    if not mod and want == 256: return L == 0, "L/R %.4f" % (L / R if R else 99)
    exp, got = (modx if mod else rl)(want), R / L if L else 99
    return abs(got / exp - 1) < 0.02, "R/L %.3f want %.3f" % (got, exp)

def mpt_side(path, n):
    """libopenmpt's left and right for the song, or None."""
    try:
        import ctypes as C
        mpt = C.CDLL("libopenmpt.so.0")
    except OSError: return None
    mpt.openmpt_module_create_from_memory.restype = C.c_void_p
    mpt.openmpt_module_create_from_memory.argtypes = [C.c_void_p, C.c_size_t, C.c_void_p, C.c_void_p, C.c_void_p]
    mpt.openmpt_module_read_stereo.argtypes = [C.c_void_p, C.c_int32, C.c_size_t, C.POINTER(C.c_int16), C.POINTER(C.c_int16)]
    mpt.openmpt_module_read_stereo.restype = C.c_size_t
    mpt.openmpt_module_set_render_param.argtypes = [C.c_void_p, C.c_int, C.c_int32]
    mpt.openmpt_module_destroy.argtypes = [C.c_void_p]
    d = open(path, "rb").read()
    m = mpt.openmpt_module_create_from_memory(d, len(d), None, None, None)
    if not m: return None
    mpt.openmpt_module_set_render_param(m, 3, 2)     # linear interpolation
    mpt.openmpt_module_set_render_param(m, 4, 0)     # no volume ramping
    L, R = (C.c_int16 * n)(), (C.c_int16 * n)()
    got = mpt.openmpt_module_read_stereo(m, RATE, n, L, R)
    mpt.openmpt_module_destroy(m)
    return list(L)[:got], list(R)[:got]

def theirs(want, mod, l, r):             # libopenmpt's: its pan, or for MOD its side
    L, R = rms(l), rms(r)
    p = 256 * R / (L + R) if L + R else -1
    if mod:
        side = lambda q: "L" if q < 124 else "R" if q > 132 else "C"
        return side(want) == side(p), "pan %.1f" % p
    return abs(p - want) <= 3, "pan %.1f" % p

def main():
    out = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, "build", "pantest")
    os.makedirs(out, exist_ok=True)
    exe = os.path.join(out, "render")
    subprocess.check_call(["gcc", "-O1", "-I", os.path.join(ROOT, "src/apps/sdk"), "-I", os.path.join(ROOT, "src/apps/lib/audio"),
                           "-o", exe, os.path.join(ROOT, "test/audiotest/render.c"), os.path.join(ROOT, "src/apps/lib/audio/tracker.c")])
    bad = total = 0
    for name, data, wants in songs():
        path = os.path.join(out, name)
        open(path, "wb").write(data)
        wav = path + ".wav"
        secs = (len(wants) * SEG * ROW) // RATE + 2
        subprocess.check_call([exe, path, wav, str(RATE), str(secs)], stdout=subprocess.DEVNULL)
        l, r = frames(wav)
        ref = mpt_side(path, len(l))
        mod = name.endswith(".mod")
        for k, want in enumerate(wants):
            ok, why = judge(want, mod, *stretch(l, r, k))
            line = "%-10s %2d  %-4s %s" % (name, k, want, why)
            if ref and want != "M":
                sok, swhy = theirs(want, mod, *stretch(ref[0], ref[1], k))
                line += "   libopenmpt: %s%s" % (swhy, "" if sok else " (not the same)")
                ok = ok and sok
            total += 1; bad += not ok
            print(("ok      " if ok else "FAILED  ") + line)
    print("%s: %d of %d stretches" % ("ok" if not bad else "FAILED", total - bad, total))
    return 1 if bad else 0

if __name__ == "__main__":
    sys.exit(main())
