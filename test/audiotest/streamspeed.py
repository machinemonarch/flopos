#!/usr/bin/env python3
"""browzer's stream refill on this PC: instructions a second of sound, by function.

    test/audiotest/streamspeed.py [--tenths N] [--out DIR] FILE ...

Builds streamspeed.c with browzer's flags and its audio libraries (as they
are here), then counts with inscount.c, from the first refill on, the first
N tenths of a second (default 20) of each FILE decoded and brought to the
card the way feed() in browzer.c does it.  Prints each file's instructions
a second of sound in all, then the functions that take most.  PC counts,
not laptop cycles: for comparing formats and before with after.  --out DIR:
also each FILE's bytes for the card, whole, in DIR (NAME.raw), to compare
two builds' output.
"""
import importlib.util, os, subprocess, sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
spec = importlib.util.spec_from_file_location("mp3speed", os.path.join(ROOT, "test", "audiotest", "mp3speed.py"))
M = importlib.util.module_from_spec(spec); spec.loader.exec_module(M)
OUT = os.environ.get("STREAMSPEED_OUT") or os.path.join(ROOT, "build", "audiotest", "streamspeed")
LIBS = ["src/apps/lib/audio", "src/apps/lib/bits", "src/apps/lib/dsp"]
M.OUT = OUT                              # inscount is built there too

def build():
    os.makedirs(OUT, exist_ok=True)
    exe = os.path.join(OUT, "streamspeed")
    src = [os.path.join(ROOT, "test", "audiotest", "streamspeed.c")]
    for d in LIBS:
        src += sorted(os.path.join(ROOT, d, f) for f in os.listdir(os.path.join(ROOT, d)) if f.endswith(".c"))
    inc = ["-I" + os.path.join(ROOT, d) for d in LIBS + ["src/apps/sdk"]]
    r = M.sh(M.NICE + ["gcc"] + M.FLAGS + inc + ["-static", "-Wl,--build-id=none", "-o", exe] + src)
    if r.returncode: print(r.stderr[-3000:]); sys.exit("FAILED: streamspeed.c did not build")
    return exe

def main():
    a = sys.argv[1:]
    tenths, out = 20, None
    while a and a[0].startswith("--"):
        if a[0] == "--tenths": tenths = int(a[1])
        elif a[0] == "--out": out = a[1]
        a = a[2:]
    if not a: sys.exit(__doc__)
    exe, ins = build(), M.counter()
    syms, code = exe + ".syms", exe + ".insns"
    open(syms, "w").write(M.sh(["nm", "-n", exe]).stdout)
    open(code, "w").write(M.insns(exe))
    runs = {f: subprocess.Popen(M.NICE + [ins, syms, code, "refill", exe, "--tenths", str(tenths), f, os.devnull],
                                stdout=subprocess.PIPE, text=True) for f in a}
    if out:
        os.makedirs(out, exist_ok=True)
        for f in a:
            r = subprocess.run(M.NICE + [exe, f, os.path.join(out, os.path.basename(f) + ".raw")])
            if r.returncode: print("FAILED: %s did not play to its end (%d)" % (f, r.returncode))
    for f, p in runs.items():
        rows = [l.split() for l in p.communicate()[0].splitlines()]
        total = next((int(w[0]) for w in rows if w[1] == "*"), 0)
        per = total * 10 // tenths
        print("%-12s %6.1fM instructions a second of sound" % (os.path.basename(f), per / 1e6))
        for w in sorted((w for w in rows if w[1] != "*"), key=lambda w: -int(w[0]))[:8]:
            print("    %6.2fM  %s" % (int(w[0]) * 10 / tenths / 1e6, w[1]))

if __name__ == "__main__":
    main()
