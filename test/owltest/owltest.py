#!/usr/bin/env python3
"""owl in QEMU, on books made here (mkbooks.py), all at once.

    test/owltest/owltest.py [IMAGE] [--only NAME,NAME] [--shots]

Puts the small books in INVENTORY/BOOKS on a copy of the image (dist/flopos.img
unless named), the big ones on a CD and BIG.PDF (17 MB, made for the bigpdf
case and thrown away after it) on a FAT32 card, then runs each case below in its
own machine through test/bench/bench.py, which waits for owl's lines on the
serial wire.  Prints ok or FAILED a case; build/owl/CASE/serial.log keeps
what was said.  --shots adds pictures of the good book's pages (build/owl/shots).
"""
import os, re, shutil, subprocess, sys, concurrent.futures as cf

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
OUT = os.path.join(ROOT, "build", "owl")
BENCH = os.path.join(ROOT, "test", "bench", "bench.py")
NICE = ["nice", "-n", "19", "ionice", "-c3"]

OPEN = r"\[owl\] opened "
CASES = {
    # paging to the end, a bookmark, a per cent, and the place kept for next time
    "good": [r"type:owl BOOKS/Good Book.epub\n=>" + OPEN + r"BOOKS/Good Book\.epub: 6 chapters",
             r"key:right,right,right,right,right,right,right,right,right,right,right,right=>at chapter 6 of 6, line \d+ of \d+, 100%",
             r"key:b=>at chapter 6 of 6",
             r"key:home=>at chapter 1 of 6, line 1 of \d+, 0%",
             r"key:shift-b=>at chapter 6 of 6",
             r"key:g=>",
             r"type:50\n=>at chapter [3-5] of 6, line \d+ of \d+, [3-6]\d%",
             r"key:esc=>\[app\]|here> ",
             r"type:owl BOOKS/Good Book.epub\n=>" + OPEN + r".*\n\[owl\] chapter [3-5] of 6: "],
    # the inventory hands a book over, and owl hands back
    "inventory": [r"type:inventory BOOKS/MISSING.EPUB\n=>\[app\] INVENT",
                  r"key:ret=>" + OPEN + r"BOOKS/MISSING\.EPUB: 4 chapters",
                  r"key:right=>chapter 2 of 4: 1 lines",
                  r"key:right=>chapter 3 of 4: 1 lines",
                  r"key:right=>chapter 4 of 4: 4 lines",
                  r"key:esc=>\[app\] INVENT"],
    "broken": [r"type:owl BOOKS/BROKEN.EPUB\n=>would not open BOOKS/BROKEN\.EPUB: It is not a zip file"],
    "badchap": [r"type:owl BOOKS/BADCHAP.EPUB\n=>" + OPEN + r".*: 3 chapters",
                r"key:right=>chapter 2 of 3: 1 lines",
                r"key:right=>chapter 3 of 3: \d+ lines"],
    "nospine": [r"type:owl BOOKS/NOSPINE.EPUB\n=>" + OPEN + r".*: 2 chapters",
                r"key:right=>chapter 2 of 2: 4 lines"],
    # PDFs as real pages (lib/pdfdraw): the next one drawn ahead and shown
    # at once, a page that is only a picture, T to the words (headings and
    # all) and back; one in two columns; one locked with a password
    "pdf": [r"type:owl BOOKS/THREE.PDF\n=>" + OPEN + r".*: 3 chapters[\s\S]*page 1 of 3, zoom 3: drawn in \d+ ms, rough 4"
            r"[\s\S]*page 2 of 3, zoom 3: drawn ahead",
            "shot:",
            r"key:right=>page 2 of 3, zoom 3: shown at once",
            r"key:right=>page 3 of 3, zoom 3: (shown at once|drawn in)",
            "shot:",
            r"key:t=>chapter 3 of 3: 1 lines",
            r"key:left=>chapter 2 of 3: \d+ lines",
            "shot:",
            r"key:t=>page 2 of 3, zoom 3: (shown at once|drawn in)",
            r"key:esc=>here> ",
            r"type:owl CD:/TWOCOL.PDF\n=>" + OPEN + r"[\s\S]*page 1 of \d+, zoom 3: drawn in \d+ ms",
            "shot:",
            r"key:esc=>here> ",
            r"type:owl BOOKS/LOCKED.PDF\n=>would not open BOOKS/LOCKED\.PDF: It is locked with a password"],
    # zoom (+ is QEMU's "minus" on the Swedish keys, - its "slash"), the
    # arrows moving down the page and on to the next, the zoom kept for next time
    "zoom": [r"type:owl BOOKS/THREE.PDF\n=>page 1 of 3, zoom 3: drawn in",
             r"key:minus=>page 1 of 3, zoom 4: drawn in \d+ ms",
             "shot:",
             r"key:minus=>page 1 of 3, zoom 5: drawn in \d+ ms",
             r"key:down=>page 1 of 3, zoom 5: drawn in",
             "shot:",
             r"key:down,down,down,down=>at page 2 of 3, zoom 5",
             r"key:slash=>page 2 of 3, zoom 4: drawn in",
             r"key:esc=>here> ",
             r"type:owl BOOKS/THREE.PDF\n=>page 2 of 3, zoom 4: drawn in"],
    # scanned pages: JPEG pictures, gray and colour, from the CD
    "scan": [r"type:owl CD:/SCAN.PDF\n=>page 1 of 2, zoom \d+: drawn in \d+ ms, rough 0",
             "shot:",
             r"key:right=>page 2 of 2, zoom \d+: (shown at once \(drawn before\)|drawn in \d+ ms), rough 0",
             "shot:",
             r"key:minus=>page 2 of 2, zoom \d+: drawn in \d+ ms"],
    # a page slow to draw is stopped by a key, which is then done; back to
    # it, and Esc stops it again and leaves.  Run with the emulator's clock
    # kept to the wall's (--slow): left to run ahead, it finishes the page
    # in a second or two of ours, before the bench has typed the key (test
    # builds talk on the wire every second, so the bench waits its longest).
    "stop": [r"type:owl CD:/HEAVY.PDF\n=>" + OPEN,
             r"key:right=>(text column: stopped by a key|page 1 of 2, zoom 3: stopped by a key after \d+ ms)[\s\S]*page 2 of 2, zoom 3: drawn in",
             r"key:left=>at page 1 of 2",
             r"key:esc=>page 1 of 2, zoom 3: stopped by a key after \d+ ms[\s\S]*here> "],
    # a 300-page PDF from the CD: opening, paging, the end, a page by number
    "pdfbig": [r"type:owl CD:/BOOK300.PDF\n=>" + OPEN + r"CD:/BOOK300\.PDF: 300 chapters[\s\S]*page 2 of 300, zoom 3: drawn ahead",
               r"key:right=>page 2 of 300, zoom 3: shown at once",
               r"key:right,right,right,right,right=>page 7 of 300, zoom 3: drawn",
               r"key:end=>page 300 of 300, zoom 3: drawn in",
               r"key:g=>",
               r"type:150\n=>page 150 of 300, zoom 3: drawn in",
               r"key:t=>chapter 150 of 300: \d+ lines"],
    # a book set with a style sheet, from the CD: the cover owl adds first,
    # in colour; a title page; a chapter of text; pictures in grey and colour
    "wellset": [r"type:owl CD:/WELLSET.EPUB\n=>" + OPEN + r"CD:/WELLSET\.EPUB: 6 chapters[\s\S]*"
                r"picture 1: 300x450 JPEG, shown \d+x\d+ in colours, drawn",
                "shot:"] + [r"key:right=>at chapter|chapter \d of 6: first page", "shot:"] * 12 + \
                # the contents beside a page with a big heading and pictures, both moved right of it
                [r"key:c=>contents: 4 entries", r"key:home,down,down,down,ret=>contents: to chapter 5", "key:c=>", "shot:"],
    # the screen's edges, outside the window's cells, in the window's paper:
    # never the background left there in owl's colours (it sets its own)
    "edges": [r"type:owl CD:/WELLSET.EPUB\n=>picture 1: 300x450 JPEG, shown \d+x\d+ in colours, drawn", "shot:"],
    # the way converters make them: the cover in an <svg>, classes for all
    "oldstyle": [r"type:owl BOOKS/OLDSTYLE.EPUB\n=>" + OPEN + r".*: 4 chapters[\s\S]*"
                 r"picture 1: 200x300 JPEG, shown \d+x\d+ in colours, drawn",
                 "shot:",
                 r"key:right=>chapter 2 of 4: first page",
                 "shot:"],
    # a 17 MB PDF on a FAT32 card (34,000 clusters long), handed
    # over by the inventory: read where its pages are, never whole; its
    # first, middle and last page, the last as an update at the file's end rewrote it
    "bigpdf": [r"type:inventory\n=>\[inventory\] / ",
               r"key:tab=>\[inventory\] disk: / 1 things",
               r"key:ret=>" + OPEN + r".*BIG\.PDF: 160 chapters, 16434 KB[\s\S]*page 1 of 160, zoom 3: drawn in \d+ ms",
               "shot:",
               r"key:g=>",
               r"type:80\n=>page 80 of 160, zoom 3: drawn in \d+ ms",
               r"key:end=>page 160 of 160, zoom 3: drawn in \d+ ms",
               "shot:",
               r"key:t=>chapter 160 of 160: 7 lines",
               r"key:left=>chapter 159 of 160: 3 lines"],
    # a 17 MB EPUB on a FAT32 card, handed over by the inventory: its
    # table of contents read from its end, each chapter and picture where
    # it lies, never the whole
    "bigepub": [r"type:inventory\n=>\[inventory\] / ",
                r"key:tab=>\[inventory\] disk: / 1 things",
                r"key:ret=>" + OPEN + r".*BIG\.EPUB: 48 chapters, 1[67]\d\d\d KB[\s\S]*picture 1: 640x480 JPEG, shown \d+x\d+ in colours, drawn",
                "shot:",
                r"key:end=>at chapter 48 of 48, line \d+ of \d+, 100%",
                "shot:",
                r"key:g=>",
                r"type:50\n=>at chapter 2\d of 48[\s\S]*picture 1: 640x480 JPEG, shown \d+x\d+ in colours, drawn",
                "shot:"],
    # from the CD: a chapter too long to unpack, one of 2 MB, a book of stored pieces
    "cd": [r"type:owl CD:/HUGE.EPUB\n=>" + OPEN + r"CD:/HUGE\.EPUB: 3 chapters.*\n\[owl\] chapter 1 of 3: 2 lines",
           r"key:right=>chapter 2 of 3: \d{5} lines",
           r"key:end=>at chapter 3 of 3, line 1 of \d+, 100%",
           r"key:esc=>here> ",
           r"type:owl CD:/PLAIN.EPUB\n=>" + OPEN + r"CD:/PLAIN\.EPUB: 8 chapters",
           r"key:c=>contents: 9 entries",                 # toc.ncx, one entry inside another
           r"key:down,down,down,ret=>contents: to chapter 3",
           r"key:end=>at chapter 8 of 8, line \d+ of \d+, 100%"],
    # a narrow column in wide margins: the column measured and
    # fitted to the width (from the middle pages), Right turning the page;
    # its outline in the pane, each entry found its own way; the zoom down
    # to the whole page, and kept for next time
    "column": [r"type:owl CD:/TIDES.PDF\n=>" + OPEN + r"CD:/TIDES\.PDF: 6 chapters[\s\S]*"
                r"text column: (1[5-9]\d|2[0-2]\d) to (7[0-9]\d|8[0-4]\d) of 1024 across[\s\S]*page 1 of 6, zoom 3: drawn in",
                r"key:g=>",
                r"type:3\n=>page 3 of 6, zoom 3: drawn in",
                "shot:",
                r"key:right=>page 4 of 6, zoom 3: (shown at once|drawn in)",
                r"key:c=>contents: 4 entries",
                "shot:",
                r"key:up,ret=>contents: to page 3[\s\S]*page 3 of 6, zoom 3: (shown at once|drawn in)",
                r"key:c=>",
                r"key:end,ret=>contents: to page 6[\s\S]*page 6 of 6, zoom 3: (shown at once|drawn in)",
                r"key:c,up,up,up,ret=>contents: to page 2[\s\S]*page 2 of 6, zoom 3",
                r"key:c,up,ret=>contents: to page 2",       # the first entry: up goes no further
                r"key:slash=>page 2 of 6, zoom 2: drawn in",
                r"key:slash,slash=>page 2 of 6, zoom 0: drawn in",
                r"key:esc=>here> ",
                r"type:owl CD:/TIDES.PDF\n=>page 2 of 6, zoom 0: drawn in"],
    # owl alone: the chooser, a folder, a book; its contents (a nav page);
    # O back to the book's folder, up to the drives, the CD, another book;
    # Esc from the chooser back to the book; a book without contents
    # text files: DOS's box art from an .NFO (a picture of it), the blocks
    # DOS has not from a UTF-8 .TXT; then a 2 MB text from the CD, in parts
    # of 96 KB: paged, its end, a per cent, a bookmark, its place kept
    "nfo": [r"type:owl BOOKS/WAVES.NFO\n=>\[owl\] text: DOS \(code page 437\), 1 parts, widest line 37\s+\[owl\] opened BOOKS/WAVES\.NFO",
            "shot:",
            r"key:esc=>here> ",
            r"type:owl BOOKS/WAVES.TXT\n=>\[owl\] text: UTF-8, 1 parts",
            "shot:",
            # all 256 of DOS's signs, in each of the four faces: the easy one,
            # then (squint) the large and small at double size, the fine one
            r"key:esc=>here> ",
            r"type:owl ALL437.NFO\n=>\[owl\] text: DOS \(code page 437\), 1 parts, widest line \d+\s",
            "shot:",
            r"key:esc=>here> ",
            r"type:squint\n=>\d+ by \d+ now",
            r"type:owl ALL437.NFO\n=>\[owl\] chapter 1 of 1: first page",
            "shot:",
            r"key:esc=>here> ",
            r"type:squint\n=>\d+ by \d+ now",
            r"type:owl ALL437.NFO\n=>\[owl\] chapter 1 of 1: first page",
            "shot:",
            r"key:esc=>here> ",
            r"type:squint\n=>\d+ by \d+ now",
            r"type:owl ALL437.NFO\n=>\[owl\] chapter 1 of 1: first page",
            "shot:"],
    "words": [r"type:owl CD:/WORDS.TXT\n=>\[owl\] text: UTF-8, 22 parts[\s\S]*" + OPEN + r"CD:/WORDS\.TXT: 22 chapters",
              "shot:",
              r"key:right,right,right=>at chapter 1 of 22, line \d+ of \d+, 0%",
              r"key:end=>at chapter 22 of 22, line \d+ of \d+, 100%",
              r"key:left=>at chapter 22 of 22",
              r"key:g=>",
              r"type:50\n=>at chapter 1[01] of 22, line \d+ of \d+, (49|50)%",
              "shot:",
              r"key:right,right=>at chapter 1[01] of 22",
              r"key:b=>at chapter 1[01] of 22",
              r"key:home=>at chapter 1 of 22, line 1 of \d+, 0%",
              r"key:shift-b=>at chapter 1[01] of 22",
              r"key:esc=>here> ",
              r"type:owl CD:/WORDS.TXT\n=>" + OPEN + r".*\n\[owl\] chapter 1[01] of 22: "],
    # scribe keeps a text as it came: an .NFO and a UTF-8 .TXT saved
    # unchanged, and one with a letter typed at its start, compared byte
    # for byte afterwards (KEEP); 2 MB is too long, so read-only; the
    # inventory hands an .NFO to owl
    "scribe": [r"type:scribe BOOKS/WAVES.NFO\n=>\[scribe\] opened BOOKS/WAVES\.NFO: \d+ letters, DOS \(code page 437\)\s",
               "shot:",
               r"key:ctrl-s=>\[scribe\] saved BOOKS/WAVES\.NFO",
               r"key:esc=>here> ",
               r"type:scribe BOOKS/WAVES.TXT\n=>\[scribe\] opened BOOKS/WAVES\.TXT: \d+ letters, UTF-8\s",
               "shot:",
               r"key:ctrl-s=>\[scribe\] saved BOOKS/WAVES\.TXT",
               r"key:esc=>here> ",
               r"type:scribe ALL437.NFO\n=>\[scribe\] opened ALL437\.NFO: \d+ letters, DOS \(code page 437\)\s",
               "shot:",
               r"key:ctrl-s=>\[scribe\] saved ALL437\.NFO",
               r"key:esc=>here> ",
               r"type:scribe EDIT.NFO\n=>\[scribe\] opened EDIT\.NFO: \d+ letters, DOS",
               r"key:shift-x,ctrl-s=>\[scribe\] saved EDIT\.NFO",
               r"key:esc=>here> ",
               r"type:scribe CD:/WORDS.TXT\n=>\[scribe\] opened CD:/WORDS\.TXT: (79999|80000) letters, UTF-8, read-only",
               r"key:esc=>here> ",
               r"type:inventory BOOKS/WAVES.NFO\n=>\[app\] INVENT",
               r"key:ret=>" + OPEN + r"BOOKS/WAVES\.NFO",
               r"key:esc=>\[app\] INVENT"],
    "picker": [r"type:owl\n=>\[owl\] pick: FDD at /: 1 things",
               "shot:",
               r"key:ret=>pick: FDD at /BOOKS: 10 things",
               r"key:down,down,ret=>" + OPEN + r"BOOKS/Good Book\.epub: 6 chapters",
               r"key:c=>contents: 5 entries",
               r"key:down,down,ret=>contents: to chapter 4",
               r"key:o=>pick: FDD at /BOOKS: 10 things",
               r"key:backspace=>pick: FDD at /: 1 things",
               r"key:left=>pick: drives at /: 2 things",
               "shot:",
               r"key:down,ret=>pick: CD at /CD:: 9 things",
               r"key:down,down,down,ret=>" + OPEN + r"CD:/PLAIN\.EPUB: 8 chapters",
               r"key:o=>pick: CD at /CD:: 9 things",
               r"key:esc,right=>at chapter 1 of 8, line \d+ of \d+",
               r"key:o,backspace,up,ret,ret,down,down,down,down,down,ret=>" + OPEN + r"BOOKS/NOSPINE\.EPUB: 2 chapters",
               r"key:c=>contents: 0 entries",
               r"key:down,ret=>contents: to chapter 2",
               r"key:esc=>here> "],
}

