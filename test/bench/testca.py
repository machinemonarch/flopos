"""A certificate authority for the test bench only, so the test site can
speak https as a real one does.

    files()        build/bench-tls/: ca.pem, srv.pem, srv.key (made once)
    image(img, out)   a copy of a floppy image whose ROOTS.DAT trusts it too
                      (tlstest.py's own authority too, by image(img, out, ca))

The server's certificate is for 10.0.2.2.nip.io, the PC as the emulator
sees it, by a name.  The authority goes only on copies of an image made for
a test, never on the image itself: a release never trusts it.

For revoketest.py it is also an authority that can take a certificate back
(Pki, below): certificates that name where to ask about them, the answers
(OCSP) and the lists (CRLs) to serve there, made by openssl where a real
authority's would look the same and by hand (answer, crl) where the test
needs one no honest authority makes: out of date, badly signed, a part of
a list that is not the certificate's own.  Made-up names throughout.
"""
import datetime, hashlib, os, subprocess, sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
DIR = os.environ.get("FLOPOS_BENCH_TLS") or os.path.join(ROOT, "build", "bench-tls")   # another folder: its ca.pem, srv.pem, srv.key
NAME = "10.0.2.2.nip.io"


def files():
    ca, srv, key = (os.path.join(DIR, n) for n in ("ca.pem", "srv.pem", "srv.key"))
    if all(os.path.exists(p) for p in (ca, srv, key)):
        return ca, srv, key
    os.makedirs(DIR, exist_ok=True)
    cakey, csr, ext = (os.path.join(DIR, n) for n in ("ca.key", "srv.csr", "srv.ext"))
    q = dict(check=True, capture_output=True)
    subprocess.run(["openssl", "ecparam", "-name", "prime256v1", "-genkey", "-noout", "-out", cakey], **q)
    subprocess.run(["openssl", "req", "-x509", "-new", "-key", cakey, "-sha256", "-days", "3650",
                    "-subj", "/CN=FLOPOS test bench authority", "-out", ca], **q)
    subprocess.run(["openssl", "ecparam", "-name", "prime256v1", "-genkey", "-noout", "-out", key], **q)
    subprocess.run(["openssl", "req", "-new", "-key", key, "-subj", "/CN=" + NAME, "-out", csr], **q)
    open(ext, "w").write("subjectAltName=DNS:%s\nbasicConstraints=CA:FALSE\nkeyUsage=digitalSignature\n"
                         "extendedKeyUsage=serverAuth\n" % NAME)
    subprocess.run(["openssl", "x509", "-req", "-in", csr, "-CA", ca, "-CAkey", cakey, "-CAcreateserial",
                    "-days", "3650", "-sha256", "-extfile", ext, "-out", srv], **q)
    return ca, srv, key


def _roots(blob):
    """A roots file's entries, old form ("FLOPROOT") or new ("FLOPROO2"):
    (subject, key, date, time of day, name limit) each."""
    new, at, out = blob[:8] == b"FLOPROO2", 10, []
    for _ in range(int.from_bytes(blob[8:10], "big")):
        part = []
        for _ in range(2):
            n = int.from_bytes(blob[at:at + 2], "big"); part.append(blob[at + 2:at + 2 + n]); at += 2 + n
        date = tod = 0; name = b""
        if new:
            date, tod = int.from_bytes(blob[at:at + 4], "big"), int.from_bytes(blob[at + 4:at + 8], "big")
            name = blob[at + 9:at + 9 + blob[at + 8]]; at += 9 + blob[at + 8]
        out.append((part[0], part[1], date, tod, name))
    return out


