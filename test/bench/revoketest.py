#!/usr/bin/env python3
"""Does FLOPOS find out that a certificate was withdrawn?  End to end, in the
emulator, against an authority of the test's own (testca.py) and the place
its certificates say to ask (revokesrv.py).

    test/bench/revoketest.py IMAGE WORKDIR [--road IMAGE] [--sha1off IMAGE] [--only A,B] [--jobs N]

IMAGE is a floppy with the wire on (make ... WIRE=1).  Each case below is
one emulator of its own with its own authority, servers and ports (18600
up, ten a case); N of them run at once (8 unless told).  Prints ok or
FAILED for each, with why; WORKDIR/CASE/ keeps what it made and what
FLOPOS said (out/serial.log), and WORKDIR/times.txt every "[revoke]" line
with its milliseconds.  Two cases need a kernel built another way, and
are skipped without it:
    --road IMAGE      built with EXTRA_CFLAGS=-DROAD_OCSP_FIRST=0
    --sha1off IMAGE   built with EXTRA_CFLAGS="-DOCSP_SHA1_RETRY=0 -DOCSP_SHA1_LABEL=0"
Needs openssl, mtools and qemu-system-i386.

The cases, and what each proves:
  asked          a good answer from the authority (openssl's own) lets the page in; the
                 second visit, a full handshake again, asks nobody ("remembered")
  asked-gone     a withdrawn one is refused, and "a" (go there anyway) does nothing
  list           the same two by the authority's list (openssl's own)
  list-gone
  stapled        the same two by an answer the site sends along itself, TLS 1.3;
  stapled-gone   nobody is asked
  stapled-12     ... and TLS 1.2
  stapled-signer a stapled answer signed by one the authority lets sign for it
  stapled-old    one out of date is passed over, and the authority asked
  stapled-bad    one whose signature does not check out is refused at once; "a" still goes
  stapled-sha1   one signed with SHA-1 is refused at once
  silent         an authority that takes the question and says nothing: refused after
                 ten seconds, the next try at once (remembered), and "a" opens the page
  noaddress      a certificate that names nobody to ask is let in, and it is said
  must           one that promises a stapled answer: with it in, without it refused
  part           a part of a list that names another address than the certificate's is
                 not believed; one that names the certificate's own is
  both           both roads named: the authority is asked, the list is not fetched
  road           (--road) the other order: the list is fetched, the authority not asked
  retry          "unauthorized" to SHA-256: asked once more with SHA-1, and that answer read;
                 both questions are openssl's own, byte for byte
  retry-400      the same said under http's "400", as one real authority says it
  retry-off      (--sha1off) no second question: the list is the next road
  label          an answer that names the certificate by SHA-1 is read
  label-off      (--sha1off) it is passed over: the list is the next road
  sha1-signed    an asked answer signed with SHA-1 is never taken: the list is the next road
  esc            Esc in the middle of asking stops it within a second; nothing is
                 remembered of it, and the page then loads
  chain          an authority's own certificate is asked about once, for two sites under it
  chain-rsa      ... with RSA keys, and the question about the authority posted (its
                 address to ask at is too long to carry it)
  chain-gone     a withdrawn authority: refused, no "a"
  dat-site       WITHDRAW.DAT names the site's certificate: refused in the handshake, no "a"
  dat-chain      ... an authority's, by its name and key
  dat-missing    a floppy without WITHDRAW.DAT still opens a site
  limit-date     the root trusted only for certificates made before yesterday: refused
  limit-date-ok  ... before tomorrow: in
  limit-name     the root trusted only for names ending in .tr: refused; "a" still goes
  limit-name-ok  ... ending in .2.2: in
  handshakes     a page and its pictures from two servers, each certificate asked about:
                 two handshakes for the first load, none for the second
  late           tickets that come while the authority is being asked are not lost: the
                 page loads, and the next connection goes on from a ticket
  redial         a server that hangs up as soon as the handshake is over: called once more,
                 nobody asked twice, and the page loads
  hangup         one that hangs up a second later, in the middle of the asking: the same
  biglist        a list of 1.5 MB streams through; its milliseconds are in times.txt
  esc-list       Esc while such a list is coming, its percentage showing, stops it
  song           a song plays through that list's check and never runs dry
  clock          while the clock is being set an answer is judged by its own dates, nothing
                 of it is remembered, and a time outside those dates is not believed (on
                 this PC: revoke.c built as a Linux program, test/fuzz/revoke.c --check)
"""
import argparse, concurrent.futures, datetime, json, os, re, shutil, signal, socket, subprocess, sys, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, HERE)
import testca

