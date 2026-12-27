#!/usr/bin/env python3
"""pagecompare.py -- the renderer's pages against poppler's, on this PC.

    test/pdfdrawtest/pagecompare.py [OUTDIR]     (default build/pdfdraw)

Makes this test's PDFs (mkdrawpdfs.py) and pdftest's, draws every page with
build/pdfdraw/pdfdraw fitting 800x600, and the same page with pdftoppm
-gray at the same size (only as a reference: it is another renderer, with
its own smoothing), and prints the mean absolute difference per page in
255ths, the worst page last.  Pages whose fonts are the standard fourteen
not carried are listed apart: FLOPOS draws its own letters there, so they
cannot match.  OUTDIR/cmp/*.png: ours, poppler's and the difference side
by side.  Needs Pillow; without pdftoppm it only draws (and must not crash).
canvas.pdf must come close to poppler's (a page far down a canvas left
white, or a picture missing, fails), and drawn at owl's memory (6.5 MB
and 1.79) must leave nothing out and give each page's words.
"""
import os, shutil, subprocess, sys
from concurrent.futures import ThreadPoolExecutor

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
EXE = os.path.join(ROOT, "build", "pdfdraw", "pdfdraw")
NICE = ["nice", "-n", "19", "ionice", "-c3"]
STD14 = {"std14", "canvas", "tallcanvas", "classic", "forms", "twocol", "differences", "filters", "rotated", "badlength", "broken", "broken2",
         "update", "xrefstream", "tounicode", "identityh", "sealed-aes-128", "sealed-aes-256", "sealed-objstm",
         "sealed-rc4-128", "sealed-rc4-40"}

def main():
    from PIL import Image, ImageChops, ImageStat
    out = sys.argv[1] if len(sys.argv) > 1 else "build/pdfdraw"
    mine, pt, cmp_ = os.path.join(out, "mine"), os.path.join(out, "pdftest"), os.path.join(out, "cmp")
    for d in (mine, pt, cmp_): os.makedirs(d, exist_ok=True)
    env = dict(os.environ, ASAN_OPTIONS="detect_leaks=0")
    subprocess.run(NICE + [sys.executable, os.path.join(ROOT, "test", "pdfdrawtest", "mkdrawpdfs.py"), mine], check=True, capture_output=True)
    subprocess.run(NICE + [sys.executable, os.path.join(ROOT, "test", "pdftest", "mkpdfs.py"), pt], check=True, capture_output=True)
    pdfs = [os.path.join(mine, f) for f in sorted(os.listdir(mine)) if f.endswith(".pdf")]
    pdfs += [os.path.join(pt, f) for f in sorted(os.listdir(pt)) if f.endswith(".pdf") and not f.startswith(("book", "locked"))]
    poppler = shutil.which("pdftoppm")

    def one(path):
        name = os.path.basename(path)[:-4]
        pre = os.path.join(cmp_, name)
        r = subprocess.run(NICE + [EXE, path, pre], capture_output=True, text=True, env=env)
        if r.returncode: return [(name, 0, None, "FAILED: exit %d %s" % (r.returncode, (r.stdout + r.stderr)[-600:]))]
        rows = []
        for line in r.stdout.splitlines():
            w = line.split()
            if len(w) < 4 or w[0] != "page" or w[2] == "none": continue
            n = int(w[1][:-1]); pw, ph = (int(v) for v in w[2].split("x")); dpi = float(w[4]) * 72
            ours = Image.open("%s-%d.pgm" % (pre, n))
            if not poppler: rows.append((name, n, None, line)); continue
            subprocess.run(NICE + ["pdftoppm", "-gray", "-f", str(n), "-l", str(n), "-cropbox", "-r", "%.4f" % dpi,
                                   "-singlefile", path, "%s-ref-%d" % (pre, n)], check=True, capture_output=True)
            ref = Image.open("%s-ref-%d.pgm" % (pre, n)).convert("L")
            if ref.size != ours.size:                      # a pixel more or less: the same scale, cut or padded
                r2 = Image.new("L", ours.size, 255); r2.paste(ref, (0, 0)); ref = r2
            diff = ImageChops.difference(ours, ref)
            mae = ImageStat.Stat(diff).mean[0]
            both = Image.new("L", (pw * 3 + 20, ph), 128)
            both.paste(ours, (0, 0)); both.paste(ref, (pw + 10, 0)); both.paste(ImageChops.invert(diff), (2 * pw + 20, 0))
            both.save("%s-%d.png" % (pre, n))
            rows.append((name, n, mae, line))
        return rows

    with ThreadPoolExecutor(8) as ex: results = [row for rows in ex.map(one, pdfs) for row in rows]
    bad = [r for r in results if r[3].startswith("FAILED")]
    bad += [(n, k, m, "FAILED: %.2f from poppler's" % m) for n, k, m, _ in results if n == "canvas" and m is not None and m > 8]
    r = subprocess.run(NICE + [EXE, os.path.join(mine, "canvas.pdf"), os.path.join(cmp_, "owl"), "-m", "6.5", "-d", "1.79", "-t"],
                       capture_output=True, text=True, env=env)
    for line in r.stdout.splitlines():
        w = line.split()
        if w[0] == "page" and (int(w[w.index("rough") + 1]) & 2 or w[w.index("words") + 1] in ("0", "-1")):
            bad.append(("canvas at owl's memory", 0, None, "FAILED: " + line))
    for r in bad: print("FAILED  %s: %s" % (r[0], r[3]))
    if not poppler:
        print("ok  %d pages drawn (no pdftoppm here to compare with)" % len(results)); return 1 if bad else 0
    for title, group in (("standard fonts not carried (FLOPOS letters: cannot match)", [r for r in results if r[0] in STD14 and r[2] is not None]),
                         ("everything else", [r for r in results if r[0] not in STD14 and r[2] is not None])):
        if not group: continue
        print("%s:" % title)
        for name, n, mae, line in group:
            rough = line.split("rough")[1].split()[0]
            print("  %-16s page %-2d  mean difference %5.2f / 255   rough %s" % (name, n, mae, rough))
        worst = max(group, key=lambda r: r[2])
        print("  mean over %d pages %.2f; worst %s page %d: %.2f" % (len(group), sum(r[2] for r in group) / len(group), worst[0], worst[1], worst[2]))
    print("%s  pictures in %s" % ("FAILED" if bad else "ok", cmp_))
    return 1 if bad else 0

if __name__ == "__main__":
    sys.exit(main())
