#!/usr/bin/env python3
"""mkhangul.py [--preview PNG TEXT] -- Hangul for FLOPOS, drawn here.

Every Hangul syllable (U+AC00..U+D7A3) and every lone letter (U+3131..
U+3163) is drawn at seven by eleven pixels, the 800x600 screen's cell less a
pixel of air each way, by putting together pieces: the first consonant, the
vowel, the last consonant.  Where each piece goes depends on the vowel's
shape and on whether there is a last consonant -- six arrangements:

  V0  vowel to the right, nothing under    V1  to the right, a consonant under
  H0  vowel underneath, nothing under      H1  underneath, a consonant under
  C0  both ways (wa, wi), nothing under    C1  both ways, a consonant under

The consonants are drawn by hand below, five tall and four wide, and again
four tall where room is short; the doubled last ones (lk, nj ...) put two
three-wide ones side by side.  Vowels are strokes and are drawn by rule.

Writes src/kernel/gen/hangul.c: for each piece in each place, eleven rows of
bits (bit 0 the left pixel).  The kernel ORs three of them together.
"""
import sys

# The order Unicode counts them in.
INITIALS = "ㄱㄲㄴㄷㄸㄹㅁㅂㅃㅅㅆㅇㅈㅉㅊㅋㅌㅍㅎ"
MEDIALS = "ㅏㅐㅑㅒㅓㅔㅕㅖㅗㅘㅙㅚㅛㅜㅝㅞㅟㅠㅡㅢㅣ"
FINALS = " ㄱㄲㄳㄴㄵㄶㄷㄹㄺㄻㄼㄽㄾㄿㅀㅁㅂㅄㅅㅆㅇㅈㅊㅋㅌㅍㅎ"
CLUSTER = {"ㄳ": "ㄱㅅ", "ㄵ": "ㄴㅈ", "ㄶ": "ㄴㅎ", "ㄺ": "ㄹㄱ", "ㄻ": "ㄹㅁ", "ㄼ": "ㄹㅂ",
           "ㄽ": "ㄹㅅ", "ㄾ": "ㄹㅌ", "ㄿ": "ㄹㅍ", "ㅀ": "ㄹㅎ", "ㅄ": "ㅂㅅ"}

# Five tall, four wide.
BIG = {
    "ㄱ": ["####", "...#", "...#", "...#", "...#"],
    "ㄲ": ["####", ".#.#", ".#.#", ".#.#", ".#.#"],
    "ㄴ": ["#...", "#...", "#...", "#...", "####"],
    "ㄷ": ["####", "#...", "#...", "#...", "####"],
    "ㄸ": ["####", "#.#.", "#.#.", "#.#.", "####"],
    "ㄹ": ["####", "...#", "####", "#...", "####"],
    "ㅁ": ["####", "#..#", "#..#", "#..#", "####"],
    "ㅂ": ["#..#", "#..#", "####", "#..#", "####"],
    "ㅃ": ["####", "#..#", "####", "#..#", "####"],
    "ㅅ": ["..#.", "..#.", ".#.#", "#..#", "#..#"],
    "ㅆ": [".#.#", ".#.#", ".#.#", "#.##", "#.##"],
    "ㅇ": [".##.", "#..#", "#..#", "#..#", ".##."],
    "ㅈ": ["####", "..#.", ".#.#", "#..#", "#..#"],
    "ㅉ": ["####", ".#.#", ".#.#", "#.##", "#.##"],
    "ㅊ": ["..#.", "####", "..#.", ".#.#", "#..#"],
    "ㅋ": ["####", "...#", "####", "...#", "...#"],
    "ㅌ": ["####", "#...", "####", "#...", "####"],
    "ㅍ": ["####", ".#.#", ".#.#", ".#.#", "####"],
    "ㅎ": [".##.", "####", ".##.", "#..#", ".##."],
}

# Four tall: most lose a middle row; these are drawn again.
SHORT = {
    "ㄹ": ["####", "..##", "##..", "####"],
    "ㅂ": ["#..#", "####", "#..#", "####"],
    "ㅃ": ["####", "####", "#..#", "####"],
    "ㅅ": ["..#.", ".#.#", "#..#", "#..#"],
    "ㅆ": [".#.#", ".#.#", "#.##", "#.##"],
    "ㅇ": [".##.", "#..#", "#..#", ".##."],
    "ㅈ": ["####", "..#.", ".#.#", "#..#"],
    "ㅉ": ["####", ".#.#", "#.##", "#.##"],
    "ㅊ": ["####", "..#.", ".#.#", "#..#"],
    "ㅋ": ["####", "...#", "####", "...#"],
    "ㅌ": ["####", "####", "#...", "####"],
    "ㅍ": ["####", ".#.#", ".#.#", "####"],
    "ㅎ": [".##.", "####", "#..#", ".##."],
}

