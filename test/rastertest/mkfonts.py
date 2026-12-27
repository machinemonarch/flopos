#!/usr/bin/env python3
"""Small fonts of every kind the raster library reads, made here for its tests.

    test/rastertest/mkfonts.py OUTDIR

Writes, with outlines designed here (a square, a ring, a triangle with a
hole, an S of curves, an acute, accented letters):
  tt.ttf      TrueType: composites (moved, scaled, turned), a contour of
              only off-curve points, cmap formats 4, 6 and 12 (made with
              fontTools, the only thing it is used for)
  ttsub.ttf   the same cut down as PDFs embed it: head, maxp, loca, glyf
  cff.cff     a bare CFF (Type 1C): charset, a custom encoding with a
              supplement, local and global subrs, hints and hintmasks,
              every curve operator, flex, an accented letter by endchar
  cid.cff     a CID-keyed CFF: two font dicts with their own subrs,
              FDSelect format 3, charset format 2
  t1.pfa      Type 1 (eexec in hex): Subrs with flex and hint replacement,
              seac, div, a custom Encoding
  t1.pfb      the same font as PFB pieces, binary
  bench.ttf   60 letter-like glyphs (two contours of quadratic curves, about
              30 points each, as a book face has) for test/rastertest/speed.c
The CFF and Type 1 files are packed by hand here (struct), straight from
the specifications.
"""
import os, random, struct, sys

# ---- outlines (in 1000 units; TrueType doubles them) -------------------------
def circle_q(cx, cy, r, rev=False):
    """A circle as TrueType points: 8 off-curve points only (no on-curve)."""
    import math
    pts = []
    for i in range(8):
        a = math.pi * 2 * i / 8
        k = r / math.cos(math.pi / 8)
        pts.append((round(cx + k * math.cos(a)), round(cy + k * math.sin(a)), 0))
    return pts[::-1] if rev else pts