GOOD, GONE, NONE = "good", "withdrawn", "no answer"
def said(road, verdict, auth=""): return r"\[revoke\] 10\.0\.2\.2: %s%s: %s; ms \d+" % (auth, road, verdict)
PAGE = r"\[web\] 200"
REFUSED = r"\[tls\] 10\.0\.2\.2 could not prove who it is: "
FULL = r"\[tls\] 10\.0\.2\.2: (?![^\n]*resumed)[^\n]*handshake"


class Case:
    """One case's folder, ports, authority and servers."""
    def __init__(self, name, wd, at):
        self.name, self.d, self.base = name, os.path.join(wd, name), 18600 + 10 * at
        shutil.rmtree(self.d, ignore_errors=True); os.makedirs(self.d)
        self.web, self.http, self.web2, self.go = self.base, self.base + 1, self.base + 2, self.base + 3
        self.url, self.url2 = "https://10.0.2.2:%d/" % self.web, "https://10.0.2.2:%d/" % self.web2
        self.procs, self.routes, self.run_args, self.image_args = [], {}, [], {}
        self.pki = None

    def authority(self, **kw):
        self.pki = testca.Pki(self.d, self.http, **kw)
        return self.pki
    def put(self, name, data):
        open(os.path.join(self.d, name), "wb").write(data); return name
    def route(self, path, data=None, **how):
        if data is not None: how["file"] = self.put(path.strip("/").replace("/", "_") + ".bin", data)
        self.routes[path] = how
    def start(self, *cmd, **kw):
        self.procs.append(subprocess.Popen(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, start_new_session=True, cwd=self.d, **kw))
    def site(self, port, cert, *more, chain=None, staple=None):
        """openssl's own server with that certificate (and what it staples)."""
        a = ["openssl", "s_server", "-accept", str(port), "-www", "-cert", cert + ".pem", "-key", cert + ".key"]
        if chain: a += ["-cert_chain", chain + ".pem"]
        if staple is not None: a += ["-status_file", self.put("staple-%d.der" % port, staple)]
        self.start(*a, *more)
    def asked(self):
        try: return open(os.path.join(self.d, "asked.log")).read().splitlines()
        except OSError: return []
    def esc_late(self):
        """The stop must come within a second of the Esc key (the bench's own
        clock, in run.log); what is wrong, and the seconds as the case's note."""
        m = re.search(r"key:esc\s+\([\d.]+ s, came after ([\d.]+) s\)", getattr(self, "runlog", ""))
        if not m: return ["the bench did not say how long after Esc the stop came"]
        self.note = "stopped %s s after the key" % m.group(1)
        return ["the stop came %s s after Esc" % m.group(1)] if float(m.group(1)) > 1.0 else []
    def misasked(self, others={}):
        """Every question asked about a certificate must be, byte for byte,
        the one openssl asks about it (testca's Pki.ocsp keeps those).
        others: {path: certificate} for questions not about "s"."""
        bad = []
        for l in self.asked():
            f = l.split()
            if f[2] == "-" and f[3] == "-": continue             # a list fetched
            cert = next((v for k, v in others.items() if f[1].startswith(k)), "s")
            try: theirs = open(os.path.join(self.d, "%s.%s.req" % (cert, f[2])), "rb").read().hex()
            except OSError: theirs = None
            if f[3] != theirs: bad.append("a question that is not openssl's own: %s %s" % (f[1][:24], f[3][:40]))
        return bad
    def stop(self):
        for p in self.procs:
            try: os.killpg(p.pid, signal.SIGTERM)
            except ProcessLookupError: pass


def count(pattern, text): return len(re.findall(pattern, text))

def expect(wire, *patterns):
    """Each pattern after the last one's match; what is missing."""
    at, bad = 0, []
    for p in patterns:
        m = re.search(p, wire[at:])
        if not m: bad.append("the wire lacks, in its turn: " + p); break
        at += m.end()
    return bad

# ---- the cases: each makes its servers and gives (steps, a check of the wire) ---------
def simple(c, **site):
    """A site whose certificate the root made itself: nobody above it to ask about."""
    p = c.authority()
    p.site("s", by="root", **site)
    return p

