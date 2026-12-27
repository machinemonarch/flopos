#!/usr/bin/env python3
"""Talk to the laptop over the serial line, and keep it all in one log.

    tools/laptop/wire.py                 find the adapter, connect at 115200
    tools/laptop/wire.py /dev/ttyUSB0    name the port yourself
    make wire                            the same

Type to drive the machine; Ctrl+] to quit. Without a keyboard (started in
the background) it listens, and types whatever is written into the pipe
logs/wire.in (tools/laptop/rig.py does): \r is Enter, arrows and Ctrl keys
as a terminal sends them. Only this PC's own user can write to it.

Everything in both directions goes into a file of the session's own,
logs/serial-DATE-TIME.log, starting with a dated line. logs/serial.log is a
link to the newest one: the other laptop tools read that. No pyserial
needed; this talks to the tty directly. The port needs the dialout group (or sudo).
"""
import argparse, glob, os, select, sys, termios, time, tty

BAUD = termios.B115200
ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))


def find_port():
    for pattern in ("/dev/ttyUSB*", "/dev/ttyACM*", "/dev/ttyS[0-9]"):
        hits = sorted(glob.glob(pattern))
        if hits:
            return hits[0]
    return None


def configure(fd):
    """115200 8N1, no flow control, raw."""
    cc = list(termios.tcgetattr(fd)[6])
    cc[termios.VMIN] = 0
    cc[termios.VTIME] = 0
    termios.tcsetattr(fd, termios.TCSANOW,
                      [0, 0, termios.CS8 | termios.CREAD | termios.CLOCAL, 0, BAUD, BAUD, cc])
    termios.tcflush(fd, termios.TCIOFLUSH)


def session_log(d):
    """A new session's file in folder d, with serial.log linked to it.
    A serial.log from before there was one file a session is kept, under
    the date it was last written."""
    def unused(t):
        while True:
            name = time.strftime("serial-%Y-%m-%d-%H%M%S.log", time.localtime(t))
            if not os.path.lexists(os.path.join(d, name)):
                return name
            t += 1
    link = os.path.join(d, "serial.log")
    if os.path.exists(link) and not os.path.islink(link):
        os.rename(link, os.path.join(d, unused(os.path.getmtime(link))))
    name = unused(time.time())
    log = open(os.path.join(d, name), "x", buffering=1, errors="replace")
    new = os.path.join(d, "serial.new")
    if os.path.lexists(new):
        os.remove(new)
    os.symlink(name, new)
    os.replace(new, link)            # never a moment without a serial.log
    return log


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("port", nargs="?")
    ap.add_argument("--dir", default=os.path.join(ROOT, "logs"), help="where the log and the pipes are")
    ap.add_argument("--qemu", help="BASE: QEMU's -serial pipe:BASE instead of a port (tests)")
    args = ap.parse_args()
    PIPE = os.path.join(args.dir, "wire.in")
    RAW = os.path.join(args.dir, "wire.raw")       # push.py: bytes as they are, unlogged

    port = args.port or (args.qemu and args.qemu + ".out") or find_port()
    if not port:
        sys.exit("No serial adapter found. Plug it in, or name the port:\n"
                 "  tools/laptop/wire.py /dev/ttyUSB0")
    if not os.access(port, os.R_OK | os.W_OK):
        sys.exit("Cannot open %s. Add yourself to the dialout group once and\n"
                 "log back in:  sudo usermod -aG dialout $USER" % port)

    os.makedirs(args.dir, exist_ok=True)
    log = session_log(args.dir)
    log.write("=== %s, %s ===\n" % (time.strftime("%Y-%m-%d %H:%M:%S"), port))

    if args.qemu:
        fd = os.open(args.qemu + ".out", os.O_RDWR | os.O_NONBLOCK)
        out = os.open(args.qemu + ".in", os.O_RDWR)
    else:
        fd = os.open(port, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
        configure(fd)
        out = fd

    if not os.path.exists(PIPE):
        os.mkfifo(PIPE, 0o600)
    pipe = os.open(PIPE, os.O_RDWR | os.O_NONBLOCK)    # read and write: never an end of file
    if not os.path.exists(RAW):
        os.mkfifo(RAW, 0o600)
    raw = os.open(RAW, os.O_RDWR | os.O_NONBLOCK)
    keys = sys.stdin.isatty()
    print("connected to %s at 115200, everything goes into %s" % (port, os.path.relpath(log.name)))
    if keys:
        print("Ctrl+] to quit. Press Enter if nothing appears -- FLOPOS only")
        print("speaks when spoken to, unless it is still booting.\n")
    stdin_fd = sys.stdin.fileno()
    saved = termios.tcgetattr(stdin_fd) if keys else None
    if keys:
        tty.setraw(stdin_fd)
    watch = [fd, pipe, raw] + ([stdin_fd] if keys else [])

    try:
        while True:
            ready, _, _ = select.select(watch, [], [], 0.2)
            if fd in ready:
                try:
                    data = os.read(fd, 4096)
                except (BlockingIOError, OSError):
                    data = b""
                if data:
                    text = data.decode("latin1")
                    sys.stdout.write(text)
                    sys.stdout.flush()
                    log.write(text); log.flush()      # prompts end without a newline: rig.py must see them
            if pipe in ready:
                typed = os.read(pipe, 4096)
                if typed:
                    for i in range(0, len(typed), 8):     # the far end's queue is small
                        os.write(out, typed[i:i + 8])
                        time.sleep(0.003)
                    log.write(typed.decode("latin1").replace("\r", "\n"))
            if raw in ready:
                data = os.read(raw, 65536)
                os.set_blocking(out, True)
                os.write(out, data)
                os.set_blocking(out, False)
            if keys and stdin_fd in ready:
                ch = os.read(stdin_fd, 64)
                if b"\x1d" in ch:          # Ctrl+]
                    break
                ch = ch.replace(b"\n", b"\r")   # the far end wants CR
                os.write(out, ch)
                log.write(ch.decode("latin1").replace("\r", "\n"))
    except KeyboardInterrupt:
        pass
    finally:
        if keys:
            termios.tcsetattr(stdin_fd, termios.TCSADRAIN, saved)
        os.close(fd)
        os.close(pipe)
        os.close(raw)
        log.close()
        print("\n\ndisconnected.")


if __name__ == "__main__":
    main()
