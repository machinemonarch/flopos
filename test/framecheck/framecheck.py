#!/usr/bin/env python3
"""The screen the same, frame for frame, before and after (framecheck.c).

    test/framecheck/framecheck.py [--old REV] [--frames N] [--cost PLACE]

Builds framecheck.c on this PC twice: with src/kernel/mood.c and vga.c as
they are now, and as they were at REV (git; HEAD unless told).  Each makes
N frames (1200 unless told) and says what the card held after every one,
and what the background drew.  ok when every frame is byte for byte the
same and the shadow always told the truth about the card; FAILED with the
first frame that differs otherwise.

--places N visits only the first N places (a place added since REV
cannot be compared with it).  --palette instead checks the colours on the
card, place to place, as they are now (palcheck.c): back exactly as they
were after ACTIVEMATRIXMAN, six bits, the 65550's own registers untouched.

--cost PLACE (0 STILL .. 8 ACTIVEMATRIXMAN) counts instead, before and after,
the instructions of a frame at the shell (count.c, built as the kernel
is; steps.c steps through every one, each turn of a rep counted): the
background, the letters, the way to the card.  A few minutes.
"""
import argparse, os, subprocess, sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
OUT = os.path.join(ROOT, "build", "framecheck")
HERE = os.path.join(ROOT, "test", "framecheck")
PLACES = []                              # -DPLACES=N with --places

def build(name, srcdir, flags):
    exe = os.path.join(OUT, name)
    subprocess.run(["gcc", "-O2", "-w", "-fno-builtin", "-no-pie"] + flags + PLACES +
                   ["-I" + srcdir, "-I" + os.path.join(ROOT, "src", "kernel"), "-o", exe,
                    os.path.join(HERE, "framecheck.c"), os.path.join(srcdir, "vga_h.c"),
                    os.path.join(srcdir, "mood.c"), os.path.join(ROOT, "src", "kernel", "mathx.c"),
                    "-Wl,--unresolved-symbols=ignore-all"], check=True)
    return exe

KFLAGS = ["-m32", "-std=gnu99", "-ffreestanding", "-nostdlib", "-nostdinc", "-fno-pie", "-no-pie", "-static",
          "-fno-builtin", "-fno-common", "-O2", "-march=i386", "-mtune=pentium", "-mno-mmx", "-mno-sse", "-mno-sse2",
          "-mno-80387", "-msoft-float", "-fno-asynchronous-unwind-tables", "-fstack-protector-strong",
          "-mstack-protector-guard=global", "-fomit-frame-pointer", "-fno-tree-loop-distribute-patterns", "-w"]

def cost(name, srcdir, flags, place, frames=2):
    exe = os.path.join(OUT, "count-" + name)
    subprocess.run(["gcc"] + KFLAGS + flags + ["-DPLACE=%d" % place, "-DFRAMES=%d" % frames,
                    "-I" + srcdir, "-I" + os.path.join(ROOT, "src", "kernel"), "-o", exe,
                    os.path.join(HERE, "count.c"), os.path.join(srcdir, "vga_h.c"), os.path.join(srcdir, "mood.c"),
                    os.path.join(ROOT, "src", "kernel", "mathx.c"), "-Wl,--unresolved-symbols=ignore-all", "-Wl,-e,_start"], check=True)
    return subprocess.Popen(["nice", "-n", "19", os.path.join(OUT, "steps"), exe, str(frames)], stdout=subprocess.PIPE, text=True)

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--old", default="HEAD"); ap.add_argument("--frames", type=int, default=1200)
    ap.add_argument("--cost", type=int); ap.add_argument("--places", type=int)
    ap.add_argument("--palette", action="store_true")
    a = ap.parse_args()
    os.makedirs(OUT, exist_ok=True)
    if a.places: PLACES.append("-DPLACES=%d" % a.places)
    if a.palette:
        exe = os.path.join(OUT, "palcheck")
        subprocess.run(["gcc", "-O2", "-w", "-fno-builtin", "-no-pie", "-DFLOPOS_HOST_IO", "-I" + os.path.join(ROOT, "src", "kernel"),
                        "-o", exe, os.path.join(HERE, "palcheck.c"), os.path.join(ROOT, "src", "kernel", "vga.c"),
                        os.path.join(ROOT, "src", "kernel", "mood.c"), os.path.join(ROOT, "src", "kernel", "mathx.c"),
                        "-Wl,--unresolved-symbols=ignore-all"], check=True)
        sys.exit(subprocess.run([exe]).returncode)
    old = os.path.join(OUT, "old")
    os.makedirs(old, exist_ok=True)
    for f in ("mood.c", "vga.c"):
        src = subprocess.run(["git", "-C", ROOT, "show", "%s:src/kernel/%s" % (a.old, f)], check=True, capture_output=True).stdout
        open(os.path.join(old, f), "wb").write(src)
    vh = open(os.path.join(HERE, "vga_h.c")).read()
    open(os.path.join(old, "vga_h.c"), "w").write(vh)
    now = os.path.join(OUT, "now")
    os.makedirs(now, exist_ok=True)
    for f in ("mood.c", "vga.c"):
        open(os.path.join(now, f), "wb").write(open(os.path.join(ROOT, "src", "kernel", f), "rb").read())
    open(os.path.join(now, "vga_h.c"), "w").write(vh)
    # The old vga.c may not have the swap: then the canvas has no fresh asking.
    oldflags = [] if b"vga_canvas_fresh" in open(os.path.join(old, "vga.c"), "rb").read() else ["-DOLD"]
    if a.cost is not None:
        subprocess.run(["gcc", "-O2", "-o", os.path.join(OUT, "steps"), os.path.join(HERE, "steps.c")], check=True)
        ps = [cost(n, d, fl, a.cost) for n, d, fl in (("before", old, oldflags), ("after", now, []))]
        out = [p.communicate()[0].strip() for p in ps]
        print("ok      instructions a frame\n   before  %s\n   after   %s" % tuple(out))
        return
    runs = [subprocess.run([build(n, d, fl), str(a.frames)], check=True, capture_output=True, text=True).stdout.splitlines()
            for n, d, fl in (("before", old, oldflags), ("after", now, []))]
    bad = [l for l in runs[0] + runs[1] if l.startswith("shadow wrong") and not l.endswith(" 0 frames")]
    for x, y in zip(runs[0], runs[1]):
        if x != y: print("FAILED  first difference:\n   before %s\n   after  %s" % (x, y)); sys.exit(1)
    if len(runs[0]) != len(runs[1]) or bad: print("FAILED  " + " ".join(bad)); sys.exit(1)
    print("ok      %d frames the same on the card (%d different backgrounds)" %
          (a.frames, len({l.split()[2] for l in runs[1] if len(l.split()) == 3})))

if __name__ == "__main__":
    main()