# ---- TrueType through fontTools --------------------------------------------------
def make_tt(out, sub):
    from fontTools.fontBuilder import FontBuilder
    from fontTools.pens.ttGlyphPen import TTGlyphPen
    from fontTools.ttLib.tables._c_m_a_p import CmapSubtable
    order = [".notdef", "square", "O", "A", "S", "acute", "Aacute", "Abig", "Aturn", "Ring"]
    fb = FontBuilder(2048, isTTF=True)
    fb.setupGlyphOrder(order)
    fb.setupCharacterMap({0x25A0: "square", ord("O"): "O", ord("A"): "A", ord("S"): "S", 0xB4: "acute", 0xC1: "Aacute",
                          })
    g = {}
    def pen(): return TTGlyphPen(None)
    p = pen(); p.moveTo((100, 0)); p.lineTo((100, 1400)); p.lineTo((900, 1400)); p.lineTo((900, 0)); p.closePath()
    g[".notdef"] = p.glyph()
    p = pen(); p.moveTo((200, 0)); p.lineTo((200, 1000)); p.lineTo((1200, 1000)); p.lineTo((1200, 0)); p.closePath()
    g["square"] = p.glyph()
    p = pen()                                   # a ring: quadratic arcs, outer clockwise, inner the other way
    p.moveTo((700, 0)); p.qCurveTo((1300, 0), (1300, 700)); p.qCurveTo((1300, 1400), (700, 1400))
    p.qCurveTo((100, 1400), (100, 700)); p.qCurveTo((100, 0), (700, 0)); p.closePath()
    p.moveTo((700, 300)); p.qCurveTo((400, 300), (400, 700)); p.qCurveTo((400, 1100), (700, 1100))
    p.qCurveTo((1000, 1100), (1000, 700)); p.qCurveTo((1000, 300), (700, 300)); p.closePath()
    g["O"] = p.glyph()
    p = pen(); p.moveTo((0, 0)); p.lineTo((700, 1400)); p.lineTo((1400, 0)); p.closePath()
    p.moveTo((450, 300)); p.lineTo((950, 300)); p.lineTo((700, 800)); p.closePath()
    g["A"] = p.glyph()
    p = pen()                                   # an S: runs of off-curve points (implied on-curve ones between)
    p.moveTo((1100, 1200)); p.qCurveTo((900, 1450), (300, 1450), (200, 1100), (500, 750), (1100, 600), (1200, 100), (600, -50), (100, 200))
    p.lineTo((250, 320)); p.qCurveTo((600, 100), (950, 200), (900, 500), (300, 700), (350, 1300), (800, 1250), (950, 1100)); p.closePath()
    g["S"] = p.glyph()
    p = pen(); p.moveTo((500, 1500)); p.lineTo((800, 1800)); p.lineTo((950, 1700)); p.lineTo((600, 1450)); p.closePath()
    g["acute"] = p.glyph()
    # composites: A with the acute moved over it; A twice as large; A turned 90 degrees and squashed
    from fontTools.ttLib.tables._g_l_y_f import Glyph, GlyphComponent, GlyphCoordinates
    def comp(parts):
        gl = Glyph(); gl.numberOfContours = -1; gl.components = []
        for name, dx, dy, tr in parts:
            c = GlyphComponent(); c.glyphName = name; c.x = dx; c.y = dy; c.flags = 0
            if tr: c.transform = tr
            gl.components.append(c)
        return gl
    g["Aacute"] = comp([("A", 0, 0, None), ("acute", 100, 0, None)])
    g["Abig"] = comp([("A", 0, 0, [[1.5, 0], [0, 1.25]])])
    g["Aturn"] = comp([("A", 1400, 0, [[0, 0.5], [-1, 0]]), ("Aacute", 0, -1500, None)])   # nested composite
    gr = Glyph(); gr.numberOfContours = 1                  # only off-curve points
    pts = circle_q(700, 700, 600)
    gr.coordinates = GlyphCoordinates([(x, y) for x, y, _ in pts]); gr.flags = bytearray([0] * len(pts))
    gr.endPtsOfContours = [len(pts) - 1]; gr.program = None
    from fontTools.ttLib.tables import ttProgram
    gr.program = ttProgram.Program(); gr.program.fromBytecode(b"")
    g["Ring"] = gr
    fb.setupGlyf(g)
    gl = fb.font["glyf"]
    lsb = {}
    for n in order:                              # side bearings as the outlines have them (FreeType moves glyphs to match)
        gl[n].recalcBounds(gl)
        lsb[n] = getattr(gl[n], "xMin", 0)
    fb.setupHorizontalMetrics({n: (1500, lsb[n]) for n in order})
    fb.setupHorizontalHeader(ascent=1800, descent=-400)
    fb.setupNameTable({"familyName": "RasterTest", "styleName": "Regular"})
    fb.setupOS2(); fb.setupPost()
    font = fb.font
    cm = font["cmap"]
    s6 = CmapSubtable.newSubtable(6); s6.platformID = 1; s6.platEncID = 0; s6.language = 0
    s6.cmap = {65: "A", 79: "O", 83: "S", 0x80: "Aacute"}
    s12 = CmapSubtable.newSubtable(12); s12.platformID = 0; s12.platEncID = 4; s12.language = 0
    s12.cmap = {0x1F170: "Abig", ord("A"): "A", 0x10400: "Ring", 0x10401: "Aturn"}
    cm.tables += [s6, s12]
    font.save(out)
    if sub: strip(out, (b"head", b"maxp", b"loca", b"glyf"))

def strip(path, keep):
    """A TrueType file cut to some of its tables, as PDFs embed them."""
    d = open(path, "rb").read()
    n = struct.unpack(">H", d[4:6])[0]
    recs = [struct.unpack(">4sIII", d[12 + 16 * i:28 + 16 * i]) for i in range(n)]
    recs = [r for r in recs if r[0] in keep]
    out, body = b"", b""
    off = 12 + 16 * len(recs)
    for tag, ck, o, ln in recs:
        t = d[o:o + ln]
        out += struct.pack(">4sIII", tag, ck, off + len(body), ln)
        body += t + b"\0" * (-len(t) & 3)
    open(path, "wb").write(d[:4] + struct.pack(">HHHH", len(recs), 0, 0, 0) + out + body)

