#!/usr/bin/env python3
"""Build dist/flopos.img: a real FAT12 1.44MB floppy that also boots.

The disk is formatted with mformat and the kernel is copied on with mcopy,
so what comes out is an ordinary DOS floppy -- you can mount it, read it in
Windows, and copy your own files into the free space. The boot sector is
then dropped into sector 0 with mformat's own BPB spliced into it, and the
placeholder words in the boot code are patched with the real locations of
SAFFRAN.PIX (the boot picture) and KERNEL.BIN as the filesystem laid them
out.

Nothing here hardcodes a cluster number: the FAT chain is walked and
checked, so if a future kernel grows past a track boundary or lands
somewhere unexpected the build fails loudly instead of shipping a floppy
that does not boot.
"""
import os
import shutil
import struct
import subprocess
import sys

SECTOR = 512
TOTAL_SECTORS = 2880            # 1.44MB: 80 cylinders * 2 heads * 18 sectors

# Two files the OS writes back into, each a fixed size so that it only ever
# overwrites their data sectors and never has to touch the FAT or the
# directory. That is what lets the kernel do without a filesystem driver.
JOURNAL_BYTES = 8192
STATE_BYTES = 512

BOOKMARK_BYTES = 8192
OWL_BYTES = 1024

# browzer's bookmarks on a new floppy: the address, then the title.
DEFAULT_MARKS = [
    ("https://lite.duckduckgo.com/lite/", "DuckDuckGo Lite"),
    ("https://wiby.me/", "Wiby"),
    ("http://frogfind.com/", "FrogFind"),
    ("https://en.wikipedia.org/", "Wikipedia"),
    ("https://somafm.com/", "SomaFM"),
    ("https://72fm.com/", "72FM"),
    ("https://scenestream.net/demovibes/", "Nectarine"),
    ("https://www.kohina.com/", "Kohina"),
    ("https://modarchive.org/", "The Mod Archive"),
    ("https://www.gutenberg.org/", "Project Gutenberg"),
    ("https://nojs.chat/", "nojs.chat"),
    ("https://librespeed.org/", "LibreSpeed"),
    ("https://icanhazip.com/", "icanhazip"),
    ("https://ifconfig.co/", "ifconfig.co"),
    ("https://news.ycombinator.com/", "Hacker News"),
    ("https://lobste.rs/", "Lobsters"),
    ("https://brutalist.report/", "The Brutalist Report"),
]

JOURNAL_HEADER = (
    "FLOPOS journal\r\n"
    "\r\n"
    "Everything below this line was written by the machine itself.\r\n"
    "Words it did not know are recorded here.\r\n"
    "\r\n"
)

# The kernel carries this signature in its data; the four numbers that
# follow it are where these two files ended up.

# The boot sector reserves these words for us; mkimage finds them by
# their placeholder values rather than by a hardcoded offset.  The first
# pair is the boot picture, loaded first; the second is the kernel.
MAGIC_LBA = 0xAA55
MAGIC_CNT = 0x55AA
MAGIC_KLBA = 0xBB66
MAGIC_KCNT = 0x66BB

# Saffran: 768 bytes of palette, then 320x200 pixels.  Made from a photo
# by tools/build/mksplash.py.
SAFFRAN = "data/saffran.pix"
SAFFRAN_BYTES = 768 + 64000


def deflated(data):
    """data as a zlib stream (RFC 1950) the kernel unpacks (src/kernel/inflate.c).
    7-Zip's deflate looks harder for the best matches than zlib's -9 (its
    optimal parsing, 15 passes): the same kind of stream, decoded by the same
    unpacker, some 3% smaller over the floppy -- and fewer bits to decode
    makes it no slower to unpack.  Whichever of the two is smaller is used,
    and it is unpacked here to make sure; without 7z, zlib's."""
    import zlib
    best = zlib.compress(data, 9)
    if shutil.which("7z"):
        import tempfile
        with tempfile.TemporaryDirectory() as d:
            src, gz = os.path.join(d, "f"), os.path.join(d, "f.gz")
            open(src, "wb").write(data)
            p = subprocess.run(["7z", "a", "-tgzip", "-mx=9", "-mfb=258", "-mpass=15", "-mmt=1", gz, src],
                               capture_output=True)
            g = open(gz, "rb").read() if p.returncode == 0 and os.path.exists(gz) else b""
        if g[:3] == b"\x1f\x8b\x08":                 # gzip (RFC 1952): its header, then raw deflate
            flg, at = g[3], 10
            if flg & 4: at += 2 + struct.unpack_from("<H", g, at)[0]
            if flg & 8: at = g.index(b"\0", at) + 1
            if flg & 16: at = g.index(b"\0", at) + 1
            if flg & 2: at += 2
            raw = g[at:-8]
            z = b"\x78\xda" + raw + struct.pack(">I", zlib.adler32(data))
            if len(z) < len(best) and zlib.decompress(z) == data:
                best = z
    elif not getattr(deflated, "said", 0):
        deflated.said = 1
        print("   no 7z (p7zip): packed with zlib, some 30 KB bigger")
    if zlib.decompress(best) != data:
        sys.exit("a packed file does not unpack to what it was")
    return best


