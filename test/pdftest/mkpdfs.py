#!/usr/bin/env python3
"""mkpdfs.py -- the PDF test's files, made from scratch (see pdfcheck.py).

    mkpdfs.py DIR [--far]   writes DIR/*.pdf and DIR/*.want (the text each must give)

Each file is written by the small writer here, so every part of it is
known: cross-reference tables and streams, object streams, an update on
top, a broken index, every filter, fonts mapped by ToUnicode, by
/Differences and as Identity-H, two columns, and the standard security
handler (RC4 40 and 128 bit, AES-128 and AES-256) with an empty password
and with one.  A .want file holds the paragraphs one per line, a page
starting with "== page N".  --far adds far.pdf, 3 GB long with nothing in
its first 3 GB (a sparse file: it takes a few KB of the disk), so every
offset in its index and its update's /Prev is over 2 GB.
"""
import hashlib, os, random, struct, sys, zlib

# ---- the objects -----------------------------------------------------------------
class Name(str): pass
class Ref:
    def __init__(self, n): self.n = n
class Stream:
    def __init__(self, d, data): self.d = d; self.data = data

def ser(v, enc=None):
    """A value as PDF; enc(bytes, is_stream) seals strings and stream data."""
    if isinstance(v, Name): return b"/" + v.encode()
    if isinstance(v, Ref): return b"%d 0 R" % v.n
    if isinstance(v, bool): return b"true" if v else b"false"
    if v is None: return b"null"
    if isinstance(v, int): return b"%d" % v
    if isinstance(v, float): return (b"%.4f" % v).rstrip(b"0").rstrip(b".")
    if isinstance(v, bytes):
        if enc: v = enc(v, False)
        return b"<" + v.hex().encode() + b">"
    if isinstance(v, str):                 # a literal string, escaped
        b = v.encode("latin-1")
        if enc: return ser(b, enc)
        return b"(" + b.replace(b"\\", b"\\\\").replace(b"(", b"\\(").replace(b")", b"\\)") + b")"
    if isinstance(v, list): return b"[" + b" ".join(ser(x, enc) for x in v) + b"]"
    if isinstance(v, dict): return b"<<" + b"".join(b"/" + k.encode() + b" " + ser(x, enc) + b"\n" for k, x in v.items()) + b">>"
    if isinstance(v, Stream):
        data = enc(v.data, True) if enc else v.data
        d = dict(v.d); d["Length"] = len(data)
        return ser(d, enc) + b"\nstream\n" + data + b"\nendstream"
    raise TypeError(v)

# ---- encryption: the standard security handler (ISO 32000-1 7.6.3, 32000-2 7.6.4) ------
PAD = bytes.fromhex("28BF4E5E4E758A4164004E56FFFA01082E2E00B6D0683E802F0CA9FE6453697A")

def rc4(key, data):
    s = list(range(256)); j = 0
    for i in range(256):
        j = (j + s[i] + key[i % len(key)]) & 255; s[i], s[j] = s[j], s[i]
    i = j = 0; out = bytearray()
    for c in data:
        i = (i + 1) & 255; j = (j + s[i]) & 255; s[i], s[j] = s[j], s[i]
        out.append(c ^ s[(s[i] + s[j]) & 255])
    return bytes(out)

def aes_cbc(key, iv, data, decrypt=False):
    from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes
    c = Cipher(algorithms.AES(key), modes.CBC(iv))
    x = c.decryptor() if decrypt else c.encryptor()
    return x.update(data) + x.finalize()

def aes_ecb(key, data):
    from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes
    x = Cipher(algorithms.AES(key), modes.ECB()).encryptor()
    return x.update(data) + x.finalize()

def hash2b(pw, salt, u):
    k = hashlib.sha256(pw + salt + u).digest()
    i = 0
    while True:
        k1 = (pw + k + u) * 64
        e = aes_cbc(k[:16], k[16:32], k1)
        m = sum(e[:16]) % 3
        k = (hashlib.sha256, hashlib.sha384, hashlib.sha512)[m](e).digest()
        i += 1
        if i >= 64 and e[-1] <= i - 32: break
    return k[:32]

