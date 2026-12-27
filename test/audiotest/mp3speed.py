#!/usr/bin/env python3
"""The mp3 decoder now against itself at a commit: the same samples, and how
many instructions each takes.

    test/audiotest/mp3speed.py [--base COMMIT] [--at COMMIT] [--bench FILE] [--tenths N]
                               [--same] [--card] [--cache] [FILE ...]

Builds mp3speed.c twice with the player's own flags (32 bits, x87, tuned for
the Pentium): once with the decoder as it is here and once as it was at
COMMIT (default HEAD); --at: the "here" side as it was at that commit.  Every FILE (default: the mp3s and mp2s in
build/audiotest/codecs) is decoded by both, in mono and in stereo, and every
sample compared: ok if all are the same, else the most any differs and how
many do; and each, mono and stereo, also the way the player hands the
samples to the card (mp3speed.c's --card: the copies, and the kernel's
rerate.c, whose samples are compared).  Then the first N tenths of a second (default 10) of the bench
FILE (default the first) are counted by inscount.c, from the first frame
on (the tables made at the start left out), each side in instructions, and
by stage: reading (side information, scale factors, Huffman, requantizing),
transforms (reordering, alias reduction, IMDCT), synthesis, and the rest.
The stage figures come from a second build with nothing inlined across
stage lines; the totals from the real build; and the bench FILE timed on
this PC.  PC counts, not laptop cycles: a before and after.  --same: only
the samples compared.  --card: the count goes on to the card (a stage of
its own).  --cache: every instruction stepped through the P54C's caches
instead (inscount.c's cache mode, slow: a minute for 2 tenths), and each
stage's misses said, with laptop cycles estimated from them: an
instruction a cycle, 66 a line read from memory (code or data; the
430CDT has no L2), 7 a write that misses (it goes out on the bus): the
laptop's own counters.
"""
import os, re, subprocess, sys, tempfile

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
OUT = os.environ.get("MP3SPEED_OUT") or os.path.join(ROOT, "build", "audiotest", "mp3speed")   # (several at once: each its own)
LIBS = ["src/apps/lib/audio/mp3.c", "src/apps/lib/bits/prefix.c", "src/apps/lib/dsp/dct.c", "src/kernel/rerate.c", "src/kernel/rerate_dot.S"]
SRCDIRS = ["src/apps/lib/audio", "src/apps/lib/bits", "src/apps/lib/dsp", "src/apps/sdk"]
KFILES = ["src/kernel/rerate.c", "src/kernel/rerate_dot.S", "src/kernel/flopos.h", "src/kernel/gen/fontmap.h",   # --card: the kernel's
          "test/audiotest/mp3speed.c"]                                                                       # and the way there, as it was
FLAGS = ("-m32 -std=gnu99 -ffreestanding -nostdlib -nostdinc -fno-pie -fno-pic -fno-builtin -fno-common "
         "-O2 -march=i386 -mtune=pentium -mno-mmx -mno-sse -mno-sse2 -m80387 -mhard-float "
         "-fno-asynchronous-unwind-tables -fno-unwind-tables -fstack-protector-strong "
         "-mstack-protector-guard=global -fomit-frame-pointer -fno-tree-loop-distribute-patterns -w").split()
STAGES = {
    "reading": {"side_info", "scalefactors1", "scalefactors2", "huffman", "huff", "requantize", "getbits", "prefix_build"},
    "transforms": {"reorder", "antialias", "mp3_alias", "imdct", "mp3_ola_fe", "mp3_ola_fo", "mp3_ola_ae", "mp3_ola_ao", "mp3_dct18", "dct4_18", "dct9", "imdct_long", "imdct_short"},
    "synthesis": {"synth", "synth_one", "synth_half", "mp3_half_slot", "dsp_dct2", "lee16", "lee16f", "lee32", "lee64", "dct16", "dct32"},
    "card": {"put", "audio_write", "ring_put", "rerate_run", "rr_loop1", "rr_loop2", "memcpy"},
}
NICE = ["nice", "-n", "19", "ionice", "-c3"]

def sh(cmd, **kw):
    return subprocess.run(cmd, capture_output=True, text=True, **kw)

def tree(commit, name="base"):
    """The decoder's sources at COMMIT, in a folder of their own."""
    d = os.path.join(OUT, name)
    for sd in SRCDIRS + [os.path.join(s, "gen") for s in SRCDIRS]:
        os.makedirs(os.path.join(d, sd), exist_ok=True)
    files = sh(["git", "ls-tree", "-r", "--name-only", commit, "--"] + SRCDIRS, cwd=ROOT).stdout.split() + KFILES
    for f in files:
        b = subprocess.run(["git", "show", "%s:%s" % (commit, f)], cwd=ROOT, capture_output=True).stdout
        os.makedirs(os.path.dirname(os.path.join(d, f)), exist_ok=True)
        open(os.path.join(d, f), "wb").write(b)
    return d

