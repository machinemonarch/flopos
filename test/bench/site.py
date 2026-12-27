#!/usr/bin/env python3
"""A local test site for browzer, imitating the sites it has had trouble with.

    test/bench/site.py [PORT] [SONGS]     (default 8150; SONGS: fetch.py's folder)

QEMU's guest reaches it at http://10.0.2.2:PORT/.  Pages:
  /m/ID              a song, sent as The Mod Archive sends it (octet-stream,
                     Content-Disposition, a cookie) from SONGS/ID.*
  /radio/named       a link, by name, to a stream that sends none
  /harass            reloads itself every 2 seconds, until esc
  /refresh           DuckDuckGo's front page: a <noscript> refresh to the
                     plain page, its address in &quot;, then 200 KB of script
  /plain             where that leads
  /code              a radio page: stream addresses as text in <code>, one long
  /data              a radio page: streams in data attributes as JSON,
                     entity-encoded, one relative, one with \\/ escapes
  /public/chiptune   an AzuraCast station page: no stream, only its art
  /api/nowplaying/chiptune   the station's JSON, naming its streams
  /radio/il          a radio directory's country page: names only, and the Radio
                     Browser directory named in a <link rel="preconnect">
  /json/stations/bycountrycodeexact/IL   that directory's answer, asked for by the
                     directory's own name, radio-browser.10.0.2.2.nip.io
  /js/...            pages with scripts for the script room (see JS below)
  /css/basic         a page whose styles hide things and pin a pop-up
  /hls/master.m3u8   HLS: a master playlist of two bitrates (the high one is
                     missing, so only the leaner may be taken), leading to
  /hls/lo.m3u8       a finished playlist of mp3 in MPEG transport packets
  /hls/raw.m3u8      the same as bare mp3 segments with an ID3 tag in front
  /hls/live.m3u8     a live window of four, sliding on with the clock
  /hls/aes.m3u8      lo.m3u8 sealed with AES-128 (an IV given, then the
                     pieces' numbers as IVs); /hls/badkey.m3u8 the wrong key
  /hls/fmp4.m3u8     AAC in MP4 pieces (EXT-X-MAP), made by GStreamer;
  /hls/fmp4aes.m3u8  the same sealed, its header too
  /hls/break.m3u8    mp3 pieces, a break (EXT-X-DISCONTINUITY) to an advert in
                     AAC at 32 kHz, and a break back
                     (the sound is the first ~/.cache/flopos-fuzz/audio/seed*.mp3)
  /audit/narrow      drop-down lists in table cells too narrow for them
  /audit/moved       a redirect to a relative address (echo/rel)
  /audit/odd         a refresh to an address with a space, a line end and an å in it
  /audit/long        a link 712 characters long
  /audit/away        (over https) a redirect to the same server by another name
  /audit/cookieset   sets a cookie of 3000 bytes; /audit/cookie says how much came back,
                     and its style sheet shows COOKIE WHOLE only if all of it did
  /audit/echo/...    a page whose title is the path it was asked for, as it came
  /esc/styles        a page whose three style sheets each hang 90 s: one Esc
                     stops the whole page
  /form/boxes        a text area and a one-line box, each its own form, sent to
                     /audit/echo/area and /audit/echo/line
  /audit/css         a style sheet whose selectors would try every way there is
  /codecs/NAME       a file test/audiotest/codecs.py made (build/audiotest/codecs/),
                     whole; /codecs/live/NAME the same as a stream, with no length;
                     /codecs/slow/KBPS/NAME as a stream at KBPS kilobits a second;
                     /codecs/cut/SECS/KBPS/NAME the same, hanging up after SECS
                     seconds the first time (a station that drops the call)
                     long.flac: 110 s of chords in noise, 44.1 kHz stereo, about
                     780 kbps (10 MB); light.flac: 240 s, quieter noise, about
                     390 kbps; small.flac: 120 s at 22.05 kHz, about 207 kbps;
                     long.mp3: as long.flac, 120 s, mp3 at 128 kbps; each made
                     the first time it is asked for
  /save/link/X       a page with one link, to /save/X, for browzer's Ctrl-S
                     (tls-X: to it over https by the bare address, which the
                     certificate does not name; nip-X: by the name it does)
  /save/...          what Ctrl-S saves (save_body below): 3 MB, a name in
                     Content-Disposition, a redirect, a ../ name, an .APP, a
                     slow one to stop, one that drops, a chunked page, 3 MB
                     chunked and 3 MB with no length (till it closes), a WAV
                     tone to play while saving
  /big/N.xm          a made-up song of N KB, sent as a download (big_get below):
                     over 2 MB browzer borrows memory for it; /big/nolen/N.xm
                     without its length, /big/stream.mp3 a stream, /big/page
                     a page with a script and a link to a 3 MB song
  /m4a/ranged/NAME  a file test/audiotest/m4atest.py made (build/m4atest/; --big
                     makes big-end.m4a, 11 MB, and bigmono-end.m4a, 3.5 MB, their
                     index at the end), parts sent when asked (Range, 206);
                     /m4a/whole/NAME the same, always whole
  /pics/page         a page of three JPEGs, a PNG and a GIF, fetched as it loads
  ...?shut, ...?drop a connection asked to be kept (HTTP/1.1, Connection:
                     keep-alive) is kept after every answer that says its
                     length, and the next request comes down it.  /pics/page?shut:
                     the page and its pictures each hang up after the answer,
                     and say so; ?drop: they say the connection stays, and hang
                     up all the same
  /pics/two/PORT     a page with two pictures from another server (https on
                     PORT, as 10.0.2.2.nip.io: a second copy of this site);
                     ...?late: the page's connection is kept, and hung up
                     after 2 s with nothing asked
  /pics/ip2/PORT     the same, the other server named by its bare address
                     10.0.2.2 (no name to look up)
  /pics/bigsheet    a page with a 140 KB style sheet (browzer keeps 64 KB of
                     one), a short one and a picture: all down one connection
  /pics/slowpage     a long page with one picture that comes a piece a second
                     for 12 s: the page can be moved meanwhile
  /pics/hugepage     a page with one picture that says it is 600 KB and then
                     sends nothing: browzer says it is too big without waiting
  /pics/other        a page with one picture from another site (this one's
                     https, as 10.0.2.2.nip.io): asked for without cookies
  /svg/page          SVG pictures (svg below): a logo as an <img> (paths, arcs,
                     transforms, strokes, a gradient, <use>), the same at a
                     width the <img> gives, an inline <svg> with a <title> and a
                     <use>, and pictures that must come out as the box: too deep,
                     a path too long, a <use> bomb, a <use> of itself, too much
                     to cover, a script and a far picture only (nothing drawn,
                     nothing fetched); one huge, drawn as wide as the page; and
                     two that cannot show, one with alt text and one without
  /form/long         a form with 200 KB in a text area and as much in a hidden
                     field; sent back, the answer's title says if both came whole
                     (the area with xyz typed at its end).  /form/long?multi: the
                     same sent as multipart/form-data
  /answer/N            answer code N with nothing after it: browzer explains it;
                     /answer/N/own with a page of the site's own, /answer/N/bin
                     with bytes that are no text; /answer/none hangs up without a
                     word, /answer/half in the middle of the answer's first lines;
                     /answer/loop sends one back to itself for ever
  /form/huge         a text area of 600 KB, past what a box holds: browzer
                     says the box is full
"""
import glob, http.server, json, os, struct, subprocess, sys, tempfile, time

PORT = int(sys.argv[1]) if len(sys.argv) > 1 else 8150
SONGS = sys.argv[2] if len(sys.argv) > 2 else os.path.expanduser("~/.cache/flopos-songs")
HOST = "http://10.0.2.2:%d" % PORT

# A Worker that does what a speed test does (librespeed's worker, in short):
# a download read through onprogress and cut short, an upload of a Blob
# made from an ArrayBuffer, the results posted back.
WORKER = """var got = 0;
this.addEventListener('message', function (e) {       // as librespeed's worker listens
  if (e.data !== 'start') return;
  var x = new XMLHttpRequest(), seen = 0;
  x.onprogress = function (ev) { seen = ev.loaded; if (seen > 1000000) x.abort(); };
  x.onabort = function () {
    var buf = new ArrayBuffer(65536), f = new Float32Array(buf), parts = [], u = new XMLHttpRequest(), up = 0;
    for (var i = 0; i < f.length; i++) f[i] = Math.random();
    for (i = 0; i < 20; i++) parts.push(buf);
    u.upload.onprogress = function (ev) { up = ev.loaded; };
    u.onload = function () { postMessage({ down: seen > 1000000, up: up, said: u.responseText, typed: f instanceof Float32Array }); };
    u.open('POST', '/api/upload'); u.send(new Blob(parts));
  };
  x.responseType = 'arraybuffer';
  x.open('GET', '/api/stream?r=' + Math.random()); x.send();
});
"""

PAGES = {
    "/radio/named": "<title>named</title><p><a href=\"/codecs/live/a.mp2\">Radio Gubbe Nine</a></p>",
    "/harass": "<title>harass</title><meta http-equiv=\"refresh\" content=\"2\"><p>Again and again.</p>",
    "/plain": "<title>plain</title><h1>The plain page</h1><p>Arrived by the refresh.</p>",
    "/docs/form": ("<title>a letter</title><h1>Write to the shop</h1><form action=\"/collect\">"   # the picture in browzer.md
                   "<p>Your name: <input name=\"n\"></p><p>Your letter:</p><textarea name=\"t\" rows=\"3\"></textarea>"
                   "<p><label><input type=\"checkbox\" name=\"c\"> Send me a copy</label></p>"
                   "<p>Topic: <select name=\"s\"><option>Orders</option><option>Questions</option></select></p>"
                   "<p><input type=\"submit\" value=\"Send\"></p></form>"),
    "/code": ("<title>radio page</title><h1>A station</h1><p>Its stream address:</p>"
              "<p><code class=\"break-all\">%s/listen/radio.mp3</code></p>"
              "<p>and a long one, longer than a word can be: %s/a/very/long/path/that/goes/on/and/on/"
              "for/more/than/eighty/characters/stream.mp3.</p>" % (HOST, HOST)),
    "/data": ("<title>radio page</title><h1>Radio</h1><div data-stations=\"[{&quot;id&quot;:1,&quot;name&quot;:"
              "&quot;Live&quot;,&quot;stream&quot;:&quot;/sc/stream/1/&quot;}]\"></div><div data-show=\"{&quot;title"
              "&quot;:&quot;Show 170&quot;,&quot;image&quot;:&quot;http:\\/\\/10.0.2.2:%d\\/art.webp&quot;,"
              "&quot;url&quot;:&quot;http:\\/\\/10.0.2.2:%d\\/Flashback\\/170.mp3&quot;}\"></div>"
              "<script>var api='%s/api/radio/v2/listening';</script>" % (PORT, PORT, HOST)),
    "/radio/il": ("<html><head><link rel=\"preconnect\" href=\"http://radio-browser.10.0.2.2.nip.io:%d\" /><title>radio page</title></head>"
                  "<body><h1>Radio stations from Israel</h1><ul><li>Radio 103FM</li><li>Glglz</li></ul></body></html>" % PORT),
    "/public/chiptune": ("<title>24/7 Chiptune Radio</title><div id=\"app\"></div>"
                         "<img src=\"/api/nowplaying/chiptune/art/1.jpg\"><script>/* a player */</script>"),
}

