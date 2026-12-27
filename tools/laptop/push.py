#!/usr/bin/env python3
"""Send a new build to the laptop over the wire, instead of a new floppy.

    tools/laptop/push.py            dist/flopos.img, what changed since the last
    tools/laptop/push.py --mark     only remember dist/flopos.img as what the
                                    laptop's floppy holds (after writefloppy)

The laptop must be at its shell, booted from a test or A/B floppy, and
`make wire` running.  The new image gets the laptop's own files the way
writefloppy gives them (tools/floppy/keepfiles.sh, from logs/laptop.img,
the image last written or sent); only the sectors that differ go, a track's
run at a time, each checked and answered.  The laptop then puts its journal
and settings where the new image keeps them and starts again.  Prints ok or
FAILED.
"""
import argparse, os, re, shutil, subprocess, sys, tempfile, time, zlib

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--image", default=os.path.join(ROOT, "dist", "flopos.img"))
    ap.add_argument("--dir", default=os.path.join(ROOT, "logs"))
    ap.add_argument("--mark", action="store_true")
    ap.add_argument("--dry", action="store_true", help="only say how much would go")
    ap.add_argument("--piece", type=int, default=18, help="sectors a piece at most (smaller if bytes go missing)")
    a = ap.parse_args()
    had = os.path.join(a.dir, "laptop.img")
    if a.mark:
        shutil.copyfile(a.image, had)
        print("ok"); return
    if not os.path.exists(had):
        sys.exit("FAILED: no %s; after writing a floppy run push.py --mark" % had)
    work = tempfile.mkdtemp(dir=a.dir, prefix="push.")
    new = os.path.join(work, "new.img")
    shutil.copyfile(a.image, new)
    keep = os.path.join(work, "keep"); os.mkdir(keep)
    r = subprocess.run([os.path.join(ROOT, "tools", "floppy", "keepfiles.sh"), had, new, keep], capture_output=True, text=True)
    if r.returncode:
        sys.exit("FAILED: keepfiles: " + r.stderr.strip())
    old_b, new_b = open(had, "rb").read(), open(new, "rb").read()
    same = [old_b[i * 512:(i + 1) * 512] == new_b[i * 512:(i + 1) * 512] for i in range(2880)]
    runs, lba = [], 0
    while lba < 2880:
        if same[lba]:
            lba += 1; continue
        start = lba
        lba += 1
        while lba < 2880 and lba % 18 and lba - start < a.piece and not same[lba]:   # one track at most
            lba += 1
        runs.append((start, lba - start))
    total = sum(n for _, n in runs)

    def owner(lba):                      # which file a sector belongs to, for --dry
        import struct
        if lba == 0: return "boot"
        if lba < 19: return "FAT"
        if lba < 33: return "folder"
        c = lba - 33 + 2
        for i in range(224):
            e = new_b[19 * 512 + i * 32:19 * 512 + i * 32 + 32]
            if e[0] == 0: break
            if e[0] == 0xE5 or e[11] == 0x0F: continue
            f = struct.unpack_from("<H", e, 26)[0]; n = (struct.unpack_from("<I", e, 28)[0] + 511) // 512
            if f <= c < f + n: return e[:11].decode("latin1").replace(" ", "")
        return "other"
    print("%d sectors in %d pieces, about %d s" % (total, len(runs), total * 512 // 10000 + len(runs) // 4 + 1))
    if a.dry:
        shutil.rmtree(work)
        print("files that would change:", " ".join(sorted(set(owner(lba) for lba, n in runs for lba in range(lba, lba + n)))))
        return
    # only the player (and the FAT and folder it changes): no restart, the player loads anew
    owners = set(owner(lba) for lba, n in runs for lba in range(lba, lba + n))
    stay = bool(runs) and owners <= {"PLAYERBIN", "FAT", "folder"}
    log = os.path.join(a.dir, "serial.log")
    pos = os.path.getsize(log)

    def wait(pattern, secs):
        nonlocal pos
        end = time.time() + secs
        while time.time() < end:
            with open(log, "rb") as f:
                f.seek(pos); text = f.read().decode("latin1")
            m = re.search(pattern, text)
            if m:
                pos += len(text[:m.end()].encode("latin1")); return m
            time.sleep(0.02)
        return None

    if a.dir == os.path.join(ROOT, "logs") and subprocess.run([sys.executable, os.path.join(ROOT, "tools", "laptop", "rig.py"), "shell"]).returncode:
        sys.exit("FAILED: the laptop is not at its shell")
    with open(os.path.join(a.dir, "wire.in"), "wb", buffering=0) as w:
        w.write(b"pull\r")
    if not wait(r"\[pull\] ready", 15):
        sys.exit("FAILED: the laptop did not answer pull (at its shell? a test or A/B build?)")
    raw = open(os.path.join(a.dir, "wire.raw"), "wb", buffering=0)

    def piece(lba, n):
        body = bytes([lba & 255, lba >> 8, n]) + new_b[lba * 512:(lba + n) * 512]
        return b"PL" + body + (zlib.crc32(body) & 0xFFFFFFFF).to_bytes(4, "little")

    for lba, n in runs + [(1 if stay else 0, 0)]:
        for attempt in range(8):
            data = piece(lba, n)
            for i in range(0, len(data), 512):     # at the wire's own pace, 115200 baud
                raw.write(data[i:i + 512]); time.sleep(0.045)
            if n == 0:
                m = wait(r"\[pull\] done[^\n]*", 30)
                if m: break
                continue
            m = wait(r"\[pull\] (ok|bad) %d\b" % lba, 3 + n * 512 / 8000)
            if m and m.group(1) == "ok": break
        else:
            sys.exit("FAILED at sector %d (the floppy may be half new: push again)" % lba)
    shutil.copyfile(new, had)
    shutil.rmtree(work)
    print("ok, the player only: no restart" if stay else "ok")


if __name__ == "__main__":
    main()
