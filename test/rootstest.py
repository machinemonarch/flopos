#!/usr/bin/env python3
"""rootstest.py -- the proof for data/roots.dat and data/withdrawn.dat, the
trusted authorities and the withdrawn certificates (tools/build/mkroots.py).

    python3 -I test/rootstest.py [DIR]        prints ok or FAILED for each check

DIR (build/roots by default) holds Mozilla's three files as
`tools/build/mkroots.py --fetch DIR` left them.  The two data files are read
back here with this test's own reading of both forms and of Mozilla's files,
not with the tool's:

 1. roots.dat reads back: the count, every length, the order, nothing after
    the last root.
 2. withdrawn.dat reads back: both counts, eight bytes each, rising order.
 3. The master list decides: every root inside is trusted for servers by
    Mozilla's master list, and every root it trusts for servers is inside,
    but for the owners left out and the keys FLOPOS cannot use.
 4. No root of the two owners the project leaves out is inside: looked for
    by the owner Mozilla's report names and by the root's own name.
 5. The root Mozilla limits to names ending in .tr carries ".tr", and no
    other root carries a name limit.
 6. The roots the master list limits by a date carry that date and its time
    of day exactly, and no other root carries one.
 7. withdrawn.dat holds exactly Mozilla's records.
 8. The tool run twice on the same files writes the same bytes, and they are
    the bytes in data/.
 9. A PEM (the tests' own authorities) still becomes a roots file; a PEM is
    refused for data/roots.dat; a file outside the project is refused.
"""
import base64, csv, hashlib, io, json, os, re, subprocess, sys

ROOT = os.path.dirname(os.path.dirname(os.path.realpath(__file__)))
TOOL = os.path.join(ROOT, "tools", "build", "mkroots.py")
SRC = os.path.abspath(sys.argv[1]) if len(sys.argv) > 1 else os.path.join(ROOT, "build", "roots")
OUT = os.path.join(ROOT, "build", "rootstest")
LEFT_OUT = ("chunghwa", "netlock")
failed = 0


def check(name, problems):
    global failed
    problems = list(problems)
    if problems:
        failed += 1
        print("FAILED %s: %s%s" % (name, problems[0], " (and %d more)" % (len(problems) - 1) if len(problems) > 1 else ""))
    else:
        print("ok     %s" % name)


def one_der(buf, tag=0x30):
    """True if buf is exactly one DER element with this tag."""
    if len(buf) < 2 or buf[0] != tag:
        return False
    ln, p = buf[1], 2
    if ln & 0x80:
        k = ln & 0x7F
        ln, p = int.from_bytes(buf[2:2 + k], "big"), 2 + k
    return p + ln == len(buf)