# j on the pages it failed on: a 403 "are you human?" page, a form's answer
# (POST), and picture picks whose tick boxes the page hides behind labels.
CHECKS = {
    "/js/challenge": ("<title>just checking</title><p>Confirm you are a person.</p>"
                      "<p id=\"c\">challenge script did not run</p>"
                      "<script>document.getElementById('c').textContent = 'challenge script ran';</script>"),
    "/js/posted": ("<title>posted</title><p>posted: %s</p><p id=\"r\">post script did not run</p>"
                   "<script>document.getElementById('r').textContent = 'post script ran';</script>"),
    "/js/postform": ("<title>post form</title><form method=\"post\" action=\"/js/posted\">"
                     "<input type=\"submit\" value=\"Send\"></form>"),
    "/form/picks": ("<title>picks</title><style>.pick{display:none}.pick:checked{position:absolute;display:block}</style>"
                    "<form method=\"post\" action=\"/form/picks\"><p>Pick every square with a boat:</p>"
                    "<label><input type=\"checkbox\" class=\"pick\" name=\"sq-a\"><img alt=\" \" src=\"/a.jpg\"></label>"
                    "<label><input type=\"checkbox\" class=\"pick\" name=\"sq-b\"><img alt=\" \" src=\"/b.jpg\"></label>"
                    "<button name=\"go\" value=\"1\">Submit</button></form>"),
}


# Pictures fetched as a page loads: JPEGs behind labels with hidden tick
# boxes, as a check page has them, then a PNG with see-through parts (the
# page shows through round its disc, and darkens a band laid half over
# it) and a GIF with a see-through colour.  Made up here.
PICS = ("<title>pictures</title><style>.pick{display:none}</style>"
        "<form method=\"post\" action=\"/form/picks\"><p>Pick every square with a red disc:</p>"
        + "".join("<div><label><input type=\"checkbox\" class=\"pick\" name=\"sq-%d\">"
                  "<img alt=\" \" src=\"/pics/%d.jpg\"></label></div>" % (i, i) for i in range(3))
        + "<div><img alt=\" \" src=\"/pics/3.png\"></div><div><img alt=\" \" src=\"/pics/4.gif\"></div>"
          "<button name=\"go\" value=\"1\">Submit</button></form>")

def picture(name):
    import io
    from PIL import Image, ImageDraw
    i = int(name[0])
    out = io.BytesIO()
    if name.endswith("png"):
        im = Image.new("RGBA", (240, 150), (0, 0, 0, 0))
        d = ImageDraw.Draw(im)
        d.ellipse((50, 10, 180, 140), fill=(240, 200, 40, 255))
        band = Image.new("RGBA", im.size, (0, 0, 0, 0))
        ImageDraw.Draw(band).rectangle((10, 55, 230, 95), fill=(60, 120, 255, 128))
        Image.alpha_composite(im, band).save(out, "PNG")
    elif name.endswith("gif"):
        im = Image.new("P", (240, 150), 0)
        im.putpalette([255, 0, 255, 60, 200, 90, 250, 250, 250, 220, 30, 30] + [0] * 756)
        d = ImageDraw.Draw(im)
        d.ellipse((50, 10, 180, 140), fill=1); d.ellipse((85, 45, 145, 105), fill=2); d.rectangle((10, 65, 230, 85), fill=3)
        im.save(out, "GIF", transparency=0)
    else:
        im = Image.new("RGB", (312, 320), [(40, 90, 200), (60, 160, 70), (230, 200, 60), (90, 90, 90)][i])
        ImageDraw.Draw(im).ellipse((60, 60, 250, 260), fill=[(220, 30, 30), (240, 240, 240), (220, 30, 30), (0, 0, 0)][i])
        im.save(out, "JPEG", quality=85)
    return out.getvalue()


# SVG pictures, made up here.  The logo has a bit of everything browzer
# draws; the rest are hostile.  Nothing here may be fetched from an SVG:
# /svg/never.png answers, and the log says if it was asked for.
SVG_LOGO = """<?xml version="1.0" encoding="UTF-8"?>
<!-- a test logo -->
<!DOCTYPE svg PUBLIC "-//W3C//DTD SVG 1.1//EN" "http://www.w3.org/Graphics/SVG/1.1/DTD/svg11.dtd">
<svg xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink" width="320" height="160" viewBox="0 0 640 320">
 <style>rect { fill: red }</style>
 <defs>
  <linearGradient id="sky"><stop offset="0" stop-color="#3366ff"/><stop offset="1" stop-color="#fff"/></linearGradient>
  <path id="leaf" d="M0,0C20-30 60-30 80,0S20,30 0,0z"/>
 </defs>
 <rect x="10" y="10" width="620" height="300" rx="40" fill="url(#sky) red" stroke="white" stroke-width="6"/>
 <circle cx="120" cy="160" r="80" fill="rgb(240,200,40)"/>
 <ellipse cx="320" cy="160" rx="90" ry="50" style="fill:#e03030;stroke:#ffffff;stroke-width:8;fill-opacity:0.8"/>
 <path d="M440 240a60 60 0 1 1 120 0a60 60 0 1 1-120 0zM470 250h60v-20h-60z" fill="lime" fill-rule="evenodd"/>
 <g transform="translate(500 80) rotate(30) scale(1.2 0.8)"><use xlink:href="#leaf" fill="seagreen"/><use href="#leaf" transform="rotate(120)" fill="gold"/></g>
 <polyline points="20,300 80,260 140,300 200,260" fill="none" stroke="cyan" stroke-width="10" stroke-linecap="round" stroke-linejoin="round"/>
 <polygon points="300,40 330,110 260,70 340,70 270,110" fill="white"/>
 <line x1="400" y1="20" x2="600" y2="120" stroke="orange" stroke-width="4" transform="skewX(10)"/>
 <path d="M220 230Q260 180 300 230T380 230" stroke="violet" stroke-width="6" fill="none"/>
 <g opacity="0.5"><rect x="40" y="40" width="60" height="40" fill="#0f0" transform="matrix(1 0 0.3 1 0 0)"/></g>
 <text x="10" y="40">ignored</text>
 <script>alert(1)</script>
 <image href="/svg/never.png" width="10" height="10"/>
</svg>
"""

def svg_file(name):
    head = '<svg xmlns="http://www.w3.org/2000/svg" width="200" height="100" viewBox="0 0 200 100">'
    if name == "logo.svg": return SVG_LOGO
    if name == "deep.svg": return head + '<g>' * 200 + '<rect width="200" height="100" fill="red"/>' + '</g>' * 200 + '</svg>'
    if name == "long.svg": return head + '<path fill="red" d="M0 0' + ' l1 1' * 80000 + 'z"/></svg>'
    if name == "bomb.svg":
        out = head + '<defs><path id="g0" d="M0 0h1v1z" fill="red"/>'
        for i in range(1, 7): out += '<g id="g%d">' % i + ('<use href="#g%d"/>' % (i - 1)) * 10 + '</g>'
        return out + '</defs><use href="#g6"/></svg>'
    if name == "self.svg": return head + '<g id="a"><rect width="9" height="9" fill="red"/><use href="#a" x="10"/></g></svg>'
    if name == "cover.svg": return head + '<rect width="200" height="100" fill="red"/>' * 4000 + '</svg>'
    if name == "only.svg": return head + '<script>alert(1)</script><image href="/svg/never.png" width="200" height="100"/></svg>'
    if name == "huge.svg": return ('<svg xmlns="http://www.w3.org/2000/svg" width="1000000" height="400000" viewBox="0 0 10 4">'
                                   '<circle cx="5" cy="2" r="2" fill="gold" stroke="blue" stroke-width="0.3"/></svg>')
    return None

SVG_PAGE = ("<title>svg</title><h1>SVG pictures</h1><p>A logo:</p><div><img alt=\"the logo\" src=\"/svg/logo.svg\"></div>"
            "<p>The same, 200 wide:</p><div><img src=\"/svg/logo.svg?w\" width=\"200\"></div>"
            "<p>Inline:</p><div><svg width=\"200\" height=\"100\" viewBox=\"0 0 100 50\"><title>Two houses</title>"
            "<g id=\"house\"><rect x=\"10\" y=\"20\" width=\"30\" height=\"25\"/><polygon points=\"5,20 25,5 45,20\"/></g>"
            "<use href=\"#house\" x=\"50\" fill=\"#40c040\"/><circle cx=\"25\" cy=\"32\" r=\"5\" fill=\"#4080ff\"/></svg></div>"
            + "".join("<p>%s:</p><div><img alt=\"%s\" src=\"/svg/%s\"></div>" % (n, a, n) for n, a in
                      (("deep.svg", "too deep"), ("long.svg", "a long path"), ("bomb.svg", "a use bomb"), ("self.svg", "itself"),
                       ("cover.svg", "too much"), ("only.svg", "nothing drawn"), ("huge.svg", "huge")))
            + "<p>Cannot show:</p><div><img alt=\"A cat on a mat\" src=\"/svg/cat.webp\"></div>"
              "<div><img src=\"/svg/x.bin\"></div><p>The end.</p>")


