#!/usr/bin/env python3
"""Boot FLOPOS in QEMU, open pages in browzer, and keep what came out.

    test/bench/bench.py IMAGE OUT [--slow] [--shots] [--listen S] [--site SONGS] [--netdev SPEC] STEP ...

STEP is ADDRESS, or ADDRESS=>PATTERN: then the step passes if PATTERN (a
regular expression) turns up on the serial wire during it.  browzer says
there, one line each, which page came ("[page] 200, 12 links: title") and
the links it made itself.  Only those lines, or ok/FAILED, are printed.

ADDRESS is a full http:// address, a path on the local test site, or
key:a,b,... to press keys (QEMU's names) instead, such as key:h for home,
now:a,b,...=>PATTERN the same but on to the next step the moment PATTERN
turns up, not once the wire is quiet (a key into something still going),
repeat:a,b,...=>PATTERN to press them again and again until PATTERN turns up
(at most 2000 times: a jump of ten seconds at a time to past two hours),
type:TEXT to type (\\n for enter), wait:N to pause N seconds, until:PATTERN:N
to wait for PATTERN on the serial wire (N seconds at most), mon:LINE for
QEMU's monitor (a floppy swapped: mon:change floppy0 B.img raw), or shot: for one screenshot.
A path is on the local test site
(test/bench/site.py, started here on port 8150 if it isn't running).
The first one starts browzer; each later one is typed over the last.
After each, once the serial wire has been quiet a moment (and, with
--listen, S more seconds), --shots takes OUT/page-N.png.  Then:
  OUT/sound.wav    everything the Sound Blaster played
  OUT/serial.log   everything FLOPOS said on its serial wire

Waits are on FLOPOS's own messages on the serial wire, not fixed pauses.
The emulated machine always runs at about the laptop's speed.  By default
its clock may run ahead of the wall's -- about ten times as fast here --
which tests behaviour quickly; --slow keeps the two together, which any
timing (the [audio] reports) needs.
"""
import argparse, os, re, socket, subprocess, sys, time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
import shots
from shots import Monitor, type_text

# Keys for an address on FLOPOS's Swedish layout, by QEMU's (US) key names.
SE = {":": "shift-dot", "/": "shift-7", "?": "shift-minus", "=": "shift-0", "&": "shift-6",
      "-": "slash", "_": "shift-slash", ".": "dot", "+": "minus"}

# The bench's clock for its own patience.  When the PC is crowded (more
# machines than cores, all tests at once), each emulator gets a share of a
# core and FLOPOS runs that much slower, so a "minute of silence" is
# counted in shares: a second with twice as much work as cores counts half.
_fair = [time.time(), 0.0]
def fair():
    now = time.time()
    try: crowd = max(1.0, os.getloadavg()[0] / (os.cpu_count() or 1))
    except OSError: crowd = 1.0
    _fair[1] += (now - _fair[0]) / crowd
    _fair[0] = now
    return _fair[1]

class Wire:
    """The serial log as it grows."""
    def __init__(self, path): self.path, self.seen = path, 0
    def text(self):
        try: return open(self.path, "rb").read().decode("latin-1")
        except OSError: return ""
    def wait(self, pattern, timeout):
        end = fair() + timeout
        while fair() < end:
            t = self.text()
            m = re.search(pattern, t[self.seen:])
            if m: self.seen += m.end(); return True
            time.sleep(0.2)
        return False
    def quiet(self, secs, timeout):
        """Until nothing new has come for secs, at most timeout."""
        end, last, since = fair() + timeout, -1, fair()
        while fair() < end:
            n = len(self.text())
            if n != last: last, since = n, fair()
            elif fair() - since >= secs: break
            time.sleep(0.2)
        self.seen = len(self.text())

def address(mon, a):
    if not a.startswith("http"): a = "http://10.0.2.2:8150/" + a.lstrip("/")
    for ch in a:
        if ch in SE: mon.cmd("sendkey " + SE[ch], settle=0.05)
        else: type_text(mon, ch)

