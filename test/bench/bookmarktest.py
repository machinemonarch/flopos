#!/usr/bin/env python3
"""Do the floppy's own bookmarks still open?  Each secure one of the default
bookmarks (tools/build/mkimage.py) is opened once over the real network, in
an emulator of its own at the laptop's speed, six at a time.

    test/bench/bookmarktest.py IMAGE WORKDIR [--old IMAGE] [--wire]

IMAGE is a floppy with the wire on (make ... WIRE=1).  Prints ok or FAILED
for each site, with the seconds its first page took and, for a failure, the
wire's last word.  WORKDIR/NN/ keeps what FLOPOS said (serial.log).
    --old IMAGE   opens them with that build too and prints both times:
                  what a change to the network or to TLS cost a first visit
    --wire        prints what the wire said about each certificate as well
Needs the internet and qemu-system-i386; it cannot run in a sandbox without
outside names.  Every run is a new start, so each site pays for setting the
clock and for asking about its authorities, as the first page of a session
does.

Run it after any change to TLS, certificates, TCP or the network: the local
test servers answer the way OpenSSL does, and real ones do not always (one
of these hangs up a second after the handshake if nothing is asked of it).
"""
import argparse, os, re, shutil, subprocess, sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
CAME = r"\[web\] ([0-9][0-9][0-9] |It could not|The secure|Could not|No answer|Stopped)"


def sites():
    src = open(os.path.join(ROOT, "tools", "build", "mkimage.py"), encoding="utf-8").read()
    block = src[src.index("DEFAULT_MARKS = ["):]
    return re.findall(r'\("(https://[^"]+)"', block[:block.index("]\n")])


def start(image, out, url):
    shutil.rmtree(out, ignore_errors=True); os.makedirs(out)
    os.symlink("/dev/null", os.path.join(out, "sound.wav"))
    return subprocess.Popen(["timeout", "240", sys.executable, "-I", os.path.join(HERE, "bench.py"), image, out,
                             "--slow", "--real", "--site", os.path.join(ROOT, "build", "songs"), url + "=>" + CAME],
                            stdout=open(os.path.join(out, "run.log"), "w"), stderr=subprocess.STDOUT)


def result(out):
    """(came, seconds, the wire's lines about it)"""
    run = open(os.path.join(out, "run.log"), errors="replace").read()
    try: wire = open(os.path.join(out, "serial.log"), errors="replace").read().splitlines()
    except OSError: wire = []
    m = re.search(r"\(([\d.]+) s\)", run)
    said = [l for l in wire if re.match(r"\[(revoke|tcp)\]|\[web\] (\d\d\d |It could|The secure|Could not|No answer)|\[tls\] \S+ could not", l)]
    said = [l for l in said if not re.match(r"\[revoke\] (nts|time)\.", l)]
    came = any(re.match(r"\[web\] [23]\d\d ", l) for l in said) and not any("It could not" in l for l in said)
    return came, float(m.group(1)) if m else 0.0, said


def run_all(image, wd, urls):
    got = []
    for at in range(0, len(urls), 6):
        batch = [(start(image, os.path.join(wd, "%02d" % (at + k)), u), os.path.join(wd, "%02d" % (at + k))) for k, u in enumerate(urls[at:at + 6])]
        for p, out in batch:
            p.wait()
            got.append(result(out))
    return got


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("image"); ap.add_argument("workdir"); ap.add_argument("--old"); ap.add_argument("--wire", action="store_true")
    a = ap.parse_args()
    os.makedirs(os.path.join(ROOT, "build", "songs"), exist_ok=True)
    urls = sites()
    new = run_all(os.path.abspath(a.image), os.path.join(os.path.abspath(a.workdir), "new"), urls)
    old = run_all(os.path.abspath(a.old), os.path.join(os.path.abspath(a.workdir), "old"), urls) if a.old else None
    failed = 0
    for i, u in enumerate(urls):
        came, secs, said = new[i]
        failed += not came
        line = "%-7s %s  (%.1f s" % ("ok" if came else "FAILED", u, secs)
        if old: line += "; the old build %s%.1f s" % ("" if old[i][0] else "FAILED, ", old[i][1])
        line += ")"
        if not came: line += ": " + (said[-1] if said else "the wire said nothing")
        print(line)
        if a.wire:
            for l in said: print("        " + l[:160])
    if old: print("all of them: %.1f s; the old build %.1f s" % (sum(n[1] for n in new), sum(o[1] for o in old)))
    sys.exit(1 if failed else 0)


if __name__ == "__main__":
    main()
