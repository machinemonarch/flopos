#!/usr/bin/env python3
"""objsame.py OLD_BUILD NEW_BUILD [GONE_NAME ...]

Proves two kernel builds the same program up to layout: every kernel object (OLD/obj/*.o against
NEW/obj/*.o), every loaded section, byte for byte where no relocation sits; where one sits, its
type and offset the same and it must reach the same thing (a named symbol and addend; a place in a
section; for text in a string section, the same string). String sections are compared as the set
of their strings. Sections only in OLD must be .text.<a GONE_NAME>. Prints every other difference."""
import os, sys, struct
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from elf32 import Elf, WIDTH, PCREL

old, new, gone = sys.argv[1], sys.argv[2], set(sys.argv[3:])
SHF_ALLOC, SHF_MERGE, SHF_STRINGS = 2, 0x10, 0x20
problems, checked_secs, checked_rels = [], 0, 0

def strings(blob):
    return sorted(blob.split(b"\0"))

def cstr(e, sec, off):
    d = e.data(sec)
    end = d.index(b"\0", off)
    return d[off:end]

def target(e, sec, off, typ, sym):
    w = WIDTH[typ]
    raw = e.data(sec)[off:off + w]
    add = int.from_bytes(raw, "little", signed=True)
    if sym.shndx == 0:                          # undefined here: another object's symbol, by name
        return ("ext", sym.name, add)
    if sym.shndx >= 0xff00:
        return ("abs", sym.name, add)
    tsec = e.secs[sym.shndx]
    place = sym.value + add
    if tsec.flags & SHF_STRINGS and typ not in PCREL:
        return ("str", tsec.name, cstr(e, tsec, place))
    if sym.bind != 0 and sym.name:              # global: by name
        return ("sym", sym.name, add)
    return ("in", tsec.name, place)             # local or a section's own symbol: the place in that section

def compare(name, a, b):
    global checked_secs, checked_rels
    sa = {s.name: s for s in a.secs if s.flags & SHF_ALLOC}
    sb = {s.name: s for s in b.secs if s.flags & SHF_ALLOC}
    for n in sorted(set(sa) - set(sb)):
        if not (n.startswith(".text.") and n[6:] in gone):
            problems.append("%s: section %s only before" % (name, n))
    for n in sorted(set(sb) - set(sa)):
        problems.append("%s: section %s only after" % (name, n))
    for n in sorted(set(sa) & set(sb)):
        x, y = sa[n], sb[n]
        checked_secs += 1
        if x.flags & SHF_STRINGS:
            if strings(a.data(x)) != strings(b.data(y)):
                problems.append("%s: %s holds different strings" % (name, n))
            continue
        if x.size != y.size or x.type != y.type:
            problems.append("%s: %s size %d -> %d" % (name, n, x.size, y.size)); continue
        ra = sorted((o, t) + (s,) for o, t, s in a.rels.get(x.index, []))
        rb = sorted((o, t) + (s,) for o, t, s in b.rels.get(y.index, []))
        if [(o, t) for o, t, _ in ra] != [(o, t) for o, t, _ in rb]:
            problems.append("%s: %s relocations at other places" % (name, n)); continue
        da, db = bytearray(a.data(x)), bytearray(b.data(y))
        for (o, t, s), (_, _, s2) in zip(ra, rb):
            checked_rels += 1
            ta, tb = target(a, x, o, t, s), target(b, y, o, t, s2)
            if ta != tb:
                problems.append("%s: %s +%x reaches %r before, %r after" % (name, n, o, ta, tb))
            da[o:o + WIDTH[t]] = db[o:o + WIDTH[t]] = b"\0" * WIDTH[t]
        if da != db:
            i = next(k for k in range(len(da)) if da[k] != db[k])
            problems.append("%s: %s bytes differ (first at +%x)" % (name, n, i))

objs = sorted(f for f in os.listdir(os.path.join(new, "obj")) if f.endswith(".o"))
for f in objs:
    po = os.path.join(old, "obj", f)
    if not os.path.exists(po):
        problems.append("%s: only after" % f); continue
    compare(f, Elf(po), Elf(os.path.join(new, "obj", f)))
for f in sorted(os.listdir(os.path.join(old, "obj"))):
    if f.endswith(".o") and f not in objs: problems.append("%s: only before" % f)

print("%s vs %s: %d objects, %d sections, %d relocations compared" % (old, new, len(objs), checked_secs, checked_rels))
for p in problems: print("  DIFFERS:", p)
if not problems: print("  same program, up to layout")