class Sealer:
    """kind: rc4-40, rc4-128, aes-128, aes-256."""
    def __init__(self, kind, user=b"", owner=b"owner", fid=b"0123456789abcdef"):
        self.kind, self.fid, self.P = kind, fid, -3904
        rnd = random.Random(7)
        if kind == "aes-256":
            self.key = bytes(rnd.getrandbits(8) for _ in range(32))
            vs, ks, ovs, oks = (bytes(rnd.getrandbits(8) for _ in range(8)) for _ in range(4))
            self.U = hash2b(user, vs, b"") + vs + ks
            self.UE = aes_cbc(hash2b(user, ks, b""), bytes(16), self.key)
            self.O = hash2b(owner, ovs, self.U) + ovs + oks
            self.OE = aes_cbc(hash2b(owner, oks, self.U), bytes(16), self.key)
            perms = struct.pack("<i", self.P) + b"\xff\xff\xff\xffTadb" + b"abcd"
            self.Perms = aes_ecb(self.key, perms)
            self.R, self.V, self.n = 6, 5, 32
            return
        self.R, self.V, self.n = {"rc4-40": (2, 1, 5), "rc4-128": (3, 2, 16), "aes-128": (4, 4, 16)}[kind]
        # Algorithm 3: O
        okey = hashlib.md5((owner + PAD)[:32]).digest()
        if self.R >= 3:
            for _ in range(50): okey = hashlib.md5(okey).digest()
        okey = okey[:self.n]
        o = rc4(okey, (user + PAD)[:32])
        if self.R >= 3:
            for i in range(1, 20): o = rc4(bytes(b ^ i for b in okey), o)
        self.O = o
        # Algorithm 2: the key
        h = hashlib.md5((user + PAD)[:32] + self.O + struct.pack("<i", self.P) + self.fid)
        key = h.digest()
        if self.R >= 3:
            for _ in range(50): key = hashlib.md5(key[:self.n]).digest()
        self.key = key[:self.n]
        if self.R == 2: self.U = rc4(self.key, PAD)
        else:
            x = rc4(self.key, hashlib.md5(PAD + self.fid).digest())
            for i in range(1, 20): x = rc4(bytes(b ^ i for b in self.key), x)
            self.U = x + bytes(16)

    def dict(self):
        d = {"Filter": Name("Standard"), "V": self.V, "R": self.R, "O": self.O, "U": self.U, "P": self.P}
        if self.kind == "rc4-128": d["Length"] = 128
        if self.kind == "aes-128":
            d.update(Length=128, CF={"StdCF": {"CFM": Name("AESV2"), "AuthEvent": Name("DocOpen"), "Length": 16}},
                     StmF=Name("StdCF"), StrF=Name("StdCF"))
        if self.kind == "aes-256":
            d.update(Length=256, CF={"StdCF": {"CFM": Name("AESV3"), "AuthEvent": Name("DocOpen"), "Length": 32}},
                     StmF=Name("StdCF"), StrF=Name("StdCF"), UE=self.UE, OE=self.OE, Perms=self.Perms)
        return d

    def for_obj(self, num):
        if self.kind == "aes-256": k = self.key
        else:
            k = hashlib.md5(self.key + struct.pack("<I", num)[:3] + b"\0\0" + (b"sAlT" if self.kind == "aes-128" else b"")).digest()
            k = k[:min(self.n + 5, 16)]
        def enc(data, is_stream):
            if self.kind.startswith("rc4"): return rc4(k, data)
            iv = hashlib.md5(data + b"iv").digest()
            pad = 16 - len(data) % 16
            return iv + aes_cbc(k, iv, data + bytes([pad]) * pad)
        return enc

