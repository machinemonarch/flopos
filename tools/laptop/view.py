#!/usr/bin/env python3
"""What the laptop says, for a person to watch: logs/serial.log as it grows,
without the profiler's lines, and the laptop's screen text (rig.py look)
drawn whole each time it comes.  Starts with the last lines already in the log,
and shows a line while it is still being typed (a prompt, an answer).
Needs `make wire` running.  Ctrl-C quits.
"""
import os, sys, time

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
LOG = os.path.join(ROOT, "logs", "serial.log")
QUIET = ("[prof]", "[profp]", "[clock] the timer had stopped", "[rom] ", "[chip] ")   # bulk test output stays in the log


def clean(l):
    """Printable text only; a backspace takes back the character before it."""
    out = []
    for c in l:
        if c in "\b\x7f":
            if out:
                out.pop()
        elif c == "\t" or " " <= c <= "~":
            out.append(c)
    return "".join(out).rstrip()


def main():
    at = max(0, os.path.getsize(LOG) - 4000)     # the last lines, so the window is never blank
    part, screen, first = "", None, at > 0
    session = os.path.realpath(LOG)
    while True:
        try:
            size = os.path.getsize(LOG)
        except OSError:
            time.sleep(1); continue
        if os.path.realpath(LOG) != session:     # wire.py started anew: a new log
            session, at, part, first = os.path.realpath(LOG), 0, "", False
            continue
        if size == at:
            time.sleep(0.3); continue
        with open(LOG, "rb") as f:
            f.seek(at); new = f.read()
        at += len(new)
        part += new.decode("latin1")
        lines = part.split("\n")
        part = lines.pop()
        if first:
            lines, first = lines[1:], False      # the first piece may start mid-line
        sys.stdout.write("\r\x1b[K")          # the half line shown last time is redrawn below
        for l in lines:
            l = clean(l)
            if l.startswith("[screen] end"):
                print("\n".join(screen or []))
                print("-" * 40, "laptop screen above", "-" * 40)
                screen = None
            elif l.startswith("[screen]"):
                screen = []
            elif screen is not None and l[:2] in ("| ", "# "):
                screen.append(l[2:])
            elif l and not l.startswith(QUIET):
                print(l)
        half = clean(part)
        if screen is None and half and not half.startswith(QUIET):
            sys.stdout.write(half)
        sys.stdout.flush()


if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        pass