def jumps_there(data):
    """A program with each call and far jump holding the place it goes to
    instead of the distance to it (E8, E9 and 0F 80..8F, each followed by
    32 bits): one routine called from fifty places is then the same four
    bytes fifty times, and the program packs some 5% smaller.  The kernel
    turns each back once it has unpacked the program (src/kernel/inflate.c,
    jumps_back, where the rule is written out); jumps_back below is that
    routine again, in Python.  Never for PLAYER.BIN."""
    b = bytearray(data)
    n, i = len(b), 0
    while i + 5 <= n:
        c = b[i]
        if c == 0xE8 or c == 0xE9: at = i + 1
        elif c == 0x0F and i + 6 <= n and b[i + 1] & 0xF0 == 0x80: at = i + 2
        else:
            i += 1
            continue
        end = at + 4
        d = struct.unpack_from("<i", b, at)[0]
        if -end <= d < n:
            struct.pack_into("<i", b, at, d + end if d < n - end else d - n)
        i = end
    return bytes(b)


def jumps_back(data):
    """What the kernel's jumps_back does, step for step."""
    b = bytearray(data)
    n, i = len(b), 0
    if n < 5 or n > 0x7FFFFFFF:
        return bytes(b)
    last = n - 4
    while i < last:
        c = b[i]
        i += 1
        if c != 0xE8 and c != 0xE9:
            if c != 0x0F or i >= last or b[i] & 0xF0 != 0x80:
                continue
            i += 1
        end = i + 4
        w = struct.unpack_from("<I", b, i)[0]
        if w < n: w = (w - end) & 0xFFFFFFFF
        elif (-w) & 0xFFFFFFFF <= end: w = (w + n) & 0xFFFFFFFF
        else:
            i += 4
            continue
        struct.pack_into("<I", b, i, w)
        i += 4
    return bytes(b)


def flz(data, jumps=False):
    """data as the floppy carries it packed: "FLZ1", its size, then a zlib
    stream; or, for a program whose jumps are stored as places, "FLZ2", its
    size, and the stream of the rewritten program, with the checksum at the
    end the one of the program as built: the kernel takes its own after it
    has turned the jumps back, so only the very bytes the build made pass.

    Nothing leaves here unchecked.  The rewritten program is turned back
    and compared with the original, byte for byte; then the packed bytes
    are unpacked the kernel's way, here in Python and (CHECK, see main)
    by the kernel's own source built for this PC, and compared again.  Any
    difference stops the build."""
    import zlib
    if jumps:
        there = jumps_there(data)
        if jumps_back(there) != data:
            sys.exit("a program's jumps, rewritten and turned back, are not what they were: no image is made")
        z = deflated(there)[:-4] + struct.pack(">I", zlib.adler32(data))
    else:
        z = deflated(data)
    blob = (b"FLZ2" if jumps else b"FLZ1") + struct.pack("<I", len(data)) + z
    if unflz(blob) != data:
        sys.exit("a packed file does not unpack to what it was: no image is made")
    return blob


