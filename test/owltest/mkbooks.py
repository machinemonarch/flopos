#!/usr/bin/env python3
"""Books for owl's tests, made here: none are downloaded, none are anyone's.

    test/owltest/mkbooks.py OUTDIR [--small]

Writes, each a few KB packed:
  Good Book.epub   EPUB 3: container, package in OEBPS/, a contents page,
                   five chapters with headings, paragraphs, bold and italic,
                   lists in lists, a table, a picture, entities, Swedish and
                   French letters, curly quotes, a <pre>, a rule
  PLAIN.EPUB       EPUB 2 the way Project Gutenberg packs them: the package
                   at the top, a toc.ncx, every piece stored (not packed),
                   long chapters of plain prose
  HUGE.EPUB        a chapter of 3 MB (more than owl unpacks: it says so) and
                   one of 2 MB (read whole), and a short one after them
  BROKEN.EPUB      a zip cut short: no table of contents at its end
  BADCHAP.EPUB     one chapter's packed bytes damaged; the others are fine
  MISSING.EPUB     the spine names a piece the manifest lacks, and the
                   manifest a file the zip lacks
  NOSPINE.EPUB     no container and no package: pages in packed order
  WELLSET.EPUB     EPUB 3 set as a printed book is: a cover named in the
                   package (and not on the first page, so owl adds it), a
                   style sheet in a folder of its own (sizes, centring,
                   indents, margins, small capitals, a hidden line, a new
                   page), chapter title pages, lists, a quotation, a
                   table, a JPEG in grey and PNGs in colour, with a
                   palette, see-through, interlaced and 16-bit, in folders
                   beside the text, one with a space in its name
  OLDSTYLE.EPUB    EPUB 2 as converters make them: the cover named by a
                   <meta>, shown by the first page in an <svg><image>, a
                   progressive JPEG; classes for everything (headings are
                   <p class="...">, paragraphs with room between them)
  WAVES.NFO        a made-up release note as DOS text with box art
  WAVES.TXT        the blocks DOS has not, and heavy and round frames, in UTF-8
  WORDS.TXT        2 MB of made-up prose, UTF-8, lines of 70 letters
  THREE.PDF        a PDF of three pages
  SCAN.PDF         two pages that are only JPEG pictures, as scanned
  HEAVY.PDF        a page of 40,000 curves, slow to draw, and a plain one
  TIDES.PDF        a narrow column in wide margins, and an outline
  BIG.PDF          (--big only) 17 MB: 160 pages, each a heading, a line and
                   a JPEG picture of 100 KB; its pages in an object stream,
                   in a tree, its index a cross-reference stream, and an
                   update at the end that rewrites the last page
  BIG.EPUB         (--big) 17 MB: 48 chapters, each opening with a 360 KB
                   photograph of noise, stored; more than owl holds whole
--small leaves HUGE.EPUB, SCAN.PDF and HEAVY.PDF out.
"""
import os, sys, zipfile, zlib

CONTAINER = """<?xml version="1.0" encoding="UTF-8"?>
<container version="1.0" xmlns="urn:oasis:names:tc:opendocument:xmlns:container">
  <rootfiles><rootfile full-path="{opf}" media-type="application/oebps-package+xml"/></rootfiles>
</container>"""

def opf(title, items, spine, ver="3.0"):
    man = "\n".join('    <item id="%s" href="%s" media-type="%s"%s/>' % (i, h, t, ' properties="nav"' if i == "nav" else "")
                    for i, h, t in items)
    sp = "\n".join('    <itemref idref="%s"/>' % s for s in spine)
    return """<?xml version="1.0" encoding="UTF-8"?>
<package xmlns="http://www.idpf.org/2007/opf" version="%s" unique-identifier="id">
  <metadata xmlns:dc="http://purl.org/dc/elements/1.1/">
    <dc:identifier id="id">owl-test-%s</dc:identifier>
    <dc:title>%s</dc:title>
    <dc:creator>The owl's tests</dc:creator>
    <dc:language>en</dc:language>
  </metadata>
  <manifest>
%s
  </manifest>
  <spine>
%s
  </spine>
</package>""" % (ver, title.replace(" ", "-"), title, man, sp)

def page(title, body):
    return """<?xml version="1.0" encoding="utf-8"?>
<!DOCTYPE html>
<html xmlns="http://www.w3.org/1999/xhtml" xmlns:epub="http://www.idpf.org/2007/ops">
<head><title>%s</title><link rel="stylesheet" href="style.css" type="text/css"/>
<style>p { text-indent: 1em; }</style></head>
<body>
%s
</body></html>""" % (title, body)

WORDS = ("the owl looked down at the field below and thought about mice and the moon and the long "
         "night ahead while the wind moved through the old oak and somewhere a dog barked twice").split()

def prose(seed, n):
    """n words of plain prose, the same every time for a seed."""
    out, x = [], seed * 7919 + 1
    for k in range(n):
        x = (x * 1103515245 + 12345) & 0x7FFFFFFF
        w = WORDS[x % len(WORDS)]
        if k == 0 or out[-1].endswith("."): w = w.capitalize()
        out.append(w + ("." if x % 13 == 0 else "," if x % 17 == 0 else ""))
    return " ".join(out) + "."

def epub(path, files, stored=False, mimetype=True):
    with zipfile.ZipFile(path, "w") as z:
        if mimetype: z.writestr(zipfile.ZipInfo("mimetype"), "application/epub+zip", compress_type=zipfile.ZIP_STORED)
        for name, data in files:
            z.writestr(name, data, compress_type=zipfile.ZIP_STORED if stored else zipfile.ZIP_DEFLATED)

