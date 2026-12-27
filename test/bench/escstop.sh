#!/bin/bash
# browzer: one Esc stops a page at every stage of its loading, within a
# second, and leaves browzer usable; nothing of the page starts by itself
# after it.  At the laptop's speed and by the wall's clock (bench.py --slow),
# since the waits and the long sums are the test.  The stages, each with
# its own stalled server or cable:
#   sums     Esc in the middle of a secure handshake's sums (the server's
#            certificates being checked: seconds of arithmetic)
#   silent   a secure server that takes the call and then says nothing
#   styles   a page whose style sheets never come (site.py: /esc/styles)
#   name     a name the name server never answers about
#   reach    an address nobody on the network has
#   join     a cable with nobody on it: no address is ever given
# After the first five a page is fetched again, over a new handshake, to
# show that what was stopped left nothing behind.
#   test/bench/escstop.sh [IMAGE]          prints each stage, then ok or FAILED
#   (ESCSTOP_KEEP=1 keeps the work folder, wire logs and all, and names it)
# Needs openssl and mtools.  Ports 8175-8179.
set -uo pipefail
cd "$(dirname "$0")/../.."
export TMPDIR="${TMPDIR:-$PWD/build/tmp}"; mkdir -p "$TMPDIR"
work=$(mktemp -d)
pids=
trap 'kill $pids 2>/dev/null; [ -n "${ESCSTOP_KEEP:-}" ] && echo "kept: $work" || rm -rf "${work:?}"' EXIT
img="${1:-dist/flopos.img}"
bad=0

# An authority of the test's own, a middle one, and a site certificate for
# 10.0.2.2 (the PC, as the emulator sees it); a copy of the image that
# trusts the authority.  P-384 signatures: the slowest sums there are.
q() { "$@" > /dev/null 2>&1; }
ca="basicConstraints=critical,CA:TRUE\nkeyUsage=critical,keyCertSign\n"
q openssl ecparam -name secp384r1 -genkey -noout -out "$work/root.key"
q openssl req -x509 -new -key "$work/root.key" -sha384 -days 30 -subj "/CN=FLOPOS esc test root" \
    -addext "basicConstraints=critical,CA:TRUE" -addext "keyUsage=critical,keyCertSign" -out "$work/root.pem"
q openssl ecparam -name secp384r1 -genkey -noout -out "$work/mid.key"
q openssl req -new -key "$work/mid.key" -subj "/CN=FLOPOS esc test middle" -out "$work/mid.csr"
printf "$ca" > "$work/mid.cnf"
q openssl x509 -req -in "$work/mid.csr" -CA "$work/root.pem" -CAkey "$work/root.key" -CAcreateserial -sha384 -days 30 \
    -extfile "$work/mid.cnf" -out "$work/mid.pem"
q openssl ecparam -name prime256v1 -genkey -noout -out "$work/site.key"
q openssl req -new -key "$work/site.key" -subj "/CN=10.0.2.2" -out "$work/site.csr"
printf 'subjectAltName=DNS:10.0.2.2\nbasicConstraints=CA:FALSE\nkeyUsage=digitalSignature\nextendedKeyUsage=serverAuth\n' > "$work/site.cnf"
q openssl x509 -req -in "$work/site.csr" -CA "$work/mid.pem" -CAkey "$work/mid.key" -CAcreateserial -sha384 -days 30 \
    -extfile "$work/site.cnf" -out "$work/site.pem"
python3 -I -c '
import sys
sys.path.insert(0, "test/bench")
import testca
testca.image(sys.argv[1], sys.argv[2], ca=sys.argv[3])' "$img" "$work/test.img" "$work/root.pem" || { echo "FAILED: no test image"; exit 1; }

python3 -I test/bench/site.py 8176 > /dev/null 2>&1 & pids="$pids $!"
python3 -I -c '
import socket
s = socket.socket(); s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
s.bind(("127.0.0.1", 8178)); s.listen(8)
u = socket.socket(socket.AF_INET, socket.SOCK_DGRAM); u.bind(("127.0.0.1", 8178))   # a name server that never answers
held = []
while True: held.append(s.accept())      # the call is taken; nothing is ever said' > /dev/null 2>&1 & pids="$pids $!"
openssl s_server -accept 8179 -www -tls1_3 -cert "$work/site.pem" -key "$work/site.key" -cert_chain "$work/mid.pem" \
    > /dev/null 2>&1 & pids="$pids $!"