def image(img, out, ca=None, limit=None, withdrawn=None):
    """img copied to out, with a test authority (this one, unless another's
    PEM is named) added to its ROOTS.DAT, in whichever form data/roots.dat
    has.  limit: (date YYYYMMDD, time hhmmss, name ending) put on that
    authority, as Mozilla limits some (the new form only).  withdrawn: the
    bytes of a WITHDRAW.DAT to put on in place of the image's own (False:
    the image's own taken off, none put on)."""
    import shutil, tempfile
    ca = os.path.abspath(ca) if ca else files()[0]
    tmp = tempfile.mkdtemp(prefix="flopos-testca.")
    try:
        one = os.path.join(tmp, "one.dat")
        subprocess.run(["python3", os.path.join(ROOT, "tools", "build", "mkroots.py"), ca, one], check=True, capture_output=True)
        have = open(os.path.join(ROOT, "data", "roots.dat"), "rb").read()
        new = have[:8] == b"FLOPROO2"
        if limit and not new: raise ValueError("the old roots file carries no limits")
        add = b""
        for subj, key, date, tod, name in _roots(open(one, "rb").read()):
            if limit: date, tod, name = limit[0], limit[1], limit[2].encode()
            add += len(subj).to_bytes(2, "big") + subj + len(key).to_bytes(2, "big") + key
            if new: add += date.to_bytes(4, "big") + tod.to_bytes(4, "big") + bytes([len(name)]) + name
        n = int.from_bytes(have[8:10], "big") + len(_roots(open(one, "rb").read()))
        both = os.path.join(tmp, "ROOTS.DAT")
        open(both, "wb").write(have[:8] + n.to_bytes(2, "big") + have[10:] + add)
        sys.path.insert(0, os.path.join(ROOT, "tools", "build"))
        import mkimage                   # packed as the image's own, so it fits where that one did
        shutil.copy(img, out)
        subprocess.run(["mcopy", "-o", "-i", out, mkimage.packed(both, tmp), "::ROOTS.DAT"], check=True, capture_output=True)
        if withdrawn is False:           # a floppy without the file
            subprocess.run(["mdel", "-i", out, "::WITHDRAW.DAT"], check=True, capture_output=True)
        elif withdrawn is not None:
            gone = os.path.join(tmp, "WITHDRAW.DAT")
            open(gone, "wb").write(withdrawn)
            subprocess.run(["mcopy", "-o", "-i", out, mkimage.packed(gone, tmp), "::WITHDRAW.DAT"], check=True, capture_output=True)
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    return out