# ---- CFF by hand -------------------------------------------------------------
def cnum(v):
    """A Type 2 charstring number."""
    if isinstance(v, float) and v != int(v):
        return bytes([255]) + struct.pack(">i", round(v * 65536))
    v = int(v)
    if -107 <= v <= 107: return bytes([v + 139])
    if 108 <= v <= 1131: v -= 108; return bytes([(v >> 8) + 247, v & 255])
    if -1131 <= v <= -108: v = -v - 108; return bytes([(v >> 8) + 251, v & 255])
    return bytes([28]) + struct.pack(">h", v)

OPS2 = {"hstem": 1, "vstem": 3, "vmoveto": 4, "rlineto": 5, "hlineto": 6, "vlineto": 7, "rrcurveto": 8, "callsubr": 10,
        "return": 11, "endchar": 14, "hstemhm": 18, "hintmask": 19, "cntrmask": 20, "rmoveto": 21, "hmoveto": 22,
        "vstemhm": 23, "rcurveline": 24, "rlinecurve": 25, "vvcurveto": 26, "hhcurveto": 27, "callgsubr": 29,
        "vhcurveto": 30, "hvcurveto": 31, "flex": (12, 35), "hflex": (12, 34), "hflex1": (12, 36), "flex1": (12, 37),
        "add": (12, 10), "sub": (12, 11), "mul": (12, 24), "div": (12, 12), "neg": (12, 14), "exch": (12, 28), "dup": (12, 27), "drop": (12, 18)}

def t2(*prog):
    """A Type 2 charstring from numbers, operator names and b'mask bytes'."""
    out = b""
    for x in prog:
        if isinstance(x, bytes): out += x
        elif isinstance(x, str): o = OPS2[x]; out += bytes(o if isinstance(o, tuple) else (o,))
        else: out += cnum(x)
    return out

def index(items):
    if not items: return b"\0\0"
    offs, o = [1], 1
    for it in items: o += len(it); offs.append(o)
    osz = 1 if o < 256 else 2 if o < 65536 else 3 if o < 1 << 24 else 4
    return struct.pack(">HB", len(items), osz) + b"".join(o.to_bytes(osz, "big") for o in offs) + b"".join(items)

def dnum(v):
    """A DICT number: integers as 29 (5 bytes, so sizes do not move), reals packed."""
    if isinstance(v, float):
        s = repr(v).replace("e-0", "e-").replace("e+", "e")
        nib = []
        for ch in s:
            nib += [{".": 10, "-": 14}.get(ch, None)] if ch in ".-" else ([12] if ch == "E" else [int(ch)] if ch.isdigit() else [])
        s2 = "%.10g" % v
        nib = []
        i = 0
        while i < len(s2):
            ch = s2[i]
            if ch.isdigit(): nib.append(int(ch))
            elif ch == ".": nib.append(10)
            elif ch == "-": nib.append(14)
            elif ch == "e":
                if s2[i + 1] == "-": nib.append(12); i += 1
                else: nib.append(11); i += 1 if s2[i + 1] == "+" else 0
            i += 1
        nib.append(15)
        if len(nib) & 1: nib.append(15)
        return bytes([30]) + bytes(nib[i] << 4 | nib[i + 1] for i in range(0, len(nib), 2))
    return bytes([29]) + struct.pack(">i", v)

def dict_(items):
    out = b""
    for op, vals in items:
        out += b"".join(dnum(v) for v in vals) + (bytes(op) if isinstance(op, tuple) else bytes([op]))
    return out

