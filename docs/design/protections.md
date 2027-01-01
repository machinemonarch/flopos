# Protections

How FLOPOS encrypts what it sends and saves, and how it contains faulty or hostile programs and files.
To report a problem, see [SECURITY.md](../../SECURITY.md).

## Contents

| Section | Parts |
|---|---|
| [Implementing Encryption](#implementing-encryption) | [TLS/SSL (In-Transit)](#tlsssl-in-transit) · [Tapes (At-Rest)](#tapes-at-rest) |
| [Network Security](#network-security) | |
| [The wall: memory protection](#the-wall-memory-protection) | |
| [Web pages and downloads](#web-pages-and-downloads) | |
| [File formats](#file-formats) | |

## Implementing Encryption

The encryption is written for FLOPOS from the published standards that [references.md](../project/references.md#encryption) lists.
Two pieces of its arithmetic follow well-known public implementations, TweetNaCl for X25519 and poly1305-donna for Poly1305, and are credited there.
The `crypto` command checks it on the laptop against published test answers, and the tests for TLS and
certificates are described in [testing.md](../development/testing.md#testing-browzer).

### TLS/SSL (In-Transit)

TLS is handled by the kernel, so browzer, web radio and the signed time servers all get the same protection.

| Version | Key exchange | Ciphers |
|---|---|---|
| **TLS 1.3** | X25519MLKEM768 (post-quantum),<br>X25519, P-256, P-384 | ChaCha20-Poly1305, AES-128-GCM |
| **TLS 1.2** | X25519, P-256, P-384 | ChaCha20-Poly1305, AES-128-GCM,<br>AES-128-CBC and AES-256-CBC with HMAC-SHA-1 |

TLS 1.2 is only used with sites that don't support 1.3. Its CBC ciphers, for old servers, are offered last.

| Default behaviour | What it means |
|---|---|
| Forward secrecy | Every connection makes new keys, so a key stolen later<br>can't decrypt traffic captured earlier. |
| Downgrade protection | A site that supports TLS 1.3 but answers with 1.2 is refused,<br>because it means that someone has tampered with the connection. |
| Public key checks | If the site's public key is invalid, the connection is refused.<br>An attacker could use one to make the shared secret easy to guess. |
| Lucky 13 protection | Every invalid CBC record takes the same work to reject,<br>so an attacker can't learn anything from the timing. |
| Never offered | RSA key exchange, 3DES, RC4, renegotiation and compression. |
| Random numbers | Made by FLOPOS, as the laptop has no generator of its own: small timing<br>variations in clocks, key presses and network packets, mixed with SHA-256. |

#### Post-quantum key exchange

Encrypted traffic that is captured today could be decrypted once a quantum computer can break X25519.
FLOPOS therefore combines X25519 with ML-KEM-768, so that an attacker would have to break both of them.
Sites that don't support it get an ordinary key exchange. If a post-quantum handshake fails halfway,
FLOPOS doesn't retry without it, because an attacker could use that to force the weaker key exchange.

![Cloudflare's test page in browzer: "You are using X25519MLKEM768 which is post-quantum secure."](../images/browzer-post-quantum.png)

This is Cloudflare's test page on 26 December 2026, in browzer under QEMU with the page's scripts turned on.
The laptop itself has made over a thousand post-quantum connections, to more than a hundred servers.

To try it yourself, open `https://pq.cloudflareresearch.com/cdn-cgi/trace` in browzer and look for `kex=`.
On every site that has it, browzer's status line says "encrypted, post-quantum".

#### Certificate validation

1. The certificate must name the site, be in date and be issued for websites.
2. Every authority above it, up to a trusted root, must be allowed to sign, be in date and be validly signed.
   The trusted roots are in `ROOTS.DAT` on the floppy, made from [Mozilla's list](https://raw.githubusercontent.com/mozilla-firefox/firefox/main/security/nss/lib/ckfw/builtins/certdata.txt).
3. The site must sign the handshake with the certificate's private key.
4. Neither the certificate nor any authority's above it may have been revoked (withdrawn).

If any of these fails, browzer refuses the site and says why, before it has sent any request.

#### Certificate revocation

To find out whether a certificate has been revoked (withdrawn), FLOPOS looks in the same order as other browsers do:

1. The answer that the site sends along (OCSP stapling).
2. An earlier answer still in memory, until it expires (ten days at most).
3. The authority's own answer (OCSP).
4. The authority's list of revoked certificates (CRL), up to 2 MB.

| Finding | What happens |
|---|---|
| Not revoked | The connection goes on. |
| Revoked (withdrawn) | The site is refused, with no "go there anyway". |
| No answer within ten seconds | The site is refused, but "go there anyway" is offered. |
| The certificate has no OCSP or CRL address | The site is let in, as in other browsers.<br>The certificate box says so. |
| The certificate requires stapling,<br>but the site sends no answer | The site is refused. |

Answers signed with SHA-1 are never accepted. The authorities' own certificates are also checked against
`WITHDRAW.DAT` on the floppy, which is made from [OneCRL](https://blog.mozilla.org/security/2015/03/03/revoking-intermediate-certificates-introducing-onecrl/), Mozilla's list of revoked authority certificates.

#### Session resumption

A TLS 1.3 site that has passed validation can hand out tickets, and showing one on the next connection
skips the validation, which saves time. The keys are still new every time, and no request is sent before
the handshake is done. Each ticket is used once, lasts for a day at most and is kept in memory only.
Requests with and without cookies use separate tickets, so a site can't use them to link the two,
and a site opened with "go there anyway" gets none.

#### What isn't encrypted

- **DNS:** FLOPOS doesn't use DoH or DoT, so others on the network can see which sites you look up.
- **The site's name (SNI):** it is readable at the start of every TLS connection.
- **Revocation checks:** OCSP and CRL go over plain http, so others can see what is being checked.
- **Plain NTP:** used when no signed time server answers and your network has a time server of its own.

### Tapes (At-Rest)

The tape program, maelcum, can encrypt both the names and the contents of the files it saves to tape,
with **ChaCha20-Poly1305**, **AES-256-GCM** or **AES-128-GCM**. The key is made from your passphrase, which is kept
in memory while a tape is written or read and is then overwritten. See [maelcum.md](../user-guide/maelcum.md#encryption).

## Network Security

| Protocol | Default behaviour |
|---|---|
| DNS | Every query gets a random ID and a random port.<br>An answer must match both and repeat the question. |
| ARP | Only answers to FLOPOS's own requests are accepted. A second card claiming<br>to be the router is ignored for as long as the first one still answers. |
| TCP | Every connection starts from a random port and a random sequence number.<br>A reset is only accepted with the exact sequence number expected next. |
| NTP | Signed time servers (NTS) are asked first.<br>A time that is more than a day before the last `bye` is refused. |

## The wall: memory protection

The wall is what FLOPOS calls its memory protection. Every app runs in its own part of memory with the
processor's lowest privilege (ring 3), so that a crash or a security hole in it can't spread to the kernel.
When the app needs a file, a key press or a web page, it has to ask the kernel, which checks the request
before carrying it out. If the app tries to reach outside its own memory, the processor stops it and the
kernel closes it with a line that says why, while the rest of FLOPOS keeps running.

The music player and browzer's JavaScript engine are kept apart in the same way, because they handle files
and scripts from strangers. A damaged song can stop the music but can't touch the app you have open, and
a script on a web page can't read browzer's memory. A script that runs for too long is stopped as well.

There are further safeguards for when a program does have a bug. It can't change its own code, and a random
value (a stack canary) is placed next to the data on its stack, so if that data overflows, the program is
stopped before an attacker can make use of it. The kernel sets aside its own memory once, in fixed sizes,
so nothing it is sent can make it run out. Only the installer, DECREASEMEHERE, may write to raw sectors.

What this means for someone writing an app is in [making-apps.md](../development/making-apps.md#the-wall).

## Web pages and downloads

JavaScript only runs on the sites you allow. How it is contained is described in [browzer.md](../user-guide/browzer.md#how-browzer-attempts-to-run-scripts-safely).

Downloads are saved in the `INVENTORY` folder and never replace a file that is already there. The file types
that FLOPOS itself runs or loads (.APP, .BIN, .SYM, .PIX and .WIZ) are refused, so a website can't plant
a program on your disk.\
A download over https always requires a valid certificate, even from a site that
you opened with "go there anyway".

A page can redirect browzer five times at most, and a header line longer than 5 KB is ignored.

## File formats

Pictures, music, books and network packets all come from outside, so the code that reads them checks every
length against the data that is really there. That code is also fuzz-tested, which means that it is fed
damaged files, pages, certificates and packets to find faults before someone else does. See [testing.md](../development/testing.md#fuzzing).
