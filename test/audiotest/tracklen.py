#!/usr/bin/env python3
"""How long a tracker song is, as the player's bar says it (tracker.c's
tracker_length), against libopenmpt's own count.

    test/audiotest/tracklen.py [SONGDIR]      (SONGDIR: fetch.py's songs)

Songs are made here that move time every way the tracker knows -- speed
and tempo, a jump back (the loop), a break, a pattern loop, a pattern
delay, a restart position -- as XM and as MOD; and, with SONGDIR, the
real ones in it (MOD, XM, S3M, IT).  For each: the length to its loop,
within 0.4% (tick lengths round differently); where the loop comes back
to (libopenmpt played on just past the end: the row it is on, and that
row's time; within 0.25 s, a row or two); and 20 s of the song played
with the length read between its pieces, ROWS rows at a time as the
player does, the same sample for sample as played alone.  Prints ok or
FAILED, one line a song, with the time it took on this PC: all of it,
and the longest piece.
"""
import ctypes as C, os, struct, subprocess, sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
OUT = os.path.join(ROOT, "build", "audiotest", "tracklen")
RATE = 22050                             # the tracker's, under a card at 44,100
ROWS = 64                                # rows a turn, as the player reads them (player.c, SCORE_ROWS)

def xm(name, pats, order, speed=6, bpm=125, restart=0, nch=4):
    """pats: lists of 64 rows, each {channel: (note, ins, vol, eff, par)}."""
    body = b""
    for p in pats:
        cells = bytearray()
        for row in p:
            for c in range(nch): cells += bytes(row.get(c, (0, 0, 0, 0, 0)))
        body += struct.pack("<IBHH", 9, 0, len(p), len(cells)) + cells
    smp = bytes(((i * 7) & 63) for i in range(200))
    ins = bytearray(263); struct.pack_into("<I", ins, 0, 263); struct.pack_into("<HI", ins, 27, 1, 40)
    ins += struct.pack("<IIIBbBBbB", len(smp), 0, 200, 64, 0, 1, 128, 0, 0) + bytes(22) + smp
    h = bytearray(b"Extended Module: " + name.encode().ljust(20, b"\0") + b"\x1a" + b"tracklen".ljust(20, b"\0"))
    h += struct.pack("<HIHHHHHHHH", 0x104, 276, len(order), restart, nch, len(pats), 1, 1, speed, bpm)
    h += bytes(order).ljust(256, b"\0")
    return bytes(h) + body + bytes(ins)

def mod(pats, order):
    """pats: 64 rows each, {channel: (period, eff, par)}; 4 channels, M.K."""
    h = bytearray(b"tracklen".ljust(20, b"\0"))
    for i in range(31):
        s = bytearray(30)
        if i == 0: s[22:30] = struct.pack(">HBBHH", 100, 0, 64, 0, 100)
        h += s
    h += bytes([len(order), 127]) + bytes(order).ljust(128, b"\0") + b"M.K."
    for p in pats:
        for row in p:
            for c in range(4):
                per, eff, par = row.get(c, (0, 0, 0))
                ins = 1 if per else 0
                h += bytes([(ins & 0xF0) | (per >> 8), per & 255, ((ins & 15) << 4) | eff, par])
    return bytes(h) + bytes((i * 5) & 127 for i in range(200))

def rows(n=64, **at):                    # at: {row: {channel: cell}}
    return [at.get(r, {}) for r in range(n)]

N = (49, 1, 0, 0, 0)                     # a note, to be heard
def cell(eff, par, note=0): return (note, 1 if note else 0, 0, eff, par)

def made():
    s = {}
    s["plain.xm"] = xm("plain", [rows(at={0: {0: N}})] * 3, [0, 1, 2])
    s["speedtempo.xm"] = xm("speedtempo", [rows(at={0: {0: N, 1: cell(0xF, 3)}, 32: {2: cell(0xF, 150)}}), rows(at={0: {0: N}})], [0, 1, 0])
    s["jumpback.xm"] = xm("jumpback", [rows(at={0: {0: N}}), rows(at={0: {0: N}}), rows(at={0: {0: N}, 63: {3: cell(0xB, 1)}})], [0, 1, 2])
    s["break.xm"] = xm("break", [rows(at={0: {0: N}, 16: {1: cell(0xD, 0x08)}}), rows(at={0: {0: N}})], [0, 1, 0])
    s["patloop.xm"] = xm("patloop", [rows(at={0: {0: N, 1: cell(0xE, 0x60)}, 15: {1: cell(0xE, 0x63)}}), rows(at={0: {0: N}})], [0, 1])
    s["delay.xm"] = xm("delay", [rows(at={0: {0: N}, 10: {2: cell(0xE, 0xE3)}, 40: {3: cell(0xE, 0xE7)}})], [0, 0])
    s["restart.xm"] = xm("restart", [rows(at={0: {0: N}}), rows(n=32, at={0: {0: N}})], [0, 1, 1, 0], restart=1)
    s["midbreak.xm"] = xm("midbreak", [rows(at={0: {0: N}, 20: {0: cell(0xB, 2), 1: cell(0xD, 0x32)}}), rows(at={0: {0: N}}), rows(at={0: {0: N}})], [0, 1, 2])
    p = rows(at={0: {0: (428, 0, 0)}, 8: {1: (0, 0xF, 4)}})
    s["speed.mod"] = mod([p, rows(at={0: {0: (428, 0, 0)}, 63: {2: (0, 0xB, 1)}})], [0, 1])
    s["tempo.mod"] = mod([rows(at={0: {0: (428, 0, 0), 1: (0, 0xF, 0x60)}}), rows(at={5: {3: (0, 0xD, 0)}})], [0, 1, 0])
    return s