STD = None
def sid(name, strings):
    global STD
    if STD is None:
        from fontTools.cffLib import cffStandardStrings
        STD = {s: i for i, s in enumerate(cffStandardStrings)}
    if name in STD: return STD[name]
    if name not in strings: strings.append(name)
    return 391 + strings.index(name)

def cff_glyphs():
    """name: charstring (widths: default 500, nominal 600)."""
    g = {}
    g[".notdef"] = t2(100, 0, "hmoveto", 600, 700, -600, "hlineto", "endchar")                  # width 500 (default)
    g["square"] = t2(-100, 100, 0, "rmoveto", 500, 500, -500, "hlineto", "endchar")             # width 500 = 600-100
    # O: a ring of curves, with hstem/vstem hints and a hintmask in the middle
    g["O"] = t2(0, 50, 600, 650, "hstemhm", 50, 600, "vstemhm", "hintmask", b"\xe0",
                350, 50, "rmoveto", 166, 0, 134, 134, 0, 166, "rrcurveto", 0, 166, -134, 134, -166, 0, "rrcurveto",
                "hintmask", b"\xc0",
                -166, 0, -134, -134, 0, -166, "rrcurveto", 0, -166, 134, -134, 166, 0, "rrcurveto",
                0, 150, "rmoveto", -83, 0, -67, 67, 0, 83, "rrcurveto", 0, 83, 67, 67, 83, 0, "rrcurveto",
                83, 0, 67, -67, 0, -83, "rrcurveto", 0, -83, -67, -67, -83, 0, "rrcurveto", "endchar")
    # A: from subrs (local draws the outer triangle, global the hole)
    g["A"] = t2(100, 0, 0, "rmoveto", 0, "callsubr", -1, "callgsubr", "endchar")                 # width 700
    # S: every curve operator: hv, vh, hh, vv, rcurveline, rlinecurve
    g["S"] = t2(600, 600, "rmoveto", -100, 100, -200, 50, "hvcurveto", -150, -80, -100, -150, "hvcurveto",
                -50, 150, -150, 200, -50, "hhcurveto", 20, 30, -100, 100, -150, "vvcurveto",
                -30, -40, -60, -40, -100, 0, 0, -10, "rcurveline",
                -100, 0, -100, 50, -60, 60, -40, 80, "rlinecurve",
                -40, 0, 0, 40, "rlineto", 80, -100, 120, -80, 150, "vhcurveto", "endchar")
    g["acute"] = t2(200, 750, "rmoveto", 100, 100, 50, -30, -120, -90, "rlineto", "endchar")
    g["Aacute"] = t2(0, 50, 65, 194, "endchar")                                                 # A, acute moved 50 right
    # flex, hflex, hflex1, flex1; and the arithmetic
    g["flexy"] = t2(100, 100, "rmoveto", 100, 50, 100, 0, 100, -50, 100, -50, 100, 0, 100, 50, 50, "flex",
                    0, 100, "rlineto", -100, -100, 50, -100, -100, 0, -100, "hflex",
                    0, 100, "rlineto", 100, 10, 100, 20, 100, 100, -20, 100, -10, "hflex1",
                    0, 100, "rlineto", -100, 10, -100, 20, -100, 0, -100, -20, -100, -10, 3, "flex1",
                    3, 4, "add", 2, "mul", 7, "sub", 7, 2, "div", "exch", "drop", 0, "rlineto", "endchar")
    return g