# ---- the writer ----------------------------------------------------------------------
class Doc:
    def __init__(self): self.objs = {}
    def add(self, v):
        n = len(self.objs) + 1; self.objs[n] = v; return Ref(n)
    def reserve(self):
        n = len(self.objs) + 1; self.objs[n] = None; return Ref(n)

    def save(self, root, xref="classic", objstm=False, sealer=None, info=None, compress_xref=False, gap=0):
        """gap: bytes (zeros) to come after the header when it is written
        (write_gap): every offset counts them."""
        out = bytearray(b"%PDF-1.7\n%\xe2\xe3\xcf\xd3\n")
        self.head = len(out)
        L = lambda: len(out) + gap
        offs, packed, instm = {}, {}, {}
        nums = sorted(self.objs)
        enc_num = None
        if sealer:
            enc_num = max(nums) + 1
            self.objs[enc_num] = sealer.dict(); nums.append(enc_num)
        if objstm:
            # every object that is not a stream (nor the Encrypt dictionary) into object
            # streams: one, or (objstm a number) that many objects to each
            inner = [n for n in nums if not isinstance(self.objs[n], Stream) and n != enc_num]
            per = objstm if objstm is not True else len(inner) or 1
            for g in range(0, len(inner), per):
                head, body = [], b""
                for k, n in enumerate(inner[g:g + per]):
                    head.append(b"%d %d" % (n, len(body)))
                    body += ser(self.objs[n]) + b"\n"
                    packed[n] = k
                h = b" ".join(head) + b"\n"
                sn = max(nums) + 1
                data = zlib.compress(h + body)
                self.objs[sn] = Stream({"Type": Name("ObjStm"), "N": len(inner[g:g + per]), "First": len(h),
                                        "Filter": Name("FlateDecode")}, data)
                nums.append(sn)
                for n in inner[g:g + per]: instm[n] = sn
        for n in nums:
            if n in packed: continue
            offs[n] = L()
            enc = sealer.for_obj(n) if sealer and n != enc_num else None
            out += b"%d 0 obj\n" % n + ser(self.objs[n], enc) + b"\nendobj\n"
        size = max(nums) + 2
        trailer = {"Size": size, "Root": root}
        if info: trailer["Info"] = info
        if sealer: trailer["Encrypt"] = Ref(enc_num); trailer["ID"] = [sealer.fid, sealer.fid]
        start = L()
        if xref == "classic":
            out += b"xref\n0 %d\n0000000000 65535 f \n" % (size - 1)
            for n in range(1, size - 1):
                out += b"%010d 00000 n \n" % offs[n] if n in offs else b"0000000000 00000 f \n"
            out += b"trailer\n" + ser(trailer) + b"\n"
        else:
            xn = size - 1
            offs[xn] = start
            rows = []
            for n in range(0, size):
                if n in packed: rows.append(struct.pack(">BIH", 2, instm[n], packed[n]))
                elif n in offs: rows.append(struct.pack(">BIH", 1, offs[n], 0))
                else: rows.append(struct.pack(">BIH", 0, 0, 0xFFFF))
            d = dict(trailer, Type=Name("XRef"), W=[1, 4, 2], Size=size + 0)
            data = b"".join(rows)
            if compress_xref:
                # PNG "Up" rows, as most writers do
                prev, pr = bytes(7), b""
                for r in rows:
                    pr += b"\x02" + bytes((a - b) & 255 for a, b in zip(r, prev)); prev = r
                data = zlib.compress(pr)
                d.update(Filter=Name("FlateDecode"), DecodeParms={"Predictor": 12, "Columns": 7})
            out += b"%d 0 obj\n" % xn + ser(Stream(d, data)) + b"\nendobj\n"
        out += b"startxref\n%d\n%%%%EOF\n" % start
        self.last_xref, self.size = start, size
        return bytes(out)

    def update(self, base, changed, root, prev, gap=0):
        """An incremental update: the changed objects appended, a new table with /Prev."""
        out = bytearray(base)
        offs = {}
        for n, v in changed.items():
            offs[n] = len(out) + gap
            out += b"%d 0 obj\n" % n + ser(v) + b"\nendobj\n"
        start = len(out) + gap
        out += b"xref\n0 1\n0000000000 65535 f \n"
        for n in sorted(offs): out += b"%d 1\n%010d 00000 n \n" % (n, offs[n])
        out += b"trailer\n" + ser({"Size": max(self.size, max(offs) + 1), "Root": root, "Prev": prev}) + b"\n"
        out += b"startxref\n%d\n%%%%EOF\n" % start
        return bytes(out)