def good(out):
    ch = []
    ch.append(("c1", "Chapter 1", """<h1>Chapter 1</h1>
<p>The sky above the barn was the colour of a <em>fine</em> evening, and the owl was <strong>awake</strong>.</p>
<p>It said &ldquo;hoo&rdquo; &mdash; twice &amp; once more &#8230; then &#233;t&#233; came, and r&#xE4;ksm&#246;rg&#229;s.</p>
<p>Café crème, åäö ÅÄÖ, “quoted” and ‘single’.</p>
<p>%s</p>""" % prose(1, 160)))
    ch.append(("c2", "Lists", """<h2>Lists and a table</h2>
<ul><li>Mice</li><li>Voles<ul><li>Field voles</li><li>Bank voles</li></ul></li><li>Beetles</li></ul>
<ol><li>First, wait.</li><li>Then, listen.</li><li>Last, <b>strike</b>.</li></ol>
<table><tr><th>Bird</th><th>Wings</th></tr><tr><td>Owl</td><td>2</td></tr><tr><td>Kestrel</td><td>2</td></tr></table>
<p>Before the picture.</p>
<img src="images/barn.jpg" alt="The barn at night"/>
<p>After the picture.<br/>A second line after a break.</p>
<hr/>
<pre>  indented   code
    keeps its   spaces</pre>
<blockquote><p>A quotation, set in from the side.</p></blockquote>
<p>%s</p>""" % prose(2, 120)))
    for k in range(3, 6):
        ch.append(("c%d" % k, "Chapter %d" % k, "<h1>Chapter %d</h1>\n" % k + "\n".join("<p>%s</p>" % prose(k * 10 + j, 90) for j in range(8))))
    files = [("META-INF/container.xml", CONTAINER.format(opf="OEBPS/content.opf"))]
    items = [("nav", "nav.xhtml", "application/xhtml+xml"), ("css", "style.css", "text/css"),
             ("barn", "images/barn.jpg", "image/jpeg")]
    for cid, t, body in ch:
        files.append(("OEBPS/text/%s.xhtml" % cid, page(t, body)))
        items.append((cid, "text/%s.xhtml" % cid, "application/xhtml+xml"))
    files.append(("OEBPS/nav.xhtml", page("Contents", '<nav epub:type="toc"><h1>Contents</h1><ol>' +
                  "".join('<li><a href="text/%s.xhtml">%s</a></li>' % (c, t) for c, t, _ in ch) + "</ol></nav>")))
    files.append(("OEBPS/style.css", "p { margin: 0 }"))
    files.append(("OEBPS/images/barn.jpg", bytes(range(256)) * 4))
    files.append(("OEBPS/content.opf", opf("A Good Book", items, ["nav"] + [c for c, _, _ in ch])))
    epub(os.path.join(out, "Good Book.epub"), files)

def plain(out):
    files = [("META-INF/container.xml", CONTAINER.format(opf="content.opf"))]
    items, spine = [("ncx", "toc.ncx", "application/x-dtbncx+xml")], []
    for k in range(1, 9):
        body = "<h2>CHAPTER %s.</h2>\n" % ["I", "II", "III", "IV", "V", "VI", "VII", "VIII"][k - 1]
        body += "\n".join("<p>%s</p>" % prose(k * 100 + j, 100) for j in range(10))
        files.append(("%d.html" % k, page("Chapter %d" % k, body)))
        items.append(("item%d" % k, "%d.html" % k, "application/xhtml+xml")); spine.append("item%d" % k)
    nav = "".join('<navPoint id="n%d" playOrder="%d"><navLabel><text>Chapter %d</text></navLabel><content src="%d.html"/>%s</navPoint>'
                  % (k, k, k, k, '<navPoint id="n2b"><navLabel><text>Its second part</text></navLabel><content src="2.html#part"/></navPoint>'
                     if k == 2 else "") for k in range(1, 9))
    files.append(("toc.ncx", '<?xml version="1.0"?><ncx xmlns="http://www.daisy.org/z3986/2005/ncx/" version="2005-1">'
                  '<docTitle><text>Plain Prose</text></docTitle><navMap>%s</navMap></ncx>' % nav))
    files.append(("content.opf", opf("Plain Prose", items, spine, "2.0")))
    epub(os.path.join(out, "PLAIN.EPUB"), files, stored=True)

