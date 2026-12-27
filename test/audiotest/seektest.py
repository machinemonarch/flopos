#!/usr/bin/env python3
"""Fast-forward and rewind in a tracker song: after the jump it must sound
as the song simply played on to the same place.

    test/audiotest/seektest.py [DIR]      (DIR: where to build; build/seektest)

An XM song is made here, with what a jump has to carry right: ping-pong
loops, forward loops and one-shot samples, a voice slid down to silence
and up again, notes far above the sample's own rate, envelopes, key-offs
with fade-out, vibrato, arpeggio and portamento.  seektest.c plays it
through the player's own steps (the tracker, then the doubler to the
card's rate) to a place, and again with a jump there, forwards and back,
at several places.  Each jump must give the tracker's frames exactly as
played, and the card's sound the same (no difference at all past the
doubler's first 5 ms).  Each jump is made twice: in one go, and a piece
at a time as the music player makes it.  Prints ok or FAILED.
"""
import os, random, struct, subprocess, sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
AT_MS = [3100, 10333, 17950, 24007]      # mid-row, mid-tick places
SECS = 5
PIECES = [0, 22050 // 4 + 1]            # in one go; the player's quarter second a call

def delta(v):                            # 8-bit samples as XM keeps them: each a change from the last
    d, last = bytearray(), 0
    for x in v: d.append((x - last) & 255); last = x
    return bytes(d)

def instr(smp, loop, lstart, llen, relnote=0, env=None, sus=None, fadeout=0):
    h = bytearray(263)
    struct.pack_into("<I", h, 0, 263); h[4:8] = b"inst"
    struct.pack_into("<HI", h, 27, 1, 40)
    if env:
        for k, (t, v) in enumerate(env): struct.pack_into("<HH", h, 129 + 4 * k, t, v)
        h[225] = len(env); h[233] = 1
        if sus is not None: h[227] = sus; h[233] |= 2
    struct.pack_into("<H", h, 239, fadeout)
    s = struct.pack("<IIIBbBBbB", len(smp), lstart, llen, 64, 0, loop, 128, relnote, 0) + bytes(22)
    return bytes(h) + s + delta(smp)

def song():
    rnd = random.Random(7)
    saw = [((i * 5) % 200) - 100 for i in range(1000)]
    tri = [int(90 * (1 - abs((i % 64) - 32) / 16)) for i in range(640)]
    noise = [rnd.randint(-100, 100) * (3000 - i) // 3000 for i in range(3000)]
    sq = [60 if (i // 8) & 1 else -60 for i in range(256)]
    ins = [instr(saw, 2, 200, 700, env=[(0, 64), (10, 40), (30, 50)], sus=2, fadeout=900),   # 1 ping-pong, envelope
           instr(tri, 1, 0, 640),                                                           # 2 forward loop
           instr(noise, 0, 0, 0),                                                           # 3 one-shot
           instr(sq, 1, 0, 256, relnote=40),                                                # 4 far above its rate
           instr(saw, 2, 100, 333)]                                                         # 5 ping-pong, plain
    nch, pats = 6, []
    for p in range(3):
        cells = bytearray()
        for r in range(64):
            row = [bytes(5)] * nch
            if r % 8 == 0: row[0] = bytes([rnd.randint(30, 60), 1, 0, 4, 0x46])     # vibrato
            if r % 8 == 6: row[0] = bytes([97, 0, 0, 0, 0])                           # key off: fade
            if r % 4 == 0: row[1] = bytes([rnd.randint(40, 70), 2, 0x30, 0, 0x37])    # arpeggio
            if r % 4 == 2: row[2] = bytes([rnd.randint(40, 70), 3, 0, 0, 0])
            if r % 16 == 0: row[3] = bytes([rnd.randint(70, 90), 4, 0x28, 0, 0])
            if r % 16 == 0: row[4] = bytes([rnd.randint(30, 50), 2, 0, 0, 0])
            elif r % 16 < 8: row[4] = bytes([0, 0, 0, 0xA, 0x0F])                    # down to nothing ...
            elif r % 16 == 12: row[4] = bytes([0, 0, 0, 0xC, 0x30])                  # ... and back
            if r % 12 == 0: row[5] = bytes([rnd.randint(40, 60), 5, 0, 0, 0])
            if r % 12 == 3: row[5] = bytes([rnd.randint(40, 60), 0, 0, 3, 0x08])     # portamento
            cells += b"".join(row)
        pats.append(struct.pack("<IBHH", 9, 0, 64, len(cells)) + cells)
    order = [0, 1, 2, 1, 2, 0]
    h = bytearray(b"Extended Module: " + b"seektest".ljust(20, b"\0") + b"\x1a" + b"seektest".ljust(20, b"\0"))
    h += struct.pack("<HIHHHHHHHH", 0x104, 276, len(order), 0, nch, len(pats), len(ins), 1, 6, 125)
    h += bytes(order).ljust(256, b"\0")
    return bytes(h) + b"".join(pats) + b"".join(ins)

def main():
    out = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, "build", "seektest")
    os.makedirs(out, exist_ok=True)
    exe = os.path.join(out, "seektest")
    a = os.path.join(ROOT, "src/apps/lib/audio")
    # decode.c only for its doubler: the decoders it names are left out
    srcs = ["test/audiotest/seektest.c", os.path.join(a, "tracker.c"), os.path.join(a, "decode.c")]
    subprocess.check_call(["nice", "-n", "19", "gcc", "-O1", "-w", "-ffunction-sections", "-Wl,--gc-sections",
                           "-Isrc/apps/sdk", "-I" + a] + srcs + ["-lm", "-o", exe], cwd=ROOT)
    path = os.path.join(out, "seek.xm")
    open(path, "wb").write(song())
    jobs = [(ms, pc) for ms in AT_MS for pc in PIECES]
    runs = [subprocess.Popen([exe, path, str(ms), str(SECS), "2", str(pc)], stdout=subprocess.PIPE, text=True) for ms, pc in jobs]
    bad = 0
    for (ms, pc), p in zip(jobs, runs):
        for line in p.communicate()[0].splitlines():
            good = "999.0 dB" in line and line.split(":")[1].split()[0] == line.split("of ")[1].split()[0]
            if not good: bad += 1; print("FAILED at %d ms, piece %d, %s" % (ms, pc, line))
    print("ok" if not bad else "FAILED")
    return 1 if bad else 0

if __name__ == "__main__":
    sys.exit(main())
