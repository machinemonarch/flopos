#!/usr/bin/env python3
"""The Pentium's FPU code, run on symbols and timed by hand's rules.

    test/audiotest/x87time.py EXE FUNC [--sym] [--trace]

Runs FUNC's machine code in EXE (objdump's text, the branches followed) on
symbols, not numbers: each value an expression of the inputs, "R(...)" where
it goes through a 32-bit float in memory (rounded) and bare where it stays
in the FPU (+ and * in a fixed order, so a reordering shows the same).
--sym prints the outputs' expressions (two codes compute the same bits if
these are the same); always it says the instructions run and a cycle
estimate for the P54C, caches warm; --trace each instruction's cycle.
FUNC: lee16 or lee16f (dct.c; x in %eax: x[0..16) are the outputs), any
other cdecl function (its arguments distinct buffers at 0x300000, 0x400000
...; the outputs what x87 stores wrote there, the leaves m<address>),
mp3_half_slot (mp3.c; the floats stored to the stack, the samples before
they are held to 16 bits, are the outputs), or rr_loop2 / rr_loop1
(rerate_dot.S; 64 frames from place 250, the stores to the stack the
outputs; --frames=N --place=P to change).

The timing (Intel's rules for the Pentium, as best known; an estimate, a
before and after, not a measurement):
- integer: simple instructions pair (U then V) when the second neither reads
  nor writes the first's destination; jcc pairs in V; a 0x66-prefixed
  instruction (movw) takes U alone and a cycle more; AGI: an address register
  written in the cycle before costs a cycle.
- x87 (figures from Agner Fog's tables for the Pentium): one instruction a
  cycle in U, never paired with integer ones; FXCH free right after
  fld/fadd/fsub/fmul (any form); fadd/fsub/fmul results 3 cycles on, an FMUL
  right after an FMUL a cycle later; fld 1; fild 1, its result 3 on; fst/fstp
  to memory 2 cycles (3 for 80 bits), its value wanted a cycle before;
  fist/fistp 6 cycles, nothing else meanwhile.
- a loop's exit branch guessed wrong: 3 cycles.
"""
import re, subprocess, sys

EXE, FUNC = sys.argv[1], sys.argv[2]
SYM, TRACE = "--sym" in sys.argv, "--trace" in sys.argv
STLATE = 1
for a in sys.argv[3:]:
    if a.startswith("--stlate="): STLATE = int(a[9:])

syms = {}
for ln in subprocess.run(["nm", EXE], capture_output=True, text=True).stdout.splitlines():
    w = ln.split()
    if len(w) == 3: syms[w[2]] = int(w[0], 16)
FAC = syms.get("s_fac", -1)
TAB = syms.get("rr_tab", -1)
NFR, PLACE = 64, 250
for a in sys.argv[3:]:
    if a.startswith("--frames="): NFR = int(a[9:])
    if a.startswith("--place="): PLACE = int(a[8:])

dis = subprocess.run(["objdump", "-d", "--no-show-raw-insn", EXE], capture_output=True, text=True).stdout
code, on = [], False
for ln in dis.splitlines():
    if re.match(r"^[0-9a-f]+ <%s>:$" % re.escape(FUNC), ln): on = True; continue
    if on:
        if re.match(r"^[0-9a-f]+ <", ln): break
        m = re.match(r"^\s*([0-9a-f]+):\s*(\S+)\s*(.*?)\s*(?:#.*)?$", ln)
        if m: code.append((int(m.group(1), 16), m.group(2), m.group(3)))
at = {a: i for i, (a, _, _) in enumerate(code)}

memo = {}
def node(*t):
    if t[0] in "+*": t = (t[0],) + tuple(sorted(t[1:], key=repr))
    return memo.setdefault(t, t)
def rnd(v):
    if v[0] in ("x", "c", "r", "m"): return v
    return node("r", v)

XBASE, ESP0 = 0x100000, 0x200000
regs = {r: 0 for r in ("eax", "ebx", "ecx", "edx", "esi", "edi", "ebp")}
regs["esp"] = ESP0
class R16(dict):
    def __missing__(self, k): return self["e" + k]
regs = R16(regs)
mem, imem = {}, {}
if FUNC == "mp3_half_slot":
    Y, Wh, OUT, DH = 0x300000, 0x400000, 0x500000, 0x600000; SC = DH + 1024
    for i, v in enumerate([0xdead, Y, Wh, OUT, 2, DH, SC]): imem[ESP0 + 4 * i] = v
    for i in range(32): mem[Y + 4 * i] = node("x", i)