def make_cff(out):
    g = cff_glyphs()
    order = [".notdef", "square", "O", "A", "S", "acute", "Aacute", "flexy"]
    widths = {".notdef": None, "square": -100, "O": 100, "A": 100}
    strings = []
    sids = [sid(n, strings) for n in order[1:]]
    lsubrs = [t2(250, 600, "rlineto", 250, -600, "rlineto", -500, 0, "rlineto", "return")]          # bias 107: called as -107
    gsubrs = [t2(150, 200, "rmoveto", 200, 0, "rlineto", -100, 250, "rlineto", "return")]
    # the A program calls local 0 as (0 - 107) and global 0 as (-107): fix the numbers
    g["A"] = t2(100, 100, 0, "rmoveto", -107, "callsubr", -107, "callgsubr", "endchar")
    g["O"] = t2(100) + g["O"]                                                                        # width 700: odd count at hstemhm
    cs = [g[n] for n in order]
    charset = b"\0" + b"".join(struct.pack(">H", s) for s in sids)                                 # format 0
    codes = [0, 115, 79, 65, 83, 194, 193, 102]                                                     # format 0, a supplement too
    enc = bytes([0x80, len(order) - 1]) + bytes(codes[1:]) + bytes([1, 97]) + struct.pack(">H", sid("square", strings))
    priv = lambda off: dict_([(19, [off]), (20, [500]), (21, [600])])
    p0 = priv(0)
    private = priv(len(p0))
    name = index([b"RasterTestCFF"])
    def top(cso, cho, eno, pro):
        return dict_([((12, 7), [0.001, 0.0, 0.0, 0.001, 0.0, 0.0]), (15, [cho]), (16, [eno]), (17, [cso]), (18, [len(private), pro])])
    hdr = bytes([1, 0, 4, 4])
    t = top(0, 0, 0, 0)
    base = len(hdr) + len(name) + len(index([t])) + len(index(strings and [s.encode() for s in strings])) + len(index(gsubrs))
    cho = base; eno = cho + len(charset); cso = eno + len(enc); pro = cso + len(index(cs))
    t = top(cso, cho, eno, pro)
    data = hdr + name + index([t]) + index([s.encode() for s in strings]) + index(gsubrs) + charset + enc + index(cs) + private + index(lsubrs)
    assert len(data) == pro + len(private) + len(index(lsubrs))
    open(out, "wb").write(data)

def make_cid(out):
    # glyphs 0..5; 1-2 in FD 0, 3-5 in FD 1 (FDSelect format 3); CIDs 0, 100-102, 200-201 (charset format 2)
    sq = t2(100, 0, "rmoveto", 0, "callsubr", "endchar")      # local subr 0 (bias 107: call -107)
    sq = t2(100, 0, "rmoveto", -107, "callsubr", "endchar")
    cs = [t2(0, 0, "rmoveto", 500, 500, -500, "hlineto", "endchar"), sq, t2(50, 50, "rmoveto", -107, "callsubr", "endchar"),
          sq, t2(200, 0, "rmoveto", -107, "callsubr", "endchar"), t2(100, 100, 100, "rmoveto", -107, "callsubr", "endchar")]
    sub0 = [t2(400, 0, "rlineto", 0, 400, "rlineto", -400, 0, "rlineto", "return")]              # FD 0: a square
    sub1 = [t2(400, 0, "rlineto", -200, 500, "rlineto", "return")]                                 # FD 1: a triangle
    strings = [b"Adobe", b"Identity", b"FD0", b"FD1"]
    charset = bytes([2]) + struct.pack(">HH", 100, 1) + struct.pack(">HH", 200, 2)
    fdsel = bytes([3]) + struct.pack(">H", 2) + struct.pack(">HB", 0, 0) + struct.pack(">HB", 3, 1) + struct.pack(">H", 6)
    privs = [dict_([(19, [0]), (20, [500]), (21, [500])]) for _ in range(2)]
    privs = [dict_([(19, [len(privs[0])]), (20, [500]), (21, [500])]) for _ in range(2)]
    hdr = bytes([1, 0, 4, 4]); name = index([b"RasterTestCID"])
    def top(cso, cho, fda, fds):
        return dict_([((12, 30), [391, 392, 0]), ((12, 7), [0.001, 0.0, 0.0, 0.001, 0.0, 0.0]), (15, [cho]), (17, [cso]),
                      ((12, 36), [fda]), ((12, 37), [fds]), ((12, 34), [300])])
    def fdarr(p0, p1):
        return index([dict_([((12, 38), [393]), (18, [len(privs[0]), p0])]), dict_([((12, 38), [394]), (18, [len(privs[1]), p1])])])
    t = top(0, 0, 0, 0)
    base = len(hdr) + len(name) + len(index([t])) + len(index(strings)) + len(index([]))
    cho = base; fds = cho + len(charset); cso = fds + len(fdsel); fda = cso + len(index(cs))
    p0 = fda + len(fdarr(0, 0)); s0 = p0 + len(privs[0]); p1 = s0 + len(index(sub0)); s1 = p1 + len(privs[1])
    data = (hdr + name + index([top(cso, cho, fda, fds)]) + index(strings) + index([]) + charset + fdsel + index(cs)
            + fdarr(p0, p1) + privs[0] + index(sub0) + privs[1] + index(sub1))
    open(out, "wb").write(data)