def c_asked(c):
    p = simple(c, ocsp="ocsp")
    c.route("/ocsp", p.ocsp("s", by="root"))
    c.site(c.web, "s", "-tls1_2")
    return [c.url + "=>" + PAGE, c.url + "=>" + PAGE, "key:c", "shot:", "key:c"], \
        lambda w: expect(w, said("asked", GOOD), PAGE, said("remembered", GOOD), PAGE) + c.misasked() + \
                  (["asked %d times, not once: %s" % (len(c.asked()), c.asked())] if len(c.asked()) != 1 or " sha256" not in c.asked()[0] or not c.asked()[0].startswith("GET") else [])

def c_asked_gone(c):
    p = simple(c, ocsp="ocsp")
    c.route("/ocsp", p.ocsp("s", by="root", gone=("s",)))
    c.site(c.web, "s", "-tls1_2")
    return [c.url + "=>" + REFUSED, "shot:", "key:a", "wait:3", c.url + "=>" + REFUSED], \
        lambda w: expect(w, said("asked", GONE), REFUSED + r"its certificate was withdrawn by its authority on 20\d\d-\d\d-\d\d",
                         r"\[page\] explained: Certificate revoked \(withdrawn\)", said("remembered", GONE)) + \
                  (["it was opened all the same"] if "NOT CHECKED" in w or re.search(PAGE, w) else [])

def c_list(c):
    p = simple(c, crl="root.crl")
    c.route("/root.crl", p.list(by="root"))
    c.site(c.web, "s", "-tls1_2")
    return [c.url + "=>" + PAGE, c.url + "=>" + PAGE], \
        lambda w: expect(w, said("list", GOOD), PAGE, said("remembered", GOOD), PAGE) + \
                  (["the list was fetched %d times" % len(c.asked())] if len(c.asked()) != 1 else [])

def c_list_gone(c):
    p = simple(c, crl="root.crl")
    c.route("/root.crl", p.list(by="root", gone=("s",)))
    c.site(c.web, "s")
    return [c.url + "=>" + REFUSED, "key:a", "wait:3"], \
        lambda w: expect(w, said("list", GONE), REFUSED + "its certificate was withdrawn by its authority on") + \
                  (["it was opened all the same"] if "NOT CHECKED" in w or re.search(PAGE, w) else [])

def stapled(c, verdict, *more, make=None):
    p = simple(c, ocsp="ocsp")
    c.site(c.web, "s", *more, staple=make(p) if make else p.ocsp("s", by="root", gone=("s",) if verdict == GONE else ()))
    return [c.url + "=>" + (PAGE if verdict == GOOD else REFUSED)], \
        lambda w: expect(w, said("stapled", verdict), PAGE if verdict == GOOD else REFUSED) + (["somebody was asked: %s" % c.asked()] if c.asked() else [])
def c_stapled(c): return stapled(c, GOOD, "-tls1_3")
def c_stapled_gone(c): return stapled(c, GONE, "-tls1_3")
def c_stapled_12(c): return stapled(c, GOOD, "-tls1_2")

def c_stapled_signer(c):
    p = c.authority()
    p.site("s", ocsp="ocsp"); p.responder()
    c.route("/ocsp-root", p.ocsp("mid", by="root"))
    c.site(c.web, "s", chain="mid", staple=p.ocsp("s", signer="resp"))
    return [c.url + "=>" + PAGE], lambda w: expect(w, said("stapled", GOOD), PAGE)

def c_stapled_old(c):
    p = simple(c, ocsp="ocsp")
    c.route("/ocsp", p.ocsp("s", by="root"))
    c.site(c.web, "s", staple=testca.answer(p.p("root.pem"), p.p("s.pem"), p.p("root.key"), this=testca.now(-6), nxt=testca.now(-3)))
    return [c.url + "=>" + PAGE], lambda w: expect(w, said("asked", GOOD), PAGE) + (["a stale answer was believed"] if "stapled: good" in w else [])

def c_stapled_bad(c):
    p = simple(c, ocsp="ocsp")
    c.route("/ocsp", p.ocsp("s", by="root"))
    c.site(c.web, "s", staple=testca.answer(p.p("root.pem"), p.p("s.pem"), p.p("root.key"), spoil=True))
    return [c.url + "=>" + REFUSED, "key:a=>NOT CHECKED[\\s\\S]*" + PAGE], \
        lambda w: expect(w, said("stapled", NONE), REFUSED + "the proof it sent that its certificate still stands does not check out", "NOT CHECKED", PAGE) + \
                  (["the authority was asked after a bad stapled answer"] if c.asked() else [])

