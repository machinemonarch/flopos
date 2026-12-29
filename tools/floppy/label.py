#!/usr/bin/env python3
"""Draw the FLOPOS 2.0 floppy label.

    tools/floppy/label.py OUTDIR [WIDTH HEIGHT]

The size is in millimetres, 72 x 54 unless given: the hollow for the label on a
TDK MF-2HD floppy is 72.5 x 55 with rounded upper corners.  Writes into OUTDIR:
label.png (one label), label-small.png (for the docs), label.pdf (an A4 page of
them at their real size, to be printed at 100%: a line on it says 100 mm, to be
checked with a ruler), label-on-disk.png (how it looks on a black floppy) and
flopos-floppy-clear.png (the same, small and see-through, for README).

The small text and the QR code are a layer of their own in label.pdf, in nothing
but black and at twice the sharpness: a grey is printed as dots of three or four
colours, which blur such small letters, the more so when a cartridge runs low.
label.pdf, label.png and label-small.png are kept beside this script.
Needs numpy, Pillow and the URW base 35 fonts (Debian: fonts-urw-base35).
"""
import io, math, os, sys, zlib
import numpy as np
from PIL import Image, ImageChops, ImageDraw, ImageFilter, ImageFont

DPI = 600
MM = DPI / 25.4
ROUND = 3                                     # mm, the upper corners
LINE = .2                                     # mm, the line to cut along, just outside the label
TOP = (True, True, False, False)
GOLD = (255, 204, 0)
URW = "/usr/share/fonts/opentype/urw-base35/"
F = lambda name, size: ImageFont.truetype(URW + name + ".otf", size)
HEAVY, NARROW = "NimbusSans-BoldItalic", "NimbusSansNarrow-Bold"


def ramp(stops, v):
    """Colours for v in 0..1 from [(place, (r, g, b)), ...]."""
    xs = [s[0] for s in stops]
    return np.stack([np.interp(v, xs, [s[1][c] for s in stops]) for c in range(3)], -1)


def vortex(w, h, cx, cy, turn=0.0):
    """Purple in the dark, swirling into a point."""
    y, x = np.mgrid[0:h, 0:w].astype(float)
    dx, dy = (x - cx) / 500, (y - cy) / 500
    r = np.hypot(dx, dy) + 1e-6
    a = np.arctan2(dy, dx) + turn
    v = (np.sin(3 * a + 5.5 * np.log(r + .06) + .8 * np.sin(2 * a - 3 * r))
         + .55 * np.sin(5 * a - 7 * np.log(r + .1) + 2 * np.sin(3 * r)) + .35 * np.sin(9 * r + 2 * a))
    v = (v + 1.9) / 3.8
    v = np.clip(v * (1.15 - .28 * r) + .30 * np.exp(-(r / .42) ** 2), 0, 1)
    c = ramp([(0, (6, 1, 13)), (.36, (32, 6, 60)), (.6, (76, 14, 124)), (.78, (134, 44, 184)), (.92, (190, 112, 218)),
              (1, (238, 208, 242))], v)
    return Image.fromarray(np.clip(c, 0, 255).astype(np.uint8))


def fade(img, box, colour, top, bottom):
    """Lay colour over a band, its strength running from top to bottom."""
    x0, y0, x1, y1 = box
    m = np.linspace(top, bottom, y1 - y0)[:, None].repeat(x1 - x0, 1)
    img.paste(Image.new("RGB", (x1 - x0, y1 - y0), colour), (x0, y0), Image.fromarray((m * 255).astype(np.uint8)))


def lettering(img, text, font, x, y, stops, depth=0, side=(20, 4, 50), edge=(255, 255, 255), rim=3):
    """Big metal letters: a body behind them, a rim and a graded face."""
    w, h = img.size
    face = Image.new("L", (w, h)); ImageDraw.Draw(face).text((x, y), text, font=font, fill=255)
    fat = Image.new("L", (w, h)); ImageDraw.Draw(fat).text((x, y), text, font=font, fill=255, stroke_width=rim, stroke_fill=255)
    for d in range(depth, 0, -1):
        k = .45 + .55 * (1 - d / max(depth, 1))
        img.paste(tuple(int(c * k) for c in side), (0, 0), ImageChops.offset(fat, d, d))
    img.paste(edge, (0, 0), fat)
    x0, y0, x1, y1 = face.getbbox()
    g = ramp(stops, np.linspace(0, 1, y1 - y0))[:, None, :].repeat(w, 1).astype(np.uint8)
    full = Image.new("RGB", (w, h)); full.paste(Image.fromarray(g), (0, y0))
    img.paste(full, (0, 0), face)