# ---- filters, done -----------------------------------------------------------------------
def lzw(data, early=1):
    table = {bytes([i]): i for i in range(256)}
    nxt, bits, out, acc, nb = 258, 9, bytearray(), 0, 0
    def put(code):
        nonlocal acc, nb
        acc = acc << bits | code; nb += bits
        while nb >= 8: out.append(acc >> (nb - 8) & 255); nb -= 8
    put(256)
    w = b""
    for c in data:
        wc = w + bytes([c])
        if wc in table: w = wc; continue
        put(table[w])
        if nxt < 4096:
            table[wc] = nxt; nxt += 1
            if nxt + early > (1 << bits) and bits < 12: bits += 1
        else:
            put(256); table = {bytes([i]): i for i in range(256)}; nxt, bits = 258, 9
        w = bytes([c])
    if w: put(table[w])
    put(257)
    if nb: out.append(acc << (8 - nb) & 255)
    return bytes(out)

def a85(data):
    out = bytearray()
    for i in range(0, len(data), 4):
        chunk = data[i:i + 4]; n = len(chunk)
        v = int.from_bytes(chunk + bytes(4 - n), "big")
        if v == 0 and n == 4: out += b"z"; continue
        d = []
        for _ in range(5): d.append(v % 85); v //= 85
        out += bytes(33 + x for x in reversed(d))[:n + 1]
        if len(out) % 60 < 5: out += b"\n"
    return bytes(out) + b"~>"

def rle(data):
    out, i = bytearray(), 0
    while i < len(data):
        j = i
        while j < len(data) and j - i < 128 and data[j] == data[i]: j += 1
        if j - i >= 3: out += bytes([257 - (j - i), data[i]]); i = j; continue
        j = i
        while j < len(data) and j - i < 128 and not (j + 2 < len(data) and data[j] == data[j + 1] == data[j + 2]): j += 1
        out += bytes([j - i - 1]) + data[i:j]; i = j
    return bytes(out) + b"\x80"

def png_up(data, cols):
    out, prev = bytearray(), bytes(cols)
    for i in range(0, len(data), cols):
        row = data[i:i + cols].ljust(cols, b" ")
        out += b"\x02" + bytes((a - b) & 255 for a, b in zip(row, prev)); prev = row
    return bytes(out)

def tiff2(data, cols):
    out = bytearray()
    for i in range(0, len(data), cols):
        row = data[i:i + cols].ljust(cols, b" ")
        out += bytes([row[0]]) + bytes((row[k] - row[k - 1]) & 255 for k in range(1, cols))
    return bytes(out)

# ---- text on pages -----------------------------------------------------------------------
HELV = [278, 278, 355, 556, 556, 889, 667, 191, 333, 333, 389, 584, 278, 333, 278, 278] + [556] * 10 + \
       [278, 278, 584, 584, 584, 556, 1015, 667, 667, 722, 722, 667, 611, 778, 722, 278, 500, 667, 556, 833, 722,
        778, 667, 778, 722, 667, 611, 722, 667, 944, 667, 667, 611, 278, 278, 278, 469, 556, 333, 556, 556, 500,
        556, 556, 278, 556, 556, 222, 222, 500, 222, 833, 556, 556, 556, 556, 333, 500, 278, 556, 500, 722, 500,
        500, 500, 334, 260, 334, 584]

def width(s, size): return sum(HELV[ord(c) - 32] if 32 <= ord(c) < 127 else 556 for c in s) * size / 1000

def esc(s): return s.replace("\\", "\\\\").replace("(", "\\(").replace(")", "\\)")

def wrap(text, size, w):
    lines, cur = [], ""
    for word in text.split():
        t = (cur + " " + word).strip()
        if width(t, size) > w and cur: lines.append(cur); cur = word
        else: cur = t
    if cur: lines.append(cur)
    return lines

def column(paras, x, y, w, font="F1", lead=1.25):
    """Paragraphs (text, size) set at x from y down: the content, and where it ended."""
    ops = []
    for text, size in paras:
        for line in wrap(text, size, w):
            ops.append("BT /%s %g Tf %g %g Td (%s) Tj ET" % (font, size, x, y, esc(line)))
            y -= size * lead
        y -= size * 0.8
    return "\n".join(ops), y

WORDS = ("the quick brown fox jumps over a lazy dog while seven bright owls read old floppy disks by "
         "candle light and every page turns slowly into another story about small machines that dream").split()

def prose(rnd, n):
    s = " ".join(rnd.choice(WORDS) for _ in range(n))
    return s[0].upper() + s[1:] + "."

def helvetica(): return {"Type": Name("Font"), "Subtype": Name("Type1"), "BaseFont": Name("Helvetica"),
                         "Encoding": Name("WinAnsiEncoding")}

