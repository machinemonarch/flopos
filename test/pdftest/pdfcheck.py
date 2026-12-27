#!/usr/bin/env python3
"""pdfcheck.py -- the PDF library against its test files (run by pdftest.sh).

    pdfcheck.py OUT [NAME ...] [--validate] [--real]

OUT is build/pdftest (pdftest built there).  The made files (mkpdfs.py)
must give exactly the paragraphs their .want files hold.  --validate
reads the made files with pdftotext instead, to show the files themselves
are right.  --real compares the library with pdftotext on real files:
the PDFs in the repo's reference/ folder and some made by Ghostscript,
by the words on each page in order.  Prints ok or FAILED per file.
"""
import collections, concurrent.futures, difflib, os, re, subprocess, sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))

def pages_of(text):
    """'== page N' sections, each a list of paragraph lines."""
    pages, cur = [], None
    for line in text.splitlines():
        m = re.match(r"== page (\d+)", line)
        if m: cur = []; pages.append(cur); continue
        if cur is not None and line.strip(): cur.append(line.rstrip())
    return pages

def run(exe, pdf, *args):
    r = subprocess.run([exe, *args, pdf], capture_output=True, text=True, errors="replace", timeout=300,
                       env=dict(os.environ, ASAN_OPTIONS="detect_leaks=0"))
    return r.returncode, r.stdout, r.stderr

def check_made(exe, pdf):
    name = os.path.basename(pdf)[:-4]
    want = pages_of(open(pdf[:-4] + ".want").read())
    args = []
    if name.startswith("locked"):
        rc, out, err = run(exe, pdf)
        if "password" not in out: return "FAILED  %s: opened without its password: %s" % (name, out[:80])
        rc, out, err = run(exe, pdf, "-p", "wrong")
        if "password" not in out: return "FAILED  %s: opened with a wrong password" % name
        args = ["-p", "secret"]
    rc, out, err = run(exe, pdf, *args)
    if rc or "ERROR" in err or "runtime error" in err:
        return "FAILED  %s: exit %d %s" % (name, rc, (err.strip().splitlines() or [""])[-1][:200])
    got = pages_of(out)
    if name == "far" and " repaired" in out.split("\n")[0]:
        return "FAILED  far: its index was not followed past 2 GB (it was found by scanning)"
    if len(got) != len(want): return "FAILED  %s: %d pages, wanted %d" % (name, len(got), len(want))
    for i, (g, w) in enumerate(zip(got, want)):
        if g != w:
            for k in range(max(len(g), len(w))):
                a = g[k] if k < len(g) else "(none)"; b = w[k] if k < len(w) else "(none)"
                if a != b:
                    return "FAILED  %s page %d paragraph %d:\n     got  %s\n     want %s" % (name, i + 1, k + 1, a[:150], b[:150])
    return "ok      %s (%d pages)" % (name, len(got))

def words(s): return re.findall(r"\w+", s.lower())

def validate(pdf):
    name = os.path.basename(pdf)[:-4]
    want = pages_of(open(pdf[:-4] + ".want").read())
    args = ["-upw", "secret"] if name.startswith("locked") else []
    r = subprocess.run(["pdftotext", "-q", *args, pdf, "-"], capture_output=True, text=True, errors="replace")
    got = [words(p) for p in r.stdout.split("\f")]
    for i, w in enumerate(want):
        ww = words(" ".join(p.lstrip("# ") for p in w))
        if i >= len(got) or set(ww) - set(got[i]):
            return "FAILED  %s (pdftotext) page %d: %s" % (name, i + 1, " ".join(sorted(set(ww) - set(got[i] if i < len(got) else [])))[:120])
    return "ok      %s (pdftotext agrees)" % name