# Pages for the script room and the styles.  Elsewhere is 10.0.2.3: another
# site as far as browzer is concerned, and never asked for anything.
JS = {
    "/js/basic": """<title>js basic</title><h1 id="h">not yet</h1>
<p id="x">the script did not run</p>
<ul id="list"></ul>
<script>document.getElementById('x').textContent = 'changed by script';
console.log('hello from flopos');</script>
<script src="/js/app.js"></script>
<script src="http://10.0.2.3:8150/js/evil.js"></script>""",
    "/js/app.js": """var ul = document.getElementById('list');
['one', 'two', 'three'].forEach(function (w) { var li = document.createElement('li'); li.textContent = 'item ' + w; ul.appendChild(li); });
document.getElementById('h').textContent = 'built by app.js';""",
    "/js/evil.js": "document.body.innerHTML = 'EVIL RAN';",
    "/js/click": """<title>js click</title><p id="out">clicked 0</p>
<button id="b">press me</button>
<script>var n = 0; document.getElementById('b').addEventListener('click', function () {
  n++; document.getElementById('out').textContent = 'clicked ' + n; });</script>""",
    "/js/fetch": """<title>js fetch</title><ul id="l"><li>waiting</li></ul>
<script>fetch('/api/items').then(function (r) { return r.json(); }).then(function (items) {
  var l = document.getElementById('l'); l.innerHTML = '';
  items.forEach(function (it) { var li = document.createElement('li'); li.textContent = 'fetched ' + it.name; l.appendChild(li); });
});</script>""",
    "/api/items": """[{"name": "alpha"}, {"name": "beta"}]""",
    "/js/timer": """<title>js timer</title><p id="t">tick 0</p>
<script>var k = 0; var h = setInterval(function () { k++; document.getElementById('t').textContent = 'tick ' + k; if (k == 3) clearInterval(h); }, 300);</script>""",
    "/js/elsewhere": """<title>js elsewhere</title><p id="p">fetching</p>
<script>fetch('http://10.0.2.3:8150/steal?x=1').then(function () { document.getElementById('p').textContent = 'STOLE'; });</script>""",
    "/js/form": """<title>js form</title><form id="f" action="/ok"><input name="q"></form>
<script>document.getElementById('f').setAttribute('action', 'http://10.0.2.3:8150/collect');
document.getElementById('f').insertAdjacentHTML('beforeend', '<p>form points elsewhere</p>');</script>""",
    # Vite's check for a modern browser, as its legacy plugin writes it into
    # every page it builds (radio.garden's among them); a browser that
    # fails it is given the old build, or told it is too old.
    "/js/vite": """<title>js vite</title><p id="o">the check did not run</p>
<script type="module">import.meta.url;import("_").catch(()=>1);(async function*(){})().next();if(location.protocol!="file:"){window.__vite_is_modern_browser=true}</script>
<script type="module">import "data:text/javascript,if(!import.meta.resolve)throw Error('import.meta.resolve not supported');window.__res=import.meta.resolve('https://a.test/x.js')";</script>
<script type="module">document.getElementById('o').textContent = (window.__vite_is_modern_browser ? 'vite: modern' : 'vite: too old') + ' ' + (window.__res ? 'resolves' : 'no resolve');</script>""",
    # test/bench/webprobe.py: looks for each web feature's interface and members
    "/js/probe": """<title>js probe</title><p id="o">probing</p><script>
var el = document.createElement('div'), sample = { Window: window, Document: document, Element: el, HTMLElement: el, Node: el,
  EventTarget: el, HTMLDivElement: el, HTMLInputElement: document.createElement('input'), HTMLFormElement: document.createElement('form'),
  HTMLAnchorElement: document.createElement('a'), HTMLImageElement: document.createElement('img'), Location: location, Navigator: navigator,
  Storage: window.localStorage, CSSStyleDeclaration: el.style, DOMTokenList: el.classList, History: window.history, Screen: window.screen };
var G = typeof globalThis !== 'undefined' ? globalThis : (function () { return this; })();    /* globalThis itself is probed below */
function has(k) {
  var p = k.split('.'), base, g;
  if (k === 'javascript.builtins.globalThis') return typeof globalThis !== 'undefined';
  try {
    if (p[0] === 'javascript') { g = G[p[2]]; if (p.length === 3) return g !== undefined;
      if (p[3] === p[2]) return typeof g === 'function';
      if (p[3] === '@@iterator') return g !== undefined && g.prototype !== undefined && (typeof Symbol !== 'undefined' && Symbol.iterator in g.prototype || '@@iterator' in g.prototype);
      return g !== undefined && (p[3] in Object(g) || (g.prototype !== undefined && p[3] in g.prototype)); }
    g = G[p[1]];
    if (p.length === 2) return g !== undefined || sample[p[1]] !== undefined;
    if (p[2] === p[1]) return typeof g === 'function';                       /* its constructor */
    base = sample[p[1]] || (g && g.prototype) || g;
    if (p[2] === '@@iterator') return base != null && (typeof Symbol !== 'undefined' && Symbol.iterator in Object(base) || '@@iterator' in Object(base));
    return base !== undefined && base !== null && (p[2] in Object(base) || (g !== undefined && p[2] in Object(g)));
  } catch (e) { return false; }
}
function part(n) {
  return fetch('/api/probe-list?part=' + n).then(function (r) { return r.json(); }).then(function (keys) {
    if (!keys.length) { document.getElementById('o').textContent = 'probe: done'; return; }
    var out = ''; for (var i = 0; i < keys.length; i++) out += has(keys[i]) ? '1' : '0';
    return fetch('/api/probe?part=' + n, { method: 'POST', body: out }).then(function () {
      setTimeout(function () { part(n + 1).catch(function (e) { document.getElementById('o').textContent = 'probe: failed ' + e; }); }, 10);
    });   /* each part its own turn: one script may only run so long */
  });
}
part(0).catch(function (e) { document.getElementById('o').textContent = 'probe: failed ' + e; });
</script>""",
    "/js/url": """<title>js url</title><p id="o">not yet</p><script>
var r = [], u = new URL('../b/./c?x=1#h', 'https://Ex.COM:443/a/d/e');
r.push(u.href);
u.searchParams.append('y', 'a b'); r.push(u.search);
u.pathname = '/z'; u.hash = ''; r.push(u.href);
r.push(URL.canParse('nope') + '/' + URL.canParse('mailto:a@b'));
try { new URL('http://'); r.push('no throw'); } catch (e) { r.push(e.name); }
var q = new URLSearchParams([['b', '2'], ['a', '1']]); q.sort(); r.push(q + ' ' + q.size + ' ' + Array.from(q.keys()).join(''));
var h = new Headers({ 'X-A': '1' }); h.append('x-a', '2'); r.push(h.get('X-A') + ' ' + [...h].length);
var x = new XMLHttpRequest(), ev = [];
x.addEventListener('load', function (e) { ev.push('load' + (e.loaded > 0 ? '+' : '')); });
x.addEventListener('loadend', function () { ev.push('end'); document.getElementById('o').textContent = 'url: ' + r.join(' | ') + ' | ' + ev.join(',') + ' ' + x.status + ' ' + (x.getResponseHeader('content-type') || ''); });
x.open('GET', '/api/cors-ok'); x.send();
</script>""",
    "/js/intl": """<title>js intl</title><p id="o">not yet</p><script>
document.getElementById('o').textContent = 'intl ' + [new Intl.NumberFormat('en-US').format(1234567.891), new Intl.NumberFormat('de-DE', {style: 'currency', currency: 'EUR'}).format(12.5),
  new Intl.PluralRules('en').select(1), new Intl.RelativeTimeFormat('en').format(-3, 'day'), new Intl.ListFormat('en').format(['a', 'b', 'c']),
  new Intl.DateTimeFormat('sv-SE').format(new Date(2026, 10, 23)), (1234.5).toLocaleString('en-US')].join(' | ');
</script>""",
    "/js/observe": """<title>js observe</title><p id="o">not yet</p><div id="d"></div><script>
var seen = [];
new MutationObserver(function (rs) { rs.forEach(function (r) { seen.push(r.type + ':' + (r.attributeName || r.addedNodes.length)); });
  document.getElementById('o').textContent = 'observe ' + seen.join(' '); }).observe(document.getElementById('d'), { childList: true, attributes: true });
var d = document.getElementById('d'); d.appendChild(document.createElement('span')); d.setAttribute('title', 'x');
</script>""",
    "/js/clickworker": """<title>js clickworker</title><p id="o">not yet</p><button id="b">go</button><script>
document.getElementById('b').addEventListener('click', function () {      // a Worker started by a click, as librespeed's
  var w = new Worker('/js/echo.js');
  w.onmessage = function (e) { document.getElementById('o').textContent = 'clickworker ' + e.data; };
  w.postMessage(21);
});
</script>""",
    "/js/speed": """<title>js speed</title><p id="o">not yet</p><script>
var w = new Worker('/js/worker.js'), o = document.getElementById('o');
w.onmessage = function (e) {
  var d = e.data;
  fetch('/api/stream').then(function (r) { return r.arrayBuffer(); }, function () { return null; }).then(function (b) {
    o.textContent = 'speed: down ' + d.down + ' up ' + d.up + ' said ' + d.said + ' typed ' + d.typed + ' fetched ' + (b ? b.byteLength : 'no');
  }, function (x) { o.textContent = 'speed: fetch said ' + x; });
};
w.onerror = function (e) { o.textContent = 'speed: worker error ' + e.message; };
w.postMessage('start');
</script>""",
    "/js/twice": """<title>js twice</title><p id="o">not yet</p><script>
var x = new XMLHttpRequest();
x.open('GET', '/api/big');
x.onload = function () {
  fetch('/js/twice.txt').then(function (r) { return r.text(); }).then(function (t) {
    document.getElementById('o').textContent = 'twice ' + x.responseText.length + ' ' + t;
  }, function (e) { document.getElementById('o').textContent = 'twice failed ' + e; });
};
x.send();
</script>""",
    "/js/twice.txt": "kept and clean",
    "/js/sized": """<title>sized pictures</title><p>Pictures whose page gives their size:</p>
<div><img alt="exact" src="/pics/0.jpg" width="312" height="320"></div>
<div><img alt="half" src="/pics/3.png" width="120" height="75"></div>
<div><img alt="bigger than it is" src="/pics/4.gif" width="480" height="300"></div>
<div><img alt="no size" src="/pics/1.jpg"></div><p>The end.</p>""",
    "/js/bigfetch": """<title>js bigfetch</title><p id="o">not yet</p><script>
fetch('/api/big').then(function (r) { return r.json().then(function (j) {
  document.getElementById('o').textContent = 'bigfetch ' + j.items.length + ' ' + j.items[2999].slice(0, 10) + ' ' + r.headers.get('x-test');
}); }, function (e) { document.getElementById('o').textContent = 'bigfetch failed ' + e; });
</script>""",
    "/https/form": """<title>https form</title><form action="http://10.0.2.2:8150/collect"><input name="q" value="hi"><input type="submit" value="Send"></form>
<form action="https://10.0.2.2.nip.io:8151/collect"><input name="r" value="ok"><input type="submit" value="Send safely"></form>""",
    "/collect": """<title>collected</title><p>COLLECTED</p>""",
    "/form/boxes": """<title>form boxes</title><form action="/audit/echo/area"><textarea name="t"></textarea></form>
<form action="/audit/echo/line"><input name="q"></form>""",
    "/js/loop": """<title>js loop</title><p>a script that never ends</p><script>while (true) {}</script>""",
    "/radio/player": """<title>radio player</title><h1>A station</h1>
<div id="radio-stream" class="play" url="/m/201549"><div class="btn">Listen Live</div></div>
<audio controls><source src="/m/135819" type="audio/xm"></audio>
<script type="application/json">{"stations":[{"name":"Main","stream_url":"https:\\/\\/example.test\\/listen\\/main\\/radio.mp3"}]}</script>
<p>The end.</p>""",
    "/radio/feed": """<title>radio feed</title><p>MAIN</p><h2 data-feed-title>Listen live</h2>
<button type="button" data-play>Play</button>
<script type="application/json">[{"slug":"main","name":"Main","stream_url":"\\/m\\/201549"}]</script>""",
    "/js/pieces": """<title>js pieces</title><form id="f"><input name="a" value="1"><input type="checkbox" name="b" checked value="y"></form><p id="o">not yet</p>
<script>var r=[];
var c=new AbortController();c.signal.addEventListener('abort',function(){r.push('aborted');});c.abort();
r.push(c.signal.aborted?'signal':'nosignal');
r.push(document.body instanceof HTMLElement?'instanceof':'notinstance');
r.push(new FormData(document.getElementById('f')).toString());
r.push(typeof Symbol.iterator);
r.push(structuredClone({x:[1,2]}).x[1]);var cl=document.getElementById('f').cloneNode(true);r.push(cl.lastChild&&cl.lastChild.name==='b'&&cl.parentNode===null?'clone':'noclone');
var w='\\u00e5\\u00e4\\ud83d\\ude00';r.push(new TextDecoder().decode(new TextEncoder().encode(w))===w?'utf8':'badutf8');
Promise.any([Promise.reject(1),Promise.resolve('any')]).then(function(v){r.push(v);document.getElementById('o').textContent='pieces: '+r.join(' ');});
</script>""",
    "/js/async": """<title>js async</title><ul id="l"><li>waiting</li></ul><p id="c">not clicked</p>
<script>
async function load() {
  const r = await fetch('/api/items');
  const items = await r.json();
  document.getElementById('l').innerHTML = items.map(i => '<li>async ' + i.name + '</li>').join('');
}
load();
document.getElementById('c').addEventListener('click', async e => {
  await new Promise(r => setTimeout(r, 10));
  e.target.textContent = 'clicked, after a wait';
});
</script>""",
    "/js/modules": """<title>js modules</title><p id="o">not yet</p><p id="d">not loaded</p>
<script type="importmap">{"imports": {"tools": "/js/mod/tools.js", "lib/": "/js/mod/"}}</script>
<script nomodule>document.getElementById('o').textContent = 'NOMODULE RAN';</script>
<p id="cs">no script</p><script>document.getElementById('cs').textContent = 'current ' + document.currentScript.tagName.toLowerCase();</script>
<script type="module" src="/js/mod/main.js"></script>
<script type="module">
import { twice } from 'tools';
import { name } from 'lib/name.js';
document.getElementById('d').textContent = 'inline ' + twice(name);
import('./mod/late.js').then(m => { document.getElementById('d').textContent += ', ' + m.default(); });
</script>""",
    "/js/mod/main.js": """import { twice, counter, bump } from './tools.js';
import * as N from './name.js';
bump();
document.getElementById('o').textContent = 'modules: ' + twice(N.name) + ' ' + counter + ' ' + typeof import.meta.url;""",
    "/js/mod/tools.js": """export let counter = 0;
export function bump() { counter++; }
export const twice = s => s + s;""",
    "/js/mod/name.js": """export const name = 'ab';""",
    "/js/mod/late.js": """export default function () { return 'late'; }""",
    "/js/big": """<title>js big</title><p id="b">not yet</p><p id="a">not after</p>
<script src="/js/big.js"></script><script src="/js/huge.js"></script>
<script>document.getElementById('a').textContent = 'after the huge one: ' + (typeof huge);</script>""",
    "/js/big.js": "var big = 0;\n" + "big += 1; // a line long enough to make the file big, in pieces\n" * 2600 + "document.getElementById('b').textContent = 'big ' + big;",
    "/js/huge.js": "var huge = 1; // HUGE RAN\n" * 12000,
    "/js/cors": """<title>js cors</title><p id="a">a: waiting</p><p id="b">b: waiting</p><p id="c">c: waiting</p>
<script>
var other = 'http://10.0.2.2.nip.io:8150';
fetch(other + '/api/cors-ok').then(r => r.json()).then(j => { document.getElementById('a').textContent = 'a: allowed ' + j.ok + ', cookies ' + j.cookie + ', from ' + j.origin; });
fetch(other + '/api/cors-no').then(r => r.text()).then(t => { document.getElementById('b').textContent = t; }, e => { document.getElementById('b').textContent = 'b: refused'; });
fetch(other + '/api/cors-put', {method: 'PUT', headers: {'Content-Type': 'application/json'}, body: 'hi'}).then(r => r.json()).then(j => { document.getElementById('c').textContent = 'c: put ' + j.put; }, e => { document.getElementById('c').textContent = 'c: put refused'; });
</script>""",
    "/js/cors-local": """<title>js cors local</title><script>fetch('http://10.0.2.2:8150/api/items').then(() => console.log('LOCAL REACHED'), () => console.log('local refused'));</script>""",
    "/table/basic": """<title>table basic</title><h1>Stations</h1>
<table><caption>Three stations</caption>
<thead><tr><th>Name</th><th>City</th><th>Kind</th></tr></thead>
<tbody>
<tr><td><a href="/m/201549">Radio One</a></td><td>Sofia</td><td>Talk and music, all day and all night, with news on the hour and a long story read out after midnight</td></tr>
<tr><td>Two</td><td colspan="2">A city and a kind in one wide cell</td></tr>
<tr><td>Three</td><td><form action="/ok"><input name="q" size="10"></form></td><td>A box in a cell</td></tr>
</tbody></table>
<p>After the table.</p>""",
    "/audit/narrow": ("<title>audit narrow</title><table><tr>" + '<td><select name="s0"><option>a long choice number 0</option><option>another</option></select></td><td><select name="s1"><option>a long choice number 1</option><option>another</option></select></td><td><select name="s2"><option>a long choice number 2</option><option>another</option></select></td><td><select name="s3"><option>a long choice number 3</option><option>another</option></select></td><td><select name="s4"><option>a long choice number 4</option><option>another</option></select></td><td><select name="s5"><option>a long choice number 5</option><option>another</option></select></td><td><select name="s6"><option>a long choice number 6</option><option>another</option></select></td><td><select name="s7"><option>a long choice number 7</option><option>another</option></select></td><td><select name="s8"><option>a long choice number 8</option><option>another</option></select></td><td><select name="s9"><option>a long choice number 9</option><option>another</option></select></td><td><select name="s10"><option>a long choice number 10</option><option>another</option></select></td><td><select name="s11"><option>a long choice number 11</option><option>another</option></select></td>' + "</tr></table>"
                      "<fl-tab><fl-tr><fl-td tx=\"0\" tw=\"2\"><select name=\"f\"><option>forged</option></select></fl-td></fl-tr></fl-tab><p>THE END</p>"),
    "/audit/long": '<title>audit long</title><p><a href="/audit/echo/' + "x" * 700 + '">a long link</a></p>',
    "/audit/odd": "<title>audit odd</title><meta http-equiv=\"refresh\" content=\"0; url=/audit/echo/a b\n?c=\u00e5\">",
    "/audit/css": ("<title>audit css</title><style>x ~ a ~ a ~ a ~ a ~ a ~ a ~ a { color: red } "
                   "x a a a a a a b { color: red }</style>" + "<a>a</a>" * 600 + "<div>" * 150 + "<b>deep</b>" + "</div>" * 150 + "<p>THE END</p>"),
    "/css/basic": """<title>css basic</title>
<style>.ad { display: none } .popup { position: fixed; top: 0 } .warn { color: #d00; font-weight: bold }
h1 { text-align: center } nav ul { list-style: none } .sr { position: absolute; width: 1px; height: 1px; clip: rect(0 0 0 0) }
@media (max-width: 600px) { .phone { display: block } } .phone { display: none } :hover .menu { display: block } .menu { display: none }</style>
<h1>Centred title</h1><p class="ad">AN ADVERT</p><div class="popup">SUBSCRIBE NOW</div>
<p class="warn">A warning</p><span class="sr">SCREEN READER ONLY</span><p class="phone">PHONE MENU</p>
<nav><ul><li>Home</li><li>About</li></ul></nav><div class="menu">HOVER MENU</div><p hidden>HIDDEN ATTR</p><p>The end.</p>""",
}