def unflz(blob, name="a packed file"):
    """What the kernel makes of a packed file: its bytes unpacked, jumps
    turned back for "FLZ2", size and checksum as it checks them.  With CHECK
    the kernel's own unpacker does it too, and the two must agree."""
    import tempfile, zlib
    if blob[:4] not in (b"FLZ1", b"FLZ2") or len(blob) < 14:
        sys.exit("%s is not packed as the kernel expects" % name)
    size = struct.unpack_from("<I", blob, 4)[0]
    z = blob[8:]
    if (z[0] & 15) != 8 or ((z[0] << 8) | z[1]) % 31 or z[1] & 32:
        sys.exit("%s: not a zlib stream" % name)
    d = zlib.decompressobj(-15)
    raw = d.decompress(z[2:-4])
    if d.unused_data or not d.eof:
        sys.exit("%s: its packed bytes do not end where they should" % name)
    if blob[:4] == b"FLZ2":
        raw = jumps_back(raw)
    if len(raw) != size or zlib.adler32(raw) != struct.unpack(">I", z[-4:])[0]:
        sys.exit("%s does not unpack to what its size and checksum say" % name)
    if CHECK:
        with tempfile.TemporaryDirectory() as t:
            src, out = os.path.join(t, "in"), os.path.join(t, "out")
            open(src, "wb").write(blob)
            r = subprocess.run([CHECK, src, out], capture_output=True, text=True)
            if r.returncode != 0 or open(out, "rb").read() != raw:
                sys.exit("%s: the kernel's own unpacker makes something else of it%s" % (name, ":\n" + r.stderr if r.stderr else ""))
    return raw


def shown(pix):
    """A .pix picture as the screen shows it: the colour of every pixel,
    whatever number the palette gives it, then the eight entries text over
    the picture is drawn with (0 the shadow and the border, 249..255 the
    greens and white: tools/build/mksplash.py), which must stay where they
    are."""
    pal, px = pix[:768], pix[768:]
    return b"".join(pal[c * 3:c * 3 + 3] for c in px) + pal[0:3] + pal[747:768]


def ozzy_sorted(pix):
    """Ozzy's picture with the photo's own 248 colours (1..248) in another
    order, bluest first, and every pixel renumbered to match: the same
    picture, pixel for pixel, which happens to pack a few bytes smaller,
    enough to end one cluster earlier.  The text's colours are not moved."""
    pal, px = pix[:768], pix[768:]
    order = [0] + sorted(range(1, 249), key=lambda i: (-pal[i * 3 + 2], -pal[i * 3 + 1], -pal[i * 3], i)) + list(range(249, 256))
    new = bytearray(256)
    for i, old in enumerate(order):
        new[old] = i
    out = b"".join(pal[o * 3:o * 3 + 3] for o in order) + bytes(new[c] for c in px)
    if len(out) != len(pix) or shown(out) != shown(pix):
        sys.exit("Ozzy's picture with its palette in another order is not the same picture: no image is made")
    return out


# The kernel's unpacker built for this PC (tools/build/unpackcheck.c, made
# beside the kernel by the Makefile).  main() refuses to go on without it.
CHECK = None


# Turning the jumps back costs the processor a pass over the program; a
# smaller packed file saves it unpacking.  Counted in the emulator (exact
# there: instructions), the two are even where the rewrite makes the packed
# file about 2% smaller; so a program that gains less than this keeps its
# jumps as they are, and none opens slower than it did.
JUMPS_PAY = 0.025


def program_flz(data):
    """A program packed, with its jumps rewritten if that pays (JUMPS_PAY)."""
    plain, rewritten = flz(data), flz(data, jumps=True)
    return rewritten if len(rewritten) <= len(plain) * (1 - JUMPS_PAY) else plain


def packed(path, where=None, jumps=False):
    """The file at path, packed as the kernel unpacks it (src/kernel/inflate.c;
    flz above).  Written beside it as path + ".flz" (in where, if named); a
    file that would not get smaller goes on as it is.  jumps: a program, its
    jumps stored as places where that pays."""
    data = open(path, "rb").read()
    blob = program_flz(data) if jumps else flz(data)
    if len(blob) >= len(data):
        return path
    out = os.path.join(where, os.path.basename(path)) + ".flz" if where else path + ".flz"
    open(out, "wb").write(blob)
    return out


KPACK_MAGIC = b"FLOPOS-KPACK!\x00\x00\x00"


