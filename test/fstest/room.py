#!/usr/bin/env python3
"""A FAT12, FAT16 or FAT32 disk's room, counted from its own table.

    test/fstest/room.py IMAGE [OFFSET]      OFFSET in bytes (32256: sector 63)

Prints three numbers in bytes: free as this table has it (what mdir says),
free as FLOPOS gives it (the very last cluster is never handed out, so
not counted when free), and the room for files in all (the clusters).
"""
import struct, sys

f = open(sys.argv[1], "rb")
off = int(sys.argv[2]) if len(sys.argv) > 2 else 0
f.seek(off); b = f.read(512)
bps, spc, res, nfat, rootn, tot16 = struct.unpack("<HBHBHH", b[11:21])
spf16 = struct.unpack("<H", b[22:24])[0]
tot = tot16 or struct.unpack("<I", b[32:36])[0]
spf = spf16 or struct.unpack("<I", b[36:40])[0]
data = res + nfat * spf + (rootn * 32 + bps - 1) // bps
cl = (tot - data) // spc
f.seek(off + res * bps); t = f.read(spf * bps)
if cl < 4085:   ent = lambda i: (struct.unpack("<H", t[i * 3 // 2:i * 3 // 2 + 2])[0] >> (4 * (i & 1))) & 0xFFF
elif cl < 65525: ent = lambda i: struct.unpack("<H", t[i * 2:i * 2 + 2])[0]
else:           ent = lambda i: struct.unpack("<I", t[i * 4:i * 4 + 4])[0] & 0x0FFFFFFF
n = sum(1 for i in range(2, cl + 2) if not ent(i))
per = spc * bps
print(n * per, (n - (ent(cl + 1) == 0)) * per, cl * per)
