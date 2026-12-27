#!/usr/bin/env python3
"""FLOPOS's JPEG decoder (src/apps/lib/jpeg) against libjpeg's, on this PC.

    test/jpegtest/jpegtest.py [CASE ...]
    test/jpegtest/jpegtest.py --cost [SCALE ...]

Builds dec.c with the compiler's memory checker, makes test pictures in
build/jpegtest/made (PIL, cjpeg and ImageMagick only make them; djpeg and
PIL only decode them to compare with), and decodes each at 1/1, 1/2, 1/4
and 1/8 in grey and in colour, six to twelve at once.

At 1/1 the pixels are compared with djpeg's (accurate integer DCT, chroma
repeated rather than smoothed); smaller sizes with that picture averaged
down in boxes, which a reduced DCT only approximates (it keeps the lowest
frequencies, so sharp edges differ most).  One line a case: ok or FAILED,
the largest and mean difference at each size.  Files that must be refused
(arithmetic coding, 12-bit, lossless) must say so; cut-short files must
still give every row and say "short".

--cost counts instead the instructions of decoding a scanned book page
(2500x3300, 4:2:0, quality 85, made here: text on grainy paper), baseline
and progressive, at each SCALE (2 and 3 unless told; 0 = 1/1) in grey and
at 1/4 in colour: count.c built as apps are, stepped through by
test/framecheck/steps.c.  Stepping is slow, so what is stepped through
is a strip of the page, 2500x96 from its middle, and the count is given
for the whole page too (times 3300/96: the page is the same all down).
About ten minutes.
"""
import io, os, struct, subprocess, sys
from concurrent.futures import ThreadPoolExecutor
import numpy as np
from PIL import Image, ImageDraw, ImageFont

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
OUT = os.path.join(ROOT, "build", "jpegtest")
MADE = os.path.join(OUT, "made")
DEC = os.path.join(OUT, "dec")
NICE = ["nice", "-n", "19", "ionice", "-c3"]

# How far from the reference each size may be: (largest, mean).  At 1/1
# the IDCTs differ by rounding (AAN in 1024ths against libjpeg's 13-bit
# one) and colour by a level; smaller sizes the same against the reduced
# reference (more where a full-size pixel was clipped to 0 or 255 before
# being reduced, as libjpeg's are).  Halved colour only roughly matches
# a box average, the more so the smaller the picture.
LIMIT = {0: (8, 0.35), 1: (16, 0.35), 2: (16, 0.35), 3: (16, 0.35)}
BOXLIMIT = (255, 15)

def sh(cmd, **kw):
    return subprocess.run(NICE + cmd, check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, **kw)

