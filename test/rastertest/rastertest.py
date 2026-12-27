#!/usr/bin/env python3
"""The raster library's tests on this PC: test/rastertest/rastertest.py [--pictures DIR]

Builds rtest.c with the memory checker, makes the test fonts
(mkfonts.py), and checks, each line ok or FAILED:
  - shapes against their exact area in every pixel (rectangles at odd
    fractions, triangles, circles, a self-crossing star by both rules):
    the largest and the mean error, in 255ths;
  - every glyph of every test font against FreeType (freetype-py, no
    hinting, the same size and quarter-pixel step), if it is installed:
    the largest and mean difference in 255ths; its position must agree;
  - the lookups: names, codes, CIDs, cmap formats 4, 6 and 12, widths;
  - the standard fourteen's widths against a few known ones.
Pictures of shapes, glyphs, strokes and clips are left in --pictures (PGM).
"""
import math, os, subprocess, sys
from concurrent.futures import ThreadPoolExecutor

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
OUT = os.path.join(ROOT, "build", "raster")
FONTS = os.path.join(OUT, "fonts")
EXE = os.path.join(OUT, "rtest")
NICE = ["nice", "-n", "19", "ionice", "-c3"]

def build():
    src = [os.path.join(ROOT, "test/rastertest/rtest.c")] + sorted(
        os.path.join(ROOT, "src/apps/lib/raster", f) for f in os.listdir(os.path.join(ROOT, "src/apps/lib/raster")) if f.endswith(".c"))
    r = subprocess.run(NICE + ["gcc", "-O1", "-g", "-fsanitize=address,undefined", "-fno-sanitize=signed-integer-overflow,shift",
                               "-fno-sanitize-recover=undefined", "-Wall", "-Wno-unused-parameter",
                               "-I", os.path.join(ROOT, "src/apps/sdk"), "-I", os.path.join(ROOT, "src/apps/lib/raster"),
                               "-o", EXE] + src + ["-lm"], capture_output=True, text=True)
    if r.returncode: sys.exit("FAILED  rtest does not build\n" + r.stderr[-1500:])
    r = subprocess.run(NICE + [sys.executable, os.path.join(ROOT, "test/rastertest/mkfonts.py"), FONTS], capture_output=True, text=True)
    if r.returncode: sys.exit("FAILED  mkfonts.py\n" + r.stderr[-1500:])

def rt(*a):
    r = subprocess.run(NICE + [EXE] + [str(x) for x in a], capture_output=True, text=True,
                       env=dict(os.environ, ASAN_OPTIONS="detect_leaks=0"))
    if r.returncode: raise RuntimeError("rtest %s: %s" % (" ".join(map(str, a)), (r.stdout + r.stderr)[-800:]))
    return r.stdout

def readpgm(path):
    d = open(path, "rb").read()
    parts, i, org = [], 0, (0, 0)
    lines = d.split(b"\n", 4)
    org = tuple(int(v) for v in lines[1].split()[2:4])
    w, h = (int(v) for v in lines[2].split())
    return w, h, org, lines[4][:w * h]

# ---- exact coverage ---------------------------------------------------------------
def poly_area_in(poly, x0, y0):
    """The area of a polygon inside the unit square at (x0, y0) (clipped, Sutherland-Hodgman)."""
    def clip(pts, inside, cut):
        out = []
        for i in range(len(pts)):
            a, b = pts[i - 1], pts[i]
            if inside(b):
                if not inside(a): out.append(cut(a, b))
                out.append(b)
            elif inside(a): out.append(cut(a, b))
        return out
    def cx(v): return lambda a, b: (v, a[1] + (b[1] - a[1]) * (v - a[0]) / (b[0] - a[0]))
    def cy(v): return lambda a, b: (a[0] + (b[0] - a[0]) * (v - a[1]) / (b[1] - a[1]), v)
    p = poly
    for ins, cut in ((lambda q: q[0] >= x0, cx(x0)), (lambda q: q[0] <= x0 + 1, cx(x0 + 1)),
                     (lambda q: q[1] >= y0, cy(y0)), (lambda q: q[1] <= y0 + 1, cy(y0 + 1))):
        p = clip(p, ins, cut)
        if not p: return 0.0
    return abs(sum(p[i - 1][0] * p[i][1] - p[i][0] * p[i - 1][1] for i in range(len(p)))) / 2

