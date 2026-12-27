#!/usr/bin/env python3
"""How long the raster library would take on the laptop: an estimate.

    test/rastertest/rasterspeed.py

Builds speed.c with the app's flags and steps through each of its pages
(a page of text with the glyph cache cold, the same warm, a page-sized
rectangle with round corners, a page-high circle) with inscount.c in its
cache mode (the P54C's 8 KB caches, no L2, as the 430CDT has).  Laptop
cycles are estimated as mp3speed.py does: an instruction a cycle, 66 a
line read from memory, 7 a write that misses; at 119 MHz.  An estimate,
not a laptop measurement.  The four run side by side.
"""
import os, subprocess, sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "test", "audiotest"))
import mp3speed as M                                 # insns(), counter(), the cache and its costs

OUT = os.path.join(ROOT, "build", "raster", "speed")
FLAGS = ("-m32 -std=gnu99 -ffreestanding -nostdlib -nostdinc -fno-pie -fno-pic -fno-builtin -fno-common "
         "-O2 -march=i386 -mtune=pentium -mno-mmx -mno-sse -mno-sse2 -mno-80387 -msoft-float "
         "-fno-asynchronous-unwind-tables -fno-unwind-tables -fstack-protector-strong "
         "-mstack-protector-guard=global -fomit-frame-pointer -fno-tree-loop-distribute-patterns -w").split()
MODES = [("text", "a text page, cache cold"), ("warm", "a text page, cache warm"),
         ("shape", "a page-sized rounded rectangle"), ("circle", "a page-high circle")]

def main():
    os.makedirs(OUT, exist_ok=True)
    M.OUT = OUT
    subprocess.run([sys.executable, os.path.join(ROOT, "test", "rastertest", "mkfonts.py"), OUT], check=True, capture_output=True)
    exe = os.path.join(OUT, "speed")
    lib = sorted(os.path.join(ROOT, "src/apps/lib/raster", f) for f in os.listdir(os.path.join(ROOT, "src/apps/lib/raster")) if f.endswith(".c"))
    r = M.sh(M.NICE + ["gcc"] + FLAGS + ["-I" + os.path.join(ROOT, "src/apps/sdk"), "-I" + os.path.join(ROOT, "src/apps/lib/raster"),
              "-static", "-Wl,--build-id=none", "-o", exe, os.path.join(ROOT, "test/rastertest/speed.c")] + lib)
    if r.returncode: print(r.stderr); sys.exit("FAILED: speed.c did not build")
    font = os.path.join(OUT, "bench.ttf")
    for mode, _ in MODES:
        if subprocess.run([exe, mode, font]).returncode: sys.exit("FAILED: speed %s did not finish" % mode)
    ins = M.counter()
    syms, code = exe + ".syms", exe + ".insns"
    open(syms, "w").write(M.sh(["nm", "-n", exe]).stdout)
    open(code, "w").write(M.insns(exe))
    env = dict(os.environ, INSCOUNT_CACHE=M.CACHE)
    procs = [subprocess.Popen(M.NICE + [ins, syms, code, "bench_page", exe, mode, font], stdout=subprocess.PIPE, text=True, env=env)
             for mode, _ in MODES]
    for (mode, what), p in zip(MODES, procs):
        tot = [0] * 7
        for line in p.communicate()[0].splitlines():
            w = line.split()
            if w[1] == "*": tot[0] = int(w[0]); continue
            for i, v in enumerate(w[2:]): tot[i + 1] += int(v)
        cyc = M.proxy(tot)
        print("%-32s %6.2fM instructions, %6d code + %7d data read misses, %7d write misses: about %.2f s on the laptop (estimate)"
              % (what, tot[0] / 1e6, tot[1], tot[3], tot[5], cyc / 119e6))

if __name__ == "__main__":
    main()