# The same site by a second middle authority and certificate, on its own
# port: a server not met before, so its certificates are summed (one met
# before goes on from its ticket, and a signature summed once is known).
q openssl ecparam -name secp384r1 -genkey -noout -out "$work/mid2.key"
q openssl req -new -key "$work/mid2.key" -subj "/CN=FLOPOS esc test second middle" -out "$work/mid2.csr"
q openssl x509 -req -in "$work/mid2.csr" -CA "$work/root.pem" -CAkey "$work/root.key" -CAcreateserial -sha384 -days 30 \
    -extfile "$work/mid.cnf" -out "$work/mid2.pem"
q openssl ecparam -name prime256v1 -genkey -noout -out "$work/site2.key"
q openssl req -new -key "$work/site2.key" -subj "/CN=10.0.2.2" -out "$work/site2.csr"
q openssl x509 -req -in "$work/site2.csr" -CA "$work/mid2.pem" -CAkey "$work/mid2.key" -CAcreateserial -sha384 -days 30 \
    -extfile "$work/site.cnf" -out "$work/site2.pem"
openssl s_server -accept 8175 -www -tls1_3 -cert "$work/site2.pem" -key "$work/site2.key" -cert_chain "$work/mid2.pem" \
    > /dev/null 2>&1 & pids="$pids $!"
sleep 1

# An Esc, and what must follow it: the load says it was stopped, and
# browzer's own keys are read again (the Esc reached it too).
ESC='key:esc=>\[web\] Stopped\.[\s\S]*\[browzer\] esc: the page starts nothing'
S=https://10.0.2.2:8179/

# one(NAME, bench.py's options and steps...): the bench run; every Esc in it
# must have been answered within a second.
one() {
    local name="$1" n; shift
    if ! timeout 900 python3 test/bench/bench.py "$work/test.img" "$work/$name" --slow "$@" > "$work/$name.log" 2>&1 ||
       grep -q FAILED "$work/$name.log"; then
        cat "$work/$name.log"; echo "--- the wire, last lines:"; tail -n 30 "$work/$name/serial.log" 2>/dev/null
        echo "FAILED  $name"; bad=1; return
    fi
    n=0
    while read -r secs; do
        n=$((n + 1))
        if awk -v s="$secs" 'BEGIN { exit !(s < 1.0) }'; then echo "ok      $name: Esc $n answered after $secs s"
        else echo "FAILED  $name: Esc $n answered after $secs s"; bad=1; fi
    done < <(sed -n 's/.*key:esc.*came after \([0-9.]*\) s.*/\1/p' "$work/$name.log")
    [ "$n" -gt 0 ] || { echo "FAILED  $name: no Esc was timed"; bad=1; }
}

# The name server is one that never answers (the silent server's port),
# so the first page asks the time servers in vain first.  Then the
# handshake whole: the list of authorities is read from the floppy once,
# so the stopped one after it is sums alone.  10.0.2.77 is nobody's.
one web 'type:net names 10.0.2.2 8178\n' 'type:browzer\n=>\[page\] home' \
    "$S=>\[tls\] 10\.0\.2\.2: " \
    "https://10.0.2.2:8175/=>checking who it is" "$ESC" \
    'https://10.0.2.2:8178/=>agreeing on a key' "$ESC" \
    'http://10.0.2.2:8176/esc/styles' 'wait:4' 'key:esc=>links: esc styles[\s\S]*\[browzer\] esc: the page starts nothing' \
    'http://nowhere.test/=>looking up nowhere' "$ESC" \
    'http://10.0.2.77/=>10\.0\.2\.77 \.\.\.' "$ESC" \
    "$S=>\[tls\] 10\.0\.2\.2: [\s\S]*\[page\] 200"
# of the three handshakes with that site, the stopped one was not finished
if [ "$(grep -ac '^\[tls\] 10\.0\.2\.2: ' "$work/web/serial.log" 2>/dev/null)" != 2 ]; then
    echo "FAILED  web: the stopped handshake went on"; bad=1
fi

# A cable with nobody on it: the network is joined for the page, in vain.
one join --netdev socket,id=n0,udp=127.0.0.1:9,localaddr=127.0.0.1:0 'type:browzer\n=>\[page\] home' \
    'http://10.0.2.2:8176/' "$ESC"

[ "$bad" = 0 ] && echo ok || echo FAILED
