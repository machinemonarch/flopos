"""A small reader for 32-bit little-endian ELF files (kernel.elf, the .o files):
sections, symbols with the file each local one came from, relocations."""
import struct

R_386_32, R_386_PC32, R_386_16, R_386_PC16, R_386_8, R_386_PC8 = 1, 2, 20, 21, 22, 23
WIDTH = {R_386_32: 4, R_386_PC32: 4, R_386_16: 2, R_386_PC16: 2, R_386_8: 1, R_386_PC8: 1}
PCREL = {R_386_PC32, R_386_PC16, R_386_PC8}


class Sec:
    pass


class Sym:
    pass


class Elf:
    def __init__(self, path):
        self.path = path
        d = self.d = open(path, "rb").read()
        assert d[:4] == b"\x7fELF" and d[4] == 1 and d[5] == 1, path
        (self.etype, _, _, self.entry, _, shoff, _, _, _, _, shentsize, shnum, shstrndx) = struct.unpack_from("<HHIIIIIHHHHHH", d, 16)
        self.secs = []
        for i in range(shnum):
            s = Sec()
            (s.name_off, s.type, s.flags, s.addr, s.off, s.size, s.link, s.info, s.align, s.entsize) = struct.unpack_from("<10I", d, shoff + i * shentsize)
            s.index = i
            self.secs.append(s)
        strs = self.secs[shstrndx]
        for s in self.secs:
            s.name = self._str(strs, s.name_off)
        self.syms = []
        self.symtab = None
        for s in self.secs:
            if s.type == 2:                       # SHT_SYMTAB
                self.symtab = s
                st = self.secs[s.link]
                cur = ""
                filesseen = {}
                for i in range(s.size // 16):
                    y = Sym()
                    (n, y.value, y.size, info, other, y.shndx) = struct.unpack_from("<IIIBBH", d, s.off + i * 16)
                    y.name = self._str(st, n)
                    y.bind, y.type, y.index = info >> 4, info & 15, i
                    if y.type == 4:               # STT_FILE
                        cur = y.name
                        if cur:                   # the same source built twice (inflate.c, for the front part): told apart
                            filesseen[cur] = filesseen.get(cur, 0) + 1
                            if filesseen[cur] > 1: cur += "#%d" % filesseen[cur]
                    y.file = cur if y.bind == 0 else ""
                    if y.type == 3 and not y.name and y.shndx < len(self.secs):   # a section's own symbol
                        y.name = self.secs[y.shndx].name
                    self.syms.append(y)
        self.rels = {}                            # index of the section they apply to -> [(offset, type, sym)]
        for s in self.secs:
            if s.type == 9:                       # SHT_REL
                out = []
                for i in range(s.size // 8):
                    off, info = struct.unpack_from("<II", d, s.off + i * 8)
                    out.append((off, info & 255, self.syms[info >> 8]))
                self.rels.setdefault(s.info, []).extend(out)
            assert s.type != 4, "RELA in a 386 file"

    def _str(self, sec, off):
        e = self.d.index(b"\0", sec.off + off)
        return self.d[sec.off + off:e].decode("latin-1")

    def sec(self, name):
        for s in self.secs:
            if s.name == name:
                return s
        return None

    def data(self, s):
        return b"\0" * s.size if s.type == 8 else self.d[s.off:s.off + s.size]

    def at(self, addr, n):
        """n bytes of a linked file at an address (None where nothing is loaded)."""
        for s in self.secs:
            if s.flags & 2 and s.addr <= addr and addr + n <= s.addr + s.size:
                if s.type == 8:
                    return b"\0" * n
                return self.d[s.off + addr - s.addr:s.off + addr - s.addr + n]
        return None

    def sec_of(self, addr):
        for s in self.secs:
            if s.flags & 2 and s.addr <= addr < s.addr + max(s.size, 1):
                return s
        return None