# ---- 1. roots.dat ------------------------------------------------------------------
def read_roots(blob):
    """([(subject, key, date, time, limit)], problems)."""
    roots, bad = [], []
    if blob[:8] != b"FLOPROO2":
        return roots, ["it does not start with FLOPROO2"]
    count, at = int.from_bytes(blob[8:10], "big"), 10
    for i in range(count):
        part = []
        for what in ("subject", "key"):
            if at + 2 > len(blob):
                return roots, ["root %d is cut short" % i]
            ln = int.from_bytes(blob[at:at + 2], "big")
            piece = blob[at + 2:at + 2 + ln]
            if len(piece) != ln or not one_der(piece):
                return roots, ["root %d: its %s is not one whole DER element of the length given" % (i, what)]
            part.append(piece)
            at += 2 + ln
        if at + 9 > len(blob) or at + 9 + blob[at + 8] > len(blob):
            return roots, ["root %d is cut short" % i]
        date = int.from_bytes(blob[at:at + 4], "big")
        time = int.from_bytes(blob[at + 4:at + 8], "big")
        limit = blob[at + 9:at + 9 + blob[at + 8]]
        at += 9 + blob[at + 8]
        if date and not (20000101 <= date <= 20991231 and 1 <= date // 100 % 100 <= 12 and 1 <= date % 100 <= 31):
            bad.append("root %d: %d is no date" % (i, date))
        if not (time // 10000 < 24 and time // 100 % 100 < 60 and time % 100 < 60) or (time and not date):
            bad.append("root %d: %d is no time of day, or a time without a date" % (i, time))
        if limit and not re.fullmatch(rb"(\.[a-z0-9]([a-z0-9-]*[a-z0-9])?)+", limit):
            bad.append("root %d: its name limit is not \".suffix\": %r" % (i, limit))
        roots.append((part[0], part[1], date, time, limit.decode("ascii", "replace")))
    if at != len(blob):
        bad.append("%d bytes after the last root" % (len(blob) - at))
    if not roots:
        bad.append("no roots")
    for a, b in zip(roots, roots[1:]):
        if not a[:2] < b[:2]:
            bad.append("the roots are not in rising order of subject and key, or one is there twice")
            break
    return roots, bad


def read_withdrawn(blob):
    """(by issuer and serial, by subject and key, problems)."""
    if blob[:8] != b"FLOPGONE":
        return [], [], ["it does not start with FLOPGONE"]
    lists, at, bad = [], 8, []
    for which in ("first", "second"):
        if at + 2 > len(blob):
            return [], [], ["the %s count is missing" % which]
        n = int.from_bytes(blob[at:at + 2], "big")
        at += 2
        if at + 8 * n > len(blob):
            return [], [], ["the %s list is cut short" % which]
        fps = [blob[at + 8 * i:at + 8 * i + 8] for i in range(n)]
        at += 8 * n
        if any(not a < b for a, b in zip(fps, fps[1:])):
            bad.append("the %s list is not in rising order, or holds one twice" % which)
        lists.append(fps)
    if at != len(blob):
        bad.append("%d bytes after the second list" % (len(blob) - at))
    return lists[0], lists[1], bad


# ---- Mozilla's files, read this test's own way ---------------------------------------
def master_list(text):
    """[(subject, certificate, trusted for servers, (date, time) or (0, 0))] of certdata.txt."""
    octal = re.compile(r"^(CKA_\w+) MULTILINE_OCTAL\n((?:\\[0-7]{3}|\n)*)END$", re.M)
    plain = re.compile(r"^(CKA_\w+) (?!MULTILINE_OCTAL)\S+ (.*)$", re.M)
    certs, trust = [], {}
    for chunk in re.split(r"^(?=CKA_CLASS )", text.split("\nBEGINDATA\n", 1)[1], flags=re.M):
        raw = {m.group(1): bytes(int(o, 8) for o in m.group(2).replace("\n", "").split("\\")[1:])
               for m in octal.finditer(chunk)}
        words = {m.group(1): m.group(2).strip() for m in plain.finditer(chunk)}
        if words.get("CKA_CLASS") == "CKO_CERTIFICATE":
            limit = (0, 0)
            if "CKA_NSS_SERVER_DISTRUST_AFTER" in raw:                # "YYMMDDhhmmssZ"
                stamp = raw["CKA_NSS_SERVER_DISTRUST_AFTER"].decode("ascii")
                limit = (int("20" + stamp[:6]), int(stamp[6:12]))
            certs.append((raw["CKA_SUBJECT"], raw["CKA_VALUE"], limit))
        elif words.get("CKA_CLASS") == "CKO_NSS_TRUST":
            trust[raw["CKA_CERT_SHA1_HASH"]] = words.get("CKA_TRUST_SERVER_AUTH") == "CKT_NSS_TRUSTED_DELEGATOR"
    return [(s, v, trust.get(hashlib.sha1(v).digest(), False), d) for s, v, d in certs]


def report_rows(text):
    return {r["Subject + SPKI SHA256"].strip().upper(): r for r in csv.DictReader(io.StringIO(text, newline=""))}


def run(*args):
    return subprocess.run([sys.executable, "-I", TOOL, *args], capture_output=True, text=True)


def main():
    read = lambda *p: open(os.path.join(*p), "rb").read()
    try:
        roots_blob, gone_blob = read(ROOT, "data", "roots.dat"), read(ROOT, "data", "withdrawn.dat")
        master = master_list(read(SRC, "certdata.txt").decode("utf-8"))
        report = report_rows(read(SRC, "mozilla-included.csv").decode("utf-8-sig"))
        records = json.loads(read(SRC, "onecrl.json").decode("utf-8"))["data"]
    except OSError as e:
        print("FAILED a file is missing: %s (Mozilla's files come with tools/build/mkroots.py --fetch build/roots)" % e)
        return 1

    roots, bad = read_roots(roots_blob)
    check("roots.dat reads back: %d roots, every length, rising order, nothing after" % len(roots), bad)
    gone_a, gone_b, bad = read_withdrawn(gone_blob)
    check("withdrawn.dat reads back: %d and %d fingerprints, rising order, nothing after" % (len(gone_a), len(gone_b)), bad)

    row_of = lambda s, k: report.get(hashlib.sha256(s + k).hexdigest().upper())
    bits = lambda row: [b.strip() for b in row["Trust Bits"].split(";")]
    in_master = lambda s, k: [m for m in master if m[0] == s and k in m[1]]
    label = lambda s, k: (row_of(s, k) or {}).get("Common Name or Certificate Name") or s[-24:].hex()

    apart = [label(s, k) for s, k, *_ in roots if not row_of(s, k) or "Websites" not in bits(row_of(s, k))]
    check("every root inside is trusted for servers by Mozilla's master list (on its word alone, the report not saying \"Websites\": %s)"
          % (", ".join(apart) or "none"),
          ("%s is not" % label(s, k) for s, k, *_ in roots if not any(m[2] for m in in_master(s, k))))

    # The other way round.  A certificate's key is one FLOPOS can use if it
    # names its kind in one of these three ways (RSA, P-256, P-384).
    usable = [bytes.fromhex(h) for h in ("300d06092a864886f70d0101010500", "301306072a8648ce3d020106082a8648ce3d030107",
                                         "301006072a8648ce3d020106052b81040022")]
    missing, by_name, by_key = [], 0, 0
    for s, v, trusted, _ in master:
        if not trusted or any(rs == s and rk in v for rs, rk, *_ in roots):
            continue
        if any(w.encode() in s.lower() for w in LEFT_OUT): by_name += 1
        elif not any(u in v for u in usable): by_key += 1
        else: missing.append("%s is not inside" % s[-24:].hex())
    check("every root the master list trusts for servers is inside, but for %d of the owners left out and %d with a key FLOPOS cannot use"
          % (by_name, by_key), missing)

    check("no root of the owners left out is inside (%s; by the report's owner and by the root's own name)" % ", ".join(LEFT_OUT),
          ("%s is inside" % label(s, k) for s, k, *_ in roots
           if any(w in ((row_of(s, k) or {}).get("Owner") or "").casefold() or w.encode() in s.lower() for w in LEFT_OUT)))

    def want_limit(s, k):
        text = ((row_of(s, k) or {}).get("Mozilla Applied Constraints") or "").strip()
        return text[1:].lower() if text.startswith("*.") else text
    check("name limits are Mozilla's: each root carries the one its row has, or none",
          ("%s carries \"%s\", its row says \"%s\"" % (label(s, k), lim, want_limit(s, k))
           for s, k, _, _, lim in roots if lim != want_limit(s, k)))
    tubitak = [lim for s, k, _, _, lim in roots if b"TUBITAK" in s]
    check("the TUBITAK root is inside and carries \".tr\"", [] if tubitak == [".tr"] else ["found %r" % tubitak])

    def want_date(s, k):
        limits = sorted({m[3] for m in in_master(s, k) if m[2]})
        return limits[0] if len(limits) == 1 else None
    check("date limits are the master list's: each root carries its date and time of day exactly, or none",
          ("%s carries %d %06d, the master list says %s" % (label(s, k), d, t, want_date(s, k))
           for s, k, d, t, _ in roots if (d, t) != want_date(s, k)))
    dated = [(label(s, k), d, t) for s, k, d, t, _ in roots if d]
    check("the roots the master list limits by a date are inside with date and time: %s"
          % ", ".join("%s %d %06d" % x for x in dated), [] if dated else ["no root carries a date"])

    fp_a = sorted({hashlib.sha256(base64.b64decode(r["issuerName"]) + base64.b64decode(r["serialNumber"])).digest()[:8]
                   for r in records if r.get("issuerName") and r.get("serialNumber")})
    fp_b = sorted({hashlib.sha256(base64.b64decode(r["subject"]) + base64.b64decode(r["pubKeyHash"])).digest()[:8]
                   for r in records if r.get("subject") and r.get("pubKeyHash")})
    other = [r.get("id") for r in records if not (r.get("issuerName") and r.get("serialNumber")) and not (r.get("subject") and r.get("pubKeyHash"))]
    check("withdrawn.dat holds exactly Mozilla's %d records" % len(records),
          (["the list by issuer and serial number differs"] if fp_a != gone_a else []) +
          (["the list by subject and key differs"] if fp_b != gone_b else []) +
          (["%d records of a kind the file cannot hold" % len(other)] if other else []))

    twice = []
    for d in ("a", "b"):
        p = run("--from", SRC, "--out", os.path.join(OUT, d))
        if p.returncode != 0:
            twice.append("the tool stopped: %s" % (p.stderr.strip().split("\n") or ["?"])[0])
    if not twice:
        for name, have in (("roots.dat", roots_blob), ("withdrawn.dat", gone_blob)):
            a, b = read(OUT, "a", name), read(OUT, "b", name)
            if a != b: twice.append("%s differs between two runs" % name)
            if a != have: twice.append("data/%s is not what the tool makes from these files" % name)
    check("the tool run twice on the same files writes the same bytes, and they are data/'s", twice)

    # The tests' own authorities: a PEM in, a roots file out; never data/roots.dat, never a file from outside.
    pem = os.path.join(OUT, "one.pem")
    open(pem, "w").write("-----BEGIN CERTIFICATE-----\n%s\n-----END CERTIFICATE-----\n" % base64.encodebytes(master[0][1]).decode().strip())
    one = os.path.join(OUT, "one.dat")
    p = run(pem, one)
    got, bad = read_roots(read(one)) if p.returncode == 0 else ([], ["the tool stopped: %s" % p.stderr.strip()[:80]])
    check("a PEM becomes a roots file of the same form, without limits",
          bad or ([] if len(got) == 1 and got[0][0] == master[0][0] and got[0][2:] == (0, 0, "") else ["not the PEM's certificate"]))
    p = run(pem, os.path.join(ROOT, "data", "roots.dat"))
    check("a PEM is refused for data/roots.dat",
          [] if p.returncode != 0 and read(ROOT, "data", "roots.dat") == roots_blob else ["it was taken"])
    nowhere = os.path.join(os.sep, "no-such-folder-rootstest", "list.pem")
    p = [run(nowhere, os.path.join(OUT, "no.dat")), run("--from", os.path.dirname(nowhere), "--out", os.path.join(OUT, "no"))]
    check("a file outside the project and the temporary folder is refused",
          [] if all(x.returncode != 0 and "outside" in x.stderr for x in p)
          and not os.path.exists(os.path.join(OUT, "no.dat")) and not os.path.exists(os.path.join(OUT, "no")) else ["it was taken"])

    print("ok" if not failed else "FAILED")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.stdout.reconfigure(errors="backslashreplace")
    os.makedirs(OUT, exist_ok=True)
    sys.exit(main())
