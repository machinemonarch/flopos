#!/usr/bin/env python3
"""mkpdftab.py -- the PDF library's tables (src/apps/lib/pdf/gen/pdftab.h).

    tools/build/mkpdftab.py > src/apps/lib/pdf/gen/pdftab.h

The hash constants are worked out here from their definitions (FIPS 180-4:
the fractional parts of the first primes' square and cube roots; RFC 1321:
the sines), rather than typed in.  The encodings are those of ISO 32000-1
Annex D; the glyph names are the common ones of Adobe's glyph list, with
the Unicode each stands for; the widths are the two most used standard
fonts' advance widths (in 1/1000 em, quartered to fit a byte).
"""
import math

def primes(n):
    out, k = [], 2
    while len(out) < n:
        if all(k % q for q in out if q * q <= k): out.append(k)
        k += 1
    return out

def iroot(x, k):
    """floor(x ** (1/k)) for a whole x."""
    r = int(round(x ** (1.0 / k))) if x < 1 << 900 else 1 << (x.bit_length() // k + 1)
    while True:
        nr = ((k - 1) * r + x // r ** (k - 1)) // k
        if abs(nr - r) <= 1:
            for c in (nr + 1, nr, nr - 1, r + 1, r, r - 1):
                if c ** k <= x < (c + 1) ** k: return c
        r = nr

def frac_root(p, k, bits):
    return iroot(p << (k * bits), k) & ((1 << bits) - 1)

P = primes(80)
md5k = [int(abs(math.sin(i + 1)) * 2 ** 32) & 0xFFFFFFFF for i in range(64)]
sha256k = [frac_root(p, 3, 32) for p in P[:64]]
sha256h = [frac_root(p, 2, 32) for p in P[:8]]
sha512k = [frac_root(p, 3, 64) for p in P[:80]]
sha512h = [frac_root(p, 2, 64) for p in P[:8]]
sha384h = [frac_root(p, 2, 64) for p in P[8:16]]

# ---- glyph names --------------------------------------------------------------
G = {}
ascii_names = ("space exclam quotedbl numbersign dollar percent ampersand quotesingle parenleft parenright "
               "asterisk plus comma hyphen period slash zero one two three four five six seven eight nine "
               "colon semicolon less equal greater question at").split()
for i, n in enumerate(ascii_names): G[n] = 0x20 + i
for i in range(26): G[chr(65 + i)] = 65 + i; G[chr(97 + i)] = 97 + i
for c, n in zip(range(0x5B, 0x61), "bracketleft backslash bracketright asciicircum underscore grave".split()): G[n] = c
for c, n in zip(range(0x7B, 0x7F), "braceleft bar braceright asciitilde".split()): G[n] = c
latin1 = ("nbspace exclamdown cent sterling currency yen brokenbar section dieresis copyright ordfeminine "
          "guillemotleft logicalnot sfthyphen registered macron degree plusminus twosuperior threesuperior acute "
          "mu paragraph periodcentered cedilla onesuperior ordmasculine guillemotright onequarter onehalf "
          "threequarters questiondown Agrave Aacute Acircumflex Atilde Adieresis Aring AE Ccedilla Egrave Eacute "
          "Ecircumflex Edieresis Igrave Iacute Icircumflex Idieresis Eth Ntilde Ograve Oacute Ocircumflex Otilde "
          "Odieresis multiply Oslash Ugrave Uacute Ucircumflex Udieresis Yacute Thorn germandbls agrave aacute "
          "acircumflex atilde adieresis aring ae ccedilla egrave eacute ecircumflex edieresis igrave iacute "
          "icircumflex idieresis eth ntilde ograve oacute ocircumflex otilde odieresis divide oslash ugrave uacute "
          "ucircumflex udieresis yacute thorn ydieresis").split()
for i, n in enumerate(latin1): G[n] = 0xA0 + i
extA = ("Amacron amacron Abreve abreve Aogonek aogonek Cacute cacute Ccircumflex ccircumflex Cdotaccent cdotaccent "
        "Ccaron ccaron Dcaron dcaron Dcroat dcroat Emacron emacron Ebreve ebreve Edotaccent edotaccent Eogonek eogonek "
        "Ecaron ecaron Gcircumflex gcircumflex Gbreve gbreve Gdotaccent gdotaccent Gcommaaccent gcommaaccent "
        "Hcircumflex hcircumflex Hbar hbar Itilde itilde Imacron imacron Ibreve ibreve Iogonek iogonek Idotaccent "
        "dotlessi IJ ij Jcircumflex jcircumflex Kcommaaccent kcommaaccent kgreenlandic Lacute lacute Lcommaaccent "
        "lcommaaccent Lcaron lcaron Ldot ldot Lslash lslash Nacute nacute Ncommaaccent ncommaaccent Ncaron ncaron "
        "napostrophe Eng eng Omacron omacron Obreve obreve Ohungarumlaut ohungarumlaut OE oe Racute racute "
        "Rcommaaccent rcommaaccent Rcaron rcaron Sacute sacute Scircumflex scircumflex Scedilla scedilla Scaron "
        "scaron Tcommaaccent tcommaaccent Tcaron tcaron Tbar tbar Utilde utilde Umacron umacron Ubreve ubreve "
        "Uring uring Uhungarumlaut uhungarumlaut Uogonek uogonek Wcircumflex wcircumflex Ycircumflex ycircumflex "
        "Ydieresis Zacute zacute Zdotaccent zdotaccent Zcaron zcaron longs").split()
assert len(extA) == 128
for i, n in enumerate(extA): G[n] = 0x100 + i
greek_u = "Alpha Beta Gamma Delta Epsilon Zeta Eta Theta Iota Kappa Lambda Mu Nu Xi Omicron Pi Rho - Sigma Tau Upsilon Phi Chi Psi Omega".split()
greek_l = "alpha beta gamma delta epsilon zeta eta theta iota kappa lambda mu1 nu xi omicron pi rho sigma1 sigma tau upsilon phi chi psi omega".split()
for i, n in enumerate(greek_u):
    if n != "-": G[n] = 0x391 + i
for i, n in enumerate(greek_l): G[n] = 0x3B1 + i
G.update({
    "quoteleft": 0x2018, "quoteright": 0x2019, "quotedblleft": 0x201C, "quotedblright": 0x201D,
    "quotesinglbase": 0x201A, "quotedblbase": 0x201E, "guilsinglleft": 0x2039, "guilsinglright": 0x203A,
    "endash": 0x2013, "emdash": 0x2014, "bullet": 0x2022, "ellipsis": 0x2026, "dagger": 0x2020,
    "daggerdbl": 0x2021, "perthousand": 0x2030, "trademark": 0x2122, "Euro": 0x20AC, "florin": 0x192,
    "fraction": 0x2044, "ff": 0xFB00, "fi": 0xFB01, "fl": 0xFB02, "ffi": 0xFB03, "ffl": 0xFB04,
    "circumflex": 0x2C6, "tilde": 0x2DC, "caron": 0x2C7, "breve": 0x2D8, "dotaccent": 0x2D9, "ring": 0x2DA,
    "ogonek": 0x2DB, "hungarumlaut": 0x2DD, "minus": 0x2212, "middot": 0xB7, "lozenge": 0x25CA,
    "notequal": 0x2260, "infinity": 0x221E, "lessequal": 0x2264, "greaterequal": 0x2265, "partialdiff": 0x2202,
    "summation": 0x2211, "product": 0x220F, "integral": 0x222B, "radical": 0x221A, "approxequal": 0x2248,
    "apple": 0xF8FF, "Scommaaccent": 0x218, "scommaaccent": 0x219, "dotlessj": 0x237, "visiblespace": 0x2423,
    "arrowright": 0x2192, "arrowleft": 0x2190, "arrowup": 0x2191, "arrowdown": 0x2193, "arrowboth": 0x2194,
    "arrowdblright": 0x21D2, "element": 0x2208, "universal": 0x2200, "existential": 0x2203, "emptyset": 0x2205,
    "logicaland": 0x2227, "logicalor": 0x2228, "union": 0x222A, "intersection": 0x2229, "propersubset": 0x2282,
    "propersuperset": 0x2283, "reflexsubset": 0x2286, "similar": 0x223C, "congruent": 0x2245,
    "equivalence": 0x2261, "proportional": 0x221D, "angle": 0x2220, "nabla": 0x2207, "therefore": 0x2234,
    "perpendicular": 0x22A5, "minute": 0x2032, "second": 0x2033, "openbullet": 0x25E6, "circle": 0x25CB,
    "filledbox": 0x25A0, "hyphen": 0x2D, "sfthyphen": 0xAD, "quotesingle": 0x27, "grave": 0x60,
    "dotlessi": 0x131, "Delta": 0x394, "Omega": 0x3A9, "mu": 0xB5, "pi": 0x3C0, "space": 0x20,
    "periodcentered": 0xB7, "nbspace": 0xA0, "onesuperior": 0xB9,
})

def uni(n): return 0 if n is None else G[n]

std_hi = {0o241: "exclamdown", 0o242: "cent", 0o243: "sterling", 0o244: "fraction", 0o245: "yen", 0o246: "florin",
          0o247: "section", 0o250: "currency", 0o251: "quotesingle", 0o252: "quotedblleft", 0o253: "guillemotleft",
          0o254: "guilsinglleft", 0o255: "guilsinglright", 0o256: "fi", 0o257: "fl", 0o261: "endash", 0o262: "dagger",
          0o263: "daggerdbl", 0o264: "periodcentered", 0o266: "paragraph", 0o267: "bullet", 0o270: "quotesinglbase",
          0o271: "quotedblbase", 0o272: "quotedblright", 0o273: "guillemotright", 0o274: "ellipsis",
          0o275: "perthousand", 0o277: "questiondown", 0o301: "grave", 0o302: "acute", 0o303: "circumflex",
          0o304: "tilde", 0o305: "macron", 0o306: "breve", 0o307: "dotaccent", 0o310: "dieresis", 0o312: "ring",
          0o313: "cedilla", 0o315: "hungarumlaut", 0o316: "ogonek", 0o317: "caron", 0o320: "emdash", 0o341: "AE",
          0o343: "ordfeminine", 0o350: "Lslash", 0o351: "Oslash", 0o352: "OE", 0o353: "ordmasculine", 0o361: "ae",
          0o365: "dotlessi", 0o370: "lslash", 0o371: "oslash", 0o372: "oe", 0o373: "germandbls"}
win_80 = ("Euro - quotesinglbase florin quotedblbase ellipsis dagger daggerdbl circumflex perthousand Scaron "
          "guilsinglleft OE - Zcaron - - quoteleft quoteright quotedblleft quotedblright bullet endash emdash "
          "tilde trademark scaron guilsinglright oe - zcaron Ydieresis").split()
mac_80 = ("Adieresis Aring Ccedilla Eacute Ntilde Odieresis Udieresis aacute agrave acircumflex adieresis atilde "
          "aring ccedilla eacute egrave ecircumflex edieresis iacute igrave icircumflex idieresis ntilde oacute "
          "ograve ocircumflex odieresis otilde uacute ugrave ucircumflex udieresis dagger degree cent sterling "
          "section bullet paragraph germandbls registered copyright trademark acute dieresis notequal AE Oslash "
          "infinity plusminus lessequal greaterequal yen mu partialdiff summation product pi integral ordfeminine "
          "ordmasculine Omega ae oslash questiondown exclamdown logicalnot radical florin approxequal Delta "
          "guillemotleft guillemotright ellipsis space Agrave Atilde Otilde OE oe endash emdash quotedblleft "
          "quotedblright quoteleft quoteright divide lozenge ydieresis Ydieresis fraction currency guilsinglleft "
          "guilsinglright fi fl daggerdbl periodcentered quotesinglbase quotedblbase perthousand Acircumflex "
          "Ecircumflex Aacute Edieresis Egrave Iacute Icircumflex Idieresis Igrave Oacute Ocircumflex apple Ograve "
          "Uacute Ucircumflex Ugrave dotlessi circumflex tilde macron breve dotaccent ring cedilla hungarumlaut "
          "ogonek caron").split()
assert len(mac_80) == 128 and len(win_80) == 32
pdfdoc_18 = "breve caron circumflex dotaccent hungarumlaut ogonek ring tilde".split()
pdfdoc_80 = ("bullet dagger daggerdbl ellipsis emdash endash florin fraction guilsinglleft guilsinglright minus "
             "perthousand quotedblbase quotedblleft quotedblright quoteleft quoteright quotesinglbase trademark fi fl "
             "Lslash OE Scaron Ydieresis Zcaron dotlessi lslash oe scaron zcaron - Euro").split()
assert len(pdfdoc_80) == 33

std = [uni(std_hi.get(c)) for c in range(0x80, 0x100)]
win = [0 if n == "-" else uni(n) for n in win_80] + list(range(0xA0, 0x100))
win[0xAD - 0x80] = 0x2D                      # WinAnsi's 0xAD is the hyphen glyph
mac = [uni(n) for n in mac_80]
pdfdoc = [0 if n == "-" else uni(n) for n in pdfdoc_80] + list(range(0xA1, 0x100))
pdfdoc[0xAD - 0x80] = 0

# ---- widths: Helvetica and Times-Roman, space to asciitilde -----------------------
helv = [278, 278, 355, 556, 556, 889, 667, 191, 333, 333, 389, 584, 278, 333, 278, 278] + [556] * 10 + \
       [278, 278, 584, 584, 584, 556, 1015, 667, 667, 722, 722, 667, 611, 778, 722, 278, 500, 667, 556, 833, 722,
        778, 667, 778, 722, 667, 611, 722, 667, 944, 667, 667, 611, 278, 278, 278, 469, 556, 333, 556, 556, 500,
        556, 556, 278, 556, 556, 222, 222, 500, 222, 833, 556, 556, 556, 556, 333, 500, 278, 556, 500, 722, 500,
        500, 500, 334, 260, 334, 584]
times = [250, 333, 408, 500, 500, 833, 778, 180, 333, 333, 500, 564, 250, 333, 250, 278] + [500] * 10 + \
        [278, 278, 564, 564, 564, 444, 921, 722, 667, 667, 722, 611, 556, 722, 722, 333, 389, 722, 611, 889, 722,
         722, 556, 722, 667, 556, 611, 722, 722, 944, 722, 722, 611, 333, 278, 333, 469, 500, 333, 444, 500, 444,
         500, 444, 333, 500, 500, 278, 278, 500, 278, 778, 500, 500, 500, 500, 333, 389, 278, 500, 500, 722, 500,
         500, 444, 480, 200, 480, 541]
assert len(helv) == 95 and len(times) == 95

def arr(kind, name, vals, per=12, fmt="0x%X"):
    out = ["static const %s %s[%d] = {" % (kind, name, len(vals))]
    for i in range(0, len(vals), per):
        out.append("    " + ", ".join(fmt % v for v in vals[i:i + per]) + ",")
    out.append("};")
    return "\n".join(out)

names = sorted(G)
blob = "".join(n + "\\0" for n in names)
print("/* pdftab.h -- made by tools/build/mkpdftab.py; do not edit. */")
print(arr("u32", "MD5K", md5k, 8, "0x%08Xu"))
print(arr("u32", "SHA256K", sha256k, 8, "0x%08Xu"))
print(arr("u32", "SHA256H", sha256h, 8, "0x%08Xu"))
print(arr("u64", "SHA512K", sha512k, 4, "0x%016XULL"))
print(arr("u64", "SHA512H", sha512h, 4, "0x%016XULL"))
print(arr("u64", "SHA384H", sha384h, 4, "0x%016XULL"))
print(arr("u16", "ENC_STD", std, 16))
print(arr("u16", "ENC_WIN", win, 16))
print(arr("u16", "ENC_MAC", mac, 16))
print(arr("u16", "ENC_PDFDOC", pdfdoc, 16))
print(arr("u16", "ENC_PDFDOC18", [uni(n) for n in pdfdoc_18], 16))
print(arr("u8", "W_HELV", [w // 4 for w in helv], 19, "%d"))
print(arr("u8", "W_TIMES", [w // 4 for w in times], 19, "%d"))
print("#define GLYPH_N %d" % len(names))
lines = ['static const char GLYPH_NAMES[] =']
cur = ""
for n in names:
    cur += n + "\\0"
    if len(cur) > 90: lines.append('    "%s"' % cur); cur = ""
if cur: lines.append('    "%s"' % cur)
print("\n".join(lines) + ";")
print(arr("u16", "GLYPH_UNI", [G[n] for n in names], 12))