def c_stapled_sha1(c):
    p = simple(c, ocsp="ocsp")
    c.route("/ocsp", p.ocsp("s", by="root"))
    c.site(c.web, "s", staple=testca.answer(p.p("root.pem"), p.p("s.pem"), p.p("root.key"), md="sha1"))
    return [c.url + "=>" + REFUSED], \
        lambda w: expect(w, said("stapled", NONE), REFUSED + "the proof it sent") + (["a SHA-1 signature was taken"] if "stapled: good" in w or re.search(PAGE, w) else [])

def c_silent(c):
    simple(c, ocsp="ocsp", crl="x.crl")
    c.route("/ocsp", mode="silent"); c.route("/x.crl", mode="silent")
    c.site(c.web, "s")
    c.run_args = ["--slow"]
    def check(w):
        bad = expect(w, said("(asked|list)", NONE), REFUSED + "its authority did not answer whether the certificate still stands",
                     said("remembered", NONE), "NOT CHECKED", PAGE)
        ms = [int(m) for m in re.findall(r"\[revoke\] 10\.0\.2\.2: (?:asked|list): no answer; ms (\d+)", w)]
        if ms and not 9000 <= ms[0] <= 12500: bad.append("it waited %d ms, not about ten seconds" % ms[0])
        return bad
    return [c.url + "=>" + REFUSED, c.url + "=>" + said("remembered", NONE), "key:a=>NOT CHECKED[\\s\\S]*" + PAGE], check

def c_noaddress(c):
    simple(c)
    c.site(c.web, "s")
    return [c.url + "=>" + PAGE], lambda w: expect(w, said("no address", NONE), PAGE)

def c_must(c):
    p = simple(c, ocsp="ocsp", staple=True)
    c.route("/ocsp", p.ocsp("s", by="root"))
    c.site(c.web, "s", staple=p.ocsp("s", by="root"))
    c.site(c.web2, "s")
    return [c.url + "=>" + PAGE, c.url2 + "=>" + REFUSED], \
        lambda w: expect(w, said("stapled", GOOD), PAGE, said("must-staple", NONE),
                         REFUSED + "its certificate promises proof that it still stands, and the site sent none")

def c_part(c):
    p = c.authority()
    p.site("s", by="root", crl="a.crl"); p.site("t", by="root", crl="c.crl")
    c.route("/a.crl", testca.crl(p.p("root.pem"), p.p("root.key"), part=p.url("b.crl")))     # another part's, honestly signed
    c.route("/c.crl", p.list(by="root", part="c.crl"))
    c.site(c.web, "s"); c.site(c.web2, "t")
    return [c.url + "=>" + REFUSED, c.url2 + "=>" + PAGE], \
        lambda w: expect(w, said("list", NONE), REFUSED, said("list", GOOD), PAGE)

def both(c, first, other):
    p = simple(c, ocsp="ocsp", crl="root.crl")
    c.route("/ocsp", p.ocsp("s", by="root")); c.route("/root.crl", p.list(by="root"))
    c.site(c.web, "s")
    return [c.url + "=>" + PAGE], \
        lambda w: expect(w, said("asked" if first == "/ocsp" else "list", GOOD), PAGE) + c.misasked() + \
                  (["asked: %s" % c.asked()] if len(c.asked()) != 1 or first not in c.asked()[0] else [])
def c_both(c): return both(c, "/ocsp", "/root.crl")
def c_road(c): return both(c, "/root.crl", "/ocsp")

def sha1(c, mode, label, want, **how):
    """The authority answers a SHA-256 question with "unauthorized" (mode), or with
    an answer that names the certificate by SHA-1; the list is there too."""
    p = simple(c, ocsp="ocsp", crl="root.crl")
    c.route("/ocsp", testca.answer(p.p("root.pem"), p.p("s.pem"), p.p("root.key"), label=label), **({"mode": mode} if mode else {}), **how)
    c.route("/root.crl", p.list(by="root"))
    c.site(c.web, "s")
    def check(w):
        got = [l.split()[1].split("/")[1][:4] + ":" + l.split()[2] for l in c.asked()]
        return expect(w, said(want[0], GOOD), PAGE) + c.misasked() + (["asked %s, not %s" % (got, want[1])] if got != want[1] else [])
    return [c.url + "=>" + PAGE], check
def c_retry(c): return sha1(c, "unauthorized", "sha1", ("asked", ["ocsp:sha256", "ocsp:sha1"]))
def c_retry_400(c): return sha1(c, "unauthorized", "sha1", ("asked", ["ocsp:sha256", "ocsp:sha1"]), code=400)
def c_retry_off(c): return sha1(c, "unauthorized", "sha1", ("list", ["ocsp:sha256", "root:-"]))
def c_label(c): return sha1(c, None, "sha1", ("asked", ["ocsp:sha256"]))
def c_label_off(c): return sha1(c, None, "sha1", ("list", ["ocsp:sha256", "root:-"]))