def packed_kernel(path):
    """KERNEL.BIN as the floppy carries it: its front part as it is (it holds
    the unpacker, src/kernel/start.S), then the rest packed like a program,
    jumps stored as places (program_flz above); how many packed bytes follow
    is written into the front part.  Written beside it as path + ".flz"."""
    kern = bytearray(open(path, "rb").read())
    at = kern.find(KPACK_MAGIC)
    if at < 0 or kern.find(KPACK_MAGIC, at + 1) >= 0:
        sys.exit("the kernel should carry its packing signature exactly once")
    low = struct.unpack_from("<I", kern, at + 16)[0]
    if not at + 24 <= low < len(kern):
        sys.exit("the kernel's front part does not make sense")
    rest = bytes(kern[low:])
    blob = program_flz(rest)
    struct.pack_into("<I", kern, at + 20, len(blob) - 8)
    out = path + ".flz"
    open(out, "wb").write(bytes(kern[:low]) + blob)
    return out


def kernel_parts(kern):
    """A KERNEL.BIN, built or as the floppy carries it: its front part with
    the count of packed bytes blanked, and the rest."""
    at = kern.find(KPACK_MAGIC)
    low = struct.unpack_from("<I", kern, at + 16)[0]
    front = bytearray(kern[:low])
    struct.pack_into("<I", front, at + 20, 0)
    return bytes(front), bytes(kern[low:])


def run(*cmd):
    p = subprocess.run(cmd, capture_output=True, text=True)
    if p.returncode != 0:
        sys.exit("%s failed:\n%s%s" % (cmd[0], p.stdout, p.stderr))
    return p.stdout


def find_word(buf, value, lo, hi):
    """Offset of a little-endian u16 equal to value, searched in [lo, hi)."""
    want = struct.pack("<H", value)
    hits = [i for i in range(lo, hi - 1) if buf[i:i + 2] == want]
    if len(hits) != 1:
        sys.exit("expected exactly one 0x%04X placeholder in the boot sector, "
                 "found %d" % (value, len(hits)))
    return hits[0]


