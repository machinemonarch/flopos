#!/usr/bin/env python3
"""x87 code put in the Pentium's order, from the expressions x87time.py --sym
prints (a module: x87resched.py uses it).

    schedule(outs, leaf, alias=None) -> (instructions, stack slots)

outs: [(where, expr)], each output's memory operand and expression (as
x87time.py prints it: R(...) rounded through a 32-bit float, + and * in a
fixed order); leaf: a leaf's name (x3, c7, m300004) -> its memory operand;
alias: an output's operand -> the leaf name read from the same place (the
output is written only once every read of it is done).  Every value the
expressions round is stored (fsts/fstps) to a stack slot n*4(%esp) and
read back from there, every other value stays in the FPU (or, if made
from two memory operands, is made again where each use is), and every
operation is the expression's own, so the code gives the same bits; the
order is a greedy list scheduler's on x87time.py's rules: each step the
operation that can start soonest, the longest way to the end first, the
FPU's eight places never overflowed (a value that only grows the stack
waits while one place is left, unless what uses it can go next)."""
import re, random, sys

sys.setrecursionlimit(20000)

def parse_all(texts):
    """expressions (text) -> trees, one node per distinct expression"""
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
    return [parse(re.findall(r"R\(|[xcm][0-9a-f]+|[()+*-]", s), 0)[0] for s in texts]

class Stuck(Exception): pass

def schedule(outs, leaf, alias=None):
    """the best of a few tries (how full the FPU may grow, tie-breaks)"""
    best = None
    for remat in (False, True):
     for window in (None, 32, 24, 16, 12, 8, 6, 4, 3, 2, 1):
      for grow in (8, 7, 6, 5):
        for seed in range(2):
            try: r = schedule1(outs, leaf, alias, grow, seed, remat, window)
            except Stuck: continue
            if best is None or r[2] < best[2]: best = r
    if best is None: raise SystemExit("no order found")
    return best[0], best[1]

def kids(e): return e[1:2] if e[0] == "R" else e[1:3]

def rematerialize(trees):
    """an unrounded value made from two memory operands and used more than
    once becomes one copy per use (two loads again instead of an FPU place
    held: the same operation on the same operands gives the same bits)"""
    uses, seen = {}, set()
    def count(e):
        if isinstance(e, str): return
        for c in kids(e):
            if not isinstance(c, str): uses[c] = uses.get(c, 0) + 1
        if e in seen: return
        seen.add(e)
        for c in kids(e): count(c)
    for t in trees: count(t)
    memo, uid = {}, [0]
    def inmem(v): return isinstance(v, str) or v[0] == "R"
    def build(e):
        if isinstance(e, str): return e
        if e[0] != "R" and inmem(e[1]) and inmem(e[2]) and uses.get(e, 0) > 1:
            uid[0] += 1
            return (e[0], build(e[1]), build(e[2]), uid[0])
        if e not in memo:
            memo[e] = (e[0],) + tuple(build(c) for c in kids(e))
        return memo[e]
    return [build(t) for t in trees]