# ---- Type 1 by hand ------------------------------------------------------------
OPS1 = {"hstem": 1, "vstem": 3, "vmoveto": 4, "rlineto": 5, "hlineto": 6, "vlineto": 7, "rrcurveto": 8, "closepath": 9,
        "callsubr": 10, "return": 11, "hsbw": 13, "endchar": 14, "rmoveto": 21, "hmoveto": 22, "vhcurveto": 30,
        "hvcurveto": 31, "dotsection": (12, 0), "vstem3": (12, 1), "hstem3": (12, 2), "seac": (12, 6), "sbw": (12, 7),
        "div": (12, 12), "callothersubr": (12, 16), "pop": (12, 17), "setcurrentpoint": (12, 33)}

def t1num(v):
    if -107 <= v <= 107: return bytes([v + 139])
    if 108 <= v <= 1131: v -= 108; return bytes([(v >> 8) + 247, v & 255])
    if -1131 <= v <= -108: v = -v - 108; return bytes([(v >> 8) + 251, v & 255])
    return bytes([255]) + struct.pack(">i", v)

def t1(*prog):
    out = b""
    for x in prog:
        if isinstance(x, str): o = OPS1[x]; out += bytes(o if isinstance(o, tuple) else (o,))
        else: out += t1num(x)
    return out

def crypt(data, r):
    out = bytearray()
    for p in data:
        c = p ^ (r >> 8); r = ((c + r) * 52845 + 22719) & 0xFFFF; out.append(c)
    return bytes(out)

