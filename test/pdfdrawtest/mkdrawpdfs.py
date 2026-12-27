#!/usr/bin/env python3
"""mkdrawpdfs.py -- PDFs that draw, for the renderer's test (pagecompare.py).

    mkdrawpdfs.py DIR

Writes, with pdftest's small writer (test/pdftest/mkpdfs.py) and the
raster test's fonts (test/rastertest/mkfonts.py, made into DIR/fonts):
  paths.pdf   fills by both rules, strokes (caps, joins, dashes, thin),
              curves, every colour operator, a turned rectangle
  clip.pdf    rectangle, circle, even-odd and nested clips, text as a clip
  xforms.pdf  a form drawn three times, one inside another
  images.pdf  gray, RGB, Indexed, 1-bit, a stencil mask, JPEG gray and
              colour, CMYK, a soft mask, an inline image, a turned one,
              a JPEG 2000 stand-in (drawn as a gray box)
  fonts.pdf   TrueType, CID TrueType (Identity and a map), CFF, OpenType
              CFF, CID-keyed CFF, Type 1 (its own encoding and
              Differences), Type 3 (paths and image masks), render modes,
              spacing, rise, scaling, TJ
  std14.pdf   Helvetica and Times not carried (FLOPOS letters here)
  shade.pdf   a gradient, a gradient pattern, a tiling pattern
  rotate.pdf  /Rotate 90 and a crop box
  canvas.pdf  pages drawn as a browser prints them, far down one tall
              canvas (moves past 32767), a transparency group at 10%,
              and big pictures (1200x900, 2 MB packed) that fit owl's
              memory only just; pagecompare.py also draws it at owl's memory
  book.pdf    three pages written here in PostScript and made a PDF by
              Ghostscript, if it is installed: real letters (its own
              fonts, embedded as CFF subsets), a table, a picture, a
              gradient
"""
import io, math, os, random, struct, subprocess, sys, zlib

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.join(ROOT, "test", "pdftest"))
from mkpdfs import Doc, Stream, Name, Ref                       # noqa: E402

def page_doc(pages, res, mediabox=(0, 0, 612, 792), extra=None):
    d = Doc()
    cat = d.reserve(); tree = d.reserve()
    r = res(d) if callable(res) else res
    kids = []
    for i, c in enumerate(pages):
        if os.environ.get("PDFDRAW_PLAIN"): cs = d.add(Stream({}, c.encode("latin-1")))     # for the fuzzer: operators as text
        else: cs = d.add(Stream({"Filter": Name("FlateDecode")}, zlib.compress(c.encode("latin-1"))))
        pg = {"Type": Name("Page"), "Parent": tree, "Contents": cs, "Resources": r}
        if extra: extra(d, pg, i)
        kids.append(d.add(pg))
    d.objs[tree.n] = {"Type": Name("Pages"), "Kids": kids, "Count": len(kids), "MediaBox": list(mediabox)}
    d.objs[cat.n] = {"Type": Name("Catalog"), "Pages": tree}
    return d.save(cat)

def circle(cx, cy, r):
    k = 0.5523 * r
    return ("%g %g m %g %g %g %g %g %g c %g %g %g %g %g %g c %g %g %g %g %g %g c %g %g %g %g %g %g c h "
            % (cx + r, cy, cx + r, cy + k, cx + k, cy + r, cx, cy + r, cx - k, cy + r, cx - r, cy + k, cx - r, cy,
               cx - r, cy - k, cx - k, cy - r, cx, cy - r, cx + k, cy - r, cx + r, cy - k, cx + r, cy))

def star(x, y, s):
    return "%g %g m %g %g l %g %g l %g %g l %g %g l h " % (x, y, x + 0.33 * s, y + s, x + 0.66 * s, y, x - 0.15 * s, y + 0.6 * s, x + 0.8 * s, y + 0.6 * s)