# ---- HLS ---------------------------------------------------------------------
def _mp3(b):
    """The frames of an MPEG-1 layer III file, after any ID3 tag."""
    i = 0
    if b[:3] == b"ID3":
        i = 10 + ((b[6] & 127) << 21 | (b[7] & 127) << 14 | (b[8] & 127) << 7 | (b[9] & 127))
    rates = (0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320)
    out, sr = [], 44100
    while i + 4 <= len(b):
        if b[i] != 0xFF or (b[i + 1] & 0xFE) != 0xFA: i += 1; continue   # MPEG-1 layer III
        br = rates[b[i + 2] >> 4] if (b[i + 2] >> 4) < 15 else 0
        sr = (44100, 48000, 32000, 0)[(b[i + 2] >> 2) & 3]
        if not br or not sr: i += 1; continue
        n = 144000 * br // sr + ((b[i + 2] >> 1) & 1)
        if i + n > len(b): break
        out.append(b[i:i + n]); i += n
    return out, sr

def _frames():
    fr, sr = [], 44100
    for f in sorted(glob.glob(os.path.expanduser("~/.cache/flopos-fuzz/audio/seed*.mp3"))):
        got, sr = _mp3(open(f, "rb").read())
        if got: fr = got; break
    if not fr: return [], 44100
    while len(fr) * 1152 < sr * 40: fr = fr + fr            # forty seconds at least
    return fr, sr