def circle_area_in(cx, cy, r, x0, y0, n=400):
    s = 0.0
    for k in range(n):
        x = x0 + (k + 0.5) / n
        dx = x - cx
        if abs(dx) >= r: continue
        h = math.sqrt(r * r - dx * dx)
        s += max(0.0, min(y0 + 1, cy + h) - max(y0, cy - h)) / n
    return s

def star_cover(cx, cy, r, eo, x0, y0, n=48):
    """Supersampled (n*n) coverage of the five-pointed star, by rule."""
    pts = [(cx + r * math.cos(-math.pi / 2 + i * 4 * math.pi / 5), cy + r * math.sin(-math.pi / 2 + i * 4 * math.pi / 5)) for i in range(5)]
    def wind(x, y):
        w = 0
        for i in range(5):
            (ax, ay), (bx, by) = pts[i - 1], pts[i]
            if (ay <= y) != (by <= y):
                t = (y - ay) / (by - ay)
                if ax + t * (bx - ax) > x: w += 1 if by > ay else -1
        return w
    c = 0
    for i in range(n):
        for j in range(n):
            w = wind(x0 + (i + 0.5) / n, y0 + (j + 0.5) / n)
            c += (w & 1) if eo else (w != 0)
    return c / (n * n)

def check_shape(name, spec, exact, pics):
    path = os.path.join(pics, "shape-%s.pgm" % name)
    rt("shape", *spec, path)
    w, h, _, pix = readpgm(path)
    worst = tot = cnt = 0
    for y in range(h):
        for x in range(w):
            e = exact(x, y)
            got = pix[y * w + x] / 255
            if e > 0 or got > 0:
                d = abs(got - e) * 255
                worst = max(worst, d); tot += d; cnt += 1
    return worst, tot / max(cnt, 1)

def shapes(pics):
    rect = lambda x, y, w, hh: (lambda px, py: poly_area_in([(x, y), (x + w, y), (x + w, y + hh), (x, y + hh)], px, py))
    tri = lambda *p: (lambda px, py: poly_area_in([(p[0], p[1]), (p[2], p[3]), (p[4], p[5])], px, py))
    cases = [
        ("rect", ["rect", 3.3, 4.7, 20.25, 9.6], rect(3.3, 4.7, 20.25, 9.6), 2),
        ("rect-small", ["rect", 10.1, 10.1, 0.3, 0.4], rect(10.1, 10.1, 0.3, 0.4), 2),
        ("rect-whole", ["rect", 5, 5, 40, 30], rect(5, 5, 40, 30), 0.5),
        ("rect-clipped", ["rect", -10.5, -3.25, 30, 80], rect(-10.5, -3.25, 30, 80), 2),
        ("tri", ["tri", 2.5, 60.2, 31.7, 1.1, 61.9, 50.3], tri(2.5, 60.2, 31.7, 1.1, 61.9, 50.3), 2),
        ("tri-thin", ["tri", 1, 1, 63, 2.5, 1, 4], tri(1, 1, 63, 2.5, 1, 4), 2),
        ("circle", ["circle", 31.3, 30.8, 25.4], lambda x, y: circle_area_in(31.3, 30.8, 25.4, x, y), 12),
        ("circle-small", ["circle", 10.5, 10.25, 3.1], lambda x, y: circle_area_in(10.5, 10.25, 3.1, x, y), 12),
        # where the edges cross inside a pixel the signed areas are added, not
        # intersected (as FreeType does): a few pixels there are off by up to half
        ("star-nonzero", ["star", 32, 33, 30], lambda x, y: star_cover(32, 33, 30, 0, x, y), 130),
        ("star-evenodd", ["staro", 32, 33, 30], lambda x, y: star_cover(32, 33, 30, 1, x, y), 130),
    ]
    out = []
    with ThreadPoolExecutor(8) as ex:
        res = list(ex.map(lambda c: check_shape(c[0], c[1], c[2], pics), cases))
    for (name, _, _, lim), (worst, mean) in zip(cases, res):
        ok = worst <= lim
        out.append(ok)
        print("%-7s shape %-13s exact area: worst %.2f, mean %.3f (255ths)" % ("ok" if ok else "FAILED", name, worst, mean))
    return all(out)