# ---- real files ---------------------------------------------------------------------------
def gs_files(d):
    """PostScript set in Ghostscript's fonts, made into PDFs: its own way of
    writing fonts (embedded, subset), and RC4 sealing."""
    os.makedirs(d, exist_ok=True)
    made = []
    ps = ["%!PS", "/Helvetica-Bold findfont 16 scalefont setfont 72 740 moveto (A heading in bold, with accents: \\351\\340\\366) show",
          "/Times-Roman findfont 11 scalefont setfont"]
    y = 710
    text = open(os.path.join(HERE, "mkpdfs.py")).read().split('"""')[1].split()
    for i in range(0, len(text), 12):
        ps.append("72 %d moveto (%s) show" % (y, " ".join(text[i:i + 12]).replace("(", "").replace(")", "").replace("\\", "")))
        y -= 14
        if y < 60: ps.append("showpage"); y = 740
    ps += ["/Courier findfont 10 scalefont setfont 72 %d moveto (fixed width text 0123) show" % (y - 14), "showpage"]
    src = os.path.join(d, "gs.ps")
    open(src, "w").write("\n".join(ps) + "\n")
    for name, extra in (("gs-plain", []), ("gs-rc4", ["-sOwnerPassword=owner", "-dEncryptionR=3", "-dKeyLength=128"])):
        out = os.path.join(d, name + ".pdf")
        if not os.path.exists(out):
            subprocess.run(["gs", "-q", "-dNOPAUSE", "-dBATCH", "-dSAFER", "-sDEVICE=pdfwrite", *extra, "-o", out, src],
                           check=True, capture_output=True)
        made.append(out)
    return made

def reference_files():
    d = ROOT
    for _ in range(5):
        if os.path.isdir(os.path.join(d, "reference")):
            return sorted(os.path.join(d, "reference", f) for f in os.listdir(os.path.join(d, "reference")) if f.lower().endswith(".pdf"))
        d = os.path.dirname(d)
    return []

def check_real(exe, pdf):
    name = os.path.basename(pdf)
    rc, out, err = run(exe, pdf)
    if rc or "ERROR" in err or "runtime error" in err:
        return "FAILED  %s: exit %d %s" % (name, rc, (err.strip().splitlines() or [""])[-1][:200])
    got = pages_of(out)
    r = subprocess.run(["pdftotext", "-q", pdf, "-"], capture_output=True, text=True, errors="replace")
    ref = r.stdout.split("\f")
    # Two measures over all the words: how many of pdftotext's words (three
    # letters or more) come out (headers and page numbers are left out on
    # purpose, so not all), and how much of the order agrees.  Diagrams and
    # schematics have no reading order; they pull the second down.
    order = total = found = want = 0
    for i, g in enumerate(got):
        a, b = words(" ".join(g)), words(ref[i] if i < len(ref) else "")
        if not a and not b: continue
        order += difflib.SequenceMatcher(None, a, b, autojunk=False).ratio() * len(b)
        total += len(b)
        ca, cb = collections.Counter(w for w in a if len(w) > 2), collections.Counter(w for w in b if len(w) > 2)
        found += sum((ca & cb).values()); want += sum(cb.values())
    if not total:
        if not words(r.stdout): return "ok      %s: %d pages, no text (scanned; pdftotext finds none either)" % (name, len(got))
        return "FAILED  %s: no text" % name
    rec, order = found / max(1, want), order / total
    verdict = "ok    " if rec >= 0.9 and order >= 0.8 else "FAILED"
    return "%s  %s: %d pages, %.1f%% of pdftotext's words, %.1f%% in the same order" % (
        verdict, name, len(got), rec * 100, order * 100)

def main():
    out = sys.argv[1]
    names = [a for a in sys.argv[2:] if not a.startswith("--")]
    exe = os.path.join(out, "pdftest")
    pdfs = os.path.join(out, "pdfs")
    subprocess.run([sys.executable, "-I", os.path.join(HERE, "mkpdfs.py"), pdfs, "--far"], check=True)
    made = sorted(os.path.join(pdfs, f) for f in os.listdir(pdfs) if f.endswith(".pdf") and not f.startswith("gs-")
                  and (not names or f[:-4] in names))
    jobs = []
    with concurrent.futures.ThreadPoolExecutor(8) as ex:
        if "--validate" in sys.argv:
            jobs = [ex.submit(validate, f) for f in made]
        elif "--real" in sys.argv:
            jobs = [ex.submit(check_real, exe, f) for f in reference_files() + gs_files(pdfs)]
        else:
            jobs = [ex.submit(check_made, exe, f) for f in made]
        bad = 0
        for j in jobs:
            line = j.result()
            bad |= line.startswith("FAILED")
            print(line)
    sys.exit(1 if bad else 0)

if __name__ == "__main__":
    main()
