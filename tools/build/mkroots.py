#!/usr/bin/env python3
"""Make data/roots.dat and data/withdrawn.dat: the authorities FLOPOS trusts
and the authority certificates that were withdrawn, small enough for a floppy.

Both come from Mozilla's own published files, never from the list of the PC
this runs on.  A release makes them again:

    python3 -I tools/build/mkroots.py --fetch build/roots    download, then make
    python3 -I test/rootstest.py                             the proof
    then commit data/roots.dat and data/withdrawn.dat

    python3 -I tools/build/mkroots.py --from build/roots     make again, no download
    ... --out DIR     write the two files into DIR, not into data/
    ... --old FILE    compare with this roots.dat, not with data/roots.dat

The three files, by the names they get in the folder:

    certdata.txt          Mozilla's master list, the one Firefox itself goes
                          by.  A root counts if its trust entry says
                          CKA_TRUST_SERVER_AUTH CKT_NSS_TRUSTED_DELEGATOR; its
                          certificate entry may carry
                          CKA_NSS_SERVER_DISTRUST_AFTER, a date and time.
    mozilla-included.csv  Mozilla's report in the Common CA Database: who
                          owns each root, what it is trusted for, a date and
                          a name limit.  A row is matched to a root by the
                          SHA-256 over its subject name and its key.
    onecrl.json           Mozilla's list of withdrawn authority certificates
                          (OneCRL).  Firefox takes every record in it, and so
                          does this tool.

Which roots go in:

  - Every root the master list trusts for servers.  The report is held
    against it ("Websites" among its trust bits, the day of its date), and
    every difference is printed; the master list decides.
  - The owners in LEFT_OUT below are left out, whatever Mozilla says.
  - Roots whose keys FLOPOS cannot use (anything but RSA, P-256 and P-384)
    are left out.
  - Mozilla's limits come along.  A date and time, from the master list:
    the root is trusted only for certificates whose "not before" is at or
    before it.  A name, from the report: only "*.suffix" is understood,
    kept as ".suffix"; any other wording on a root that goes in stops the
    tool, so a new kind is noticed.

Of each root only what checking a chain needs is kept: its subject name (to
match against the issuer of the certificate below it) and its public key,
both exactly as the DER in the certificate has them.  All numbers are
big-endian.

    data/roots.dat      "FLOPROO2", a 16-bit count, then per root:
                          16-bit length, subject Name DER
                          16-bit length, SubjectPublicKeyInfo DER
                          32-bit date YYYYMMDD  \\ world time, as decimal
                          32-bit time hhmmss    /  numbers; both 0 = no limit
                          8-bit length, the name limit in ASCII, 0 = none
                        The roots are in the order of their subject names'
                        bytes, so the same files always make the same file.

    data/withdrawn.dat  "FLOPGONE"
                          16-bit count A, then A fingerprints in rising order:
                            the first 8 bytes of SHA-256(issuer Name DER
                            + the serial number's content bytes)
                          16-bit count B, then B fingerprints in rising order:
                            the first 8 bytes of SHA-256(subject Name DER
                            + SHA-256(SubjectPublicKeyInfo DER))

What it prints is the release's record: how many roots of which key, what
was left out and why, the limits, and what changed against the roots.dat
that was there before (the old "FLOPROOT" form is read for that).

For the tests' own authorities only (test/bench/testca.py, test/fuzz/fuzz.py):

    tools/build/mkroots.py ca.pem out.dat     the PEM's certificates as roots

It never writes data/roots.dat, and no way of running this tool reads a file
outside this project's folder and the temporary folder.
"""
import base64
import csv
import hashlib
import io
import json
import os
import re
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.realpath(__file__))))

# ---- the owner's decision -----------------------------------------------------
# Authorities whose roots FLOPOS leaves out although Mozilla still lists them.
# Looked for in the "Owner" column of Mozilla's report, letter case ignored.
# Only the project's owner adds or removes a line here.
LEFT_OUT = (
    # owner               why
    ("Chunghwa Telecom", "Chrome withdrew its trust in 2025 for repeated rule-breaking"),
    ("NETLOCK",          "Chrome withdrew its trust in 2025 for repeated rule-breaking"),
)

