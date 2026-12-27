#!/usr/bin/env python3
"""The authority's side of revoketest.py: the place a test certificate says
to ask whether it still stands.

    revokesrv.py PORT FOLDER             a little http server
    revokesrv.py --late PORT TO SECS [cut[:S]]   a go-between that holds a server's tickets back

The server reads FOLDER/routes.json, {"/path": {...}}, each time it is asked;
the longest path an address starts with answers it:
    "file": NAME      FOLDER/NAME is sent, with its length
    "delay": S        after S seconds ("first": only the first time)
    "mode": "silent"         the question is taken and never answered
            "unauthorized"   a question that names the certificate by SHA-256
                             gets the five bytes of an unsigned "unauthorized",
                             as three real authorities answer (under the http
                             status "code", if given: one of them says 400);
                             one by SHA-1 gets the file
            "nolength"       the file without its length, the end is the hang-up
            "pieces"         the file as Transfer-Encoding: chunked
            "trickle"        the file 16 KB at a time, a tenth of a second apart
A question that is not well formed (the address's last part must be the
question in base 64, written as an address writes it; a posted one must be
the question itself) gets the five bytes of "malformedRequest", as real
authorities answer it.  Every question is written to FOLDER/asked.log: its
method, its path, how an OCSP question in it names the certificate (sha256,
sha1 or -), and the question's own bytes in hex (- if there is none).

The go-between passes a TLS connection on to the server at port TO, and what
that server says right after the client's Finished (its tickets) it holds
for SECS seconds: tickets that come late, while FLOPOS is busy asking.
With "cut" the first connection is hung up right after that Finished: a
server that does not wait while FLOPOS asks.  With "cut:S" it is hung up S
seconds after it: a server that gives a connection which asks nothing that
long and no more, so its goodbye comes while FLOPOS is busy asking.
"""
import base64, binascii, http.server, json, os, socket, sys, threading, time, urllib.parse

def label(blob):
    return "sha256" if bytes.fromhex("608648016503040201") in blob else "sha1" if bytes.fromhex("2b0e03021a") in blob else "-"

def question(tail, body):
    """The question in a request: its bytes; b"" if the request asks nothing
    (a list is fetched); None if it is not well formed."""
    if not body:
        if not tail: return b""
        try: body = base64.b64decode(urllib.parse.unquote(tail), validate=True)
        except (binascii.Error, ValueError): return None
    # one whole SEQUENCE, no more and no less
    if len(body) < 2 or body[0] != 0x30: return None
    n, at = body[1], 2
    if n & 0x80:
        at += n & 0x7F; n = int.from_bytes(body[2:at], "big")
    return body if at + n == len(body) and label(body) != "-" else None

def serve(port, folder):
    seen, lock = {}, threading.Lock()
    class H(http.server.BaseHTTPRequestHandler):
        protocol_version = "HTTP/1.0"
        def log_message(self, *a): pass
        def answer(self, body=b""):
            routes = json.load(open(os.path.join(folder, "routes.json")))
            hit = max((k for k in routes if self.path.startswith(k)), key=len, default=None)
            ask = question(self.path[len(hit):].lstrip("/") if hit else "", body)
            with lock:
                open(os.path.join(folder, "asked.log"), "a").write("%s %s %s %s\n" % (
                    self.command, self.path[:60], label(ask or b""), "malformed" if ask is None else ask.hex() or "-"))
                n = seen[hit] = seen.get(hit, 0) + 1
            if hit is None: return self.send_error(404)
            r = routes[hit]
            if r.get("mode") == "silent":
                time.sleep(120); return
            if r.get("delay") and (n == 1 or not r.get("first")): time.sleep(r["delay"])
            data = open(os.path.join(folder, r["file"]), "rb").read() if r.get("file") else b""
            code = 200
            if ask is None: data = bytes.fromhex("30030a0101")
            elif r.get("mode") == "unauthorized" and label(ask) == "sha256": data, code = bytes.fromhex("30030a0106"), r.get("code", 200)
            self.send_response(code)
            self.send_header("Content-Type", "application/octet-stream")
            if r.get("mode") == "pieces": self.send_header("Transfer-Encoding", "chunked")
            elif r.get("mode") != "nolength": self.send_header("Content-Length", str(len(data)))
            self.end_headers()
            try:
                if r.get("mode") == "pieces": self.wfile.write(b"%x\r\n%s\r\n0\r\n\r\n" % (len(data), data))
                elif r.get("mode") == "trickle":
                    for at in range(0, len(data), 16384):
                        self.wfile.write(data[at:at + 16384]); self.wfile.flush(); time.sleep(0.1)
                else: self.wfile.write(data)
            except OSError: pass
        def do_GET(self): self.answer()
        def do_POST(self): self.answer(self.rfile.read(int(self.headers.get("Content-Length") or 0)))
    http.server.ThreadingHTTPServer(("127.0.0.1", port), H).serve_forever()

def late(port, to, secs, cut=None):
    s = socket.socket(); s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1); s.bind(("127.0.0.1", port)); s.listen(8)
    calls = [0]
    def one(c):
        u = socket.create_connection(("127.0.0.1", to))
        hold = [0.0, 0]                      # until when; how many pieces the client has sent
        calls[0] += 1
        first = calls[0] == 1
        def up():
            try:
                while True:
                    d = c.recv(65536)
                    if not d: break
                    hold[1] += 1
                    if hold[1] == 2: hold[0] = time.time() + secs     # its Finished: what comes back now waits
                    u.sendall(d)
                    if hold[1] == 2 and cut is not None and first:    # ... or the first call ends here
                        time.sleep(cut)
                        c.shutdown(socket.SHUT_RDWR); break
            except OSError: pass
            try: u.shutdown(socket.SHUT_WR)
            except OSError: pass
        threading.Thread(target=up, daemon=True).start()
        try:
            while True:
                d = u.recv(65536)
                if not d: break
                wait = hold[0] - time.time()
                if wait > 0: time.sleep(wait)
                c.sendall(d)
        except OSError: pass
        c.close(); u.close()
    while True:
        c, _ = s.accept()
        threading.Thread(target=one, args=(c,), daemon=True).start()

if __name__ == "__main__":
    if sys.argv[1] == "--late":
        cut = [a for a in sys.argv[5:] if a.startswith("cut")]
        late(int(sys.argv[2]), int(sys.argv[3]), float(sys.argv[4]), float(cut[0][4:] or 0.05) if cut else None)
    else: serve(int(sys.argv[1]), sys.argv[2])