# ---- an authority that can take a certificate back (revoketest.py) ------------------
def _len(n): return bytes([n]) if n < 128 else bytes([0x80 | len(b := n.to_bytes((n.bit_length() + 7) // 8, "big"))]) + b
def tlv(tag, *parts):
    body = b"".join(parts)
    return bytes([tag]) + _len(len(body)) + body
def seq(*parts): return tlv(0x30, *parts)
def oid(dotted):
    n = [int(x) for x in dotted.split(".")]
    body = bytes([n[0] * 40 + n[1]])
    for v in n[2:]:
        chunk = [v & 0x7F]
        while v > 0x7F: v >>= 7; chunk.append(0x80 | (v & 0x7F))
        body += bytes(reversed(chunk))
    return tlv(0x06, body)
def gtime(t): return tlv(0x18, t.strftime("%Y%m%d%H%M%SZ").encode())      # as OCSP writes a time
def utime(t): return tlv(0x17, t.strftime("%y%m%d%H%M%SZ").encode())      # as a list does, until 2050
def now(days=0, secs=0):                 # world time
    return datetime.datetime.now(datetime.timezone.utc).replace(microsecond=0, tzinfo=None) + datetime.timedelta(days=days, seconds=secs)

def read(buf, at=0):
    """One DER element at buf[at:]: (tag, where its inside starts, where it ends)."""
    n, p = buf[at + 1], at + 2
    if n & 0x80:
        k = n & 0x7F; n = int.from_bytes(buf[p:p + k], "big"); p += k
    return buf[at], p, p + n

def cert_parts(pem):
    """What asking about a certificate takes, out of its PEM: its DER, serial
    number, issuer name, subject name, key (SubjectPublicKeyInfo) and that
    key's own bits."""
    d = subprocess.run(["openssl", "x509", "-in", pem, "-outform", "DER"], check=True, capture_output=True).stdout
    _, a, _ = read(d); _, a, _ = read(d, a)                 # certificate, what is signed
    t, s, e = read(d, a)
    if t == 0xA0: t, s, e = read(d, e)                       # past the version
    serial = d[s:e]; at = e
    _, _, at = read(d, at)                                   # how it is signed
    _, _, e = read(d, at); issuer = d[at:e]; at = e
    _, _, at = read(d, at)                                   # its dates
    _, _, e = read(d, at); subject = d[at:e]; at = e
    _, s, e = read(d, at); spki = d[at:e]
    _, _, k = read(d, s); _, ks, ke = read(d, k)             # the algorithm, then the bits
    return dict(der=d, serial=serial, issuer=issuer, subject=subject, spki=spki, bits=d[ks + 1:ke])

SIG = {("ec", "sha256"): seq(oid("1.2.840.10045.4.3.2")), ("ec", "sha384"): seq(oid("1.2.840.10045.4.3.3")),
       ("ec", "sha1"): seq(oid("1.2.840.10045.4.1")),
       ("rsa", "sha256"): seq(oid("1.2.840.113549.1.1.11"), b"\x05\x00"), ("rsa", "sha1"): seq(oid("1.2.840.113549.1.1.5"), b"\x05\x00")}

def _kind(key): return "ec" if b" EC " in open(key, "rb").readline() else "rsa"

def sign(key, data, md="sha256"):
    """data signed with the key in the PEM file: how it says so, and the signature."""
    sig = subprocess.run(["openssl", "dgst", "-" + md, "-sign", key], input=data, check=True, capture_output=True).stdout
    return SIG[(_kind(key), md)], sig

def answer(issuer, cert, key, status="good", this=None, nxt="3 days", label="sha256", md="sha256", signer=None, by="key",
           gone=None, spoil=False, error=None, serial=None, full=False):
    """An authority's answer about a certificate (an OCSP response, RFC 6960),
    built by hand so it can be wrong in any one way.  issuer, cert: PEM files;
    key: who signs (the issuer's, or the key of signer, a certificate it made
    for that, which then goes along).  status good, revoked or unknown; this,
    nxt: its dates (nxt None: none); label: the hash that names the
    certificate; md: the hash under the signature; by: the signer named by
    key or by name; spoil: a bit turned after signing; error: no answer but
    this error number (6: "unauthorized"); full: with every part the
    standard lets an answer leave out (a version, extensions of both kinds)."""
    if error is not None: return seq(tlv(0x0A, bytes([error])))
    i, c = cert_parts(issuer), cert_parts(cert)
    s = cert_parts(signer) if signer else i
    this = this or now()
    if nxt == "3 days": nxt = this + datetime.timedelta(days=3)
    h = hashlib.sha1 if label == "sha1" else hashlib.sha256
    hid = seq(oid("1.3.14.3.2.26" if label == "sha1" else "2.16.840.1.101.3.4.2.1"), b"\x05\x00")
    cid = seq(hid, tlv(0x04, h(i["subject"]).digest()), tlv(0x04, h(i["bits"]).digest()), tlv(0x02, serial or c["serial"]))
    st = {"good": b"\x80\x00", "unknown": b"\x82\x00"}.get(status) or tlv(0xA1, gtime(gone or now(-1)))
    one = seq(cid, st, gtime(this), tlv(0xA0, gtime(nxt)) if nxt else b"",
              tlv(0xA1, seq(seq(oid("1.3.6.1.5.5.7.48.1.6"), tlv(0x04, gtime(now(-300)))))) if full else b"")
    who = tlv(0xA2, tlv(0x04, hashlib.sha1(s["bits"]).digest())) if by == "key" else tlv(0xA1, s["subject"])
    tbs = seq(tlv(0xA0, tlv(0x02, b"\x00")) if full else b"", who, gtime(now()), seq(one),
              tlv(0xA1, seq(seq(oid("1.3.6.1.5.5.7.48.1.2"), tlv(0x04, tlv(0x04, bytes(16)))))) if full else b"")
    alg, sig = sign(key, tbs, md)
    if spoil: sig = sig[:-1] + bytes([sig[-1] ^ 1])
    basic = seq(tbs, alg, tlv(0x03, b"\x00" + sig), tlv(0xA0, seq(s["der"])) if signer else b"")
    return seq(tlv(0x0A, b"\x00"), tlv(0xA0, seq(oid("1.3.6.1.5.5.7.48.1.1"), tlv(0x04, basic))))

def crl(issuer, key, gone=(), this=None, nxt="7 days", part=None, only=None, delta=False, demand=False, md="sha256",
        filler=0, spoil=False, reasons=False):
    """An authority's list of withdrawn certificates (a CRL, RFC 5280 5),
    built by hand.  gone: (serial bytes, when) each; part: the address this
    part of the list says it is (issuingDistributionPoint); only: "user" or
    "ca", the kind of certificate it says it covers; delta: a list of changes
    only; demand: an extension that insists on being understood; filler:
    that many made-up withdrawn certificates more, to make it big;
    reasons: each withdrawn one with why (its key was lost)."""
    i = cert_parts(issuer)
    this = this or now()
    if nxt == "7 days": nxt = this + datetime.timedelta(days=7)
    when = utime(this - datetime.timedelta(days=1))
    why = seq(seq(oid("2.5.29.21"), tlv(0x04, tlv(0x0A, b"\x01")))) if reasons else b""
    rows = [seq(tlv(0x02, s), utime(t), why) for s, t in gone]
    half = filler // 2                   # the real ones in the middle of the made-up ones
    fill = [seq(tlv(0x02, b"\x55" + hashlib.sha256(b"%d" % k).digest()[:15]), when) for k in range(filler)]
    rows = fill[:half] + rows + fill[half:]
    ext = [seq(oid("2.5.29.20"), tlv(0x04, tlv(0x02, b"\x07")))]
    if part or only:
        idp = (tlv(0xA0, tlv(0xA0, tlv(0x86, part.encode()))) if part else b"") + \
              (tlv(0x81 if only == "user" else 0x82, b"\xff") if only else b"")
        ext.append(seq(oid("2.5.29.28"), tlv(0x01, b"\xff"), tlv(0x04, seq(idp))))
    if delta: ext.append(seq(oid("2.5.29.27"), tlv(0x01, b"\xff"), tlv(0x04, tlv(0x02, b"\x01"))))
    if demand: ext.append(seq(oid("1.3.6.1.4.1.99999.1"), tlv(0x01, b"\xff"), tlv(0x04, b"\x05\x00")))
    tbs = seq(tlv(0x02, b"\x01"), SIG[(_kind(key), md)], i["subject"], utime(this), utime(nxt) if nxt else b"",
              seq(*rows) if rows else b"", tlv(0xA0, seq(*ext)))
    alg, sig = sign(key, tbs, md)
    if spoil: sig = sig[:-1] + bytes([sig[-1] ^ 1])
    return seq(tbs, alg, tlv(0x03, b"\x00" + sig))

def withdrawn_dat(certs=(), keys=()):
    """A WITHDRAW.DAT (tools/build/mkroots.py's form) that withdraws these
    certificates (PEM files) by issuer and number, and those by name and key."""
    a = sorted(hashlib.sha256(p["issuer"] + p["serial"]).digest()[:8] for p in map(cert_parts, certs))
    b = sorted(hashlib.sha256(p["subject"] + hashlib.sha256(p["spki"]).digest()).digest()[:8] for p in map(cert_parts, keys))
    return b"FLOPGONE" + len(a).to_bytes(2, "big") + b"".join(a) + len(b).to_bytes(2, "big") + b"".join(b)


class Pki:
    """A root ("Turnip Trust Root"), an authority under it ("Turnip Trust
    Issuing"), and sites' certificates for 10.0.2.2, in a folder of its own.
    Where to ask about each is http://10.0.2.2:PORT/...: revoketest.py's own
    little server.  Keys are P-256, quick for the emulator, except where rsa
    is asked for."""
    def __init__(self, d, port, rsa=False, ask="ocsp-root"):
        """ask: the path where the authority's own certificate says to ask about it."""
        self.d, self.port, self.n = d, port, 0
        os.makedirs(d, exist_ok=True)
        self.key("root"); self.key("mid", rsa)
        self.sh("req", "-x509", "-new", "-key", "root.key", "-sha256", "-days", "30", "-subj", "/O=Turnip Trust/CN=Turnip Trust Root",
                "-addext", "basicConstraints=critical,CA:TRUE", "-addext", "keyUsage=critical,keyCertSign,cRLSign", "-out", "root.pem")
        self.make("mid", "root", "/O=Turnip Trust/CN=Turnip Trust Issuing",
                  "basicConstraints=critical,CA:TRUE,pathlen:0\nkeyUsage=critical,keyCertSign,cRLSign\n"
                  "authorityInfoAccess=OCSP;URI:%s\ncrlDistributionPoints=URI:%s\n" % (self.url(ask), self.url("root.crl")), fresh=False)

    def url(self, path): return "http://10.0.2.2:%d/%s" % (self.port, path)
    def p(self, name): return os.path.join(self.d, name)
    def sh(self, *a): subprocess.run(("openssl",) + a, check=True, capture_output=True, cwd=self.d)
    def key(self, name, rsa=False):
        if rsa: self.sh("genrsa", "-out", name + ".key", "2048")
        else: self.sh("ecparam", "-name", "prime256v1", "-genkey", "-noout", "-out", name + ".key")
    def make(self, name, by, subj, ext, fresh=True):
        if fresh: self.key(name)
        open(self.p(name + ".ext"), "w").write(ext)
        self.sh("req", "-new", "-key", name + ".key", "-subj", subj, "-out", name + ".csr")
        self.sh("x509", "-req", "-in", name + ".csr", "-CA", by + ".pem", "-CAkey", by + ".key", "-CAcreateserial", "-days", "20",
                "-sha256", "-extfile", name + ".ext", "-out", name + ".pem")
        return name

    def site(self, name, by="mid", ocsp=None, crl=None, staple=False, extra="", awkward=True):
        """A site's certificate; ocsp, crl: the paths where to ask, or None.
        awkward: made again until the question about it, written in base
        64, has a + and a / in it, the two letters an address must write
        another way (a question without them hides a mistake there)."""
        import base64
        for _ in range(60):
            self.make(name, by, "/O=Parsnip Post/CN=10.0.2.2",
                      "subjectAltName=DNS:10.0.2.2\nbasicConstraints=CA:FALSE\nkeyUsage=digitalSignature\nextendedKeyUsage=serverAuth\n"
                      + ("authorityInfoAccess=OCSP;URI:%s\n" % self.url(ocsp) if ocsp else "")
                      + ("crlDistributionPoints=URI:%s\n" % self.url(crl) if crl else "")
                      + ("tlsfeature=status_request\n" if staple else "") + extra)
            asks = [base64.b64encode(self.question(name, by, l)) for l in ("sha256", "sha1")] if awkward and ocsp else []
            if all(b"+" in a and b"/" in a for a in asks): break
        return name

    def question(self, cert, by="mid", label="sha256"):
        """openssl's own question to an authority about a certificate: the
        bytes, which also stay as CERT.LABEL.req."""
        req = "%s.%s.req" % (cert, label)
        self.sh("ocsp", *(["-sha256"] if label == "sha256" else []), "-issuer", by + ".pem", "-cert", cert + ".pem", "-no_nonce", "-reqout", req)
        return open(self.p(req), "rb").read()

    def responder(self, name="resp", by="mid", extra=""):
        """A certificate the authority made for signing its answers."""
        return self.make(name, by, "/O=Turnip Trust/CN=Turnip Trust Answers",
                         "basicConstraints=CA:FALSE\nkeyUsage=digitalSignature\nextendedKeyUsage=OCSPSigning\n" + extra)

    def index(self, by, gone=()):
        """openssl's own book of an authority's certificates: every one made
        so far by it, those in `gone` withdrawn yesterday."""
        rows = []
        for f in sorted(os.listdir(self.d)):
            if not f.endswith(".pem") or f in ("root.pem", by + ".pem"): continue
            t = subprocess.run(["openssl", "x509", "-in", f, "-noout", "-serial", "-enddate", "-issuer", "-subject", "-nameopt", "compat"],
                               check=True, capture_output=True, text=True, cwd=self.d).stdout
            v = dict(l.split("=", 1) for l in t.strip().splitlines())
            mine = subprocess.run(["openssl", "x509", "-in", by + ".pem", "-noout", "-subject", "-nameopt", "compat"],
                                  check=True, capture_output=True, text=True, cwd=self.d).stdout.strip().split("=", 1)[1]
            if v["issuer"] != mine: continue
            end = datetime.datetime.strptime(v["notAfter"], "%b %d %H:%M:%S %Y %Z").strftime("%y%m%d%H%M%SZ")
            name = f[:-4]
            rows.append("%s\t%s\t%s\t%s\tunknown\t%s" % ("R" if name in gone else "V", end,
                        now(-1).strftime("%y%m%d%H%M%SZ") if name in gone else "", v["serial"], v["subject"]))
        open(self.p(by + ".index"), "w").write("\n".join(rows) + "\n")
        open(self.p(by + ".index.attr"), "w").write("unique_subject = no\n")
        return by + ".index"

    def ocsp(self, cert, by="mid", gone=(), signer=None, label="sha256", days=3, out=None):
        """openssl's own answer about a certificate, as a real authority's
        responder gives it (`openssl ocsp`) to openssl's own question: the bytes."""
        out = out or cert + ".ocsp"
        self.question(cert, by, label)
        self.sh("ocsp", "-index", self.index(by, gone), "-CA", by + ".pem", "-rsigner", (signer or by) + ".pem", "-rkey", (signer or by) + ".key",
                "-reqin", "%s.%s.req" % (cert, label), "-respout", out, "-ndays", str(days))
        return open(self.p(out), "rb").read()

    def list(self, by="mid", gone=(), part=None, days=7, out=None):
        """openssl's own list of an authority's withdrawn certificates (`openssl
        ca -gencrl`): the bytes.  part: the address it says it is a part for."""
        out = out or by + ".crl"
        open(self.p(by + ".cnf"), "w").write(
            "[ca]\ndefault_ca=c\n[c]\ndatabase=%s\ncrlnumber=%s.crlnumber\ndefault_md=sha256\ndefault_crl_days=%d\n" % (self.index(by, gone), by, days)
            + ("crl_extensions=x\n[x]\nissuingDistributionPoint=critical,@idp\n[idp]\nfullname=URI:%s\n" % self.url(part) if part else ""))
        open(self.p(by + ".crlnumber"), "w").write("01\n")
        self.sh("ca", "-config", by + ".cnf", "-gencrl", "-keyfile", by + ".key", "-cert", by + ".pem", "-out", out + ".txt")
        self.sh("crl", "-in", out + ".txt", "-outform", "DER", "-out", out)
        return open(self.p(out), "rb").read()