def build(src, name, extra=()):
    exe = os.path.join(OUT, name)
    inc = ["-I" + os.path.join(src, s) for s in SRCDIRS + ["src/kernel"]]
    cmd = NICE + ["gcc"] + FLAGS + list(extra) + inc + ["-static", "-Wl,--build-id=none", "-o", exe,
          os.path.join(src, "test/audiotest/mp3speed.c")] + [os.path.join(src, f) for f in LIBS]
    r = sh(cmd)
    if r.returncode: print(r.stderr); sys.exit("FAILED: %s did not build" % name)
    return exe

def decode(exe, f, two, out):
    return subprocess.run(NICE + [exe] + (["--stereo"] if two else []) + [f, out]).returncode

def compare(a, b):
    x, y = open(a, "rb").read(), open(b, "rb").read()
    if x == y: return "ok (%d samples, all the same)" % (len(x) // 2)
    import numpy as np
    p, q = np.frombuffer(x, np.int16).astype(int), np.frombuffer(y, np.int16).astype(int)
    n = min(len(p), len(q))
    d = np.abs(p[:n] - q[:n])
    return "FAILED: %d samples at the base commit, %d here, %d differ, the most by %d" % (len(p), len(q), int((d > 0).sum()), int(d.max()) if n else 0)

def counter():
    exe = os.path.join(OUT, "inscount")
    r = sh(["gcc", "-O2", "-o", exe, os.path.join(ROOT, "test/audiotest/inscount.c")])
    if r.returncode: print(r.stderr); sys.exit("FAILED: inscount.c did not build")
    return exe

REGS = {"%eax": 0, "%ecx": 1, "%edx": 2, "%ebx": 3, "%esp": 4, "%ebp": 5, "%esi": 6, "%edi": 7}
MEM = re.compile(r"^\*?(?:%[a-z]s:)?(-?0x[0-9a-f]+|-?\d+)?\((%e\w\w)?(?:,(%e\w\w))?(?:,(\d))?\)$")
ABSM = re.compile(r"^\*?(?:%[a-z]s:)?(-?0x[0-9a-f]+)$")

def operands(arg):
    """An instruction's operands, split at the commas outside brackets."""
    arg = arg.split("#")[0].split("<")[0].strip()
    out, depth, cur = [], 0, ""
    for ch in arg:
        if ch == "," and not depth: out.append(cur.strip()); cur = ""; continue
        depth += ch == "("; depth -= ch == ")"
        cur += ch
    if cur.strip(): out.append(cur.strip())
    return out

def opsize(op, ops):
    """Bytes a memory operand of op is, near enough (it only matters at a line's edge)."""
    if op.startswith("f"):
        if op in ("fnstcw", "fldcw", "fnstsw", "fstcw", "fstsw"): return 2
        if op.startswith(("fild", "fist")):
            return 8 if op.endswith("ll") else 2 if op.endswith("s") else 4
        return {"s": 4, "l": 8, "t": 10}.get(op[-1], 4)
    if op.startswith(("movzb", "movsb")) and len(op) == 6: return 1
    if op.startswith(("movzw", "movsw")) and len(op) == 6: return 2
    for o in ops:
        if o.startswith("%e"): return 4
        if o.startswith("%") and o[-1] in "lh" and len(o) == 3: return 1
        if o.startswith("%") and len(o) == 3: return 2
    return {"l": 4, "w": 2, "b": 1}.get(op[-1], 4) if op not in ("sub", "add", "and", "shl", "sal", "call") else 4

WONLY = ("mov", "set", "fst", "fist", "fnst", "pop")
RMW1 = ("inc", "dec", "neg", "not", "shl", "shr", "sar", "sal", "rol", "ror", "rcl", "rcr")

def memops(op, arg, k):
    """inscount's cache fields: "S N" and the memory operands, as described there."""
    sf = sz = 0
    if op.startswith("rep"):
        op, _, arg = arg.partition(" ")
        arg = arg.strip()
    if op.startswith(("movs", "stos")) and "%es:(%edi)" in arg:
        # objdump writes "rep stos %eax,%es:(%edi)" with no size letter: the register says it
        size = {"b": 1, "w": 2, "l": 4}.get(op[-1]) or (1 if "%al," in arg else 2 if "%ax," in arg else 4)
        return "%d %d" % (1 if op.startswith("movs") else 2, size)
    if op.startswith(("lea", "nop")) or (op == "xchg" and arg == "%ax,%ax"): return "0 0"
    ops, out = operands(arg), []
    for i, o in enumerate(ops):
        m, a = MEM.match(o), ABSM.match(o)
        if not (m or a): continue
        if k and not o.startswith("*"): continue      # a branch's target, not memory
        if m:
            d = int(m.group(1), 0) if m.group(1) else 0
            b, x, sc = REGS.get(m.group(2), 8), REGS.get(m.group(3), 8), int(m.group(4) or 1)
        else:
            d, b, x, sc = int(a.group(1), 16), 8, 8, 1
        if len(ops) == 1:
            rw = 2 if op.startswith(WONLY) else 3 if op.startswith(RMW1) else 1
        elif i < len(ops) - 1:
            rw = 1
        else:
            rw = 2 if op.startswith(WONLY) else 1 if op.startswith(("cmp", "test", "bt")) else 3
        out.append("%d %d %d %d %d %d" % (b, x, sc, d & 0xffffffff if d >= 0 else d, opsize(op, ops), rw))
    if op.startswith("push") or op.startswith("call"): out.append("4 8 1 -4 4 2")
    elif op.startswith("pop") or op.startswith("ret"): out.append("4 8 1 0 4 1")
    elif op == "leave": out.append("5 8 1 0 4 1")
    return " ".join(["%d %d" % (sf, sz)] + out)

def insns(exe):
    """The program's instructions for inscount: address, length, kind, target,
    and what memory each reaches (for the cache mode)."""
    rows = []
    for ln in sh(["objdump", "-d", "--no-show-raw-insn", exe]).stdout.splitlines():
        m = re.match(r"\s*([0-9a-f]+):\t(\S+)\s*(.*)", ln)
        if m: rows.append((int(m.group(1), 16), m.group(2), m.group(3)))
    out = []
    for (a, op, arg), nxt in zip(rows, rows[1:] + [(rows[-1][0] + 1, "", "")]):
        t = re.match(r"([0-9a-f]+)", arg)
        if op in ("jmp", "call", "ret", "int", "lret", "iret", "hlt") or op.startswith(("ret", "call", "jmp")):
            k = 2
        elif op.startswith(("j", "loop")):
            k = 1
        else:
            k = 0
        out.append("%x %x %x %x %s" % (a, nxt[0] - a, k, int(t.group(1), 16) if (k and t) else 0, memops(op, arg, k)))
    return "\n".join(out) + "\n"

CACHE = "8192,2,32,0,0"                     # the P54C's data cache (8 KB, 2 ways, 32-byte lines); the 430CDT has no L2
RMISS, WMISS = 66, 7                        # cycles a read miss and a write miss cost on the laptop (its counters: read and write-buffer stalls)

def stepped(ins, exe, f, tenths, cache=False, card=False):
    """Start the count of every function exe runs on f (in stereo), for tenths of a second
    (cache: every instruction through the P54C's caches)."""
    syms, code = exe + ".syms", exe + ".insns"
    open(syms, "w").write(sh(["nm", "-n", exe]).stdout)
    open(code, "w").write(insns(exe))
    env = dict(os.environ, INSCOUNT_CACHE=CACHE) if cache else None
    return subprocess.Popen(NICE + [ins, syms, code, "mp3_decode", exe, "--stereo"] + (["--card"] if card else []) +
                            ["--tenths", str(tenths), f, os.devnull], stdout=subprocess.PIPE, text=True, env=env)

def tally(p):
    """Each stage's counts: instructions; with the cache mode, also code misses,
    reads, read misses, writes, write misses and misses past the L1."""
    got = {k: [0] * 7 for k in list(STAGES) + ["the rest", "in all"]}
    for line in p.communicate()[0].splitlines():
        w = line.split()
        n, sym = int(w[0]), w[1]
        if sym == "*": got["in all"][0] = n; continue
        st = next((k for k, v in STAGES.items() if sym.split(".")[0] in v), "the rest")
        for i, x in enumerate([n] + [int(v) for v in w[2:]]): got[st][i] += x
        if sym != "?":
            for i, x in enumerate([int(v) for v in w[2:]]): got["in all"][i + 1] += x
    return got

def proxy(c):
    """Laptop cycles, roughly: an instruction a cycle, RMISS a line read (code or
    data) that misses, WMISS a write that misses (the P54C takes no line for it)."""
    return c[0] + RMISS * (c[1] + c[3]) + WMISS * c[5]

def seconds(exe, f, runs=5):
    """The least user time of a few runs on this PC."""
    best = 1e9
    for _ in range(runs):
        p = subprocess.Popen(NICE + [exe, "--stereo", f, os.devnull])
        ru = os.wait4(p.pid, 0)[2]
        best = min(best, ru.ru_utime)
    return best

def main():
    args, base, bench, tenths, same, at = sys.argv[1:], "HEAD", None, 10, 0, None
    cache = card = 0
    while args and args[0].startswith("--"):
        if args[0] == "--base": base = args[1]; args = args[2:]
        elif args[0] == "--cache": cache = 1; args = args[1:]
        elif args[0] == "--card": card = 1; args = args[1:]
        elif args[0] == "--at": at = args[1]; args = args[2:]
        elif args[0] == "--bench": bench = args[1]; args = args[2:]
        elif args[0] == "--tenths": tenths = int(args[1]); args = args[2:]
        elif args[0] == "--same": same = 1; args = args[1:]
        else: sys.exit(__doc__)
    files = args or sorted(os.path.join(ROOT, "build/audiotest/codecs", f) for f in os.listdir(os.path.join(ROOT, "build/audiotest/codecs"))
                           if f.endswith((".mp3", ".mp2")))
    bench = bench or files[0]
    os.makedirs(OUT, exist_ok=True)
    old, new = tree(base), tree(at, "at") if at else ROOT
    exes = {"before": build(old, "before"), "after": build(new, "after")}
    bad = 0
    with tempfile.TemporaryDirectory(dir=OUT) as tmp:
        jobs = []
        for i, f in enumerate(files):
            for two in (0, 1, 2, 3):              # mono, stereo; and each to the card
                outs = [os.path.join(tmp, "%d%d%s.raw" % (i, two, s)) for s in ("a", "b")]
                for exe, o in zip((exes["before"], exes["after"]), outs):
                    jobs.append(subprocess.Popen(NICE + [exe] + (["--stereo"] if two & 1 else []) + (["--card"] if two & 2 else []) + [f, o]))
                jobs.append((f, two, outs))
        procs = [j for j in jobs if isinstance(j, subprocess.Popen)]
        for p in procs: p.wait()
        for j in jobs:
            if isinstance(j, tuple):
                f, two, outs = j
                res = compare(*outs)
                bad += res.startswith("FAILED")
                print("%-14s %-11s %s" % (os.path.basename(f), ("stereo" if two & 1 else "mono") + (" card" if two & 2 else ""), res))
    if same: sys.exit(1 if bad else 0)
    prof = {"before": build(old, "before-p", ["-fno-inline-functions-called-once", "-fno-inline-small-functions"]),
            "after": build(new, "after-p", ["-fno-inline-functions-called-once", "-fno-inline-small-functions"])}
    ins = counter()
    procs = {k: stepped(ins, e, bench, tenths, cache, card) for k, e in list(exes.items()) + [(k + "-p", e) for k, e in prof.items()]}
    secs = {k: seconds(e, bench) for k, e in exes.items()}
    got = {k: tally(p) for k, p in procs.items()}
    if cache:
        print("the P54C's caches (%s), decoding %.1f s of %s in stereo%s: per stage, instructions;"
              % (CACHE, tenths / 10.0, os.path.basename(bench), " and handing it to the card" if card else ""))
        print("code, read and write misses; and laptop cycles a second, an estimate: instructions + %d a read miss + %d a write miss" % (RMISS, WMISS))
        for k in list(STAGES) + ["the rest", "in all"]:
            if k == "card" and not card: continue
            src = "-p" if k != "in all" else ""
            for side in ("before", "after"):
                c = got[side + src][k] if k in got[side + src] else [0] * 7
                print("  %-10s %-6s %10d ins %8d code %8d read %8d write  ~%5.2fM cycles"
                      % (k, side, c[0], c[1], c[3], c[5], proxy(c) / 1e6 * 10.0 / tenths))
        sys.exit(1 if bad else 0)
    print("instructions decoding %.1f s of %s in stereo (stages from the build with nothing inlined across them):" % (tenths / 10.0, os.path.basename(bench)))
    print("  %-11s %14s %14s" % ("", "before", "after"))
    rows = [("in all", got["before"]["in all"][0], got["after"]["in all"][0])]
    rows += [(k, got["before-p"][k][0], got["after-p"][k][0]) for k in list(STAGES) + ["the rest"]]
    for k, a, b in rows:
        print("  %-11s %14d %14d  (%s)" % (k, a, b, "%.1f%%" % (100.0 * b / a) if a else "-"))
    print("  %-11s %14.3f %14.3f  s of this PC's time for %s" % ("time", secs["before"], secs["after"], os.path.basename(bench)))
    sys.exit(1 if bad else 0)

if __name__ == "__main__":
    main()
