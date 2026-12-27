#!/usr/bin/env python3
"""Feed FLOPOS's readers garbage on this PC (see fuzz.c).

    test/fuzz/fuzz.py [TARGET ...] [--runs N] [--seed S] [--slow SECS]

Builds each target into build/fuzz with the compiler's memory checker,
makes or finds its inputs, and gives it N damaged ones (20000 unless
told).  Prints ok or FAILED for each; an input that broke something is
kept in build/fuzz/finds, and `build/fuzz/TARGET --one FILE MODE` (the mode
is in the file's name) shows it again.  --slow: an input taking longer
than SECS (default 20) is a hang.

Inputs: songs from ~/.cache/flopos-songs (test/audiotest/fetch.py),
recordings from ~/.cache/flopos-fuzz/audio (the first 96 KB of any mp3,
ogg or flac will do; they are never kept here).  The rest are made.
"""
import argparse, os, random, struct, subprocess, sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
OUT = os.path.join(ROOT, "build", "fuzz")
FINDS = os.path.join(OUT, "finds")
HOME = os.path.expanduser("~/.cache")
CC = ["gcc", "-O1", "-g", "-fno-omit-frame-pointer", "-fsanitize=address,undefined",
      # Wrapping arithmetic is everywhere in decoders and is not what this hunts.
      "-fno-sanitize=signed-integer-overflow,shift,float-cast-overflow",
      "-fno-sanitize-recover=undefined", "-w"]
LIB = ["src/apps/lib/audio", "src/apps/lib/dsp", "src/apps/lib/bits"]

def sh(*cmd, cwd=None):
    subprocess.run(cmd, check=True, cwd=cwd, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)

def files(*names): return [os.path.join(ROOT, n) for n in names]
def glob(d, ext=".c"): return sorted(os.path.join(ROOT, d, f) for f in os.listdir(os.path.join(ROOT, d)) if f.endswith(ext))

# ---- inputs that are made here ---------------------------------------------
def seeds_x509(d):
    """An authority, one below it, and sites' certificates of each kind,
    as chains; and the authority as the roots file."""
    if os.path.exists(os.path.join(d, "roots.dat")): return
    os.makedirs(d, exist_ok=True)
    ext = os.path.join(d, "ext.cnf")
    open(ext, "w").write(
        "[ca]\nbasicConstraints=critical,CA:TRUE\nkeyUsage=critical,keyCertSign,cRLSign\n"
        "[mid]\nbasicConstraints=critical,CA:TRUE,pathlen:0\nkeyUsage=critical,keyCertSign\n"
        "nameConstraints=permitted;DNS:.test\n"
        "[leaf]\nbasicConstraints=CA:FALSE\nsubjectAltName=DNS:fuzz.test,DNS:*.fuzz.test,IP:10.0.2.2\n"
        "extendedKeyUsage=serverAuth\nkeyUsage=critical,digitalSignature\n")
    o = lambda *a: sh("openssl", *a, cwd=d)
    o("req", "-x509", "-newkey", "rsa:2048", "-nodes", "-keyout", "ca.key", "-out", "ca.pem", "-days", "3650",
      "-subj", "/O=FLOPOS fuzz/CN=root", "-addext", "keyUsage=critical,keyCertSign")
    o("ecparam", "-name", "prime256v1", "-genkey", "-noout", "-out", "mid.key")
    o("req", "-new", "-key", "mid.key", "-out", "mid.csr", "-subj", "/O=FLOPOS fuzz/CN=mid")
    o("x509", "-req", "-in", "mid.csr", "-CA", "ca.pem", "-CAkey", "ca.key", "-CAcreateserial", "-out", "mid.pem",
      "-days", "3650", "-extfile", "ext.cnf", "-extensions", "mid", "-sha384")
    keys = {"rsa": ["genrsa", "-out", "rsa.key", "2048"],
            "p256": ["ecparam", "-name", "prime256v1", "-genkey", "-noout", "-out", "p256.key"],
            "p384": ["ecparam", "-name", "secp384r1", "-genkey", "-noout", "-out", "p384.key"]}
    der = lambda pem: subprocess.run(["openssl", "x509", "-in", pem, "-outform", "DER"], cwd=d, check=True,
                                     capture_output=True).stdout
    rnd = random.Random(1)
    n = 0
    for k, make in keys.items():
        o(*make)
        o("req", "-new", "-key", k + ".key", "-out", k + ".csr", "-subj", "/CN=fuzz.test")
        for signer, extra in (("mid", []), ("ca", []), ("ca", ["-sigopt", "rsa_padding_mode:pss", "-sigopt", "rsa_pss_saltlen:32", "-sha256"])):
            o("x509", "-req", "-in", k + ".csr", "-CA", signer + ".pem", "-CAkey", signer + ".key", "-CAcreateserial",
              "-out", "leaf.pem", "-days", "365", "-extfile", "ext.cnf", "-extensions", "leaf", *extra)
            chain = [der("leaf.pem")] + ([der("mid.pem")] if signer == "mid" else [])
            if n % 3 == 0: chain.append(der("ca.pem"))          # some sites send the root too
            chain.append(bytes(rnd.getrandbits(8) for _ in range((256, 72, 104)[n % 3])))   # a signature
            open(os.path.join(d, "chain%d.bin" % n), "wb").write(b"".join(struct.pack(">H", len(c)) + c for c in chain))
            n += 1
    sh(sys.executable, "-I", os.path.join(ROOT, "tools", "build", "mkroots.py"), "ca.pem", "roots.dat", cwd=d)
    for f in os.listdir(d):
        if not (f.startswith("chain") or f == "roots.dat"): os.remove(os.path.join(d, f))
    os.makedirs(os.path.join(d, "in"), exist_ok=True)
    for f in os.listdir(d):
        if f.startswith("chain"): os.rename(os.path.join(d, f), os.path.join(d, "in", f))

def seeds_owl(d):
    """Books from test/owltest/mkbooks.py (not the huge one), the good one again
    with every piece stored, and its chapters' XHTML on their own."""
    import zipfile
    if os.path.isdir(d) and os.listdir(d): return
    books = os.path.join(OUT, "made", "owl-books")
    sh(sys.executable, "-I", os.path.join(ROOT, "test", "owltest", "mkbooks.py"), books, "--small")
    os.makedirs(d, exist_ok=True)
    for f in os.listdir(books):
        if f.lower().endswith(".epub") and os.path.getsize(os.path.join(books, f)) <= 64 * 1024:
            open(os.path.join(d, f.replace(" ", "_")), "wb").write(open(os.path.join(books, f), "rb").read())
    with zipfile.ZipFile(os.path.join(books, "Good Book.epub")) as z:
        with zipfile.ZipFile(os.path.join(d, "stored.epub"), "w") as s:
            for i in z.infolist():
                s.writestr(i.filename, z.read(i.filename), compress_type=zipfile.ZIP_STORED)
                if i.filename.endswith(".xhtml"):
                    open(os.path.join(d, "x-" + os.path.basename(i.filename)), "wb").write(z.read(i.filename))