def c_sha1_signed(c):
    p = simple(c, ocsp="ocsp", crl="root.crl")
    c.route("/ocsp", testca.answer(p.p("root.pem"), p.p("s.pem"), p.p("root.key"), md="sha1"))
    c.route("/root.crl", p.list(by="root"))
    c.site(c.web, "s")
    return [c.url + "=>" + PAGE], lambda w: expect(w, said("list", GOOD), PAGE) + (["a SHA-1 signature was taken"] if "asked: good" in w else [])

def c_esc(c):
    p = simple(c, ocsp="ocsp")
    c.route("/ocsp", p.ocsp("s", by="root"), delay=40, first=True)
    c.site(c.web, "s")
    c.run_args = ["--slow"]
    def check(w):
        bad = expect(w, FULL, said("asked", NONE), r"\[web\] Stopped\.", said("asked", GOOD), PAGE)
        if "remembered" in w: bad.append("something of the stopped asking was remembered")
        return bad + c.esc_late()
    return [c.url + "=>" + FULL, "key:esc=>\\[web\\] Stopped\\.", c.url + "=>" + PAGE], check     # Esc once the handshake is over

def chain(c, rsa=False):
    """rsa: RSA keys, and the authority's own certificate names so long an
    address to ask at that the question cannot ride in it: it is posted."""
    p = c.authority(rsa=rsa, **({"ask": "ocsp-root/" + "a" * 90} if rsa else {}))
    p.site("s", ocsp="ocsp-s"); p.site("t", crl="mid.crl")
    c.route("/ocsp-root", p.ocsp("mid", by="root")); c.route("/ocsp-s", p.ocsp("s")); c.route("/mid.crl", p.list())
    c.site(c.web, "s", chain="mid"); c.site(c.web2, "t", chain="mid")
    def check(w):
        bad = expect(w, said("asked", GOOD, "authority Turnip Trust: "), said("asked", GOOD), PAGE, said("list", GOOD), PAGE)
        bad += c.misasked({"/ocsp-root": "mid"})
        n = sum("/ocsp-root" in l for l in c.asked())
        if not any(l.startswith(("POST" if rsa else "GET") + " /ocsp-root") for l in c.asked()): bad.append("the authority's question was not %s" % ("posted" if rsa else "in the address"))
        if n != 1 or count(r"authority Turnip Trust", w) != 1: bad.append("the authority's own certificate was asked about %d times" % n)
        return bad
    return [c.url + "=>" + PAGE, c.url2 + "=>" + PAGE], check
def c_chain(c): return chain(c)
def c_chain_rsa(c): return chain(c, rsa=True)

def c_chain_gone(c):
    p = c.authority()
    p.site("s", ocsp="ocsp-s")
    c.route("/ocsp-root", p.ocsp("mid", by="root", gone=("mid",))); c.route("/ocsp-s", p.ocsp("s"))
    c.site(c.web, "s", chain="mid")
    return [c.url + "=>" + REFUSED, "key:a", "wait:3"], \
        lambda w: expect(w, said("asked", GONE, "authority Turnip Trust: "), REFUSED + "an authority in its chain was withdrawn on 20") + \
                  (["it was opened all the same"] if "NOT CHECKED" in w or re.search(PAGE, w) else [])

def dat(c, what):
    p = c.authority()
    p.site("s")
    c.site(c.web, "s", chain="mid")
    c.image_args = dict(withdrawn=testca.withdrawn_dat(certs=[p.p("s.pem")]) if what == "site" else testca.withdrawn_dat(keys=[p.p("mid.pem")]))
    why = r"its certificate was withdrawn\s" if what == "site" else r"an authority in its chain was withdrawn\s"   # the floppy's list gives no day
    return [c.url + "=>" + REFUSED, "key:a", "wait:3"], \
        lambda w: expect(w, REFUSED + why) + (["it was opened all the same"] if "NOT CHECKED" in w or re.search(PAGE, w) else [])
def c_dat_site(c): return dat(c, "site")
def c_dat_chain(c): return dat(c, "chain")

def c_dat_missing(c):
    simple(c)
    c.site(c.web, "s")
    c.image_args = dict(withdrawn=False)
    return [c.url + "=>" + PAGE], lambda w: expect(w, said("no address", NONE), PAGE)