# ---- against FreeType -------------------------------------------------------------
def ft_render(path, gi, ppem, quarter):
    import freetype
    f = freetype.Face(path)
    f.set_pixel_sizes(0, ppem)
    if f.units_per_EM and f.is_scalable:
        f.set_char_size(int(ppem * 64))
    m = freetype.Matrix(0x10000, 0, 0, 0x10000)
    f.set_transform(m, freetype.Vector(quarter * 16, 0))
    f.load_glyph(gi, freetype.FT_LOAD_NO_HINTING | freetype.FT_LOAD_NO_BITMAP | freetype.FT_LOAD_RENDER)
    b = f.glyph.bitmap
    return b.width, b.rows, f.glyph.bitmap_left, f.glyph.bitmap_top, bytes(b.buffer), b.pitch

def compare_ft(font, gid, ftgi, ppem, quarter, pics, how=("glyph",)):
    ftfont = font.replace("ttsub.ttf", "tt.ttf")          # FreeType will not open the cut-down one
    tag = "%s-%s-%d-q%d" % (os.path.basename(font).replace(".", "_"), gid, ppem, quarter)
    path = os.path.join(pics, "g-%s.pgm" % tag)
    if how[0] == "glyph": rt("glyph", font, gid, ppem, quarter, path)
    else: rt(how[0], font, gid, ppem, path)
    w, h, (ox, oy), pix = readpgm(path)
    fw, fh, fl, ft, fb, pitch = ft_render(ftfont, ftgi, ppem, quarter)
    worst = tot = cnt = 0
    for y in range(h):
        for x in range(w):
            fx, fy = x - ox - fl, y - oy + ft          # FreeType's pixel at the same place
            v = fb[fy * pitch + fx] if 0 <= fx < fw and 0 <= fy < fh else 0
            a = pix[y * w + x]
            if a or v:
                d = abs(a - v); worst = max(worst, d); tot += d; cnt += 1
    inked = sum(1 for v in fb if v)
    return worst, tot / max(cnt, 1), inked

def glyphs(pics):
    try:
        import freetype  # noqa
    except Exception:
        print("ok      glyphs: freetype-py not installed, not compared"); return True
    import freetype
    jobs = []
    for fn in ("tt.ttf", "ttsub.ttf"):
        for gid in range(10):
            for ppem, q in ((16, 0), (40, 1), (90, 3)):
                jobs.append((os.path.join(FONTS, fn), gid, gid, ppem, q, ("glyph",)))
    for fn in ("cff.cff", "t1.pfa", "t1.pfb"):
        face = freetype.Face(os.path.join(FONTS, fn))
        for name in (".notdef", "square", "O", "A", "S", "acute", "Aacute", "flexy"):
            for ppem in (20, 60):
                jobs.append((os.path.join(FONTS, fn), name, face.get_name_index(name.encode()), ppem, 0, ("gname",)))
    for cid in (0, 100, 101, 200, 201, 202):
        for ppem in (20, 60):
            jobs.append((os.path.join(FONTS, "cid.cff"), cid, cid, ppem, 0, ("gcid",)))
    with ThreadPoolExecutor(10) as ex:
        res = list(ex.map(lambda j: (j, compare_ft(j[0], j[1], j[2], j[3], j[4], pics, j[5])), jobs))
    bad, worst_all, means = 0, 0, []
    for (font, gid, ftgi, ppem, q, how), (worst, mean, inked) in res:
        means.append(mean); worst_all = max(worst_all, worst)
        if worst > 40 or mean > 8:      # FreeType's CFF and Type 1 are a little thinner than the exact shape
            bad += 1
            print("FAILED  glyph %s %s at %d px q%d against FreeType: worst %d, mean %.2f" % (os.path.basename(font), gid, ppem, q, worst, mean))
    print("%-7s glyphs against FreeType: %d drawn, worst %d, mean of means %.2f (255ths)"
          % ("ok" if not bad else "FAILED", len(res), worst_all, sum(means) / len(means)))
    return not bad