elif FUNC.startswith("rr_loop"):
    STATE, VB, OUTB = 0x300000, 0x400000, 0x500000
    imem[ESP0 + 4] = STATE
    for i, v in enumerate([VB, 7, PLACE, 7 + NFR, OUTB]): imem[STATE + 4 * i] = v
    for i in range(NFR + 32): mem[VB + 8 * i] = node("x", i)
elif not FUNC.startswith("lee"):         # any other cdecl function: its arguments distinct buffers
    for i in range(8): imem[ESP0 + 4 * i] = 0x300000 + 0x100000 * i
else:
    regs["eax"] = XBASE
    for i in range(64): mem[XBASE + 4 * i] = node("x", i)
st = []
outs_hs = []
fstored = {}       # memory away from the stack an x87 store wrote: its address -> what
regsym = {}        # a register holding a float moved as an integer: what

def addr(op):
    op = re.sub(r"^%\w\w:", "", op)
    m = re.match(r"^(-?0x[0-9a-f]+|-?\d+)?(?:\((?:%(\w+))?(?:,%(\w+)(?:,(\d))?)?\))?$", op)
    if not m: raise SystemExit("addr? " + op)
    d = int(m.group(1), 0) if m.group(1) else 0
    if m.group(2): d += regs[m.group(2)]
    if m.group(3): d += regs[m.group(3)] * int(m.group(4) or 1)
    return d & 0xffffffff