CHROME = [(0, (255, 255, 255)), (.22, (196, 220, 246)), (.46, (88, 136, 206)), (.5, (34, 58, 124)), (.56, (110, 150, 206)), (.8, (214, 230, 246)), (1, (255, 255, 255))]
STEEL = (44, 66, 108)             # the letters' depth


def shape(cx, cy, size, n, m, tilt=-.35, turn=.5):
    """Where the corners of the banana's wires are: across, down and how far away."""
    pts = np.zeros((n, m, 3))
    for i in range(n):
        t = i / (n - 1); a = math.radians(205 + 130 * t)
        r = .27 * (math.sin(math.pi * min(1, max(0, .07 + .86 * t))) ** .55)
        if t > .93: r = .07
        if t < .03: r = .05
        c = np.array([math.cos(a), math.sin(a) + .62, 0]); out = np.array([math.cos(a), math.sin(a), 0])
        for j in range(m):
            b = 2 * math.pi * j / m
            pts[i, j] = c + out * r * .9 * math.cos(b) + np.array([0, 0, 1]) * r * math.sin(b)
    pts[..., 1] *= -1
    pts[..., 1] *= -1
    ry = np.array([[math.cos(turn), 0, math.sin(turn)], [0, 1, 0], [-math.sin(turn), 0, math.cos(turn)]])
    rz = np.array([[math.cos(tilt), -math.sin(tilt), 0], [math.sin(tilt), math.cos(tilt), 0], [0, 0, 1]])
    p = pts @ ry.T @ rz.T
    s = size / (1 + .22 * p[..., 2])
    return cx + p[..., 0] * s, cy - p[..., 1] * s, p[..., 2]


def banana(img, cx, cy, size, thick=4):
    """The wireframe banana that tumbles in FLOPOS's corner, in gold."""
    n, m = 19, 10
    X, Y, Z = shape(cx, cy, size, n, m)
    lines = []
    for i in range(n):
        for j in range(m):
            lines.append(((i, j), (i, (j + 1) % m)))
            if i + 1 < n: lines.append(((i, j), (i + 1, j)))
    lines.sort(key=lambda l: -(Z[l[0]] + Z[l[1]]))
    wire = Image.new("RGB", img.size); halo = Image.new("L", img.size)
    body = Image.new("L", img.size); bd = ImageDraw.Draw(body)
    for i in range(n - 1):
        for j in range(m):
            q = [(i, j), (i + 1, j), (i + 1, (j + 1) % m), (i, (j + 1) % m)]
            bd.polygon([(X[k], Y[k]) for k in q], fill=170)
    img.paste((18, 8, 26), (0, 0), body)
    d, hd = ImageDraw.Draw(img), ImageDraw.Draw(halo)
    for a, b in lines: hd.line([X[a], Y[a], X[b], Y[b]], fill=255, width=thick * 3)
    img.paste((255, 190, 30), (0, 0), halo.filter(ImageFilter.GaussianBlur(thick * 4)).point(lambda v: int(v * .55)))
    for a, b in lines:
        k = np.clip(.5 - (Z[a] + Z[b]) / 2 * .75, 0, 1)
        col = tuple(int(v) for v in ramp([(0, (120, 70, 0)), (.5, (240, 180, 20)), (1, (255, 250, 170))], np.array(k)))
        d.line([X[a], Y[a], X[b], Y[b]], fill=col, width=thick)


# https://www.flopos.org as a QR code: version 3, 29 rows of 29, level H, which
# still reads with 11 of the 35 bytes in each of its two halves wrong.  The black
# 9 x 9 square for the banana costs 6 and 3: mask 2 and the two spare bytes after
# the address (0c a3) were picked for that.
QR = """1fd1357f 10578a41 1754505d 174e5d5d 17474f5d 1050fd41 1fd5557f 001ae700 07513ce7 1504c8dd
0a4d3de0 1924b7da 0161a5a7 01b98fdb 0ae4f560 18af13db 12e5582c 1987bfff 1657bc6c 1434e66b
13ffd1fc 00128b1b 1fced350 1045871b 175941fd 17504fa0 175f03f2 1044335a 1fc10a54""".split()


