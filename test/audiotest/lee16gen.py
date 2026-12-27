#!/usr/bin/env python3
"""lee16f, dct.c's 16-point transform in the Pentium's order: checked, or made anew.

    test/audiotest/lee16gen.py [--write]

Builds dct.c with the player's flags and runs gcc's lee16 and the hand-ordered
lee16f on symbols (x87time.py): ok if every output is the same expression,
rounding for rounding -- the same bits for every input -- with each one's
cycle estimate.  --write: lee16f made anew from gcc's lee16 and put into
dct.c in place of the old one, then checked; needed only if gcc compiles
lee16 differently (FAILED here says so).  The making: every value gcc's code
rounds (stores) is stored and read back, every value it keeps in the FPU is
kept there, and the operations are put in order by a greedy list scheduler
on x87time.py's rules (each the earliest that can start, the longest way to
the end first, the FPU's eight places never overflowed)."""
import os, re, subprocess, sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "..", ".."))
DCT = os.path.join(ROOT, "src/apps/lib/dsp/dct.c")
OUT = os.path.join(ROOT, "build", "audiotest", "lee16gen")

def build():
    sys.path.insert(0, HERE)
    import mp3speed
    os.makedirs(OUT, exist_ok=True)
    exe = os.path.join(OUT, "dct.elf")
    r = subprocess.run(mp3speed.NICE + ["gcc"] + mp3speed.FLAGS + ["-I" + os.path.join(ROOT, d) for d in ("src/apps/lib/dsp", "src/apps/sdk")] +
                       ["-static", "-Wl,--unresolved-symbols=ignore-all", "-Wl,-e,0", "-o", exe, DCT], capture_output=True, text=True)
    if r.returncode: print(r.stderr); sys.exit("FAILED: dct.c did not build")
    return exe

def sym(exe, func):
    r = subprocess.run([sys.executable, os.path.join(HERE, "x87time.py"), exe, func, "--sym"], capture_output=True, text=True)
    if r.returncode: print(r.stderr); sys.exit("FAILED: x87time.py on %s" % func)
    return r.stdout, r.stderr.strip()

def main():
    exe = build()
    want, t0 = sym(exe, "lee16")
    if "--write" in sys.argv:
        sf = os.path.join(OUT, "lee16.sym")
        open(sf, "w").write(want)
        r = subprocess.run([sys.executable, __file__, "--schedule", sf], capture_output=True, text=True)
        if r.returncode: print(r.stderr); sys.exit("FAILED: no order found")
        src = open(DCT).read()
        a = src.index('"lee16f:\\n"\n') + len('"lee16f:\\n"\n')
        b = src.index('"   .size lee16f', a)
        src = src[:a] + "".join('"   %s\\n"\n' % l for l in r.stdout.split("\n") if l) + src[b:]
        open(DCT, "w").write(src)
        exe = build()
    got, t1 = sym(exe, "lee16f")
    print(t0); print(t1)
    print("ok" if got == want else "FAILED: lee16f is not gcc's lee16 to the bit (lee16gen.py --write makes it anew)")