def schedule1(outs, leaf, alias, grow, seed, remat=False, window=None):
    alias = alias or {}
    depth = 8
    rng = random.Random(seed)
    trees = parse_all([e for _, e in outs])
    if remat: trees = rematerialize(trees)
    outof = {}
    for (w, _), t in zip(outs, trees):
        if isinstance(t, str) or t[0] != "R":
            raise SystemExit("an output not rounded: %s" % w)
        outof.setdefault(t, []).append(w)
    nodes, seen = [], set()
    def walk(e):
        if isinstance(e, str) or e in seen: return
        seen.add(e)
        for c in kids(e): walk(c)
        nodes.append(e)
    for t in trees: walk(t)
    cons = {e: [] for e in nodes}
    leafuse = {}
    for e in nodes:
        for c in kids(e):
            if isinstance(c, str): leafuse.setdefault(c, []).append(e)
            else: cons[c].append(e)
    prio = {}
    for e in reversed(nodes):
        prio[e] = (1 if e[0] == "R" else 3) + max([prio[c] for c in cons[e]] + [0]) + rng.random() * 0.5

    S = {"cyc": 0, "lastfp": False, "lastmul": False, "nslots": 0}
    done, slot, freeslots, st, ready, code = set(), {}, [], [], {}, []
    remain = {e: len(cons[e]) for e in nodes}
    leafleft = {k: len(v) for k, v in leafuse.items()}
    memleft = {e: len(cons[e]) for e in nodes if e[0] == "R"}

    def inmem(v): return isinstance(v, str) or v[0] == "R"
    def mtext(v): return leaf[v] if isinstance(v, str) else slot[v]
    def avail(v):
        if isinstance(v, str): return True
        return v in done
    def where(v): return st.index(v)
    def free_to_write(w): return leafleft.get(alias.get(w), 0) == 0
    def costfx(i): return 0 if i == 0 or S["lastfp"] else 1

    def ready_to_go(e):
        if e[0] == "R":
            if e[1] not in done: return False
            return all(free_to_write(w) for w in outof.get(e, []))
        return avail(e[1]) and avail(e[2])

    def start_of(e):
        t = S["cyc"]
        mul = e[0] == "*" and S["lastmul"]
        if e[0] == "R":
            i = where(e[1]); t += costfx(i)
            return max(t, ready[e[1]] + 1), (-1 if remain[e[1]] == 1 else 0)
        a, b = e[1], e[2]
        ra, rb = not inmem(a), not inmem(b)
        if ra and rb:
            da, db = remain[a] == 1, remain[b] == 1
            if da or db:
                i = where(a if da else b); t += costfx(i) + mul
                return max(t, ready[a], ready[b]), (-1 if da and db else 0)
            return max(t + 1, ready[a], ready[b]), 1
        if ra or rb:
            r = a if ra else b
            if remain[r] == 1:
                i = where(r); t += costfx(i) + mul
                return max(t, ready[r]), 0
            return max(t + 1, ready[r]), 1
        return t + 1, 1

    def issue(t, kind, lat, occ=1):
        S["cyc"] = t + occ
        S["lastfp"] = kind in ("pfp", "mul")
        S["lastmul"] = kind == "mul"
        return t + lat
    def fx(v):
        i = where(v)
        if i == 0: return
        code.append("fxch %%st(%d)" % i)
        if S["lastfp"]: S["lastfp"] = False
        else: S["cyc"] += 1
        st[0], st[i] = st[i], st[0]
    def getslot():
        if freeslots: return freeslots.pop()
        S["nslots"] += 1
        return "%d(%%esp)" % (4 * (S["nslots"] - 1))
    def leaf_read(v):
        if isinstance(v, str): leafleft[v] -= 1
        elif v[0] == "R":
            memleft[v] -= 1
            if memleft[v] == 0 and v not in outof: freeslots.append(slot[v])

    def opname(op, a_on_top):
        if op == "+": return "fadd"
        if op == "*": return "fmul"
        return "fsub" if a_on_top else "fsubr"
    def opdo(e, t, txt):
        kind = "mul" if e[0] == "*" else "pfp"
        if kind == "mul" and S["lastmul"]: t += 1
        code.append(txt)
        ready[e] = issue(t, kind, 3)

    def do(e):
        if e[0] == "R":
            c = e[1]
            fx(c)
            last = remain[c] == 1
            texts = outof.get(e) or [getslot()]
            slot[e] = texts[0]
            for k, m in enumerate(texts):
                pop = last and k == len(texts) - 1
                t = max(S["cyc"], ready[c] + 1)
                code.append(("fstps " if pop else "fsts ") + m)
                issue(t, "st", 0, occ=2)
            remain[c] -= 1
            if last: st.pop(0)
            done.add(e)
            return
        op, a, b = e[:3]
        ra, rb = not inmem(a), not inmem(b)
        if ra and rb:
            da, db = remain[a] == 1, remain[b] == 1
            if da and db:
                fx(a)
                j = where(b)
                opdo(e, max(S["cyc"], ready[a], ready[b]), "%sp %%st,%%st(%d)" % (opname(op, True), j))
                st[j] = e; st.pop(0)
            elif da or db:
                top, other = (a, b) if da else (b, a)
                fx(top)
                j = where(other)
                opdo(e, max(S["cyc"], ready[a], ready[b]), "%s %%st(%d),%%st" % (opname(op, top is a), j))
                st[0] = e
            else:
                i = where(a)
                t = max(S["cyc"], ready[a])
                code.append("fld %%st(%d)" % i); issue(t, "pfp", 1)
                st.insert(0, ("copy", a))
                j = where(b)
                opdo(e, max(S["cyc"], ready[b], t + 1), "%s %%st(%d),%%st" % (opname(op, True), j))
                st[0] = e
            remain[a] -= 1; remain[b] -= 1
        elif ra or rb:
            r, m = (a, b) if ra else (b, a)
            if remain[r] == 1:
                fx(r)
                opdo(e, max(S["cyc"], ready[r]), "%ss %s" % (opname(op, r is a), mtext(m)))
                st[0] = e
            else:
                t = S["cyc"]
                code.append("flds %s" % mtext(m)); issue(t, "pfp", 1)
                st.insert(0, ("copy", m))
                j = where(r)
                opdo(e, max(S["cyc"], ready[r]), "%s %%st(%d),%%st" % (opname(op, m is a), j))
                st[0] = e
            remain[r] -= 1
            leaf_read(m)
        else:
            t = S["cyc"]
            code.append("flds %s" % mtext(a)); issue(t, "pfp", 1)
            st.insert(0, ("copy", a))
            opdo(e, S["cyc"], "%ss %s" % (opname(op, True), mtext(b)))
            st[0] = e
            leaf_read(a); leaf_read(b)
        done.add(e)

    def enabling(e):
        """e lets a consumer of it go next without a place more"""
        for k in cons[e]:
            others = [c for c in kids(k) if c is not e]
            if not all(avail(c) for c in others): continue
            if remain[e] == 1 or any(not inmem(c) and remain[c] == 1 for c in others):
                return True
        return False

    todo = list(nodes)
    while todo:
        cands = []
        for e in (todo[:window] if window else todo):
            if not ready_to_go(e): continue
            t, dd = start_of(e)
            if len(st) + dd > depth: continue
            if dd > 0 and len(st) + dd > grow - 1 and not enabling(e): continue
            cands.append((t, -prio[e], e, dd))
        if not cands: raise Stuck(len(st), sorted(start_of(e)[1] for e in todo if ready_to_go(e)), code[-6:])
        cands.sort(key=lambda c: (c[0], c[1]))
        if any(c[3] <= 0 for c in cands) and len(st) >= grow - 1:
            cands = [c for c in cands if c[3] <= 0]
        elif len(st) >= depth - 2:
            keep = [c for c in cands if c[3] <= 0]
            if keep and keep[0][0] <= cands[0][0] + 1: cands = keep
        e = cands[0][2]
        do(e)
        todo.remove(e)
    if st: raise Stuck("left", len(st))
    return code, S["nslots"], S["cyc"]

def read_sym(text):
    """x87time.py --sym's lines -> [(name, expression)]"""
    out = []
    for ln in text.splitlines():
        m = re.match(r"^(\w+) = (.*)$", ln.strip())
        if m: out.append((m.group(1), m.group(2)))
    return out