def seeds_browzer(d):
    """What web servers say: pages with everything browzer reads in them,
    redirects, cookies, a radio stream, a song, and JSON."""
    if os.path.isdir(d) and os.listdir(d): return
    os.makedirs(d, exist_ok=True)
    def resp(name, body, ctype="text/html; charset=utf-8", status="200 OK", extra=""):
        if isinstance(body, str): body = body.encode("utf-8")
        head = "HTTP/1.1 %s\r\nServer: fuzz\r\nContent-Type: %s\r\n%sContent-Length: %d\r\nConnection: close\r\n\r\n" % (
            status, ctype, extra, len(body))
        open(os.path.join(d, name), "wb").write(head.encode() + body)
    page = """<!DOCTYPE html><html lang="sv"><head><meta charset="utf-8"><title>A page &amp; its title</title>
<meta http-equiv="refresh" content="30; url=/again"><style>p { color: red }</style>
<link rel="preconnect" href="http://radio-browser.fuzz.test" /><script>var x = "<p>not a tag</p>";</script></head>
<body><h1>Heading one</h1><h2>Räksmörgås &aring;&auml;&ouml; &#229; &#xE5; &quot;quoted&quot; &lt;tag&gt; &nbsp; &copy; &unknown; &#99999999;</h2>
<p>A paragraph with a <a href="/next?a=1&amp;b=2">link</a>, <b>bold</b>, <i>italic</i>, <u>underlined</u>,
<kbd>Ctrl</kbd>+<kbd>S</kbd> and <code>http://fuzz.test/listen/radio.mp3</code> and a word that is far too long to fit:
aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa.</p>
<ul><li>one<ul><li>nested <a href="http://other.test:8080/x/../y/./z?q#frag">far link</a></li></ul></li><li>two</li></ul>
<ol><li>first</li><li>second</li></ol><hr><pre>  kept   as
   written</pre><blockquote>quoted</blockquote>
<table><tr><th>a</th><th>b</th></tr><tr><td>1</td><td><a href="relative/page.html">2</a></td></tr></table>
<img src="/art.jpg" alt="a picture"><img src="x.png"><svg><path d="M0 0"/></svg><template><p>hidden</p></template>
<form action="/search" method="post"><input type="text" name="q" value="hello" size="20" maxlength="40">
<input type="password" name="p"><input type="hidden" name="h" value="1"><input type="checkbox" name="c" checked>
<input type="radio" name="r" value="a" checked><input type="radio" name="r" value="b">
<select name="s"><option value="1">One</option><option value="2" selected>Two</option><option>Three</option></select>
<textarea name="t" rows="3" cols="30">some
text</textarea><button type="submit" name="go" value="1">Go</button><input type="submit" value="Send"></form>
<form action="get.cgi"><input name="only"></form>
<iframe src="/frame.html"></iframe><frame src="/f2.html"><noscript><meta http-equiv="refresh" content="0; url=/plain"></noscript>
<div data-stations="[{&quot;id&quot;:1,&quot;name&quot;:&quot;Live&quot;,&quot;stream&quot;:&quot;/sc/stream/1/&quot;}]"></div>
<div data-show="{&quot;url&quot;:&quot;http:\\/\\/fuzz.test\\/Flashback\\/170.mp3&quot;}"></div>
<a href="/m/215671.xm">a song</a> <a href="stream.pls">a list</a> <a href="mailto:x@y.z">mail</a> <a>no address</a>
<p>שלום 世界 😀 end</p></body></html>"""
    resp("page.bin", page)
    resp("small.bin", "<title>t</title><p>Just <a href='/a'>one</a> link.</p>")
    # Audit part 3: lists in cells narrower than they are, a form whose
    # values grow sixfold when sent, links with spaces and line ends in
    # them, a relative redirect, a plain page setting a Secure cookie, and
    # selectors that would try every way there is.
    cells = "".join("<td><select name=s%d><option>a long choice %d</option><option>b</option></select></td>" % (i, i) for i in range(12))
    resp("narrow.bin", "<title>n</title><table><tr>" + cells + "</tr></table><fl-tab><fl-tr><fl-td tx=0 tw=2><select name=f>"
         "<option>forged</option></select><input name=q><input type=checkbox name=c></fl-td></fl-tr></fl-tab>")
    resp("bigform.bin", "<title>f</title><form method=post action=/x>" + "".join('<input type=hidden name=h%d value="%s">' % (i, "&#10;" * 9000)
         for i in range(8)) + "<input type=submit value=Go></form>")
    resp("oddlinks.bin", '<title>o</title><a href="/a b\r\nX-Evil: 1">one</a> <a href="http://h\r\nost/x">two</a> '
         '<a href="http://h:99999999999/">three</a> <a href="/\u00e5\u00e4\u00f6?q=\u00e5 \u00e4">four</a> <a href="//' + "x" * 80 + '/">five</a>'
         '<meta http-equiv="refresh" content="0; url=/a b\n?c=d">')
    resp("relmove.bin", "moved", status="302 Found", extra="Location: next/page?x=1\r\nSet-Cookie: s=1; Secure\r\n")
    resp("longlinks.bin", "<title>l</title>" + "".join('<a href="/%s">%d</a> ' % ("y" * (37 * i % 1100), i) for i in range(700)) +
         "<p>http://fuzz.test/" + "z" * 1500 + " end</p>")
    resp("cookies.bin", "<title>c</title>", extra="Set-Cookie: a=1; Domain=co.uk\r\nSet-Cookie: b=2; Domain=.Com.AU\r\n"
         "Set-Cookie: c=3; Domain=dn.se\r\nSet-Cookie: d=4; Secure\r\n")
    resp("post307.bin", "again", status="307 Temporary Redirect", extra="Location: http://fuzz.test/plain\r\n")
    resp("hardcss.bin", "<title>c</title><style>x ~ a ~ a ~ a ~ a ~ a ~ a ~ a { color: red } x a a a a a a b { color: red } "
         "/* open comment {</style>" + "<a>a</a>" * 300 + "<div>" * 120 + "<b>deep</b>" + "</div>" * 120)
    # HLS: every request answered alike, so a playlist's segments are the
    # playlist again, or the transport packets below
    resp("hls-master.bin", "#EXTM3U\n#EXT-X-STREAM-INF:BANDWIDTH=64000\nlo.m3u8\n#EXT-X-STREAM-INF:BANDWIDTH=999999999999\nhi.m3u8\n",
         ctype="application/vnd.apple.mpegurl")
    resp("hls-live.bin", "#EXTM3U\n#EXT-X-TARGETDURATION:2\n#EXT-X-MEDIA-SEQUENCE:4294967290\n" +
         "".join("#EXTINF:2.0,\nseg%d.ts\n" % i for i in range(8)), ctype="application/vnd.apple.mpegurl")
    ts = b"".join(bytes([0x47, 0x41 if i == 0 else 0x01, 0x01, 0x10 | (i & 15)]) +
                  ((b"\x00\x00\x01\xc0\x00\x00\x80\x80\x05\x21\x00\x01\x00\x01" if i == 0 else b"") +
                   b"\xff\xfb\x90\x44" + bytes(range(256)) * 2)[:184] for i in range(12))
    resp("hls-ts.bin", ts, ctype="video/mp2t")
    # Several answers in one (browzer.c's NEXT): a playlist, then what it names.
    def answers(name, *parts):
        out = []
        for body, ctype in parts:
            if isinstance(body, str): body = body.encode()
            out.append(("HTTP/1.1 200 OK\r\nContent-Type: %s\r\nContent-Length: %d\r\n\r\n" % (ctype, len(body))).encode() + body)
        open(os.path.join(d, name), "wb").write(b"\0\0NEXT\0\0".join(out))
    def xor_seal(b, key, iv):               # what browzer.c's pretend crypt_cbc undoes
        b = b + bytes([16 - len(b) % 16]) * (16 - len(b) % 16)
        return bytes(x ^ key[i & 15] ^ iv[i & 15] for i, x in enumerate(b))
    pl, key = "application/vnd.apple.mpegurl", bytes(range(16))
    answers("hls-aes.bin", ("#EXTM3U\n#EXT-X-TARGETDURATION:2\n#EXT-X-MEDIA-SEQUENCE:7\n"
                            "#EXT-X-KEY:METHOD=AES-128,URI=\"k\"\n#EXTINF:2,\na.ts\n#EXT-X-ENDLIST\n", pl),
            (key, "application/octet-stream"), (xor_seal(ts, key, (7).to_bytes(16, "big")), "video/mp2t"))
    mp4 = os.path.expanduser("~/.cache/flopos-fuzz/audio/hls-aac.mp4")   # made by test/bench/site.py
    if os.path.exists(mp4):
        b, i, init, piece = open(mp4, "rb").read(), 0, b"", b""
        while i + 8 <= len(b):
            n = struct.unpack(">I", b[i:i + 4])[0] or len(b) - i
            if b[i + 4:i + 8] in (b"ftyp", b"moov"): init += b[i:i + n]
            elif b[i + 4:i + 8] in (b"moof", b"mdat") and len(piece) < 20000: piece += b[i:i + n]
            i += n
        answers("hls-mp4.bin", ("#EXTM3U\n#EXT-X-TARGETDURATION:2\n#EXT-X-MAP:URI=\"i.mp4\"\n#EXTINF:2,\na.m4s\n"
                                "#EXTINF:2,\nb.m4s\n#EXT-X-ENDLIST\n", pl), (init, "video/mp4"), (piece, "video/iso.segment"))
        iv = bytes(range(16, 32))
        answers("hls-mp4aes.bin", ("#EXTM3U\n#EXT-X-TARGETDURATION:2\n#EXT-X-KEY:METHOD=AES-128,URI=\"k\",IV=0x101112131415161718191A1B1C1D1E1F\n"
                                   "#EXT-X-MAP:URI=\"i.mp4\",BYTERANGE=\"%d@0\"\n#EXTINF:2,\na.m4s\n#EXT-X-ENDLIST\n" % len(init), pl),
                (key, "application/octet-stream"), (xor_seal(init, key, iv), "video/mp4"), (xor_seal(piece, key, iv), "video/iso.segment"))
    # A page and its pictures, each on its own connection: a PNG, a GIF, a JPEG.
    pics = os.path.join(OUT, "made")
    seeds_png(os.path.join(pics, "png")); seeds_gif(os.path.join(pics, "gif")); seeds_jpeg(os.path.join(pics, "jpeg"))
    pic = lambda *n: open(os.path.join(pics, *n), "rb").read()
    answers("pics.bin", ("<title>pictures</title><p>Three:</p><img src=a.png><img src=b.gif><img src=c.jpg alt=last>", "text/html"),
            (pic("png", "glass.png"), "image/png"), (pic("gif", "clear.gif"), "image/gif"), (pic("jpeg", "b1.jpg"), "image/jpeg"))
    answers("pics2.bin", ("<title>pictures</title><img src=a.png><img src=b.gif>", "text/html"),
            (pic("png", "laced.png"), "image/png"), (pic("gif", "own.gif"), "image/gif"))
    resp("text.bin", "plain text\nwith lines\n\tand tabs\n" * 20, ctype="text/plain")
    resp("moved.bin", "<a href='/new'>moved</a>", status="302 Found",
         extra="Location: /new/place?x=1\r\nSet-Cookie: sid=abc123; Path=/; HttpOnly\r\nSet-Cookie: big=%s; Max-Age=60\r\n" % ("v" * 300))
    resp("cookie.bin", page[:900], extra="Set-Cookie: a=1; Domain=fuzz.test; Path=/; Expires=Wed, 01 Jan 2031 00:00:00 GMT\r\n"
         "Set-Cookie: b=2\r\nSet-Cookie: gone=; Max-Age=0\r\n")
    resp("json.bin", '{"station":{"name":"Chiptune","listen_url":"http:\\/\\/fuzz.test\\/listen\\/radio.mp3","mounts":'
         '[{"url":"http://fuzz.test/a.mp3","bitrate":128},{"url":"http://fuzz.test/b.aac"}]},"now_playing":{"song":{"title":"x"}}}',
         ctype="application/json")
    resp("rb.bin", '[{"name":"Radio 103FM","url_resolved":"http://fuzz.test/103.mp3","codec":"MP3","bitrate":128,"votes":5},'
         '{"name":"\u05d2\u05dc\u05d2\u05dc\u05e6 Glglz","url":"http://fuzz.test/g.aac","codec":"AAC+","bitrate":64}]', ctype="application/json")
    resp("pls.bin", "[playlist]\nNumberOfEntries=2\nFile1=http://fuzz.test/one.mp3\nTitle1=One\nFile2=http://fuzz.test/two.ogg\n", ctype="audio/x-scpls")
    resp("m3u.bin", "#EXTM3U\n#EXTINF:-1,Station\nhttp://fuzz.test/stream\n", ctype="audio/x-mpegurl")
    # A radio stream and downloads, from whatever recordings and songs there are.
    audio = os.path.join(HOME, "flopos-fuzz", "audio")
    n = 0
    for f in sorted(os.listdir(audio)) if os.path.isdir(audio) else []:
        b = open(os.path.join(audio, f), "rb").read()[:40000]
        ct = {"mp3": "audio/mpeg", "ogg": "application/ogg", "flac": "audio/flac", "aac": "audio/aacp", "wav": "audio/wav"}.get(f.rsplit(".", 1)[-1])
        if not ct or n >= 20: continue
        if f.endswith("mp3") and n % 2 == 0:         # as a station sends it, with titles let in
            out = bytearray()
            for at in range(0, len(b), 8192):
                t = b"StreamTitle='Artist - Song %d';" % at
                t += b"\0" * (-len(t) % 16)
                out += b[at:at + 8192] + bytes([len(t) // 16]) + t
            head = "ICY 200 OK\r\nicy-name: Fuzz FM\r\nicy-metaint: 8192\r\nicy-br: 128\r\nContent-Type: audio/mpeg\r\n\r\n"
            open(os.path.join(d, "icy%d.bin" % n), "wb").write(head.encode() + bytes(out))
        else:
            resp("rec%d.bin" % n, b, ctype=ct)
        n += 1
    songs = os.path.join(HOME, "flopos-songs")
    for f in sorted(os.listdir(songs))[:16] if os.path.isdir(songs) else []:
        b = open(os.path.join(songs, f), "rb").read()
        if len(b) < 60000:
            resp("song-" + f + ".bin", b, ctype="application/octet-stream",
                 extra='Content-Disposition: attachment; filename="%s"\r\nSet-Cookie: dl=1\r\n' % f)

    # Styles and scripts: the tree, the style sheets, and (when the fuzzer
    # allows the site) the door, all get pieces of this.
    css = """<html><head><title>styled</title><style>
@media (max-width: 600px) { .a { display: none } } @media screen and (min-width: 700px), print { .b { color: #f00 } }
@supports (display: grid) { .g { display: grid } } @font-face { font-family: x } @keyframes k { from { opacity: 0 } }
div > p + p ~ span.x.y#z[data-k="v"]:not(.q):nth-child(2n+1):first-child { font-weight: bold !important; margin: 0 0 0 40px }
ul li:hover a, .menu:focus-within, a::before, :is(.p, .q) > b { display: block; content: "x" }
.pop { position: fixed } .sr { position: absolute; width: 1px; clip: rect(0 0 0 0) } [hidden] { display: none }
h1 { text-align: center; text-transform: uppercase; color: rgb(10, 200, 30) } nav ul { list-style: none; padding-left: 2em }
/* a comment */ .x { color: hsl(120, 50%, 50%); color: tomato } .y { }} .broken { color: </style></head>
<body><h1 class="a b">Title</h1><div class="pop">Pop</div><nav><ul><li><a href="/">Home</a></li></ul></nav>
<p class="sr">sr</p><span class="x y" id="z" data-k="v" style="color: red; font-style: italic">styled</span>
<p hidden>gone</p><div onclick="alert(1)">click</div><button type="button" id="b">B</button>
<script>document.getElementById('b').addEventListener('click', function () { this.textContent = 'pressed'; });
var l = document.querySelectorAll('div > p, .x'); for (var i = 0; i < l.length; i++) l[i].classList.toggle('on');
fetch('/api').then(function (r) { return r.json(); }).then(function (j) { document.body.insertAdjacentHTML('beforeend', '<p>' + j.a + '</p>'); });
setTimeout(function () { document.title = 'later'; }, 10); document.write('<p>written</p>');</script>
<script src="/app.js"></script><script src="http://elsewhere.test/x.js"></script></body></html>"""
    resp("styled.http", css)

    # Tables: laid out in columns (dom.c, web.c), with everything awkward.
    rows = "".join("<tr><td>%d</td><td><a href='/r%d'>row %d</a></td><td>%s</td></tr>" % (i, i, i, "word " * (i * 7 % 40)) for i in range(60))
    resp("tables.http", """<html><head><title>tables</title><style>.h{display:none}</style></head><body>
<table><caption>c</caption><thead><tr><th>a<th>b<th colspan=999>c</tr></thead><tbody>%s</tbody></table>
<table><tr><td><table><tr><td>in<td>side</table><td>outer</table>
<table><tr><td colspan=0>x<td colspan=-3>y<td colspan=12>z<td>w</table>
<table><tr>%s</tr></table>
<table><tr><td><form><input name=a size=80><select name=s><option>1<option>2</select><textarea name=t>x</textarea><input type=checkbox name=c></form><td><h1>head</h1><p>para<ul><li>a<li>b</ul><hr><pre>pre
text</pre></table>
<table><tr><td></td><td></td></tr><tr></tr><tr><td class=h>hidden<td align=right>right<td align=center>mid</table>
<table><tr><td>%s<td>long</table>
<table><tbody><tr><td>1<td>2</tbody><tfoot><tr><td>f<td>g</tfoot></table>
</body></html>""" % (rows, "<td>c</td>" * 40, "x" * 2900))

    # A radio page: a player in an attribute, <audio>, and streams named in
    # JSON, with escapes in the names.
    resp("player.http", """<html><head><title>radio</title></head><body>
<div class="play" url="/m/1" data-stream="https://s.test/a.mp3"><div>Listen Live</div></div>
<a href="/x"><span data-audio="/in/a/link.mp3">inside a link</span></a>
<audio controls src="/a.ogg"></audio><video><source src="/v.mp4"><source src="/b.aac"></video>
<span data-src="/c.m3u8?x=1#y">c</span><span data-src="/not-sound.png">d</span>
<script type="application/json">{"ch":[{"name":"Main \\u00e5 \\"q\\" \\u","stream_url":"https:\\/\\/a.test\\/l\\/main\\/radio.mp3"},
{"title":"\\u0420\\u0430\\u0434\\u0438\\u043e","listen_url":"http://b.test:8000/stream"},{"name":"xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx","mp3":"/m.mp3"},
{"name":"left open</script><p>&larr; back &rarr; &laquo;x&raquo; &times;</p></body></html>""")

def seeds_jpeg(d):
    """Small pictures of every kind the JPEG decoder reads: baseline and
    progressive, each sampling, grey, RGB, CMYK and YCCK, restart markers,
    passes by bands and by bits, 16-bit quantisers, and one cut short."""
    if os.path.isdir(d) and os.listdir(d): return
    from PIL import Image
    os.makedirs(d, exist_ok=True)
    rnd = random.Random(5116)
    w, h = 41, 27
    im = Image.new("RGB", (w, h))
    im.putdata([((x * 6 + rnd.randrange(40)) & 255, (y * 9) & 255, ((x ^ y) * 5) & 255) for y in range(h) for x in range(w)])
    ppm = os.path.join(d, "src.ppm")
    im.save(ppm)
    for s in (0, 1, 2):
        im.save(os.path.join(d, "b%d.jpg" % s), quality=75, subsampling=s)
        im.save(os.path.join(d, "p%d.jpg" % s), quality=75, subsampling=s, progressive=True)
    im.convert("L").save(os.path.join(d, "g.jpg"), quality=75)
    im.convert("L").save(os.path.join(d, "gp.jpg"), quality=75, progressive=True)
    im.convert("CMYK").save(os.path.join(d, "cmyk.jpg"), quality=75)
    sh("convert", ppm, "-colorspace", "CMYK", "-quality", "75", os.path.join(d, "ycck.jpg"))
    scripts = {"bands": "0,1,2: 0-0, 0, 0;\n0: 1-9, 0, 0;\n0: 10-63, 0, 0;\n1: 1-63, 0, 0;\n2: 1-63, 0, 0;\n",
               "bits": "0,1,2: 0-0, 0, 2;\n0: 1-5, 0, 3;\n0: 6-63, 0, 3;\n1: 1-63, 0, 1;\n2: 1-63, 0, 1;\n"
                       "0,1,2: 0-0, 2, 1;\n0,1,2: 0-0, 1, 0;\n0: 1-63, 3, 2;\n0: 1-63, 2, 1;\n0: 1-63, 1, 0;\n"
                       "1: 1-63, 1, 0;\n2: 1-63, 1, 0;\n",
               "seq": "0;\n1;\n2;\n"}
    for name, text in scripts.items():
        open(os.path.join(d, name + ".txt"), "w").write(text)
    for name, args in (("s411", ["-sample", "4x1"]), ("s31", ["-sample", "3x1"]), ("sinv", ["-sample", "1x1,2x2,2x2"]),
                       ("rst", ["-restart", "1B"]), ("prst", ["-progressive", "-restart", "2B"]), ("q2", ["-quality", "2"]),
                       ("rgb", ["-rgb"]), ("opt", ["-optimize", "-progressive"]), ("arith", ["-arithmetic"]),
                       ("bands", ["-progressive", "-scans", os.path.join(d, "bands.txt")]),
                       ("bits", ["-progressive", "-scans", os.path.join(d, "bits.txt")]),
                       ("seq", ["-scans", os.path.join(d, "seq.txt")])):
        sh("cjpeg", *args, "-outfile", os.path.join(d, name + ".jpg"), ppm)
    b = open(os.path.join(d, "p2.jpg"), "rb").read()
    open(os.path.join(d, "cut.jpg"), "wb").write(b[:len(b) * 2 // 3])
    for f in os.listdir(d):
        if not f.endswith(".jpg"): os.remove(os.path.join(d, f))

def seeds_inflate(d):
    """The floppy's programs as the build packs them, in pieces of up to 48 KB."""
    import zlib
    os.makedirs(d, exist_ok=True)
    for p in glob("build/apps", ".app") + [os.path.join(ROOT, "build", "room.bin"), os.path.join(ROOT, "build", "kernel.bin")]:
        if not os.path.isfile(p): continue
        data = open(p, "rb").read()
        for i, at in enumerate(range(0, min(len(data), 4 << 16), 48 << 10)):
            open(os.path.join(d, "%s-%d" % (os.path.basename(p), i)), "wb").write(zlib.compress(data[at:at + (48 << 10)], 9))

def seeds_pdf(d):
    """The PDF test's own files (test/pdftest/mkpdfs.py), the 300-page book left out."""
    if os.path.isdir(d) and os.listdir(d): return
    os.makedirs(d, exist_ok=True)
    sh(sys.executable, "-I", os.path.join(ROOT, "test", "pdftest", "mkpdfs.py"), d)
    for f in os.listdir(d):
        if not f.endswith(".pdf") or f.startswith("book"): os.remove(os.path.join(d, f))

def seeds_pdfdraw(d):
    """The renderer test's drawing PDFs (test/pdfdrawtest/mkdrawpdfs.py: paths, clips,
    forms, images, every font kind) and the PDF test's, the books and the
    big canvas left out."""
    import shutil
    if os.path.isdir(d) and os.listdir(d): return
    w = d + "-work"
    os.makedirs(d, exist_ok=True)
    sh(sys.executable, os.path.join(ROOT, "test", "pdfdrawtest", "mkdrawpdfs.py"), w)
    sh(sys.executable, "-I", os.path.join(ROOT, "test", "pdftest", "mkpdfs.py"), w)
    for f in os.listdir(w):
        if f.endswith(".pdf") and not f.startswith(("book300", "canvas")): shutil.copy(os.path.join(w, f), d)
    # the same with the pages' operators left as text, where damage reaches them
    subprocess.run([sys.executable, os.path.join(ROOT, "test", "pdfdrawtest", "mkdrawpdfs.py"), w + "-plain"], check=True,
                   stdout=subprocess.DEVNULL, env=dict(os.environ, PDFDRAW_PLAIN="1"))
    for f in os.listdir(w + "-plain"):
        if f.endswith(".pdf") and f not in ("book.pdf", "canvas.pdf"): shutil.copy(os.path.join(w + "-plain", f), os.path.join(d, "plain-" + f))

def seeds_nts(d):
    """A key exchange's answer (the records a real server sends: protocol,
    cipher, eight cookies, a server and a port, the end) and a time
    server's signed answer (an identifier, then the tag and the new cookies
    it seals), whole and in variations."""
    if os.path.isdir(d) and os.listdir(d): return
    os.makedirs(d, exist_ok=True)
    rec = lambda t, body: struct.pack(">HH", t, len(body)) + body
    rnd = random.Random(8915)
    for k in range(6):
        cookies = [bytes(rnd.getrandbits(8) for _ in range((100, 104, 132, 64, 256, 300)[k])) for _ in range(8)]
        ke = rec(0x8001, b"\x00\x00") + rec(0x8004, b"\x00\x0f") + b"".join(rec(5, c) for c in cookies)
        if k & 1: ke += rec(6, b"ntp.fuzz.test") + rec(7, b"\x00\x7b")
        if k == 4: ke += rec(0x0003, b"\x00\x01")        # a warning, not critical
        ke += rec(0x8000, b"")
        hdr = bytes([0x24, 1, 0, 0xE9]) + bytes(20) + bytes(8) + bytes(8) + struct.pack(">II", 3900000000, 0)
        uid = struct.pack(">HH", 0x0104, 36) + bytes(32)
        inner = b"".join(struct.pack(">HH", 0x0204, 4 + len(c)) + c for c in cookies[:(k % 3) + 1])
        nonce = bytes(range(16))
        auth_body = struct.pack(">HH", 16, 16 + len(inner)) + nonce + bytes(16) + inner
        auth = struct.pack(">HH", 0x0404, 4 + len(auth_body)) + auth_body
        tail = struct.pack(">HH", 0x0204, 8) + b"late" if k == 5 else b""     # after the tag: not believed
        open(os.path.join(d, "nts%d.bin" % k), "wb").write(struct.pack(">H", len(ke)) + ke + hdr + uid + auth + tail)

def seeds_net(d):
    """Frames a network sends a machine that asks: an address by DHCP
    (offer, then yes), a name's answer (with a question repeated, names
    pointing back, a CNAME before the address), a web server's side of a
    TCP conversation (its SYN-ACK with options, pieces in and out of turn,
    a FIN, a reset), a ping, an ARP question, a time server's answer."""
    if os.path.isdir(d) and os.listdir(d): return
    os.makedirs(d, exist_ok=True)
    mac = bytes.fromhex("525400123456"); gw = bytes.fromhex("020000000001")
    ip = lambda s: bytes(int(x) for x in s.split("."))
    def isum(b):
        t = sum((b[i] << 8) + (b[i + 1] if i + 1 < len(b) else 0) for i in range(0, len(b), 2))
        while t >> 16: t = (t & 0xFFFF) + (t >> 16)
        return ~t & 0xFFFF
    def icmp(b): b = bytearray(b); b[2:4] = struct.pack(">H", isum(b)); return bytes(b)
    def ipv4(proto, src, dst, body):
        h = bytearray(struct.pack(">BBHHHBBH4s4s", 0x45, 0, 20 + len(body), 1, 0, 64, proto, 0, ip(src), ip(dst)))
        h[10:12] = struct.pack(">H", isum(h))
        return bytes(h) + body
    eth = lambda body, t=0x0800: mac + gw + struct.pack(">H", t) + body
    udp = lambda sp, dp, data: struct.pack(">HHHH", sp, dp, 8 + len(data), 0) + data
    frame = lambda f: struct.pack(">H", len(f)) + f
    def dhcp(kind, opts):
        b = bytearray(240); b[0] = 2; b[1] = 1; b[2] = 6; b[16:20] = ip("10.0.2.15"); b[28:34] = mac
        b[236:240] = bytes([99, 130, 83, 99])
        o = bytes([53, 1, kind]) + b"".join(bytes([c, len(v)]) + v for c, v in opts) + b"\xff"
        return eth(ipv4(17, "10.0.2.2", "255.255.255.255", udp(67, 68, bytes(b) + o)))
    opts = [(54, ip("10.0.2.2")), (1, ip("255.255.255.0")), (3, ip("10.0.2.2")), (6, ip("10.0.2.3")), (42, ip("10.0.2.4")), (12, b"x" * 30)]
    open(os.path.join(d, "dhcp.bin"), "wb").write(frame(dhcp(2, opts)) + frame(dhcp(5, opts)))
    open(os.path.join(d, "dhcp-pad.bin"), "wb").write(frame(dhcp(2, [(0, b"")] * 3 + opts)) + frame(dhcp(6, [])) + frame(dhcp(5, opts[:2])))
    name = lambda n: b"".join(bytes([len(l)]) + l.encode() for l in n.split(".")) + b"\0"
    def dns(answers, rcode=0, qd=1):
        q = name("www.fuzz.test") + struct.pack(">HH", 1, 1)
        hdr = struct.pack(">HHHHHH", 0, 0x8180 | rcode, qd, len(answers), 0, 0)
        return eth(ipv4(17, "10.0.2.3", "10.0.2.15", udp(53, 50000, hdr + q * qd + b"".join(answers))))
    rr = lambda nm, t, data: nm + struct.pack(">HHIH", t, 1, 300, len(data)) + data
    open(os.path.join(d, "dns.bin"), "wb").write(frame(dns([rr(b"\xc0\x0c", 5, name("cdn.fuzz.test")), rr(b"\xc0\x2b", 1, ip("93.184.216.34"))])) +
                                                frame(dns([rr(b"\xc0\x0c", 1, ip("1.2.3.4"))])))
    open(os.path.join(d, "dns-odd.bin"), "wb").write(frame(dns([rr(b"\xc0\x0c", 28, bytes(16)), rr(name("a.b"), 1, ip("5.6.7.8"))], qd=2)) +
                                                    frame(dns([], rcode=3)))
    def tcp(seq, ack, flags, data=b"", opts=b"", win=65535):
        hl = 20 + len(opts)
        return eth(ipv4(6, "93.184.216.34", "10.0.2.15", struct.pack(">HHIIBBHHH", 443, 50000, seq, ack, (hl // 4) << 4, flags, win, 0, 0) + opts + data))
    S, A, F, R, P = 2, 16, 1, 4, 8
    synack = tcp(1000, 0, S | A, opts=bytes([2, 4, 5, 0xb4, 1, 1, 4, 2, 1, 3, 3, 7]))
    body = bytes(range(256)) * 5
    conv = [synack, tcp(1001, 0, A | P, body[:1000]), tcp(3001, 0, A, body[:500]), tcp(2001, 0, A, body[:1000]),
            tcp(3501, 0, A | F), tcp(9000, 0, A, body[:200])]
    open(os.path.join(d, "tcp.bin"), "wb").write(b"".join(frame(f) for f in conv))
    # a server that hangs up at once, while FLOPOS is hanging up too
    open(os.path.join(d, "tcp-bye.bin"), "wb").write(frame(synack) + frame(tcp(1001, 0, A | F)) + frame(tcp(1002, 0, A)))
    # a server with no room: FLOPOS must ask now and then (zero window probe), then send when it opens
    open(os.path.join(d, "tcp-shut.bin"), "wb").write(frame(tcp(1000, 0, S | A, opts=bytes([2, 4, 5, 0xb4]), win=0)) +
                                                     frame(tcp(1001, 0, A, win=0)) + frame(tcp(1001, 0, A, win=0)) + frame(tcp(1001, 0, A, win=8192)) +
                                                     frame(tcp(1001, 0, A | P, body[:300])) + frame(tcp(1301, 0, A | F)))
    # a piece numbered half the number space away (it was read from 2 GB past the packet, 1.47.0)
    open(os.path.join(d, "tcp-wrap.bin"), "wb").write(frame(synack) + frame(tcp(1001 + (1 << 31), 0, A, body[:100])) +
                                                     frame(tcp(1001 + (1 << 31) - 30000, 0, A, body[:100])))
    open(os.path.join(d, "dns-other.bin"), "wb").write(frame(dns([rr(b"\xc0\x0c", 1, ip("6.6.6.6"))], qd=0)) +
                                                      frame(dns([rr(b"\xc0\x0c", 1, ip("1.2.3.4"))])))
    # FLOPOS sending (modes 512, 2048): a server that only acknowledges, so a lost piece shows as the same acknowledgement again
    open(os.path.join(d, "tcp-up.bin"), "wb").write(frame(synack) + frame(tcp(1001, 0, A | P, b"HTTP/1.0 100 Go on\r\n\r\n")) +
                                                   b"".join(frame(tcp(1023, 0, A)) for _ in range(40)))
    open(os.path.join(d, "tcp-rst.bin"), "wb").write(frame(synack) + frame(tcp(1001, 0, A, b"hi")) + frame(tcp(1500, 0, R)) + frame(tcp(1003, 0, R)))
    ping = eth(ipv4(1, "10.0.2.2", "10.0.2.15", icmp(bytes([8, 0, 0, 0, 0, 1, 0, 1]) + b"abcdefgh")))
    pong = eth(ipv4(1, "10.0.2.2", "10.0.2.15", icmp(bytes([0, 0, 0, 0, 0x46, 0x4c, 0, 1]) + b"abcdefgh")))
    arp = eth(struct.pack(">HHBBH6s4s6s4s", 1, 0x800, 6, 4, 1, gw, ip("10.0.2.2"), bytes(6), ip("10.0.2.15")), 0x0806)
    ntp = eth(ipv4(17, "10.0.2.3", "10.0.2.15", udp(123, 50000, bytes([0x24, 2]) + bytes(46))))
    open(os.path.join(d, "misc.bin"), "wb").write(b"".join(frame(f) for f in (arp, ping, pong, ntp)))

def seeds_meta(d):
    """Files of every kind the inventory looks inside, made here: tagged
    MP3s (ID3 v2.2-2.4, v1, Xing, VBRI), Ogg Vorbis and Opus, FLAC, WAV,
    ADTS AAC, M4A, the four trackers, PNG, GIF, BMP, JPEG, PDF and text."""
    if os.path.isdir(d) and len(os.listdir(d)) > 20: return
    os.makedirs(d, exist_ok=True)
    def put(name, b): open(os.path.join(d, name), "wb").write(b)
    ss = lambda n: bytes([(n >> 21) & 127, (n >> 14) & 127, (n >> 7) & 127, n & 127])
    def frame(ver, fid, text, enc=3):
        body = bytes([enc]) + (text.encode("utf-16") if enc == 1 else text.encode("utf-16-be") if enc == 2 else
                               text.encode("latin-1") if enc == 0 else text.encode())
        if ver == 2: return fid + len(body).to_bytes(3, "big") + body
        return fid + (ss(len(body)) if ver == 4 else len(body).to_bytes(4, "big")) + b"\0\0" + body
    def id3(ver, frames, flags=0):
        body = b"".join(frames) + bytes(64)
        return b"ID3" + bytes([ver, 0, flags]) + ss(len(body)) + body
    hdr = bytes([0xFF, 0xFB, 0x90, 0x64])                     # MPEG-1 layer III, 128 kbps, 44.1 kHz, joint stereo
    flen = 144 * 128000 // 44100
    mp3 = lambda n: (hdr + bytes(flen - 4)) * n
    xing = hdr + bytes(32) + b"Xing" + (1).to_bytes(4, "big") + (300).to_bytes(4, "big")
    xing += bytes(flen - len(xing))
    vbri = hdr + bytes(32) + b"VBRI" + bytes(6) + (99999).to_bytes(4, "big") + (500).to_bytes(4, "big")
    vbri += bytes(flen - len(vbri))
    v1 = b"TAG" + b"Old title".ljust(30) + b"Old artist".ljust(30) + b"Old album".ljust(30) + b"1987" + bytes(31)
    put("v24.mp3", id3(4, [frame(4, b"TIT2", "Smörgås"), frame(4, b"TPE1", "Band"), frame(4, b"TALB", "Disc"),
                           frame(4, b"TDRC", "2003-04-05"), frame(4, b"APIC", "x" * 3000)]) + xing + mp3(20))
    put("v23.mp3", id3(3, [frame(3, b"TIT2", "Wide", 1), frame(3, b"TPE1", "Be", 2), frame(3, b"TYER", "1999", 1),
                           frame(3, b"TLEN", "123456", 0)]) + mp3(30) + v1)
    put("v22.mp3", id3(2, [frame(2, b"TT2", "Two", 0), frame(2, b"TP1", "Pt", 0), frame(2, b"TYE", "1990", 0)]) + vbri + mp3(10))
    put("unsync.mp3", id3(3, [frame(3, b"TIT2", "ÿà", 0)], 0x80).replace(b"\xff\xe0", b"\xff\x00\xe0") + mp3(5))
    put("bare.mp3", mp3(40) + v1)
    put("mpeg2.mp2", (bytes([0xFF, 0xF4, 0x84, 0xC0]) + bytes(140)) * 20)
    def page(serial, seq, gran, packets, flags=0):
        segs, data = [], b""
        for p in packets:
            n = len(p)
            while n >= 255: segs.append(255); n -= 255
            segs.append(n); data += p
        return (b"OggS" + bytes([0, flags]) + gran.to_bytes(8, "little") + serial.to_bytes(4, "little") +
                seq.to_bytes(4, "little") + bytes(4) + bytes([len(segs)]) + bytes(segs) + data)
    def vc(vendor, tags):
        b = len(vendor).to_bytes(4, "little") + vendor + len(tags).to_bytes(4, "little")
        for t in tags: b += len(t).to_bytes(4, "little") + t
        return b
    vid = b"\x01vorbis" + bytes(4) + bytes([2]) + (44100).to_bytes(4, "little") + bytes(4) + (160000).to_bytes(4, "little") + bytes(6)
    tags = [b"TITLE=Ogg title", b"ARTIST=Ogg band", b"ALBUM=Ogg disc", b"DATE=2011", b"COVERART=" + b"z" * 600]
    put("a.ogg", page(7, 0, 0, [vid], 2) + page(7, 1, 0, [b"\x03vorbis" + vc(b"maker", tags), b"\x05vorbis" + bytes(30)])
        + page(9, 0, 0, [b"other stream"]) + page(7, 2, 44100 * 200, [bytes(3000)], 4))
    oh = b"OpusHead" + bytes([1, 2]) + (312).to_bytes(2, "little") + (48000).to_bytes(4, "little") + bytes(3)
    put("a.opus", page(3, 0, 0, [oh], 2) + page(3, 1, 0, [b"OpusTags" + vc(b"libopus", [b"title=Opus song", b"artist=Op"])])
        + page(3, 2, 48000 * 61 + 312, [bytes(2000)], 4))
    si = bytes(10) + bytes([(44100 >> 12) & 255, (44100 >> 4) & 255, ((44100 & 15) << 4) | (1 << 1), 15 << 4]) + (44100 * 30).to_bytes(4, "big") + bytes(16)
    blk = lambda t, b, last=False: bytes([t | (128 if last else 0)]) + len(b).to_bytes(3, "big") + b
    put("a.flac", b"fLaC" + blk(0, si) + blk(6, bytes(500)) + blk(4, vc(b"ref", [b"TITLE=Flac", b"ALBUM=Lossless"]), True) + bytes(5000))
    put("tagged.flac", id3(3, [frame(3, b"TIT2", "pre")]) + b"fLaC" + blk(0, si, True) + bytes(100))
    fmt = (b"fmt " + (16).to_bytes(4, "little") + (1).to_bytes(2, "little") + (1).to_bytes(2, "little") + (11025).to_bytes(4, "little")
           + (11025).to_bytes(4, "little") + (1).to_bytes(2, "little") + (8).to_bytes(2, "little"))
    info = b"INFO" + b"INAM" + (6).to_bytes(4, "little") + b"Hello\0" + b"IART" + (3).to_bytes(4, "little") + b"Me\0\0"
    data = bytes(range(256)) * 200
    wav = b"WAVE" + fmt + b"LIST" + len(info).to_bytes(4, "little") + info + b"data" + len(data).to_bytes(4, "little") + data
    put("a.wav", b"RIFF" + len(wav).to_bytes(4, "little") + wav)
    adts = lambda n: bytes([0xFF, 0xF1, (1 << 6) | (4 << 2), (2 << 6) | (n >> 11), (n >> 3) & 255, ((n & 7) << 5) | 31, 0xFC]) + bytes(n - 7)
    put("a.aac", b"".join(adts(371) for _ in range(40)))
    put("tagged.aac", id3(4, [frame(4, b"TIT2", "aac")]) + b"".join(adts(300) for _ in range(10)))
    box = lambda t, b: (8 + len(b)).to_bytes(4, "big") + t + b
    mvhd = box(b"mvhd", bytes(4) + bytes(8) + (1000).to_bytes(4, "big") + (215000).to_bytes(4, "big") + bytes(80))
    mp4a = box(b"mp4a", bytes(6) + (1).to_bytes(2, "big") + bytes(8) + (2).to_bytes(2, "big") + (16).to_bytes(2, "big") + bytes(4) + (44100 << 16).to_bytes(4, "big"))
    stsd = box(b"stsd", bytes(4) + (1).to_bytes(4, "big") + mp4a)
    trak = box(b"trak", box(b"mdia", box(b"minf", box(b"stbl", stsd))))
    item = lambda t, v: box(t, box(b"data", (1).to_bytes(4, "big") + bytes(4) + v.encode()))
    ilst = box(b"ilst", item(b"\xa9nam", "Em four a") + item(b"\xa9ART", "Apple") + item(b"\xa9day", "2009-01-01"))
    meta = box(b"meta", bytes(4) + box(b"hdlr", bytes(20)) + ilst)
    put("a.m4a", box(b"ftyp", b"M4A " + bytes(4)) + box(b"mdat", bytes(4000)) + box(b"moov", mvhd + trak + box(b"udta", meta)))
    mod = bytearray(1084 + 1024 * 2 + 200)
    mod[0:9] = b"Mod title"; mod[950] = 3; mod[952:955] = bytes([0, 1, 0]); mod[1080:1084] = b"M.K."
    mod[20 + 22:20 + 24] = (100).to_bytes(2, "big")
    put("a.mod", bytes(mod))
    m6 = bytearray(mod); m6[1080:1084] = b"6CHN"; put("six.mod", bytes(m6))
    m12 = bytearray(mod); m12[1080:1084] = b"12CH"; put("twelve.mod", bytes(m12))
    xm = bytearray(336 + 9 + 64)
    xm[0:17] = b"Extended Module: "; xm[17:24] = b"XM song"; xm[37] = 0x1A; xm[58:60] = (0x104).to_bytes(2, "little")
    xm[60:64] = (276).to_bytes(4, "little"); xm[64:66] = (2).to_bytes(2, "little"); xm[68:70] = (8).to_bytes(2, "little")
    xm[70:72] = (1).to_bytes(2, "little"); xm[72:74] = (3).to_bytes(2, "little")
    put("a.xm", bytes(xm))
    s3m = bytearray(0x60 + 4 + 64)
    s3m[0:8] = b"S3M song"; s3m[28] = 0x1A; s3m[29] = 16; s3m[0x20:0x22] = (4).to_bytes(2, "little"); s3m[0x24:0x26] = (1).to_bytes(2, "little")
    s3m[0x2C:0x30] = b"SCRM"; s3m[0x40:0x60] = bytes([0, 1, 8, 9] + [255] * 28); s3m[0x60:0x64] = bytes([0, 254, 0, 255])
    put("a.s3m", bytes(s3m))
    pat = bytes([0x81, 0x01, 60, 0x83, 0x03, 0x22, 0x08, 0, 0x81, 0]) + bytes(60)
    it = bytearray(0xC0 + 2 + 4)
    it[0:4] = b"IMPM"; it[4:11] = b"IT song"; it[0x20:0x22] = (2).to_bytes(2, "little"); it[0x26:0x28] = (1).to_bytes(2, "little")
    it[0xC0:0xC2] = bytes([0, 255]); it[0xC2:0xC6] = (len(it)).to_bytes(4, "little")
    it += len(pat).to_bytes(2, "little") + (64).to_bytes(2, "little") + bytes(4) + pat
    put("a.it", bytes(it))
    put("a.png", b"\x89PNG\r\n\x1a\n" + box(b"IHDR", (640).to_bytes(4, "big") + (480).to_bytes(4, "big") + bytes([8, 6, 0, 0, 0])) + bytes(40))
    put("a.gif", b"GIF89a" + (32).to_bytes(2, "little") + (16).to_bytes(2, "little") + bytes([0xF7, 0, 0]) + bytes(40))
    put("a.bmp", b"BM" + bytes(12) + (40).to_bytes(4, "little") + (100).to_bytes(4, "little") + (0xFFFFFF9C).to_bytes(4, "little")
        + (1).to_bytes(2, "little") + (24).to_bytes(2, "little") + bytes(40))
    put("a.jpg", b"\xff\xd8\xff\xe0" + (16).to_bytes(2, "big") + b"JFIF\0" + bytes(9) + b"\xff\xc0" + (17).to_bytes(2, "big")
        + bytes([8]) + (480).to_bytes(2, "big") + (640).to_bytes(2, "big") + bytes([3]) + bytes(9) + b"\xff\xd9")
    pdf = (b"%PDF-1.4\n1 0 obj << /Type /Catalog /Pages 2 0 R >> endobj\n2 0 obj << /Type /Pages /Kids [3 0 R] /Count 7 >> endobj\n"
           b"3 0 obj << /Type /Page /Parent 2 0 R >> endobj\n")
    put("a.pdf", pdf)
    put("lin.pdf", b"%PDF-1.7\n1 0 obj << /Linearized 1 /L 9999 /N 42 /T 1 >> endobj\n" + bytes(200))
    put("tail.pdf", b"%PDF-1.5\n" + b"x" * 20000 + pdf[9:])
    put("a.txt", b"one two\nthree\n\nfour five six\n" * 50)

def seeds_card(d):
    """A card's memory and registers: an NE2000 ring holding a run of
    frames (one wrapping round its end), and a 3C589's status words, each
    followed by its frame."""
    if os.path.isdir(d) and os.listdir(d): return
    os.makedirs(d, exist_ok=True)
    rnd = random.Random(8390)
    for k, sizes in enumerate(([60, 1514, 342], [1514] * 9, [64, 60, 60, 1000, 1514, 77])):
        ring, page = bytearray(0x3A00), 0x47
        for n in sizes:
            pages = (n + 4 + 255) >> 8
            nxt = page + pages
            if nxt >= 0x80: nxt -= 0x80 - 0x46
            frame = struct.pack("<BBH", 1, nxt, n + 4) + bytes(rnd.getrandbits(8) for _ in range(n))
            for i, b in enumerate(frame):
                ring[((page << 8) + i - 0x4600) % 0x3A00] = b
            page = nxt
        open(os.path.join(d, "ring%d.bin" % k), "wb").write(bytes(ring))
        el = b"".join(struct.pack("<H", n) + bytes(rnd.getrandbits(8) for _ in range(n + (n & 1))) for n in sizes)
        open(os.path.join(d, "el3-%d.bin" % k), "wb").write(el + struct.pack("<H", 0x8000) + struct.pack("<H", 0x4000))

def testca():
    """test/bench/testca.py: the test bench's authority, which can also take a certificate back."""
    import importlib.util
    spec = importlib.util.spec_from_file_location("testca", os.path.join(ROOT, "test", "bench", "testca.py"))
    m = importlib.util.module_from_spec(spec); spec.loader.exec_module(m)
    return m

def seeds_revoke(d):
    """A root, an authority under it and a site's certificate that names
    where to ask about it (test/bench/testca.py's), as the chain the
    target proves; an honest answer for each address the chain names; and
    as inputs what an authority may say, in every form revoke.c reads:
    answers (good, withdrawn, unknown, an error, named by SHA-1, signed by
    one it lets sign), lists (empty, with ours on it, 20 KB long, a part, a
    list of changes), the same stapled, and whole http answers.  Each
    input's first byte says who says it (revoke.c here)."""
    if os.path.exists(os.path.join(d, "roots.dat")): return
    ca = testca()
    ind = os.path.join(d, "in")
    os.makedirs(ind, exist_ok=True)
    p = ca.Pki(os.path.join(d, "pki"), 80, ask="ocsp-root/" + "a" * 90)    # so long that its question must be posted
    p.site("s", ocsp="ocsp-s", crl="mid.crl"); p.responder()
    f = lambda n: p.p(n)
    put = lambda name, data: open(os.path.join(d, name), "wb").write(data)
    der = lambda n: ca.cert_parts(f(n + ".pem"))["der"]
    put("chain.bin", b"".join(struct.pack(">H", len(c)) + c for c in (der("s"), der("mid"))))
    good = {"ocsp-s": p.ocsp("s"), "ocsp-root": p.ocsp("mid", by="root")}
    gone = p.ocsp("s", gone=("s",), out="s-gone.ocsp")
    signer = p.ocsp("s", signer="resp", out="s-signer.ocsp")
    good["mid.crl"] = p.list(); good["root.crl"] = p.list(by="root")
    for k, v in good.items(): put(k + ".good", v)
    hand = lambda **kw: ca.answer(f("mid.pem"), f("s.pem"), f("mid.key"), **kw)
    far = ca.now(1501)                                    # 1500 days ahead of the clock kshim.c keeps (a day after roots.dat)
    put("far.ocsp", hand(this=far, nxt=far + ca.datetime.timedelta(days=3)))
    put("long.ocsp", hand(this=far, nxt=far + ca.datetime.timedelta(days=30)))
    put("far-root.ocsp", ca.answer(f("root.pem"), f("mid.pem"), f("root.key"), this=far, nxt=far + ca.datetime.timedelta(days=3)))
    serial = ca.cert_parts(f("s.pem"))["serial"]
    url = p.url("mid.crl")
    http = lambda body, more=b"": b"HTTP/1.1 200 OK\r\nServer: fuzz\r\nContent-Type: application/octet-stream\r\n" + more + \
                                  b"Content-Length: %d\r\nCache-Control: max-age=3600\r\n\r\n" % len(body) + body
    inputs = {
        "asked-good": (0, good["ocsp-s"]), "asked-gone": (0, gone), "asked-signer": (0, signer),
        "asked-sha1": (0, hand(label="sha1")), "asked-byname": (0, hand(by="name")), "asked-unknown": (0, hand(status="unknown")),
        "asked-refused": (0, hand(error=6)), "asked-undated": (0, hand(nxt=None)), "asked-full": (0, hand(full=True)),
        "list-reasons": (1, ca.crl(f("mid.pem"), f("mid.key"), gone=[(b"\x77" * 9, ca.now(-2)), (serial, ca.now(-1))], reasons=True)),
        "list-good": (1, good["mid.crl"]), "list-gone": (1, p.list(gone=("s",), out="gone.crl")),
        "list-long": (1, ca.crl(f("mid.pem"), f("mid.key"), gone=[(serial, ca.now(-1))], filler=500)),
        "list-part": (1, ca.crl(f("mid.pem"), f("mid.key"), part=url, only="user")),
        "list-changes": (1, ca.crl(f("mid.pem"), f("mid.key"), delta=True)),
        "above-asked": (2, good["ocsp-root"]), "above-list": (3, p.list(by="root", gone=("mid",), out="gone-root.crl")),
        "stapled-good": (4, good["ocsp-s"]), "stapled-gone": (4, gone), "stapled-signer": (4, signer),
        "whole-asked": (5, http(good["ocsp-s"])), "whole-list": (6, http(good["mid.crl"], b"Connection: close\r\n")),
        "whole-pieces": (6, b"HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n%x\r\n" % len(good["mid.crl"]) + good["mid.crl"] + b"\r\n0\r\n\r\n"),
    }
    for name, (who, body) in inputs.items(): put(os.path.join("in", name + ".bin"), bytes([who]) + body)
    sh(sys.executable, "-I", os.path.join(ROOT, "tools", "build", "mkroots.py"), f("root.pem"), os.path.join(d, "roots.dat"))

def seeds_tls(d):
    """Real conversations: an authority and two sites' certificates are
    made, openssl serves them on this PC in each form FLOPOS takes, and
    the target itself talks to each and keeps what the server said."""
    ind = os.path.join(d, "in")
    if os.path.isdir(ind) and os.listdir(ind): return
    os.makedirs(ind, exist_ok=True)
    open(os.path.join(d, "ext.cnf"), "w").write(
        "[leaf]\nbasicConstraints=CA:FALSE\nsubjectAltName=DNS:fuzz.test\nextendedKeyUsage=serverAuth\n")
    o = lambda *a: sh("openssl", *a, cwd=d)
    o("req", "-x509", "-newkey", "rsa:2048", "-nodes", "-keyout", "ca.key", "-out", "ca.pem", "-days", "3650",
      "-subj", "/O=FLOPOS fuzz/CN=tls root")
    o("genrsa", "-out", "rsa.key", "2048")
    o("ecparam", "-name", "prime256v1", "-genkey", "-noout", "-out", "ec.key")
    for k in ("rsa", "ec"):
        o("req", "-new", "-key", k + ".key", "-out", k + ".csr", "-subj", "/CN=fuzz.test")
        o("x509", "-req", "-in", k + ".csr", "-CA", "ca.pem", "-CAkey", "ca.key", "-CAcreateserial", "-out", k + ".pem",
          "-days", "365", "-extfile", "ext.cnf", "-extensions", "leaf")
    sh(sys.executable, "-I", os.path.join(ROOT, "tools", "build", "mkroots.py"), "ca.pem", "roots.dat", cwd=d)
    ca = testca()                        # what the authority says of each certificate, for the server to send along
    for k in ("rsa", "ec"):
        open(os.path.join(d, k + ".staple"), "wb").write(ca.answer(os.path.join(d, "ca.pem"), os.path.join(d, k + ".pem"), os.path.join(d, "ca.key")))
    forms = [("-tls1_2", "rsa", "-cipher", "ECDHE-RSA-CHACHA20-POLY1305", "-groups", "X25519", "-sigalgs", "RSA+SHA256"),
             ("-tls1_2", "ec", "-status_file", "ec.staple"), ("-tls1_3", "rsa", "-status_file", "rsa.staple"),
             ("-tls1_2", "ec", "-cipher", "ECDHE-ECDSA-AES128-GCM-SHA256", "-groups", "P-256"),
             ("-tls1_2", "rsa", "-cipher", "ECDHE-RSA-AES128-GCM-SHA256", "-groups", "P-256", "-sigalgs", "RSA-PSS+SHA256"),
             ("-tls1_3", "rsa"), ("-tls1_3", "ec"),
             ("-tls1_3", "rsa", "-ciphersuites", "TLS_CHACHA20_POLY1305_SHA256"),
             ("-tls1_3", "ec", "-groups", "P-256:X25519")]            # asks FLOPOS to try again with another group
    import time
    env = dict(os.environ, FUZZ_ROOTS=os.path.join(d, "roots.dat"), ASAN_OPTIONS="detect_leaks=0")
    for n, (ver, k, *more) in enumerate(forms):
        port = 8460 + n
        srv = subprocess.Popen(["openssl", "s_server", "-accept", str(port), "-www", ver, "-cert", k + ".pem", "-key", k + ".key"]
                               + more, cwd=d, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        time.sleep(0.5)
        try:
            for pq in ((), ("pq",)):
                out = os.path.join(ind, "talk%d%s.bin" % (n, "pq" if pq else ""))
                r = subprocess.run([os.path.join(OUT, "tls"), "--record", str(port), out, *pq], env=env,
                                   capture_output=True, text=True)
                if r.returncode: print("   (tls: form %d %s not recorded: %s)" % (n, " ".join(pq), r.stdout.strip()[:80]))
                if r.returncode or os.path.getsize(out) < 200: os.remove(out)
        finally:
            srv.terminate(); srv.wait()

def seeds_raster(d):
    """The raster tests' own fonts (TrueType, a subset of it, CFF, CID-keyed
    CFF, Type 1 as text and as PFB) and two paths of random bytes."""
    import random
    if os.path.isdir(d) and len(os.listdir(d)) >= 8: return
    os.makedirs(d, exist_ok=True)
    sh(sys.executable, os.path.join(ROOT, "test", "rastertest", "mkfonts.py"), d)
    rnd = random.Random(5)
    for n in range(2):
        open(os.path.join(d, "path%d.bin" % n), "wb").write(bytes(rnd.randrange(256) for _ in range(600)))

def gif_file(w, h, pal, frames, note=b""):
    """A GIF by hand.  pal: the file's palette (or b""); frames: each (x, y,
    its width, height, colour numbers, interlaced, the see-through colour or
    None, its own palette or b"")."""
    def lzw(idx, mcs):
        clear, out, acc, nb = 1 << mcs, bytearray(), 0, 0
        def put(c, bits):
            nonlocal acc, nb
            acc |= c << nb; nb += bits
            while nb >= 8: out.append(acc & 255); acc >>= 8; nb -= 8
        fresh = lambda: ({bytes([i]): i for i in range(clear)}, clear + 2, mcs + 1)
        table, nxt, bits = fresh()
        put(clear, bits)
        run = b""
        for c in idx:
            if run + bytes([c]) in table: run += bytes([c]); continue
            put(table[run], bits)
            if nxt < 4096:
                table[run + bytes([c])] = nxt; nxt += 1
                if nxt > 1 << bits and bits < 12: bits += 1
            else:
                put(clear, bits)
                table, nxt, bits = fresh()
            run = bytes([c])
        if run: put(table[run], bits)
        put(clear + 1, bits)
        if nb: out.append(acc & 255)
        return bytes(out)
    depth = lambda pl: max(1, (len(pl) // 3 - 1).bit_length())
    out = b"GIF89a" + struct.pack("<HHBBB", w, h, 0x80 | depth(pal) - 1 if pal else 0, 0, 0) + pal
    if note: out += b"\x21\xFE" + bytes([len(note)]) + note + b"\0"
    for x, y, fw, fh, idx, laced, clear, own in frames:
        if clear is not None: out += b"\x21\xF9\x04" + bytes([1, 5, 0, clear, 0])
        if laced:
            idx = b"".join(idx[r * fw:(r + 1) * fw] for r in list(range(0, fh, 8)) + list(range(4, fh, 8)) +
                           list(range(2, fh, 4)) + list(range(1, fh, 2)))
        out += b"\x2C" + struct.pack("<HHHHB", x, y, fw, fh, (0x40 if laced else 0) | (0x80 | depth(own) - 1 if own else 0)) + own
        mcs = max(2, depth(own or pal))
        data = lzw(idx, mcs)
        out += bytes([mcs]) + b"".join(bytes([len(data[i:i + 255])]) + data[i:i + 255] for i in range(0, len(data), 255)) + b"\0"
    return out + b"\x3B"

def seeds_gif(d):
    """Small GIFs of every kind the reader meets: 256 colours and four,
    interlaced, a see-through colour, a frame with its own palette smaller
    than the canvas, two frames, a note before the picture, noise that
    fills the code table, and one cut short."""
    if os.path.isdir(d) and os.listdir(d): return
    os.makedirs(d, exist_ok=True)
    rnd = random.Random(8907)
    def put(name, b): open(os.path.join(d, name), "wb").write(b)
    ramp = bytes(v for i in range(256) for v in (i, 255 - i, (i * 7) & 255))
    four = bytes([0, 0, 0, 220, 30, 30, 30, 160, 60, 250, 250, 250])
    grad = bytes((x * 4 + y * 3) & 255 for y in range(40) for x in range(64))
    blobs = bytes(1 + (x // 5 + y // 4) % 3 if (x - 18) ** 2 + (y - 14) ** 2 < 150 else 0 for y in range(29) for x in range(37))
    put("ramp.gif", gif_file(64, 40, ramp, [(0, 0, 64, 40, grad, False, None, b"")]))
    put("laced.gif", gif_file(64, 40, ramp, [(0, 0, 64, 40, grad, True, None, b"")]))
    put("four.gif", gif_file(37, 29, four, [(0, 0, 37, 29, blobs, False, None, b"")]))
    put("clear.gif", gif_file(37, 29, four, [(0, 0, 37, 29, blobs, True, 0, b"")]))
    put("own.gif", gif_file(60, 44, b"", [(11, 7, 37, 29, blobs, False, 0, four)], note=b"made for the test"))
    put("two.gif", gif_file(37, 29, four, [(0, 0, 37, 29, blobs, False, None, b""), (4, 4, 8, 8, bytes([3]) * 64, False, 0, b"")]))
    put("noise.gif", gif_file(120, 100, ramp, [(0, 0, 120, 100, bytes(rnd.randrange(256) for _ in range(12000)), False, None, b"")]))
    b = gif_file(64, 40, ramp, [(0, 0, 64, 40, grad, True, 7, b"")])
    put("cut.gif", b[:len(b) * 2 // 3])

def seeds_svg(d):
    """Small SVGs of every kind browzer draws: each path command, absolute
    and relative, arcs, every shape, transforms, <use>, a gradient, styles
    in attributes and in style="", nested <svg>, and one cut short."""
    if os.path.isdir(d) and os.listdir(d): return
    os.makedirs(d, exist_ok=True)
    def put(name, b): open(os.path.join(d, name), "w").write(b)
    head = '<?xml version="1.0"?><!-- x --><svg xmlns="http://www.w3.org/2000/svg" width="64" height="32" viewBox="0 0 128 64">'
    put("path.svg", head + '<path d="M1 2L3 4H10V20h-3v4C1 2 3 4 5 6S7 8 9 10c1 1 2 2 3 3s1 1 2 2Q20 20 30 30T40 40q1 1 2 2t3 3'
        'A10 20 30 1 0 60 50a5 5 0 0 1 10 0a3 3 0 1 1 .5.5 1 1 0 00 2 2Zm5 5l1-1-1-1e1 2.5E-1z" fill="#ff0000" stroke="#00ff00" '
        'stroke-width="2" fill-rule="evenodd"/></svg>')
    put("shapes.svg", head + '<rect x="1" y="2" width="30" height="20" rx="5"/><rect width="9" height="9" ry="3" style="fill:#123456;'
        'stroke:#654321;stroke-width:3;stroke-linejoin:round;stroke-linecap:square;opacity:.5"/><circle cx="40" cy="30" r="10"/>'
        '<ellipse cx="80" cy="30" rx="20" ry="8" fill-opacity="0.3"/><line x1="0" y1="0" x2="128" y2="64" stroke="red"/>'
        '<polyline points="1,1 20,30 40,1 60,30" fill="none" stroke="#0000ff"/><polygon points="90 10 120 10 105 40"/></svg>')
    put("use.svg", head + '<defs><linearGradient id="g"><stop offset="0" stop-color="#3366ff"/></linearGradient>'
        '<radialGradient id="r" href="#g"/><g id="a"><rect width="10" height="10" fill="url(#r)"/></g>'
        '<symbol id="s" viewBox="0 0 10 10"><circle cx="5" cy="5" r="5"/></symbol></defs>'
        '<use href="#a" x="20" y="5"/><use xlink:href="#a" transform="rotate(45 50 30)"/><use href="#s" width="30" height="30"/>'
        '<g transform="matrix(1 .2 .3 1 4 5) translate(3) scale(2 1) skewX(10) skewY(-5)" fill="url(#nope) #00ff00">'
        '<path d="M0 0h10v10z"/></g><svg x="60" y="10" width="40" height="20" viewBox="0 0 4 2"><rect width="4" height="2"/></svg></svg>')
    whole = open(os.path.join(d, "path.svg")).read()
    put("cut.svg", whole[:len(whole) * 2 // 3])

def seeds_png(d):
    """Small PNGs of every kind the reader meets: the owl test's own (a
    palette, alpha, interlaced, 16 bits with Paeth rows, the packed pixels
    in two pieces), greys of each depth and one interlaced, grey with alpha, a see-through
    colour, a palette of four with see-through entries, and one cut short."""
    if os.path.isdir(d) and os.listdir(d): return
    import io
    from PIL import Image
    sys.path.insert(0, os.path.join(ROOT, "test", "owltest"))
    import mkbooks
    os.makedirs(d, exist_ok=True)
    def put(name, b): open(os.path.join(d, name), "wb").write(b)
    def pil(im, **kw):
        out = io.BytesIO()
        im.save(out, "PNG", **kw)
        return out.getvalue()
    pics = mkbooks.pictures()
    for k in ("chart", "glass", "laced", "deep"): put(k + ".png", pics[k])
    w, h = 45, 31
    def packed(v, depth):
        if depth == 16: return b"".join(struct.pack(">H", (x * 1500) & 0xFFFF) for x in v)
        bits = "".join(format(x % (1 << depth), "0%db" % depth) for x in v)
        bits += "0" * (-len(bits) % 8)
        return bytes(int(bits[i:i + 8], 2) for i in range(0, len(bits), 8))
    for depth in (1, 2, 4, 8, 16):                           # rows as they are, and "up" rows of the same, which sum
        rows = b"".join(bytes([y % 2 * 2]) + packed([x * 5 + y * 3 for x in range(w)], depth) for y in range(h))
        put("grey%d.png" % depth, mkbooks.png_file(w, h, depth, 0, 0, rows))
    rows = b"".join(b"\0" + packed([x // 3 + y // 2 for x in range(xs, w, xd)], 2)
                    for xs, ys, xd, yd in ((0, 0, 8, 8), (4, 0, 8, 8), (0, 4, 4, 8), (2, 0, 4, 4), (0, 2, 2, 4), (1, 0, 2, 2), (0, 1, 1, 2))
                    for y in range(ys, h, yd))
    put("grey2laced.png", mkbooks.png_file(w, h, 2, 0, 1, rows))
    la = Image.new("LA", (w, h))
    la.putdata([((x * 6) & 255, (y * 8) & 255) for y in range(h) for x in range(w)])
    put("greyalpha.png", pil(la))
    rgb = Image.new("RGB", (w, h))
    rgb.putdata([(0, 0, 0) if (x + y) % 5 == 0 else (x * 5, y * 8, 90) for y in range(h) for x in range(w)])
    put("key.png", pil(rgb, transparency=(0, 0, 0)))
    pal = Image.new("P", (w, h))
    pal.putpalette([0, 0, 0, 220, 30, 30, 30, 160, 60, 250, 250, 250] + [0] * 756)
    pal.putdata([(x // 4 + y // 3) % 4 for y in range(h) for x in range(w)])
    put("pal.png", pil(pal, bits=2, transparency=bytes([0, 128, 255])))
    put("cut.png", pics["glass"][:len(pics["glass"]) * 2 // 3])

def seeds_webp(d):
    """Small WebPs of every kind the reader meets: lossy at low and high
    quality, with a see-through layer packed and raw and each filtering,
    the simple loop filter, four segments, no filter; lossless with every
    transform, a palette of two and of twelve (pixels bundled), with
    alpha; a moving one of each kind; and one cut short.  The odd ones
    come from cwebp when this PC has it."""
    if os.path.isdir(d) and os.listdir(d): return
    import io, shutil
    from PIL import Image, ImageDraw
    os.makedirs(d, exist_ok=True)
    def put(name, b): open(os.path.join(d, name), "wb").write(b)
    def enc(im, **kw):
        out = io.BytesIO()
        im.save(out, "WEBP", **kw)
        return out.getvalue()
    w, h = 61, 45
    im = Image.new("RGB", (w, h))
    im.putdata([((x * 4) & 255, (y * 5) & 255, (x * y) & 255) for y in range(h) for x in range(w)])
    ImageDraw.Draw(im).ellipse([10, 8, 40, 30], fill=(240, 200, 20))
    rgba = im.convert("RGBA")
    a = Image.new("L", (w, h))
    a.putdata([min(255, abs(x - 30) * 8 + y) for y in range(h) for x in range(w)])
    rgba.putalpha(a)
    put("q20.webp", enc(im, quality=20))
    put("q95.webp", enc(im, quality=95, method=6))
    put("alpha.webp", enc(rgba, quality=60))
    put("ll.webp", enc(im, lossless=True))
    put("llalpha.webp", enc(rgba, lossless=True, method=6))
    put("pal2.webp", enc(im.quantize(colors=2).convert("RGB"), lossless=True))
    put("pal12.webp", enc(im.quantize(colors=12).convert("RGB"), lossless=True))
    frames = [im, im.transpose(Image.FLIP_LEFT_RIGHT)]
    for name, kw in (("moving.webp", {"quality": 50}), ("movingll.webp", {"lossless": True})):
        out = io.BytesIO()
        frames[0].save(out, "WEBP", save_all=True, append_images=frames[1:], duration=100, **kw)
        put(name, out.getvalue())
    whole = enc(im, quality=70)
    put("cut.webp", whole[:len(whole) * 2 // 3])
    if shutil.which("cwebp"):
        src = os.path.join(d, "src.png")
        rgba.save(src)
        for name, args in (("simple", ["-nostrong", "-q", "60"]), ("seg4", ["-segments", "4", "-sns", "100", "-q", "30"]),
                           ("nofilter", ["-f", "0"]), ("araw", ["-alpha_method", "0"]), ("anone", ["-alpha_filter", "none"]),
                           ("abest", ["-alpha_filter", "best"]), ("near", ["-near_lossless", "40"])):
            sh("cwebp", "-quiet", *args, src, "-o", os.path.join(d, name + ".webp"))
        os.remove(src)

TARGETS = {
    # name: (sources, include dirs, where the inputs are, a function that makes them, environment)
    "tracker": (files("test/fuzz/tracker.c", "src/apps/lib/audio/tracker.c"), ["src/apps/sdk"] + LIB,
                os.path.join(HOME, "flopos-songs"), None, {}),
    "audio":   (files("test/fuzz/audio.c") + [f for f in glob("src/apps/lib/audio") if not f.endswith("tracker.c")]
                + glob("src/apps/lib/dsp") + glob("src/apps/lib/bits"), ["src/apps/sdk"] + LIB,
                os.path.join(HOME, "flopos-fuzz", "audio"), None, {}),
    "x509":    (files("test/fuzz/x509.c", "test/fuzz/kshim.c", "src/kernel/x509.c", "src/kernel/rsa.c", "src/kernel/ecdsa.c", "src/kernel/bignum.c",
                      "src/kernel/sha256.c", "src/kernel/sha512.c", "src/kernel/fmt.c", "src/kernel/inflate.c"), ["src/kernel"],
                os.path.join(OUT, "made", "x509", "in"), lambda: seeds_x509(os.path.join(OUT, "made", "x509")),
                {"FUZZ_ROOTS": os.path.join(OUT, "made", "x509", "roots.dat")}),
    "tls":     (files("test/fuzz/tls.c", "test/fuzz/kshim.c", "src/kernel/tls.c", "src/kernel/x509.c", "src/kernel/rsa.c", "src/kernel/ecdsa.c",
                      "src/kernel/bignum.c", "src/kernel/sha256.c", "src/kernel/sha512.c", "src/kernel/sha3.c", "src/kernel/x25519.c",
                      "src/kernel/mlkem.c", "src/kernel/fmt.c", "src/kernel/inflate.c"), ["src/kernel"],
                os.path.join(OUT, "made", "tls", "in"), lambda: seeds_tls(os.path.join(OUT, "made", "tls")),
                {"FUZZ_ROOTS": os.path.join(OUT, "made", "tls", "roots.dat")},
                # The seals' checks are renamed, and tls.c (the target) puts its own in front of them.
                {"src/kernel/chacha.c": "-Daead_open=real_aead_open", "src/kernel/aes.c": "-Daesgcm_open=real_aesgcm_open"}),
    "revoke":  (files("test/fuzz/revoke.c", "test/fuzz/kshim.c", "src/kernel/x509.c", "src/kernel/rsa.c", "src/kernel/bignum.c",
                      "src/kernel/sha256.c", "src/kernel/sha512.c", "src/kernel/fmt.c", "src/kernel/inflate.c"), ["src/kernel"],
                os.path.join(OUT, "made", "revoke", "in"), lambda: seeds_revoke(os.path.join(OUT, "made", "revoke")),
                {"FUZZ_ROOTS": os.path.join(OUT, "made", "revoke", "roots.dat"), "FUZZ_REVOKE": os.path.join(OUT, "made", "revoke")},
                # The signature's check is renamed, and revoke.c (the target, with src/kernel/revoke.c inside it) puts its own in front.
                {"src/kernel/ecdsa.c": "-Decdsa_verify=real_ecdsa_verify"}),
    "owl":     (files("test/fuzz/owl.c", "src/kernel/inflate.c", "src/kernel/fmt.c", "src/apps/owl/zip.c", "src/apps/owl/epub.c",
                      "src/apps/owl/flow.c", "src/apps/owl/css.c", "src/apps/owl/look.c") + glob("src/apps/lib/html") + glob("src/apps/lib/jpeg")
                + glob("src/apps/lib/png"),
                ["src/apps/sdk", "src/apps/owl", "src/apps/lib/html", "src/apps/lib/jpeg", "src/apps/lib/png", "src/kernel"],
                os.path.join(OUT, "made", "owl"), lambda: seeds_owl(os.path.join(OUT, "made", "owl")), {}),
    "inflate": (files("test/fuzz/inflate.c", "src/kernel/inflate.c"), ["src/kernel"],
                os.path.join(OUT, "made", "inflate"), lambda: seeds_inflate(os.path.join(OUT, "made", "inflate")), {}),
    "pdf":     (files("test/fuzz/pdf.c", "test/pdftest/kinflate.c", "src/kernel/inflate.c") + glob("src/apps/lib/pdf"),
                ["src/apps/sdk", "src/apps/lib/pdf", "src/kernel"],
                os.path.join(OUT, "made", "pdf"), lambda: seeds_pdf(os.path.join(OUT, "made", "pdf")), {}),
    "pdfdraw": (files("test/fuzz/pdfdraw.c", "test/pdftest/kinflate.c", "src/kernel/inflate.c") + glob("src/apps/lib/pdfdraw")
                + glob("src/apps/lib/pdf") + glob("src/apps/lib/raster") + glob("src/apps/lib/jpeg"),
                ["src/apps/sdk", "src/apps/lib/pdfdraw", "src/apps/lib/pdf", "src/apps/lib/raster", "src/apps/lib/jpeg", "src/kernel"],
                os.path.join(OUT, "made", "pdfdraw"), lambda: seeds_pdfdraw(os.path.join(OUT, "made", "pdfdraw")), {}),
    "nts":     (files("test/fuzz/nts.c", "test/fuzz/kshim.c", "src/kernel/nts.c", "src/kernel/fmt.c"), ["src/kernel"],
                os.path.join(OUT, "made", "nts"), lambda: seeds_nts(os.path.join(OUT, "made", "nts")), {},
                # the signature's check is renamed, and nts.c (the target) puts its own in front of it
                {"src/kernel/aes.c": "-Daessiv_open=real_aessiv_open"}),
    "net":     (files("test/fuzz/net.c", "src/kernel/net.c", "src/kernel/ip.c", "src/kernel/fmt.c"), ["src/kernel"],   # tcp.c is inside net.c
                os.path.join(OUT, "made", "net"), lambda: seeds_net(os.path.join(OUT, "made", "net")), {}),
    "meta":    (files("test/fuzz/meta.c", "src/apps/inventory/meta.c"), ["src/apps/sdk", "src/apps/inventory"],
                os.path.join(OUT, "made", "meta"), lambda: seeds_meta(os.path.join(OUT, "made", "meta")), {}),
    "card":    (files("test/fuzz/card.c", "src/kernel/fmt.c"), ["src/kernel"],
                os.path.join(OUT, "made", "card"), lambda: seeds_card(os.path.join(OUT, "made", "card")), {},
                # the drivers, built with their ports handed to the pretend card
                {"src/kernel/ne2000.c": "-DFLOPOS_HOST_IO", "src/kernel/el3.c": "-DFLOPOS_HOST_IO"}),
    "jpeg":    (files("test/fuzz/jpeg.c", "src/apps/lib/jpeg/jpeg.c"), ["src/apps/sdk", "src/apps/lib/jpeg"],
                os.path.join(OUT, "made", "jpeg"), lambda: seeds_jpeg(os.path.join(OUT, "made", "jpeg")), {}),
    "gif":     (files("test/fuzz/gif.c", "src/apps/lib/gif/gif.c"), ["src/apps/sdk", "src/apps/lib/gif"],
                os.path.join(OUT, "made", "gif"), lambda: seeds_gif(os.path.join(OUT, "made", "gif")), {}),
    "png":     (files("test/fuzz/png.c", "test/pdftest/kinflate.c", "src/kernel/inflate.c", "src/apps/lib/png/png.c"),
                ["src/apps/sdk", "src/apps/lib/png", "src/kernel"],
                os.path.join(OUT, "made", "png"), lambda: seeds_png(os.path.join(OUT, "made", "png")), {}),
    "webp":    (files("test/fuzz/webp.c", "src/apps/lib/webp/webp.c"), ["src/apps/sdk", "src/apps/lib/webp"],
                os.path.join(OUT, "made", "webp"), lambda: seeds_webp(os.path.join(OUT, "made", "webp")), {}),
    "svg":     (files("test/fuzz/svg.c", "src/apps/browzer/svg.c", "src/apps/lib/raster/fill.c", "src/apps/lib/raster/stroke.c"),
                ["src/apps/sdk", "src/apps/lib/raster"],
                os.path.join(OUT, "made", "svg"), lambda: seeds_svg(os.path.join(OUT, "made", "svg")), {}),
    "browzer": (files("test/fuzz/browzer.c", "src/kernel/fmt.c") + glob("src/apps/browzer") + glob("src/apps/lib/audio")
                + glob("src/apps/lib/dsp") + glob("src/apps/lib/bits") + glob("src/apps/lib/html") + glob("src/apps/lib/names")
                + glob("src/apps/lib/drives") + glob("src/apps/lib/jpeg") + glob("src/apps/lib/png") + glob("src/apps/lib/gif")
                + glob("src/apps/lib/webp")
                + files("test/pdftest/kinflate.c", "src/kernel/inflate.c", "src/apps/lib/raster/fill.c", "src/apps/lib/raster/stroke.c"),
                ["src/apps/sdk", "src/apps/browzer", "src/kernel", "src/apps/lib/html", "src/apps/lib/names", "src/apps/lib/drives",
                 "src/apps/lib/jpeg", "src/apps/lib/png", "src/apps/lib/gif", "src/apps/lib/webp", "src/apps/lib/raster"] + LIB,
                os.path.join(OUT, "made", "browzer"), lambda: seeds_browzer(os.path.join(OUT, "made", "browzer")), {}),
    "raster":  (files("test/fuzz/raster.c") + glob("src/apps/lib/raster"), ["src/apps/sdk", "src/apps/lib/raster"],
                os.path.join(OUT, "made", "raster"), lambda: seeds_raster(os.path.join(OUT, "made", "raster")), {}),
}

def cover_build(name, exe, incs, src):
    """The target built to count its branches: each source its own object in
    build/fuzz/cover-NAME, the harness as harness.o (it shares a name with
    the file it tests, and gcov would mix the two up)."""
    import shutil
    d = os.path.join(OUT, "cover-" + name)
    os.makedirs(d, exist_ok=True)
    for f in os.listdir(d):                       # last time's counts, not the objects just built
        if f.endswith((".gcda", ".gcov")): os.remove(os.path.join(d, f))
    objs = []
    for f in [os.path.join(ROOT, "test/fuzz/fuzz.c")] + src:
        if f.endswith(".o"): objs.append(f); continue
        base = "harness" if f.startswith(os.path.join(ROOT, "test", "fuzz")) and not f.endswith(("fuzz.c", "kshim.c")) else os.path.splitext(os.path.basename(f))[0]
        o = os.path.join(d, base + ".o")
        r = subprocess.run(CC + incs + ["--coverage", "-c", f, "-o", o], capture_output=True, text=True, cwd=d)
        if r.returncode: return r
        objs.append(o)
    return subprocess.run(CC + ["--coverage", "-o", exe] + objs + ["-lm"], capture_output=True, text=True, cwd=d)

def cover_report(name, src):
    """One line: for each kernel file in the target (one #included counts
    too), its branches taken at least once."""
    import re
    d = os.path.join(OUT, "cover-" + name)
    got = {}
    for o in sorted(os.listdir(d)):
        if not o.endswith(".gcno"): continue
        r = subprocess.run(["gcov", "-b", "-o", os.path.join(d, o[:-5] + ".o"), o[:-5] + ".c"], capture_output=True, text=True, cwd=d)
        for m in re.finditer(r"File '([^']+)'\n(?:.*\n)*?Taken at least once:([0-9.]+%) of (\d+)", r.stdout):
            if "/src/kernel/" in m.group(1) and not m.group(1).endswith(("fmt.c", ".h")):
                got[os.path.basename(m.group(1))] = "%s of %s" % (m.group(2), m.group(3))
    return "ok (%s branches taken: %s; unreached in %s/*.gcov)" % (name, ", ".join("%s %s" % kv for kv in sorted(got.items())), d)

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("targets", nargs="*")
    ap.add_argument("--runs", type=int, default=20000)
    ap.add_argument("--seed", type=int, default=1)
    ap.add_argument("--slow", type=int, default=20)
    ap.add_argument("--cover", action="store_true",
                    help="count which branches the inputs reach (gcov -b); per file in build/fuzz/cover-TARGET/*.gcov")
    a = ap.parse_args()
    os.makedirs(FINDS, exist_ok=True)
    bad = 0
    for name in a.targets or TARGETS:
        if name not in TARGETS: print("FAILED  %s: no such target" % name); bad = 1; continue
        src, inc, seeds, make, env, *renamed = TARGETS[name]
        exe = os.path.join(OUT, name if a.seed == 1 else "%s-s%d" % (name, a.seed))   # each seed its own: they run side by side
        src = [s for s in src if os.path.exists(s)]
        incs = sum((["-I", os.path.join(ROOT, i)] for i in inc), [])
        for f, define in (renamed[0] if renamed else {}).items():      # built apart, with a name changed
            if a.cover:
                d = os.path.join(OUT, "cover-" + name); os.makedirs(d, exist_ok=True)
                obj = os.path.join(d, os.path.splitext(os.path.basename(f))[0] + ".o")
                subprocess.run(CC + incs + ["--coverage", define, "-c", os.path.join(ROOT, f), "-o", obj], check=True, cwd=d)
            else:
                obj = os.path.join(OUT, "%s-s%d-%s.o" % (name, a.seed, os.path.basename(f)))
                subprocess.run(CC + incs + [define, "-c", os.path.join(ROOT, f), "-o", obj], check=True)
            src.append(obj)
        if a.cover:
            r = cover_build(name, exe, incs, src)
        else:
            r = subprocess.run(CC + incs + ["-o", exe,
                               os.path.join(ROOT, "test/fuzz/fuzz.c")] + src + ["-lm"], capture_output=True, text=True)
        if r.returncode: print("FAILED  %s: does not build\n%s" % (name, r.stderr[-600:])); bad = 1; continue
        if make: make()
        if not os.path.isdir(seeds) or not os.listdir(seeds):
            print("FAILED  %s: no inputs in %s" % (name, seeds)); bad = 1; continue
        r = subprocess.run([exe, seeds, str(a.runs), str(a.seed), FINDS], capture_output=True, text=True,
                           env=dict(os.environ, ASAN_OPTIONS="detect_leaks=0", FUZZ_SLOW=str(a.slow), **env))
        if r.returncode == 0 and r.stdout.startswith("ok") and a.cover:
            print(cover_report(name, src))
        elif r.returncode == 0 and r.stdout.startswith("ok"):
            print(r.stdout.strip())
        else:
            lines = [l for l in r.stderr.splitlines() if "ERROR" in l or "runtime error" in l or l.startswith("kept")
                     or l.lstrip().startswith(("#0", "#1", "#2", "#3"))]
            print("FAILED  %s\n   %s" % (name, "\n   ".join(l.strip()[:160] for l in lines[:8])))
            bad = 1
    sys.exit(bad)

if __name__ == "__main__":
    main()
