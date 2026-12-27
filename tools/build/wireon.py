#!/usr/bin/env python3
"""wireon.py IMAGE -- turn the wire on in a FLOPOS floppy image's settings.

A release starts with the serial wire off (`wire on` at its shell turns it
on, and that is kept).  A floppy made for testing over the wire, and every
image the QEMU tests drive through the serial port, needs it on from the
first start: this sets that choice in the image's STATE.BIN, as `wire on`
would.  Prints nothing; exits 1 with a line if the image has no STATE.BIN
in one piece.
"""
import struct
import sys

WIRE = 8                                  # shell.c prefs_keep: bit 3


def main():
    path = sys.argv[1]
    with open(path, "r+b") as f:
        b = bytearray(f.read())
        if struct.unpack_from("<H", b, 11)[0] != 512:
            sys.exit("wireon: not a FLOPOS floppy image")
        spc, res, nfat = b[13], struct.unpack_from("<H", b, 14)[0], b[16]
        rootn, spf = struct.unpack_from("<H", b, 17)[0], struct.unpack_from("<H", b, 22)[0]
        root = (res + nfat * spf) * 512
        data = root + (rootn * 32 + 511) // 512 * 512
        fat = b[res * 512:(res + spf) * 512]

        def nxt(c):
            v = fat[c * 3 // 2] | fat[c * 3 // 2 + 1] << 8
            return v >> 4 if c & 1 else v & 0xFFF

        for i in range(rootn):
            e = b[root + i * 32:root + i * 32 + 32]
            if e[0] in (0, 0xE5) or bytes(e[0:11]) != b"STATE   BIN":
                continue
            first, size = struct.unpack_from("<H", e, 26)[0], struct.unpack_from("<I", e, 28)[0]
            n = (size + spc * 512 - 1) // (spc * 512)
            c = first
            for _ in range(n - 1):
                if nxt(c) != c + 1:
                    sys.exit("wireon: STATE.BIN is not in one piece")
                c += 1
            at = data + (first - 2) * spc * 512 + size - 160      # store.c: SavedPrefs
            bits = 0
            if b[at:at + 4] == b"PREF":
                had, s = struct.unpack_from("<II", b, at + 4)
                if s == had ^ 0x50524546:
                    bits = had
            bits |= WIRE
            b[at:at + 12] = b"PREF" + struct.pack("<II", bits, bits ^ 0x50524546)
            f.seek(0)
            f.write(b)
            return
    sys.exit("wireon: no STATE.BIN on this image")


if __name__ == "__main__":
    main()