# ---- paths -----------------------------------------------------------------------
def paths():
    c = "q 0.2 g 50 700 200 50 re f Q\n"
    c += "1 0 0 RG 4 w 300 700 m 550 760 l S\n"
    c += "0 0 1 rg 300 600 m 350 690 450 690 500 600 c h f\n"
    c += "0.5 g " + star(80, 420, 160) + "f\n"
    c += "0.5 g " + star(330, 420, 160) + "f*\n"
    for i, cap in enumerate((0, 1, 2)):
        c += "0 g 14 w %d J 80 %d m 230 %d l S\n" % (cap, 340 - 30 * i, 340 - 30 * i)
    for i, j in enumerate((0, 1, 2)):
        c += "0.3 g 10 w %d j 0 J %d 200 m %d 260 l %d 200 l S\n" % (j, 300 + 90 * i, 330 + 90 * i, 360 + 90 * i)
    c += "0 G 2 w [6 3] 0 d 60 170 m 280 170 l S [12 4 2 4] 3 d 60 155 m 280 155 l S [] 0 d\n"
    c += "0.1 0.5 0 0.2 k 300 100 100 60 re f 0 0.3 0.8 0 K 3 w 420 100 100 60 re S\n"
    c += "q 0.866 0.5 -0.5 0.866 480 30 cm 0.3 g 0 0 80 40 re f Q\n"
    c += "0.1 w 0 G 50 60 m 550 60 l S 0.5 w 50 50 m 550 50 l S\n"
    c += "0.7 g 0 G 3 w 60 80 100 50 re B 200 80 m 260 130 l 220 80 l b* 1 w 0.4 G 400 600 m 450 650 l 500 600 l s\n"
    c += "0 g 1 w 2 M 0 j 520 300 m 560 330 l 520 340 l S\n"
    return page_doc([c], {})

def clip(fontres):
    c = "q 100 560 200 150 re W n 0.3 g 50 500 300 300 re f Q\n"
    c += "q " + circle(450, 620, 90) + "W n 0 0 1 rg 350 520 200 200 re f 1 g 0 G 4 w 360 530 m 540 710 l S Q\n"
    c += "q " + star(80, 300, 200) + "W* n 0.5 g 50 280 300 230 re f Q\n"
    c += "q " + circle(450, 380, 100) + "W n q 400 300 200 200 re W n 0.2 g 300 250 300 300 re f Q 0.7 g 300 250 80 300 re f Q\n"
    c += "BT /F1 80 Tf 7 Tr 60 120 Td (!\"#$%) Tj ET 0.25 g 40 100 520 120 re f\n"
    return page_doc([c], fontres)

def forms():
    def res(d):
        fm1 = d.add(Stream({"Type": Name("XObject"), "Subtype": Name("Form"), "BBox": [0, 0, 100, 100],
                            "Resources": {}}, (circle(50, 50, 40) + "0.4 g f 0 G 3 w 10 10 m 90 90 l S").encode()))
        fm2 = d.add(Stream({"Type": Name("XObject"), "Subtype": Name("Form"), "BBox": [0, 0, 200, 200],
                            "Matrix": [0.5, 0, 0, 0.5, 20, 20], "Resources": {"XObject": {"A": fm1}}},
                           b"0.8 g 0 0 200 200 re f /A Do q 1 0 0 1 100 100 cm /A Do Q"))
        return {"XObject": {"Fm1": fm1, "Fm2": fm2}}
    c = "q 1 0 0 1 50 600 cm /Fm1 Do Q q 2 0 0 2 200 550 cm /Fm1 Do Q q 0.7 0.7 -0.7 0.7 480 600 cm /Fm1 Do Q\n"
    c += "q 2 0 0 2 100 100 cm /Fm2 Do Q\n"
    return page_doc([c], res)

# ---- images ------------------------------------------------------------------------
def jpeg(img, **kw):
    b = io.BytesIO(); img.save(b, "JPEG", **kw); return b.getvalue()

