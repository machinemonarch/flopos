#!/usr/bin/env python3
"""The floppy drawn as a map: which file lies where, one square a sector.

    tools/docs/floppymap.py [IMAGE] [OUT.png]

Reads the image itself (dist/flopos.img), its folder and its allocation
table, and writes docs/images/floppy-map.png.  Nothing about the files is
written here: each gets a colour of its own, far from its neighbours', in
the order they lie on the disk, so a new file shows up by itself.
Needs Pillow and the font DejaVu Sans Mono.
"""
import colorsys, os, struct, sys

from PIL import Image, ImageDraw, ImageFont

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

TABLES, FREE, BACK = "#5b6675", "#20262e", "#12161b"
ACROSS, W, H, EDGE = 72, 12, 17, 14      # squares a row, a square's size, the margin
BIG = 2                                  # drawn at twice that, so it stays sharp when a page shrinks it


def files(img):
    """[(name, size, [sectors])] of the top folder, first the disk's own tables."""
    word = lambda o: struct.unpack_from("<H", img, o)[0]
    if word(11) != 512 or word(510) != 0xAA55:
        sys.exit("not a FLOPOS floppy image")
    per, first_fat, entries = img[13], word(14), word(17)
    top = first_fat + img[16] * word(22)
    data = top + entries * 32 // 512

    def after(n):
        v = word(first_fat * 512 + n * 3 // 2)
        return v >> 4 if n & 1 else v & 0xFFF

    out, long = [("boot sector, FAT and root folder", data * 512, list(range(data)))], ""
    for o in range(top * 512, data * 512, 32):
        e = img[o:o + 32]
        if e[0] == 0:
            break
        if e[0] == 0xE5:
            long = ""
        elif e[11] == 0x0F:              # a piece of a long name, the last piece first
            long = (e[1:11] + e[14:26] + e[28:32]).decode("utf-16-le").split("\0")[0] + long
        else:
            short = e[:8].decode("latin1").strip() + "." + e[8:11].decode("latin1").strip()
            name, long = (long or short.rstrip(".")).upper(), ""
            if e[11] & 8:                # the disk's label
                continue
            n, at = struct.unpack_from("<H", e, 26)[0], []
            while 2 <= n < 0xFF0:
                at += range(data + (n - 2) * per, data + (n - 1) * per)
                n = after(n)
            if e[11] & 16:
                name += " folder"
            elif name.endswith(".APP"):
                name = name[:-4].lower()
            out.append((name, len(at) * 512, at))
    return out, word(19)


def colour(i):
    """The i-th file's: the hue goes on by the golden angle, so no two are alike and neighbours never close."""
    light, strong = ((.60, .70), (.44, .62), (.74, .78))[i % 3]
    return "#%02x%02x%02x" % tuple(round(255 * v) for v in colorsys.hls_to_rgb(i * 137.508 / 360 % 1, light, strong))


def kb(n):
    return "%d KB" % int(n / 1024 + .5) if n >= 10240 else "%.1f KB" % (n / 1024)


def main():
    src = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, "dist", "flopos.img")
    out = sys.argv[2] if len(sys.argv) > 2 else os.path.join(ROOT, "docs", "images", "floppy-map.png")
    img = open(src, "rb").read()
    listed, total = files(img)
    listed.sort(key=lambda f: f[2][0] if f[2] else total)
    owner = [None] * total
    for i, (name, _, at) in enumerate(listed):
        for s in at:
            owner[s] = i

    rows = (total + ACROSS - 1) // ACROSS
    paint = [TABLES] + [colour(i) for i in range(len(listed) - 1)]
    s, boxes, words = 0, [], []
    while s < total:                     # each run of one file, cut where the row ends
        e = s
        while e < total and owner[e] == owner[s]:
            e += 1
        who = owner[s]
        pieces, a = [], s
        while a < e:
            b = min(e, (a // ACROSS + 1) * ACROSS)
            pieces.append((a, b))
            boxes.append((a, b, FREE if who is None else paint[who]))
            a = b
        if who is not None:              # its name, in the row with the most room (the middle one of several)
            name, size, _ = listed[who]
            most = max(b - a for a, b in pieces)
            wide = [p for p in pieces if p[1] - p[0] == most]
            a, b = wide[(len(wide) - 1) // 2]
            for text in (name + "  " + kb(size), name):
                if len(text) * 6.7 + 8 <= (b - a) * W:
                    words.append((a, b, text))
                    break
        s = e

    width = ACROSS * W + 2 * EDGE
    free = owner.count(None) * 512
    legend = [(p, n, size) for p, (n, size, _) in zip(paint, listed)] + [(FREE, "free", free)]
    down = (len(legend) + 2) // 3        # three columns, read downwards
    below = EDGE + rows * H + 24
    height = below + down * 18
    x = lambda n: EDGE + n % ACROSS * W
    y = lambda n: EDGE + n // ACROSS * H
    pic = Image.new("RGB", (width * BIG, height * BIG), BACK)
    pen = ImageDraw.Draw(pic, "RGBA")    # RGBA: colours with an alpha are laid over what is there
    font = ImageFont.truetype("DejaVuSansMono.ttf", 11 * BIG)

    def box(left, top, wide, high, **how):
        pen.rectangle([round(left * BIG), round(top * BIG), round((left + wide) * BIG) - 1, round((top + high) * BIG) - 1], **how)

    for a, b, fill in boxes:
        box(x(a), y(a), (b - a) * W, H - 1, fill=fill)
    for c in range(1, ACROSS):           # the lines between squares, faint
        box(EDGE + c * W - .5, EDGE, .5, rows * H, fill=BACK + "60")
    for n in range(1, total):            # and a dark one where a file ends
        if owner[n] != owner[n - 1] and n % ACROSS:
            box(x(n) - 1, y(n), 2, H, fill=BACK)
    for a, b, text in words:
        mid, wide = x(a) + (b - a) * W / 2, len(text) * 6.7 + 8
        box(mid - wide / 2, y(a) + 1, wide, H - 3, fill=BACK + "b8")
        pen.text((mid * BIG, (y(a) + 12) * BIG), text, font=font, fill="#ffffff", anchor="ms")
    for i, (fill, name, size) in enumerate(legend):
        lx, ly = EDGE + i // down * (width // 3), below + i % down * 18
        box(lx, ly - 10, 12, 12, fill=fill, outline=TABLES)
        pen.text(((lx + 20) * BIG, ly * BIG), "%s, %s" % (name, kb(size)), font=font, fill="#e6e6e6", anchor="ls")
    pic.quantize(128, dither=Image.Dither.NONE).save(out, optimize=True)
    print("%s: %d files, %s free" % (os.path.relpath(out, ROOT), len(listed) - 1, kb(free)))


if __name__ == "__main__":
    main()