def simple_doc(pages, fonts=None, filt=None, mediabox=(0, 0, 612, 792), rotate=None, extra=None):
    """pages: content strings.  filt(data) -> (data, dict of filter entries)."""
    d = Doc()
    cat = d.reserve(); tree = d.reserve()
    fres = {"F1": d.add(helvetica())}
    if fonts: fres.update(fonts(d))
    kids = []
    for i, c in enumerate(pages):
        data, fd = (filt(c.encode("latin-1"), i) if filt else (c.encode("latin-1"), {}))
        cs = d.add(Stream(fd, data))
        pg = {"Type": Name("Page"), "Parent": tree, "Contents": cs, "Resources": {"Font": fres}}
        if rotate: pg["Rotate"] = rotate
        if extra: extra(d, pg, i)
        kids.append(d.add(pg))
    d.objs[tree.n] = {"Type": Name("Pages"), "Kids": kids, "Count": len(kids), "MediaBox": list(mediabox)}
    d.objs[cat.n] = {"Type": Name("Catalog"), "Pages": tree}
    return d, cat

def want_file(path, pages):
    with open(path, "w") as f:
        for i, paras in enumerate(pages):
            f.write("== page %d\n" % (i + 1))
            for p in paras: f.write(p + "\n")

def basic_pages(seed, n=2):
    rnd = random.Random(seed)
    pages, wants = [], []
    for k in range(n):
        paras = [("Chapter %d" % (k + 1), 20)] + [(prose(rnd, 40 + 10 * j), 11) for j in range(3)]
        c, _ = column(paras, 72, 720, 468)
        pages.append(c)
        wants.append(["## Chapter %d" % (k + 1)] + [t for t, _ in paras[1:]])
    return pages, wants