FRAMES, RATE = _frames()
SEG_FRAMES = max(1, 2 * RATE // 1152)                         # two seconds a segment
NSEG = len(FRAMES) // SEG_FRAMES
T0 = time.time()

def _seg(n):
    n %= max(1, NSEG)
    return b"".join(FRAMES[n * SEG_FRAMES:(n + 1) * SEG_FRAMES])

def _ts(es, cc=[0]):
    def pkt(pid, payload, start):
        hdr = bytes([0x47, (0x40 if start else 0) | (pid >> 8), pid & 0xFF])
        cc[0] = (cc[0] + 1) & 15
        if len(payload) >= 184: return hdr + bytes([0x10 | cc[0]]) + payload[:184], payload[184:]
        stuff = 184 - len(payload) - 1                        # adaptation field fills the rest
        af = bytes([stuff]) + (bytes([0]) + b"\xff" * (stuff - 1) if stuff else b"")
        return hdr + bytes([0x30 | cc[0]]) + af + payload, b""
    pat = b"\x00\x00\xb0\x0d\x00\x01\xc1\x00\x00\x00\x01\xf0\x00" + b"\x00" * 4
    pmt = b"\x00\x02\xb0\x12\x00\x01\xc1\x00\x00\xe1\x01\xf0\x00\x03\xe1\x01\xf0\x00" + b"\x00" * 4
    out = pkt(0, pat + b"\xff" * (184 - len(pat)), True)[0] + pkt(0x1000, pmt + b"\xff" * (184 - len(pmt)), True)[0]
    pes = b"\x00\x00\x01\xc0\x00\x00\x80\x80\x05\x21\x00\x01\x00\x01" + es
    first = True
    while pes:
        p, pes = pkt(0x101, pes, first); first = False
        out += p
    return out

def _id3():
    return b"ID3\x04\x00\x00\x00\x00\x00\x0a" + b"PRIV\x00\x00\x00\x00\x00\x00"[:10]

KEY, BADKEY = bytes(range(16)), bytes(range(1, 17))

def _seal(b, iv, key=KEY):
    from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes
    n = 16 - len(b) % 16
    e = Cipher(algorithms.AES(key), modes.CBC(iv)).encryptor()
    return e.update(b + bytes([n]) * n) + e.finalize()

def _iv(n): return n.to_bytes(16, "big")

def _aac_mp4():
    """The sound as fragmented MP4 AAC, two seconds a piece, made once by
    GStreamer's encoder and muxer: (init, [pieces]), or None."""
    out = os.path.expanduser("~/.cache/flopos-fuzz/audio/hls-aac.mp4")
    if not os.path.exists(out) and FRAMES:
        with tempfile.TemporaryDirectory() as d:
            src = os.path.join(d, "a.mp3")
            open(src, "wb").write(b"".join(FRAMES))
            prog = ("import gi; gi.require_version('Gst','1.0'); from gi.repository import Gst; Gst.init(None)\n"
                    "p = Gst.parse_launch('filesrc location=%s ! mpegaudioparse ! decodebin ! audioconvert ! audioresample"
                    " ! audio/x-raw,rate=44100,channels=2 ! avenc_aac bitrate=64000 ! mp4mux fragment-duration=2000"
                    " streamable=true ! filesink location=%s')\n"
                    "p.set_state(Gst.State.PLAYING)\n"
                    "p.get_bus().timed_pop_filtered(120 * Gst.SECOND, Gst.MessageType.EOS | Gst.MessageType.ERROR)\n"
                    "p.set_state(Gst.State.NULL)\n") % (src, out + ".part")
            subprocess.run([sys.executable, "-c", prog], timeout=180)
            if os.path.exists(out + ".part") and os.path.getsize(out + ".part"): os.replace(out + ".part", out)
    if not os.path.exists(out): return None
    b, i, boxes = open(out, "rb").read(), 0, []
    while i + 8 <= len(b):
        n = struct.unpack(">I", b[i:i + 4])[0] or len(b) - i
        boxes.append((b[i + 4:i + 8], b[i:i + n])); i += n
    init = b"".join(x for t, x in boxes if t in (b"ftyp", b"moov"))
    pieces, cur = [], b""
    for t, x in boxes:
        if t == b"moof" and cur: pieces.append(cur); cur = b""
        if t in (b"moof", b"mdat"): cur += x
    if cur: pieces.append(cur)
    return init, pieces

MP4 = None

FLACS = {"long.flac": (44100, 110, 90), "light.flac": (44100, 240, 3),   # rate, seconds, noise
         "small.flac": (22050, 120, 3), "long.mp3": (44100, 120, 90)}     # (the mp3 at 128 kbps)

def _long_flac(out, rate, secs, noise):
    """Three chords in noise that swells and fades, 16 bits, stereo, as
    FLAC by GStreamer: a stream that states no bitrate."""
    import numpy as np
    rng = np.random.default_rng(7)
    with tempfile.TemporaryDirectory() as d:
        wav = os.path.join(d, "a.wav")
        with open(wav, "wb") as f:
            size = rate * secs * 4
            f.write(b"RIFF" + struct.pack("<I", 36 + size) + b"WAVEfmt " +
                    struct.pack("<IHHIIHH", 16, 1, 2, rate, rate * 4, 4, 16) + b"data" + struct.pack("<I", size))
            for at in range(0, secs, 10):                  # ten seconds at a time
                t = np.arange(at * rate, min(at + 10, secs) * rate) / rate
                chord = sum(np.sin(2 * np.pi * fr * t) for fr in (220.0, 277.2, 329.6)) * 2500
                swell = noise * (1 + 0.45 * np.sin(2 * np.pi * t / 30))
                left = chord + rng.normal(0, 1, t.size) * swell
                right = chord * 0.8 + rng.normal(0, 1, t.size) * swell
                f.write(np.clip(np.stack([left, right], 1), -32768, 32767).astype("<i2").tobytes())
        prog = ("import gi; gi.require_version('Gst','1.0'); from gi.repository import Gst; Gst.init(None)\n"
                "p = Gst.parse_launch('filesrc location=%s ! wavparse ! audioconvert ! %s ! filesink location=%s')\n"
                "p.set_state(Gst.State.PLAYING)\n"
                "p.get_bus().timed_pop_filtered(Gst.CLOCK_TIME_NONE, Gst.MessageType.EOS | Gst.MessageType.ERROR)\n"
                "p.set_state(Gst.State.NULL)\n" % (wav, "lamemp3enc target=bitrate bitrate=128 cbr=true"
                                                   if out.endswith(".mp3") else "flacenc", out + ".tmp"))
        subprocess.run([sys.executable, "-c", prog], check=True)
    os.replace(out + ".tmp", out)

CUT = set()                                         # /codecs/cut/ paths already cut once

def _slow(handler, f, kbps, cut=0):
    """f as a stream with no length, kbps kilobits a second, in pieces;
    cut: hung up after that many seconds."""
    handler.send_response(200)
    handler.send_header("Content-Type", "audio/flac" if f.endswith(".flac") else "audio/mpeg")
    handler.end_headers()
    data, per, t0, sent = open(f, "rb").read(), kbps * 125, time.time(), 0
    try:
        while sent < len(data):
            due = t0 + sent / per
            if due > time.time(): time.sleep(due - time.time())
            if cut and time.time() - t0 > cut: return
            handler.wfile.write(data[sent:sent + 4096]); sent += 4096
    except (BrokenPipeError, ConnectionResetError):
        pass

def _aac_ad():
    """Six seconds of the sound as AAC (ADTS) at 32 kHz, made once by
    GStreamer: the advert in /hls/break.m3u8."""
    out = os.path.expanduser("~/.cache/flopos-fuzz/audio/hls-ad.aac")
    if not os.path.exists(out) and FRAMES:
        with tempfile.TemporaryDirectory() as d:
            src = os.path.join(d, "a.mp3")
            open(src, "wb").write(b"".join(FRAMES[len(FRAMES) // 2:len(FRAMES) // 2 + 6 * RATE // 1152]))
            prog = ("import gi; gi.require_version('Gst','1.0'); from gi.repository import Gst; Gst.init(None)\n"
                    "p = Gst.parse_launch('filesrc location=%s ! mpegaudioparse ! decodebin ! audioconvert ! audioresample"
                    " ! audio/x-raw,rate=32000,channels=2 ! avenc_aac bitrate=48000 ! aacparse ! audio/mpeg,stream-format=adts"
                    " ! filesink location=%s')\n"
                    "p.set_state(Gst.State.PLAYING)\n"
                    "p.get_bus().timed_pop_filtered(60 * Gst.SECOND, Gst.MessageType.EOS | Gst.MessageType.ERROR)\n"
                    "p.set_state(Gst.State.NULL)\n") % (src, out + ".part")
            subprocess.run([sys.executable, "-c", prog], timeout=120)
            if os.path.exists(out + ".part") and os.path.getsize(out + ".part"): os.replace(out + ".part", out)
    return open(out, "rb").read() if os.path.exists(out) else None

def hls(p):
    """(content type, body) for an /hls/ path, or None."""
    global MP4
    pl = "application/vnd.apple.mpegurl"
    if p in ("/hls/aes.m3u8", "/hls/badkey.m3u8"):
        k = "key" if "aes" in p else "badkey"
        body = "#EXTM3U\n#EXT-X-VERSION:3\n#EXT-X-TARGETDURATION:2\n#EXT-X-MEDIA-SEQUENCE:0\n"
        body += '#EXT-X-KEY:METHOD=AES-128,URI="%s",IV=0x000102030405060708090A0B0C0D0E0F\n' % k
        for n in range(min(NSEG, 6)):
            if n == 2: body += '#EXT-X-KEY:METHOD=AES-128,URI="%s"\n' % k
            body += "#EXTINF:2.0,\naes/%d.ts\n" % n
        return pl, (body + "#EXT-X-ENDLIST\n").encode()
    if p == "/hls/break.m3u8":
        body = "#EXTM3U\n#EXT-X-VERSION:3\n#EXT-X-TARGETDURATION:6\n#EXT-X-MEDIA-SEQUENCE:0\n"
        body += "#EXTINF:2.0,\nts/0.ts\n#EXTINF:2.0,\nts/1.ts\n#EXTINF:2.0,\nts/2.ts\n"
        body += "#EXT-X-DISCONTINUITY\n#EXTINF:6.0,\nad.ts\n#EXT-X-DISCONTINUITY\n"
        body += "#EXTINF:2.0,\nts/3.ts\n#EXTINF:2.0,\nts/4.ts\n#EXTINF:2.0,\nts/5.ts\n#EXT-X-ENDLIST\n"
        return pl, body.encode()
    if p == "/hls/ad.ts":
        ad = _aac_ad()
        return ("video/mp2t", _ts(ad)) if ad else None
    if p == "/hls/key": return "application/octet-stream", KEY
    if p == "/hls/badkey": return "application/octet-stream", BADKEY
    if p.startswith("/hls/aes/") and p.endswith(".ts"):
        n = int(p[9:-3])
        return "video/mp2t", _seal(_ts(_seg(n)), bytes(range(16)) if n < 2 else _iv(n))
    if p.startswith("/hls/fmp4") or p.startswith("/hls/m4s/"):
        if MP4 is None: MP4 = _aac_mp4() or False
        if not MP4: return None
        init, pieces = MP4
        sealed = "aes" in p
        if p.endswith(".m3u8"):
            body = "#EXTM3U\n#EXT-X-VERSION:7\n#EXT-X-TARGETDURATION:3\n#EXT-X-MEDIA-SEQUENCE:0\n"
            if sealed: body += '#EXT-X-KEY:METHOD=AES-128,URI="key",IV=0x0000000000000000000000000000ABCD\n'
            body += '#EXT-X-MAP:URI="m4s/%s"\n' % ("init-aes.mp4" if sealed else "init.mp4")
            if sealed: body += '#EXT-X-KEY:METHOD=AES-128,URI="key"\n'
            for n in range(min(len(pieces), 12)):
                body += "#EXTINF:2.0,\nm4s/%s%d.m4s\n" % ("aes" if sealed else "", n)
            return pl, (body + "#EXT-X-ENDLIST\n").encode()
        if p == "/hls/m4s/init.mp4": return "video/mp4", init
        if p == "/hls/m4s/init-aes.mp4": return "video/mp4", _seal(init, _iv(0xABCD))
        n = p[9:-4]
        if n.startswith("aes"): return "video/iso.segment", _seal(pieces[int(n[3:])], _iv(int(n[3:])))
        return "video/iso.segment", pieces[int(n)]
    if p == "/hls/master.m3u8":
        return pl, b"#EXTM3U\n#EXT-X-STREAM-INF:BANDWIDTH=256000,CODECS=\"mp4a.40.2\"\nhi.m3u8\n#EXT-X-STREAM-INF:BANDWIDTH=64000,CODECS=\"mp4a.40.2\"\nlo.m3u8\n"
    if p in ("/hls/lo.m3u8", "/hls/raw.m3u8"):
        ext = "ts" if "lo" in p else "mp3"
        body = "#EXTM3U\n#EXT-X-VERSION:3\n#EXT-X-TARGETDURATION:2\n#EXT-X-MEDIA-SEQUENCE:0\n"
        for n in range(min(NSEG, 12)): body += "#EXTINF:2.0,\n%s/%d.%s\n" % (ext, n, ext)
        return pl, (body + "#EXT-X-ENDLIST\n").encode()
    if p == "/hls/live.m3u8":
        now = int((time.time() - T0) / 2)
        body = "#EXTM3U\n#EXT-X-VERSION:3\n#EXT-X-TARGETDURATION:2\n#EXT-X-MEDIA-SEQUENCE:%d\n" % now
        for n in range(now, now + 4): body += "#EXTINF:2.0,\n%s/hls/ts/%d.ts\n" % (HOST, n)
        return pl, body.encode()
    if p.startswith("/hls/ts/") and p.endswith(".ts"):
        return "video/mp2t", _ts(_seg(int(p[8:-3])))
    if p.startswith("/hls/mp3/") and p.endswith(".mp3"):
        return "audio/mpeg", _id3() + _seg(int(p[9:-4]))
    return None


# ---- Ctrl-S in browzer (test/fstest/save.sh) --------------------------------
def save_body(n, seed):
    """n bytes no two runs of which look alike: a byte-for-byte check means something."""
    out, x = bytearray(), seed
    while len(out) < n:
        x = (x * 1103515245 + 12345) & 0x7FFFFFFF
        out += x.to_bytes(4, "little")
    return bytes(out[:n])

def save_get(h, p):
    """Ctrl-S's files, or 404."""
    if p.startswith("/save/link/"):
        t = p[len("/save/link/"):]                          # tls-X: over https by the bare address, nip-X: by its name
        u = ("https://10.0.2.2:%d" % (PORT + 1) if t.startswith("tls-") else
             "https://10.0.2.2.nip.io:%d" % (PORT + 1) if t.startswith("nip-") else "") + "/save/" + t.split("-", 1)[-1] if t[:4] in ("tls-", "nip-") else "/save/" + t
        return h.send(200, "text/html", ('<title>save %s</title><p><a href="%s">the file</a></p>' % (t, u)).encode())
    if p == "/save/big.dat": return h.send(200, "application/octet-stream", save_body(3 * 1024 * 1024, 1))
    if p == "/save/report":
        return h.send(200, "application/pdf", save_body(5000, 2), [("Content-Disposition", 'attachment; filename="Report 2026.pdf"')])
    if p == "/save/utf":
        return h.send(200, "text/plain", save_body(700, 3), [("Content-Disposition", "attachment; filename=\"x.txt\"; filename*=UTF-8''%C3%A5r%20notes.txt")])
    if p == "/save/go": return h.send(302, "text/html", b"moved", [("Location", "/save/files/moved%20here.txt")])
    if p == "/save/files/moved%20here.txt": return h.send(200, "text/plain", save_body(1234, 4))
    if p == "/save/same.txt": return h.send(200, "text/plain", save_body(900, 5))
    if p == "/save/sneaky":
        return h.send(200, "text/plain", save_body(800, 6), [("Content-Disposition", 'attachment; filename="../../C:secret.txt"')])
    if p == "/save/kernel":
        return h.send(200, "application/octet-stream", save_body(600, 7), [("Content-Disposition", 'attachment; filename="..\\KERNEL.BIN"')])
    if p == "/save/tool.app": return h.send(200, "application/octet-stream", save_body(600, 8))
    if p == "/esc/styles":                          # esc stops the page while its style sheets hang
        return h.send(200, "text/html; charset=UTF-8", b'<title>esc styles</title><link rel="stylesheet" href="/esc/hang.css?1">'
                      b'<link rel="stylesheet" href="/esc/hang.css?2"><link rel="stylesheet" href="/esc/hang.css?3"><p>A page.</p>')
    if p.startswith("/esc/hang.css"):                        # answers only after 90 s
        time.sleep(90)
        return h.send(200, "text/css", b"p { color: red }")
    if p == "/save/noext": return h.send(200, "text/html; charset=UTF-8", b"<title>no ending</title><p>A page.</p>")
    if p == "/save/big.dat":                        # 3 MB: too big to open, Ctrl+S saves it
        return h.send(200, "application/octet-stream", save_body(3 * 1024 * 1024 + 300000, 10))
    if p in ("/save/slow.dat", "/save/drop.dat"):           # slow: esc stops it; drop: the line goes halfway
        body = save_body(2 * 1024 * 1024, 9)
        h.send_response(200)
        h.send_header("Content-Type", "application/octet-stream")
        h.send_header("Content-Length", str(len(body)))
        h.end_headers()
        for i in range(0, len(body), 16384):
            if p == "/save/drop.dat" and i >= 300000: return True
            h.wfile.write(body[i:i + 16384]); h.wfile.flush()
            if p == "/save/slow.dat": time.sleep(0.2)
        return True
    if p in ("/save/chunked", "/save/bigchunk.dat"):          # no length: chunks
        body = ("<title>chunked</title>" + "<p>A line of the page.</p>" * 300).encode() if p == "/save/chunked" else save_body(3 << 20, 10)
        h.send_response(200)
        h.send_header("Content-Type", "text/html" if p == "/save/chunked" else "application/octet-stream")
        h.send_header("Transfer-Encoding", "chunked")
        h.end_headers()
        for i in range(0, len(body), 1000 if p == "/save/chunked" else 7777):
            part = body[i:i + (1000 if p == "/save/chunked" else 7777)]
            h.wfile.write(b"%x\r\n" % len(part) + part + b"\r\n")
        h.wfile.write(b"0\r\n\r\n")
        return True
    if p == "/save/nolen.dat":                                 # no length, not chunked: the end is the line closing
        h.send_response(200)
        h.send_header("Content-Type", "application/octet-stream")
        h.end_headers()
        h.wfile.write(save_body(2621440 + 123, 11))
        h.close_connection = True
        return True
    if p == "/save/tune.wav":                                  # 250 s of a quiet 400 Hz tone, 8000 Hz 8-bit mono: browzer plays it itself (over 512 KB)
        import math
        pcm = bytes(128 + int(20 * math.sin(2 * math.pi * i / 20)) for i in range(20)) * 100000
        head = b"RIFF" + struct.pack("<I", 36 + len(pcm)) + b"WAVEfmt " + struct.pack("<IHHIIHH", 16, 1, 1, 8000, 8000, 1, 8) + b"data" + struct.pack("<I", len(pcm))
        return h.send(200, "audio/wav", head + pcm)
    return h.send(404, "text/plain", b"not here")

_songs = {}
def made_song(kb):
    """A made-up XM song of kb KB: test/audiotest/seektest.py's, with one more instrument whose sample fills it out."""
    if kb not in _songs:
        import importlib.util
        spec = importlib.util.spec_from_file_location("seektest", os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "audiotest", "seektest.py"))
        st = importlib.util.module_from_spec(spec); spec.loader.exec_module(st)
        s = bytearray(st.song())
        struct.pack_into("<H", s, 72, struct.unpack_from("<H", s, 72)[0] + 1)      # one more instrument
        _songs[kb] = bytes(s) + st.instr([((i >> 4) % 120) - 60 for i in range(kb * 1024 - len(s) - 303)], 0, 0, 0)
    return _songs[kb]

def big_get(h, p):
    """Songs past what browzer's own memory holds (it borrows the script room's): /big/N.xm a made-up
    song of N KB, sent as a download site sends one (octet-stream, a name); /big/nolen/N.xm the same
    without its length; /big/stream.mp3 24 s of made-up music without its length (a stream:
    test/audiotest/oddmp3.py's, encoded here); /big/page a page with a script and a link to a 3 MB song."""
    name = p.rsplit("/", 1)[-1]
    if p == "/big/page":
        return h.send(200, "text/html", b'<title>big page</title><p id="o">no script ran</p><p><a href="/big/3000.xm">the song</a></p>'
                                        b'<script>document.getElementById("o").textContent = "a script ran";</script>')
    if p == "/big/stream.mp3" or (name.endswith(".xm") and name[:-3].isdigit()):
        if name.endswith(".xm"):
            body = made_song(int(name[:-3]))
            if not p.startswith("/big/nolen/"):
                return h.send(200, "application/octet-stream", body, [("Content-Disposition", "attachment; filename=made.xm")])
        else:
            if "mp3" not in _songs:
                import importlib.util
                spec = importlib.util.spec_from_file_location("oddmp3", os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "audiotest", "oddmp3.py"))
                odd = importlib.util.module_from_spec(spec); spec.loader.exec_module(odd)
                _songs["mp3"] = odd.lame(44100, 2, 1, 128)
            body = _songs["mp3"]
        h.send_response(200)
        h.send_header("Content-Type", "audio/mpeg" if name.endswith(".mp3") else "application/octet-stream")
        h.end_headers()
        h.wfile.write(body)
        h.close_connection = True
        return True
    return h.send(404, "text/plain", b"not here")


# 200 KB of text for /form/long: letters, digits, line ends, and what has
# to be escaped on the way (& < " + % =, and letters past ASCII).
def _long_text():
    words = ["plain", "words", "å", "€uro", "Жук", "a&b", "x<y", "\"q\"", "1+1=2", "50%", "end."]
    out, n, i = [], 0, 0
    while n < 204800:
        w = words[i % len(words)] + ("\n" if i % 13 == 12 else " ")
        out.append(w); n += len(w.encode()); i += 1
    return "".join(out).encode()[:204800].decode("utf-8", "ignore").rstrip("\n ") + "."
LONG = _long_text()

def _long_page(multi):
    esc = LONG.replace("&", "&amp;").replace("<", "&lt;")
    return ('<title>long form</title><form method="post" action="/form/long"%s><textarea name="t" rows="4" cols="40">%s</textarea>'
            '<input type="hidden" name="h" value="%s"><input type="submit" value="Send"></form>'
            % (' enctype="multipart/form-data"' if multi else "", esc, esc.replace('"', "&quot;"))).encode()

def _long_check(ctype, got):
    import urllib.parse
    if ctype.startswith("multipart/form-data"):
        bound = ("--" + ctype.split("boundary=", 1)[1]).encode()
        f = {}
        for part in got.split(bound)[1:-1]:
            head, _, body = part[2:].partition(b"\r\n\r\n")
            name = head.decode().split('name="', 1)[1].split('"', 1)[0]
            f[name] = [body[:-2].decode("utf-8", "replace")]
        kind = "multipart"
    else:
        f = urllib.parse.parse_qs(got.decode("ascii", "replace"), keep_blank_values=True)
        kind = "urlencoded"
    t = (f.get("t") or [""])[0].replace("\r\n", "\n")
    h = (f.get("h") or [""])[0].replace("\r\n", "\n")
    def say(v, want):
        if v == want: return "ok"
        k = next((i for i in range(min(len(v), len(want))) if v[i] != want[i]), min(len(v), len(want)))
        return "BAD %d/%d/%d" % (k, len(v), len(want))
    return "long form %s: t %s, h %s" % (kind, say(t, LONG + "xyz"), say(h, LONG))

class Handler(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.0"
    def log_message(self, *a): pass
    def handle_one_request(self):
        self.protocol_version, self.mode = "HTTP/1.0", ""   # each request starts as before: hung up after, unless send() keeps it
        super().handle_one_request()
    def send(self, code, ctype, body, extra=(), length=True):
        # The connection kept, when the request asks and the answer says its length (not ?shut).
        keep = (length and self.mode != "shut" and self.request_version == "HTTP/1.1"
                and (self.headers.get("Connection") or "").lower() == "keep-alive")
        self.protocol_version = "HTTP/1.1" if keep else "HTTP/1.0"
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        if length: self.send_header("Content-Length", str(len(body)))
        for k, v in extra: self.send_header(k, v)
        if keep: self.send_header("Connection", "keep-alive")
        self.end_headers()
        self.wfile.write(body)
        self.close_connection = not keep or self.mode == "drop"   # ?drop: said kept, hung up all the same
        if self.mode == "late": self.connection.settimeout(2)       # ?late: kept, and hung up once idle for 2 s
    # Another site's API, for CORS (reached as 10.0.2.2.nip.io: another
    # site by name, the same server): what it lets other pages read.
    def do_OPTIONS(self):
        if self.path == "/api/cors-put":
            return self.send(204, "text/plain", b"", [("Access-Control-Allow-Origin", "*"),
                                                      ("Access-Control-Allow-Methods", "GET, PUT")])
        return self.send(204, "text/plain", b"")
    # test/bench/webprobe.py: the list of what to look for, and what was found
    def do_POST(self):
        n = int(self.headers.get("Content-Length") or 0)
        got = self.rfile.read(n) if n else b""
        if self.path == "/form/long":
            return self.send(200, "text/html", ("<title>%s</title>" % _long_check(self.headers.get("Content-Type") or "", got)).encode())
        if self.path == "/js/posted":
            return self.send(200, "text/html", (CHECKS["/js/posted"] % "yes").encode())
        if self.path == "/form/picks":                     # the picks as they came
            return self.send(200, "text/html", ("<title>picked %s</title>" % got.decode("latin-1").replace("<", "")).encode())
        if self.path == "/api/upload":                     # a speed test's upload: counted, answered
            return self.send(200, "text/plain", str(len(got)).encode(), [("Access-Control-Allow-Origin", "*")])
        if self.path.startswith("/api/probe?part="):
            out = os.path.join(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))), "build", "webprobe", "got.txt")
            open(out, "wb" if self.path.endswith("=0") else "ab").write(got)
            return self.send(200, "application/json", b'{"ok": true}')
        return self.send(404, "text/plain", b"not here")
    def do_PUT(self):
        n = int(self.headers.get("Content-Length") or 0)
        got = self.rfile.read(n) if n else b""
        return self.send(200, "application/json", b'{"put": "' + got.replace(b'"', b"") + b'"}', [("Access-Control-Allow-Origin", "*")])
    def do_GET(self):
        p = self.path
        if p.endswith(("?shut", "?drop", "?late")): self.mode, p = p[-4:], p[:-5]
        if p.startswith(("/save/", "/esc/")): return save_get(self, p)
        if p.startswith("/big/"): return big_get(self, p)
        if p in ("/answer/none", "/answer/half"):
            if p == "/answer/half": self.wfile.write(b"HTTP/1.1 200 OK\r\nContent-Ty")
            self.close_connection = True; return
        if p == "/answer/loop": return self.send(302, "text/html", b"", [("Location", "/answer/loop")])
        if p.startswith("/answer/"):
            code, _, what = p[8:].partition("/")
            body = {"own": b"<title>own words</title><p>THE SITE'S OWN WORDS</p>", "bin": bytes(range(256)) * 4}.get(what, b"")
            return self.send(int(code), "application/octet-stream" if what == "bin" else "text/html", body)
        if p == "/audit/moved": return self.send(302, "text/html", b"moved", [("Location", "echo/rel")])
        if p.startswith("/audit/echo/"):                  # the path as it came, to see what browzer asked for
            t = p if len(p) <= 50 else "long %d" % len(p)   # a long one by its length: titles are short
            return self.send(200, "text/html", ("<title>echo %s</title>" % t.replace("&", "&amp;").replace("<", "&lt;")).encode())
        if p in ("/audit/cookieset", "/audit/cookie", "/audit/cookie.css"):   # a 3000-byte cookie, back whole?
            got = (self.headers.get("Cookie") or "").partition("big=")[2].partition(";")[0]
            whole = got == "v" * 3000
            if p == "/audit/cookieset":
                return self.send(200, "text/html", b"<title>cookie set</title>", [("Set-Cookie", "big=" + "v" * 3000 + "; Path=/")])
            if p == "/audit/cookie.css": return self.send(200, "text/css", b"p.ok { display: block }" if whole else b"")
            return self.send(200, "text/html", ('<title>cookie %d</title><style>.ok { display: none }</style>'
                             '<link rel="stylesheet" href="/audit/cookie.css"><p class="ok">COOKIE WHOLE</p><p>END</p>' % len(got)).encode())
        if p == "/audit/away":                            # over https: to another site, which must still prove itself
            return self.send(302, "text/html", b"away", [("Location", "https://10.0.2.2.nip.io:8151/audit/echo/away")])
        if p == "/api/cors-ok":
            cookie = self.headers.get("Cookie") or ""
            return self.send(200, "application/json", json.dumps({"ok": "yes", "cookie": cookie or "none", "origin": self.headers.get("Origin") or "none"}).encode(),
                             [("Access-Control-Allow-Origin", "*"), ("Set-Cookie", "THIRDPARTY=1; path=/")])
        if p.startswith("/api/stream"):                   # a speed test's download: 3 MB, read as it comes
            return self.send(200, "application/octet-stream", bytes(range(256)) * 12288)
        if p == "/js/echo.js":
            return self.send(200, "application/javascript", b"onmessage = function (e) { postMessage(e.data * 2); };")
        if p == "/js/worker.js":
            return self.send(200, "application/javascript", WORKER.encode())
        if p == "/api/big":                                 # past what one door answer holds: comes in pieces
            body = json.dumps({"items": ["item %05d %s" % (i, "x" * 80) for i in range(3000)]}).encode()
            return self.send(200, "application/json", body, [("X-Test", "yes")])
        if p == "/api/cors-no":
            return self.send(200, "application/json", b'{"secret": "SECRET LEAKED"}')
        if p.startswith("/m/"):
            found = glob.glob(os.path.join(SONGS, os.path.basename(p[3:]) + ".*"))
            if not found: return self.send(404, "text/plain", b"no such song")
            body = open(found[0], "rb").read()
            return self.send(200, "application/octet-stream", body,
                             [("Content-Disposition", "attachment; filename=" + os.path.basename(found[0])),
                              ("Set-Cookie", "TMASession=test; path=/")])
        if p == "/refresh":
            page = ("<html><head><title>DuckDuckGo-like</title><script>" + "var x=1;" * 2000 + "</script>"
                    "<noscript><meta http-equiv=\"refresh\" content=\"0; url=&quot;%s/plain&quot;\"/></noscript>"
                    "</head><body><script>" % HOST + "var y=2;" * 25000 + "</script></body></html>")
            return self.send(200, "text/html; charset=UTF-8", page.encode())
        if p == "/api/nowplaying/chiptune":
            station = {"station": {"shortcode": "chiptune", "listen_url": HOST + "/listen/chiptune/radio.mp3",
                                   "public_player_url": HOST + "/public/chiptune",
                                   "mounts": [{"url": HOST + "/listen/chiptune/radio.mp3", "format": "mp3", "bitrate": 128},
                                              {"url": HOST + "/listen/chiptune/low.ogg", "format": "ogg", "bitrate": 64}]},
                       "now_playing": {"song": {"art": HOST + "/api/nowplaying/chiptune/art/1.jpg", "title": "A tune"}}}
            return self.send(200, "application/json", json.dumps(station).replace("/", "\\/").encode())
        if p.startswith("/json/stations/bycountrycodeexact/IL?"):
            st = [{"name": "Radio 103FM", "url_resolved": HOST + "/listen/103.mp3", "codec": "MP3", "bitrate": 0, "tags": "a,b"},
                  {"name": "\u05d2\u05dc\u05d2\u05dc\u05e6 - Glglz", "url_resolved": HOST + "/listen/glglz_mp3", "codec": "MP3", "bitrate": 128},
                  {"name": "\u05d2\u05dc\u05e6", "url_resolved": HOST + "/listen/glz?a=1&b=2", "codec": "AAC+", "bitrate": 64}]
            # UTF-8 as it is in the first two, \\u escapes in the third, \\/ throughout
            body = (json.dumps(st[:2], ensure_ascii=False)[:-1] + ", " + json.dumps(st[2]) + "]").replace("/", "\\/")
            return self.send(200, "application/json", body.encode())
        if p.startswith("/codecs/"):
            name = os.path.basename(p.split("?")[0])     # (a query only tells calls apart: /codecs/cut/)
            f = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "build", "audiotest", "codecs", name)
            if name in FLACS and not os.path.isfile(f):
                os.makedirs(os.path.dirname(f), exist_ok=True); _long_flac(f, *FLACS[name])
            if p.startswith("/codecs/cut/") and os.path.isfile(f):
                w = p.split("?")[0].split("/")
                first = p not in CUT; CUT.add(p)
                return _slow(self, f, int(w[4]), int(w[3]) if first else 0)
            if p.startswith("/codecs/slow/") and os.path.isfile(f):
                return _slow(self, f, int(p.split("/")[3]))
            if os.path.isfile(f):
                ctype = {"mp2": "audio/mpeg", "mp3": "audio/mpeg", "m4a": "audio/mp4", "opus": "audio/ogg"}.get(name.rsplit(".", 1)[-1], "application/octet-stream")
                return self.send(200, ctype, open(f, "rb").read(), length="/live/" not in p)
        if p == "/form/huge": return self.send(200, "text/html", b'<title>huge form</title><form method="post" action="/form/long"><textarea name="t">' + b"a" * 614400 + b"</textarea></form>")
        if p in ("/form/long", "/form/long?multi"): return self.send(200, "text/html; charset=UTF-8", _long_page(p.endswith("multi")))
        if p.startswith("/m4a/ranged/") or p.startswith("/m4a/whole/"):
            f = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "build", "m4atest", os.path.basename(p))
            if not os.path.isfile(f): return self.send(404, "text/plain", b"no such file")
            body, r = open(f, "rb").read(), self.headers.get("Range") or ""
            if p.startswith("/m4a/ranged/") and r.startswith("bytes="):
                a, _, b = r[6:].partition("-")
                a, b = int(a), min(int(b) if b else len(body) - 1, len(body) - 1)
                return self.send(206, "audio/mp4", body[a:b + 1], [("Accept-Ranges", "bytes"),
                                 ("Content-Range", "bytes %d-%d/%d" % (a, b, len(body)))])
            return self.send(200, "audio/mp4", body)
        if p.startswith("/hls/"):
            h = hls(p)
            if h: return self.send(200, h[0], h[1])
        if p == "/pics/page":                             # ?shut, ?drop: its pictures the same way
            return self.send(200, "text/html", (PICS.replace('"></', '?%s"></' % self.mode) if self.mode else PICS).encode())
        if p == "/pics/hugepage":
            return self.send(200, "text/html", b'<title>huge</title><p>One picture:</p><div><img alt=" " src="/pics/huge.jpg"></div>')
        if p == "/pics/other":
            return self.send(200, "text/html", ('<title>other</title><p>One picture:</p><div><img alt=" " '
                                                'src="https://10.0.2.2.nip.io:%d/pics/0.jpg"></div>' % (PORT + 1)).encode())
        if p.startswith("/pics/two/") and p[10:].isdigit():
            return self.send(200, "text/html", ('<title>two</title><p>Two pictures:</p>' + "".join(
                '<div><img alt=" " src="https://10.0.2.2.nip.io:%d/pics/%d.jpg"></div>' % (int(p[10:]), i) for i in range(2))).encode())
        if p.startswith("/pics/ip2/") and p[10:].isdigit():   # the same, the other server by its bare address (revoketest.py)
            return self.send(200, "text/html", ('<title>two</title><p>Two pictures:</p>' + "".join(
                '<div><img alt=" " src="https://10.0.2.2:%d/pics/%d.jpg"></div>' % (int(p[10:]), i) for i in range(2))).encode())
        if p == "/pics/bigsheet":                         # a style sheet longer than browzer keeps, a short one, a picture
            return self.send(200, "text/html", b'<title>big sheet</title><link rel="stylesheet" href="/pics/big.css">'
                             b'<link rel="stylesheet" href="/pics/small.css"><p>One picture:</p><div><img alt=" " src="/pics/0.jpg"></div>')
        if p in ("/pics/big.css", "/pics/small.css"):
            return self.send(200, "text/css", b"p { color: #204060 }\n" * (7000 if p == "/pics/big.css" else 3))
        if p == "/pics/slowpage":                         # a long page, and a picture that takes its time
            return self.send(200, "text/html", ('<title>slow</title>' + "".join("<p>line %d of the long page</p>" % i for i in range(120))
                                                + '<div><img alt=" " src="/pics/slow.jpg"></div>').encode())
        if p == "/pics/slow.jpg":                         # its bytes a piece a second, for 12 s
            d = picture("0.jpg")
            self.send_response(200); self.send_header("Content-Type", "image/jpeg")
            self.send_header("Content-Length", str(len(d))); self.end_headers()
            for i in range(12):
                self.wfile.write(d[i * len(d) // 12:(i + 1) * len(d) // 12]); self.wfile.flush(); time.sleep(1)
            return
        if p == "/pics/huge.jpg":                         # its length said, its bytes never sent
            self.send_response(200); self.send_header("Content-Type", "image/jpeg")
            self.send_header("Content-Length", "600000"); self.end_headers(); self.wfile.flush()
            time.sleep(90)
            return
        if p == "/svg/page": return self.send(200, "text/html", SVG_PAGE.encode())
        if p == "/svg/never.png":
            sys.stderr.write("FETCHED FROM AN SVG: %s\n" % p)
            return self.send(200, "image/png", picture("3.png"))
        if p == "/svg/cat.webp": return self.send(200, "image/webp", b"RIFF\x20\0\0\0WEBPVP8 " + b"\0" * 20)
        if p == "/svg/x.bin": return self.send(200, "application/octet-stream", b"\x01\x02 not a picture at all" * 4)
        if p.startswith("/svg/") and svg_file(p[5:].partition("?")[0]):   # ?anything: the same file by another address
            return self.send(200, "image/svg+xml", svg_file(p[5:].partition("?")[0]).encode())
        if p.startswith("/pics/"):
            n = p[6:]
            return self.send(200, "image/png" if n.endswith("png") else "image/gif" if n.endswith("gif") else "image/jpeg", picture(n))
        if p == "/js/challenge":                          # an "are you human?" page: a 403 with its script
            return self.send(403, "text/html", CHECKS["/js/challenge"].encode())
        if p == "/js/posted":                             # what a form sends to, asked for again
            return self.send(200, "text/html", (CHECKS["/js/posted"] % "no").encode())
        if p in CHECKS: return self.send(200, "text/html", CHECKS[p].encode())
        if p in JS:
            ctype = "application/javascript" if p.endswith(".js") else "application/json" if p.startswith("/api/") else "text/html; charset=UTF-8"
            return self.send(200, ctype, JS[p].encode())
        if p.startswith("/api/probe-list?part="):          # in parts: browzer's fetch() holds 64 KB
            keys = os.path.join(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))), "build", "webprobe", "keys.json")
            allk, n = (json.load(open(keys)) if os.path.exists(keys) else []), int(p.split("=")[1])
            return self.send(200, "application/json", json.dumps(allk[n * 1000:(n + 1) * 1000]).encode())
        if p in PAGES: return self.send(200, "text/html", PAGES[p].encode())
        if p.startswith("/collect?"): return self.send(200, "text/html", JS["/collect"].encode())   # a form sent here
        self.send(404, "text/plain", b"not here")

if __name__ == "__main__":
    # https too, on the next port, under the test bench's own authority
    # (test/bench/testca.py), which only test images trust.
    try:
        import importlib.util, ssl, threading
        spec = importlib.util.spec_from_file_location("testca", os.path.join(os.path.dirname(os.path.abspath(__file__)), "testca.py"))
        testca = importlib.util.module_from_spec(spec); spec.loader.exec_module(testca)
        ca, crt, key = testca.files()
        ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER); ctx.load_cert_chain(crt, key)
        tls = http.server.ThreadingHTTPServer(("127.0.0.1", PORT + 1), Handler)
        tls.socket = ctx.wrap_socket(tls.socket, server_side=True)
        threading.Thread(target=tls.serve_forever, daemon=True).start()
    except Exception as e:
        sys.stderr.write("no https on %d: %s\n" % (PORT + 1, e))
    http.server.ThreadingHTTPServer(("127.0.0.1", PORT), Handler).serve_forever()