def limit(c, lim, why):
    simple(c)
    c.site(c.web, "s")
    c.image_args = dict(limit=lim)
    if not why: return [c.url + "=>" + PAGE], lambda w: expect(w, PAGE)
    return [c.url + "=>" + REFUSED, "key:a=>NOT CHECKED[\\s\\S]*" + PAGE], lambda w: expect(w, REFUSED + why, "NOT CHECKED", PAGE)
def day(n): return int(testca.now(n).strftime("%Y%m%d"))
def c_limit_date(c): return limit(c, (day(-1), 120000, ""), r"its authority is not trusted for certificates made after 20\d\d-\d\d-\d\d")
def c_limit_date_ok(c): return limit(c, (day(1), 0, ""), None)
def c_limit_name(c): return limit(c, (0, 0, ".tr"), r"its authority is trusted only for names ending in \.tr")
def c_limit_name_ok(c): return limit(c, (0, 0, ".2.2"), None)

def c_handshakes(c):
    """Two copies of the bench site, each with a certificate of its own that
    names where to ask: the page from one, its two pictures from the other."""
    p = c.authority()
    for i, name in enumerate(("s", "t")):
        p.site(name, by="root", ocsp="ocsp-" + name, extra="")
        c.route("/ocsp-" + name, p.ocsp(name, by="root"))
        d = os.path.join(c.d, "tls-" + name); os.makedirs(d)
        shutil.copy(p.p("root.pem"), os.path.join(d, "ca.pem"))
        shutil.copy(p.p(name + ".pem"), os.path.join(d, "srv.pem")); shutil.copy(p.p(name + ".key"), os.path.join(d, "srv.key"))
        c.start(sys.executable, "-I", os.path.join(HERE, "site.py"), str(c.base + 4 + 2 * i), env=dict(os.environ, FLOPOS_BENCH_TLS=d))
    t = "https://10.0.2.2:%d/pics/ip2/%d" % (c.base + 5, c.base + 7)
    c.run_args = ["--real"]
    def check(w):
        bad = expect(w, r"\[web\] 2 connections for 3 requests", r"\[web\] 0 connections for 3 requests")
        if count(r"\[tls\] 10\.0\.2\.2: [^\n]*handshake", w) != 2: bad.append("%d handshakes, not 2" % count(r"\[tls\] 10\.0\.2\.2: [^\n]*handshake", w))
        if count(said("asked", GOOD), w) != 2 or len(c.asked()) != 2: bad.append("asked %d times, not twice" % len(c.asked()))
        if count(r"\[picture\] drawn", w) != 4: bad.append("%d pictures drawn, not 4" % count(r"\[picture\] drawn", w))
        return bad
    return [t + "=>\\[web\\] 2 connections for 3 requests", t + "=>\\[web\\] 0 connections for 3 requests"], check

def c_late(c):
    p = simple(c, ocsp="ocsp")
    c.route("/ocsp", p.ocsp("s", by="root"), delay=2.5)
    c.site(c.web2, "s", "-tls1_3")
    c.start(sys.executable, "-I", os.path.join(HERE, "revokesrv.py"), "--late", str(c.web), str(c.web2), "1.0")
    c.run_args = ["--slow"]
    return [c.url + "=>" + PAGE, c.url + "=>" + PAGE], \
        lambda w: expect(w, FULL, said("asked", GOOD), PAGE, r"\[tls\] 10\.0\.2\.2: [^\n]*resumed", PAGE)

def c_redial(c):
    p = simple(c, ocsp="ocsp")
    c.route("/ocsp", p.ocsp("s", by="root"), delay=1.5)
    c.site(c.web2, "s", "-tls1_3")
    c.start(sys.executable, "-I", os.path.join(HERE, "revokesrv.py"), "--late", str(c.web), str(c.web2), "0", "cut")
    c.run_args = ["--slow"]
    return [c.url + "=>" + PAGE], \
        lambda w: expect(w, FULL, said("asked", GOOD), r"\[tls\] 10\.0\.2\.2: [^\n]*handshake", PAGE) + \
                  (["asked %d times, not once" % len(c.asked())] if len(c.asked()) != 1 else [])