def card(books, name):
    """A 48 MB card, one FAT32 partition with half-KB clusters (what
    DECREASEMEHERE makes on a card up to 260 MB), the book `name` in its
    INVENTORY; the book itself then deleted."""
    img, big = os.path.join(OUT, "card-%s.img" % name), os.path.join(books, name)
    env = dict(os.environ, MTOOLS_SKIP_CHECK="1")
    with open(img, "wb") as f: f.truncate(48 << 20)
    subprocess.run(["sfdisk", "-q", img], input=b"label: dos\nstart=2048, type=c\n", check=True)
    subprocess.run(["mkfs.fat", "-F", "32", "-s", "1", "-n", "CARD", "--offset", "2048", img, str((48 * 2048 - 2048) // 2)],
                   check=True, stdout=subprocess.DEVNULL)
    subprocess.run(["mmd", "-i", img + "@@1M", "::INVENTORY"], check=True, env=env)
    subprocess.run(["mcopy", "-i", img + "@@1M", big, "::INVENTORY/" + name], check=True, env=env)
    os.remove(big)
    return img

def image(src, big=False):
    books = os.path.join(OUT, "books")
    shutil.rmtree(books, ignore_errors=True)            # no book left over from an older run
    subprocess.run([sys.executable, "-I", os.path.join(HERE, "mkbooks.py"), books] + (["--big"] if big else []), check=True)
    hd = {c: card(books, b) for c, b in (("bigpdf", "BIG.PDF"), ("bigepub", "BIG.EPUB")) if big}
    img = os.path.join(OUT, "flopos.img")
    shutil.copyfile(src, img)
    env = dict(os.environ, MTOOLS_SKIP_CHECK="1")
    # the web browser is not wanted here, and its room is the books'
    subprocess.run(["mdel", "-i", img, "::BROWZER.APP"], check=True, env=env)
    subprocess.run(["mmd", "-i", img, "::INVENT~1/BOOKS"], check=True, env=env)
    cd = os.path.join(OUT, "cd")
    shutil.rmtree(cd, ignore_errors=True); os.makedirs(cd)
    pdfs = os.path.join(OUT, "pdfs")                    # the PDF library's own test files
    if not os.path.exists(os.path.join(pdfs, "book300.pdf")):
        subprocess.run([sys.executable, "-I", os.path.join(ROOT, "test", "pdftest", "mkpdfs.py"), pdfs], check=True,
                       stdout=subprocess.DEVNULL)
    for a, b in (("twocol.pdf", "TWOCOL.PDF"), ("locked-aes-256.pdf", "LOCKED.PDF"), ("book300.pdf", "BOOK300.PDF")):
        shutil.copyfile(os.path.join(pdfs, a), os.path.join(books, b))
    for f in sorted(os.listdir(books)):
        if f == "ALL437.NFO": continue             # the kept images' only (ROOT_FILES)
        if f in ("HUGE.EPUB", "PLAIN.EPUB", "WELLSET.EPUB", "TIDES.PDF", "TWOCOL.PDF", "BOOK300.PDF", "SCAN.PDF", "HEAVY.PDF", "WORDS.TXT"): shutil.copyfile(os.path.join(books, f), os.path.join(cd, f))
        else: subprocess.run(["mcopy", "-i", img, os.path.join(books, f), "::INVENT~1/BOOKS/" + f], check=True, env=env)
    iso = os.path.join(OUT, "books.iso")
    subprocess.run(["genisoimage", "-quiet", "-J", "-r", "-o", iso, cd], check=True)
    return img, iso, hd

def edges(out):
    """The columns at each side of the shot outside the window (and its
    shadow): one colour each, top to bottom."""
    from PIL import Image
    shot = [f for f in os.listdir(out) if f.startswith("shot") and f.endswith(".png")]
    if not shot: return ["no shot"]
    im = Image.open(os.path.join(out, shot[0])).convert("RGB")
    w, h = im.size
    odd = [x for x in (0, 1, 2, w - 3, w - 2, w - 1) if len(set(im.getpixel((x, y)) for y in range(h))) > 1]
    return ["the screen's edge has colours in columns %s" % odd] if odd else []

# Cases whose files are looked at afterwards: their own copy of the image,
# kept, and each (inventory path, what it must hold) compared.
def kept_scribe(books):
    nfo = open(os.path.join(books, "WAVES.NFO"), "rb").read()
    return {"BOOKS/WAVES.NFO": nfo, "BOOKS/WAVES.TXT": open(os.path.join(books, "WAVES.TXT"), "rb").read(),
            "EDIT.NFO": b"X" + nfo, "ALL437.NFO": open(os.path.join(books, "ALL437.NFO"), "rb").read()}
KEEP = {"scribe": kept_scribe, "nfo": lambda books: {}}
ROOT_FILES = (("WAVES.NFO", "EDIT.NFO"), ("ALL437.NFO", "ALL437.NFO"))   # into a kept image's inventory, not BOOKS

def run(name, img, iso, hd, shots):
    out = os.path.join(OUT, name)
    env = dict(os.environ, MTOOLS_SKIP_CHECK="1")
    if name in KEEP:
        own = os.path.join(OUT, name + ".img")
        shutil.copyfile(img, own)
        for a, b in ROOT_FILES:
            subprocess.run(["mcopy", "-i", own, os.path.join(OUT, "books", a), "::INVENT~1/" + b], check=True, env=env)
        img = own
    steps = [s for s in CASES[name] if shots or s != "shot:" or name == "edges"]
    if shots and name == "good":
        steps[1:1] = ["shot:"]
        steps.insert(3, "shot:")
    cmd = NICE + [sys.executable, "-I", BENCH, img, out] + steps + (["--cd", iso] if name in ("cd", "pdfbig", "scan", "stop", "wellset", "edges", "picker", "pdf", "column", "words", "scribe") else []) + \
          (["--hd", hd[name]] if name in hd else []) + \
          (["--slow"] if name == "stop" else []) + (["--keep"] if name in KEEP else []) + \
          ["--netdev", "socket,id=n0,udp=127.0.0.1:9,localaddr=127.0.0.1:0"]
    r = subprocess.run(cmd, capture_output=True, text=True)
    lines = r.stdout.splitlines()
    bad = [l for l in lines if l.startswith("FAILED")] or ([] if r.returncode == 0 else ["exit %d: %s" % (r.returncode, r.stderr[-300:])])
    if not any(l.startswith("ok") for l in lines): bad = bad or ["nothing passed"]
    if name in KEEP and not bad:
        for path, want in KEEP[name](os.path.join(OUT, "books")).items():
            got = subprocess.run(["mtype", "-i", img, "::INVENT~1/" + path.replace("/", "/")], capture_output=True, env=env).stdout
            if got != want: bad.append("%s is not as it should be (%d bytes, %d wanted)" % (path, len(got), len(want)))
    if name == "edges" and not bad: bad = edges(out)
    times = re.findall(r"\[owl\] (?:opened .*|chapter \d+ of \d+: \d+ lines, \d+ KB of text, \d+ ms|chapter \d+ of \d+: first page in \d+ ms"
                       r"|text column: .*|page \d+ of \d+, zoom \d+: (?:drawn|stopped).*)", open(os.path.join(out, "serial.log"), encoding="latin-1").read()) \
        if os.path.exists(os.path.join(out, "serial.log")) else []
    return name, bad, times, [l for l in lines if l.startswith("shot")]

def main():
    args = sys.argv[1:]
    only = args[args.index("--only") + 1].split(",") if "--only" in args else list(CASES)
    src = next((a for a in args if a.endswith(".img")), os.path.join(ROOT, "dist", "flopos.img"))
    os.makedirs(OUT, exist_ok=True)
    img, iso, hd = image(src, "bigpdf" in only or "bigepub" in only)
    failed = 0
    with cf.ThreadPoolExecutor(8) as ex:
        for name, bad, times, shots in ex.map(lambda n: run(n, img, iso, hd, "--shots" in args), only):
            failed += bool(bad)
            print(("FAILED  %s\n        %s" % (name, "\n        ".join(bad))) if bad else "ok      %s" % name)
            for t in times: print("        " + t)
            for s in shots: print("        " + s)
    for f in hd.values(): os.remove(f)                  # 48 MB each: not kept
    sys.exit(1 if failed else 0)

if __name__ == "__main__":
    main()