def openmpt(path):
    """(length, where the loop comes back to): seconds; loop None if it ends."""
    mpt = C.CDLL("libopenmpt.so.0")
    mpt.openmpt_module_create_from_memory.restype = C.c_void_p
    mpt.openmpt_module_create_from_memory.argtypes = [C.c_void_p, C.c_size_t, C.c_void_p, C.c_void_p, C.c_void_p]
    for f in ("get_duration_seconds", "get_position_seconds"):
        getattr(mpt, "openmpt_module_" + f).restype = C.c_double
        getattr(mpt, "openmpt_module_" + f).argtypes = [C.c_void_p]
    mpt.openmpt_module_set_position_seconds.restype = C.c_double
    mpt.openmpt_module_set_position_seconds.argtypes = [C.c_void_p, C.c_double]
    mpt.openmpt_module_set_repeat_count.argtypes = [C.c_void_p, C.c_int32]
    mpt.openmpt_module_read_mono.argtypes = [C.c_void_p, C.c_int32, C.c_size_t, C.POINTER(C.c_int16)]
    mpt.openmpt_module_read_mono.restype = C.c_size_t
    d = open(path, "rb").read()
    m = mpt.openmpt_module_create_from_memory(d, len(d), None, None, None)
    if not m: return None, None
    dur = mpt.openmpt_module_get_duration_seconds(m)
    mpt.openmpt_module_set_repeat_count(m, -1)
    mpt.openmpt_module_set_position_seconds(m, max(0.0, dur - 0.02))
    buf = (C.c_int16 * (RATE // 10))()
    got = mpt.openmpt_module_read_mono(m, RATE, RATE // 10, buf)   # a tenth on: just past the end
    for f in ("get_current_order", "get_current_row"):
        getattr(mpt, "openmpt_module_" + f).restype = C.c_int32
        getattr(mpt, "openmpt_module_" + f).argtypes = [C.c_void_p]
    o, r = mpt.openmpt_module_get_current_order(m), mpt.openmpt_module_get_current_row(m)
    mpt.openmpt_module_set_position_order_row.restype = C.c_double
    mpt.openmpt_module_set_position_order_row.argtypes = [C.c_void_p, C.c_int32, C.c_int32]
    at = mpt.openmpt_module_set_position_order_row(m, o, r)      # that row's time, the first time round
    return dur, (at - 0.08 if got == RATE // 10 else None)

def main():
    os.makedirs(OUT, exist_ok=True)
    exe = os.path.join(OUT, "tracklen")
    a = os.path.join(ROOT, "src/apps/lib/audio")
    subprocess.check_call(["nice", "-n", "19", "gcc", "-O1", "-w", "-Isrc/apps/sdk", "-I" + a,
                           "test/audiotest/tracklen.c", os.path.join(a, "tracker.c"), "-lm", "-o", exe], cwd=ROOT)
    songs = []
    for name, data in made().items():
        path = os.path.join(OUT, name); open(path, "wb").write(data); songs.append(path)
    if len(sys.argv) > 1:
        d = sys.argv[1]
        songs += sorted(os.path.join(d, f) for f in os.listdir(d) if f.lower().endswith((".mod", ".xm", ".s3m", ".it")))
    runs = [(p, subprocess.Popen(["nice", "-n", "19", exe, p, str(RATE), str(ROWS)], stdout=subprocess.PIPE, text=True)) for p in songs]
    bad, slow = 0, 0
    for p, r in runs:
        out = r.communicate()[0].split()
        dur, loop = openmpt(p)
        if len(out) != 6 or dur is None:
            bad += 1; print("FAILED %s: %s" % (os.path.basename(p), " ".join(out) or "no answer")); continue
        ms, lms, us, piece, calls, same = float(out[0]), float(out[1]), int(out[2]), int(out[3]), int(out[4]), out[5] == "1"
        slow = max(slow, piece)
        ok = abs(ms - dur * 1000) <= max(60, dur * 4) and same
        if loop is not None and lms >= 0: ok = ok and abs(lms - loop * 1000) <= 250
        bad += not ok
        print("%s %s: %d:%02d, loop from %s (libopenmpt %d:%02d, loop from %s); %d us in %d pieces, longest %d us%s" % (
            "ok" if ok else "FAILED", os.path.basename(p), ms // 60000, ms % 60000 // 1000,
            "%.1f s" % (lms / 1000) if lms >= 0 else "none (it ends)", dur // 60, dur % 60,
            "%.1f s" % loop if loop is not None else "?", us, calls, piece, "" if same else "; the playing CHANGED"))
    print("ok" if not bad else "FAILED", "(longest piece %d us on this PC)" % slow)
    return 1 if bad else 0

if __name__ == "__main__":
    sys.exit(main())