def make_t1(out_pfa, out_pfb):
    rnd = random.Random(7)
    subrs = [t1(3, 0, "callothersubr", "pop", "pop", "setcurrentpoint", "return"),
             t1(0, 1, "callothersubr", "return"),
             t1(0, 2, "callothersubr", "return"),
             t1("return"),
             t1(50, 600, "hstem", 100, 50, "vstem", "return"),                                 # new hints
             t1(250, 600, "rlineto", 250, -600, "rlineto", "closepath", "return")]              # part of A
    g = {
        ".notdef": t1(0, 500, "hsbw", "endchar"),
        "square": t1(100, 600, "hsbw", 0, 0, "rmoveto", 500, "hlineto", 500, "vlineto", -500, "hlineto", "closepath", "endchar"),
        # O: curves, a hint replacement in the middle
        "O": t1(0, 700, "hsbw", 50, 600, "hstem", 350, 50, "rmoveto", 166, 0, 134, 134, 0, 166, "rrcurveto",
                0, 166, -134, 134, -166, 0, "rrcurveto", 4, 1, 3, "callothersubr", "pop", "callsubr",
                -166, -134, -134, -166, "hvcurveto", -166, 134, -134, 166, "vhcurveto", "closepath",
                0, 150, "rmoveto", -83, 0, -67, 67, 0, 83, "rrcurveto", 83, 67, 67, 83, "vhcurveto",
                83, 0, 67, -67, 0, -83, "rrcurveto", -83, -67, -67, -83, "hvcurveto", "closepath", "endchar"),
        # A: side bearing 100, the outer triangle from subr 5, the hole by hand
        "A": t1(100, 700, "hsbw", 0, 0, "rmoveto", 5, "callsubr", 150, 200, "rmoveto", 200, "hlineto", -100, 250, "rlineto", "closepath", "endchar"),
        "S": t1(0, 700, "hsbw", 600, 600, "rmoveto", -100, -200, 50, -150, "hvcurveto", -80, -100, -150, -50, "vhcurveto",
                -150, -200, -50, -100, 100, -150, "rrcurveto", 100, 0, "rlineto", 0, 30, 40, 60, 40, 100, "rrcurveto", "closepath", "endchar"),
        "acute": t1(150, 400, "hsbw", 50, 750, "rmoveto", 100, 100, "rlineto", 50, -30, "rlineto", -120, -90, "rlineto", "closepath", "endchar"),
        # Aacute: the accent's side bearing 150, placed 50 right of where its own would put it
        "Aacute": t1(100, 700, "hsbw", 150, 200, 0, 65, 194, "seac"),
        # flex (subrs 0-2) and div, a large number among them
        "flexy": t1(0, 800, "hsbw", 100, 100, "rmoveto", 1, "callsubr",
                    0, 0, "rmoveto", 2, "callsubr",                     # the reference point (at the current point)
                    100, 50, "rmoveto", 2, "callsubr", 100, 0, "rmoveto", 2, "callsubr", 100, -50, "rmoveto", 2, "callsubr",
                    100, -50, "rmoveto", 2, "callsubr", 100, 0, "rmoveto", 2, "callsubr", 100, 50, "rmoveto", 2, "callsubr",
                    50, 700, 100, 0, "callsubr",
                    0, 1234567, 1000, "div", "rlineto", -600, 0, "rlineto", "closepath", "endchar"),
    }
    order = [".notdef", "square", "O", "A", "S", "acute", "Aacute", "flexy"]
    enc = {65: "A", 79: "O", 83: "S", 115: "square", 193: "Aacute", 194: "acute", 102: "flexy"}
    clear = ("%!PS-AdobeFont-1.0: RasterTestT1 001.000\n11 dict begin\n"
             "/FontInfo 2 dict dup begin /FullName (Raster Test T1) readonly def /FamilyName (RasterTestT1) readonly def end readonly def\n"
             "/FontName /RasterTestT1 def\n/Encoding 256 array\n0 1 255 {1 index exch /.notdef put} for\n"
             + "".join("dup %d /%s put\n" % (c, n) for c, n in sorted(enc.items())) +
             "readonly def\n/PaintType 0 def\n/FontType 1 def\n/FontMatrix [0.001 0 0 0.001 0 0] readonly def\n"
             "/FontBBox {-100 -200 1000 1000} readonly def\ncurrentdict end\ncurrentfile eexec\n").encode()
    def cs(b): return crypt(bytes(rnd.getrandbits(8) for _ in range(4)) + b, 4330)
    priv = (b"dup /Private 9 dict dup begin\n/RD {string currentfile exch readstring pop} executeonly def\n"
            b"/ND {noaccess def} executeonly def\n/NP {noaccess put} executeonly def\n/MinFeature {16 16} def\n"
            b"/password 5839 def\n/BlueValues [-15 0 700 715] def\n/lenIV 4 def\n"
            b"/OtherSubrs [ {} {} {} {pop 3} ] noaccess def\n"
            b"/Subrs %d array\n" % len(subrs))
    for i, s in enumerate(subrs):
        e = cs(s); priv += b"dup %d %d RD " % (i, len(e)) + e + b" NP\n"
    priv += b"ND\n2 index /CharStrings %d dict dup begin\n" % len(order)
    for n in order:
        e = cs(g[n]); priv += b"/%s %d -| " % (n.encode(), len(e)) + e + b" |-\n"
    priv += b"end\nend\nreadonly put\nnoaccess put\ndup /FontName get exch definefont pop\nmark currentfile closefile\n"
    enc_b = crypt(bytes(rnd.getrandbits(8) for _ in range(4)) + priv, 55665)
    trailer = (("0" * 64 + "\n") * 8 + "cleartomark\n").encode()
    hexed = b"\n".join(enc_b[i:i + 32].hex().encode() for i in range(0, len(enc_b), 32)) + b"\n"
    open(out_pfa, "wb").write(clear + hexed + trailer)
    seg = lambda t, b: bytes([0x80, t]) + struct.pack("<I", len(b)) + b
    open(out_pfb, "wb").write(seg(1, clear) + seg(2, enc_b[:100]) + seg(2, enc_b[100:]) + seg(1, trailer) + b"\x80\x03")

