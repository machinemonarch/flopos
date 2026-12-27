#!/usr/bin/env python3
"""How long the PDF renderer would take on the laptop: an estimate.

    test/pdfdrawtest/pdfdrawspeed.py [OUTDIR]     (default build/pdfdraw)

Builds speed.c with the app's flags (and the kernel's inflate), makes the
test's PDFs (mkdrawpdfs.py), and steps through bench_page() for each page
below with inscount.c in its cache mode (the P54C's 8 KB caches, no L2,
as the 430CDT has).  Laptop cycles are estimated as mp3speed.py does: an
instruction a cycle, 66 a line read from memory, 7 a write that misses;
at 119 MHz.  An estimate, not a laptop measurement; reading the file from
the floppy is not in it.  The runs go side by side.
"""
import os, subprocess, sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "test", "audiotest"))
import mp3speed as M                                 # insns(), counter(), the cache and its costs

FLAGS = ("-m32 -std=gnu99 -ffreestanding -nostdlib -nostdinc -fno-pie -fno-pic -fno-builtin -fno-common "
         "-O2 -march=i386 -mtune=pentium -mno-mmx -mno-sse -mno-sse2 -mno-80387 -msoft-float "
         "-fno-asynchronous-unwind-tables -fno-unwind-tables -fstack-protector-strong "
         "-mstack-protector-guard=global -fomit-frame-pointer -fno-tree-loop-distribute-patterns -w").split()
CASES = [("book.pdf", 0, "cold", "a page of book text (CFF fonts), first page drawn"),
         ("book.pdf", 0, "warm", "the same page again (fonts and glyphs kept)"),
         ("book.pdf", 1, "warm", "a table, a picture, a gradient (fonts kept)"),
         ("images.pdf", 0, "cold", "eleven pictures, two of them JPEG"),
         ("paths.pdf", 0, "cold", "shapes, strokes, dashes"),
         ("fonts.pdf", 0, "cold", "every font kind, first drawn")]

def main():
    out = sys.argv[1] if len(sys.argv) > 1 else "build/pdfdraw"
    bdir = os.path.join(out, "speed")
    pdfs = os.path.join(out, "speedpdfs")
    os.makedirs(bdir, exist_ok=True)
    M.OUT = bdir
    subprocess.run(M.NICE + [sys.executable, os.path.join(ROOT, "test", "pdfdrawtest", "mkdrawpdfs.py"), pdfs], check=True, capture_output=True)
    exe = os.path.join(bdir, "speed")
    libs = ["pdfdraw", "pdf", "raster", "jpeg"]
    src = [os.path.join(ROOT, "test/pdfdrawtest/speed.c")]
    for l in libs:
        d = os.path.join(ROOT, "src/apps/lib", l)
        src += sorted(os.path.join(d, f) for f in os.listdir(d) if f.endswith(".c"))
    inc = ["-I" + os.path.join(ROOT, "src/apps/sdk")] + ["-I" + os.path.join(ROOT, "src/apps/lib", l) for l in libs]
    kobj = os.path.join(bdir, "kernel.o")
    r = M.sh(M.NICE + ["gcc"] + FLAGS + ["-I" + os.path.join(ROOT, "src/kernel"), "-r", "-o", kobj,
                                         os.path.join(ROOT, "src/kernel/inflate.c"), os.path.join(ROOT, "test/pdfdrawtest/kspeed.c")])
    if r.returncode: print(r.stderr); sys.exit("FAILED: the kernel's inflate did not build")
    r = M.sh(M.NICE + ["gcc"] + FLAGS + inc + ["-static", "-Wl,--build-id=none", "-o", exe] + src + [kobj])
    if r.returncode: print(r.stderr); sys.exit("FAILED: speed.c did not build")
    for f, pg, mode, _ in CASES:
        if subprocess.run([exe, mode, os.path.join(pdfs, f), str(pg)]).returncode: sys.exit("FAILED: speed %s %s did not finish" % (mode, f))
    ins = M.counter()
    syms, code = exe + ".syms", exe + ".insns"
    open(syms, "w").write(M.sh(["nm", "-n", exe]).stdout)
    open(code, "w").write(M.insns(exe))
    env = dict(os.environ, INSCOUNT_CACHE=M.CACHE)
    procs = [subprocess.Popen(M.NICE + [ins, syms, code, "bench_page", exe, mode, os.path.join(pdfs, f), str(pg)],
                              stdout=subprocess.PIPE, text=True, env=env) for f, pg, mode, _ in CASES]
    for (f, pg, mode, what), p in zip(CASES, procs):
        tot = [0] * 7
        for line in p.communicate()[0].splitlines():
            w = line.split()
            if w[1] == "*": tot[0] = int(w[0]); continue
            for i, v in enumerate(w[2:]): tot[i + 1] += int(v)
        cyc = M.proxy(tot)
        print("%-48s %7.2fM instructions, %7d read misses, %7d write misses: about %.2f s on the laptop (estimate)"
              % (what, tot[0] / 1e6, tot[1] + tot[3], tot[5], cyc / 119e6))

if __name__ == "__main__":
    main()