def qrcode(img, black, x0, y0, m):
    """The code, m dots a module, and in its middle the banana in a black square."""
    d = ImageDraw.Draw(black)
    box = lambda x, y, w: d.rectangle([2 * (x0 + x), 2 * (y0 + y), 2 * (x0 + x + w) - 1, 2 * (y0 + y + w) - 1], fill=255)
    for r, row in enumerate(QR):
        for c in range(29):
            if int(row, 16) >> (28 - c) & 1: box(c * m, r * m, m)
    box(10 * m, 10 * m, 9 * m)
    small_banana(img, black, x0 + 14.5 * m, y0 + 14.5 * m, 7.6 * m)


def small_banana(img, black, cx, cy, width):
    """The wired banana a few millimetres wide, yellow on black as in the website's
    logo: fewer wires, the near side only, a stem at one end and a dot at the other.
    The wires are gaps in the black over a wider yellow, so that they stay whole
    when the printer lays its colours a little beside each other."""
    n, m = 10, 8
    X, Y, Z = shape(0, 0, 1, n, m)
    mid = np.stack([X.mean(1), Y.mean(1)], 1)
    out = (mid[-1] - mid[-2]) / np.hypot(*(mid[-1] - mid[-2])); side = np.array([-out[1], out[0]])
    end = mid[-1] + out * .22
    stem = [mid[-1] - side * .10, end - side * .085, end + side * .085, mid[-1] + side * .10]
    dot, big = mid[0], .115
    xs = np.concatenate([X.ravel(), [q[0] for q in stem], [dot[0] - big]]); ys = np.concatenate([Y.ravel(), [q[1] for q in stem], [dot[1] - big]])
    over = 16; k = width * over / (xs.max() - xs.min()); w = int(width * 1.4) * over; line = round(width * over * .030)
    P = lambda x, y: (w / 2 + k * (x - (xs.min() + xs.max()) / 2), w / 2 + k * (y - (ys.min() + ys.max()) / 2))
    body = Image.new("L", (w, w)); b = ImageDraw.Draw(body); wire = Image.new("L", (w, w)); d = ImageDraw.Draw(wire)
    faces = []
    for i in range(n - 1):
        for j in range(m):
            q = [(i, j), (i + 1, j), (i + 1, (j + 1) % m), (i, (j + 1) % m)]; p = [P(X[c], Y[c]) for c in q]
            faces.append((sum(Z[c] for c in q), sum(p[c][0] * p[c - 3][1] - p[c - 3][0] * p[c][1] for c in range(4)), p))
    near = sum(f[1] for f in sorted(faces, key=lambda f: f[0])[:len(faces) // 2])
    faces.append((0, near, [P(*q) for q in stem]))
    for _, turn, p in faces:
        b.polygon(p, fill=255)
        if turn * near > 0: d.line(p + p[:1], fill=255, width=line, joint="curve")
    (x, y), e = P(*dot), big * k
    for v in b, d: v.ellipse([x - e, y - e, x + e, y + e], fill=255)
    at = lambda f: (round((cx - w / over / 2) * f), round((cy - w / over / 2) * f))
    under = body.resize((w // over,) * 2, Image.LANCZOS).filter(ImageFilter.MaxFilter(7)).point(lambda v: 255 * (v > 20))
    img.paste((255, 226, 0), at(1), under)
    black.paste(0, at(2), wire.resize((2 * w // over,) * 2, Image.LANCZOS).point(lambda v: 255 * (v > 127)))


# The tagline's letters, in blocks; melted() rounds them.
BLOCKS = {
    "T": "####### ####### ..##... ..##... ..##... ..##... ..##...", "H": "##...## ##...## ##...## ####### ####### ##...## ##...##",
    "E": ".###### ####### ##..... #####.. ##..... ####### .######", "C": ".#####. ####### ##...## ##..... ##...## ####### .#####.",
    "Y": "##...## ##...## ###.### .#####. ..###.. .###... ###....", "B": "######. ####### ##...## ######. ##...## ####### ######.",
    "R": "######. ####### ##...## ######. #####.. ##.###. ##..###", "D": "#####.. ######. ##..### ##...## ##..### ######. #####..",
    "L": "##..... ##..... ##..... ##..... ##..... ####### .######", "I": "## ## ## ## ## ## ##",
    "O": ".#####. ####### ##..### ##...## ###..## ####### .#####.", "S": ".###### ####### ##..... .#####. .....## ####### ######.",
    " ": "... ... ... ... ... ... ..."}


def melted(img, text, cx, cy, width, height, colour, lean=.30):
    """A line as the game titles of 1994 had it: blocks blurred and cut hard, so
    that every step goes round, then slanted, with a hard black shadow."""
    rows = [".".join(BLOCKS[c].split(" ")[r] for c in text) for r in range(7)]
    a = np.pad(np.array([[255 * (v == "#") for v in r] for r in rows], np.uint8), 2)
    b = Image.fromarray(a).resize((a.shape[1] * 32, a.shape[0] * 32), Image.NEAREST).filter(ImageFilter.GaussianBlur(32 * .33))
    b = b.point(lambda v: int(min(255, max(0, (v - 118) * 12))))
    w, h = int(a.shape[1] * (width - height * lean) / (a.shape[1] - 4) * 2), int(a.shape[0] * height / 7 * 2)
    m = Image.new("L", (img.width * 2, img.height * 2))
    m.paste(b.resize((w, h), Image.LANCZOS), (int(cx * 2 - w / 2), int(cy * 2 - h / 2)))
    m = m.transform(m.size, Image.AFFINE, (1, lean, -lean * cy * 2, 0, 1, 0), Image.BICUBIC).resize(img.size, Image.LANCZOS)
    for o in range(1, 6): img.paste((0, 0, 0), (0, 0), ImageChops.offset(m, o, o))
    img.paste(colour, (0, 0), m)


def label(wmm, hmm):
    """The label's colours, and at twice the sharpness what is printed in black alone."""
    w, h = round(wmm * MM), round(hmm * MM)
    k = min(w / 1654, h / 1228)               # drawn for 70 x 52, everything else follows
    S = lambda v: max(1, round(v * k))
    m = round(10.7 * k); code = 29 * m        # the QR code's modules, whole dots each
    band = h - S(440)                         # where the white strip begins
    bx, by = w - S(395), S(530)
    im = vortex(w, band, bx, by).resize((w, band)) if k == 1 else vortex(round(w / k), round(band / k), bx / k, by / k).resize((w, band), Image.LANCZOS)
    full = Image.new("RGB", (w, h), "white"); full.paste(im, (0, 0)); im = full
    fade(im, (0, 0, w, S(330)), (14, 2, 26), .85, 0)
    banana(im, bx, by - S(30), S(300), thick=S(4))
    big, small = F(HEAVY, S(218)), F(HEAVY, S(118))
    x, foot = S(62), S(330)
    lettering(im, "FLOPOS", big, x, foot - big.getmetrics()[0], CHROME, depth=S(16), side=STEEL, rim=S(4))
    lettering(im, "2.0", small, x + big.getlength("FLOPOS") + S(16), foot - small.getmetrics()[0], CHROME, depth=S(10), side=STEEL, rim=S(3))
    melted(im, "THE CYBERDELIC OS", x + S(425), S(462), S(830), S(66), GOLD)
    d = ImageDraw.Draw(im)
    d.rectangle([0, band, w, h], fill="white"); d.rectangle([0, band - S(10), w, band], fill=GOLD)
    black = Image.new("L", (2 * w, 2 * h)); d = ImageDraw.Draw(black)
    write = lambda x, y, t, size, anchor: d.text((2 * x, 2 * y), t, font=F(NARROW, 2 * size), fill=255, anchor=anchor)
    qx, qy = w - x - code, band + 3 * m
    qrcode(im, black, qx, qy, m)
    write(qx + code / 2, qy + code + S(50), "www.flopos.org", S(51), "mm")
    write(x, band + S(98), "Disk 1 of 1", S(124), "lm")
    y, size = band + S(216), S(64); step = d.textlength("1. ", font=F(NARROW, 2 * size)) / 2
    for i, (n, t) in enumerate((("1.", "Set the floppy drive as the first boot device"), ("", "in the BIOS setup."),
                                ("2.", "Insert this disk and switch on the computer."))):
        write(x, y + S(76 * i), n, size, "lm"); write(x + step, y + S(76 * i), t, size, "lm")
    return im, black.point(lambda v: 255 * (v > 127))


def joined(im, black):
    """The two layers in one picture."""
    im = im.copy(); im.paste((0, 0, 0), (0, 0), black.resize(im.size, Image.LANCZOS)); return im


def sheet(im, black, name):
    """An A4 page of labels, each with a thin line to cut along, written as a PDF:
    the colours and the black stand in it once and are laid down for every label."""
    pt = 72 / 25.4; W, H = 210, 297; gap = 8; w, h = im.width / MM, im.height / MM
    cols, rows = int((W - gap) // (w + gap)), int((H - gap - 12) // (h + gap))
    x0, top = (W - cols * w - (cols - 1) * gap) / 2, 20
    c = [f"{pt:.6f} 0 0 {pt:.6f} 0 0 cm 0 g 0 G"]                 # millimetres from here on, from the bottom up
    c.append(f"BT /T 3.2 Tf {x0:.3f} {H - 10:.3f} Td (Print at 100% \\(actual size\\), not \"fit to page\". Each label is {w:.0f} x {h:.0f} mm.) Tj ET")
    c.append(f"BT /T 3.2 Tf {x0 + 103:.3f} {H - 16.1:.3f} Td (This line is 100 mm long.) Tj ET .2 w {x0:.3f} {H - 15:.3f} m {x0 + 100:.3f} {H - 15:.3f} l S")
    for x in (x0, x0 + 100): c.append(f"{x:.3f} {H - 16.5:.3f} m {x:.3f} {H - 13.5:.3f} l S")
    def edge(x, y, g):                                             # the label's outline, g wider all round
        X, Y, q = x + w + g, y + h + g, ROUND + g; x, y = x - g, y - g; o = q * .4477      # o: a quarter circle's handles
        return (f"{x:.4f} {y:.4f} m {x:.4f} {Y - q:.4f} l {x:.4f} {Y - o:.4f} {x + o:.4f} {Y:.4f} {x + q:.4f} {Y:.4f} c "
                f"{X - q:.4f} {Y:.4f} l {X - o:.4f} {Y:.4f} {X:.4f} {Y - o:.4f} {X:.4f} {Y - q:.4f} c {X:.4f} {y:.4f} l h")
    for r in range(rows):
        for k in range(cols):
            x, y = x0 + k * (w + gap), H - top - h - r * (h + gap)
            c.append(f"q {edge(x, y, 0)} W n {w:.4f} 0 0 {h:.4f} {x:.4f} {y:.4f} cm /C Do /K Do Q")
            c.append(f"q {LINE} w {edge(x, y, LINE / 2 - .03)} S Q")
    jpg = io.BytesIO(); im.save(jpg, "JPEG", quality=95, subsampling=0)
    bits = ImageChops.invert(black).convert("1", dither=Image.Dither.NONE).tobytes()       # 0 is where the black goes
    stream = lambda head, data: f"<< {head} /Length {len(data)} >>\nstream\n".encode() + data + b"\nendstream"
    objs = [b"<< /Type /Catalog /Pages 2 0 R /ViewerPreferences << /PrintScaling /None >> >>",
            b"<< /Type /Pages /Kids [3 0 R] /Count 1 >>",
            f"<< /Type /Page /Parent 2 0 R /MediaBox [0 0 {W * pt:.3f} {H * pt:.3f}] /Contents 4 0 R /Resources << /XObject << /C 5 0 R /K 6 0 R >> "
            "/Font << /T << /Type /Font /Subtype /Type1 /BaseFont /Helvetica >> >> >> >>".encode(),
            stream("", "\n".join(c).encode()),
            stream(f"/Type /XObject /Subtype /Image /Width {im.width} /Height {im.height} /ColorSpace /DeviceRGB /BitsPerComponent 8 /Filter /DCTDecode", jpg.getvalue()),
            stream(f"/Type /XObject /Subtype /Image /ImageMask true /Width {black.width} /Height {black.height} /BitsPerComponent 1 /Filter /FlateDecode", zlib.compress(bits, 9))]
    out = b"%PDF-1.6\n"; at = []
    for i, v in enumerate(objs, 1): at.append(len(out)); out += b"%d 0 obj\n" % i + v + b"\nendobj\n"
    xref = len(out); out += b"xref\n0 %d\n0000000000 65535 f \n" % (len(objs) + 1) + b"".join(b"%010d 00000 n \n" % v for v in at)
    out += b"trailer << /Size %d /Root 1 0 R >>\nstartxref\n%d\n%%%%EOF\n" % (len(objs) + 1, xref)
    open(name, "wb").write(out)


def on_disk(im, clear=False):
    """A black 90 x 94 mm floppy with its shutter at the top, as Windows 3.1's
    disks were, and the label upright below it.  Drawn at 40 dots a millimetre
    and halved, so that every edge is smooth.  clear is the disk
    alone, with no background and no shadow (on a dark page that shone like a glow)."""
    s = 40; u = s // 10; W, H = 90 * s, 94 * s
    k = Image.new("RGBA", (W, H)); d = ImageDraw.Draw(k)            # the disk, shutter down, then turned
    U = lambda *v: [n * u for n in v]
    d.rounded_rectangle([0, 0, W - 1, H - 1], 20 * u, fill=(30, 30, 34, 255), outline=(62, 62, 68, 255), width=3 * u)
    d.polygon([(0, H - 40 * u), (42 * u, H), (0, H)], fill=(0, 0, 0, 0))
    for x in (22, 838): d.rectangle(U(x, 90, x + 40, 130), fill=(0, 0, 0, 0))
    d.rounded_rectangle(U(200, 640, 700, 937), 10 * u, fill=(184, 187, 194, 255), outline=(140, 142, 150, 255), width=3 * u)
    d.rectangle(U(204, 644, 696, 662), fill=(222, 224, 230, 255)); d.rectangle(U(278, 690, 408, 890), fill=(30, 30, 34, 255))
    k = k.rotate(180)
    lw, lh = round(im.width / MM * s), round(im.height / MM * s)
    t = im.resize((lw, lh), Image.LANCZOS); r = Image.new("L", (lw, lh)); ImageDraw.Draw(r).rounded_rectangle([0, 0, lw - 1, lh - 1], ROUND * s, fill=255, corners=TOP)
    k.paste(t, ((W - lw) // 2, H - lh - 6 * u), r)
    if clear: return k.resize((W // 2, H // 2), Image.LANCZOS)
    size = W + 160 * u, H + 160 * u; m = Image.new("L", size)
    m.paste(k.getchannel("A").point(lambda v: v * 150 // 255), (88 * u, 92 * u))
    m = m.filter(ImageFilter.GaussianBlur(16 * u))
    b = Image.new("RGBA", size, (60, 60, 66, 0)); b.putalpha(m)
    top = Image.new("RGBA", size); top.paste(k, (80 * u, 80 * u)); b = Image.alpha_composite(b, top)
    b = Image.alpha_composite(Image.new("RGBA", size, (232, 232, 234, 255)), b).convert("RGB")
    return b.resize((b.width // 2, b.height // 2), Image.LANCZOS)


if __name__ == "__main__":
    out = sys.argv[1]; size = [float(v) for v in sys.argv[2:4]] or [72, 54]
    os.makedirs(out, exist_ok=True)
    im, black = label(*size)
    sheet(im, black, os.path.join(out, "label.pdf"))
    im = joined(im, black)
    im.save(os.path.join(out, "label.png"), dpi=(DPI, DPI))
    im.resize((420, round(420 * im.height / im.width)), Image.LANCZOS).save(os.path.join(out, "label-small.png"), optimize=True)
    on_disk(im).save(os.path.join(out, "label-on-disk.png"))
    c = on_disk(im, True); c.resize((840, round(840 * c.height / c.width)), Image.LANCZOS).save(os.path.join(out, "flopos-floppy-clear.png"), optimize=True)
    print("ok", *size)