def main(out, far=False):
    os.makedirs(out, exist_ok=True)
    def save(name, data, wants, gap=0, head=0):
        with open(os.path.join(out, name + ".pdf"), "wb") as f:
            f.write(data[:head])
            f.seek(head + gap)                   # skipped: zeros, never written
            f.write(data[head:])
        want_file(os.path.join(out, name + ".want"), wants)

    if far:
        # 0. far into a 3 GB file: the index's offsets, and the update's /Prev, over 2 GB
        gap = 3 << 30
        pages, wants = basic_pages(14)
        d, cat = simple_doc(pages)
        base = d.save(cat, gap=gap)
        newc, _ = column([("Far Away", 20), ("This page was written again, three gigabytes in.", 11)], 72, 720, 468)
        tree = d.objs[cat.n]["Pages"]
        first = d.objs[tree.n]["Kids"][0].n
        pg = dict(d.objs[first]); n = max(d.objs) + 1
        pg["Contents"] = Ref(n)
        data = d.update(base, {n: Stream({}, newc.encode("latin-1")), first: pg}, cat, d.last_xref, gap=gap)
        save("far", data, [["## Far Away", "This page was written again, three gigabytes in."]] + wants[1:], gap, d.head)

    # 1. a classic table, plain content
    pages, wants = basic_pages(1)
    d, cat = simple_doc(pages)
    save("classic", d.save(cat, info=d.add({"Title": "A plain one"})), wants)

    # 2. a cross-reference stream (with the PNG predictor) and an object stream
    pages, wants = basic_pages(2)
    d, cat = simple_doc(pages, filt=lambda b, i: (zlib.compress(b), {"Filter": Name("FlateDecode")}))
    save("xrefstream", d.save(cat, xref="stream", objstm=True, compress_xref=True), wants)

    # 3. an update on top: page 1 written again
    pages, wants = basic_pages(3)
    d, cat = simple_doc(pages)
    base = d.save(cat)
    newc, _ = column([("Revised", 20), ("This page was written again in an update.", 11)], 72, 720, 468)
    pg1 = [n for n, v in d.objs.items() if isinstance(v, dict) and v.get("Type") == "Page"][0]
    cn = len(d.objs) + 1
    page = dict(d.objs[pg1]); page["Contents"] = Ref(cn)
    upd = d.update(base, {cn: Stream({}, newc.encode()), pg1: page}, cat, d.last_xref)
    wants[0] = ["## Revised", "This page was written again in an update."]
    save("update", upd, wants)

    # 4. broken: the index points nowhere, and startxref is wrong
    pages, wants = basic_pages(4)
    d, cat = simple_doc(pages)
    b = bytearray(d.save(cat))
    x = b.rindex(b"xref\n0 ")
    b[x:x + 4] = b"xxxx"                           # no table
    save("broken", bytes(b), wants)
    b = bytearray(d.save(cat))
    b = b.replace(b"startxref\n", b"startxref\n9")  # off by a lot
    save("broken2", bytes(b), wants)
    # streams whose /Length is wrong, or indirect
    import re
    b = re.sub(rb"/Length (\d+)", lambda m: b"/Length " + b"9" * len(m.group(1)), d.save(cat))
    save("badlength", b, wants)

    # 5. every filter, a page each
    rnd = random.Random(5)
    kinds = ["hex", "a85", "lzw", "lzw0", "rle", "flate-png", "flate-tiff", "a85+flate", "hex+lzw", "flate-raw"]
    paras = [[(prose(rnd, 30), 11)] for _ in kinds]
    pages = [column(p, 72, 720, 468)[0] for p in paras]
    def filt(b, i):
        k = kinds[i]
        if k == "hex": return b.hex().encode() + b">", {"Filter": Name("ASCIIHexDecode")}
        if k == "a85": return a85(b), {"Filter": Name("ASCII85Decode")}
        if k == "lzw": return lzw(b), {"Filter": Name("LZWDecode")}
        if k == "lzw0": return lzw(b, 0), {"Filter": Name("LZWDecode"), "DecodeParms": {"EarlyChange": 0}}
        if k == "rle": return rle(b), {"Filter": Name("RunLengthDecode")}
        if k == "flate-png": return zlib.compress(png_up(b, 20)), {"Filter": Name("FlateDecode"), "DecodeParms": {"Predictor": 12, "Columns": 20}}
        if k == "flate-tiff": return zlib.compress(tiff2(b, 24)), {"Filter": Name("FlateDecode"), "DecodeParms": {"Predictor": 2, "Columns": 24}}
        if k == "a85+flate": return a85(zlib.compress(b)), {"Filter": [Name("ASCII85Decode"), Name("FlateDecode")]}
        if k == "hex+lzw": return lzw(b).hex().encode() + b">", {"Filter": [Name("AHx"), Name("LZW")]}
        if k == "flate-raw":                       # no zlib header, no sum: some writers do that
            z = zlib.compressobj(9, zlib.DEFLATED, -15); return z.compress(b) + z.flush(), {"Filter": Name("FlateDecode")}
    d, cat = simple_doc(pages, filt=filt)
    # content wanted contains the text plus trailing padding spaces for predictors: trimmed by the reader
    save("filters", d.save(cat), [[t for t, _ in p] for p in paras])

    # 6. ToUnicode: codes 1.. stand for letters; a ligature; bfrange and bfchar
    text = "office affinity first fjord"
    alphabet = sorted(set(text.replace("ffi", "\x01").replace("fi", "\x02")) - {" ", "\x01", "\x02"})
    codes = {}
    for i, ch in enumerate(alphabet): codes[ch] = i + 3
    def tu_fonts(d):
        cmap = ["/CIDInit /ProcSet findresource begin 12 dict begin begincmap",
                "1 begincodespacerange <00> <FF> endcodespacerange",
                "3 beginbfchar <01> <006600660069> <02> <FB01> <20> <0020> endbfchar"]
        rng = ["%d beginbfrange" % len(alphabet)]
        for ch, c in codes.items(): rng.append("<%02X> <%02X> <%04X>" % (c, c, ord(ch)))
        cm = "\n".join(cmap + rng + ["endbfrange", "endcmap CMapName currentdict /CMap defineresource pop end end"])
        tu = d.add(Stream({}, cm.encode()))
        return {"F2": d.add({"Type": Name("Font"), "Subtype": Name("Type1"), "BaseFont": Name("ABCDEF+Weird"),
                             "FirstChar": 0, "LastChar": 255, "Widths": [500] * 256, "ToUnicode": tu})}
    enc = "".join(chr(codes.get(ch, ord(ch))) for ch in text.replace("ffi", "\x01").replace("fi", "\x02"))
    enc = "".join("\\%03o" % ord(c) for c in enc)
    page = "BT /F2 12 Tf 72 700 Td (%s) Tj ET" % enc
    d, cat = simple_doc([page], fonts=tu_fonts)
    save("tounicode", d.save(cat), [["office affinity first fjord"]])

    # 7. /Differences: names for codes, over WinAnsi
    def diff_fonts(d):
        return {"F2": d.add({"Type": Name("Font"), "Subtype": Name("Type1"), "BaseFont": Name("Times-Roman"),
                             "Encoding": {"Type": Name("Encoding"), "BaseEncoding": Name("WinAnsiEncoding"),
                                          "Differences": [1, Name("Aring"), Name("adieresis"), Name("odieresis"),
                                                          Name("fi"), Name("emdash"), Name("uni0161"),
                                                          Name("f_f"), Name("quoteright"), Name("Lslash")]}})}
    page = "BT /F2 12 Tf 72 700 Td (\\001ngstr\\002m \\004nds h\\003r\\005\\006 o\\007icer\\010s \\011\\363d\\274) Tj ET"
    d, cat = simple_doc([page], fonts=diff_fonts)
    save("differences", d.save(cat), [["Ångsträm finds hör—š officer’s Łód¼"]])

    # 8. Identity-H: two-byte glyph ids, widths in /W, text by ToUnicode
    words = "Two byte codes read right"
    gids = {ch: 100 + i for i, ch in enumerate(sorted(set(words)))}
    def cid_fonts(d):
        lines = ["/CIDInit /ProcSet findresource begin 12 dict begin begincmap",
                 "1 begincodespacerange <0000> <FFFF> endcodespacerange", "%d beginbfchar" % len(gids)]
        for ch, g in gids.items(): lines.append("<%04X> <%04X>" % (g, ord(ch)))
        lines += ["endbfchar", "endcmap end end"]
        tu = d.add(Stream({}, "\n".join(lines).encode()))
        desc = d.add({"Type": Name("FontDescriptor"), "FontName": Name("Fake"), "Flags": 4, "FontBBox": [0, -200, 1000, 900],
                      "ItalicAngle": 0, "Ascent": 900, "Descent": -200, "CapHeight": 700, "StemV": 80})
        cidf = d.add({"Type": Name("Font"), "Subtype": Name("CIDFontType2"), "BaseFont": Name("Fake"),
                      "CIDSystemInfo": {"Registry": "Adobe", "Ordering": "Identity", "Supplement": 0},
                      "FontDescriptor": desc, "DW": 1000, "W": [100, [250, 600, 600], 103, 140, 520]})
        return {"F2": d.add({"Type": Name("Font"), "Subtype": Name("Type0"), "BaseFont": Name("Fake"),
                             "Encoding": Name("Identity-H"), "DescendantFonts": [cidf], "ToUnicode": tu})}
    hexs = "".join("%04X" % gids[ch] for ch in words)
    page = "BT /F2 12 Tf 72 700 Td <%s> Tj ET" % hexs
    d, cat = simple_doc([page], fonts=cid_fonts)
    save("identityh", d.save(cat), [[words]])

    # 9. two columns under a title, a running head and page numbers
    rnd = random.Random(9)
    pages, wants = [], []
    for k in range(3):
        left = [(prose(rnd, 45), 10) for _ in range(3)]
        right = [(prose(rnd, 45), 10) for _ in range(3)]
        title = [("Two Columns Part %d" % (k + 1), 18)]
        c0, y = column(title, 72, 720, 468)
        c1, _ = column(left, 72, y - 10, 220)
        c2, _ = column(right, 320, y - 10, 220)
        head = "BT /F1 9 Tf 72 760 Td (The Journal of Small Machines) Tj ET"
        foot = "BT /F1 9 Tf 300 40 Td (%d) Tj ET" % (k + 1)
        pages.append("\n".join([head, c0, c1, c2, foot]))
        w = ["## Two Columns Part %d" % (k + 1)] + [t for t, _ in left + right]
        wants.append((["The Journal of Small Machines"] if k == 0 else []) + w)
    d, cat = simple_doc(pages)
    save("twocol", d.save(cat), wants)

    # 10. sealed: RC4 40 and 128, AES-128 and AES-256, empty password; and one with a password
    for kind in ("rc4-40", "rc4-128", "aes-128", "aes-256"):
        pages, wants = basic_pages(10)
        d, cat = simple_doc(pages, filt=lambda b, i: (zlib.compress(b), {"Filter": Name("FlateDecode")}))
        save("sealed-" + kind, d.save(cat, sealer=Sealer(kind), info=d.add({"Title": "Sealed " + kind})), wants)
    pages, wants = basic_pages(11)
    d, cat = simple_doc(pages)
    save("locked-aes-256", d.save(cat, sealer=Sealer("aes-256", user=b"secret")), wants)
    d, cat = simple_doc(pages)
    save("locked-rc4-128", d.save(cat, sealer=Sealer("rc4-128", user=b"secret")), wants)
    d, cat = simple_doc(pages)
    save("sealed-objstm", d.save(cat, sealer=Sealer("aes-128"), xref="stream", objstm=True), wants)

    # 11. a form XObject with text, an inline image between, a page turned
    def form_extra(d, pg, i):
        f = d.add(Stream({"Type": Name("XObject"), "Subtype": Name("Form"), "BBox": [0, 0, 600, 800],
                          "Matrix": [1, 0, 0, 1, 0, -100], "Resources": {"Font": pg["Resources"]["Font"]}},
                         b"BT /F1 11 Tf 72 600 Td (Text inside a form.) Tj ET"))
        pg["Resources"]["XObject"] = {"Fm1": f}
    img = bytes(range(48)) + b"EI not the end" + bytes(range(40))
    page = ("BT /F1 11 Tf 72 700 Td (Before the picture.) Tj ET\nq 10 0 0 10 72 600 cm BI /W 4 /H 6 /CS /RGB /BPC 8 ID "
            ).encode("latin-1") + img[:72] + b" EI Q\n/Fm1 Do\nBT /F1 11 Tf 72 400 Td (After the form.) Tj ET"
    d, cat = simple_doc([page.decode("latin-1")], extra=form_extra)
    save("forms", d.save(cat), [["Before the picture.", "Text inside a form.", "After the form."]])
    pages, wants = basic_pages(12, 1)
    d, cat = simple_doc(pages, rotate=90)
    save("rotated", d.save(cat), wants)

    # 12. many pages, for the speed and the page tree (balanced, Count inherited)
    rnd = random.Random(13)
    d = Doc()
    cat = d.reserve(); top = d.reserve()
    font = {"F1": d.add(helvetica())}
    mids, wants = [], []
    for m in range(10):
        mid = d.reserve(); kids = []
        for k in range(30):
            paras = [(prose(rnd, 60), 10) for _ in range(6)]
            c, _ = column(paras, 72, 740, 468)
            cs = d.add(Stream({"Filter": Name("FlateDecode")}, zlib.compress(c.encode())))
            kids.append(d.add({"Type": Name("Page"), "Parent": mid, "Contents": cs}))
            wants.append([t for t, _ in paras])
        d.objs[mid.n] = {"Type": Name("Pages"), "Parent": top, "Kids": kids, "Count": 30}
        mids.append(mid)
    d.objs[top.n] = {"Type": Name("Pages"), "Kids": mids, "Count": 300, "Resources": {"Font": font}, "MediaBox": [0, 0, 612, 792]}
    d.objs[cat.n] = {"Type": Name("Catalog"), "Pages": top}
    save("book300", d.save(cat, xref="stream", objstm=True, compress_xref=True), wants)

    # 13. pages set far down one tall canvas, as browsers print them: their
    # text placed past 32767 and moved back (a scale on top, as they write it)
    rnd = random.Random(14)
    pages, wants = [], []
    for k in range(8):
        off = 30000 + 45000 * k
        paras = [("Canvas %d" % (k + 1), 20)] + [(prose(rnd, 40 + 10 * j), 11) for j in range(3)]
        c, _ = column(paras, 72, 720 + off, 468)
        pages.append(".24 0 0 .24 0 0 cm 3.125 0 0 3.125 0 -%.2f cm\n" % (off * 3.125) + c)
        wants.append(["## Canvas %d" % (k + 1)] + [t for t, _ in paras[1:]])
    d, cat = simple_doc(pages)
    save("tallcanvas", d.save(cat), wants)

if __name__ == "__main__":
    main(sys.argv[1], "--far" in sys.argv)
