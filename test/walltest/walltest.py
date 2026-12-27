#!/usr/bin/env python3
"""The wall between apps and the system, tried by an app that breaks the rules.

    test/walltest/walltest.py [IMAGE]

Builds test/walltest/rogue.c as an app, puts it on a scratch copy of the
image (dist/flopos.img unless named) and runs it once for each rule it
breaks, each on its own machine, all at once (FLOPOS_JOBS=2: two at a
time).  Each time the app must be
closed with the right sentence, and FLOPOS must still answer afterwards.
Prints ok or FAILED for each.
"""
import os, shutil, subprocess, sys, tempfile
from concurrent.futures import ThreadPoolExecutor

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
CASES = [(0, r"\[rogue\] behaving"),
         (1, "closed: it reached outside its own memory"),
         (2, "closed: it reached outside its own memory"),
         (3, "closed: it tried something only the system may do"),
         (4, "closed: it tried something only the system may do"),
         (5, "closed: it handed over memory that is not its own"),
         (6, "closed: it handed over memory that is not its own"),
         (7, "closed: it handed over memory that is not its own"),
         (8, "closed: it reached outside its own memory"),
         (9, "closed: it answered a call nobody made"),
         (10, r"\[rogue\] refused"),
         (11, "closed: it reached outside its own memory"),
         (12, "closed: it handed over memory that is not its own"),
         (13, "closed: its stack was overrun"),
         (14, "closed: it wrote over its own program"),
         (15, "closed: it reached outside its own memory"),
         (16, "closed: it reached outside its own memory"),
         (17, "closed: it handed over memory that is not its own"),
         (18, r"\[rogue\] borrowed memory came back wiped")]

def main():
    img = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, "dist", "flopos.img")
    r = subprocess.run(["make", "-s", "-C", ROOT, "build/walltest/rogue.app"], capture_output=True, text=True)
    if r.returncode: print("FAILED  the rogue app does not build\n" + r.stderr[-400:]); sys.exit(1)
    tmp = tempfile.mkdtemp(prefix="flopos-walltest.")
    try:
        work = os.path.join(tmp, "t.img")
        shutil.copy(img, work)
        subprocess.run(["mdel", "-i", work, "::OWL.APP"], capture_output=True)    # room on a full floppy: owl is not in this
        subprocess.run(["mcopy", "-i", work, os.path.join(ROOT, "build", "walltest", "rogue.app"), "::ROGUE.APP"], check=True)
        def one(case):
            n, want = case
            steps = ["type:rogue %d\\n=>%s" % (n, want), r"type:version\n=>FLOPOS \d", r"type:inventory\n=>\[inventory\] / \d+ things"]
            out = os.path.join(tmp, "out%d" % n)
            r = subprocess.run([sys.executable, os.path.join(ROOT, "test", "bench", "bench.py"), work, out] + steps,
                               capture_output=True, text=True)
            lines = [l for l in r.stdout.splitlines() if l.startswith(("ok", "FAILED"))]
            log = os.path.join(out, "serial.log")
            if os.path.exists(log) and b"still here" in open(log, "rb").read():
                lines.append("FAILED  rogue %d got past the wall" % n)
            good = len(lines) == len(steps) and all(l.startswith("ok") for l in lines)
            return ("ok      rogue %d" % n) if good else "\n".join(lines or ["FAILED  rogue %d: no answer" % n]), good
        with ThreadPoolExecutor(int(os.environ.get("FLOPOS_JOBS", len(CASES)))) as pool:   # fewer at once on a shared PC
            res = list(pool.map(one, CASES))
        print("\n".join(t for t, _ in res))
        sys.exit(0 if all(g for _, g in res) else 1)
    finally:
        shutil.rmtree(tmp, ignore_errors=True)

if __name__ == "__main__":
    main()