def make_bench(out):
    """Glyphs 1..60: a blob of 16 curves round a counter of 8, or a bowl and a stem."""
    import math
    from fontTools.fontBuilder import FontBuilder
    from fontTools.pens.ttGlyphPen import TTGlyphPen
    rnd = random.Random(3)
    order = [".notdef"] + ["g%d" % i for i in range(1, 61)]
    fb = FontBuilder(2048, isTTF=True)
    fb.setupGlyphOrder(order)
    fb.setupCharacterMap({0x21 + i: "g%d" % (i + 1) for i in range(60)})
    def ring(p, cx, cy, rx, ry, n, rev):
        pts = []
        for i in range(n):
            a = 2 * math.pi * i / n * (-1 if rev else 1)
            k = 1 + 0.15 * (rnd.random() - 0.5)
            pts.append((round(cx + rx * k * math.cos(a)), round(cy + ry * k * math.sin(a))))
        on = [((pts[i][0] + pts[i - 1][0]) // 2, (pts[i][1] + pts[i - 1][1]) // 2) for i in range(n)]
        p.moveTo(on[0])
        for i in range(n): p.qCurveTo(pts[i], on[(i + 1) % n])
        p.closePath()
    g = {}
    p = TTGlyphPen(None); p.moveTo((100, 0)); p.lineTo((100, 1400)); p.lineTo((900, 1400)); p.lineTo((900, 0)); p.closePath()
    g[".notdef"] = p.glyph()
    for i in range(1, 61):
        p = TTGlyphPen(None)
        w = 500 + rnd.randrange(400)
        ring(p, 50 + w // 2, 500, w // 2, 500, 16, True)                      # outer clockwise
        if i % 2: ring(p, 50 + w // 2, 500, w // 4, 300, 8, False)            # a counter
        else:
            x = 50 + w + 20
            p.moveTo((x, 0)); p.lineTo((x, 1450)); p.lineTo((x + 180, 1450)); p.lineTo((x + 180, 0)); p.closePath()
        g["g%d" % i] = p.glyph()
    fb.setupGlyf(g)
    gl = fb.font["glyf"]
    m = {}
    for n in order:
        gl[n].recalcBounds(gl)
        m[n] = (getattr(gl[n], "xMax", 0) + 120, getattr(gl[n], "xMin", 0))
    fb.setupHorizontalMetrics(m)
    fb.setupHorizontalHeader(ascent=1800, descent=-400)
    fb.setupNameTable({"familyName": "RasterBench", "styleName": "Regular"})
    fb.setupOS2(); fb.setupPost()
    fb.font.save(out)

def main():
    out = sys.argv[1]
    os.makedirs(out, exist_ok=True)
    make_tt(os.path.join(out, "tt.ttf"), False)
    make_tt(os.path.join(out, "ttsub.ttf"), True)
    make_cff(os.path.join(out, "cff.cff"))
    make_cid(os.path.join(out, "cid.cff"))
    make_t1(os.path.join(out, "t1.pfa"), os.path.join(out, "t1.pfb"))
    make_bench(os.path.join(out, "bench.ttf"))
    print("ok (fonts in %s)" % out)

if __name__ == "__main__":
    main()