SOURCES = (
    ("certdata.txt",
     "https://raw.githubusercontent.com/mozilla-firefox/firefox/main/security/nss/lib/ckfw/builtins/certdata.txt"),
    ("mozilla-included.csv",
     "https://ccadb.my.salesforce-sites.com/mozilla/IncludedCACertificateReportCSVFormat"),
    ("onecrl.json",
     "https://firefox.settings.services.mozilla.com/v1/buckets/security-state/collections/onecrl/records"),
)
BIGGEST = 32 << 20                  # no source is anywhere near this

RSA = bytes.fromhex("2a864886f70d010101")
EC = bytes.fromhex("2a8648ce3d0201")
P256 = bytes.fromhex("2a8648ce3d030107")
P384 = bytes.fromhex("2b81040022")


USAGE = """\
tools/build/mkroots.py --fetch DIR    download Mozilla's three files into DIR, then make
                                      data/roots.dat and data/withdrawn.dat from them
tools/build/mkroots.py --from DIR     make them from the files already in DIR
        --out DIR                     write the two files into DIR, not into data/
        --old FILE                    compare with this roots.dat, not with data/roots.dat
tools/build/mkroots.py PEM OUT        for the tests: a PEM's certificates as roots"""


def stop(msg):
    sys.exit("mkroots: " + msg + "\nno list was made")


def allowed(path, what):
    """path, if it is inside the project or the temporary folder: first by
    its name alone, so nothing outside is even looked at, then by where it
    really is, so no link leads out."""
    def under(p, tops):
        return any(p == top or p.startswith(top + os.sep) for top in tops)

    temp = tempfile.gettempdir()
    named = (ROOT, os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))), os.path.abspath(temp))
    real = (ROOT, os.path.realpath(temp))
    if under(os.path.abspath(path), named + real) and under(os.path.realpath(path), real):
        return os.path.realpath(path)
    stop("%s (%s) is outside this project's folder and the temporary folder; "
         "the list is never made from this PC's own files" % (what, path))


# ---- DER ----------------------------------------------------------------------
def tlv(buf, at, end):
    """(tag, value start, value end) of the element at `at`, which must fit before end."""
    if at + 2 > end:
        raise ValueError("cut short")
    tag, ln, p = buf[at], buf[at + 1], at + 2
    if ln & 0x80:
        k = ln & 0x7F
        if k == 0 or k > 3 or p + k > end:
            raise ValueError("a length this tool does not take")
        ln = int.from_bytes(buf[p:p + k], "big")
        p += k
    if p + ln > end:
        raise ValueError("an element runs past its end")
    return tag, p, p + ln


def children(buf, start, end):
    """[(tag, element start, value start, value end)] of the elements in [start, end)."""
    out = []
    while start < end:
        tag, vs, ve = tlv(buf, start, end)
        out.append((tag, start, vs, ve))
        start = ve
    return out


def inside(buf, tag):
    """The value of buf if it is exactly one element with this tag, else None."""
    try:
        t, vs, ve = tlv(buf, 0, len(buf))
    except ValueError:
        return None
    return buf[vs:ve] if t == tag and ve == len(buf) else None


def cert_parts(der):
    """A certificate's issuer Name, serial number (content bytes), subject Name
    and SubjectPublicKeyInfo."""
    t, vs, ve = tlv(der, 0, len(der))
    if t != 0x30 or ve != len(der):
        raise ValueError("not one certificate")
    tbs = children(der, vs, ve)[0]
    if tbs[0] != 0x30:
        raise ValueError("no body")
    f = children(der, tbs[2], tbs[3])
    if f and f[0][0] == 0xA0:                         # the version
        f = f[1:]
    # serial, signature, issuer, validity, subject, key
    if len(f) < 6 or [x[0] for x in f[:6]] != [0x02, 0x30, 0x30, 0x30, 0x30, 0x30]:
        raise ValueError("not laid out as a certificate")
    cut = lambda x: der[x[1]:x[3]]
    return cut(f[2]), der[f[0][2]:f[0][3]], cut(f[4]), cut(f[5])


