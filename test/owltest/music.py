#!/usr/bin/env python3
"""owl opened from the inventory while music plays off the same CD.

    test/owltest/music.py [IMAGE] [--runs N] [--slow]

The laptop said "OWL.APP did not load: it is damaged." twice like this: an
mp3 playing from the CD, the inventory in a CD folder of PDFs with long
names, Enter pressed on one while the inventory was still reading its
details, then (back from owl) on another.  Here: a CD with a 320 kbps mp3
and such PDFs; each run starts the music, goes into the folder and opens
three PDFs in turn, Enter pressed at a different moment of the details'
reading each run.  N runs (default 12), 6 at a time, each its own machine
through test/bench/bench.py.  Prints ok or FAILED a run, and how many
passed; build/owl/music/RUN/serial.log keeps what was said.
"""
import os, shutil, subprocess, sys, concurrent.futures as cf

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
OUT = os.path.join(ROOT, "build", "owl", "music")
BENCH = os.path.join(ROOT, "test", "bench", "bench.py")
NICE = ["nice", "-n", "19", "ionice", "-c3"]

# Long names (one in a folder of its own on the CD): long,
# with dots, commas and spaces.
NAMES = ["Practical.Workshop.Manual.Made.Simple.10.Strategies.for.Repairing.Bicycles.pdf",
         "HAROLD T. EXAMPLE, B.A. - A FIRST BOOK IN DRAWING.pdf",
         "Zz three pages.pdf"]

def cd():
    """The CD: Books/ with the PDFs, then zzsong.mp3 (last in the list)."""
    iso = os.path.join(OUT, "music.iso")
    if os.path.exists(iso): return iso
    sys.path.insert(0, os.path.join(ROOT, "test", "audiotest"))
    import oddmp3
    pdfs = os.path.join(ROOT, "build", "owl", "pdfs")
    if not os.path.exists(os.path.join(pdfs, "book300.pdf")):
        subprocess.run([sys.executable, "-I", os.path.join(ROOT, "test", "pdftest", "mkpdfs.py"), pdfs], check=True,
                       stdout=subprocess.DEVNULL)
    d = os.path.join(OUT, "cd")
    shutil.rmtree(d, ignore_errors=True); os.makedirs(os.path.join(d, "Books"))
    for src, name in zip(("book300.pdf", "twocol.pdf", "book300.pdf"), NAMES):
        shutil.copyfile(os.path.join(pdfs, src), os.path.join(d, "Books", name))
    short = oddmp3.music
    oddmp3.music = lambda rate: short(rate, 240)        # four minutes: it plays the whole run through
    open(os.path.join(d, "zzsong.mp3"), "wb").write(oddmp3.lame(44100, 2, 1, 320))
    subprocess.run(["genisoimage", "-quiet", "-J", "-joliet-long", "-r", "-o", iso + ".tmp", d], check=True)
    os.replace(iso + ".tmp", iso)
    return iso

def steps(k):
    """Run k: the moment Enter comes after the bar lands on a PDF."""
    pause = ["", "wait:0.2", "wait:0.4", "wait:0.6", "wait:1", "wait:2"][k % 6]
    s = [r"type:inventory\n=>\[inventory\] /", r"key:tab=>\[inventory\] CD: \d+ things",
         "key:end", r"key:ret=>\[player\] (kind|play )", "wait:2",
         "key:home", r"key:ret=>\[inventory\] CD:/?Books \d+ things"]
    for i in range(len(NAMES)):
        if i: s.append("key:down")
        if pause: s.append(pause)
        s.append(r"key:ret=>(\[owl\] opened |did not load|would not open|\[wall\] app fault)")
        s.append(r"key:esc=>\[app\] INVENT")
        s.append("wait:1")
    return s

def one(img, iso, k, slow):
    out = os.path.join(OUT, "run%02d" % k)
    cmd = NICE + [sys.executable, "-I", BENCH, img, out] + steps(k) + ["--cd", iso] + (["--slow"] if slow else []) + \
          ["--netdev", "socket,id=n0,udp=127.0.0.1:9,localaddr=127.0.0.1:0"]
    r = subprocess.run(cmd, capture_output=True, text=True)
    log = os.path.join(out, "serial.log")
    text = open(log, encoding="latin-1").read() if os.path.exists(log) else ""
    bad = [l for l in r.stdout.splitlines() if l.startswith("FAILED")]
    if "did not load" in text: bad.append("did not load: " + text[text.index("did not load") - 20:].split("\n")[0])
    if "app fault" in text: bad.append("an app fault")
    opened = text.count("[owl] opened ")
    if opened < len(NAMES): bad.append("owl opened %d of %d" % (opened, len(NAMES)))
    if "[player] kind" not in text and "[player] play" not in text: bad.append("no music")
    return k, bad

def main():
    args = sys.argv[1:]
    runs = int(args[args.index("--runs") + 1]) if "--runs" in args else 12
    img = next((a for a in args if a.endswith(".img")), os.path.join(ROOT, "dist", "flopos.img"))
    os.makedirs(OUT, exist_ok=True)
    iso = cd()
    good = 0
    with cf.ThreadPoolExecutor(6) as ex:
        for k, bad in ex.map(lambda k: one(img, iso, k, "--slow" in args), range(runs)):
            good += not bad
            print(("FAILED  run%02d\n        %s" % (k, "\n        ".join(bad))) if bad else "ok      run%02d" % k)
    print("%d of %d" % (good, runs))
    sys.exit(0 if good == runs else 1)

if __name__ == "__main__":
    main()