def aregs(op): return re.findall(r"%(e\w\w)", op.split("(", 1)[1]) if "(" in op else []
def fload(a):
    if a in mem: return mem[a]
    if FAC <= a < FAC + 256: return node("c", (a - FAC) // 4)
    if TAB <= a < TAB + 241 * 64: return node("c", (a - TAB) // 4)
    return node("m", a)
def sti(s):
    m = re.match(r"%st(?:\((\d)\))?$", s)
    return int(m.group(1) or 0) if m else None
def isreg(s): return s.startswith("%")
def isimm(s): return s.startswith("$")

# ---- timing
cyc = 0            # the cycle the next instruction can issue in
ready = {}         # id(value) -> cycle its result can be used
wrote = {}         # register -> cycle written (for AGI)
pend = None        # an integer instruction in U waiting for a V partner: (dests, cycle)
lastfp = False     # the last instruction was a pairable x87 one (FXCH rides free)
lastmul = False    # the last x87 instruction was an FMUL
def agi(t, regsused):
    for r in regsused:
        if wrote.get(r, -9) >= t: t = wrote[r] + 1
    return t
def intop(dests, srcs, addrs=(), pairable=True, extra=0, vonly=False):
    global cyc, pend, lastfp
    lastfp = False
    if pend and pairable and not extra and not (set(srcs) | set(dests)) & set(pend[0]) and agi(pend[1], addrs) == pend[1]:
        for d in dests: wrote[d] = pend[1]
        pend = None
        return
    if vonly and pend is None:
        pass
    t = agi(cyc, addrs)
    cyc = t + 1 + extra
    for d in dests: wrote[d] = t
    pend = (list(dests), t) if pairable and not vonly and not extra else None
def fpop(srcs, lat, pairable, store=False, addrs=(), occ=1, mul=False):
    global cyc, pend, lastfp, lastmul
    pend = None
    t = agi(cyc, addrs)
    if mul and lastmul: t += 1
    for s in srcs: t = max(t, ready.get(id(s), 0) + (STLATE if store else 0))
    cyc = t + occ
    lastfp, lastmul = pairable, mul
    return t + lat
def fxch():
    global cyc, lastfp, pend
    pend = None
    if lastfp: lastfp = False; return
    cyc += 1

class V(tuple): pass
def mk(e): return V(e)

flags = 0
pc, steps, nins = 0, 0, 0
while True:
    a, op, args = code[pc]; pc += 1; steps += 1
    if steps > 200000: raise SystemExit("runaway")
    ops = [x.strip() for x in re.split(r",(?![^()]*\))", args)] if args else []
    if op == "ret": break
    if op == "nop": continue
    nins += 1
    if TRACE: print("%5d %s %s" % (cyc, op, args))
    if op == "push": regs["esp"] -= 4; imem[regs["esp"]] = regs.get(ops[0][1:], 0); intop(["esp"], ["esp"]); continue
    if op == "pop": regs[ops[0][1:]] = imem.get(regs["esp"], 0); regs["esp"] += 4; intop([ops[0][1:], "esp"], ["esp"]); continue
    if op in ("mov", "movl", "movw"):
        s, d = ops
        ar = aregs(s) + aregs(d)
        v = val = regs[s[1:]] if isreg(s) else int(s[1:], 0) if isimm(s) else imem.get(addr(s), 0)
        if isreg(d):
            regs[d[1:]] = v & 0xffffffff
            regsym.pop(d[1:], None)
            if not isreg(s) and not isimm(s) and addr(s) in mem: regsym[d[1:]] = mem[addr(s)]
        else:
            imem[addr(d)] = v
            if isreg(s) and s[1:] in regsym:
                mem[addr(d)] = regsym[s[1:]]
                if not ESP0 - 0x10000 <= addr(d) < ESP0 + 0x100: fstored[addr(d)] = mem[addr(d)]
        intop([d[1:]] if isreg(d) else [], [s[1:]] if isreg(s) else [], ar,
              pairable=op != "movw" and not (isimm(s) and not isreg(d) and re.search(r"0x|\d", d.split("(")[0] or "")),
              extra=1 if op == "movw" else 0)
        continue
    if op in ("add", "addl", "sub", "subl", "xor", "xorl", "cmp", "cmpl", "and", "neg", "inc", "dec", "lea", "leal",
              "shl", "shll", "shr", "shrl", "test", "testl", "incl", "decl"):
        o = {"addl": "add", "subl": "sub", "xorl": "xor", "cmpl": "cmp", "leal": "lea", "shll": "shl", "shrl": "shr",
             "testl": "test", "incl": "inc", "decl": "dec"}.get(op, op)
        if o == "lea":
            regs[ops[1][1:]] = addr(ops[0]); intop([ops[1][1:]], aregs(ops[0])); continue
        if o in ("neg", "inc", "dec"):
            r = ops[0][1:]; regs[r] = {"neg": -regs[r], "inc": regs[r] + 1, "dec": regs[r] - 1}[o] & 0xffffffff
            flags = (regs[r], 0)
            intop([r], [r]); continue
        if len(ops) == 1: ops = ["$1", ops[0]]
        s, d = ops
        if not isreg(d): raise SystemExit("mem dst " + args)
        r = d[1:]
        sv = regs[s[1:]] if isreg(s) else int(s[1:], 0) if isimm(s) else imem.get(addr(s), 0)
        if o == "add": regs[r] = (regs[r] + sv) & 0xffffffff
        elif o == "sub": regs[r] = (regs[r] - sv) & 0xffffffff
        elif o == "xor": regs[r] = regs[r] ^ (sv & 0xffffffff)
        elif o == "and": regs[r] = regs[r] & sv
        elif o == "shl": regs[r] = (regs[r] << sv) & 0xffffffff
        elif o == "shr": regs[r] = regs[r] >> sv
        elif o == "test": flags = (regs[r] & sv, 0)
        if o not in ("cmp", "test"): flags = (regs[r], 0)
        elif o == "cmp": flags = (regs[r], sv & 0xffffffff)
        intop(["flags"] + ([] if o in ("cmp", "test") else [r]), [r] + ([s[1:]] if isreg(s) else []), aregs(s)); continue
    if op in ("jne", "jmp", "je", "jg", "jl", "jae", "jle", "jge", "jz", "jb"):
        tgt = int(ops[0].split()[0], 16)
        x_, y_ = flags if isinstance(flags, tuple) else (flags, 0)
        sx, sy = [v - (1 << 32) if v >= 1 << 31 else v for v in (x_, y_)]
        take = {"jmp": True, "jne": x_ != y_, "je": x_ == y_, "jz": x_ == y_, "jae": x_ >= y_, "jb": x_ < y_,
                "jle": sx <= sy, "jge": sx >= sy, "jg": False, "jl": False}[op]
        if FUNC.startswith("rr_loop") and op in ("jg", "jl"): take = sx > sy if op == "jg" else sx < sy
        if op == "jne" and not take: cyc += 3
        intop([], ["pc"])
        if take: pc = at[tgt]
        continue
    if op == "call": raise SystemExit("call")
    # x87
    if op in ("flds", "fld", "fldl", "fldt", "fild", "filds", "fildl", "fildll"):
        i = sti(ops[0])
        v = mk(st[i] if i is not None else fload(addr(ops[0])))
        if op.startswith("fild"):
            ready[id(v)] = fpop([], 3, False, addrs=aregs(ops[0]))
        else:
            ready[id(v)] = fpop([st[i]] if i is not None else [], 1 if op != "fldt" else 3, op != "fldt",
                                addrs=aregs(ops[0]) if i is None else (), occ=3 if op == "fldt" else 1)
        st.insert(0, v); continue
    if op in ("fistpl", "fistl", "fistp", "fist", "fistpll", "fistps"):
        fpop([st[0]], 0, False, addrs=aregs(ops[0]), occ=6)
        mem[addr(ops[0])] = node("i", tuple(st[0]))
        if ESP0 - 64 <= addr(ops[0]) < ESP0: outs_hs.append(node("i", tuple(st[0])))
        if op.startswith("fistp"): st.pop(0)
        continue
    if op in ("fsts", "fstps", "fst", "fstp", "fstl", "fstpl", "fstpt"):
        i = sti(ops[0])
        fpop([st[0]], 0, False, store=i is None, addrs=aregs(ops[0]) if i is None else (),
             occ=1 if i is not None else 3 if op == "fstpt" else 2)
        if i is None:
            mem[addr(ops[0])] = rnd(tuple(st[0])) if op in ("fsts", "fstps") else tuple(st[0])
            if not ESP0 - 0x10000 <= addr(ops[0]) < ESP0 + 0x100: fstored[addr(ops[0])] = mem[addr(ops[0])]
            if ESP0 - 64 <= addr(ops[0]) < ESP0: outs_hs.append(tuple(st[0]))
        else: st[i] = st[0]
        if op in ("fstp", "fstps", "fstpl", "fstpt"): st.pop(0)
        continue
    if op == "fxch":
        i = sti(ops[0]) if ops else 1
        fxch(); st[0], st[i] = st[i], st[0]; continue
    m = re.match(r"^f(add|sub|subr|mul)(p?)([sl]?)$", op)
    if m:
        kind, pop, m32 = m.groups()
        if m32 or (ops and sti(ops[0]) is None):
            b = fload(addr(ops[0])); dst, x, y = 0, st[0], b; srcs = [st[0]]; ar = aregs(ops[0])
        else:
            s_, d_ = (sti(ops[0]), sti(ops[1])) if len(ops) == 2 else (0, 1)
            dst = d_; ar = ()
            if d_ == 0: x, y = st[0], st[s_]
            else: x, y = st[d_], st[0]
            srcs = [st[0], st[d_ or s_]]
        if kind == "add": e = node("+", tuple(x), tuple(y))
        elif kind == "mul": e = node("*", tuple(x), tuple(y))
        elif dst == 0: e = node("-", tuple(x), tuple(y)) if kind == "sub" else node("-", tuple(y), tuple(x))
        else: e = node("-", tuple(y), tuple(x)) if kind == "sub" else node("-", tuple(x), tuple(y))
        v = mk(e)
        ready[id(v)] = fpop(srcs, 3, True, addrs=ar, mul=kind == "mul")
        st[dst] = v
        if pop: st.pop(0)
        continue
    raise SystemExit("unknown: %s %s" % (op, args))

def show(e):
    if e[0] == "x": return "x%d" % e[1]
    if e[0] == "c": return "c%d" % e[1]
    if e[0] == "m": return "m%x" % e[1]
    if e[0] == "r": return "R(%s)" % show(e[1])
    if e[0] == "i": return "I(%s)" % show(e[1])
    return "(%s %s %s)" % (show(e[1]), e[0], show(e[2]))
if SYM and (FUNC == "mp3_half_slot" or FUNC.startswith("rr_loop")):
    for i, e in enumerate(outs_hs): print("s%d = %s" % (i, show(e)))
if SYM and not FUNC.startswith(("lee", "rr_loop", "mp3_half_slot")):
    for a_ in sorted(fstored): print("m%x = %s" % (a_, show(fstored[a_])))
if SYM and FUNC.startswith("lee"):
    for i in range(16): print("x%d = %s" % (i, show(mem[XBASE + 4 * i])))
print("%s: %d instructions, about %d cycles (P5 model, warm), x87 stack left %d" % (FUNC, nins, cyc, len(st)), file=sys.stderr)
