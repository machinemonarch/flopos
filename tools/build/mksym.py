#!/usr/bin/env python3
"""mksym.py KERNEL.ELF OUT -- the kernel's functions by address, for the HUD.

Reads `nm -n` of an ELF linked exactly like kernel.bin (same objects, same
linker script), keeps the code symbols, and writes OUT: "KSYM", a count,
then for each an address (4 bytes) and a name (a length byte and its
letters), in address order.  The HUD reads it from the floppy as KERNEL.SYM
to name the function the processor was in.
"""
import struct, subprocess, sys

elf, out = sys.argv[1], sys.argv[2]
syms = []
for line in subprocess.run(["nm", "-n", "--defined-only", elf], capture_output=True, text=True, check=True).stdout.splitlines():
    parts = line.split()
    if len(parts) != 3 or parts[1] not in "tT" or parts[2].startswith("."):
        continue
    name = parts[2].split(".")[0][:31]          # gcc's .part.0 and .isra.0 left off
    syms.append((int(parts[0], 16), name))
blob = b"KSYM" + struct.pack("<I", len(syms))
for a, n in syms:
    b = n.encode()
    blob += struct.pack("<IB", a, len(b)) + b
open(out, "wb").write(blob)
print("   kernel.sym: %d functions, %d bytes" % (len(syms), len(blob)))