def c_hangup(c):
    """The tickets come at once; a second after the handshake, while the
    authority is still being asked (it takes two and a half), the server says
    goodbye.  The page must come all the same, by a second call."""
    p = simple(c, ocsp="ocsp")
    c.route("/ocsp", p.ocsp("s", by="root"), delay=2.5)
    c.site(c.web2, "s", "-tls1_3")
    c.start(sys.executable, "-I", os.path.join(HERE, "revokesrv.py"), "--late", str(c.web), str(c.web2), "0", "cut:1.0")
    c.run_args = ["--slow"]
    return [c.url + "=>" + PAGE], \
        lambda w: expect(w, FULL, said("asked", GOOD), r"\[revoke\] 10\.0\.2\.2: its server hung up while it waited; calling again",
                         r"\[tls\] 10\.0\.2\.2: [^\n]*handshake", PAGE) + \
                  (["asked %d times, not once" % len(c.asked())] if len(c.asked()) != 1 else [])

def big(c):
    p = simple(c, crl="big.crl")
    c.route("/big.crl", testca.crl(p.p("root.pem"), p.p("root.key"), filler=42000))
    c.site(c.web, "s")
    c.run_args = ["--slow"]
def c_biglist(c):
    big(c)
    return [c.url + "=>" + PAGE], lambda w: expect(w, said("list", GOOD), PAGE)

def c_esc_list(c):
    big(c)
    c.routes["/big.crl"]["mode"] = "trickle"         # 16 KB every tenth of a second: nine seconds of it
    def check(w):
        bad = expect(w, r"reading the list of withdrawn certificates from 10\.0\.2\.2\.\.\. \d+%", said("list", NONE), r"\[web\] Stopped\.")
        if re.search(PAGE, w) or "remembered" in w: bad.append("it went on after Esc")
        return bad + c.esc_late()
    return [c.url + "=>reading the list of withdrawn certificates from 10\\.0\\.2\\.2\\.\\.\\. \\d+%", "key:esc=>\\[web\\] Stopped\\."], check

def c_song(c):
    big(c)
    c.run_args = ["--slow", "--site", os.path.join(ROOT, "build", "songs")]
    report = r"\[player\] processor: player (\d+)%[^\n]*ran dry (\d+) times"
    def check(w):
        bad = expect(w, r"\[player\] loaded", report, said("list", GOOD), PAGE, report)
        got = re.findall(report, w)
        if any(int(d) for _, d in got): bad.append("the song ran dry: %s" % got)
        c.note = "the player's share of the processor, a report every 10 s: %s (the list's check falls after the first)" % ", ".join(s + "%" for s, _ in got)
        return bad
    return ["/big/300.xm=>\\[player\\] loaded", "until:\\[player\\] processor:60", c.url + "=>" + PAGE,
            "until:\\[player\\] processor:60", "until:\\[player\\] processor:60"], check

def host_clock():
    """Not in the emulator, which has no signed-time server of the test's own:
    revoke.c built as a Linux program (test/fuzz/revoke.c, by test/fuzz/fuzz.py)
    and asked its rules for an unset clock one by one."""
    fuzz = os.path.join(ROOT, "build", "fuzz")
    r = subprocess.run([sys.executable, "-I", os.path.join(ROOT, "test", "fuzz", "fuzz.py"), "revoke", "--runs", "1"], capture_output=True, text=True)
    if r.returncode: return False, "test/fuzz/fuzz.py revoke: " + (r.stdout + r.stderr).strip()[-200:]
    made = os.path.join(fuzz, "made", "revoke")
    r = subprocess.run([os.path.join(fuzz, "revoke"), "--check"], capture_output=True, text=True,
                       env=dict(os.environ, FUZZ_ROOTS=os.path.join(made, "roots.dat"), FUZZ_REVOKE=made, ASAN_OPTIONS="detect_leaks=0"))
    bad = [l.strip() for l in r.stdout.splitlines() if l.startswith("FAILED")]
    if r.returncode and not bad: bad = [(r.stderr or r.stdout).strip()[-200:]]
    if bad: return False, "; ".join(bad)
    return True, "%d rules hold, tried on this PC" % len([l for l in r.stdout.splitlines() if l.startswith("ok")])

CASES = [("asked", c_asked), ("asked-gone", c_asked_gone), ("list", c_list), ("list-gone", c_list_gone),
         ("stapled", c_stapled), ("stapled-gone", c_stapled_gone), ("stapled-12", c_stapled_12), ("stapled-signer", c_stapled_signer),
         ("stapled-old", c_stapled_old), ("stapled-bad", c_stapled_bad), ("stapled-sha1", c_stapled_sha1),
         ("silent", c_silent), ("noaddress", c_noaddress), ("must", c_must), ("part", c_part), ("both", c_both), ("road", c_road),
         ("retry", c_retry), ("retry-400", c_retry_400), ("retry-off", c_retry_off), ("label", c_label), ("label-off", c_label_off), ("sha1-signed", c_sha1_signed),
         ("esc", c_esc), ("chain", c_chain), ("chain-rsa", c_chain_rsa), ("chain-gone", c_chain_gone),
         ("dat-site", c_dat_site), ("dat-chain", c_dat_chain), ("dat-missing", c_dat_missing),
         ("limit-date", c_limit_date), ("limit-date-ok", c_limit_date_ok), ("limit-name", c_limit_name), ("limit-name-ok", c_limit_name_ok),
         ("handshakes", c_handshakes), ("late", c_late), ("redial", c_redial), ("hangup", c_hangup), ("biglist", c_biglist), ("esc-list", c_esc_list),
         ("song", c_song),
         ("clock", host_clock)]