def huge(out):
    para = "<p>" + prose(5, 60) + "</p>\n"
    big = page("Too big", "<h1>Too big</h1>\n" + para * (3 * 1024 * 1024 // len(para)))
    mid = page("Big", "<h1>Big</h1>\n" + "".join("<p>%d. %s</p>\n" % (k, prose(7, 40)) for k in range(2 * 1024 * 1024 // 300)))
    files = [("META-INF/container.xml", CONTAINER.format(opf="content.opf")),
             ("big.xhtml", big), ("mid.xhtml", mid), ("end.xhtml", page("End", "<h1>The end</h1><p>Short.</p>")),
             ("content.opf", opf("Huge", [("big", "big.xhtml", "application/xhtml+xml"), ("mid", "mid.xhtml", "application/xhtml+xml"),
                                           ("end", "end.xhtml", "application/xhtml+xml")], ["big", "mid", "end"]))]
    p = os.path.join(out, "HUGE.EPUB")
    with zipfile.ZipFile(p, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=9) as z:
        for n, d in files: z.writestr(n, d)

def broken(out):
    tmp = os.path.join(out, "BROKEN.tmp")
    plain_files = [("META-INF/container.xml", CONTAINER.format(opf="content.opf")),
                   ("a.xhtml", page("A", "<p>%s</p>" % prose(9, 300)))]
    epub(tmp, plain_files)
    d = open(tmp, "rb").read()
    os.remove(tmp)
    open(os.path.join(out, "BROKEN.EPUB"), "wb").write(d[:len(d) * 2 // 3])

def badchap(out):
    files = [("META-INF/container.xml", CONTAINER.format(opf="content.opf"))]
    items, spine = [], []
    for k in range(1, 4):
        files.append(("c%d.xhtml" % k, page("C%d" % k, "<h1>Part %d</h1><p>%s</p>" % (k, prose(k, 400)))))
        items.append(("c%d" % k, "c%d.xhtml" % k, "application/xhtml+xml")); spine.append("c%d" % k)
    files.append(("content.opf", opf("Damaged", items, spine)))
    p = os.path.join(out, "BADCHAP.EPUB")
    epub(p, files)
    d = bytearray(open(p, "rb").read())
    with zipfile.ZipFile(p) as z: info = z.getinfo("c2.xhtml")
    at = info.header_offset + 30 + len(info.filename) + len(info.extra)
    for k in range(at + 3, at + info.compress_size - 3, 7): d[k] ^= 0x5A      # its packed bytes, not its header
    open(p, "wb").write(bytes(d))

def missing(out):
    files = [("META-INF/container.xml", CONTAINER.format(opf="content.opf")),
             ("one.xhtml", page("One", "<h1>One</h1><p>The first chapter is here.</p>")),
             ("three.xhtml", page("Three", "<h1>Three</h1><p>The third chapter is here.</p>"))]
    items = [("one", "one.xhtml", "application/xhtml+xml"), ("two", "two.xhtml", "application/xhtml+xml"),
             ("three", "three.xhtml", "application/xhtml+xml")]
    files.append(("content.opf", opf("Holes", items, ["one", "two", "ghost", "three"])))
    epub(os.path.join(out, "MISSING.EPUB"), files)

def nospine(out):
    files = [("b.html", page("B", "<h1>Page B</h1><p>Packed first.</p>")),
             ("a.html", page("A", "<h1>Page A</h1><p>Packed second.</p>"))]
    epub(os.path.join(out, "NOSPINE.EPUB"), files, mimetype=False)

def text_page(head, paras):
    """A page's content: a big bold heading, then paragraphs of 11-point lines."""
    ops, y = ["BT /F2 24 Tf 72 720 Td (%s) Tj ET" % head], 680
    for p in paras:
        line = ""
        for w in p.split():
            if len(line) + len(w) > 80:
                ops.append("BT /F1 11 Tf 72 %d Td (%s) Tj ET" % (y, line)); y -= 14; line = ""
            line = (line + " " + w).strip()
        ops.append("BT /F1 11 Tf 72 %d Td (%s) Tj ET" % (y, line)); y -= 28
    return "\n".join(ops).encode()

def pdf(out):
    """THREE.PDF: two pages of words with headings, and a third that is only
    a picture (as a scanned page is)."""
    fonts = "<< /F1 << /Type /Font /Subtype /Type1 /BaseFont /Helvetica >> /F2 << /Type /Font /Subtype /Type1 /BaseFont /Helvetica-Bold >> >>"
    p1 = text_page("The First Page", [" ".join(WORDS[(i * 7 + k) % len(WORDS)] for k in range(60)) for i in range(4)])
    p2 = text_page("The Second Page", ["The owl reads this page too, and says so plainly."])
    img = bytes((x * 32 + y * 4) & 255 for y in range(8) for x in range(8))
    objs = ["<< /Type /Catalog /Pages 2 0 R >>", "<< /Type /Pages /Kids [3 0 R 4 0 R 5 0 R] /Count 3 >>",
            "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Resources << /Font %s >> /Contents 6 0 R >>" % fonts,
            "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Resources << /Font %s >> /Contents 7 0 R >>" % fonts,
            "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Resources << /XObject << /Im1 9 0 R >> >> /Contents 8 0 R >>"]
    streams = [p1, p2, b"q 468 0 0 648 72 72 cm /Im1 Do Q"]
    body, offs = b"%PDF-1.4\n", []
    for i, o in enumerate(objs):
        offs.append(len(body)); body += b"%d 0 obj\n%s\nendobj\n" % (i + 1, o.encode())
    for s in streams:
        offs.append(len(body)); body += b"%d 0 obj\n<< /Length %d >>\nstream\n%s\nendstream\nendobj\n" % (len(offs), len(s), s)
    offs.append(len(body))
    body += b"%d 0 obj\n<< /Type /XObject /Subtype /Image /Width 8 /Height 8 /ColorSpace /DeviceGray /BitsPerComponent 8 /Length %d >>\nstream\n%s\nendstream\nendobj\n" % (len(offs), len(img), img)
    x = len(body)
    body += b"xref\n0 %d\n0000000000 65535 f \n" % (len(offs) + 1) + b"".join(b"%010d 00000 n \n" % o for o in offs)
    body += b"trailer\n<< /Size %d /Root 1 0 R >>\nstartxref\n%d\n%%%%EOF\n" % (len(offs) + 1, x)
    open(os.path.join(out, "THREE.PDF"), "wb").write(body)

def write_pdf(path, objs):
    """objs from 1: a dictionary as text, or (dictionary, stream bytes)."""
    body, offs = b"%PDF-1.4\n", []
    for i, o in enumerate(objs):
        offs.append(len(body))
        if isinstance(o, tuple):
            body += b"%d 0 obj\n<< %s /Length %d >>\nstream\n" % (i + 1, o[0].encode(), len(o[1])) + o[1] + b"\nendstream\nendobj\n"
        else:
            body += b"%d 0 obj\n%s\nendobj\n" % (i + 1, o.encode())
    x = len(body)
    body += b"xref\n0 %d\n0000000000 65535 f \n" % (len(offs) + 1) + b"".join(b"%010d 00000 n \n" % o for o in offs)
    body += b"trailer\n<< /Size %d /Root 1 0 R >>\nstartxref\n%d\n%%%%EOF\n" % (len(offs) + 1, x)
    open(path, "wb").write(body)

def scan(out):
    """SCAN.PDF: two pages that are only JPEG pictures, as a scanner makes
    them: a page of 'type' (dark strokes on off-white, 150 dpi, gray) and a
    colour one with a picture and a caption."""
    import io, random
    from PIL import Image, ImageDraw
    rnd = random.Random(5)
    def page(colour):
        im = Image.new("RGB" if colour else "L", (1275, 1650), (236, 232, 220) if colour else 232)
        d = ImageDraw.Draw(im)
        d.rectangle((150, 150, 900, 200), fill=(30, 30, 30) if colour else 20)          # a heading
        y = 300 if not colour else 900
        if colour:
            for k in range(40):                                                          # a picture
                d.ellipse((200 + k * 8, 300 + k * 6, 1000 - k * 4, 800 - k * 5), outline=(200 - k * 4, 80 + k * 3, 60 + k * 4), width=6)
        while y < 1500:
            x = 150
            while x < 1100:                                                              # words of a line
                w = rnd.randint(30, 140)
                d.rectangle((x, y, min(x + w, 1125), y + 18), fill=(40, 40, 40) if colour else 35)
                x += w + 18
            y += 40
        b = io.BytesIO(); im.save(b, "JPEG", quality=70); return b.getvalue(), im.size
    objs = ["<< /Type /Catalog /Pages 2 0 R >>", "<< /Type /Pages /Kids [3 0 R 4 0 R] /Count 2 >>"]
    pics = [page(False), page(True)]
    for i in range(2):
        objs.append("<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Resources << /XObject << /Im1 %d 0 R >> >> /Contents %d 0 R >>" % (7 + i, 5 + i))
    for i in range(2): objs.append(("", b"q 612 0 0 792 0 0 cm /Im1 Do Q"))
    for i, (data, (w, h)) in enumerate(pics):
        objs.append(("/Type /XObject /Subtype /Image /Width %d /Height %d /ColorSpace /%s /BitsPerComponent 8 /Filter /DCTDecode"
                     % (w, h, "DeviceRGB" if i else "DeviceGray"), data))
    write_pdf(os.path.join(out, "SCAN.PDF"), objs)

def heavy(out):
    """HEAVY.PDF: a first page of 200,000 curves (a form of 4,000 drawn 50
    times), slow to draw (for a key to stop it), and a plain second page."""
    import random
    rnd = random.Random(9)
    ops = []
    for k in range(4000):
        x, y = rnd.uniform(36, 576), rnd.uniform(36, 756)
        ops.append("%.3f g %.1f %.1f m %.1f %.1f %.1f %.1f %.1f %.1f c %.1f %.1f l f" % (
            rnd.random(), x, y, x + rnd.uniform(-60, 60), y + rnd.uniform(-60, 60), x + rnd.uniform(-60, 60),
            y + rnd.uniform(-60, 60), x + rnd.uniform(-40, 40), y + rnd.uniform(-40, 40), x + 5, y - 5))
    fonts = "<< /F1 << /Type /Font /Subtype /Type1 /BaseFont /Helvetica >> /F2 << /Type /Font /Subtype /Type1 /BaseFont /Helvetica-Bold >> >>"
    objs = ["<< /Type /Catalog /Pages 2 0 R >>", "<< /Type /Pages /Kids [3 0 R 4 0 R] /Count 2 >>",
            "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Resources << /XObject << /Fm1 7 0 R >> >> /Contents 5 0 R >>",
            "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Resources << /Font %s >> /Contents 6 0 R >>" % fonts,
            ("", "\n".join("q 1 0 0 1 %d %d cm /Fm1 Do Q" % (k % 5 - 2, k // 5 - 5) for k in range(50)).encode()),
            ("", text_page("After the Curves", ["A quiet page, drawn quickly."])),
            ("/Type /XObject /Subtype /Form /BBox [0 0 612 792] /Filter /FlateDecode", zlib.compress("\n".join(ops).encode(), 9))]
    write_pdf(os.path.join(out, "HEAVY.PDF"), objs)

def tides(out):
    """TIDES.PDF: six pages set in a narrow column of 10-point text in
    wide margins, a running head and page numbers; an
    outline whose entries go to their pages each another way: a name in
    the /Names tree (two leaves), a page written in the entry, a name in
    the catalog's /Dests, a GoTo action, and one link out (left out)."""
    F = "<< /F1 << /Type /Font /Subtype /Type1 /BaseFont /Times-Roman >> /F2 << /Type /Font /Subtype /Type1 /BaseFont /Times-Bold >> >>"
    def body(n, head, paras):
        ops = ["BT /F1 8 Tf 240 740 Td (NOTES ON THE TIDES) Tj ET", "BT /F1 9 Tf 302 90 Td (%d) Tj ET" % n]
        y = 700
        if head: ops.append("BT /F2 14 Tf 126 %d Td (%s) Tj ET" % (y, head)); y -= 30
        for p in paras:
            line = ""
            for w in p.split():
                if len(line) + len(w) > 72:
                    ops.append("BT /F1 10 Tf 126 %d Td (%s) Tj ET" % (y, line)); y -= 13; line = ""
                line = (line + " " + w).strip()
            ops.append("BT /F1 10 Tf 126 %d Td (%s) Tj ET" % (y, line)); y -= 20
            if y < 130: break
        return "\n".join(ops).encode()
    pages = [b"BT /F2 20 Tf 170 600 Td (NOTES ON THE TIDES) Tj ET\nBT /F1 12 Tf 250 560 Td (For harbours) Tj ET",
             body(2, "CHAPTER I. INTRODUCTION", [prose(41 + k, 70) for k in range(6)]),
             body(3, "Section 1. High water", [prose(51 + k, 70) for k in range(6)]),
             body(4, "CHAPTER II. CURRENTS", [prose(61 + k, 70) for k in range(6)]),
             body(5, "", [prose(71 + k, 70) for k in range(7)]),
             body(6, "CHAPTER III. CHARTS", [prose(81 + k, 70) for k in range(6)])]
    two = "<FEFF" + "Chapter II — Currents".encode("utf-16-be").hex().upper() + ">"
    objs = ["<< /Type /Catalog /Pages 2 0 R /Outlines 9 0 R /Names << /Dests 15 0 R >> /Dests << /chap2 [6 0 R /Fit] >> >>",
            "<< /Type /Pages /Kids [3 0 R 4 0 R 5 0 R 6 0 R 7 0 R 8 0 R] /Count 6 >>"]
    for i in range(6):
        objs.append("<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Resources << /Font %s >> /Contents %d 0 R >>" % (F, 18 + i))
    objs += ["<< /Type /Outlines /First 10 0 R /Last 14 0 R /Count 5 >>",
             "<< /Title (Chapter I. Introduction) /Dest (chapter.1) /Parent 9 0 R /Next 12 0 R /First 11 0 R /Last 11 0 R /Count 1 >>",
             "<< /Title (Section 1. High water) /Dest [5 0 R /XYZ 0 700 0] /Parent 10 0 R >>",
             "<< /Title %s /Dest /chap2 /Parent 9 0 R /Prev 10 0 R /Next 13 0 R >>" % two,
             "<< /Title (Chapter III. Charts) /A << /S /GoTo /D (chapter.3) >> /Parent 9 0 R /Prev 12 0 R /Next 14 0 R >>",
             "<< /Title (Answers, elsewhere) /A << /S /URI /URI (http://example.invalid/) >> /Parent 9 0 R /Prev 13 0 R >>",
             "<< /Kids [16 0 R 17 0 R] >>",
             "<< /Limits [(chapter.1) (chapter.1)] /Names [(chapter.1) [4 0 R /XYZ 0 792 null]] >>",
             "<< /Limits [(chapter.3) (chapter.3)] /Names [(chapter.3) << /D [8 0 R /Fit] >>] >>"]
    for p in pages: objs.append(("/Filter /FlateDecode", zlib.compress(p, 9)))
    write_pdf(os.path.join(out, "TIDES.PDF"), objs)

def pictures():
    """The pictures the two set books show, made here, small."""
    import io
    from PIL import Image, ImageDraw
    def save(im, fmt, **kw):
        b = io.BytesIO(); im.save(b, fmt, **kw); return b.getvalue()
    cover = Image.new("RGB", (300, 450))
    d = ImageDraw.Draw(cover)
    for y in range(450):                                  # a dusk sky over a dark field
        d.line((0, y, 299, y), fill=(40 + y * 140 // 450, 60 + y * 60 // 450, 140 - y * 100 // 450))
    d.ellipse((190, 60, 250, 120), fill=(250, 240, 200))
    d.polygon([(0, 330), (120, 280), (300, 320), (300, 450), (0, 450)], fill=(20, 50, 25))
    d.rectangle((30, 170, 270, 230), fill=(240, 235, 220)); d.text((95, 192), "A WELL SET BOOK", fill=(30, 30, 30))
    grey = Image.new("L", (400, 260), 200)
    d = ImageDraw.Draw(grey)
    for k in range(30): d.ellipse((10 + k * 12, 20 + (k * 37) % 180, 60 + k * 12, 70 + (k * 37) % 180), outline=k * 8, width=3)
    chart = Image.new("P", (360, 220), 0)
    chart.putpalette([255, 255, 255, 200, 40, 40, 40, 120, 200, 30, 30, 30, 240, 200, 40] + [0] * 753)
    d = ImageDraw.Draw(chart)
    d.line((30, 200, 340, 200), fill=3, width=2); d.line((30, 10, 30, 200), fill=3, width=2)
    for k, h in enumerate((60, 120, 90, 170, 140)): d.rectangle((50 + k * 55, 200 - h, 85 + k * 55, 199), fill=1 + k % 2)
    d.ellipse((280, 20, 330, 70), fill=4)
    glass = Image.new("RGBA", (240, 160), (0, 0, 0, 0))   # see-through round its shapes
    d = ImageDraw.Draw(glass)
    d.ellipse((10, 10, 150, 150), fill=(200, 30, 30, 200)); d.ellipse((90, 10, 230, 150), fill=(30, 60, 200, 160))
    deep = Image.new("RGB", (200, 120))
    d = ImageDraw.Draw(deep)
    for x in range(200): d.line((x, 0, x, 119), fill=(x * 255 // 199, 128, 255 - x * 255 // 199))
    return {"cover": save(cover, "JPEG", quality=70), "grey": save(grey, "JPEG", quality=60),
            "chart": save(chart, "PNG", optimize=True), "glass": save(glass, "PNG"), "laced": save_laced(chart),
            "deep": save16(deep), "prog": save(cover.resize((200, 300)), "JPEG", quality=60, progressive=True)}

def save_laced(chart):
    """The chart again in colour, interlaced (Adam7): PIL does not write those."""
    im = chart.convert("RGB").resize((180, 110))
    w, h = im.size
    px = im.load()
    raw = b""
    for xs, ys, xd, yd in ((0, 0, 8, 8), (4, 0, 8, 8), (0, 4, 4, 8), (2, 0, 4, 4), (0, 2, 2, 4), (1, 0, 2, 2), (0, 1, 1, 2)):
        if xs >= w: continue
        for y in range(ys, h, yd):
            raw += b"\x00" + b"".join(bytes(px[x, y]) for x in range(xs, w, xd))
    return png_file(w, h, 8, 2, 1, raw)

def save16(im):
    """A PNG of 16 bits a sample, its rows filtered with Paeth."""
    w, h = im.size
    px = im.load()
    rows, prev = b"", bytes(w * 6)
    for y in range(h):
        cur = b"".join(bytes((px[x, y][c], px[x, y][c] ^ 0x55)) for x in range(w) for c in range(3))
        out = bytearray()
        for i in range(len(cur)):
            a = cur[i - 6] if i >= 6 else 0; b = prev[i]; c = prev[i - 6] if i >= 6 else 0
            p = a + b - c; pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
            out.append((cur[i] - (a if pa <= pb and pa <= pc else b if pb <= pc else c)) & 255)
        rows += b"\x04" + bytes(out); prev = cur
    return png_file(w, h, 16, 2, 0, rows)

def png_file(w, h, depth, ct, laced, raw):
    """A PNG by hand, its packed pixels split over two IDAT pieces."""
    import struct
    def chunk(t, d): return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d) & 0xFFFFFFFF)
    z = zlib.compress(raw, 9)
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, depth, ct, 0, 0, laced)) +
            chunk(b"IDAT", z[:len(z) // 2]) + chunk(b"IDAT", z[len(z) // 2:]) + chunk(b"IEND", b""))

SET_CSS = """@charset "utf-8";
/* the book's look: owl follows what a page of letters can */
body { margin: 0 5%; text-align: justify; font-size: 1em }
h1, .title { font-size: 2em; text-align: center; font-weight: bold; margin: 2em 0 1em }
h2 { font-size: 1.5em; margin-top: 1.5em }
h3 { font-size: 1.17em }
p { margin: 0; text-indent: 1.5em }
p.first, p.noindent { text-indent: 0 }
.sc { font-variant: small-caps }
.right { text-align: right }
.hidden { display: none }
.newpage { page-break-before: always }
blockquote { margin: 1em 2em; font-style: italic }
ul.plain { list-style: none }
@media amzn-kf8 { p { text-indent: 0 } }
div.epigraph p { text-align: center; font-style: italic }
td { padding: 0 1em }
"""

def set_page(title, body, extra=""):
    return """<?xml version="1.0" encoding="utf-8"?>
<!DOCTYPE html>
<html xmlns="http://www.w3.org/1999/xhtml" xmlns:epub="http://www.idpf.org/2007/ops">
<head><title>%s</title><link rel="stylesheet" type="text/css" href="../Styles/book.css"/>%s</head>
<body>
%s
</body></html>""" % (title, extra, body)

def wellset(out, pics):
    files = [("META-INF/container.xml", CONTAINER.format(opf="OEBPS/package.opf"))]
    ch = [("title", set_page("Title", """<h1 class="title">A Well Set Book</h1>
<p class="noindent sc" style="text-align:center">The owl&#8217;s own tests</p>
<div class="epigraph"><p>&#8220;Every page as a printer would set it.&#8221;</p></div>"""))]
    ch.append(("ch1", set_page("One", """<h1>Chapter One</h1>
<h2>The barn at night</h2>
<p class="first"><span class="sc">The sky</span> above the barn was the colour of a <em>fine</em> evening, and the owl was <strong>awake</strong>. %s</p>
<p>%s</p>
<p>It said &#8220;hoo&#8221; &#8212; twice &amp; once more &#8230; then <b><i>both</i></b> at once.</p>
<!-- a note for the printer > not for the reader -->
<p class="hidden">This sentence is hidden by the book's style sheet.</p>
<p>%s</p>
<blockquote><p>A quotation, set in from the side and leaning, as the style sheet says.</p></blockquote>
<p>%s</p>
<p class="right">&#8212; signed at the right</p>""" % (prose(31, 60), prose(32, 120), prose(33, 110), prose(34, 140)))))
    ch.append(("ch2", set_page("Two", """<h1>Chapter Two</h1>
<p class="first">Before the pictures, a list and a table.</p>
<ul><li>Mice, which are small and quick and many</li><li>Voles<ul><li>Field voles</li><li>Bank voles, which live by the water and swim well</li></ul></li><li>Beetles</li></ul>
<ol><li>First, wait.</li><li>Then, listen.</li><li>Last, <b>strike</b>.</li></ol>
<ul class="plain"><li>A list without bullets</li><li>as contents pages have</li></ul>
<table><tr><th>Bird</th><th>Wings</th><th>Hunts</th></tr><tr><td>Owl</td><td>2</td><td>at night</td></tr><tr><td>Kestrel</td><td>2</td><td>by day</td></tr></table>
<h3>A grey photograph</h3>
<p class="first"><img src="../Images/grey%%20field.jpg" alt="Rings in a grey field"/></p>
<p>%s</p>
<h3>A chart with a palette</h3>
<div><img src="../Images/charts/chart.png" alt="A bar chart"/></div>
<p>%s</p>
<figure><img src="../Images/glass.png" alt="Two see-through circles"/><figcaption>Two circles over white, as on a page.</figcaption></figure>
<p>%s</p>""" % (prose(41, 80), prose(42, 70), prose(43, 90)))))
    ch.append(("ch3", set_page("Three", """<h1>Chapter Three</h1>
<p class="first">%s</p>
<p>%s</p>
<p class="newpage first">This paragraph starts a new page, as its class asks.</p>
<p><img src="../Images/laced.png" alt="Interlaced"/></p>
<p><img src="../Images/deep.png" alt="Sixteen bits"/></p>
<p><img src="../Images/missing.png" alt="A picture that is not in the book"/></p>
<p>%s</p>""" % (prose(51, 200), prose(52, 150), prose(53, 60)),
        "<style>h1 { color: red; text-transform: uppercase }</style>")))
    files.append(("OEBPS/Styles/book.css", SET_CSS))
    items = [("nav", "Text/nav.xhtml", "application/xhtml+xml"), ("css", "Styles/book.css", "text/css")]
    for cid, x in ch:
        files.append(("OEBPS/Text/%s.xhtml" % cid, x))
        items.append((cid, "Text/%s.xhtml" % cid, "application/xhtml+xml"))
    files.append(("OEBPS/Text/nav.xhtml", set_page("Contents", '<nav epub:type="toc"><h1>Contents</h1><ol>' +
                  "".join('<li><a href="%s.xhtml">%s</a></li>' % (c, c) for c, _ in ch) + "</ol></nav>")))
    for name, key in (("cover.jpg", "cover"), ("grey field.jpg", "grey"), ("charts/chart.png", "chart"),
                      ("glass.png", "glass"), ("laced.png", "laced"), ("deep.png", "deep")):
        files.append(("OEBPS/Images/" + name, pics[key]))
        items.append(("i-" + key, "Images/" + name.replace(" ", "%20"), "image/png" if name.endswith("png") else "image/jpeg"))
    o = opf("A Well Set Book", items, [c for c, _ in ch] + ["nav"])
    o = o.replace('href="Images/cover.jpg" media-type="image/jpeg"', 'href="Images/cover.jpg" media-type="image/jpeg" properties="cover-image"')
    files.append(("OEBPS/package.opf", o))
    epub(os.path.join(out, "WELLSET.EPUB"), files)

OLD_CSS = """.calibre { display: block; font-size: 1em; margin: 0 5pt }
.calibre1 { display: block; font-size: 1.5em; font-weight: bold; text-align: center; margin: 1em 0 }
.calibre2 { display: block; margin: 0.6em 0; text-indent: 0 }
.calibre3 { font-style: italic }
.calibre4 { display: block; font-size: 1.2em; font-weight: bold; margin: 1em 0 0.5em }
"""

def oldstyle(out, pics):
    files = [("META-INF/container.xml", CONTAINER.format(opf="content.opf"))]
    head = """<?xml version='1.0' encoding='utf-8'?>
<html xmlns="http://www.w3.org/1999/xhtml"><head><title>%s</title>
<link href="stylesheet.css" rel="stylesheet" type="text/css"/></head><body class="calibre">
%s
</body></html>"""
    files.append(("titlepage.xhtml", head % ("Cover", """<div style="text-align:center">
<svg xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink" version="1.1" width="100%" height="100%" viewBox="0 0 200 300" preserveAspectRatio="xMidYMid meet">
<image width="200" height="300" xlink:href="images/cover.jpeg"/></svg></div>""")))
    for k in range(1, 4):
        body = '<p class="calibre1">CHAPTER %d</p>\n<p class="calibre4">A part of it</p>\n' % k
        body += "\n".join('<p class="calibre2">%s <span class="calibre3">%s</span></p>' % (prose(k * 70 + j, 50), prose(j, 8)) for j in range(6))
        files.append(("text/part%d.html" % k, (head % ("Part %d" % k, body)).replace('href="stylesheet.css"', 'href="../stylesheet.css"')))
    files.append(("stylesheet.css", OLD_CSS))
    files.append(("images/cover.jpeg", pics["prog"]))
    items = [("titlepage", "titlepage.xhtml", "application/xhtml+xml"), ("css", "stylesheet.css", "text/css"),
             ("cover-img", "images/cover.jpeg", "image/jpeg")]
    items += [("p%d" % k, "text/part%d.html" % k, "application/xhtml+xml") for k in range(1, 4)]
    o = opf("Old Style", items, ["titlepage", "p1", "p2", "p3"], "2.0")
    o = o.replace("</metadata>", '<meta name="cover" content="cover-img"/>\n  </metadata>')
    files.append(("content.opf", o))
    epub(os.path.join(out, "OLDSTYLE.EPUB"), files)
BIG_PAGES = 160

def big(out):
    """BIG.PDF: bigger than owl ever held whole, read only where a page is."""
    import io, random
    from PIL import Image
    rnd = random.Random(11)
    pics = []
    for k in range(4):                                   # noise packs badly: 100 KB each
        b = io.BytesIO()
        Image.frombytes("RGB", (480, 360), rnd.randbytes(480 * 360 * 3)).save(b, "JPEG", quality=75)
        pics.append(b.getvalue())
    n = BIG_PAGES
    nodes = list(range(3, 11))                           # 8 nodes of 20 pages under the root
    page = lambda i: 11 + i                              # 11..170
    content = lambda i: 171 + i                          # 171..330
    image = lambda i: 331 + i                            # 331..490
    stm, xrs = 491, 492
    fonts = "<< /F1 << /Type /Font /Subtype /Type1 /BaseFont /Helvetica >> /F2 << /Type /Font /Subtype /Type1 /BaseFont /Helvetica-Bold >> >>"
    packed = {1: "<< /Type /Catalog /Pages 2 0 R >>",
              2: "<< /Type /Pages /Kids [%s] /Count %d >>" % (" ".join("%d 0 R" % k for k in nodes), n)}
    for j, k in enumerate(nodes):
        packed[k] = "<< /Type /Pages /Parent 2 0 R /Kids [%s] /Count 20 >>" % " ".join("%d 0 R" % page(i) for i in range(j * 20, j * 20 + 20))
    def page_dict(i, c):
        return ("<< /Type /Page /Parent %d 0 R /MediaBox [0 0 612 792] /Resources << /Font %s /XObject << /Im0 %d 0 R >> >> /Contents %d 0 R >>"
                % (nodes[i // 20], fonts, image(i), c))
    for i in range(n): packed[page(i)] = page_dict(i, content(i))
    body, offs = bytearray(b"%PDF-1.5\n%\xe2\xe3\xcf\xd3\n"), {}
    def obj(num, data):
        offs[num] = len(body); body.extend(b"%d 0 obj\n" % num + data + b"\nendobj\n")
    def stream(num, d, raw):
        obj(num, b"<< %s /Length %d >>\nstream\n" % (d.encode(), len(raw)) + raw + b"\nendstream")
    for i in range(n):
        ops = ("BT /F2 24 Tf 72 720 Td (Page %d of %d) Tj ET q 432 0 0 324 90 340 cm /Im0 Do Q "
               "BT /F1 12 Tf 72 300 Td (The big book, page %d, a picture above.) Tj ET" % (i + 1, n, i + 1))
        stream(content(i), "/Filter /FlateDecode", zlib.compress(ops.encode()))
    for i in range(n):
        stream(image(i), "/Type /XObject /Subtype /Image /Width 480 /Height 360 /ColorSpace /DeviceRGB /BitsPerComponent 8 /Filter /DCTDecode",
               pics[i % 4])
    nums = sorted(packed)
    objs, head = b"", []
    for k in nums:
        head.append("%d %d" % (k, len(objs))); objs += packed[k].encode() + b"\n"
    head = (" ".join(head) + "\n").encode()
    stream(stm, "/Type /ObjStm /N %d /First %d /Filter /FlateDecode" % (len(nums), len(head)), zlib.compress(head + objs))
    offs[xrs] = len(body)
    rows = b""
    for k in range(xrs + 1):
        if k in packed: rows += bytes([2]) + stm.to_bytes(4, "big") + nums.index(k).to_bytes(2, "big")
        elif k in offs: rows += bytes([1]) + offs[k].to_bytes(4, "big") + b"\0\0"
        else: rows += bytes([0]) + b"\0\0\0\0\xff\xff"
    stream(xrs, "/Type /XRef /Size %d /W [1 4 2] /Root 1 0 R /Filter /FlateDecode" % (xrs + 1), zlib.compress(rows))
    first = offs[xrs]
    body.extend(b"startxref\n%d\n%%%%EOF\n" % first)
    # the update: the last page rewritten, its new words a new object
    last = n - 1
    words = ["BT /F2 24 Tf 72 720 Td (The Last Page) Tj ET"] + \
            ["BT /F1 12 Tf 72 %d Td (Updated at the end of the file, line %d.) Tj ET" % (680 - 40 * k, k + 1) for k in range(3)]
    stream(xrs + 1, "", "\n".join(words).encode())
    obj(page(last), page_dict(last, xrs + 1).encode())
    x = len(body)
    body.extend(b"xref\n0 1\n0000000000 65535 f \n%d 1\n%010d 00000 n \n%d 1\n%010d 00000 n \n"
                % (page(last), offs[page(last)], xrs + 1, offs[xrs + 1]))
    body.extend(b"trailer\n<< /Size %d /Root 1 0 R /Prev %d >>\nstartxref\n%d\n%%%%EOF\n" % (xrs + 2, first, x))
    open(os.path.join(out, "BIG.PDF"), "wb").write(body)

def big_epub(out):
    """BIG.EPUB: past 16 MB, read only where a chapter or picture is."""
    import io, random
    from PIL import Image
    rnd = random.Random(7)
    pics = []
    for k in range(4):                                   # noise packs badly: about 360 KB each
        b = io.BytesIO()
        Image.frombytes("RGB", (640, 480), rnd.randbytes(640 * 480 * 3)).save(b, "JPEG", quality=95)
        pics.append(b.getvalue())
    n = 48
    path = os.path.join(out, "BIG.EPUB")
    items = [("c%d" % k, "Text/c%d.xhtml" % k, "application/xhtml+xml") for k in range(1, n + 1)]
    items += [("p%d" % k, "Images/p%d.jpg" % k, "image/jpeg") for k in range(1, n + 1)]
    with zipfile.ZipFile(path, "w") as z:
        z.writestr(zipfile.ZipInfo("mimetype"), "application/epub+zip", compress_type=zipfile.ZIP_STORED)
        z.writestr("META-INF/container.xml", CONTAINER.format(opf="OEBPS/content.opf"), compress_type=zipfile.ZIP_DEFLATED)
        for k in range(1, n + 1):
            z.writestr("OEBPS/Images/p%d.jpg" % k, pics[k % 4], compress_type=zipfile.ZIP_STORED)
            body = '<h1>Chapter %d</h1>\n<p><img src="../Images/p%d.jpg" alt="Noise"/></p>\n' % (k, k)
            body += "\n".join("<p>%s</p>" % prose(k * 100 + j, 90) for j in range(12))
            z.writestr("OEBPS/Text/c%d.xhtml" % k, page("Chapter %d" % k, body), compress_type=zipfile.ZIP_DEFLATED)
        z.writestr("OEBPS/content.opf", opf("The Big Book", items, ["c%d" % k for k in range(1, n + 1)]),
                   compress_type=zipfile.ZIP_DEFLATED)

# A made-up release note as DOS text: box art in double, single and mixed
# frames, half blocks and shades, a tab, CR LF line ends and DOS's end
# mark.  WAVES.TXT: the blocks DOS has not (eighths, quarters), in UTF-8.
NFO_ART = ["\u2554" + "\u2550" * 30 + "\u2557"] + [
    (l + "\u2551" + (" " + m).ljust(30) + r) for l, m, r in (
    ("", "\u2580\u2584\u2588\u258c\u2590\u2591\u2592\u2593 WAVES \u2580\u2584\u2588\u258c\u2590\u2591\u2592\u2593", "\u2551"),
    ("", "\u2552\u2550\u2555 \u2553\u2500\u2556 \u250c\u252c\u2510 \u2564\u2565 \u2502\u2524\u2561\u2562 \u2580\u2580\u2580\u2580", "\u2551"),
    ("", "\u2558\u2550\u255b \u2559\u2500\u255c \u2514\u2534\u2518 \u2567\u2568 \u253c\u256a\u256b\u255e \u2584\u2584\u2584\u2584", "\u2551"))] + [
    "\u255a" + "\u2550" * 30 + "\u255d"]
BLOCKS = ["\u2581\u2582\u2583\u2584\u2585\u2586\u2587\u2588 \u258f\u258e\u258d\u258c\u258b\u258a\u2589 \u2594\u2595",
          "\u2596\u2597\u2598\u2599\u259a\u259b\u259c\u259d\u259e\u259f \u250f\u2501\u2513 \u256d\u2500\u256e \u2019quoted\u2019"]
NFO_TEXT = ["", "  Made-up release notes, for testing:", "\tcaf\u00e9, \u00e5\u00e4\u00f6, \u00bd \u00b0 \u00df \u03c0",
            "  Nothing here is anyone's."]

def nfo(out):
    text = "\r\n".join(NFO_ART + NFO_TEXT) + "\r\n"
    open(os.path.join(out, "WAVES.NFO"), "wb").write(text.encode("cp437") + b"\x1a")
    open(os.path.join(out, "WAVES.TXT"), "wb").write(("\n".join(BLOCKS) + "\n").encode("utf-8"))
    open(os.path.join(out, "ALL437.NFO"), "wb").write(all437())

def all437():
    """ALL437.NFO: all 256 bytes of DOS's code page 437, sixteen rows of
    sixteen.  A tab starts each row, CR LF ends it, and the end-of-file
    mark ends the file: those four have a '.' in the grid instead.  Under
    it, boxes of single, double and mixed lines whose cells touch, to see
    that the lines join."""
    rows = []
    for r in range(16):
        cells = [b if b not in (9, 10, 13, 0x1A) else 0x2E for b in range(r * 16, r * 16 + 16)]
        rows.append(b"\t%X: " % r + b" ".join(bytes([c]) for c in cells))
    rows += [b""] + [("\t    " + l).encode("cp437") for l in (
        "┌──┬──┐ ╔══╦══╗ ╒══╤══╕ ╓──╥──╖ █▀▄▌▐░▒▓",
        "│  │  │ ║  ║  ║ │  │  │ ║  ║  ║ █▀▄▌▐░▒▓",
        "├──┼──┤ ╠══╬══╣ ╞══╪══╡ ╟──╫──╢",
        "└──┴──┘ ╚══╩══╝ ╘══╧══╛ ╙──╨──╜")]
    return b"\r\n".join(rows) + b"\r\n\x1a"

def long_text(out):
    """WORDS.TXT: 2 MB of made-up prose in UTF-8, numbered paragraphs, lines
    kept at 70 letters, a few letters past ASCII."""
    lines, k = [], 0
    while sum(len(l) + 1 for l in lines) < 2 << 20:
        words = ("Paragraph %d. " % k + prose(k, 60) + " Caf\u00e9 \u00e5ngor \u2014 \u201cquiet\u201d.").split()
        line = ""
        for w in words:
            if len(line) + len(w) + 1 > 70: lines.append(line); line = ""
            line += (" " if line else "") + w
        lines += [line, ""]
        k += 1
    open(os.path.join(out, "WORDS.TXT"), "wb").write("\n".join(lines).encode("utf-8"))

def main():
    out = sys.argv[1]
    os.makedirs(out, exist_ok=True)
    good(out); plain(out); broken(out); badchap(out); missing(out); nospine(out); pdf(out); tides(out)
    pics = pictures(); wellset(out, pics); oldstyle(out, pics)
    nfo(out)
    if "--small" not in sys.argv: huge(out); scan(out); heavy(out); long_text(out)
    if "--big" in sys.argv: big(out); big_epub(out)

if __name__ == "__main__":
    main()