# Three wide, four tall: halves of the doubled last consonants.
HALF = {
    "ㄱ": ["###", "..#", "..#", "..#"],
    "ㄴ": ["#..", "#..", "#..", "###"],
    "ㄹ": ["###", ".##", "##.", "###"],
    "ㅁ": ["###", "#.#", "#.#", "###"],
    "ㅂ": ["#.#", "###", "#.#", "###"],
    "ㅅ": [".#.", ".#.", "#.#", "#.#"],
    "ㅈ": ["###", ".#.", "#.#", "#.#"],
    "ㅌ": ["###", "###", "#..", "###"],
    "ㅍ": ["###", ".#.", ".#.", "###"],
    "ㅎ": [".#.", "###", "#.#", ".#."],
}

W, H = 7, 11


def short(c):
    if c in SHORT:
        return SHORT[c]
    g = BIG[c]
    for drop in (2, 3, 1):                       # a middle row that repeats its neighbour
        if g[drop] == g[drop - 1] or g[drop] == g[drop + 1 if drop + 1 < 5 else drop]:
            return g[:drop] + g[drop + 1:]
    return g[:2] + g[3:]


def blank():
    return [[0] * W for _ in range(H)]


def put(dst, art, x, y):
    for r, row in enumerate(art):
        for c, ch in enumerate(row):
            if ch == "#" and 0 <= y + r < H and 0 <= x + c < W:
                dst[y + r][x + c] = 1


def hline(dst, x0, x1, y):
    for x in range(x0, x1 + 1):
        dst[y][x] = 1


def vline(dst, x, y0, y1):
    for y in range(y0, y1 + 1):
        dst[y][x] = 1


# Vowels: which kind, and their strokes.
VRIGHT = set("ㅏㅐㅑㅒㅓㅔㅕㅖㅣ")
VUNDER = set("ㅗㅛㅜㅠㅡ")
COMPOUND = {"ㅘ": "ㅗㅏ", "ㅙ": "ㅗㅐ", "ㅚ": "ㅗㅣ", "ㅝ": "ㅜㅓ", "ㅞ": "ㅜㅔ", "ㅟ": "ㅜㅣ", "ㅢ": "ㅡㅣ"}


def kind(v):
    return "V" if v in VRIGHT else "H" if v in VUNDER else "C"


def right_vowel(dst, v, y0, y1):
    """A vowel to the right, in columns 4..6, from row y0 to y1."""
    mid = (y0 + y1) // 2
    one, two = (mid,), (mid - 1, mid + 1) if y1 - y0 >= 6 else (mid - 1, mid + 1)
    if v == "ㅣ":
        vline(dst, 5, y0, y1)
    elif v in "ㅏㅑ":
        vline(dst, 4, y0, y1)
        for y in (one if v == "ㅏ" else two):
            hline(dst, 5, 6, y)
    elif v in "ㅓㅕ":
        vline(dst, 6, y0, y1)
        for y in (one if v == "ㅓ" else two):
            hline(dst, 4, 5, y)
    elif v in "ㅐㅒ":
        vline(dst, 4, y0, y1); vline(dst, 6, y0, y1)
        for y in (one if v == "ㅐ" else two):
            dst[y][5] = 1
    elif v in "ㅔㅖ":
        vline(dst, 5, y0, y1); vline(dst, 6, y0, y1)
        for y in (one if v == "ㅔ" else two):
            dst[y][4] = 1


def under_vowel(dst, v, x0, x1, y, rows):
    """A vowel underneath, across columns x0..x1, its bar on row y; rows is
    how many rows it may have (2 or 3), the bar's own included."""
    mid = (x0 + x1) // 2
    if v == "ㅡ":
        hline(dst, x0, x1, y)
    elif v in "ㅗㅛ":                            # stem(s) up from the bar
        hline(dst, x0, x1, y)
        for x in ((mid,) if v == "ㅗ" else (mid - 1, mid + 1)):
            dst[y - 1][x] = 1
    elif v in "ㅜㅠ":                            # stem(s) down from the bar
        hline(dst, x0, x1, y)
        for x in ((mid,) if v == "ㅜ" else (mid - 1, mid + 1)):
            for k in range(1, rows):
                dst[y + k][x] = 1


def initial_piece(c, layout):
    g = blank()
    if layout == "V0":
        put(g, BIG[c], 0, 3)
    elif layout == "V1":
        put(g, BIG[c], 0, 0)
    elif layout == "H0":
        put(g, BIG[c], 1, 1)
    elif layout == "H1":
        put(g, short(c), 1, 0)
    elif layout == "C0":
        put(g, BIG[c], 0, 0)
    else:                                         # C1
        put(g, short(c), 0, 0)
    return g


def medial_piece(v, last):
    g = blank()
    k = kind(v)
    if k == "V":
        right_vowel(g, v, 0, 5 if last else 10)
    elif k == "H":
        if last:
            under_vowel(g, v, 0, 6, 5 if v in "ㅗㅛㅡ" else 4, 2)
        else:
            under_vowel(g, v, 0, 6, 8 if v in "ㅗㅛㅡ" else 7, 3)
    else:
        a, b = COMPOUND[v]
        if last:
            right_vowel(g, b, 0, 5)
            under_vowel(g, a, 0, 3, 5 if a in "ㅗㅡ" else 4, 2)
        else:
            right_vowel(g, b, 0, 10)
            under_vowel(g, a, 0, 3, 7 if a in "ㅗㅡ" else 6, 3)
    return g


