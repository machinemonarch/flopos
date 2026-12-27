#!/usr/bin/env python3
"""lib/textfile on this PC (tf.c, with the compiler's memory checker).

    test/textfiletest/textfiletest.py

Checks, one line each, ok or FAILED: the DOS (437) and Windows (1252)
tables against Python's; files read and written again byte for byte in
each encoding (every byte, random bytes, the made-up WAVES.NFO, UTF-8 with
broken and four-byte characters); the guesses; and what is drawn for box
drawing and blocks.  Made-up files only.
"""
import os, random, subprocess, sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
OUT = os.path.join(ROOT, "build", "textfile")
sys.path.insert(0, os.path.join(ROOT, "test", "owltest"))
import mkbooks

def main():
    os.makedirs(OUT, exist_ok=True)
    tf = os.path.join(OUT, "tf")
    subprocess.run(["gcc", "-O1", "-g", "-fsanitize=address,undefined", "-fno-sanitize-recover=undefined", "-w",
                    "-Isrc/apps/sdk", "-Isrc/apps/lib/textfile", "-o", tf, "test/textfiletest/tf.c",
                    "src/apps/lib/textfile/textfile.c"], cwd=ROOT, check=True)
    run = lambda *a, data=b"": subprocess.run([tf] + [str(x) for x in a], input=data, capture_output=True)
    bad = 0
    def say(name, ok, why=""):
        nonlocal bad
        bad += not ok
        print(("ok      " if ok else "FAILED  ") + name + ("" if ok else "  " + why))

    for enc, codec in ((2, "cp437"), (1, "cp1252")):
        got = [int(x, 16) for x in run("table", enc).stdout.split()]
        want = []
        for b in range(0x80, 0x100):
            try: want.append(ord(bytes([b]).decode(codec)))
            except UnicodeDecodeError: want.append(0)
        diff = [hex(0x80 + i) for i in range(128) if got[i] != want[i]]
        say("table " + codec, not diff, " ".join(diff[:8]))

    mkbooks.nfo(OUT)
    nfo = open(os.path.join(OUT, "WAVES.NFO"), "rb").read()
    rnd = random.Random(7)
    files = {"every byte": bytes(range(256)) * 3, "WAVES.NFO": nfo,
             "UTF-8": "plain, café, ╔═╗ ▀▄ “q” \U0001F600 א".encode() + b"\xff\xc3\x28\xed\xa0\x80\xe2\x82",
             "CR LF and tabs": b"a\r\n\tb\rc\n\x1a\x00rest"}
    for i in range(300): files["random %d" % i] = bytes(rnd.randrange(256) for _ in range(rnd.randrange(1, 400)))
    for enc in (0, 1, 2):
        fails = [n for n, d in files.items() if run("trip", enc, data=d).returncode]
        say("byte for byte, encoding %d, %d files" % (enc, len(files)), not fails, ", ".join(fails[:4]))

    guesses = [("WAVES.NFO", nfo, 0, 2), ("WAVES.NFO as .NFO", nfo, 1, 2),
               ("Latin-1 prose", "Smörgåsbord och café, nära ån.".encode("cp1252"), 0, 1),
               ("Latin-1 as .NFO", "Smörgåsbord".encode("cp1252"), 1, 2),
               ("DOS prose", "Smörgåsbord och café, nära ån.".encode("cp437"), 0, 2),
               ("UTF-8", "café ╔═╗".encode(), 1, 0), ("ASCII", b"plain words\n", 0, 0),
               ("UTF-8 cut at the end", "café ╔".encode()[:-1], 0, 0)]
    for name, data, dos, want in guesses:
        got = run("guess", dos, data=data).stdout.decode().strip()
        say("guess " + name, got == str(want), "got %s, want %d" % (got, want))

    shown = {"2580": "f224", "2584": "f204", "2588": "b3", "258c": "f214", "2590": "f234", "2591": "b0",
             "2593": "b2", "2550": "f1cc", "2554": "f1aa", "2502": "f103", "2552": "f18a", "2556": "f126", "256a": "f1cf",
             "2501": "f10c", "256d": "f10a", "2581": "f201", "258f": "f211", "2594": "f221", "2595": "f231",
             "2596": "f304", "259f": "f30e", "2019": "27", "a0": "20", "e9": "e9", "e5": "86",
             "393": "413", "3a6": "424"}
    wrong = ["%s gave %s" % (u, run("shown", u).stdout.decode().strip()) for u, w in shown.items()
             if run("shown", u).stdout.decode().strip() != w]
    say("drawn as", not wrong, ", ".join(wrong))

    # Every byte of DOS's text is its own sign: none '?' or a stand-in, but
    # the line ends, the tab, 0 and the end mark, which stay controls.
    got = [int(v, 16) for v in run("dos").stdout.split()]
    odd = ["%02x gave %x" % (b, v) for b, v in enumerate(got)
           if (b in (0, 9, 10, 13, 0x1A)) != (v == 0) or 0 < v < 0x80 and v != b and not (b == 0xFF and v == 0x20)]
    say("DOS's 256 signs drawn as themselves", len(got) == 256 and not odd, ", ".join(odd[:8]))
    sys.exit(1 if bad else 0)

if __name__ == "__main__":
    main()