def lookups():
    f = lambda n: os.path.join(FONTS, n)
    want = [
        (("look", f("tt.ttf"), "cmap", 3, 1, ord("A")), "3"), (("look", f("tt.ttf"), "cmap", 3, 1, 0x25A0), "1"),
        (("look", f("tt.ttf"), "cmap", 3, 1, 0x42), "0"), (("look", f("tt.ttf"), "cmap", 1, 0, 0x80), "6"),
        (("look", f("tt.ttf"), "cmap", 1, 0, 83), "4"), (("look", f("tt.ttf"), "cmap", 0, 4, 0x1F170), "7"),
        (("look", f("tt.ttf"), "cmap", 0, 4, 0x10401), "8"), (("look", f("tt.ttf"), "cmap", 7, 7, 65), "-1"),
        (("look", f("ttsub.ttf"), "cmap", 3, 1, 65), "-1"), (("look", f("tt.ttf"), "adv", 3), "1500 1500"),
        (("look", f("cff.cff"), "name", "A"), "3"), (("look", f("cff.cff"), "name", "square"), "1"),
        (("look", f("cff.cff"), "name", "flexy"), "7"), (("look", f("cff.cff"), "name", "nothere"), "0"),
        (("look", f("cff.cff"), "code", 65), "3"), (("look", f("cff.cff"), "code", 193), "6"),
        (("look", f("cff.cff"), "code", 97), "1"), (("look", f("cff.cff"), "code", 66), "0"),
        (("look", f("cff.cff"), "adv", 1), "500 -1"), (("look", f("cff.cff"), "adv", 2), "700 -1"),
        (("look", f("cff.cff"), "adv", 3), "700 -1"),
        (("look", f("cid.cff"), "cid", 101), "2"), (("look", f("cid.cff"), "cid", 202), "5"), (("look", f("cid.cff"), "cid", 150), "0"),
        (("look", f("cid.cff"), "adv", 5), "600 -1"),
        (("look", f("t1.pfa"), "name", ".notdef"), "0"), (("look", f("t1.pfa"), "code", 83), None),
        (("look", f("t1.pfa"), "adv", 0), "500 -1"), (("look", f("t1.pfb"), "code", 194), None),
    ]
    bad = 0
    for args, exp in want:
        try: got = rt(*args).strip()
        except RuntimeError as e: got = "crash: %s" % e
        if exp is None:            # Type 1: by code must find the glyph by that name
            name = {83: "S", 194: "acute"}[args[3]]
            exp = rt("look", args[1], "name", name).strip()
        if got != exp:
            bad += 1; print("FAILED  lookup %s: %s, want %s" % (" ".join(map(str, args[2:])), got, exp))
    print("%-7s lookups: %d checked" % ("ok" if not bad else "FAILED", len(want)))
    return not bad

def std14(pics):
    out = rt("std14", "ABCDEF+Helvetica-Bold", "Hello, World", os.path.join(pics, "std14-helvetica-bold.pgm"))
    out2 = rt("std14", "TimesNewRomanPS-ItalicMT", "Hello", os.path.join(pics, "std14-times-italic.pgm"))
    out3 = rt("std14", "Courier", "Hi", os.path.join(pics, "std14-courier.pgm"))
    # Adobe's AFMs: Helvetica-Bold H 722 e 556 l 278 o 611 comma 278 space 278 W 944 r 389 d 611;
    # Times-Italic H 722 e 444 l 278 o 500; Courier 600
    ok = (out.strip() == "font 5 widths 722 556 278 278 611 278 278 944 611 389 278 611"
          and out2.strip() == "font 10 widths 722 444 278 278 500" and out3.strip() == "font 0 widths 600 600")
    print("%-7s standard 14: names found and widths as Adobe's%s" % ("ok" if ok else "FAILED", "" if ok else ": " + out + out2 + out3))
    return ok

def main():
    pics = sys.argv[sys.argv.index("--pictures") + 1] if "--pictures" in sys.argv else os.path.join(OUT, "pictures")
    os.makedirs(pics, exist_ok=True)
    build()
    good = shapes(pics)
    good &= glyphs(pics)
    good &= lookups()
    good &= std14(pics)
    rt("page", os.path.join(pics, "page.pgm"), os.path.join(FONTS, "cff.cff"))
    print("ok      pictures in %s" % pics)
    sys.exit(0 if good else 1)

if __name__ == "__main__":
    main()