def key_kind(spki):
    """"RSA", "P-256" or "P-384" for a key FLOPOS can use (read as
    src/kernel/x509.c reads it), else None."""
    try:
        t, vs, ve = tlv(spki, 0, len(spki))
        if t != 0x30 or ve != len(spki):
            return None
        parts = children(spki, vs, ve)
        if len(parts) < 2 or parts[0][0] != 0x30 or parts[1][0] != 0x03:
            return None
        alg = children(spki, parts[0][2], parts[0][3])
        bits = spki[parts[1][2]:parts[1][3]]
        if not alg or alg[0][0] != 0x06 or len(bits) < 2 or bits[0] != 0:
            return None
        oid = spki[alg[0][2]:alg[0][3]]
        if oid == RSA:
            t, vs, ve = tlv(bits, 1, len(bits))
            nums = children(bits, vs, ve)
            if t == 0x30 and len(nums) >= 2 and nums[0][0] == 0x02 and nums[1][0] == 0x02:
                return "RSA"
        elif oid == EC and len(alg) > 1 and alg[1][0] == 0x06:
            curve = spki[alg[1][2]:alg[1][3]]
            if curve == P256 and len(bits) == 66:
                return "P-256"
            if curve == P384 and len(bits) == 98:
                return "P-384"
    except ValueError:
        pass
    return None


TEXT = {0x0C: "utf-8", 0x13: "ascii", 0x16: "ascii", 0x14: "latin-1", 0x1E: "utf-16-be", 0x1C: "utf-32-be"}


def who(subject):
    """"Organisation: name" of a subject Name, for the printed lists."""
    got = {}
    try:
        _, vs, ve = tlv(subject, 0, len(subject))
        for rdn in children(subject, vs, ve):
            for atv in children(subject, rdn[2], rdn[3]):
                pair = children(subject, atv[2], atv[3])
                if len(pair) == 2 and pair[0][0] == 0x06 and pair[1][0] in TEXT:
                    oid = subject[pair[0][2]:pair[0][3]]
                    got.setdefault(oid, subject[pair[1][2]:pair[1][3]].decode(TEXT[pair[1][0]], "replace"))
    except ValueError:
        return "(a name that cannot be read: %s)" % subject[:16].hex()
    org = got.get(b"\x55\x04\x0a", "(no organisation)")
    name = got.get(b"\x55\x04\x03") or got.get(b"\x55\x04\x0b") or "(no name)"
    return "%s: %s" % (org, name)