def final_piece(t):
    g = blank()
    if t == " ":
        return g
    if t in CLUSTER:
        a, b = CLUSTER[t]
        put(g, HALF[a], 0, 7)
        put(g, HALF[b], 4, 7)
    else:
        put(g, short(t), 1, 7)
    return g


LAYOUTS = ["V0", "V1", "H0", "H1", "C0", "C1"]


def layout_of(v, last):
    return {"V": "V", "H": "H", "C": "C"}[kind(v)] + ("1" if last else "0")


def syllable(code):
    s = code - 0xAC00
    l, v, t = s // (21 * 28), (s // 28) % 21, s % 28
    last = t != 0
    out = blank()
    for p in (initial_piece(INITIALS[l], layout_of(MEDIALS[v], last)), medial_piece(MEDIALS[v], last), final_piece(FINALS[t])):
        for y in range(H):
            for x in range(W):
                out[y][x] |= p[y][x]
    return out


def lone(ch):
    g = blank()
    if ch in BIG:
        put(g, BIG[ch], 1, 3)
    elif ch in CLUSTER:
        a, b = CLUSTER[ch]
        put(g, HALF[a], 0, 4); put(g, HALF[b], 4, 4)
    elif kind(ch) == "V":
        right_vowel(g, ch, 1, 9)
        for y in range(H):                        # centred: shifted left two
            g[y] = g[y][2:] + [0, 0]
    elif kind(ch) == "H":
        under_vowel(g, ch, 0, 6, 6 if ch in "ㅗㅛㅡ" else 5, 3)
    else:
        a, b = COMPOUND[ch]
        right_vowel(g, b, 1, 9)
        under_vowel(g, a, 0, 3, 6 if a in "ㅗㅡ" else 5, 3)
    return g


def rows(g):
    return [sum(1 << x for x in range(W) if g[y][x]) for y in range(H)]


def write_c():
    out = ["""/* ===========================================================================
 * hangul.c -- Korean letters.  GENERATED by tools/build/mkhangul.py, where
 * the pieces are drawn and the way they go together is described.  Do not
 * hand edit.
 *
 * Eleven rows a piece, bit 0 the left pixel, seven wide.  A syllable is
 * its first consonant (in the arrangement its vowel and last consonant
 * call for), its vowel (with or without a last consonant) and its last
 * consonant, ORed together; g_hangul_lone has the letters on their own,
 * U+3131 to U+3163.
 * ===========================================================================
 */
#include "flopos.h"
"""]
    lay = {"V": 0, "H": 2, "C": 4}
    out.append("/* Which arrangement each vowel takes: add 1 for a last consonant. */")
    out.append("const u8 g_hangul_lay[21] = { %s };" % ", ".join(str(lay[kind(v)]) for v in MEDIALS))
    out.append("const u16 g_hangul_ini[19][6][11] = {")
    for c in INITIALS:
        out.append("    { " + ", ".join("{ " + ", ".join("0x%02X" % r for r in rows(initial_piece(c, l))) + " }" for l in LAYOUTS) + " },  /* %s */" % c)
    out.append("};")
    out.append("const u16 g_hangul_med[21][2][11] = {")
    for v in MEDIALS:
        out.append("    { " + ", ".join("{ " + ", ".join("0x%02X" % r for r in rows(medial_piece(v, last))) + " }" for last in (False, True)) + " },  /* %s */" % v)
    out.append("};")
    out.append("const u16 g_hangul_fin[28][11] = {")
    for t in FINALS:
        out.append("    { " + ", ".join("0x%02X" % r for r in rows(final_piece(t))) + " },  /* %s */" % (t if t != " " else "none"))
    out.append("};")
    out.append("const u16 g_hangul_lone[51][11] = {")
    for code in range(0x3131, 0x3164):
        out.append("    { " + ", ".join("0x%02X" % r for r in rows(lone(chr(code)))) + " },  /* %s */" % chr(code))
    out.append("};")
    open("src/kernel/gen/hangul.c", "w").write("\n".join(out) + "\n")


def preview(path, text):
    from PIL import Image
    cw, ch, s = 8, 12, 4
    lines = text.split("|")
    im = Image.new("RGB", (max(len(l) for l in lines) * cw * s, len(lines) * ch * s), (10, 10, 20))
    for ln, line in enumerate(lines):
        for i, c in enumerate(line):
            o = ord(c)
            if 0xAC00 <= o <= 0xD7A3:
                g = syllable(o)
            elif 0x3131 <= o <= 0x3163:
                g = lone(c)
            else:
                continue
            for y in range(H):
                for x in range(W):
                    if g[y][x]:
                        for dy in range(s):
                            for dx in range(s):
                                im.putpixel(((i * cw + x) * s + dx, (ln * ch + y) * s + dy), (230, 230, 230))
    im.save(path)


if __name__ == "__main__":
    if len(sys.argv) >= 4 and sys.argv[1] == "--preview":
        preview(sys.argv[2], sys.argv[3])
    else:
        write_c()
        print("   hangul.c written")
