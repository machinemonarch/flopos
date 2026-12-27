# References

What was consulted while building FLOPOS. These documents were read for
facts (how a protocol works, what a register does, which answer a test
should give). Everything in FLOPOS is written from scratch: no code or text
was copied from any of them, except four tables of numbers, whose rows
say so.

## Contents

| Section | Parts |
|---|---|
| [Standards FLOPOS implements](#standards-flopos-implements) | [Encryption](#encryption) · [The network](#the-network) · [Time](#time) · [Files](#files)<br>[Pictures](#pictures) · [Sound](#sound) · [Letters and keys](#letters-and-keys) |
| [Hardware](#hardware) |  |
| [Checking the work](#checking-the-work) |  |
| [Services FLOPOS uses](#services-flopos-uses) |  |
| [Ideas from other projects](#ideas-from-other-projects) |  |
| [Inspiration for the wizard](#inspiration-for-the-wizard) |  |

## Standards FLOPOS implements

### Encryption

| Standard | What it is | Implemented by |
|---|---|---|
| [RFC 8446](https://www.rfc-editor.org/rfc/rfc8446)<br>([archived](https://web.archive.org/web/20260515074752/https://www.rfc-editor.org/rfc/rfc8446)) | TLS 1.3 | [`tls.c`](../../src/kernel/tls.c) |
| [RFC 9846](https://www.rfc-editor.org/rfc/rfc9846)<br>([archived](https://web.archive.org/web/20261209084600/https://www.rfc-editor.org/info/rfc9846/)) | The stapled answer in TLS 1.3 | [`tls.c`](../../src/kernel/tls.c) |
| [RFC 6066](https://www.rfc-editor.org/rfc/rfc6066)<br>([archived](https://web.archive.org/web/20260425122409/https://www.rfc-editor.org/rfc/rfc6066)) | The stapled answer in TLS 1.2 | [`tls.c`](../../src/kernel/tls.c) |
| [RFC 5246](https://www.rfc-editor.org/rfc/rfc5246)<br>([archived](https://web.archive.org/web/20260517074100/https://www.rfc-editor.org/rfc/rfc5246)) | TLS 1.2, for servers with nothing newer | [`tls.c`](../../src/kernel/tls.c) |
| [RFC 5288](https://www.rfc-editor.org/rfc/rfc5288)<br>([archived](https://web.archive.org/web/20260326205431/https://www.rfc-editor.org/rfc/rfc5288))<br>[RFC 7905](https://www.rfc-editor.org/rfc/rfc7905)<br>([archived](https://web.archive.org/web/20251213094917/https://www.rfc-editor.org/rfc/rfc7905))<br>[RFC 7627](https://www.rfc-editor.org/rfc/rfc7627)<br>([archived](https://web.archive.org/web/20260221173054/https://www.rfc-editor.org/rfc/rfc7627)) | TLS 1.2's AES-GCM and ChaCha20 ciphers,<br>and its extended master secret | [`tls.c`](../../src/kernel/tls.c) |
| [RFC 7301](https://www.rfc-editor.org/rfc/rfc7301)<br>([archived](https://web.archive.org/web/20260514142820/https://www.rfc-editor.org/rfc/rfc7301)) | ALPN, asking for NTS's key exchange | [`tls.c`](../../src/kernel/tls.c) |
| [draft-ietf-tls-ecdhe-mlkem](https://datatracker.ietf.org/doc/draft-ietf-tls-ecdhe-mlkem/)<br>([archived](https://web.archive.org/web/20260720013905/https://datatracker.ietf.org/doc/draft-ietf-tls-ecdhe-mlkem/)) | The hybrid X25519MLKEM768 key exchange | [`tls.c`](../../src/kernel/tls.c) |
| [FIPS 203](https://csrc.nist.gov/pubs/fips/203/final)<br>([archived](https://web.archive.org/web/20261218165300/https://csrc.nist.gov/pubs/fips/203/final)) | ML-KEM, the post-quantum key agreement | [`mlkem.c`](../../src/kernel/mlkem.c) |
| [FIPS 202](https://csrc.nist.gov/pubs/fips/202/final)<br>([archived](https://web.archive.org/web/20261217163727/https://csrc.nist.gov/pubs/fips/202/final)) | SHA-3 and SHAKE | [`sha3.c`](../../src/kernel/sha3.c) |
| [FIPS 180-4](https://csrc.nist.gov/pubs/fips/180-4/upd1/final)<br>([archived](https://web.archive.org/web/20261217163724/https://csrc.nist.gov/pubs/fips/180-4/upd1/final)) | SHA-256, SHA-384 and SHA-512 | [`sha256.c`](../../src/kernel/sha256.c),<br>[`sha512.c`](../../src/kernel/sha512.c) |
| [RFC 2104](https://www.rfc-editor.org/rfc/rfc2104)<br>([archived](https://web.archive.org/web/20260428051624/https://www.rfc-editor.org/rfc/rfc2104)) | HMAC | [`sha256.c`](../../src/kernel/sha256.c) |
| [RFC 5869](https://www.rfc-editor.org/rfc/rfc5869)<br>([archived](https://web.archive.org/web/20260513200100/https://www.rfc-editor.org/rfc/rfc5869)) | HKDF | [`sha256.c`](../../src/kernel/sha256.c) |
| [RFC 8018](https://www.rfc-editor.org/rfc/rfc8018)<br>([archived](https://web.archive.org/web/20260412125015/https://www.rfc-editor.org/rfc/rfc8018)) | PBKDF2, a passphrase made into a key | [`sha256.c`](../../src/kernel/sha256.c) |
| [RFC 8439](https://www.rfc-editor.org/rfc/rfc8439)<br>([archived](https://web.archive.org/web/20260513195705/https://www.rfc-editor.org/rfc/rfc8439)) | ChaCha20 and Poly1305 | [`chacha.c`](../../src/kernel/chacha.c) |
| [FIPS 197](https://csrc.nist.gov/pubs/fips/197/final)<br>([archived](https://web.archive.org/web/20261217163725/https://csrc.nist.gov/pubs/fips/197/final)) | AES | [`aes.c`](../../src/kernel/aes.c) |
| [NIST SP 800-38D](https://csrc.nist.gov/pubs/sp/800/38/d/final)<br>([archived](https://web.archive.org/web/20261219013402/https://csrc.nist.gov/pubs/sp/800/38/d/final)) | GCM, the mode AES runs in for TLS | [`aes.c`](../../src/kernel/aes.c) |
| [RFC 5297](https://www.rfc-editor.org/rfc/rfc5297)<br>([archived](https://web.archive.org/web/20251122111125/https://www.rfc-editor.org/rfc/rfc5297))<br>[RFC 4493](https://www.rfc-editor.org/rfc/rfc4493)<br>([archived](https://web.archive.org/web/20260208235256/https://www.rfc-editor.org/rfc/rfc4493)) | AES-SIV and CMAC, NTS's cipher | [`aes.c`](../../src/kernel/aes.c) |
| [RFC 7748](https://www.rfc-editor.org/rfc/rfc7748)<br>([archived](https://web.archive.org/web/20260519183011/https://www.rfc-editor.org/rfc/rfc7748)) | X25519 | [`x25519.c`](../../src/kernel/x25519.c) |
| [IANA TLS parameters](https://www.iana.org/assignments/tls-parameters/tls-parameters.xhtml)<br>([archived](https://web.archive.org/web/20260816012751/https://www.iana.org/assignments/tls-parameters/tls-parameters.xhtml)) | Cipher suite and key group numbers | [`tls.c`](../../src/kernel/tls.c) |
| [RFC 5280](https://www.rfc-editor.org/rfc/rfc5280)<br>([archived](https://web.archive.org/web/20260517074100/https://www.rfc-editor.org/rfc/rfc5280)) | X.509 certificates and chains,<br>and lists of withdrawn certificates | [`x509.c`](../../src/kernel/x509.c),<br>[`revoke.c`](../../src/kernel/revoke.c) |
| [RFC 10007](https://www.rfc-editor.org/rfc/rfc10007) | Who may sign a list of withdrawn certificates | [`x509.c`](../../src/kernel/x509.c) |
| [RFC 6960](https://www.rfc-editor.org/rfc/rfc6960)<br>([archived](https://web.archive.org/web/20260514142820/https://www.rfc-editor.org/rfc/rfc6960)) | OCSP: the question and the signed answer | [`revoke.c`](../../src/kernel/revoke.c) |
| [RFC 9919](https://www.rfc-editor.org/rfc/rfc9919)<br>([archived](https://web.archive.org/web/20261117001908/https://www.rfc-editor.org/info/rfc9919/)) | How a client asks: SHA-256, GET or POST | [`revoke.c`](../../src/kernel/revoke.c) |
| [RFC 7633](https://www.rfc-editor.org/rfc/rfc7633)<br>([archived](https://web.archive.org/web/20251112170427/https://www.rfc-editor.org/rfc/rfc7633)) | A certificate that promises a stapled answer | [`x509.c`](../../src/kernel/x509.c) |
| [Firefox](https://github.com/mozilla-firefox/firefox)<br>([archived](https://web.archive.org/web/20261208001324/https://github.com/mozilla-firefox/firefox))<br>[Chromium](https://github.com/chromium/chromium)<br>([archived](https://web.archive.org/web/20261222054412/https://github.com/chromium/chromium)) | What the browsers do with each finding | [`revoke.c`](../../src/kernel/revoke.c) |
| [RFC 6125](https://www.rfc-editor.org/rfc/rfc6125)<br>([archived](https://web.archive.org/web/20260417121054/https://www.rfc-editor.org/rfc/rfc6125)) | A certificate's names against a host | [`x509.c`](../../src/kernel/x509.c) |
| [RFC 8017](https://www.rfc-editor.org/rfc/rfc8017)<br>([archived](https://web.archive.org/web/20260505184159/https://www.rfc-editor.org/rfc/rfc8017)) | RSA signatures, PKCS#1 and PSS | [`rsa.c`](../../src/kernel/rsa.c) |
| [FIPS 186-4](https://csrc.nist.gov/pubs/fips/186-4/final)<br>([archived](https://web.archive.org/web/20261210233804/https://csrc.nist.gov/pubs/fips/186-4/final)) | ECDSA | [`ecdsa.c`](../../src/kernel/ecdsa.c) |
| [SEC 2](https://www.secg.org/sec2-v2.pdf)<br>([archived](https://web.archive.org/web/20261215150855/https://www.secg.org/sec2-v2.pdf)) | The P-256 and P-384 curves | [`ecdsa.c`](../../src/kernel/ecdsa.c) |
| [NIST SP 800-90B](https://csrc.nist.gov/pubs/sp/800/90/b/final)<br>([archived](https://web.archive.org/web/20261204044652/https://csrc.nist.gov/pubs/sp/800/90/b/final)) | Judging the jitter that random<br>numbers start from | [`random.c`](../../src/kernel/random.c) |
| [certdata.txt](https://raw.githubusercontent.com/mozilla-firefox/firefox/main/security/nss/lib/ckfw/builtins/certdata.txt) | Mozilla's trusted authorities, and their date limits | [`mkroots.py`](../../tools/build/mkroots.py) |
| [Common CA Database](https://www.ccadb.org/)<br>([archived](https://web.archive.org/web/20261222194942/https://www.ccadb.org/)) | Mozilla's report on them: owners and name limits | [`mkroots.py`](../../tools/build/mkroots.py) |
| [OneCRL](https://blog.mozilla.org/security/2015/03/03/revoking-intermediate-certificates-introducing-onecrl/)<br>([archived](https://web.archive.org/web/20261207090101/https://blog.mozilla.org/security/2015/03/03/revoking-intermediate-certificates-introducing-onecrl/)) | The authority certificates Mozilla has withdrawn | [`mkroots.py`](../../tools/build/mkroots.py) |

### The network

| Standard | What it is | Implemented by |
|---|---|---|
| [RFC 826](https://www.rfc-editor.org/rfc/rfc826)<br>([archived](https://web.archive.org/web/20260518050147/https://www.rfc-editor.org/rfc/rfc826)) | ARP | [`ip.c`](../../src/kernel/ip.c) |
| [RFC 791](https://www.rfc-editor.org/rfc/rfc791)<br>([archived](https://web.archive.org/web/20260518050147/https://www.rfc-editor.org/rfc/rfc791)) | IPv4 | [`ip.c`](../../src/kernel/ip.c) |
| [RFC 792](https://www.rfc-editor.org/rfc/rfc792)<br>([archived](https://web.archive.org/web/20260512122314/https://www.rfc-editor.org/rfc/rfc792)) | ICMP (ping) | [`ip.c`](../../src/kernel/ip.c) |
| [RFC 1122](https://www.rfc-editor.org/rfc/rfc1122)<br>([archived](https://web.archive.org/web/20260518052918/https://www.rfc-editor.org/rfc/rfc1122)) | No answer to a ping sent to everybody | [`ip.c`](../../src/kernel/ip.c) |
| [RFC 768](https://www.rfc-editor.org/rfc/rfc768)<br>([archived](https://web.archive.org/web/20260506063955/https://www.rfc-editor.org/rfc/rfc768)) | UDP | [`ip.c`](../../src/kernel/ip.c) |
| [RFC 2131](https://www.rfc-editor.org/rfc/rfc2131)<br>([archived](https://web.archive.org/web/20260430091021/https://www.rfc-editor.org/rfc/rfc2131)) | DHCP | [`ip.c`](../../src/kernel/ip.c) |
| [RFC 1035](https://www.rfc-editor.org/rfc/rfc1035)<br>([archived](https://web.archive.org/web/20260513110847/https://www.rfc-editor.org/rfc/rfc1035)) | DNS | [`ip.c`](../../src/kernel/ip.c) |
| [RFC 9293](https://www.rfc-editor.org/rfc/rfc9293)<br>([archived](https://web.archive.org/web/20260518050629/https://www.rfc-editor.org/rfc/rfc9293)) | TCP | [`tcp.c`](../../src/kernel/tcp.c) |
| [RFC 2018](https://www.rfc-editor.org/rfc/rfc2018)<br>([archived](https://web.archive.org/web/20260119142847/https://www.rfc-editor.org/rfc/rfc2018)) | TCP SACK, saying which pieces came | [`tcp.c`](../../src/kernel/tcp.c) |
| [RFC 5681](https://www.rfc-editor.org/rfc/rfc5681)<br>([archived](https://web.archive.org/web/20260412025051/https://www.rfc-editor.org/rfc/rfc5681)) | TCP's congestion window | [`tcp.c`](../../src/kernel/tcp.c) |
| [RFC 6298](https://www.rfc-editor.org/rfc/rfc6298)<br>([archived](https://web.archive.org/web/20260518052906/https://www.rfc-editor.org/rfc/rfc6298)) | TCP's wait before sending again | [`tcp.c`](../../src/kernel/tcp.c) |
| [RFC 5961](https://www.rfc-editor.org/rfc/rfc5961)<br>([archived](https://web.archive.org/web/20260401132502/https://www.rfc-editor.org/rfc/rfc5961)) | A reset believed only at the right number | [`tcp.c`](../../src/kernel/tcp.c) |
| [RFC 9112](https://www.rfc-editor.org/rfc/rfc9112)<br>([archived](https://web.archive.org/web/20260509022945/https://www.rfc-editor.org/rfc/rfc9112)) | HTTP/1.1: pages, forms, chunked answers | [`web.c`](../../src/apps/browzer/web.c) |
| [RFC 1945](https://www.rfc-editor.org/rfc/rfc1945)<br>([archived](https://web.archive.org/web/20260313003724/https://www.rfc-editor.org/rfc/rfc1945)) | HTTP/1.0 | [`web.c`](../../src/apps/browzer/web.c) |
| [RFC 9110](https://www.rfc-editor.org/rfc/rfc9110)<br>([archived](https://web.archive.org/web/20261224065006/https://www.rfc-editor.org/rfc/rfc9110)) | HTTP's error codes, what each one means | [`httpcode.c`](../../src/apps/browzer/httpcode.c) |
| [HTTP status codes](https://www.iana.org/assignments/http-status-codes/http-status-codes.xhtml), IANA<br>([archived](https://web.archive.org/web/20260813022901/https://www.iana.org/assignments/http-status-codes/http-status-codes.xhtml)) | The codes' official names | [`httpcode.c`](../../src/apps/browzer/httpcode.c) |
| [RFC 6585](https://www.rfc-editor.org/rfc/rfc6585)<br>([archived](https://web.archive.org/web/20260520194549/https://www.rfc-editor.org/rfc/rfc6585))<br>[RFC 7725](https://www.rfc-editor.org/rfc/rfc7725)<br>([archived](https://web.archive.org/web/20261030095129/https://www.rfc-editor.org/rfc/rfc7725))<br>[RFC 8470](https://www.rfc-editor.org/rfc/rfc8470)<br>([archived](https://web.archive.org/web/20260207002056/https://www.rfc-editor.org/rfc/rfc8470))<br>[RFC 4918](https://www.rfc-editor.org/rfc/rfc4918)<br>([archived](https://web.archive.org/web/20261223031009/https://www.rfc-editor.org/rfc/rfc4918))<br>[RFC 5842](https://www.rfc-editor.org/rfc/rfc5842)<br>([archived](https://web.archive.org/web/20261122163918/https://www.rfc-editor.org/rfc/rfc5842)) | The error codes added to HTTP later | [`httpcode.c`](../../src/apps/browzer/httpcode.c) |
| [RFC 3986](https://www.rfc-editor.org/rfc/rfc3986)<br>([archived](https://web.archive.org/web/20260520194653/https://www.rfc-editor.org/rfc/rfc3986)) | URLs, joining a link to a page | [`url.c`](../../src/apps/browzer/url.c) |
| [RFC 6265bis](https://datatracker.ietf.org/doc/draft-ietf-httpbis-rfc6265bis/)<br>([archived](https://web.archive.org/web/20261206071609/https://datatracker.ietf.org/doc/draft-ietf-httpbis-rfc6265bis/)) | Cookies | [`cookie.c`](../../src/apps/browzer/cookie.c) |
| [HTML](https://html.spec.whatwg.org/), WHATWG<br>([archived](https://web.archive.org/web/20261219082945/https://html.spec.whatwg.org/)) | Tags, attributes, named characters | [`html`](../../src/apps/lib/html) |
| [ECMA-262](https://tc39.es/ecma262/)<br>([archived](https://web.archive.org/web/20261219091124/https://tc39.es/ecma262/)) | JavaScript | [`room`](../../src/room) |
| [RFC 8216](https://www.rfc-editor.org/rfc/rfc8216)<br>([archived](https://web.archive.org/web/20260228084744/https://www.rfc-editor.org/rfc/rfc8216)) | HLS, radio in short pieces | [`browzer.c`](../../src/apps/browzer/browzer.c) |
| SHOUTcast/Icecast<br>metadata (ICY) | Station titles | [`web.c`](../../src/apps/browzer/web.c) |

### Time

| Standard | What it is | Implemented by |
|---|---|---|
| [RFC 5905](https://www.rfc-editor.org/rfc/rfc5905)<br>([archived](https://web.archive.org/web/20260505200519/https://www.rfc-editor.org/rfc/rfc5905)) | NTP, setting the clock | [`nts.c`](../../src/kernel/nts.c), [`rtc.c`](../../src/kernel/rtc.c) |
| [RFC 8915](https://www.rfc-editor.org/rfc/rfc8915)<br>([archived](https://web.archive.org/web/20250304194832/https://www.rfc-editor.org/rfc/rfc8915)) | NTS, signed network time | [`nts.c`](../../src/kernel/nts.c) |
| [Directive 2000/84/EC](https://eur-lex.europa.eu/eli/dir/2000/84/oj)<br>([archived](https://web.archive.org/web/20261212203700/https://eur-lex.europa.eu/eli/dir/2000/84/oj)) | Europe's summer time: from 01:00 UTC on<br>the last Sunday of March to the same in October | [`rtc.c`](../../src/kernel/rtc.c), [`clockui.c`](../../src/kernel/clockui.c) |

### Files

| Document | Consulted for | Implemented by |
|---|---|---|
| [Microsoft's FAT specification](https://download.microsoft.com/download/1/6/1/161ba512-40e2-4cc9-843a-923143f3456c/fatgen103.doc)<br>([archived](https://web.archive.org/web/20261213063300/https://download.microsoft.com/download/1/6/1/161ba512-40e2-4cc9-843a-923143f3456c/fatgen103.doc))<br>(fatgen103, a Word file) | FAT12, FAT32's table, top folder<br>and FSInfo sector:<br>Floppies and cards read and written<br>The floppy image built<br>A hard disk formatted as FAT32 | <br><br>[`fs.c`](../../src/kernel/fs.c)<br>[`mkimage.py`](../../tools/build/mkimage.py)<br>[`install.c`](../../src/apps/decreasemehere/install.c) |
| [ISO 9660 (ECMA-119)](https://ecma-international.org/publications-and-standards/standards/ecma-119/)<br>([archived](https://web.archive.org/web/20261126001838/https://ecma-international.org/publications-and-standards/standards/ecma-119/))<br>[Joliet](https://www.pjrc.com/docs/specs/cdrom/joliet/pg1.html)<br>[Rock Ridge](https://people.freebsd.org/~emaste/rrip112.pdf)<br>([archived](https://web.archive.org/web/20240511131446/https://people.freebsd.org/~emaste/rrip112.pdf)) | A CD's folders and files,<br>and Joliet's and Rock Ridge's long names | [`iso.c`](../../src/kernel/iso.c) |
| [RFC 1950](https://www.rfc-editor.org/rfc/rfc1950)<br>([archived](https://web.archive.org/web/20260507013445/https://www.rfc-editor.org/rfc/rfc1950))<br>[RFC 1951](https://www.rfc-editor.org/rfc/rfc1951)<br>([archived](https://web.archive.org/web/20260513034416/https://www.rfc-editor.org/rfc/rfc1951)) | The zlib and deflate formats:<br>the floppy's packed programs,<br>zip files, PDFs | [`inflate.c`](../../src/kernel/inflate.c) |
| [PKWARE's APPNOTE](https://pkware.cachefly.net/webdocs/casestudies/APPNOTE.TXT)<br>([archived](https://web.archive.org/web/20261217123046/https://pkware.cachefly.net/webdocs/casestudies/APPNOTE.TXT)) | The zip file format: zip files,<br>EPUB books among them | [`zip.c`](../../src/apps/owl/zip.c) |
| [EPUB 3](https://www.w3.org/TR/epub-33/)<br>([archived](https://web.archive.org/web/20261214100842/https://www.w3.org/TR/epub-33/)) | A book's chapters, in order,<br>from its container (OCF)<br>Its table of contents<br>(EPUB 2's `toc.ncx`) | [`epub.c`](../../src/apps/owl/epub.c)<br><br>[`toc.c`](../../src/apps/owl/toc.c) |
| [CSS 2.1](https://www.w3.org/TR/CSS21/)<br>([archived](https://web.archive.org/web/20250208055311/https://www.w3.org/TR/CSS21/)) | How a book's text is set<br>What a page can show | [`css.c`](../../src/apps/owl/css.c)<br>[`css.c`](../../src/apps/browzer/css.c) |
| [ID3](https://id3.org/) v1 and v2.2 to 2.4<br>([archived](https://web.archive.org/web/20261214112320/https://id3.org/))<br>The Xing and VBRI headers<br>[RIFF WAVE](https://www.mmsp.ece.mcgill.ca/Documents/AudioFormats/WAVE/Docs/riffmci.pdf)<br>([archived](https://web.archive.org/web/20260829013810/https://www.mmsp.ece.mcgill.ca/Documents/AudioFormats/WAVE/Docs/riffmci.pdf))<br>iTunes's [`ilst`](https://developer.apple.com/documentation/quicktime-file-format/metadata_item_list_atom)<br>([archived](https://web.archive.org/web/20250923034553/https://developer.apple.com/documentation/quicktime-file-format/metadata_item_list_atom))<br>[BMP's header](https://learn.microsoft.com/en-us/windows/win32/api/wingdi/ns-wingdi-bitmapinfoheader)<br>([archived](https://web.archive.org/web/20261117164151/https://learn.microsoft.com/en-us/windows/win32/api/wingdi/ns-wingdi-bitmapinfoheader)) | What a file holds | [`meta.c`](../../src/apps/inventory/meta.c) |
| [CommonMark](https://commonmark.org/)<br>([archived](https://web.archive.org/web/20261217162715/https://commonmark.org/))<br>[Markdown](https://daringfireball.net/projects/markdown/)<br>([archived](https://web.archive.org/web/20261219082950/https://daringfireball.net/projects/markdown/)) | How scribe keeps a document as text | [`doc.c`](../../src/apps/scribe/doc.c) |
| [ISO 32000-1](https://opensource.adobe.com/dc-acrobat-sdk-docs/pdfstandards/PDF32000_2008.pdf) (PDF 1.7)<br>([archived](https://web.archive.org/web/20261214164823/https://opensource.adobe.com/dc-acrobat-sdk-docs/pdfstandards/PDF32000_2008.pdf)) | Reading PDFs: objects,<br>cross-references, filters, fonts,<br>text, the standard security handler | [`pdf`](../../src/apps/lib/pdf) |
| [ISO 32000-1](https://opensource.adobe.com/dc-acrobat-sdk-docs/pdfstandards/PDF32000_2008.pdf) (PDF 1.7)<br>([archived](https://web.archive.org/web/20261214164823/https://opensource.adobe.com/dc-acrobat-sdk-docs/pdfstandards/PDF32000_2008.pdf)) | Drawing a PDF's pages (8 and 9):<br>graphics state, paths, clipping,<br>colour spaces, images, text showing | [`pdfdraw`](../../src/apps/lib/pdfdraw) |
| [ISO 32000-2](https://pdfa.org/resource/iso-32000-2/) (PDF 2.0)<br>([archived](https://web.archive.org/web/20261204221641/https://pdfa.org/resource/iso-32000-2/)) | Opening protected PDFs: AES-256<br>sealing, revision 6 (7.6.4.3.4) | [`crypt.c`](../../src/apps/lib/pdf/crypt.c) |
| [RFC 1321](https://www.rfc-editor.org/rfc/rfc1321)<br>([archived](https://web.archive.org/web/20260519044449/https://www.rfc-editor.org/rfc/rfc1321))<br>[FIPS 180-4](https://csrc.nist.gov/pubs/fips/180-4/upd1/final)<br>([archived](https://web.archive.org/web/20261217163724/https://csrc.nist.gov/pubs/fips/180-4/upd1/final))<br>[FIPS 197](https://csrc.nist.gov/pubs/fips/197/final)<br>([archived](https://web.archive.org/web/20261217163725/https://csrc.nist.gov/pubs/fips/197/final)) | MD5, SHA-2 and AES: the hashes<br>and cipher behind that protection | [`crypt.c`](../../src/apps/lib/pdf/crypt.c) |
| [Adobe Glyph List](https://github.com/adobe-type-tools/agl-aglfn)<br>([archived](https://web.archive.org/web/20260907225915/https://github.com/adobe-type-tools/agl-aglfn)) | Glyph names to Unicode, copied<br>Licence: [`THIRD-PARTY.txt`](../../licenses/THIRD-PARTY.txt) | [`pdftab.h`](../../src/apps/lib/pdf/gen/pdftab.h) |
| Adobe Technical Notes<br>[5014](https://adobe-type-tools.github.io/font-tech-notes/pdfs/5014.CIDFont_Spec.pdf)<br>([archived](https://web.archive.org/web/20261115213658/https://adobe-type-tools.github.io/font-tech-notes/pdfs/5014.CIDFont_Spec.pdf))<br>[5411](https://www.adobe.com/content/dam/acom/en/devnet/acrobat/pdfs/5411.ToUnicode.pdf)<br>([archived](https://web.archive.org/web/20210413145518/https://www.adobe.com/content/dam/acom/en/devnet/acrobat/pdfs/5411.ToUnicode.pdf)) | CMaps and ToUnicode:<br>what a font's codes mean | [`font.c`](../../src/apps/lib/pdf/font.c) |
| Adobe's Helvetica and Times-Roman<br>font metrics (AFM), from [ReportLab](https://pypi.org/project/reportlab/)<br>([archived](https://web.archive.org/web/20261201083934/https://pypi.org/project/reportlab/)) | Widths for fonts that give none | [`pdftab.h`](../../src/apps/lib/pdf/gen/pdftab.h) |
| [OpenType specification](https://learn.microsoft.com/en-us/typography/opentype/spec/)<br>([archived](https://web.archive.org/web/20261217041110/https://learn.microsoft.com/en-us/typography/opentype/spec/)) | Drawing TrueType letters:<br>`glyf`, `loca`, `cmap`, `hmtx` | [`font.c`](../../src/apps/lib/raster/font.c) |
| [Adobe Technical Note 5176](https://adobe-type-tools.github.io/font-tech-notes/pdfs/5176.CFF.pdf)<br>([archived](https://web.archive.org/web/20261203093958/https://adobe-type-tools.github.io/font-tech-notes/pdfs/5176.CFF.pdf)) | Reading CFF fonts<br>(the Compact Font Format) | [`cff.c`](../../src/apps/lib/raster/cff.c) |
| [Adobe Technical Note 5177](https://adobe-type-tools.github.io/font-tech-notes/pdfs/5177.Type2.pdf)<br>([archived](https://web.archive.org/web/20261114215242/https://adobe-type-tools.github.io/font-tech-notes/pdfs/5177.Type2.pdf)) | Drawing their letters<br>(Type 2 charstrings) | [`cff.c`](../../src/apps/lib/raster/cff.c) |
| [Adobe Type 1 Font Format](https://adobe-type-tools.github.io/font-tech-notes/pdfs/T1_SPEC.pdf)<br>([archived](https://web.archive.org/web/20261203082716/https://adobe-type-tools.github.io/font-tech-notes/pdfs/T1_SPEC.pdf)) | Reading and drawing Type 1 fonts:<br>eexec, charstrings, `seac`, flex | [`t1.c`](../../src/apps/lib/raster/t1.c) |
| [Adobe Technical Note 5004](https://adobe-type-tools.github.io/font-tech-notes/pdfs/5004.AFM_Spec.pdf)<br>([archived](https://web.archive.org/web/20261114212549/https://adobe-type-tools.github.io/font-tech-notes/pdfs/5004.AFM_Spec.pdf)) | The standard fonts' letters spaced,<br>from ReportLab's copy of their AFM files | [`tables.h`](../../src/apps/lib/raster/gen/tables.h) |

### Pictures

| Document | Consulted for | Implemented by |
|---|---|---|
| [ITU-T T.81](https://www.itu.int/rec/T-REC-T.81) (ISO/IEC 10918-1)<br>([archived](https://web.archive.org/web/20261028102823/https://www.itu.int/rec/T-REC-T.81)) | JPEG pictures | [`jpeg.c`](../../src/apps/lib/jpeg/jpeg.c) |
| [ITU-T T.871](https://www.itu.int/rec/T-REC-T.871)<br>([archived](https://web.archive.org/web/20261207023620/https://www.itu.int/rec/T-REC-T.871)) | JFIF 1.02: YCbCr to RGB | [`jpeg.c`](../../src/apps/lib/jpeg/jpeg.c) |
| [Adobe Technical Note 5116](https://sunsite.icm.edu.pl/packages/lprng/RESOURCES/ADOBE/5116.DCT_Filter.pdf) | The APP14 marker: CMYK and YCCK | [`jpeg.c`](../../src/apps/lib/jpeg/jpeg.c) |
| Arai, Agui and Nakajima (1988):<br>["A fast DCT-SQ scheme for images"](https://search.ieice.org/bin/summary.php?id=e71-e_11_1095)<br>([archived](https://web.archive.org/web/20240414144541/https://search.ieice.org/bin/summary.php?id=e71-e_11_1095)) | The 8-point inverse DCT | [`jpeg.c`](../../src/apps/lib/jpeg/jpeg.c) |
| [Portable Network Graphics (PNG)](https://www.w3.org/TR/png/), W3C<br>([archived](https://web.archive.org/web/20261217071613/https://www.w3.org/TR/png/)) | PNG pictures | [`png.c`](../../src/apps/lib/png/png.c) |
| [GIF89a specification](https://www.w3.org/Graphics/GIF/spec-gif89a.txt), CompuServe (1990)<br>([archived](https://web.archive.org/web/20261213090608/https://www.w3.org/Graphics/GIF/spec-gif89a.txt)) | GIF pictures | [`gif.c`](../../src/apps/lib/gif/gif.c) |
| [RFC 9649](https://www.rfc-editor.org/rfc/rfc9649)<br>([archived](https://web.archive.org/web/20260507012921/https://www.rfc-editor.org/rfc/rfc9649))<br>[RFC 6386](https://www.rfc-editor.org/rfc/rfc6386)<br>([archived](https://web.archive.org/web/20260507013651/https://www.rfc-editor.org/rfc/rfc6386)) | WebP pictures, and the VP8<br>frames inside them | [`webp`](../../src/apps/lib/webp) |
| [SVG 1.1](https://www.w3.org/TR/SVG11/), W3C<br>([archived](https://web.archive.org/web/20261219074959/https://www.w3.org/TR/SVG11/)) | Shapes and paths | [`svg.c`](../../src/apps/browzer/svg.c) |

### Sound

| Document | Consulted for | Implemented by |
|---|---|---|
| ProTracker MOD format notes | Playing .mod songs | [`tracker.c`](../../src/apps/lib/audio/tracker.c) |
| [XM.TXT](https://mirror.aluigi.org/mymusic/xm.txt), Triton's format notes<br>([archived](https://web.archive.org/web/20250117153929/https://mirror.aluigi.org/mymusic/xm.txt)) | Playing .xm songs | [`tracker.c`](../../src/apps/lib/audio/tracker.c) |
| [S3M format notes](https://discmaster.textfiles.com/view/10567/HPAVC%20CD-ROM.iso/pc/ST321.ZIP/TECH.DOC) (Scream Tracker 3) | Playing .s3m songs | [`tracker.c`](../../src/apps/lib/audio/tracker.c) |
| [IT format notes](https://github.com/schismtracker/schismtracker/wiki/ITTECH.TXT) (Impulse Tracker)<br>([archived](https://web.archive.org/web/20260303161312/https://github.com/schismtracker/schismtracker/wiki/ITTECH.TXT)) | Playing .it songs, with their<br>2.14 sample packing | [`tracker.c`](../../src/apps/lib/audio/tracker.c) |
| ISO/IEC [11172-3](https://www.iso.org/standard/22412.html)<br>([archived](https://web.archive.org/web/20261212213223/https://www.iso.org/standard/22412.html))<br>ISO/IEC [13818-3](https://www.iso.org/standard/26797.html)<br>([archived](https://web.archive.org/web/20261218003959/https://www.iso.org/standard/26797.html)) | MPEG audio: playing mp3 files | [`mp3.c`](../../src/apps/lib/audio/mp3.c) |
| [PDMP3](https://github.com/technosaurus/PDMP3), public domain<br>([archived](https://web.archive.org/web/20260221081140/https://github.com/technosaurus/PDMP3)) | The standard's tables, copied<br>Licence: [`THIRD-PARTY.txt`](../../licenses/THIRD-PARTY.txt) | [`mp3tab.h`](../../src/apps/lib/audio/gen/mp3tab.h) |
| ISO/IEC [13818-7](https://www.iso.org/standard/43345.html)<br>([archived](https://web.archive.org/web/20261218005001/https://www.iso.org/standard/43345.html))<br>ISO/IEC [14496-3](https://www.iso.org/standard/76383.html)<br>([archived](https://web.archive.org/web/20261218215532/https://www.iso.org/standard/76383.html)) | Playing AAC | [`aac.c`](../../src/apps/lib/audio/aac.c) |
| ISO/IEC [14496-12](https://www.iso.org/standard/83102.html)<br>([archived](https://web.archive.org/web/20261219090223/https://www.iso.org/standard/83102.html))<br>ISO/IEC [14496-14](https://www.iso.org/standard/79110.html)<br>([archived](https://web.archive.org/web/20261219041733/https://www.iso.org/standard/79110.html)) | MP4 files: AAC in .m4a and .mp4<br>HLS pieces | [`mp4.c`](../../src/apps/lib/audio/mp4.c)<br>[`browzer.c`](../../src/apps/browzer/browzer.c) |
| [VisualOn AAC encoder](https://github.com/mstorsjo/vo-aacenc), Apache 2.0<br>([archived](https://web.archive.org/web/20260124144241/https://github.com/mstorsjo/vo-aacenc)) | The codebooks, copied<br>Licence: [`THIRD-PARTY.txt`](../../licenses/THIRD-PARTY.txt) | [`aactab.h`](../../src/apps/lib/audio/gen/aactab.h) |
| [Vorbis I specification](https://xiph.org/vorbis/doc/Vorbis_I_spec.html)<br>([archived](https://web.archive.org/web/20261215115241/https://xiph.org/vorbis/doc/Vorbis_I_spec.html)) | Playing Ogg Vorbis | [`vorbis.c`](../../src/apps/lib/audio/vorbis.c) |
| [RFC 3533](https://www.rfc-editor.org/rfc/rfc3533)<br>([archived](https://web.archive.org/web/20260223183855/https://www.rfc-editor.org/rfc/rfc3533)) | Ogg: pages and packets | [`vorbis.c`](../../src/apps/lib/audio/vorbis.c) |
| [RFC 9639](https://www.rfc-editor.org/rfc/rfc9639)<br>([archived](https://web.archive.org/web/20260307090926/https://www.rfc-editor.org/rfc/rfc9639)) | Playing FLAC | [`flac.c`](../../src/apps/lib/audio/flac.c) |
| [Ogg FLAC mapping](https://xiph.org/flac/ogg_mapping.html)<br>([archived](https://web.archive.org/web/20261217000549/https://xiph.org/flac/ogg_mapping.html)) | FLAC inside Ogg | [`vorbis.c`](../../src/apps/lib/audio/vorbis.c) |
| [RFC 6716](https://www.rfc-editor.org/rfc/rfc6716)<br>([archived](https://web.archive.org/web/20260312155138/https://www.rfc-editor.org/rfc/rfc6716))<br>[RFC 7845](https://www.rfc-editor.org/rfc/rfc7845)<br>([archived](https://web.archive.org/web/20260317114714/https://www.rfc-editor.org/rfc/rfc7845)) | Opus: its music layer, CELT,<br>and Opus inside Ogg | [`opus.c`](../../src/apps/lib/audio/opus.c) |
| [libopus](https://opus-codec.org/) 1.4, BSD<br>([archived](https://web.archive.org/web/20261219232907/https://opus-codec.org/)) | RFC 6716's numbers, copied<br>Licence: [`THIRD-PARTY.txt`](../../licenses/THIRD-PARTY.txt) | [`opustab.h`](../../src/apps/lib/audio/gen/opustab.h) |
| B. G. Lee (1984):<br>["A new algorithm to compute the DCT"](https://doi.org/10.1109/TASSP.1984.1164443) | The DCT in mp3's synthesis | [`dct.c`](../../src/apps/lib/dsp/dct.c) |
| J. F. Kaiser (1974): "Nonrecursive<br>digital filter design using the<br>I0-sinh window function" | Music fitted to the card's speed<br>The player's filter at half speed | [`rerate.c`](../../src/kernel/rerate.c)<br>[`mkfir.py`](../../tools/build/mkfir.py) |
| [Inside Macintosh: Sound](https://developer.apple.com/library/archive/documentation/mac/Sound/Sound-2.html)<br>([archived](https://web.archive.org/web/20261004094825/https://developer.apple.com/library/archive/documentation/mac/Sound/Sound-2.html)) | The double-buffer callback:<br>refilling at interrupt time | [`audio.c`](../../src/kernel/audio.c) |
| The Kansas City standard,<br>[BYTE, Feb. 1976](https://archive.org/details/byte-magazine-1976-02) | Two tones, at 1200 bits a second:<br>maelcum's tapes | [`tape`](../../src/apps/lib/tape) |
| [ITU-T V.41](https://www.itu.int/rec/T-REC-V.41)<br>([archived](https://web.archive.org/web/20260912084107/https://www.itu.int/rec/T-REC-V.41)) | The CRC-16/CCITT check:<br>each tape block checked | [`tape`](../../src/apps/lib/tape) |

### Letters and keys

| Document | Consulted for | Implemented by |
|---|---|---|
| [The Unicode Standard](https://www.unicode.org/versions/latest/core-spec/chapter-3/) | Korean letters drawn<br>(3.12, Hangul syllables) | [`mkhangul.py`](../../tools/build/mkhangul.py) |
| [Linux's keyboard files](https://gitlab.freedesktop.org/xkeyboard-config/xkeyboard-config/-/tree/master/symbols) (xkb)<br>([archived](https://web.archive.org/web/20240916004056/https://gitlab.freedesktop.org/xkeyboard-config/xkeyboard-config/-/tree/master/symbols)) | The Bulgarian, Ukrainian,<br>Romanian and Hebrew layouts | [`mkkeymap.py`](../../tools/build/mkkeymap.py) |
| KS X 5002 | The 2-set Korean layout:<br>Korean typed on American keys | [`mkkeymap.py`](../../tools/build/mkkeymap.py)<br>[`keymap.c`](../../src/kernel/keymap.c) |
| Microsoft's code page [437](https://www.unicode.org/Public/MAPPINGS/VENDORS/MICSFT/PC/CP437.TXT)<br>([archived](https://web.archive.org/web/20261121020632/https://www.unicode.org/Public/MAPPINGS/VENDORS/MICSFT/PC/CP437.TXT))<br>Microsoft's code page [1252](https://www.unicode.org/Public/MAPPINGS/VENDORS/MICSFT/WINDOWS/CP1252.TXT)<br>([archived](https://web.archive.org/web/20261219074645/https://www.unicode.org/Public/MAPPINGS/VENDORS/MICSFT/WINDOWS/CP1252.TXT)) | DOS and Windows text<br>in scribe and owl | [`textfile`](../../src/apps/lib/textfile) |
| [Scale2x](https://www.scale2x.it/)<br>([archived](https://web.archive.org/web/20260914071538/https://www.scale2x.it/)) | Letters at double size, rounded<br>Owl's big headings<br>The "easy" face (EPX, the same) | [`term.c`](../../src/kernel/term.c)<br>[`look.c`](../../src/apps/owl/look.c)<br>[`mkfont.py`](../../tools/build/mkfont.py) |
| [FreeType's notes on text rendering](https://freetype.org/freetype2/docs/hinting/text-rendering-general.html)<br>([archived](https://web.archive.org/web/20261205172708/https://freetype.org/freetype2/docs/hinting/text-rendering-general.html)) | Letters fitted to the pixel grid,<br>with fewer half-tones | [`mkfont.py`](../../tools/build/mkfont.py) |

## Hardware

The PC's BIOS and chips, and the laptop's own chips and cards.

| Document | Consulted for | Implemented by |
|---|---|---|
| [Ralf Brown's Interrupt List](https://www.cs.cmu.edu/~ralf/files.html)<br>([archived](https://web.archive.org/web/20261214010922/https://www.cs.cmu.edu/~ralf/files.html)) | The BIOS calls:<br>`INT 10h`, video<br>`INT 13h`, disk<br>`INT 15h`, memory size<br>`INT 15h`, APM power<br>The BIOS data area | <br>[`vbe.c`](../../src/kernel/vbe.c), [`vga.c`](../../src/kernel/vga.c)<br>[`disk.c`](../../src/kernel/disk.c)<br>[`start.S`](../../src/kernel/start.S)<br>[`cpu.c`](../../src/kernel/cpu.c)<br>[`start.S`](../../src/kernel/start.S) |
| [VESA BIOS Extension (VBE)](https://discmaster.textfiles.com/view/10567/HPAVC%20CD-ROM.iso/pc/UGPRG.ZIP/VGA-MISC/VBE20.DOC)<br>Core Functions, version 2.0 | The 800×600 mode<br>and the flat frame buffer | [`vbe.c`](../../src/kernel/vbe.c), [`vga.c`](../../src/kernel/vga.c) |
| [APM BIOS Interface Specification 1.2](http://www.microsoft.com/whdc/archive/amp_12.mspx)<br>([archived](https://web.archive.org/web/20100724174624/http://www.microsoft.com/whdc/archive/amp_12.mspx)) | Switching the power off | [`cpu.c`](../../src/kernel/cpu.c) |
| [The OSDev wiki](https://wiki.osdev.org/) | The PC's own chips:<br>Intel 8259A interrupt controller<br>Intel 8254 timer<br>8042 keyboard controller<br>The A20 gate<br>16550 serial chip<br>MC146818 CMOS clock<br>VGA registers<br>Yamaha FM sound, YM3812 (OPL2)<br>and YMF262 (OPL3) | <br>[`idt.c`](../../src/kernel/idt.c)<br>[`time.c`](../../src/kernel/time.c)<br>[`kbd.c`](../../src/kernel/kbd.c)<br>[`start.S`](../../src/kernel/start.S)<br>[`serial.c`](../../src/kernel/serial.c)<br>[`rtc.c`](../../src/kernel/rtc.c)<br>[`vga.c`](../../src/kernel/vga.c)<br>[`sound.c`](../../src/kernel/sound.c) |
| Intel 82365SL datasheet | The ExCA registers: finds the two<br>PC Card slots, powers a card up<br>and maps it in | [`pcic.c`](../../src/kernel/pcic.c) |
| [PC Card Standard](https://people.freebsd.org/~wpaul/pccard/04me80.pdf), volume 4 | The Card Information Structure:<br>reads what a card says it is,<br>which `card` shows | [`pcic.c`](../../src/kernel/pcic.c) |
| [3Com EtherLink III technical reference](https://www.janwagemakers.be/PIC18F452_3COM_3C509B_Ethernet/3c5x9b.pdf)<br>([archived](https://web.archive.org/web/20241025230238/https://www.janwagemakers.be/PIC18F452_3COM_3C509B_Ethernet/3c5x9b.pdf)) | The laptop's network card,<br>the 3C589, sending and receiving | [`el3.c`](../../src/kernel/el3.c) |
| [National Semiconductor DP8390D<br>datasheet](https://bochs.sourceforge.io/techspec/DP8390D.pdf.gz)<br>([archived](https://web.archive.org/web/20260115103349/https://bochs.sourceforge.io/techspec/DP8390D.pdf.gz)) | The emulator's network card<br>(the NE2000's chip), for testing<br>without the laptop | [`ne2000.c`](../../src/kernel/ne2000.c) |
| [Chips & Technologies 65550<br>data sheet, rev. 1.5](https://bitsavers.org/components/chipsAndTech/CHIPS_65550_199710.pdf)<br>([archived](https://web.archive.org/web/20260223090030/https://bitsavers.org/components/chipsAndTech/CHIPS_65550_199710.pdf)) | The picture stretched edge to edge<br>(FR40, FR48: 15-30 to 15-35)<br>The panel's power stepped down<br>and up when the screen starts<br>again (FR04: 15-3) | [`panel.c`](../../src/kernel/panel.c)<br><br>[`main.c`](../../src/kernel/main.c) |
| [VEXP 1.3](http://www.dil.u-net.com/vexp.htm) by Adrian Gradwell<br>([archived](https://web.archive.org/web/20140905095056/http://www.dil.u-net.com/vexp.htm))<br>(freeware, 1997) | Which values stretch the picture,<br>and that the BIOS undoes them<br>at every mode change | [`panel.c`](../../src/kernel/panel.c) |
| [Creative's Sound Blaster hardware<br>programming guide](https://pdos.csail.mit.edu/6.1810/2004/readings/hardware/SoundBlaster.pdf) | Sound through the card's DSP;<br>16 bits on the emulator's<br>Sound Blaster 16 | [`audio.c`](../../src/kernel/audio.c) |
| [ESS ES688 AudioDrive<br>product brief (09/94)](https://dosdays.co.uk/media/ess/688.pdf) | The switched filter on its output | [`audio.c`](../../src/kernel/audio.c) |
| [ESS ES1888 AudioDrive design guide](https://sunsite.icm.edu.pl/Linux/linux-uk/alan/Kernel/Documents/ESS-tech/es1888.pdf) | Hints only (a later chip), each<br>checked on the laptop's ES688:<br>its own mode, 16 bits at 44.1 kHz;<br>the quiet hold;<br>the sample and filter clocks | <br><br>[`audio.c`](../../src/kernel/audio.c) |
| ESS's own ES688 drivers for Windows | The filter clock they pick at each<br>rate; nothing copied | [`audio.c`](../../src/kernel/audio.c) |
| Toshiba's material on the 430CDT:<br>its maintenance manual and spec sheets,<br>two Atlas support CDs (1995, 1997),<br>drivers for the 430 and 435<br>and photographs of the machine | Read for facts only; not included<br>Which chips the laptop has<br>and the ports they sit on:<br>ESS 688, YMF262, F65550, 16550<br>How the floppy and panel are wired<br>The disk and CD on the ISA bus,<br>PIO only (figure 1-3, table 1-3) | <br><br><br><br><br>[`ata.c`](../../src/kernel/ata.c) |
| [ATA/ATAPI-4 (T13 1153D)](https://stuff.mit.edu/afs/sipb/contrib/doc/specs/protocol/ata/ata4.pdf) | The card and the CD drive found,<br>named, read and written: IDENTIFY,<br>SET MULTIPLE MODE, PACKET,<br>READ and WRITE MULTIPLE,<br>IDENTIFY PACKET DEVICE | [`ata.c`](../../src/kernel/ata.c) |
| [SCSI Multimedia Commands (MMC-3),<br>T10 draft rev. 10g](https://archive.org/details/mmc3r10g) | A CD's track list (READ TOC),<br>its music read (READ CD) or played<br>by the drive (PLAY AUDIO MSF) | [`iso.c`](../../src/kernel/iso.c) |
| [Intel 64 and IA-32 Software Developer's<br>Manual](https://www.intel.com/content/www/us/en/developer/articles/technical/intel-sdm.html), volumes 2 and 3B<br>([archived](https://web.archive.org/web/20261219033914/https://www.intel.com/content/www/us/en/developer/articles/technical/intel-sdm.html)) | Instructions (vol. 2): the HUD's<br>window on the processor<br>Event counters (vol. 3B, 18.23.1,<br>table 19-38): the `[pmc]` lines<br>of test builds | [`disasm.c`](../../src/kernel/disasm.c)<br><br>[`player.c`](../../src/kernel/player.c) |
| [Intel 8237A DMA controller datasheet](https://pdos.csail.mit.edu/6.1810/2004/readings/hardware/8237A.pdf) | Sound looping on channel 1<br>Floppy data on channel 2 | [`audio.c`](../../src/kernel/audio.c)<br>[`fdc.c`](../../src/kernel/fdc.c) |
| [NEC µPD765 floppy controller datasheet](https://bitsavers.org/components/nec/_dataSheets/uPD765_Data_Sheet_Dec78.pdf)<br>([archived](https://web.archive.org/web/20251013222709/https://bitsavers.org/components/nec/_dataSheets/uPD765_Data_Sheet_Dec78.pdf)) | Its commands, READ ID,<br>and both sides in one read (MT) | [`fdc.c`](../../src/kernel/fdc.c) |
| [Intel 82077AA floppy<br>controller datasheet](https://mirror.cs.msu.ru/oldlinux.org/Linux.old/study/hardware/Floppy/82077AA_FloppyControllerDatasheet.pdf)<br>([archived](https://web.archive.org/web/20250517193913/https://mirror.cs.msu.ru/oldlinux.org/Linux.old/study/hardware/Floppy/82077AA_FloppyControllerDatasheet.pdf)) | The disk-changed line | [`fdc.c`](../../src/kernel/fdc.c) |

## Checking the work

| Tool | Used for |
|---|---|
| [NIST ACVP test vectors](https://github.com/usnistgov/ACVP-Server)<br>([archived](https://web.archive.org/web/20261204044309/https://github.com/usnistgov/ACVP-Server)) | Official ML-KEM-768 test answers |
| [mpg123](https://www.mpg123.de/)<br>([archived](https://web.archive.org/web/20261216061432/https://www.mpg123.de/))<br>[LAME](https://lame.sourceforge.io/)<br>([archived](https://web.archive.org/web/20261217003315/https://lame.sourceforge.io/))<br>[libvorbis](https://xiph.org/vorbis/)<br>([archived](https://web.archive.org/web/20261219232909/https://xiph.org/vorbis/))<br>[libFLAC](https://xiph.org/flac/)<br>([archived](https://web.archive.org/web/20261215110349/https://xiph.org/flac/)) | Reference decodes, test audio |
| [GStreamer](https://gstreamer.freedesktop.org/)<br>([archived](https://web.archive.org/web/20261218062617/https://gstreamer.freedesktop.org/))<br>(with FFmpeg, TwoLAME, libopus) | Test audio and reference decodes |
| [libopenmpt](https://lib.openmpt.org/)<br>([archived](https://web.archive.org/web/20261208121049/https://lib.openmpt.org/)) | The reference for tracker songs |
| [libjpeg-turbo](https://libjpeg-turbo.org/) (cjpeg, djpeg)<br>([archived](https://web.archive.org/web/20261218025528/https://libjpeg-turbo.org/))<br>[Pillow](https://python-pillow.org/)<br>([archived](https://web.archive.org/web/20261217174321/https://python-pillow.org/))<br>[ImageMagick](https://imagemagick.org/)<br>([archived](https://web.archive.org/web/20261218133740/https://imagemagick.org/)) | Test JPEGs and reference decodes |
| [libwebp](https://developers.google.com/speed/webp) (cwebp)<br>([archived](https://web.archive.org/web/20261219075244/https://developers.google.com/speed/webp)) | Test WebP pictures |
| [Ghostscript](https://www.ghostscript.com/)<br>([archived](https://web.archive.org/web/20261216155208/https://www.ghostscript.com/))<br>[Poppler](https://poppler.freedesktop.org/)<br>([archived](https://web.archive.org/web/20261214162049/https://poppler.freedesktop.org/)) | Test PDFs; pages and text to compare against |
| genisoimage and [dosfstools](https://github.com/dosfstools/dosfstools)<br>([archived](https://web.archive.org/web/20260921000028/https://github.com/dosfstools/dosfstools)) | Test CDs and FAT32 cards;<br>`fsck.fat` judging [`fs.c`](../../src/kernel/fs.c) |
| [test262](https://github.com/tc39/test262)<br>([archived](https://web.archive.org/web/20261207153358/https://github.com/tc39/test262)) | The official JavaScript tests |
| [web-features](https://github.com/web-platform-dx/web-features)<br>([archived](https://web.archive.org/web/20261129180241/https://github.com/web-platform-dx/web-features)) | Which web features sites use |
| [SomaFM](https://somafm.com/)<br>([archived](https://web.archive.org/web/20261215170701/https://somafm.com/)) | Recordings of real AAC stations to test with |
| [OpenSSL](https://www.openssl.org/)<br>([archived](https://web.archive.org/web/20261218000947/https://www.openssl.org/)) | Cross-checking the encryption;<br>a local TLS test server |
| [Python](https://www.python.org/) `hashlib`<br>([archived](https://web.archive.org/web/20261220134227/https://www.python.org/)) | Cross-checking SHA-3, SHAKE, SHA-384, SHA-512 |
| [pyca/cryptography](https://cryptography.io/) | Test signatures and test certificate chains |
| [IANA time zone database](https://www.iana.org/time-zones)<br>([archived](https://web.archive.org/web/20261219041349/https://www.iana.org/time-zones))<br>through Python's `zoneinfo` | The clock's zones and summer time,<br>checked by [`zonetest.py`](../../test/zonetest.py) |
| [QEMU](https://www.qemu.org/)<br>([archived](https://web.archive.org/web/20261218152603/https://www.qemu.org/)) | Running FLOPOS without the laptop |
| [QEMU's PC Card code](https://github.com/proxmox/qemu/blob/master/hw/pcmcia/pcmcia.c) | Whether QEMU could emulate the 3Com card (no) |
| [mtools](https://www.gnu.org/software/mtools/)<br>([archived](https://web.archive.org/web/20261216011255/https://www.gnu.org/software/mtools/)) | Building the floppy image |
| [7-Zip](https://www.7-zip.org/) (p7zip)<br>([archived](https://web.archive.org/web/20261220120747/https://www.7-zip.org/)) | Packing the floppy's programs: its deflate,<br>unpacked by the kernel's own |
| [PyTorch](https://pytorch.org/)<br>([archived](https://web.archive.org/web/20261219005842/https://pytorch.org/)) | Training the wizard |
| [fontTools](https://github.com/fonttools/fonttools)<br>([archived](https://web.archive.org/web/20261217203735/https://github.com/fonttools/fonttools))<br>[FreeType](https://freetype.org/) (freetype-py)<br>([archived](https://web.archive.org/web/20261217201730/https://freetype.org/)) | Making test fonts, and drawing letters<br>to compare with [`raster`](../../src/apps/lib/raster)'s |

## Services FLOPOS uses

| Service | Used for | Implemented by |
|---|---|---|
| [DuckDuckGo Lite](https://lite.duckduckgo.com/lite/)<br>([archived](https://web.archive.org/web/20261216013302/https://lite.duckduckgo.com/lite/)) | Searching, when what is typed<br>in the address line is not an address | [`browzer.c`](../../src/apps/browzer/browzer.c) |
| [Radio Browser](https://www.radio-browser.info/)<br>([archived](https://web.archive.org/web/20261214154251/https://www.radio-browser.info/)) | Stations on radio pages that ask<br>this open directory for them | [`web.c`](../../src/apps/browzer/web.c) |
| [Netnod](https://www.netnod.se/) (Sweden)<br>([archived](https://web.archive.org/web/20261214181733/https://www.netnod.se/))<br>[PTB](https://www.ptb.de/) (Germany)<br>([archived](https://web.archive.org/web/20151117011817/https://www.ptb.de/)) | The clock's signed time (NTS), by default<br>from `nts.netnod.se`, `ptbtime1.ptb.de`<br>and `ptbtime2.ptb.de`; `clock` can change them | [`nts.c`](../../src/kernel/nts.c),<br>[`clockui.c`](../../src/kernel/clockui.c) |
| [NTP Pool](https://www.ntppool.org/)<br>([archived](https://web.archive.org/web/20090422034437/https://www.ntppool.org/)) | The clock's time, unsigned, from `pool.ntp.org`:<br>only when `clock` is set to "signed, then any"<br>and no signed server answers | [`nts.c`](../../src/kernel/nts.c) |

## Ideas from other projects

No code was taken from these.

- **[Chawan](https://sr.ht/~bptato/chawan/) ([archived](https://web.archive.org/web/20261203043559/https://sr.ht/~bptato/chawan/)), a text-mode browser by bptato**: browzer lays out CSS tables as Chawan does, fitted to a grid of letters with every size rounded to whole cells.
- **The x86 call filter, an old packers' trick**: before packing, the floppy's programs store each call's and jump's target as a place instead of a distance, so calls to one function look alike and pack smaller ([`mkimage.py`](../../tools/build/mkimage.py)); [`inflate.c`](../../src/kernel/inflate.c) turns them back. Packers have done this since the 1990s, and 7-Zip and xz call it BCJ. Whose idea it was first is not known.

## Inspiration for the wizard

The wizard's lines were written by Claude in the spirit of these, chosen
by me for taste and vibe. Nothing was copied from them, and none of their
text is in his training, except the two public-domain books.

| Inspiration | What it gave the wizard |
|---|---|
| [The Jargon File 4.2.2](https://www.gutenberg.org/ebooks/3008)<br>([archived](https://web.archive.org/web/20261211045519/https://www.gutenberg.org/ebooks/3008))<br>(public domain, Project Gutenberg) | Read in training:<br>hacker words and their manner |
| [The complete works of Shakespeare](https://www.gutenberg.org/ebooks/100)<br>([archived](https://web.archive.org/web/20261218195242/https://www.gutenberg.org/ebooks/100))<br>(public domain, Project Gutenberg) | Read in training: the old-book<br>gibberish he sometimes speaks |
| [Adventure Time](https://www.imdb.com/title/tt1305826/)<br>([archived](https://web.archive.org/web/20261214005026/https://www.imdb.com/title/tt1305826/)) | The bright land of sweets and quests |
| Kramer, from [Seinfeld](https://www.imdb.com/title/tt0098904/)<br>([archived](https://web.archive.org/web/20261213235341/https://www.imdb.com/title/tt0098904/)) | The neighbour with a scheme |
| Cereal Killer, and Razor and Blade,<br>from the film [Hackers (1995)](https://www.imdb.com/title/tt0113243/)<br>([archived](https://web.archive.org/web/20261216161646/https://www.imdb.com/title/tt0113243/)) | Nineties hacker talk: handles, traces,<br>the mainframe, everything "elite" |
| [Tom Bombadil](https://en.wikipedia.org/wiki/Tom_Bombadil), from The Lord of the Rings<br>([archived](https://web.archive.org/web/20261123133111/https://en.wikipedia.org/wiki/Tom_Bombadil)) | The singing fellow of the woods |
| [Dungeons & Dragons](https://www.dungeonsanddragons.com/)<br>([archived](https://web.archive.org/web/20261212132138/https://www.dungeonsanddragons.com/)) | A game master telling your turn:<br>dice rolls, skill checks, spells that fizzle |