if len(sys.argv) > 2 and sys.argv[1] == "--schedule":
    import re, sys, random
    sys.setrecursionlimit(10000)
    SEED, DEPTH = 0, 8
    rng = random.Random(SEED)

    exprs = {}
    for ln in open(sys.argv[2]):
        m = re.match(r"^x(\d+) = (.*)$", ln.strip())
        if m: exprs[int(m.group(1))] = m.group(2)
    def tok(s): return re.findall(r"R\(|x\d+|c\d+|[()+*-]", s)
    memo = {}
    def mk(t): return memo.setdefault(t, t)
    def parse(toks, i):
        t = toks[i]
        if t == "R(":
            v, i = parse(toks, i + 1); return mk(("R", v)), i + 1
        if t == "(":
            a, i = parse(toks, i + 1); op = toks[i]; b, i = parse(toks, i + 1)
            if op in "+*": a, b = sorted([a, b], key=repr)
            return mk((op, a, b)), i + 1
        return t, i + 1
    outs = [parse(tok(exprs[i]), 0)[0] for i in range(16)]

    # nodes, consumers
    nodes, seen = [], set()
    def walk(e):
        if isinstance(e, str) or e in seen: return
        seen.add(e)
        for c in e[1:]: walk(c)
        nodes.append(e)
    for o in outs: walk(o)
    cons = {e: [] for e in nodes}
    for e in nodes:
        for c in e[1:]:
            if not isinstance(c, str): cons[c].append(e)
    leafuse = {}
    for e in nodes:
        for c in e[1:]:
            if isinstance(c, str): leafuse.setdefault(c, []).append(e)
    outof = {}
    for i, o in enumerate(outs): outof.setdefault(o, []).append(i)
    # priority: the longest path (in cycles) to the end
    prio = {}
    for e in reversed(nodes):
        lat = 1 if e[0] == "R" else 3
        prio[e] = lat + max([prio[c] for c in cons[e]] + [0]) + rng.random() * 0.5

    def inmem(v):  # a value a memory operand can be
        return isinstance(v, str) or v[0] == "R"

    # state
    done = set()            # issued nodes
    slot = {}               # R node -> memory text
    freeslots, nslots = [], 0
    st = []                 # x87 stack: nodes (op nodes, unrounded), st[0] the top
    ready = {}              # node -> cycle usable
    remain = {e: len(cons[e]) for e in nodes}   # unissued consumers (for op nodes: of the register value)
    leafleft = {k: len(v) for k, v in leafuse.items()}
    memleft = {}            # R node -> unissued readers of its slot
    for e in nodes:
        if e[0] == "R": memleft[e] = len(cons[e])
    cyc, lastfp = 0, False
    code = []

    def mtext(v):
        if isinstance(v, str):
            return "%d(%%eax)" % (4 * int(v[1:])) if v[0] == "x" else "%d(%%ecx)" % (4 * int(v[1:]))
        return slot[v]
    def avail(v):
        if isinstance(v, str): return True
        if v[0] == "R": return v in slot and v in done
        return v in done
    def where(v): return st.index(v)
    def ok_x(i):  # the output x[i] may be written: input x[i] read by all
        return leafleft.get("x%d" % i, 0) == 0

    def costfx(i):  # cycles an FXCH to st(i) costs now
        return 0 if i == 0 or lastfp else 1

    def plan(e):
        """the instructions for node e now, or None: list of (text, kind) and the stack effect"""
        if e[0] == "R":
            c = e[1]
            if c not in done: return None
            if e in outof and not all(ok_x(i) for i in outof[e]): return None
            return ("R",)
        a, b = e[1], e[2]
        if not (avail(a) and avail(b)): return None
        return ("op",)

    def start_of(e):
        """earliest cycle node e's main instruction could issue, and its depth change"""
        t = cyc
        if e[0] == "R":
            i = where(e[1]); t += costfx(i)
            return max(t, ready[e[1]] + 1), (-1 if remain[e[1]] == 1 else 0)
        a, b = e[1], e[2]
        ra, rb = not inmem(a), not inmem(b)
        if ra and rb:
            da, db = remain[a] == 1, remain[b] == 1
            if da or db:
                i = where(a if da else b); t += costfx(i)
                return max(t, ready[a], ready[b]), (-1 if da and db else 0)
            return max(t + 1, ready[a], ready[b]), 1   # fld st(i) first
        if ra or rb:
            r = a if ra else b
            if remain[r] == 1:
                i = where(r); t += costfx(i)
                return max(t, ready[r]), 0
            return max(t + 1, ready[r]), 1             # flds m, then op st(i)
        return t + 1, 1                                 # flds, op m

    def emit(txt, kind):
        """kind: 'pfp' pairable x87 (fld, fadd...), 'st' a store, 'fx' fxch"""
        global cyc, lastfp
        code.append(txt)
        if kind == "fx":
            if lastfp: lastfp = False
            else: cyc += 1
            return cyc
        t = cyc
        return t
    def issue(t, kind, lat):
        global cyc, lastfp
        cyc = t + 1
        lastfp = kind == "pfp"
        return t + lat
    def fx(v):
        global cyc, lastfp
        i = where(v)
        if i == 0: return
        code.append("fxch %%st(%d)" % i)
        if lastfp: lastfp = False
        else: cyc += 1
        st[0], st[i] = st[i], st[0]

    def getslot():
        global nslots
        if freeslots: return freeslots.pop()
        nslots += 1
        return "%d(%%esp)" % (4 * (nslots - 1))

    def leaf_read(v):
        if isinstance(v, str): leafleft[v] -= 1
        elif v[0] == "R":
            memleft[v] -= 1
            if memleft[v] == 0 and v not in outof: freeslots.append(slot[v])

    OPS = {"+": "fadd", "*": "fmul"}
    def do(e):
        global cyc
        if e[0] == "R":
            c = e[1]
            fx(c)
            last = remain[c] == 1
            if e in outof:
                texts = ["%d(%%eax)" % (4 * i) for i in outof[e]]
                slot[e] = texts[0]
            else:
                texts = [getslot()]; slot[e] = texts[0]
            for k, m in enumerate(texts):
                pop = last and k == len(texts) - 1
                t = max(cyc, ready[c] + 1)
                code.append(("fstps " if pop else "fsts ") + m)
                issue(t, "st", 0)
            remain[c] -= 1
            if last: st.pop(0)
            done.add(e)
            return
        op, a, b = e
        ra, rb = not inmem(a), not inmem(b)
        def name(x_on_top_is_a, form):
            # form 'm' (st0 op= mem), 'r0' (st0 = st0 op st(i)), 'ri' (st(i) = st(i) op st0), 'rip' (and pop)
            if op in OPS: base = OPS[op]
            else:
                # want a - b.  st0 op= other: if top is a: fsub, else fsubr.
                if form in ("m", "r0"): base = "fsub" if x_on_top_is_a else "fsubr"
                else:  # st(i) = ... : AT&T fsub %st,%st(i) is st(i) = st0 - st(i); fsubr: st(i) - st0
                    base = "fsub" if x_on_top_is_a else "fsubr"
            return base
        if ra and rb:
            da, db = remain[a] == 1, remain[b] == 1
            if da and db:
                fx(a)  # a on top, b's slot gets the result, pop
                j = where(b)
                t = max(cyc, ready[a], ready[b])
                code.append("%sp %%st,%%st(%d)" % (name(True, "rip"), j))
                ready[e] = issue(t, "pfp", 3)
                st[j] = e; st.pop(0)
            elif da or db:
                top, other = (a, b) if da else (b, a)
                fx(top)
                j = where(other)
                t = max(cyc, ready[a], ready[b])
                code.append("%s %%st(%d),%%st" % (name(top is a, "r0"), j))
                ready[e] = issue(t, "pfp", 3)
                st[0] = e
            else:
                i = where(a)
                t = max(cyc, ready[a])
                code.append("fld %%st(%d)" % i); issue(t, "pfp", 1)
                st.insert(0, ("copy", a));
                j = where(b)
                t = max(cyc, ready[b], t + 1)
                code.append("%s %%st(%d),%%st" % (name(True, "r0"), j))
                ready[e] = issue(t, "pfp", 3)
                st[0] = e
            remain[a] -= 1; remain[b] -= 1
        elif ra or rb:
            r, m = (a, b) if ra else (b, a)
            if remain[r] == 1:
                fx(r)
                t = max(cyc, ready[r])
                code.append("%ss %s" % (name(r is a, "m"), mtext(m)))
                ready[e] = issue(t, "pfp", 3)
                st[0] = e
            else:
                t = cyc
                code.append("flds %s" % mtext(m)); issue(t, "pfp", 1)
                st.insert(0, ("copy", m))
                j = where(r)
                t = max(cyc, ready[r])
                code.append("%s %%st(%d),%%st" % (name(m is a, "r0"), j))
                ready[e] = issue(t, "pfp", 3)
                st[0] = e
            remain[r] -= 1
            leaf_read(m)
        else:
            t = cyc
            code.append("flds %s" % mtext(a)); issue(t, "pfp", 1)
            st.insert(0, ("copy", a))
            t = cyc
            code.append("%ss %s" % (name(True, "m"), mtext(b)))
            ready[e] = issue(t, "pfp", 3)
            st[0] = e
            leaf_read(a); leaf_read(b)
        done.add(e)

    todo = list(nodes)
    while todo:
        cands = []
        for e in todo:
            if plan(e) is None: continue
            t, dd = start_of(e)
            if len(st) + dd > DEPTH: continue
            cands.append((t, -prio[e], e, dd))
        if not cands: raise SystemExit("stuck: depth %d" % len(st))
        cands.sort(key=lambda c: (c[0], c[1]))
        # near the limit, prefer what does not grow the stack
        if len(st) >= DEPTH - 2:
            keep = [c for c in cands if c[3] <= 0]
            if keep and keep[0][0] <= cands[0][0] + 1: cands = keep
        e = cands[0][2]
        do(e)
        todo.remove(e)
    if st: raise SystemExit("stack left %d" % len(st))
    print("movl $s_fac,%ecx")
    print("subl $%d,%%esp" % (4 * nslots))
    for c in code: print(c)
    print("addl $%d,%%esp" % (4 * nslots))
    print("ret")
else:
    main()