OTHER = {"road": "road", "retry-off": "sha1off", "label-off": "sha1off"}      # the cases for a kernel built another way


def one(name, make, at, a):
    if make is host_clock: return (name,) + host_clock()
    img = getattr(a, OTHER[name]) if name in OTHER else a.image
    if not img: return name, None, "skipped: needs --" + OTHER[name]
    c = Case(name, a.workdir, at)
    for port in range(c.base, c.base + 10):
        with socket.socket() as s:
            if not s.connect_ex(("127.0.0.1", port)): return name, False, "port %d is in use by another program" % port
    try:
        steps, check = make(c)
        json.dump(c.routes, open(os.path.join(c.d, "routes.json"), "w"))
        c.start(sys.executable, "-I", os.path.join(HERE, "revokesrv.py"), str(c.http), c.d)
        testca.image(os.path.abspath(img), os.path.join(c.d, "test.img"), ca=c.pki.p("root.pem"), **c.image_args)
        time.sleep(1.0)
        out = os.path.join(c.d, "out")
        os.makedirs(out); os.symlink("/dev/null", os.path.join(out, "sound.wav"))
        r = subprocess.run([sys.executable, os.path.join(HERE, "bench.py"), os.path.join(c.d, "test.img"), out] + c.run_args + steps,
                           capture_output=True, text=True)
        c.runlog = r.stdout + r.stderr
        open(os.path.join(c.d, "run.log"), "w").write(c.runlog)
        wire = open(os.path.join(out, "serial.log"), "rb").read().decode("latin-1")
        bad = check(wire)
        if "FAILED" in r.stdout: bad.append("a step did not say what it should (run.log)")
        return name, not bad, "; ".join(bad) or getattr(c, "note", "")
    except subprocess.CalledProcessError as e:
        return name, False, "%s: %s" % (" ".join(map(str, e.cmd))[:120], (e.stderr or b"").decode("latin-1")[-300:])
    except Exception as e:
        return name, False, "%s: %s" % (type(e).__name__, e)
    finally:
        c.stop()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("image"); ap.add_argument("workdir")
    ap.add_argument("--road"); ap.add_argument("--sha1off"); ap.add_argument("--only"); ap.add_argument("--jobs", type=int, default=8)
    a = ap.parse_args()
    a.workdir = os.path.abspath(a.workdir)
    os.makedirs(a.workdir, exist_ok=True)
    os.makedirs(os.path.join(ROOT, "build", "songs"), exist_ok=True)
    only = a.only.split(",") if a.only else None
    todo = [(n, f, i) for i, (n, f) in enumerate(CASES) if not only or n in only]
    site = None                          # the bench site for the song, here so no one case's emulator owns it
    with socket.socket() as s:
        if s.connect_ex(("127.0.0.1", 8150)):
            site = subprocess.Popen([sys.executable, "-I", os.path.join(HERE, "site.py"), "8150", os.path.join(ROOT, "build", "songs")],
                                    stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    failed = 0
    try:
        with concurrent.futures.ThreadPoolExecutor(a.jobs) as pool:
            for name, ok, why in pool.map(lambda t: one(t[0], t[1], t[2], a), todo):
                failed += ok is False
                print("%-7s %s%s" % ("ok" if ok else "FAILED" if ok is False else "-", name, (": " + why) if why else ""), flush=True)
    finally:
        if site: site.terminate()
    with open(os.path.join(a.workdir, "times.txt"), "w") as t:
        for name, _, _ in todo:
            try: wire = open(os.path.join(a.workdir, name, "out", "serial.log"), "rb").read().decode("latin-1")
            except OSError: continue
            for line in re.findall(r"\[revoke\][^\n]*|\[tls\] 10[^\n]*handshake[^\n]*", wire): t.write("%-14s %s\n" % (name, line))
    sys.exit(1 if failed else 0)

if __name__ == "__main__":
    main()