def settled(wire, went):
    """Before the next address: the last page (asked for at went on the wire)
    all here, its pictures too.  browzer drops keys while a page comes, and
    counts its connections on the wire when nothing is left to fetch.  A
    page stopped by Esc is not waited for.  Twenty seconds at most: some
    pages never end."""
    end = fair() + 20
    while fair() < end:
        t = wire.text()[went:]
        if "[web] " not in t or re.search(r"\[web\] \d+ connections? for|\[browzer\] esc:", t): return
        time.sleep(0.2)

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("image"); ap.add_argument("out"); ap.add_argument("addresses", nargs="+")
    ap.add_argument("--slow", action="store_true"); ap.add_argument("--listen", type=float, default=0)
    ap.add_argument("--shots", action="store_true")
    ap.add_argument("--keep", action="store_true", help="what FLOPOS writes stays on IMAGE (otherwise thrown away)")
    ap.add_argument("--real", action="store_true", help="the guest's clock waits as long as a real one (FLOPOS_REAL=1 too)")
    ap.add_argument("--site", default=os.path.expanduser("~/.cache/flopos-songs"))
    ap.add_argument("--hd", help="a raw hard disk image, as the first IDE disk (kept: DECREASEMEHERE writes it)")
    ap.add_argument("--cd", help="an ISO 9660 image in the CD drive (the second channel's master)")
    ap.add_argument("--wav-hz", type=int, help="the sound recorded at this rate (a card's own rate: no resampling by QEMU)")
    ap.add_argument("--boot-hd", action="store_true", help="start from the hard disk, not the floppy")
    ap.add_argument("--mem", type=int, default=32, help="megabytes of memory (the laptop has 32; 256 gives a test build's pretend tape room for hours)")
    ap.add_argument("--netdev", default="user,id=n0",
                    help="QEMU's network behind the NE2000, id n0; socket,id=n0,udp=127.0.0.1:9,localaddr=127.0.0.1:0 is a cable with nobody on it")
    a = ap.parse_args()
    os.makedirs(a.out, exist_ok=True)
    shots.OUT = os.path.relpath(a.out)   # QEMU's screendump splits its path on spaces
    site = None
    with socket.socket() as s:
        if s.connect_ex(("127.0.0.1", 8150)):
            site = subprocess.Popen([sys.executable, "-I", os.path.join(os.path.dirname(os.path.abspath(__file__)), "site.py"),
                                     "8150", a.site], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            time.sleep(0.5)
    log = os.path.join(a.out, "serial.log")
    if os.path.exists(log): os.remove(log)
    cmd = ["qemu-system-i386", "-machine", "pc", "-cpu", "pentium", "-m", str(a.mem),
           "-drive", "file=%s,if=floppy,format=raw%s" % (a.image, "" if a.keep else ",snapshot=on"), "-boot", "c" if a.boot_hd else "a", "-vga", "std", "-display", "none",
           "-monitor", "stdio", "-audiodev", "wav,id=snd1,path=%s" % os.path.join(a.out, "sound.wav") + (",out.frequency=%d" % a.wav_hz if a.wav_hz else ""),
           "-machine", "pcspk-audiodev=snd1", "-device", "sb16,audiodev=snd1", "-device", "adlib,audiodev=snd1", "-serial", "file:" + log,
           "-netdev", a.netdev, "-device", "ne2k_isa,netdev=n0,iobase=0x300,irq=9",
           "-rtc", "base=localtime"]             # Swedish time, as the laptop's clock keeps
    # sleep=off: when FLOPOS idles, its clock jumps to its next timer instead of
    # waiting it out.  --slow and --real keep the real-time wait.
    if a.hd: cmd += ["-drive", "file=%s,if=ide,index=0,format=raw" % a.hd]
    if a.cd: cmd += ["-drive", "file=%s,if=ide,index=2,media=cdrom,format=raw,readonly=on" % a.cd]
    real = a.slow or a.real or os.environ.get("FLOPOS_REAL") == "1"
    cmd[1:1] = ["-icount", "shift=4,sleep=%s,align=%s" % ("on" if real else "off", "on" if a.slow else "off")]
    q = subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                         env=dict(os.environ, TZ="Europe/Stockholm"))
    mon, wire = Monitor(q), Wire(log)
    try:
        if not wire.wait(r"your answer:", 90): sys.exit("no riddle on the serial wire")
        type_text(mon, "a turnip\n")
        if not wire.wait(r"here> ", 60): sys.exit("no prompt")
        type_text(mon, "net\n")
        if not wire.wait(r"names\s", 60): print("   (no network address)")
        failed, went = 0, 0
        for i, step in enumerate(a.addresses):
            addr, _, want = step.partition("=>")
            start, began = len(wire.text()), time.time()
            if addr.startswith(("key:", "now:")):       # keys instead of an address
                keys = addr[4:].split(",")
                for k in keys[:-1]: mon.cmd("sendkey " + k)
                began = time.time()                     # from the last key: how soon its answer came is printed
                mon.cmd("sendkey " + keys[-1], settle=0.0 if want else 0.25)
            elif addr.startswith("repeat:"):            # keys again and again, until the pattern turns up
                for _ in range(2000):
                    for k in addr[7:].split(","): mon.cmd("sendkey " + k)
                    time.sleep(0.25)
                    if re.search(want, wire.text()[start:]): break
            elif addr.startswith("type:"):              # text, typed; \n is enter
                for line_no, part in enumerate(addr[5:].split("\\n")):
                    if line_no: mon.cmd("sendkey ret")
                    for ch in part:
                        if ch in SE: mon.cmd("sendkey " + SE[ch], settle=0.05)
                        else: type_text(mon, ch)
            elif addr.startswith("mon:"):               # a line to QEMU's monitor: mon:change floppy0 B.img raw
                mon.cmd(addr[4:]); print("mon    %s" % addr[4:]); continue
            elif addr.startswith("until:"):             # until:PATTERN:N waits for PATTERN on the wire, however quiet it is meanwhile, N seconds at most
                pat, _, n = addr[6:].rpartition(":")
                print("until  %s: %s" % (pat, "came" if wire.wait(pat, float(n)) else "DID NOT COME")); continue
            elif addr.startswith("wait:"):              # a pause of N seconds, for a page that gets ready without saying so
                time.sleep(float(addr[5:])); print("wait   %s s" % addr[5:]); continue
            elif addr.startswith("shot:"):              # a picture, only where the look is the test
                wire.quiet(1.0, 10); mon.shot("shot-%d" % i); print("shot   %s/shot-%d.png" % (a.out, i)); continue
            else:
                if i == 0: type_text(mon, "browzer ")
                else:
                    settled(wire, went)
                    mon.cmd("sendkey g"); mon.cmd("sendkey ctrl-a")
                address(mon, addr); went = len(wire.text()); mon.cmd("sendkey ret")
            if want:                                    # wait for what the step should say, as long as anything still comes
                end, seen, still = fair() + 900, -1, fair()
                while fair() < end and not re.search(want, wire.text()[start:]):
                    n = len(wire.text())
                    if n != seen: seen, still = n, fair()
                    elif fair() - still > 60: break       # a minute of silence: nothing more is coming
                    time.sleep(0.02 if addr.startswith(("key:", "now:")) else 0.3)
                came = time.time() - began
                if not addr.startswith("now:"): wire.quiet(1.0, 5)
            else: wire.quiet(2.5, 20)
            if a.listen: time.sleep(a.listen)
            if a.shots: mon.shot("page-%d" % i)
            said = [l for l in wire.text()[start:].splitlines() if l.startswith("[page]")]
            if want:
                ok = re.search(want, wire.text()[start:]) is not None
                failed += not ok
                print("%s  %s  (%.1f s%s)" % ("ok    " if ok else "FAILED", addr, time.time() - began,
                                             ", came after %.2f s" % came if addr.startswith(("key:", "now:")) else "") + ("" if ok else "\n        " + "\n        ".join(said[-6:])))
            else:
                print("%s\n        %s" % (addr, "\n        ".join(said[-6:])))
        if failed: print("%d failed" % failed)
    finally:
        q.terminate()
        if site: site.terminate()
    if failed: sys.exit(1)                          # a step that did not say what it should: the caller's || fails

if __name__ == "__main__":
    main()
