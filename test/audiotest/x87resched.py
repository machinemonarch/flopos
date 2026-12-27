#!/usr/bin/env python3
"""An x87 function of mp3.c put in the Pentium's order, the same bits.

    test/audiotest/x87resched.py FUNC [--write]

FUNC is one of mp3.c's straight-line x87 functions written in asm (as
mp3_dct18): its arguments pointers, its outputs floats it stores through
them.  Builds mp3speed, runs FUNC on symbols (x87time.py), orders the same
operations anew (x87gen.py: every value the code rounds through a float in
memory stored and read back, every other kept in the FPU, the same
operations), and says both cycle estimates.  --write puts the new code in
mp3.c in place of the old (between "FUNC:" and its ".size"), builds again,
and says ok if the outputs are the same expressions as before."""
import os, re, subprocess, sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "..", ".."))
MP3C = os.path.join(ROOT, "src/apps/lib/audio/mp3.c")
REGS = ["%esi", "%edi", "%edx", "%ecx", "%ebx", "%ebp"]
SAVED = ("%esi", "%edi", "%ebx", "%ebp")

def build(tag):
    os.environ["MP3SPEED_OUT"] = os.path.join(ROOT, "build", "audiotest", "x87resched")
    sys.path.insert(0, HERE)
    import mp3speed
    os.makedirs(mp3speed.OUT, exist_ok=True)
    return mp3speed.build(mp3speed.ROOT, tag)

def sym(exe, func):
    r = subprocess.run([sys.executable, os.path.join(HERE, "x87time.py"), exe, func, "--sym"], capture_output=True, text=True)
    if r.returncode: print(r.stderr); sys.exit("FAILED: x87time.py on %s" % func)
    return r.stdout, r.stderr.strip()

def main():
    func = sys.argv[1]
    exe = build("old")
    text, t0 = sym(exe, func)
    import x87gen
    outs = x87gen.read_sym(text)
    leaves = set(re.findall(r"m[0-9a-f]+", text))
    def operand(name):
        a = int(name[1:], 16)
        i, off = (a - 0x400000) // 0x100000, (a - 0x400000) % 0x100000
        return "%d(%s)" % (off, REGS[i]), i
    leaf = {n: operand(n)[0] for n in leaves}
    nargs = 1 + max(operand(n)[1] for n in leaves)
    written = {operand(n)[0]: n for n, _ in outs}
    alias = {w: n for w, n in written.items() if n in leaves}
    code, nslots = x87gen.schedule([(operand(n)[0], e) for n, e in outs], leaf, alias)
    saved = [r for r in REGS[:nargs] if r in SAVED]
    body = ["pushl %s" % r for r in saved]
    body += ["movl %d(%%esp),%s" % (4 * (len(saved) + 1 + i), REGS[i]) for i in range(nargs)]
    body += ["subl $%d,%%esp" % (4 * nslots)] + code + ["addl $%d,%%esp" % (4 * nslots)]
    body += ["popl %s" % r for r in reversed(saved)] + ["ret"]
    print(t0)
    if "--write" not in sys.argv:
        print("%s: %d instructions as made anew (--write to put them in)" % (func, len(body)))
        return
    src = open(MP3C).read()
    a = src.index('"%s:\\n"\n' % func) + len('"%s:\\n"\n' % func)
    b = src.index('"   .size %s' % func, a)
    src = src[:a] + "".join('"   %s\\n"\n' % l for l in body) + src[b:]
    open(MP3C, "w").write(src)
    exe = build("new")
    got, t1 = sym(exe, func)
    print(t1)
    print("ok" if got == text else "FAILED: not the same expressions")

main()