def images():
    from PIL import Image
    W, H = 64, 48
    gray = bytes((x * 4 + y * 2) & 255 for y in range(H) for x in range(W))
    rgb = bytes(v for y in range(H) for x in range(W) for v in ((x * 4) & 255, (y * 5) & 255, ((x ^ y) * 4) & 255))
    idx4 = bytes(((x // 4 + y // 4) % 16) << 4 | ((x // 4 + 1 + y // 4) % 16) for y in range(H) for x in range(0, W, 2))
    pal = bytes(v for i in range(16) for v in (i * 16, 255 - i * 16, (i * 37) & 255))
    bits = bytes(sum((((x // 8 + y // 8) & 1) << (7 - b)) for b, x in ((b, X + b) for b in range(8))) for y in range(H) for X in range(0, W, 8))
    cmyk = bytes(v for y in range(H) for x in range(W) for v in ((x * 4) & 255, 0, (y * 5) & 255, 40))
    alpha = bytes(min(255, int(255 * math.hypot(x - 32, y - 24) / 30)) for y in range(H) for x in range(W))
    pic = Image.new("RGB", (160, 120))
    pic.putdata([(int(127 + 120 * math.sin(x / 9.0)), int(127 + 120 * math.cos(y / 7.0)), (x * y) & 255) for y in range(120) for x in range(160)])
    def res(d):
        def im(cs, bpc, data, **kw):
            dd = {"Type": Name("XObject"), "Subtype": Name("Image"), "Width": kw.pop("w", W), "Height": kw.pop("h", H),
                  "BitsPerComponent": bpc, "Filter": Name("FlateDecode")}
            if cs is not None: dd["ColorSpace"] = cs
            dd.update(kw)
            return d.add(Stream(dd, zlib.compress(data)))
        sm = im(Name("DeviceGray"), 8, alpha)
        x = {
            "Gray": im(Name("DeviceGray"), 8, gray),
            "Rgb": im(Name("DeviceRGB"), 8, rgb),
            "Idx": im([Name("Indexed"), Name("DeviceRGB"), 15, pal], 4, idx4),
            "Bit": im(Name("DeviceGray"), 1, bits, Decode=[1, 0]),
            "Mask": im(None, 1, bits, ImageMask=True),
            "Cmyk": im(Name("DeviceCMYK"), 8, cmyk),
            "Soft": im(Name("DeviceRGB"), 8, rgb, SMask=sm),
        }
        x["JGray"] = d.add(Stream({"Type": Name("XObject"), "Subtype": Name("Image"), "Width": 160, "Height": 120,
                                   "BitsPerComponent": 8, "ColorSpace": Name("DeviceGray"), "Filter": Name("DCTDecode")},
                                  jpeg(pic.convert("L"), quality=85)))
        x["JRgb"] = d.add(Stream({"Type": Name("XObject"), "Subtype": Name("Image"), "Width": 160, "Height": 120,
                                  "BitsPerComponent": 8, "ColorSpace": Name("DeviceRGB"), "Filter": Name("DCTDecode")},
                                 jpeg(pic, quality=85, subsampling=2)))
        x["Jpx"] = d.add(Stream({"Type": Name("XObject"), "Subtype": Name("Image"), "Width": 50, "Height": 50,
                                 "BitsPerComponent": 8, "ColorSpace": Name("DeviceGray"), "Filter": Name("JPXDecode")}, b"\0" * 100))
        return {"XObject": x}
    c = ""
    spots = ["Gray", "Rgb", "Idx", "Bit", "Cmyk", "Soft", "JGray", "JRgb", "Jpx"]
    for i, n in enumerate(spots):
        x, y = 40 + (i % 3) * 190, 600 - (i // 3) * 150
        c += "0.85 g %d %d 160 120 re f q 160 0 0 120 %d %d cm /%s Do Q\n" % (x, y, x, y, n)
    c += "1 0 0 rg q 128 0 0 96 40 60 cm /Mask Do Q\n"
    hexdata = bytes((x * 16) & 255 for y in range(16) for x in range(16)).hex()
    c += "q 96 0 0 96 230 60 cm BI /W 16 /H 16 /CS /G /BPC 8 /F /AHx ID " + hexdata + "> EI Q\n"
    c += "q 69.3 40 -40 69.3 470 60 cm /JRgb Do Q\n"
    return page_doc([c], res)

# ---- fonts -------------------------------------------------------------------------
def fonts_dir(d):
    f = os.path.join(d, "fonts")
    if not os.path.exists(os.path.join(f, "bench.ttf")):
        subprocess.run([sys.executable, os.path.join(ROOT, "test", "rastertest", "mkfonts.py"), f], check=True, capture_output=True)
    return f

def bench_cff(path):
    """bench.ttf's glyphs as a CFF font (and the OpenType file holding it)."""
    from fontTools.ttLib import TTFont
    from fontTools.fontBuilder import FontBuilder
    from fontTools.pens.t2CharStringPen import T2CharStringPen
    tt = TTFont(path)
    order = tt.getGlyphOrder()
    gs = tt.getGlyphSet()
    cs = {}
    scale = 1000 / tt["head"].unitsPerEm
    from fontTools.pens.transformPen import TransformPen
    widths = {}
    for n in order:
        w = round(tt["hmtx"][n][0] * scale)
        p = T2CharStringPen(w, None)
        gs[n].draw(TransformPen(p, (scale, 0, 0, scale, 0, 0)))
        cs[n] = p.getCharString()
        widths[n] = w
    fb = FontBuilder(1000, isTTF=False)
    fb.setupGlyphOrder(order)
    fb.setupCharacterMap({0x21 + i: "g%d" % (i + 1) for i in range(60)})
    fb.setupCFF("BenchCFF", {"FullName": "Bench CFF"}, cs, {})
    fb.setupHorizontalMetrics({n: (widths[n], 0) for n in order})
    fb.setupHorizontalHeader(ascent=900, descent=-200)
    fb.setupNameTable({"familyName": "BenchCFF", "styleName": "Regular"})
    fb.setupOS2(); fb.setupPost()
    b = io.BytesIO(); fb.font.save(b)
    otf = b.getvalue()
    t = TTFont(io.BytesIO(otf))
    raw = t.reader["CFF "]
    return otf, raw, widths, order

def pfb_parts(data):
    out, lens = b"", []
    i = 0
    while i + 6 <= len(data) and data[i] == 0x80 and data[i + 1] in (1, 2):
        n = struct.unpack("<I", data[i + 2:i + 6])[0]
        out += data[i + 6:i + 6 + n]; lens.append(n); i += 6 + n
    while len(lens) < 3: lens.append(0)
    return out, lens

def fonts(d0):
    fd = fonts_dir(d0)
    from fontTools.ttLib import TTFont
    bench = open(os.path.join(fd, "bench.ttf"), "rb").read()
    tt = TTFont(os.path.join(fd, "bench.ttf"))
    upm = tt["head"].unitsPerEm
    bw = [round(tt["hmtx"]["g%d" % (i + 1)][0] * 1000 / upm) for i in range(60)]
    otf, cff, cw, order = bench_cff(os.path.join(fd, "bench.ttf"))
    t1, lens = pfb_parts(open(os.path.join(fd, "t1.pfb"), "rb").read())
    cid = open(os.path.join(fd, "cid.cff"), "rb").read()
    def res(d):
        def desc(name, ff, key, flags=32):
            return d.add({"Type": Name("FontDescriptor"), "FontName": Name(name), "Flags": flags, "FontBBox": [0, -200, 1000, 900],
                          "ItalicAngle": 0, "Ascent": 900, "Descent": -200, "CapHeight": 700, "StemV": 80, key: ff})
        ttf = d.add(Stream({"Length1": len(bench)}, bench))
        F = {}
        F["TT"] = d.add({"Type": Name("Font"), "Subtype": Name("TrueType"), "BaseFont": Name("Bench"), "FirstChar": 33, "LastChar": 92,
                         "Widths": bw, "Encoding": Name("WinAnsiEncoding"), "FontDescriptor": desc("Bench", ttf, "FontFile2")})
        gidmap = bytearray(2 * 300)
        for g in range(1, 61): gidmap[2 * (g + 100)] = 0; gidmap[2 * (g + 100) + 1] = g
        def cidfont(sub, base, ff, key, cidmap, w, extra=None):
            df = {"Type": Name("Font"), "Subtype": Name(sub), "BaseFont": Name(base),
                  "CIDSystemInfo": {"Registry": "Adobe", "Ordering": "Identity", "Supplement": 0},
                  "FontDescriptor": desc(base, ff, key, 4), "DW": 1000, "W": w}
            if cidmap is not None: df["CIDToGIDMap"] = cidmap
            return d.add({"Type": Name("Font"), "Subtype": Name("Type0"), "BaseFont": Name(base), "Encoding": Name("Identity-H"),
                          "DescendantFonts": [d.add(df)]})
        F["CT"] = cidfont("CIDFontType2", "BenchCID", ttf, "FontFile2", Name("Identity"), [1, bw])
        F["CM"] = cidfont("CIDFontType2", "BenchMap", ttf, "FontFile2", d.add(Stream({}, bytes(gidmap))), [101, bw])
        cffs = d.add(Stream({"Subtype": Name("Type1C")}, cff))
        F["CF"] = d.add({"Type": Name("Font"), "Subtype": Name("Type1"), "BaseFont": Name("BenchCFF"), "FirstChar": 33, "LastChar": 92,
                         "Widths": [cw["g%d" % (i + 1)] for i in range(60)],
                         "Encoding": {"Type": Name("Encoding"), "Differences": [33] + [Name("g%d" % (i + 1)) for i in range(60)]},
                         "FontDescriptor": desc("BenchCFF", cffs, "FontFile3", 4)})
        otfs = d.add(Stream({"Subtype": Name("OpenType")}, otf))
        F["OT"] = d.add({"Type": Name("Font"), "Subtype": Name("Type1"), "BaseFont": Name("BenchOTF"), "FirstChar": 33, "LastChar": 92,
                         "Widths": [cw["g%d" % (i + 1)] for i in range(60)],
                         "Encoding": {"Type": Name("Encoding"), "Differences": [33] + [Name("g%d" % (i + 1)) for i in range(60)]},
                         "FontDescriptor": desc("BenchOTF", otfs, "FontFile3", 4)})
        cids = d.add(Stream({"Subtype": Name("CIDFontType0C")}, cid))
        F["CC"] = cidfont("CIDFontType0", "CidTest", cids, "FontFile3", None, [100, [600, 600, 600], 200, [600, 600]])
        t1s = d.add(Stream({"Length1": lens[0], "Length2": lens[1], "Length3": lens[2]}, t1))
        t1w = {65: 700, 79: 700, 83: 700, 115: 600, 193: 700, 194: 400, 102: 800}
        F["T1"] = d.add({"Type": Name("Font"), "Subtype": Name("Type1"), "BaseFont": Name("RasterTestT1"), "FirstChar": 0, "LastChar": 255,
                         "Widths": [t1w.get(i, 0) for i in range(256)], "FontDescriptor": desc("RasterTestT1", t1s, "FontFile", 4)})
        F["TD"] = d.add({"Type": Name("Font"), "Subtype": Name("Type1"), "BaseFont": Name("RasterTestT1"), "FirstChar": 49, "LastChar": 52,
                         "Widths": [700, 700, 700, 600],
                         "Encoding": {"Type": Name("Encoding"), "Differences": [49, Name("A"), Name("O"), Name("S"), Name("square")]},
                         "FontDescriptor": desc("RasterTestT1", t1s, "FontFile", 4)})
        # Type 3: a square, a triangle, and an image mask glyph (an inline image)
        mask = bytes([0b00111100, 0b01111110, 0b11100111, 0b11000011, 0b11000011, 0b11100111, 0b01111110, 0b00111100])
        procs = {"sq": d.add(Stream({}, b"800 0 0 0 700 700 d1 50 0 600 700 re f")),
                 "tri": d.add(Stream({}, b"800 0 0 0 700 700 d1 0 0 m 700 0 l 350 700 l h f")),
                 "img": d.add(Stream({}, b"800 0 0 0 700 700 d1 q 700 0 0 700 50 0 cm BI /IM true /W 8 /H 8 /BPC 1 ID " + mask + b" EI Q"))}
        F["T3"] = d.add({"Type": Name("Font"), "Subtype": Name("Type3"), "FontBBox": [0, 0, 800, 800], "FontMatrix": [0.001, 0, 0, 0.001, 0, 0],
                         "CharProcs": procs, "Encoding": {"Type": Name("Encoding"), "Differences": [65, Name("sq"), Name("tri"), Name("img")]},
                         "FirstChar": 65, "LastChar": 67, "Widths": [800, 800, 800], "Resources": {}})
        return {"Font": F}
    s = "!\"#$%&'()*+,-./0123456789:;<=>?"
    def hx(codes, n=2): return "<" + "".join("%0*X" % (2 * n, c) for c in codes) + ">"
    def esc(t): return t.replace("\\", "\\\\").replace("(", "\\(").replace(")", "\\)")
    c = "BT 0 g\n"
    c += "/TT 20 Tf 40 740 Td (%s) Tj\n" % esc(s)
    c += "/CT 20 Tf 0 -40 Td %s Tj\n" % hx([ord(ch) - 32 for ch in s])
    c += "/CM 20 Tf 0 -40 Td %s Tj\n" % hx([ord(ch) - 32 + 100 for ch in s])
    c += "/CF 20 Tf 0 -40 Td (%s) Tj\n" % esc(s)
    c += "/OT 20 Tf 0 -40 Td (%s) Tj\n" % esc(s)
    c += "/CC 40 Tf 0 -50 Td %s Tj\n" % hx([100, 101, 102, 200, 201, 100])
    c += "/T1 40 Tf 0 -50 Td (AOSsfAO\\301) Tj\n"
    c += "/TD 40 Tf 0 -50 Td (1234) Tj\n"
    c += "/T3 30 Tf 0 -45 Td (ABCABC) Tj\n"
    c += "/TT 24 Tf 0 -45 Td 1 Tr 0.5 w (!#%') Tj 2 Tr 0.5 g 1 0 0 RG (!#%') Tj 0 Tr 0 g\n"
    c += "0 -40 Td 3 Tc (!#%') Tj 0 Tc 150 Tz (!#%') Tj 100 Tz\n"
    c += "0 -40 Td [(!#) -500 (%') 300 (+-)] TJ 5 Ts (12) Tj 0 Ts\n"
    c += "/TT 14 Tf 16 TL 0 -30 Td (!!##%%) Tj T* (''++) Tj (--//) ' 2 1 (3456) \"\n"
    c += "ET\n"
    c += "BT /TT 30 Tf 0.6 0.8 -0.8 0.6 420 200 Tm (!#%') Tj ET\n"
    return page_doc([c], res)

def std14():
    def res(d):
        return {"Font": {"H": d.add({"Type": Name("Font"), "Subtype": Name("Type1"), "BaseFont": Name("Helvetica"), "Encoding": Name("WinAnsiEncoding")}),
                         "T": d.add({"Type": Name("Font"), "Subtype": Name("Type1"), "BaseFont": Name("Times-Bold")})}}
    c = "BT /H 24 Tf 50 700 Td (Hello, world: the standard fonts.) Tj /T 18 Tf 0 -40 Td (Times Bold, not carried in the file.) Tj ET"
    return page_doc([c], res)

def shade():
    def res(d):
        fn = {"FunctionType": 2, "Domain": [0, 1], "C0": [1, 0, 0], "C1": [0, 0, 1], "N": 1}
        sh = d.add({"ShadingType": 2, "ColorSpace": Name("DeviceRGB"), "Coords": [100, 0, 500, 0], "Function": fn, "Extend": [True, True]})
        pat = d.add({"Type": Name("Pattern"), "PatternType": 2, "Shading": sh})
        tile = d.add(Stream({"Type": Name("Pattern"), "PatternType": 1, "PaintType": 1, "TilingType": 1, "BBox": [0, 0, 10, 10],
                             "XStep": 10, "YStep": 10, "Resources": {}}, b"0 g 0 0 5 5 re f"))
        return {"Shading": {"S": sh}, "Pattern": {"P": pat, "T": tile}}
    c = "q 100 550 400 150 re W n /S sh Q\n"
    c += "/Pattern cs /P scn " + circle(300, 400, 100) + "f\n"
    c += "/Pattern cs /T scn 100 100 400 150 re f\n"
    return page_doc([c], res)

def canvas():
    rnd = random.Random(7)
    W, H = 1200, 900
    def picture(k):
        rows = []
        for y in range(H):                 # half the rows noise: about 2 MB packed, 3.2 MB drawn
            if (y // 30 + k) % 2: rows.append(rnd.randbytes(W * 3))
            else: rows.append(bytes(v for x in range(W) for v in ((x // 4 + k * 40) & 255, (y // 4) & 255, 128)))
        return b"".join(rows)
    def res(d):
        g3 = d.add({"ca": 1, "BM": Name("Normal")})
        hexa = d.add(Stream({"Type": Name("XObject"), "Subtype": Name("Form"), "BBox": [0, 0, 600, 400],
                             "Group": {"Type": Name("Group"), "S": Name("Transparency"), "I": True},
                             "Resources": {"ExtGState": {"G3": g3}}},
                            b"/G3 gs 0 g 150 0 m 450 0 l 600 200 l 450 400 l 150 400 l 0 200 l h f"))
        x = {"Hex": hexa}
        for k in range(2):
            sm = d.add(Stream({"Type": Name("XObject"), "Subtype": Name("Image"), "Width": W, "Height": H, "BitsPerComponent": 8,
                               "ColorSpace": Name("DeviceGray"), "Filter": Name("FlateDecode")}, zlib.compress(b"\xff" * (W * H))))
            x["Im%d" % k] = d.add(Stream({"Type": Name("XObject"), "Subtype": Name("Image"), "Width": W, "Height": H,
                                          "BitsPerComponent": 8, "ColorSpace": Name("DeviceRGB"), "Filter": Name("FlateDecode"),
                                          "SMask": sm}, zlib.compress(picture(k), 6)))
        return {"XObject": x, "ExtGState": {"G3": g3, "G9": d.add({"ca": 0.1, "BM": Name("Normal")})},
                "Font": {"H": d.add({"Type": Name("Font"), "Subtype": Name("Type1"), "BaseFont": Name("Helvetica")})}}
    pages = []
    for i in range(3):
        base = 60000 + i * 40000           # the page's top on the canvas, in its own units
        c = ".24 0 0 -.24 0 792 cm q 3.125 0 0 3.125 0 -%.2f cm\n" % (base * 3.125)
        c += "0.3 g 97 %d 600 40 re f\n" % (base + 60)
        words = ("Owls read far down the canvas.", "A second line, lower each time.", "The last page here, farthest down.")[i]
        c += "BT /H 12 Tf 1 0 0 -1 97 %d Tm 0 g (%s) Tj ET Q\n" % (base + 30 + i * 90, words)
        c += "q 1 0 0 1 300 2400 cm /G9 gs /Hex Do Q\n"
        if i: c += "q 1875 0 0 -1406.25 303 1843 cm /G3 gs /Im%d Do Q\n" % (i - 1)
        pages.append(c)
    return page_doc(pages, res)

def rotate():
    def extra(d, pg, i):
        pg["Rotate"] = 90
        pg["CropBox"] = [50, 50, 562, 742]
    c = "0.3 g 60 60 200 100 re f 0 G 5 w 60 700 m 500 700 l S " + circle(400, 300, 80) + "0.6 g f"
    return page_doc([c], {}, extra=extra)

# ---- a book's pages made by Ghostscript (its own fonts embedded, as CFF) -----------
WORDS = ("the of and a to in is was that for on as with by at from his her it an were which be this had are but not or "
         "have one their all they there been when who would more said each she do how about out up time them some could "
         "into two these may then other its first like over only new also after people made most did many before must "
         "through back years where much your way well down should because each just those how too little world very still "
         "between under never same another know while last might us great old year off come since against right came "
         "small without place again around however home large often together later important until children").split()

def ps_book(out):
    rnd = random.Random(5)
    def para(n):
        s = " ".join(rnd.choice(WORDS) for _ in range(n)); return s[0].upper() + s[1:] + "."
    def esc(t): return t.replace("\\", "\\\\").replace("(", "\\(").replace(")", "\\)")
    ps = ["%!PS-Adobe-3.0", "<< /PageSize [612 792] >> setpagedevice",
          "/wrap { /lead exch def /w exch def /y exch def /x exch def /words exch def x y moveto",
          "  words { dup stringwidth pop currentpoint pop add x w add gt { /y y lead sub def x y moveto } if show ( ) show } forall } def"]
    def block(font, size, x, y, w, text, lead):
        ws = " ".join("(%s)" % esc(t) for t in text.split())
        return "/%s findfont %g scalefont setfont [%s] %g %g %g %g wrap" % (font, size, ws, x, y, w, lead)
    # page 1: a chapter's start, in Times, with a heading, italics and code
    ps.append(block("Helvetica-Bold", 22, 72, 700, 468, "Chapter One: The Owl Reads", 26))
    y = 660
    for k in range(4):
        ps.append(block("Times-Roman", 11, 72, y, 468, para(70), 13.5)); y -= 110
    ps.append(block("Times-Italic", 11, 72, y, 468, para(30), 13.5)); y -= 50
    ps.append(block("Courier", 9, 90, y, 430, "for (i = 0; i < n; i++) total += page[i]; return total;", 11))
    ps.append("showpage")
    # page 2: a table with thin rules, shapes, a picture, a gradient
    ps.append(block("Helvetica-Bold", 14, 72, 720, 468, "Table 2. Measured times", 18))
    ps.append("0.5 setlinewidth 0 setgray")
    for r in range(7):
        ps.append("72 %d moveto 540 %d lineto stroke" % (690 - 20 * r, 690 - 20 * r))
        for c in range(4):
            ps.append(block("Helvetica", 9, 80 + 117 * c, 676 - 20 * r, 110, "%s %d.%d" % (rnd.choice(WORDS), rnd.randrange(99), rnd.randrange(9)), 10))
    for c in range(5): ps.append("%d 690 moveto %d 570 lineto stroke" % (72 + 117 * c, 72 + 117 * c))
    ps.append("0.25 setlinewidth 72 550 moveto 540 550 lineto stroke 0.1 setlinewidth 72 545 moveto 540 545 lineto stroke")
    ps.append("gsave 0.2 0.4 0.8 setrgbcolor 100 400 moveto 200 520 300 300 400 450 curveto 4 setlinewidth stroke grestore")
    ps.append("gsave 0.9 0.6 0.1 setrgbcolor newpath 450 450 60 0 360 arc fill grestore")
    img = "".join("%02x" % ((x * 7 + y * 3) & 255) for y in range(32) for x in range(48))
    ps.append("gsave 72 200 translate 200 133 scale 48 32 8 [48 0 0 -32 0 32] {<%s>} image grestore" % img)
    ps.append("<< /ShadingType 2 /ColorSpace /DeviceRGB /Coords [300 0 540 0] /Function << /FunctionType 2 /Domain [0 1] /C0 [1 1 0] /C1 [0 0.5 0] /N 1 >> /Extend [true true] >>")
    ps.append("gsave 300 200 240 133 rectclip shfill grestore")
    ps.append(block("Times-Roman", 10, 72, 170, 468, para(60), 12))
    ps.append("showpage")
    # page 3: big letters, turned text, symbols, a bold and a sans paragraph
    ps.append("/Times-Bold findfont 48 scalefont setfont 72 680 moveto (Owl & Book) show")
    ps.append("gsave 500 300 translate 30 rotate /Helvetica findfont 18 scalefont setfont 0 0 moveto (Turned thirty degrees) show grestore")
    ps.append("/Symbol findfont 16 scalefont setfont 72 620 moveto (abgdepq \\245 \\326) show")
    ps.append(block("Helvetica", 10, 72, 580, 300, para(80), 12.5))
    ps.append(block("Times-Bold", 10, 72, 380, 300, para(60), 12.5))
    ps.append("showpage")
    src = os.path.join(out, "book.ps")
    open(src, "w").write("\n".join(ps) + "\n")
    subprocess.run(["gs", "-q", "-dNOPAUSE", "-dBATCH", "-dSAFER", "-sDEVICE=pdfwrite", "-dEmbedAllFonts=true",
                    "-dSubsetFonts=true", "-sOutputFile=" + os.path.join(out, "book.pdf"),
                    "-c", "<< " + chr(47) + "NeverEmbed [ ] >> setdistillerparams", "-f", src], check=True, capture_output=True)

def main(out):
    os.makedirs(out, exist_ok=True)
    fontres = None
    def clipres(d):
        fd = fonts_dir(out)
        from fontTools.ttLib import TTFont
        bench = open(os.path.join(fd, "bench.ttf"), "rb").read()
        tt = TTFont(os.path.join(fd, "bench.ttf"))
        bw = [round(tt["hmtx"]["g%d" % (i + 1)][0] * 1000 / tt["head"].unitsPerEm) for i in range(60)]
        ttf = d.add(Stream({"Length1": len(bench)}, bench))
        fdsc = d.add({"Type": Name("FontDescriptor"), "FontName": Name("Bench"), "Flags": 32, "FontBBox": [0, -200, 1000, 900],
                      "ItalicAngle": 0, "Ascent": 900, "Descent": -200, "CapHeight": 700, "StemV": 80, "FontFile2": ttf})
        return {"Font": {"F1": d.add({"Type": Name("Font"), "Subtype": Name("TrueType"), "BaseFont": Name("Bench"), "FirstChar": 33,
                                      "LastChar": 92, "Widths": bw, "Encoding": Name("WinAnsiEncoding"), "FontDescriptor": fdsc})}}
    files = {"paths": paths(), "clip": clip(clipres), "xforms": forms(), "images": images(), "fonts": fonts(out),
             "std14": std14(), "shade": shade(), "rotate": rotate(), "canvas": canvas()}
    for n, b in files.items(): open(os.path.join(out, n + ".pdf"), "wb").write(b)
    import shutil
    if shutil.which("gs"): ps_book(out)
    print("ok (%d PDFs in %s)" % (len(files) + (1 if shutil.which("gs") else 0), out))

if __name__ == "__main__":
    main(sys.argv[1])
