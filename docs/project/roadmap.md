# Roadmap

Ideas waiting their turn. None is started until Max picks it, and each
gets a short plan with a rough cost first. What is done is in the
CHANGELOG.

## Planned

### Music and radio

- **Bigger files in the player:** From the floppy or hard disk it holds 512 KB (songs on a CD about 1 MB, in what it borrows); longer ones need reading in pieces as the CD does.
- **Cheaper Opus:** a 24 kHz path without the doubling filter (about a tenth of the player's time in QEMU).
- **Radio in the background:** Live streams stop when browzer closes. The network talks one conversation at a time, driven by the app in front; a stream that outlives browzer needs the kernel to keep a second conversation going from the timer (TCP and TLS reworked; about 3 pieces of work).
- **Opus speech:** a station of nothing but speech-coded Opus (Opus's SILK mode) is refused; music in Opus plays.
- **More streamed stations:** HLS sealed with SAMPLE-AES, or cut from one long file (byte ranges), is refused.

### browzer

- **Say what is happening:** browzer's status line says what it is doing, as the wire does (looking up, connecting, the secure handshake, loading, and how far a page's scripts have got); every app the same, so nobody wonders whether it froze.
- **A second try when a certificate authority doesn't answer:** browzer asks once whether a certificate still stands. With no answer it refuses the page, and for five minutes every reload fails without asking again, which the page doesn't say. It should ask again at once, and tell when nobody answers.
- **Scrolling a page while it loads:** today nothing can be scrolled until the new page is laid out. The page should be drawn as it arrives and scroll at once, and the picked link stay picked while content above or below it comes in.
- **File uploads in forms:** browzer can't send a file from a disk with a form yet.
- **Fractions on pages (minor):** ¼, ½ and ¾ show as `?` in browzer (Wikipedia's "5¼-inch" reads "5?-inch").

### owl

- **Colour in PDFs:** owl shows every colour in a PDF as a grey.
- **More PDF pictures:** pictures in JPEG 2000, JBIG2 or fax form show as grey boxes in owl. Many scanned books use them, the Internet Archive's among them.
- **Locked PDFs:** owl doesn't open a PDF locked with a password.
- **Big EPUB chapters:** owl skips a chapter over 2.5 MB unpacked.

### Keyboards

- **A Yiddish layout people know:** the pointed letters on AltGr are FLOPOS's own arrangement, found in no standard. Look at what Yiddish typists use (the Remington typewriter layout, the phonetic layouts such as Yiddish Klal, where A is אַ and O is אָ) and follow one.
- **Signs on the keyboard (minor):** ² º ª ¬ ½ ¤ № ₪ type nothing, as the font lacks them.

### The laptop and the system

- **Power, by FLOPOS itself:** the BIOS's power management (APM): switching off, the battery level, and the processor resting when there is nothing to do, measured on the laptop so music and the screen never stutter (about 1-2 KB of floppy). A probe that reads the BIOS's version is already written. Later, a driver of its own for the laptop's power controller.
- **The laptop's drawing engine:** FLOPOS can let the Chips 65550's own engine copy rows on the screen, but it is switched off, as it made every other row flicker.
- **Summer time outside Europe:** the clock switches by itself on Europe's dates only; North America's and Australia's are moved by hand in `clock`.
- **A watchdog for freezes:** a crash shows the "FLOPOS HAS LOST THE THREAD" screen with numbers to report, but a freeze only stands the picture still. A watchdog notices when FLOPOS has stopped moving for some seconds and shows that screen, saying where it got stuck. Both should name the function it stopped in, not only numbers. The wait must be long enough for a slow floppy or a secure handshake. A freeze with interrupts off needs the laptop's own watchdog, if it has one.
- **Unused ports (minor):** the printer port, infrared and the second serial port have no driver.

### Docs

- **An interactive memory map:** what lies where in FLOPOS's memory, in place of the list that stood in architecture.md and went stale.

## Security Audit

Once FLOPOS is stable to use, it gets another full automated audit, based on the established CWE and
MITRE ATT&CK frameworks.