# ---- pictures ------------------------------------------------------------------
def photo(w, h, seed=1):
    """Smooth colour, hard edges and grain, like a photograph with things in it."""
    r = np.random.default_rng(seed)
    y, x = np.mgrid[0:h, 0:w].astype(float)
    a = np.stack([128 + 100 * np.sin(x / 17 + y / 29), 128 + 90 * np.cos(x / 23 - y / 11), 255 * x / max(w, 1)], -1)
    im = Image.fromarray(np.clip(a + r.normal(0, 6, a.shape), 0, 255).astype(np.uint8))
    d = ImageDraw.Draw(im)
    for i in range(12):
        x0, y0 = r.integers(0, max(w, 2)), r.integers(0, max(h, 2))
        d.ellipse((x0, y0, x0 + w // 5 + 1, y0 + h // 4 + 1), fill=tuple(int(v) for v in r.integers(0, 256, 3)))
    return im

def page(w, h, seed=2):
    """A scanned book page: off-white paper with grain, black text, a margin."""
    r = np.random.default_rng(seed)
    paper = np.clip(np.stack([238, 232, 214]) + r.normal(0, 3.5, (h, w, 3)), 0, 255).astype(np.uint8)
    im = Image.fromarray(paper)
    d = ImageDraw.Draw(im)
    size = max(8, w // 55)
    font = ImageFont.load_default(size=size)
    words = "the quick brown fox jumps over a lazy dog while floppy disks spin quietly in the old laptop".split()
    y = w // 12
    while y < h - w // 12:
        x, line = w // 10, []
        while True:
            word = words[int(r.integers(0, len(words)))]
            if x + d.textlength(" ".join(line + [word]), font=font) > w - w // 10: break
            line.append(word)
        d.text((x, y), " ".join(line), fill=(25, 22, 20), font=font)
        y += int(size * 1.5)
    return im

def save_ppm(im, path):
    im.save(path)
    return path

def cjpeg(name, src, *args):
    out = os.path.join(MADE, name + ".jpg")
    sh(["cjpeg", *args, "-outfile", out, src])
    return out

def patched(name, src, fn):
    b = bytearray(open(src, "rb").read())
    fn(b)
    out = os.path.join(MADE, name + ".jpg")
    open(out, "wb").write(bytes(b))
    return out

def sof_at(b):
    i = 2
    while i + 4 < len(b):
        m, n = b[i + 1], struct.unpack(">H", b[i + 2:i + 4])[0]
        if 0xC0 <= m <= 0xC2: return i
        i += 2 + n
    raise ValueError("no SOF")

def sampling(path):
    """Each component's sampling factors, from the frame header."""
    b = open(path, "rb").read()
    i = sof_at(b)
    return [b[i + 11 + 3 * c] for c in range(b[i + 9])]

def adobe_transform(path):
    b = open(path, "rb").read()
    i = b.find(b"Adobe")
    return b[i + 11] if i > 0 else None

def make():
    """Every test file: (name, path, what must happen)."""
    os.makedirs(MADE, exist_ok=True)
    cases = []
    def pil(name, im, expect="ok", **kw):
        p = os.path.join(MADE, name + ".jpg")
        im.save(p, **kw)
        cases.append((name, p, expect))
        return p
    ph = photo(333, 251)
    src = save_ppm(ph, os.path.join(MADE, "photo.ppm"))
    gsrc = save_ppm(ph.convert("L"), os.path.join(MADE, "photo.pgm"))
    for s, tag in ((0, "444"), (1, "422"), (2, "420")):
        pil("base" + tag, ph, quality=90, subsampling=s)
        pil("prog" + tag, ph, quality=90, subsampling=s, progressive=True)
    pil("gray", ph.convert("L"), quality=85)
    pil("grayprog", ph.convert("L"), quality=85, progressive=True)
    pil("rstpil", ph, quality=80, subsampling=2, restart_marker_blocks=5)
    for name, args in (("s411", ["-sample", "4x1"]), ("s440", ["-sample", "1x2"]), ("s31", ["-sample", "3x1"]),
                       ("s42", ["-sample", "4x2"]), ("sinv", ["-sample", "1x1,2x2,2x2"]), ("s21v", ["-sample", "2x1,1x2,1x1"]),
                       ("rst1", ["-restart", "1"]), ("rst3b", ["-restart", "3B"]), ("prst", ["-progressive", "-restart", "2B"]),
                       ("q2", ["-quality", "2"]), ("q100", ["-quality", "100"]), ("opt", ["-optimize"]),
                       ("rgb", ["-rgb"]), ("grst", ["-grayscale", "-restart", "1", "-progressive"])):
        cases.append((name, cjpeg(name, src, *args), "ok"))
    # Scan scripts: each component in its own sequential scan, and
    # progressive by bands only, and in many small bands and bits.
    for name, script, extra in (
            ("seqscans", "0;\n1;\n2;\n", []),
            ("pspec", "0,1,2: 0-0, 0, 0;\n0: 1-9, 0, 0;\n0: 10-63, 0, 0;\n1: 1-63, 0, 0;\n2: 1-63, 0, 0;\n", ["-progressive"]),
            ("pbits", "0,1,2: 0-0, 0, 2;\n0: 1-2, 0, 3;\n0: 3-63, 0, 3;\n1: 1-63, 0, 1;\n2: 1-63, 0, 1;\n"
                      "0,1,2: 0-0, 2, 1;\n0,1,2: 0-0, 1, 0;\n0: 1-63, 3, 2;\n0: 1-5, 2, 1;\n0: 6-63, 2, 1;\n"
                      "1: 1-63, 1, 0;\n2: 1-63, 1, 0;\n0: 1-63, 1, 0;\n", ["-progressive"])):
        sp = os.path.join(MADE, name + ".txt")
        open(sp, "w").write(script)
        cases.append((name, cjpeg(name, src, *extra, "-scans", sp), "ok"))
    # CMYK: PIL keeps it as it is (Adobe, no transform); ImageMagick's libjpeg as YCCK.
    pil("cmyk", ph.convert("CMYK"), quality=90, subsampling=0)
    p = os.path.join(MADE, "ycck.jpg")
    sh(["convert", src, "-colorspace", "CMYK", "-sampling-factor", "1x1", "-quality", "90", p])
    cases.append(("ycck" if adobe_transform(p) == 2 else "cmykim", p, "ok"))
    # Refused: arithmetic coding, 12-bit, lossless.
    base = os.path.join(MADE, "base420.jpg")
    cases.append(("arith", cjpeg("arith", src, "-arithmetic"), "unsupported"))
    def twelve(b): b[sof_at(b) + 4] = 12
    def lossless(b): b[sof_at(b) + 1] = 0xC3
    cases.append(("bits12", patched("bits12", base, twelve), "unsupported"))
    cases.append(("lossless", patched("lossless", base, lossless), "unsupported"))
    # Cut short: halfway, and a progressive one after its first passes.
    for name, frm, frac in (("cutbase", "base420", 0.5), ("cutprog", "prog420", 0.5), ("cutprog2", "prog420", 0.15),
                            ("cutrst", "rst1", 0.6), ("cutgray", "gray", 0.3)):
        b = open(os.path.join(MADE, frm + ".jpg"), "rb").read()
        p = os.path.join(MADE, name + ".jpg")
        open(p, "wb").write(b[:int(len(b) * frac)])
        cases.append((name, p, "short"))
    # Odd sizes.
    for w, h in ((1, 1), (17, 9), (9, 17), (4000, 10), (10, 300), (8, 8), (16, 16)):
        im = photo(w, h, seed=w * h)
        pil("odd%dx%d" % (w, h), im, quality=90, subsampling=2)
        pil("oddp%dx%d" % (w, h), im, quality=90, subsampling=2, progressive=True)
        pil("oddg%dx%d" % (w, h), im.convert("L"), quality=90)
    # A book page, where the small sizes matter.
    pg = page(1000, 1300)
    pil("page", pg, quality=85, subsampling=2)
    pil("pageprog", pg, quality=85, subsampling=2, progressive=True)
    pil("pagegray", pg.convert("L"), quality=85, progressive=True)
    return cases

# ---- comparing -------------------------------------------------------------------
def load(path):
    return np.asarray(Image.open(path)).astype(np.int32)

def box(a, f):
    """Averaged down f times, a partial box at the edge from what it covers."""
    h, w = a.shape[:2]
    H, W = -(-h // f), -(-w // f)
    pad = np.zeros((H * f, W * f) + a.shape[2:])
    cnt = np.zeros((H * f, W * f) + (1,) * (a.ndim - 2))
    pad[:h, :w] = a
    cnt[:h, :w] = 1
    sh_ = (H, f, W, f) + a.shape[2:]
    return np.rint(pad.reshape(sh_).sum((1, 3)) / cnt.reshape((H, f, W, f) + cnt.shape[2:]).sum((1, 3)))

def lowpass(a, scale):
    """What a reduced DCT makes, in floating point: each 8x8 block of the
    picture (its edges repeated, as encoders pad), only its lowest n x n
    frequencies, back to n x n pixels."""
    if a.ndim == 3: return np.stack([lowpass(a[..., c], scale) for c in range(a.shape[2])], -1)
    n, h, w = 8 >> scale, a.shape[0], a.shape[1]
    H, W = -(-h // 8), -(-w // 8)
    p = np.pad(a.astype(float), ((0, H * 8 - h), (0, W * 8 - w)), mode="edge") - 128
    def basis(size, n):                      # f = M F, JPEG's scaling (8 points' C(u) / 2)
        x, u = np.arange(size)[:, None], np.arange(n)[None, :]
        return np.where(u == 0, 1 / np.sqrt(2), 1) / 2 * np.cos((2 * x + 1) * u * np.pi / (2 * size))
    blocks = p.reshape(H, 8, W, 8).transpose(0, 2, 1, 3)
    F = np.einsum("yu,abyx,xv->abuv", basis(8, 8), blocks, basis(8, 8))
    out = np.einsum("yu,abuv,xv->abyx", basis(n, n), F[:, :, :n, :n], basis(n, n)) + 128
    out = out.transpose(0, 2, 1, 3).reshape(H * n, W * n)
    return np.clip(np.rint(out[:-(-h // (8 // n)), :-(-w // (8 // n))]), 0, 255)

def reference(path, gray):
    """libjpeg's own picture at 1/1, in grey or RGB."""
    im = Image.open(path)
    if im.mode == "CMYK":                    # djpeg will not make RGB of CMYK; PIL does (multiplying)
        a = np.asarray(im.convert("RGB")).astype(np.int32)
    else:
        # Grey from YCbCr is its Y, which djpeg gives; from an RGB JPEG
        # (Adobe, no transform) it is reckoned from R, G and B.
        y = gray and (im.mode == "L" or adobe_transform(path) != 0)
        out = subprocess.run(NICE + ["djpeg", "-dct", "int", "-nosmooth"] + (["-grayscale"] if y else []) + [path],
                             check=True, capture_output=True).stdout
        a = np.asarray(Image.open(io.BytesIO(out))).astype(np.int32)
    if gray and a.ndim == 3:
        a = (a[..., 0] * 77 + a[..., 1] * 150 + a[..., 2] * 29 + 128) >> 8
    if not gray and a.ndim == 2:
        a = np.stack([a] * 3, -1)
    return a

def decode(path, scale, mode):
    r = subprocess.run(NICE + [DEC, path, str(scale), mode], capture_output=True)
    return r.returncode, r.stdout, r.stderr.decode(errors="replace")

def check(case):
    """One file, every size and mode.  Against the low-pass reference where
    that is what the decoder makes: the brightness when it is sampled
    fully, and colour that is neither halved nor CMYK (multiplying by K
    does not commute with averaging).  Otherwise against the box average,
    loosely: halved chroma is made at its own size, which neither models."""
    name, path, expect = case
    lines, bad, stats = [], False, []
    if expect == "unsupported":
        code, _, err = decode(path, 0, "rgb")
        ok = code == 1 and "FAILED -2" in err
        return "%-7s %-12s refused: %s" % ("ok" if ok else "FAILED", name, err.strip().splitlines()[0] if err else "?"), []
    sm = sampling(path) if expect == "ok" else [0x11]
    halved = len(set(sm)) > 1
    yfull = sm[0] >> 4 == max(x >> 4 for x in sm) and sm[0] & 15 == max(x & 15 for x in sm)
    cmyk = len(sm) == 4
    for mode in ("gray", "rgb"):
        ref = reference(path, mode == "gray") if expect == "ok" else None
        for scale in range(4):
            code, out, err = decode(path, scale, mode)
            status = err.split()[0] if err else "?"
            if code or status != expect or "ERROR" in err or "runtime error" in err:
                lines.append("%s %d: %s" % (mode, scale, err.strip().splitlines()[-1] if err.strip() else "exit %d" % code))
                bad = True
                continue
            if ref is None: continue
            a = np.asarray(Image.open(io.BytesIO(out))).astype(np.int32)
            lp = ref if scale == 0 else lowpass(ref, scale)
            bx = ref if scale == 0 else box(ref, 1 << scale)
            if a.shape != lp.shape:
                lines.append("%s %d: size %s, reference %s" % (mode, scale, a.shape, lp.shape)); bad = True; continue
            el, eb = np.abs(a - lp), np.abs(a - bx)
            tight = scale == 0 or (yfull and not cmyk and (mode == "gray" or not halved))
            mx, mean = (int(el.max()), float(el.mean())) if tight else (int(eb.max()), float(eb.mean()))
            lim = LIMIT[scale] if tight else BOXLIMIT
            if mx > lim[0] or mean > lim[1]: bad = True
            stats.append((mode, scale, tight, int(el.max()), float(el.mean()), int(eb.max()), float(eb.mean())))
            lines.append("%s 1/%d %s %d %.2f" % (mode, 1 << scale, "dct" if tight else "box", mx, mean))
    return "%-7s %-12s %s" % ("FAILED" if bad else "ok", name, ";  ".join(lines) if lines else "all 8 decodes " + expect), stats

APPFLAGS = ["-m32", "-std=gnu99", "-ffreestanding", "-nostdlib", "-nostdinc", "-fno-pie", "-no-pie", "-static",
            "-fno-builtin", "-fno-common", "-O2", "-march=i386", "-mtune=pentium", "-mno-mmx", "-mno-sse", "-mno-sse2",
            "-mno-80387", "-msoft-float", "-fno-asynchronous-unwind-tables", "-fstack-protector-strong",
            "-mstack-protector-guard=global", "-fomit-frame-pointer", "-fno-tree-loop-distribute-patterns", "-w"]

def cost(scales):
    d = os.path.join(OUT, "cost")
    os.makedirs(d, exist_ok=True)
    pics = {"baseline": os.path.join(d, "strip96.jpg"), "progressive": os.path.join(d, "strip96prog.jpg")}
    if not all(map(os.path.exists, pics.values())):
        pg = page(2500, 3300).crop((0, 1600, 2500, 1696))
        pg.save(pics["baseline"], quality=85, subsampling=2)
        pg.save(pics["progressive"], quality=85, subsampling=2, progressive=True)
    steps = os.path.join(d, "steps")
    subprocess.run(["gcc", "-O2", "-o", steps, os.path.join(ROOT, "test/framecheck/steps.c")], check=True)
    runs = [(k, sc, "gray") for k in pics for sc in scales] + [(k, 2, "rgb") for k in pics]
    procs = []
    for kind, sc, mode in runs:
        v = os.path.join(d, "%s-%d-%s" % (kind, sc, mode))
        os.makedirs(v, exist_ok=True)
        pic = os.path.join(v, "picture.jpg")
        if os.path.lexists(pic): os.remove(pic)          # it may still name an older strip
        os.symlink(pics[kind], pic)
        sh(["ld", "-r", "-b", "binary", "-m", "elf_i386", "-o", "picture.o", "picture.jpg"], cwd=v)
        exe = os.path.join(v, "count")
        subprocess.run(NICE + ["gcc"] + APPFLAGS + ["-DSCALE=%d" % sc, "-DMODE=%d" % (1 if mode == "gray" else 3),
                        "-I" + os.path.join(ROOT, "src/apps/sdk"), "-I" + os.path.join(ROOT, "src/apps/lib/jpeg"), "-o", exe,
                        os.path.join(ROOT, "test/jpegtest/count.c"), os.path.join(ROOT, "src/apps/lib/jpeg/jpeg.c"),
                        os.path.join(v, "picture.o"), "-Wl,-e,_start"], check=True)
        procs.append(subprocess.Popen(NICE + [steps, exe, "1"], stdout=subprocess.PIPE, text=True))
    for (kind, sc, mode), p in zip(runs, procs):
        n = int(p.communicate()[0].split()[1])
        print("ok      %-11s 1/%d %-4s %6.1f million instructions the strip, %6.1f million the page" % (
            kind, 1 << sc, mode, n / 1e6, n * 3300 / 96 / 1e6), flush=True)
    return 0

def main():
    os.makedirs(OUT, exist_ok=True)
    if sys.argv[1:2] == ["--cost"]:
        return cost([int(x) for x in sys.argv[2:]] or [2, 3])
    subprocess.run(NICE + ["gcc", "-O1", "-g", "-fsanitize=address,undefined", "-fno-sanitize=signed-integer-overflow,shift",
                           "-fno-sanitize-recover=undefined", "-Wall", "-Wextra", "-Wno-unused-parameter",
                           "-I" + os.path.join(ROOT, "src/apps/sdk"), "-I" + os.path.join(ROOT, "src/apps/lib/jpeg"),
                           os.path.join(ROOT, "test/jpegtest/dec.c"), os.path.join(ROOT, "src/apps/lib/jpeg/jpeg.c"), "-o", DEC], check=True)
    cases = make()
    if sys.argv[1:]: cases = [c for c in cases if c[0] in sys.argv[1:]]
    with ThreadPoolExecutor(8) as ex:
        res = list(ex.map(check, cases))
    for r, _ in res: print(r)
    for mode in ("gray", "rgb"):                 # the worst and the average of each size, over every file
        for scale in range(4):
            st = [x for _, s in res for x in s if x[0] == mode and x[1] == scale]
            t = [x for x in st if x[2]]
            print("  %-4s 1/%d  against the reference%s: largest %d, mean %.2f;  against a box average: largest %d, mean %.2f" % (
                mode, 1 << scale, "" if scale == 0 else " reduced the same way", max(x[3] for x in t), np.mean([x[4] for x in t]),
                max(x[5] for x in st), np.mean([x[6] for x in st])))
    bad = sum(r.startswith("FAILED") for r, _ in res)
    print("%d of %d cases ok" % (len(res) - bad, len(res)))
    return 1 if bad else 0

if __name__ == "__main__":
    sys.exit(main())