def main(pads_on=True):
    if len(sys.argv) < 4:
        sys.exit("usage: mkimage.py boot.bin kernel.bin out.img [app.app ...]")
    boot_path, kern_path, out_path = sys.argv[1:4]
    app_paths = sys.argv[4:]

    boot = bytearray(open(boot_path, "rb").read())
    room = os.path.join(os.path.dirname(kern_path), "room.bin")
    player = os.path.join(os.path.dirname(kern_path), "player.bin")
    global CHECK
    CHECK = os.path.join(os.path.dirname(kern_path), "unpackcheck")
    if not os.access(CHECK, os.X_OK):
        sys.exit("%s is not there (make builds it from tools/build/unpackcheck.c): "
                 "no image is made without the kernel's own unpacker to check it" % CHECK)
    built_kernel = open(kern_path, "rb").read()
    # What each file on the floppy must hold once the kernel has unpacked
    # it: checked against the finished image at the end.
    holds = {}
    kern_path = packed_kernel(kern_path)
    kern = open(kern_path, "rb").read()
    if len(boot) != SECTOR:
        sys.exit("boot sector is %d bytes, must be %d" % (len(boot), SECTOR))

    # ---- lay down a stock FAT12 floppy ---------------------------------
    if os.path.exists(out_path):
        os.remove(out_path)
    with open(out_path, "wb") as f:
        f.truncate(TOTAL_SECTORS * SECTOR)
    # A fixed volume serial. mformat randomises it otherwise, which makes
    # two builds of identical source differ at byte 40 -- and makes any
    # byte-for-byte verification of a written floppy meaningless.
    run("mformat", "-i", out_path, "-f", "1440", "-v", "FLOPOS",
        "-N", "5D0F05E5", "::")

    # The boot sector reads these two, in this order, so they go on first:
    # each lands in one piece, and the drive reads straight on from the
    # picture into the kernel without seeking back.
    if os.path.getsize(SAFFRAN) != SAFFRAN_BYTES:
        sys.exit("%s should be %d bytes" % (SAFFRAN, SAFFRAN_BYTES))
    run("mcopy", "-i", out_path, SAFFRAN, "::SAFFRAN.PIX")
    import tempfile
    tmpdir = tempfile.mkdtemp()
    run("mcopy", "-i", out_path, kern_path, "::KERNEL.BIN")
    # Room for the kernel to grow into, freed again at the end: a bigger
    # kernel then moves nothing after it, and a new build sent over the
    # wire (tools/laptop/push.py) is the kernel's sectors, not the disk's.
    pads = []
    def pad(size, step):
        """The file just put on and this filler fill whole steps (and some
        room besides), so what follows lies where it did until the file
        grows past a step."""
        if not pads_on:
            return
        slot = (size + step // 2 + step - 1) // step * step
        path = os.path.join(tmpdir, "PAD%d.TMP" % len(pads))
        open(path, "wb").write(b"\0" * ((slot - size + 511) // 512 * 512))
        run("mcopy", "-i", out_path, path, "::" + os.path.basename(path))
        pads.append(os.path.basename(path))
    def put(src, name):
        """A file on after the fillers: if the disk is full with them, they
        go first (the files after them may then move, and the next push
        sends more), for the room they hold is the disk's free room."""
        p = subprocess.run(["mcopy", "-i", out_path, src, name], capture_output=True, text=True)
        if p.returncode != 0 and pads:
            print("   the disk is full with the kernel's room to grow in: that room is given up")
            for n in pads: run("mdel", "-i", out_path, "::" + n)
            del pads[:]
            p = subprocess.run(["mcopy", "-o", "-i", out_path, src, name], capture_output=True, text=True)
        if p.returncode != 0:
            sys.exit("mcopy failed:\n%s%s" % (p.stdout, p.stderr))
    pad(os.path.getsize(kern_path), 32768)
    # The two writable files go on next, while the disk is still empty
    # enough that they are certain to land in one piece.
    jpath = os.path.join(tmpdir, "JOURNAL.TXT")
    spath = os.path.join(tmpdir, "STATE.BIN")
    jdata = JOURNAL_HEADER.encode("ascii")
    jdata += b"\x1A" + b"\x00" * (JOURNAL_BYTES - len(jdata) - 1)
    open(jpath, "wb").write(jdata)
    open(spath, "wb").write(b"\x00" * STATE_BYTES)
    run("mcopy", "-i", out_path, jpath, "::JOURNAL.TXT")
    run("mcopy", "-i", out_path, spath, "::STATE.BIN")

    # The authorities secure sites are checked against (tools/build/mkroots.py).
    run("mcopy", "-i", out_path, packed("data/roots.dat", tmpdir), "::ROOTS.DAT")
    holds["ROOTS.DAT"] = "data/roots.dat"
    # And the authorities' certificates that were withdrawn, made with it
    # (eight letters: the kernel finds its own files by their short names).
    run("mcopy", "-i", out_path, packed("data/withdrawn.dat", tmpdir), "::WITHDRAW.DAT")
    holds["WITHDRAW.DAT"] = "data/withdrawn.dat"

    # The wizard's way with words (tools/wizard), read once at boot.
    run("mcopy", "-i", out_path, "data/wizard.wiz", "::WIZARD.WIZ")
    # What `WORD help` shows at the prompt (src/kernel/shell.c), plain text.
    run("mcopy", "-i", out_path, "data/help.txt", "::HELP.TXT")
    # gibson's key hit (tools/build/mkgibson.py), 8-bit at 22050 a second,
    # and the HUD's two chimes: packed, the samples themselves untouched
    # (the read-back at the end unpacks each and compares it with its file).
    for raw, name in (("data/gibson.raw", "GIBSON.RAW"), ("data/hudon.raw", "HUDON.RAW"), ("data/hudoff.raw", "HUDOFF.RAW")):
        on = packed(raw, tmpdir)
        if on == raw or open(on, "rb").read(4) != b"FLZ1":
            sys.exit("%s did not pack: the floppy has no room for it plain" % raw)
        run("mcopy", "-i", out_path, on, "::" + name)
    holds.update({"WIZARD.WIZ": "data/wizard.wiz", "HELP.TXT": "data/help.txt", "GIBSON.RAW": "data/gibson.raw",
                  "HUDON.RAW": "data/hudon.raw", "HUDOFF.RAW": "data/hudoff.raw"})
    # Ozzy, who sees the machine off on bye and reboot (src/kernel/arrive.c).
    if os.path.getsize("data/ozzy.pix") != SAFFRAN_BYTES:
        sys.exit("data/ozzy.pix should be %d bytes" % SAFFRAN_BYTES)
    # His palette goes on in another order if that ends the file a cluster
    # earlier (ozzy_sorted: the same picture); otherwise as it is.
    ozzy = packed("data/ozzy.pix", tmpdir)
    sorted_path = os.path.join(tmpdir, "ozzy-sorted.pix")
    open(sorted_path, "wb").write(ozzy_sorted(open("data/ozzy.pix", "rb").read()))
    ozzy2 = packed(sorted_path, tmpdir)
    if (os.path.getsize(ozzy2) + 511) // 512 < (os.path.getsize(ozzy) + 511) // 512:
        ozzy = ozzy2
    run("mcopy", "-i", out_path, ozzy, "::OZZY.PIX")
    # The script room's engine (src/room/), for browzer's JavaScript: its
    # jumps stored as places, like the kernel's and the apps'.
    if os.path.exists(room):
        run("mcopy", "-i", out_path, packed(room, jumps=True), "::ROOM.BIN")
        holds["ROOM.BIN"] = room
    # The music player (src/player/), which plays on whatever app is open:
    # packed as it always was, its jumps left alone.
    if os.path.exists(player):
        pp = packed(player)
        run("mcopy", "-i", out_path, pp, "::PLAYER.BIN")
        holds["PLAYER.BIN"] = player
        pad(os.path.getsize(pp), 16384)

    # Apps, each its own file: SCRIBE.APP for `scribe`.  The kernel finds
    # them by name when they are asked for, so where they land is theirs.
    # A name over eight letters (INVENTORY.APP) goes on whole, as a long
    # name, and FAT12 gives it a short one beside it (INVENT~1.APP).
    for app in app_paths:
        name = os.path.splitext(os.path.basename(app))[0].upper() + ".APP"
        put(packed(app, jumps=True), "::" + name)
        holds[name] = app

    # The inventory: the one folder that is the user's.  Everything they
    # make lives in it, as ordinary files any computer can read, and the
    # system's own files above it are never disturbed.  Empty to begin
    # with.  (Its name is nine letters, so the floppy also carries the
    # short name INVENT~1, which is the one FLOPOS looks for.)
    run("mmd", "-i", out_path, "::INVENTORY")
    # The kernel's function names (tools/build/mksym.py), for the HUD: late,
    # since every kernel changes them.
    put(packed(os.path.join(os.path.dirname(kern_path), "kernel.sym"), tmpdir), "::KERNEL.SYM")
    holds["KERNEL.SYM"] = os.path.join(os.path.dirname(kern_path), "kernel.sym")

    # browzer's bookmarks: plain text, one a line, made at full size for
    # the kernel only ever writes it in place.  It starts with sites that
    # put people first and work without scripts (Max's picks, 2026-12-09).
    bpath = os.path.join(tmpdir, "BOOKMARK.TXT")
    marks = b"".join(b"%s %s\r\n" % (u.encode(), t.encode()) for u, t in DEFAULT_MARKS)
    open(bpath, "wb").write(marks + b"\x1A" + b"\x00" * (BOOKMARK_BYTES - 1 - len(marks)))
    put(bpath, "::BOOKMARK.TXT")

    # The sites browzer may run scripts on: none until one is allowed (j),
    # a name a line, padded with spaces; written in place like the rest.
    spath = os.path.join(tmpdir, "SITES.TXT")
    open(spath, "wb").write(b" " * 2048)
    put(spath, "::SITES.TXT")

    # owl's places in books: where each was left and its bookmark, a book
    # a line, written in place by owl (src/apps/owl/place.c).
    opath = os.path.join(tmpdir, "OWL.TXT")
    open(opath, "wb").write(b"\0" * OWL_BYTES)
    put(opath, "::OWL.TXT")
    for name in pads:
        run("mdel", "-i", out_path, "::" + name)

    img = bytearray(open(out_path, "rb").read())

    # ---- read back the geometry mformat chose --------------------------
    bps        = struct.unpack_from("<H", img, 11)[0]
    spc        = img[13]
    reserved   = struct.unpack_from("<H", img, 14)[0]
    num_fats   = img[16]
    root_ents  = struct.unpack_from("<H", img, 17)[0]
    sec_per_fat = struct.unpack_from("<H", img, 22)[0]

    if bps != SECTOR:
        sys.exit("unexpected sector size %d" % bps)

    fat_start  = reserved
    root_start = fat_start + num_fats * sec_per_fat
    root_sectors = (root_ents * 32 + SECTOR - 1) // SECTOR
    data_start = root_start + root_sectors

    def fat_entry(n):
        off = fat_start * SECTOR + (n * 3) // 2
        v = struct.unpack_from("<H", img, off)[0]
        return (v >> 4) if (n & 1) else (v & 0x0FFF)

    def locate(fatname, expect_size=None):
        """Starting sector and length of a file, insisting it is in one
        piece -- nothing here can follow a fragmented chain."""
        entry = None
        for i in range(root_ents):
            off = root_start * SECTOR + i * 32
            name = bytes(img[off:off + 11])
            if name[0] == 0x00:
                break
            if name[0] == 0xE5:
                continue
            if img[off + 11] & 0x08 and not (img[off + 11] & 0x10):
                continue                          # volume label
            if name == fatname:
                entry = off
                break
        if entry is None:
            sys.exit("%s is not in the root directory" % fatname.decode())

        first = struct.unpack_from("<H", img, entry + 26)[0]
        size  = struct.unpack_from("<I", img, entry + 28)[0]
        if expect_size is not None and size != expect_size:
            sys.exit("%s is %d bytes, expected %d"
                     % (fatname.decode(), size, expect_size))

        chain, c, guard = [], first, 0
        while 2 <= c < 0xFF0:
            chain.append(c)
            c = fat_entry(c)
            guard += 1
            if guard > TOTAL_SECTORS:
                sys.exit("FAT chain for %s does not terminate" % fatname.decode())

        want = (size + spc * SECTOR - 1) // (spc * SECTOR)
        if len(chain) != want:
            sys.exit("%s occupies %d clusters, expected %d"
                     % (fatname.decode(), len(chain), want))
        for a, b in zip(chain, chain[1:]):
            if b != a + 1:
                sys.exit("%s is fragmented (cluster %d -> %d); nothing here "
                         "can read it that way" % (fatname.decode(), a, b))

        return data_start + (chain[0] - 2) * spc, (size + SECTOR - 1) // SECTOR

    saf_lba,  saf_sectors  = locate(b"SAFFRAN PIX", SAFFRAN_BYTES)
    kern_lba, kern_sectors = locate(b"KERNEL  BIN", len(kern))
    jrn_lba,  jrn_sectors  = locate(b"JOURNAL TXT", JOURNAL_BYTES)
    st_lba,   st_sectors   = locate(b"STATE   BIN", STATE_BYTES)

    if kern_lba + kern_sectors > TOTAL_SECTORS:
        sys.exit("kernel runs off the end of the disk")

    # The boot sector reads the kernel into 1000:0000, and the picture into
    # 8000:0000 before that; the kernel must stay below both.
    if 0x10000 + kern_sectors * SECTOR > 0x80000:
        sys.exit("kernel is too big to load below the picture and the stack")

    # ---- splice mformat's BPB into our boot code and patch it ---------
    boot[3:62] = img[3:62]                        # keep the real BPB
    off_lba = find_word(boot, MAGIC_LBA, 62, 510)
    off_cnt = find_word(boot, MAGIC_CNT, 62, 510)
    off_klba = find_word(boot, MAGIC_KLBA, 62, 510)
    off_kcnt = find_word(boot, MAGIC_KCNT, 62, 510)
    struct.pack_into("<H", boot, off_lba, saf_lba)
    struct.pack_into("<H", boot, off_cnt, saf_sectors)
    struct.pack_into("<H", boot, off_klba, kern_lba)
    struct.pack_into("<H", boot, off_kcnt, kern_sectors)
    boot[510:512] = b"\x55\xAA"

    img[0:SECTOR] = boot
    with open(out_path, "wb") as f:
        f.write(img)

    # ---- the finished image, read back ---------------------------------
    # Every file is taken off the image again and unpacked as the kernel
    # will (unflz: here, and by the kernel's own unpacker), and must be
    # byte for byte what the build made: the kernel, the script room, the
    # player, every app, the data.  On any difference there is no image.
    def off(name):
        path = os.path.join(tmpdir, "back.tmp")
        if os.path.exists(path):
            os.remove(path)
        run("mcopy", "-i", out_path, "::" + name, path)
        return open(path, "rb").read()
    def refuse(name):
        sys.exit("%s on the image is not what the build made: no image is made" % name)
    def read_back():
        k = off("KERNEL.BIN")
        front, rest = kernel_parts(k)
        built_front, built_rest = kernel_parts(built_kernel)
        if front != built_front or unflz(rest, "KERNEL.BIN") != built_rest:
            refuse("KERNEL.BIN")
        if off("SAFFRAN.PIX") != open(SAFFRAN, "rb").read():
            refuse("SAFFRAN.PIX")
        # Ozzy: every pixel the colour it has in data/ozzy.pix, the text's
        # colours where they were, whatever order the palette went on in.
        o, want = off("OZZY.PIX"), open("data/ozzy.pix", "rb").read()
        o = unflz(o, "OZZY.PIX") if o[:4] == b"FLZ1" else o
        if len(o) != len(want) or shown(o) != shown(want):
            refuse("OZZY.PIX")
        turned = int(rest[:4] == b"FLZ2")
        for name, src in sorted(holds.items()):
            blob, want = off(name), open(src, "rb").read()
            is_program = name.endswith(".APP") or name == "ROOM.BIN"
            if blob[:4] == b"FLZ2" and not is_program:
                refuse(name)                     # jumps are rewritten in the kernel, the room and the apps, nowhere else
            turned += blob[:4] == b"FLZ2"
            if (unflz(blob, name) if blob[:4] in (b"FLZ1", b"FLZ2") else blob) != want:
                refuse(name)
        print("   read back   %d files unpack to what was built (%d with their jumps turned back), the kernel's unpacker agreeing"
              % (len(holds) + 3, turned))
    try:
        read_back()
    except BaseException:                        # whatever stopped the check: the image does not stay
        if os.path.exists(out_path):
            os.remove(out_path)
        raise

    used = (kern_sectors + jrn_sectors + st_sectors) * SECTOR
    # How much of the disk actually matters.  Everything past the last
    # allocated sector is empty filesystem: the FAT and the directory say
    # those clusters are free, so whatever is already on the diskette
    # there is unreferenced and harmless.  Writing it anyway costs about
    # forty-five seconds of a drive that manages 28 kilobytes a second,
    # twice, because it is verified afterwards as well.
    #
    # Rounded up to a whole track, because that is the unit a floppy
    # actually reads and writes.
    # Taken from the allocation table rather than from the three files we
    # happen to know about, because the image also carries the apps and
    # anything else added later would be missed the same way.
    last = 1
    for n in range(2, (TOTAL_SECTORS - data_start) // spc + 2):
        if fat_entry(n):
            last = n
    used = data_start + (last - 1) * spc
    track = 18 * SECTOR
    used_bytes = ((used * SECTOR + track - 1) // track) * track
    with open(out_path + ".used", "w") as f:
        f.write("%d\n" % used_bytes)

    print("   %s" % out_path)
    print("   saffran     %6d bytes  (%d sectors) at LBA %d"
          % (SAFFRAN_BYTES, saf_sectors, saf_lba))
    print("   kernel      %6d bytes  (%d sectors) at LBA %d"
          % (len(kern), kern_sectors, kern_lba))
    print("   journal     %6d bytes  (%d sectors) at LBA %d"
          % (JOURNAL_BYTES, jrn_sectors, jrn_lba))
    print("   state       %6d bytes  (%d sectors) at LBA %d"
          % (STATE_BYTES, st_sectors, st_lba))
    print("   boot sector patched: picture @%d/%d, kernel @%d/%d"
          % (off_lba, off_cnt, off_klba, off_kcnt))
    print("   in use      %6d bytes  (%d%% of the disk)"
          % (used_bytes, 100 * used_bytes // (TOTAL_SECTORS * SECTOR)))
    # Free is every cluster the table calls free, the holes the kernel's
    # growing room left among the files too; past the last file, what the
    # .used figure leaves out.
    clusters = (TOTAL_SECTORS - data_start) // spc
    free = sum(1 for n in range(2, clusters + 2) if not fat_entry(n)) * spc * SECTOR
    print("   FAT12 free  %6d bytes  (%d past the last file)" %
          (free, (TOTAL_SECTORS - used) * SECTOR))


if __name__ == "__main__":
    def none_left():
        """A build that stopped leaves no image behind, half made or unchecked."""
        if len(sys.argv) > 3 and os.path.exists(sys.argv[3]):
            os.remove(sys.argv[3])
    try:
        main()
    except SystemExit as e:
        # The fillers only keep later files where they were for push.py;
        # on a nearly full floppy they would not fit while the rest goes on.
        if "Disk full" not in str(e):
            none_left()
            raise
        print("   the floppy is too full to leave growing room: built without it")
        try:
            main(pads_on=False)
        except BaseException:
            none_left()
            raise
    except BaseException:
        none_left()
        raise
