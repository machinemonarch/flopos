#!/usr/bin/env python3
"""Packed programs with their jumps stored as places ("FLZ2"): the way there
(tools/build/mkimage.py) and the kernel's way back (src/kernel/inflate.c),
tried on this PC with the kernel's own source, built with the compiler's
memory and overflow checks on.

    python3 test/packtest.py [BUILD]

1. Made-up programs of every small size and many larger ones, thick with
   calls and jumps whose distances sit on every edge of the rule: rewritten,
   packed, unpacked by the kernel's code, and compared byte for byte.  A
   read or write outside the program's bytes stops the run (the checks).
2. A packed program with one byte turned over, anywhere in it: the kernel's
   code must refuse it, never hand back something else.
3. "FLZ2" called "FLZ1" and the other way round, and a file cut short:
   refused.
BUILD (build by default) is looked in for real programs to try as well.
Prints ok or FAILED for each."""
import os, random, struct, subprocess, sys, tempfile, zlib
from concurrent.futures import ThreadPoolExecutor

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools", "build"))
import mkimage

OUT = os.path.join(ROOT, "build", "packtest")
CHECK = os.path.join(OUT, "unpackcheck")


def blob(data, jumps=True):
    """As mkimage.flz makes it, with zlib's own packer (quick; the stream's kind is the same)."""
    body = mkimage.jumps_there(data) if jumps else data
    z = zlib.compress(body, 6)[:-4] + struct.pack(">I", zlib.adler32(data))
    return (b"FLZ2" if jumps else b"FLZ1") + struct.pack("<I", len(data)) + z


def kernel(packed, tmp, tag):
    """The kernel's code on packed: what it unpacked, or None if it refused."""
    src, out = os.path.join(tmp, "in%s" % tag), os.path.join(tmp, "out%s" % tag)
    open(src, "wb").write(packed)
    if os.path.exists(out): os.remove(out)
    r = subprocess.run([CHECK, src, out], capture_output=True, text=True,
                       env=dict(os.environ, ASAN_OPTIONS="detect_leaks=0"))      # it ends without tidying up: not what is looked for
    if "ERROR" in r.stderr or "runtime error" in r.stderr:      # the compiler's checks: outside its bytes, or a sum gone wrong
        return "CHECKS: " + r.stderr[-600:]
    return open(out, "rb").read() if r.returncode == 0 else None


def program(rnd, n):
    """n bytes that look like code at its worst: instruction bytes everywhere,
    distances on the edges of what gets rewritten."""
    b = bytearray(rnd.getrandbits(8) for _ in range(n))
    i = 0
    while i < n:
        k = rnd.random()
        if k < 0.35 and i + 5 <= n + 3:
            op = rnd.choice((b"\xE8", b"\xE9", b"\x0F" + bytes([0x80 + rnd.randrange(16)])))
            end = i + len(op) + 4
            d = rnd.choice((0, 1, -1, -end, -end - 1, -end + 1, n - end, n - end - 1, n - end + 1, n, n - 1, n + 1,
                            rnd.randrange(-n - 8, n + 8), rnd.randrange(-2**31, 2**31), 2**31 - 1, -2**31))
            piece = op + struct.pack("<i", max(-2**31, min(2**31 - 1, d)))
            b[i:i + len(piece)] = piece[:max(0, n - i)]
            i += len(piece)
        else:
            i += rnd.randrange(1, 6)
    return bytes(b[:n])