def day(d):
    return "%04d-%02d-%02d" % (d // 10000, d // 100 % 100, d % 100) if d else "none"


def moment(d, t):
    return "%s %02d:%02d:%02d" % (day(d), t // 10000, t // 100 % 100, t % 100) if d else "none"


# ---- the three files ------------------------------------------------------------
def fetch(folder):
    import urllib.error
    import urllib.parse
    import urllib.request

    def get(url):
        try:
            with urllib.request.urlopen(url, timeout=120) as r:
                if not r.geturl().startswith("https://"):
                    stop("%s was sent on to %s, which is not https" % (url, r.geturl()))
                return r.read(BIGGEST + 1), r.headers.get("Next-Page")
        except (urllib.error.URLError, OSError) as e:
            stop("could not download %s: %s" % (url, e))

    def page(data, name):
        try:
            return list(json.loads(data.decode("utf-8"))["data"])
        except (ValueError, KeyError, TypeError):
            stop("%s is not Mozilla's list of records" % name)

    os.makedirs(folder, exist_ok=True)
    for name, url in SOURCES:
        data, more = get(url)
        if more:                                      # the withdrawn list, should it ever come in pages
            records, pages = page(data, name), 1
            while more:
                to = urllib.parse.urlsplit(more)
                if to.scheme != "https" or to.netloc != urllib.parse.urlsplit(url).netloc or pages >= 100:
                    stop("%s goes on at %s: another server, or pages without end" % (name, more))
                data, more = get(more)
                records += page(data, name)
                pages += 1
            data = json.dumps({"data": records}).encode("utf-8")
        if not data or len(data) > BIGGEST:
            stop("%s came empty or far too big (%d bytes)" % (name, len(data)))
        part = os.path.join(folder, name + ".part")
        with open(part, "wb") as f:
            f.write(data)
        os.replace(part, os.path.join(folder, name))


def octal(lines, at, name):
    """The bytes of a MULTILINE_OCTAL value starting at lines[at]; (bytes, next line)."""
    out = bytearray()
    while True:
        if at >= len(lines):
            stop("certdata.txt: %s has no END" % name)
        ln = lines[at].strip()
        at += 1
        if ln == "END":
            return bytes(out), at
        if not re.fullmatch(r"(\\[0-3][0-7]{2})+", ln):
            stop("certdata.txt, line %d: not octal bytes" % at)
        out += bytes(int(o, 8) for o in ln.split("\\")[1:])


def read_certdata(text):
    """Every object of certdata.txt as a dict of its attributes: MULTILINE_OCTAL
    as bytes, everything else as its text."""
    lines = text.split("\n")
    if "BEGINDATA" not in lines:
        stop("certdata.txt has no BEGINDATA line: is it Mozilla's file?")
    at = lines.index("BEGINDATA") + 1
    objects = []
    while at < len(lines):
        ln = lines[at].strip()
        at += 1
        if not ln or ln.startswith("#"):
            continue
        parts = ln.split(None, 2)
        if len(parts) < 2 or not parts[0].startswith("CKA_"):
            stop("certdata.txt, line %d: not an attribute: %s" % (at, ln[:60]))
        if parts[1] == "MULTILINE_OCTAL":
            value, at = octal(lines, at, parts[0])
        else:
            value = parts[2] if len(parts) > 2 else ""
        if parts[0] == "CKA_CLASS":
            objects.append({})
        if not objects:
            stop("certdata.txt, line %d: an attribute before any object" % at)
        if parts[0] in objects[-1]:
            stop("certdata.txt, line %d: %s twice in one object" % (at, parts[0]))
        objects[-1][parts[0]] = value
    return objects


def utc_stamp(stamp, label):
    """A "YYMMDDhhmmssZ" as (YYYYMMDD, hhmmss), two decimal numbers."""
    if not re.fullmatch(rb"\d{12}Z", stamp):
        stop("certdata.txt: the date of %s is not YYMMDDhhmmssZ: %r" % (label, stamp))
    n = [int(stamp[i:i + 2]) for i in range(0, 12, 2)]
    if not (1 <= n[1] <= 12 and 1 <= n[2] <= 31 and n[3] < 24 and n[4] < 60 and n[5] < 60):
        stop("certdata.txt: the date of %s is no date: %r" % (label, stamp))
    return ((2000 if n[0] < 50 else 1900) + n[0]) * 10000 + n[1] * 100 + n[2], n[3] * 10000 + n[4] * 100 + n[5]


def mozilla_list(text):
    """{(subject, key): root} of every certificate in certdata.txt; a root is a
    dict: label, servers (trusted for them), date and time (0 and 0 = no limit)."""
    objects = read_certdata(text)
    certs, trusts = {}, []
    for o in objects:
        kind = o["CKA_CLASS"]
        label = str(o.get("CKA_LABEL", "?")).strip('"')
        if kind == "CKO_CERTIFICATE":
            der = o.get("CKA_VALUE")
            if not isinstance(der, bytes):
                stop("certdata.txt: %s has no certificate" % label)
            try:
                issuer, serial, subject, spki = cert_parts(der)
            except (ValueError, IndexError) as e:
                stop("certdata.txt: the certificate of %s cannot be read (%s)" % (label, e))
            if o.get("CKA_SUBJECT") != subject or o.get("CKA_ISSUER") != issuer:
                stop("certdata.txt: %s names another subject or issuer than its certificate" % label)
            limit = o.get("CKA_NSS_SERVER_DISTRUST_AFTER")        # a date, CK_FALSE, or not there
            date, time = 0, 0
            if isinstance(limit, bytes):
                date, time = utc_stamp(limit, label)
            elif limit not in (None, "CK_FALSE"):
                stop("certdata.txt: %s has a server date limit of a new kind: %r" % (label, limit))
            sha1 = hashlib.sha1(der).digest()
            if sha1 in certs:
                stop("certdata.txt: the certificate of %s is there twice" % label)
            certs[sha1] = dict(label=label, subject=subject, spki=spki, issuer=issuer, serial=serial,
                               date=date, time=time, servers=None)
        elif kind == "CKO_NSS_TRUST":
            trusts.append((label, o))
        elif kind != "CKO_NSS_BUILTIN_ROOT_LIST":
            stop("certdata.txt: an object of a new kind: %s (%s)" % (kind, label))
    for label, o in trusts:
        c = certs.get(o.get("CKA_CERT_SHA1_HASH"))
        if c is None:
            stop("certdata.txt: the trust entry %s belongs to no certificate" % label)
        serial = o.get("CKA_SERIAL_NUMBER")
        if o.get("CKA_ISSUER") != c["issuer"] or not isinstance(serial, bytes) or inside(serial, 0x02) != c["serial"]:
            stop("certdata.txt: the trust entry %s names another issuer or serial number than its certificate" % label)
        if c["servers"] is not None:
            stop("certdata.txt: two trust entries for %s" % label)
        trust = o.get("CKA_TRUST_SERVER_AUTH")
        if trust == "CKT_NSS_TRUSTED_DELEGATOR":
            c["servers"] = True
        elif trust in ("CKT_NSS_MUST_VERIFY_TRUST", "CKT_NSS_NOT_TRUSTED"):
            c["servers"] = False
        else:
            stop("certdata.txt: %s has a server trust of a new kind: %r" % (label, trust))
    roots = {}
    for c in certs.values():
        if c["servers"] is None:
            stop("certdata.txt: %s has no trust entry" % c["label"])
        key = (c["subject"], c["spki"])
        if key in roots:
            stop("certdata.txt: two certificates with one name and key (%s, %s): a new kind"
                 % (roots[key]["label"], c["label"]))
        roots[key] = c
    return roots


COLUMNS = ("Owner", "Common Name or Certificate Name", "Subject + SPKI SHA256", "Trust Bits",
           "Distrust for TLS After Date", "Mozilla Applied Constraints")


def mozilla_report(text):
    """{SHA-256 over subject and key, in hex: row} of the report."""
    rows = list(csv.DictReader(io.StringIO(text, newline="")))
    if not rows:
        stop("mozilla-included.csv has no rows")
    for col in COLUMNS:
        if col not in rows[0]:
            stop("mozilla-included.csv has no column \"%s\": is it Mozilla's report?" % col)
    report = {}
    for r in rows:
        for col in COLUMNS:
            r[col] = r.get(col) or ""                 # a row cut short
        key = r["Subject + SPKI SHA256"].strip().upper()
        if not re.fullmatch(r"[0-9A-F]{64}", key):
            stop("mozilla-included.csv: the row of %s has no fingerprint of its name and key"
                 % r["Common Name or Certificate Name"])
        if key in report:
            stop("mozilla-included.csv: two rows with one name and key (%s, %s): a new kind"
                 % (report[key]["Common Name or Certificate Name"], r["Common Name or Certificate Name"]))
        report[key] = r
    return report


def websites(row):
    return "Websites" in [b.strip() for b in row["Trust Bits"].split(";")]


def report_day(row):
    """The row's "Distrust for TLS After Date" as YYYYMMDD, 0 if empty."""
    text = row["Distrust for TLS After Date"].strip()
    if not text:
        return 0
    m = re.fullmatch(r"(\d{4})[.\-/](\d{2})[.\-/](\d{2})", text)
    if not m or not (1 <= int(m.group(2)) <= 12 and 1 <= int(m.group(3)) <= 31):
        stop("mozilla-included.csv: the date of %s is of a new kind: %s"
             % (row["Common Name or Certificate Name"], text))
    return int(m.group(1)) * 10000 + int(m.group(2)) * 100 + int(m.group(3))


def name_limit(row):
    """The row's name limit as ".suffix", "" if it has none."""
    text = row["Mozilla Applied Constraints"].strip()
    if not text:
        return ""
    m = re.fullmatch(r"\*((?:\.[A-Za-z0-9](?:[A-Za-z0-9-]*[A-Za-z0-9])?)+)", text)
    if not m or len(m.group(1)) > 255:
        stop("mozilla-included.csv: the name limit of %s is of a kind this tool does not know: \"%s\"\n"
             "teach it that kind (and the kernel, src/kernel/x509.c) before making the list"
             % (row["Common Name or Certificate Name"], text))
    return m.group(1).lower()


def withdrawn(text):
    """(fingerprints by issuer and serial, fingerprints by subject and key,
    records) of the withdrawn list, each list in rising order, nothing twice."""
    try:
        records = json.loads(text)["data"]
    except (ValueError, KeyError, TypeError):
        stop("onecrl.json is not Mozilla's list of records")
    if not isinstance(records, list) or not records:
        stop("onecrl.json has no records")

    def b64(rec, field):
        try:
            return base64.b64decode(rec[field], validate=True)
        except (ValueError, TypeError):
            stop("onecrl.json: record %s: %s is not base64" % (rec.get("id"), field))

    a, b = set(), set()
    for rec in records:
        if not isinstance(rec, dict):
            stop("onecrl.json: a record that is no record")
        if rec.get("issuerName") and rec.get("serialNumber"):
            name, serial = b64(rec, "issuerName"), b64(rec, "serialNumber")
            if inside(name, 0x30) is None or not serial:
                stop("onecrl.json: record %s: its issuer is no name, or its serial number is empty" % rec.get("id"))
            a.add(hashlib.sha256(name + serial).digest()[:8])
        elif rec.get("subject") and rec.get("pubKeyHash"):
            name, keyhash = b64(rec, "subject"), b64(rec, "pubKeyHash")
            if inside(name, 0x30) is None or len(keyhash) != 32:
                stop("onecrl.json: record %s: its subject is no name, or its key's sum is not 32 bytes" % rec.get("id"))
            b.add(hashlib.sha256(name + keyhash).digest()[:8])
        else:
            stop("onecrl.json: record %s is of a new kind (%s)" % (rec.get("id"), ", ".join(sorted(rec))))
    return sorted(a), sorted(b), len(records)


# ---- the two files FLOPOS reads ----------------------------------------------------
def roots_blob(entries):
    """entries: [(subject, key, date, time, name limit)]."""
    entries = sorted(entries)
    if not 0 < len(entries) < 65536:
        stop("%d roots: that cannot be right" % len(entries))
    blob = bytearray(b"FLOPROO2") + len(entries).to_bytes(2, "big")
    for subject, spki, date, time, limit in entries:
        limit = limit.encode("ascii")
        if len(subject) > 65535 or len(spki) > 65535 or len(limit) > 255 or (time and not date):
            stop("a root that does not fit the file: %s" % who(subject))
        blob += len(subject).to_bytes(2, "big") + subject
        blob += len(spki).to_bytes(2, "big") + spki
        blob += date.to_bytes(4, "big") + time.to_bytes(4, "big")
        blob += bytes([len(limit)]) + limit
    return bytes(blob)


def withdrawn_blob(a, b):
    if len(a) > 65535 or len(b) > 65535:
        stop("too many withdrawn certificates for the file (%d, %d)" % (len(a), len(b)))
    return (b"FLOPGONE" + len(a).to_bytes(2, "big") + b"".join(a)
            + len(b).to_bytes(2, "big") + b"".join(b))


def read_roots(blob, path):
    """{(subject, key): (date, time, name limit)} of a roots.dat, old form or new."""
    if blob[:8] not in (b"FLOPROOT", b"FLOPROO2") or len(blob) < 10:
        stop("%s is not a roots.dat" % path)
    new = blob[:8] == b"FLOPROO2"
    at, out = 10, {}
    try:
        for _ in range(int.from_bytes(blob[8:10], "big")):
            pair = []
            for _ in range(2):
                ln = int.from_bytes(blob[at:at + 2], "big")
                if at + 2 + ln > len(blob):
                    raise ValueError
                pair.append(blob[at + 2:at + 2 + ln])
                at += 2 + ln
            date, time, limit = 0, 0, ""
            if new:
                if at + 9 + blob[at + 8] > len(blob):
                    raise ValueError
                date = int.from_bytes(blob[at:at + 4], "big")
                time = int.from_bytes(blob[at + 4:at + 8], "big")
                limit = blob[at + 9:at + 9 + blob[at + 8]].decode("ascii")
                at += 9 + blob[at + 8]
            out[tuple(pair)] = (date, time, limit)
    except (ValueError, IndexError):
        stop("%s is cut short, or not in a form this tool reads" % path)
    if at != len(blob):
        stop("%s has bytes after its last root, or is not in a form this tool reads" % path)
    return out


def put(path, blob):
    part = path + ".part"
    with open(part, "wb") as f:
        f.write(blob)
    os.replace(part, path)


# ---- for the tests: a PEM's certificates as roots ---------------------------------
def test_roots(pem, out):
    pem = allowed(pem, "the PEM file")
    if os.path.realpath(out) == os.path.join(ROOT, "data", "roots.dat"):
        stop("data/roots.dat is made from Mozilla's files only (--fetch); a PEM is for the tests' own authorities")
    text = open(pem, encoding="ascii", errors="replace").read()
    entries, kinds, skipped = [], {}, 0
    for chunk in text.split("-----BEGIN CERTIFICATE-----")[1:]:
        try:
            der = base64.b64decode("".join(chunk.split("-----END CERTIFICATE-----")[0].split()))
            _, _, subject, spki = cert_parts(der)
        except (ValueError, IndexError) as e:
            stop("a certificate in %s cannot be read (%s)" % (pem, e))
        kind = key_kind(spki)
        if not kind:
            skipped += 1
            continue
        kinds[kind] = kinds.get(kind, 0) + 1
        entries.append((subject, spki, 0, 0, ""))
    blob = roots_blob(entries)
    put(out, blob)
    print("wrote %s: %d roots (%s), %d bytes; %d left out (keys FLOPOS cannot use)"
          % (out, len(entries), ", ".join("%d %s" % (v, k) for k, v in sorted(kinds.items())),
             len(blob), skipped))


# ---- the release's list -------------------------------------------------------------
def make(folder, out, old_path):
    folder = allowed(folder, "the folder of Mozilla's files")
    old_path = allowed(old_path, "the list to compare with")
    data = {}
    for name, _ in SOURCES:
        path = allowed(os.path.join(folder, name), name)
        if not os.path.isfile(path):
            stop("%s is not in %s: run with --fetch %s" % (name, folder, folder))
        data[name] = open(path, "rb").read()

    def text(name):
        try:
            return data[name].decode("utf-8-sig")
        except UnicodeDecodeError:
            stop("%s is not text" % name)

    moz = mozilla_list(text("certdata.txt"))
    report = mozilla_report(text("mozilla-included.csv"))
    gone_a, gone_b, records = withdrawn(text("onecrl.json"))

    say = []                                  # the record, printed only if all goes well
    say.append("Mozilla's files in %s:" % os.path.relpath(folder, ROOT))
    for name, _ in SOURCES:
        say.append("  %-21s %9d bytes  SHA-256 %s" % (name, len(data[name]), hashlib.sha256(data[name]).hexdigest()))

    # The master list decides who counts; the report is held against it.
    apart, not_looked, cand, why_out = [], 0, [], {}
    seen = set()
    for key, c in sorted(moz.items()):
        fp = hashlib.sha256(key[0] + key[1]).hexdigest().upper()
        row = report.get(fp)
        seen.add(fp)
        listed = row is not None and websites(row)
        if c["servers"]:
            cand.append((key, c, row))
            if not listed:
                apart.append("%s: the master list trusts it for servers, the report %s"
                             % (who(key[0]), "says \"%s\"" % row["Trust Bits"] if row is not None else "does not have it"))
        else:
            why_out[key] = "Mozilla's master list does not trust it for servers"
            if listed:
                apart.append("%s: the master list does not trust it for servers, the report says \"%s\""
                             % (who(key[0]), row["Trust Bits"]))
            if row is not None and row["Mozilla Applied Constraints"].strip():
                not_looked += 1
    for fp, row in sorted(report.items()):
        if fp not in seen and websites(row):
            apart.append("%s: %s: the master list does not have it, the report says \"%s\""
                         % (row["Owner"], row["Common Name or Certificate Name"], row["Trust Bits"]))
    servers = sum(1 for c in moz.values() if c["servers"])
    say.append("Mozilla's master list: %d certificates, %d trusted for servers; its report: %d rows, %d for websites"
               % (len(moz), servers, len(report), sum(1 for r in report.values() if websites(r))))
    say.append("the two files disagree about a root (the master list decides): %d" % len(apart))
    say += ["  " + a for a in apart]

    # The owner's decision, the keys, the limits.
    entries, kinds, by_owner, bad_keys, dated, named, days = [], {}, [], [], [], [], []
    for key, c, row in cand:
        limit = name_limit(row) if row is not None else ""        # stops at a kind it does not know
        day2 = report_day(row) if row is not None else 0          # the same
        # The owner as the report names it; a root the report does not have is known by its own name only.
        owner = row["Owner"].strip() if row is not None else who(key[0])
        hit = [(name, why) for name, why in LEFT_OUT if name.casefold() in owner.casefold()]
        if hit:
            by_owner.append((key, owner if row is not None else "not in the report, by its own name", hit[0][1]))
            why_out[key] = "left out by the owner's decision (%s)" % hit[0][0]
            continue
        kind = key_kind(key[1])
        if not kind:
            bad_keys.append((key, (row.get("Public Key Algorithm") or "").strip() if row is not None else ""))
            why_out[key] = "a key FLOPOS cannot use"
            continue
        if row is not None and c["date"] != day2:
            days.append((key, c["date"], day2))
        if c["date"]:
            dated.append((key, c["date"], c["time"]))
        if limit:
            named.append((key, limit))
        kinds[kind] = kinds.get(kind, 0) + 1
        entries.append((key[0], key[1], c["date"], c["time"], limit))

    say.append("left out, the owner's decision: %d" % len(by_owner))
    for key, owner, why in by_owner:
        say.append("  %s (owner: %s): %s" % (who(key[0]), owner, why))
    for name, _ in LEFT_OUT:
        if not any(why_out[key].endswith("(%s)" % name) for key, _, _ in by_owner):
            say.append("  %s: Mozilla's master list has no root of this owner for servers" % name)
    say.append("left out, keys FLOPOS cannot use (anything but RSA, P-256, P-384): %d" % len(bad_keys))
    for key, algo in bad_keys:
        say.append("  %s%s" % (who(key[0]), " (%s)" % algo if algo else ""))

    say.append("limits, a date and time (trusted only for certificates issued at or before it; world time): %d" % len(dated))
    for key, date, time in dated:
        say.append("  %s  %s" % (moment(date, time), who(key[0])))
    say.append("the two files disagree about a date's day (the master list's is taken): %d" % len(days))
    for key, d1, d2 in days:
        say.append("  %s: the master list %s, the report %s" % (who(key[0]), day(d1), day(d2)))
    say.append("limits, a name (trusted only for names ending so): %d" % len(named))
    for key, limit in named:
        say.append("  %s  %s" % (limit, who(key[0])))
    if not_looked:
        say.append("name limits on roots the master list does not trust for servers, not looked at: %d" % not_looked)

    blob = roots_blob(entries)
    gone = withdrawn_blob(gone_a, gone_b)

    # Against the list that was there.
    new = {(s, k): (d, t, l) for s, k, d, t, l in entries}
    if os.path.isfile(old_path):
        old_blob = open(old_path, "rb").read()
        old = read_roots(old_blob, old_path)
        added = sorted(who(k[0]) for k in new if k not in old)
        lost = sorted("%s  (%s)" % (who(k[0]), why_out.get(k, "not in Mozilla's files")) for k in old if k not in new)
        say.append("against %s (%d roots, \"%s\"): %d added, %d gone, %d stay"
                   % (os.path.relpath(old_path, ROOT), len(old), old_blob[:8].decode("ascii"),
                      len(added), len(lost), len(old) - len(lost)))
        if added:
            say.append("added:")
            say += ["  " + a for a in added]
        if lost:
            say.append("gone:")
            say += ["  " + g for g in lost]
        if old_blob[:8] == b"FLOPROO2":
            changed = sorted("%s: date and time %s -> %s, name \"%s\" -> \"%s\""
                             % (who(k[0]), moment(*old[k][:2]), moment(*new[k][:2]), old[k][2], new[k][2])
                             for k in new if k in old and old[k] != new[k])
            if changed:
                say.append("limits changed:")
                say += ["  " + c for c in changed]
    else:
        say.append("no list to compare with at %s" % os.path.relpath(old_path, ROOT))

    os.makedirs(out, exist_ok=True)
    put(os.path.join(out, "roots.dat"), blob)
    put(os.path.join(out, "withdrawn.dat"), gone)
    say.append("wrote %s: %d roots (%s), %d bytes"
               % (os.path.relpath(os.path.join(out, "roots.dat"), ROOT), len(entries),
                  ", ".join("%d %s" % (v, k) for k, v in sorted(kinds.items())), len(blob)))
    say.append("wrote %s: %d withdrawn certificates (%d by issuer and serial number, %d by subject and key, "
               "from %d records), %d bytes"
               % (os.path.relpath(os.path.join(out, "withdrawn.dat"), ROOT), len(gone_a) + len(gone_b),
                  len(gone_a), len(gone_b), records, len(gone)))
    print("\n".join(say))


def main():
    if hasattr(sys.stdout, "reconfigure"):
        sys.stdout.reconfigure(errors="backslashreplace")
    args = sys.argv[1:]
    opts = {"--fetch": None, "--from": None, "--out": os.path.join(ROOT, "data"), "--old": os.path.join(ROOT, "data", "roots.dat")}
    rest = []
    while args:
        a = args.pop(0)
        if a in opts:
            if not args:
                sys.exit("mkroots: %s needs a path" % a)
            opts[a] = args.pop(0)
        else:
            rest.append(a)
    if len(rest) == 2 and not opts["--fetch"] and not opts["--from"]:
        return test_roots(rest[0], rest[1])
    if rest or bool(opts["--fetch"]) == bool(opts["--from"]):
        sys.exit(USAGE)
    if opts["--fetch"]:
        allowed(opts["--fetch"], "the folder for Mozilla's files")
        fetch(opts["--fetch"])
    make(opts["--fetch"] or opts["--from"], opts["--out"], opts["--old"])


if __name__ == "__main__":
    main()
