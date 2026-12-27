#!/usr/bin/env python3
"""Test on the real laptop from this PC: type to it over the wire, read
what it says, record its sound from this PC's Line In.

    tools/laptop/rig.py type 'dsp\\r' [--wait REGEX] [--secs S]
        types, and prints what the laptop says for S seconds (or until REGEX)
    tools/laptop/rig.py listen S OUT.wav [--at T:TEXT ...]
        records S seconds from Line In, typing TEXT at T seconds in; prints
        what the laptop says meanwhile and how loud the recording is

Needs `make wire` running (it owns the serial port and takes typing through
logs/wire.in).  TEXT: \\r Enter, \\x1b Esc, \\x1b[A up (B down, C right, D
left), \\x03 Ctrl-C.  Records only when the PC's active input port is Line
In, never a microphone.
"""
import argparse, glob, os, re, subprocess, sys, time

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
LOG = os.path.join(ROOT, "logs", "serial.log")
PIPE = os.path.join(ROOT, "logs", "wire.in")


def unescape(t):
    return t.encode("latin1").decode("unicode_escape").encode("latin1")


def say(data):
    if not os.path.exists(PIPE):
        sys.exit("make wire is not running (no logs/wire.in)")
    fd = os.open(PIPE, os.O_WRONLY | os.O_NONBLOCK)     # fails when nobody reads: wire not running
    try:
        os.write(fd, data)
    finally:
        os.close(fd)


def last_said(n):
    """The last n bytes said, back into earlier sessions' logs when this one
    is shorter: a laptop left at its shell says nothing when wire.py starts."""
    text = b""
    for path in sorted(glob.glob(os.path.join(os.path.dirname(LOG), "serial-*.log")), reverse=True):
        with open(path, "rb") as f:
            f.seek(max(0, os.path.getsize(path) - (n - len(text))))
            text = f.read() + b"\n" + text
        if len(text) >= n:
            break
    return text.decode("latin1")


class Heard:
    def __init__(self):
        self.at = os.path.getsize(LOG) if os.path.exists(LOG) else 0
        self.text = ""

    def more(self):
        with open(LOG, "rb") as f:
            f.seek(self.at)
            new = f.read()
        self.at += len(new)
        s = "".join(c if c in "\n\t" or " " <= c <= "~" else "" for c in new.decode("latin1"))
        self.text += s
        return s


def line_in():
    out = subprocess.run(["pactl", "list", "sources"], capture_output=True, text=True).stdout
    for block in out.split("Source #"):
        m = re.search(r"Name: (\S+)", block)
        if m and not m.group(1).endswith(".monitor") and re.search(r"Active Port: analog-input-linein\b", block):
            return m.group(1)
    sys.exit("No input with Line In as its active port: nothing recorded (never a microphone).")


def level(path):
    import numpy as np, wave
    w = wave.open(path)
    r, ch = w.getframerate(), w.getnchannels()
    a = np.frombuffer(w.readframes(w.getnframes()), dtype="<i2").astype(float).reshape(-1, ch)
    out = []
    for c in range(ch):
        x = a[:, c] - a[:, c].mean()
        db = lambda v: 20 * np.log10(max(v, 1e-3) / 32768)
        out.append("ch%d rms %.1f dBFS peak %.1f, clipped %d" % (c, db(np.sqrt((x ** 2).mean())), db(np.abs(x).max()), int((np.abs(a[:, c]) >= 32700).sum())))
    per = [int(np.sqrt(((a[i * r:(i + 1) * r, 0] - a[:, 0].mean()) ** 2).mean())) for i in range(len(a) // r)]
    return "; ".join(out) + "\nloudness each second: " + " ".join(map(str, per))


def main():
    ap = argparse.ArgumentParser()
    sub = ap.add_subparsers(dest="cmd", required=True)
    t = sub.add_parser("type")
    t.add_argument("text")
    t.add_argument("--wait")
    t.add_argument("--secs", type=float, default=4)
    sub.add_parser("look")               # the text on the laptop's screen (Ctrl-\\)
    sub.add_parser("shell")              # wait for the shell's prompt; answer the boot riddle on the way
    l = sub.add_parser("listen")
    l.add_argument("secs", type=float)
    l.add_argument("out")
    l.add_argument("--at", action="append", default=[])
    a = ap.parse_args()

    heard = Heard()
    if a.cmd == "look":
        say(b"\x1c")
        end = time.time() + 10
        while time.time() < end and "[screen] end" not in heard.text:
            time.sleep(0.1); heard.more()
        t = heard.text
        if "[screen] end" not in t:
            sys.exit("FAILED: no screen came back")
        t = t[t.index("[screen]"):t.index("[screen] end")]
        print("\n".join(l[2:] if l[:2] in ("| ", "# ") else l for l in t.splitlines() if l.startswith(("| ", "# ", "[screen]"))))
        return
    if a.cmd == "shell":
        end = time.time() + 90
        while time.time() < end:
            tail = last_said(65536)
            here, riddle = tail.rfind("here>"), tail.rfind("your answer:")
            if riddle > here:
                say(b"\r"); time.sleep(3)
            elif here >= 0 and not tail[here + 5:].split("\n", 1)[0].split("[", 1)[0].strip():   # a prompt with nothing typed after it
                print("ok"); return
            else:
                time.sleep(1)
        sys.exit("FAILED: no shell prompt in 90 s (in an app? booting?)")
    if a.cmd == "type":
        say(unescape(a.text))
        end = time.time() + a.secs
        while time.time() < end:
            time.sleep(0.2)
            heard.more()
            if a.wait and re.search(a.wait, heard.text):
                break
        print(heard.text.strip())
        if a.wait and not re.search(a.wait, heard.text):
            sys.exit("FAILED: did not hear %r" % a.wait)
        return
    src = line_in()
    rec = subprocess.Popen(["timeout", str(a.secs + 0.2), "parecord", "--device=" + src, "--file-format=wav",
                            "--rate=44100", "--channels=2", "--format=s16le", a.out])
    t0 = time.time()
    todo = sorted((float(x.split(":", 1)[0]), unescape(x.split(":", 1)[1])) for x in a.at)
    while rec.poll() is None:
        if todo and time.time() - t0 >= todo[0][0]:
            say(todo.pop(0)[1])
        time.sleep(0.05)
        heard.more()
    print(heard.text.strip())
    print(level(a.out))


if __name__ == "__main__":
    main()