def main():
    build = os.path.join(ROOT, sys.argv[1] if len(sys.argv) > 1 else "build")
    os.makedirs(OUT, exist_ok=True)
    r = subprocess.run(["gcc", "-O1", "-g", "-Wall", "-Wextra", "-fsanitize=address,undefined", "-fno-sanitize-recover=all",
                        "-o", CHECK, os.path.join(ROOT, "tools", "build", "unpackcheck.c")], capture_output=True, text=True)
    if r.returncode or r.stderr.strip():
        print("FAILED  the kernel's unpacker does not build cleanly for this PC\n" + r.stderr[-600:]); sys.exit(1)
    rnd = random.Random(20261219)
    progs = [program(rnd, n) for n in range(0, 48) for _ in range(6)]
    progs += [program(rnd, rnd.randrange(48, 70000)) for _ in range(150)]
    progs += [bytes([0xE8]) * n for n in (4, 5, 6, 9, 10, 4096)] + [b"\x0F\x80" * n for n in (2, 3, 4, 2048)]
    real = []
    for sub in ("room.bin", os.path.join("apps", "scribe.app"), os.path.join("apps", "stereo.app")):
        p = os.path.join(build, sub)
        if os.path.exists(p): real.append(open(p, "rb").read())
    progs += real
    bad = 0
    with tempfile.TemporaryDirectory(dir=OUT) as tmp:
        # 1. there and back, by the build's Python and by the kernel's code
        def one(job):
            i, d = job
            if mkimage.jumps_back(mkimage.jumps_there(d)) != d: return "the build's own way back differs (program %d, %d bytes)" % (i, len(d))
            if len(d) < 6: return None                       # under the smallest packed file the kernel takes
            got = kernel(blob(d), tmp, "a%d" % i)
            if got != d: return "the kernel's code made something else of program %d (%d bytes): %s" % (i, len(d), got if isinstance(got, str) else "refused" if got is None else "other bytes")
            return None
        with ThreadPoolExecutor(6) as pool:
            fails = [f for f in pool.map(one, enumerate(progs)) if f]
        bad += bool(fails)
        print("%s  %d programs rewritten, packed, unpacked and turned back by the kernel's code: byte for byte%s"
              % ("FAILED" if fails else "ok    ", len(progs), "\n        " + "\n        ".join(fails[:5]) if fails else ""))

        # 2. one byte turned over
        victim = real[0] if real else program(rnd, 30000)
        good = blob(victim)
        spots = sorted(set([0, 1, 2, 3, 4, 5, 6, 7, 8, 9, len(good) - 4, len(good) - 1] + [rnd.randrange(len(good)) for _ in range(300)]))
        def two(at):
            b = bytearray(good); b[at] ^= 1 << rnd.randrange(8)
            got = kernel(bytes(b), tmp, "b%d" % at)
            if isinstance(got, str) and got.startswith("CHECKS"): return "byte %d: %s" % (at, got)
            return None if got is None else "byte %d turned over was not refused" % at
        with ThreadPoolExecutor(6) as pool:
            fails = [f for f in pool.map(two, spots) if f]
        bad += bool(fails)
        print("%s  a packed program with one byte turned over (%d places tried): refused every time%s"
              % ("FAILED" if fails else "ok    ", len(spots), "\n        " + "\n        ".join(fails[:5]) if fails else ""))

        # 3. the wrong name on it, and cut short
        fails = []
        if kernel(b"FLZ1" + good[4:], tmp, "c1") is not None: fails.append("FLZ2 called FLZ1 was not refused")
        plain = blob(victim, jumps=False)
        if kernel(plain, tmp, "c2") != victim: fails.append("an FLZ1 file did not unpack")
        if mkimage.jumps_there(victim) != victim and kernel(b"FLZ2" + plain[4:], tmp, "c3") is not None: fails.append("FLZ1 called FLZ2 was not refused")
        for cut in (14, len(good) // 2, len(good) - 5, len(good) - 1):
            got = kernel(good[:cut], tmp, "c4")
            if got is not None: fails.append("cut to %d bytes was not refused" % cut)
        bad += bool(fails)
        print("%s  the wrong name on a packed program, and one cut short: refused%s"
              % ("FAILED" if fails else "ok    ", "\n        " + "\n        ".join(fails[:5]) if fails else ""))
    sys.exit(1 if bad else 0)


if __name__ == "__main__":
    main()
