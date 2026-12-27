# browzer

FLOPOS's web browser, `BROWZER.APP` on the floppy.

## Contents

| Section | Parts |
|---|---|
| [Controls](#controls) | [While browsing](#while-browsing) · [While editing forms](#while-editing-forms) |
| [Usage examples](#usage-examples) | [Commands](#commands) · [Search the web](#search-the-web) · [Save a file](#save-a-file) · [Listen to online radio](#listen-to-online-radio) |
| [Features](#features) | [Music and radio](#music-and-radio) · [Pages](#pages) · [Pictures](#pictures) · [Bookmarks](#bookmarks) · [Scripts](#scripts) · [SSL/TLS Certificates](#ssltls-certificates) · [Limitations](#limitations) |

![browzer on a Wikipedia page, in the emulator](../images/browzer-wikipedia.png)

## Controls

### While browsing

| Key | What it does |
|---|---|
| Up / Down | Scrolls a line. |
| PgUp / PgDn / Space | Scrolls a screen. |
| Tab / Shift-Tab | Picks the next / previous link. |
| Enter | Follows the link. |
| Backspace or Left | Goes back. |
| g | Goes somewhere. The address edits as in scribe. |
| / | Finds text on the page. **n** goes to the next, **N** the previous, **Esc** clears it. |
| r | Reloads the page. |
| h | Goes home, to your bookmarks. |
| b | Bookmarks this page. |
| m | Changes the bookmarks: **p** puts one first, **d** twice deletes, **m** goes back. |
| j | Runs this site's scripts, or stops them. |
| s | Stops the music. |
| Ctrl-S | Saves the picked link, or else the page, into the inventory. |
| c | Shows the certificate of the secure page or stream, and how FLOPOS knows it still stands. Any key closes it. |
| Shift-T | Shows the tabs, up to six. Left- and Right Arrow keys pick, **Enter** opens, **n** makes a new one, **x** closes, **Esc** goes back. |
| Esc | Stops everything the page does. Pressed again, asks to leave (**y**). |

### While editing forms

![A form with a name and a letter typed in](../images/browzer-form.png)

| Key | What it does |
|---|---|
| Tab | Moves onto a box. Start typing: no other key is needed first. |
| Enter | Sends the form. In a box of several lines it makes a new line, and **Ctrl+Enter** sends. |
| Esc | Stops typing, so the letter keys are browzer's again. **Enter** on the box types once more. |
| Space | Ticks a tick box or picks a choice. **Enter** on a list opens it. |
| Ctrl-V | Pastes. |

## Usage examples

### Commands

| Command | What it does |
|---|---|
| `browzer` | Opens browzer on your bookmarks. |
| `browzer example.com` | Goes straight to that page. |
| `browzer fetch example.com` | Shows the page as text in the terminal. |

### Search the web

browzer searches with DuckDuckGo Lite, a plain page with no scripts.

1. Press **g**.
2. Press **Ctrl-A** to pick the whole address, then type a few words instead and press **Enter**.
3. DuckDuckGo Lite shows what it found. **Tab** to a result and press **Enter**.

![A search typed where the address goes](../images/browzer-search.png)

### Save a file

1. **Tab** to the link, or stay on the page to save the page itself.
2. Press **Ctrl-S**. The status line asks where, starting on the drive FLOPOS started from.
3. Press **Down** to pick a folder and **Enter** to open it, or **Tab** for the other drive.
4. Press **p** to save into the folder shown. The status line shows how much of the file has come in.

![The status line asking where to save, then counting a file in](../images/browzer-save.png)

#### Keys while saving

| Key | What it does |
|---|---|
| Enter | Saves into the folder shown, or opens the folder picked with **Down**. |
| Down | Picks a folder inside the one shown. |
| Backspace | Goes up a folder. |
| Tab | Goes to the other drive (FDD or HDD). |
| n | Makes a folder. |
| p or Ctrl-S | Saves into the folder shown. |
| Esc | Gives up. During a save, stops it, and nothing of the file is kept. |

A file keeps the name the site gives it, or else the last part of the
address. A name already in the folder gets (2). Programs (.APP, .BIN,
.SYM, .PIX, .WIZ) are never saved, and nothing is saved outside
INVENTORY.

### Listen to online radio

1. Follow a link to the station. Its player screen shows the station and the song.
2. If the station is HLS and offers several sounds, press **+** for a better one or **-** for a leaner one. Other stations have one sound only.
3. Press **Esc** to stop.

| Kind | What plays |
|---|---|
| Endless streams (Shoutcast, Icecast and the like) | Stations sending mp3, mp2, AAC, AAC+, Ogg Vorbis, Opus, FLAC or wav. |
| Playlists (`.m3u`, `.pls`) | Followed to the station they name. |
| HLS (`.m3u8`) | Stations sent in short pieces of AAC or mp3, live or not, locked or not. |

![Радио Music Bg playing, its name in Cyrillic](../images/browzer-radio-bulgaria.png)

## Features

### Music and radio

Links to sound play through the Sound Blaster.

| Kind | What plays |
|---|---|
| Songs | mp3, mp2, AAC (.m4a too), Ogg Vorbis, Opus, FLAC and wav. |
| Tracker songs | mod, xm, s3m and it. |

| Size | What happens |
|---|---|
| Up to 512 KB | Plays in the music player, and goes on after browzer closes. |
| Up to 2 MB | Plays while you browse. |
| Up to 7 MB | Plays while you browse. A page with scripts waits until **s** stops the music. |

Radio sites often need scripts for their play button. browzer finds the
station's address without them:

- A "Listen live" button plays when you pick it and press **Enter**.
- A station whose address sits only inside the page's code gets a link
  of its own at the top of the page.

An HLS station that offers several sounds starts on the leanest one. A
better one costs the laptop more work and more network. How to pick
one: Listen to online radio[^2].

### Pages

Bold, italic, underline, colour, centring and indents show. Tables are
laid out in columns; frames become links. Pop-ups and cookie walls are
never drawn.

While a page loads, the status line says in cyan what browzer is doing. The
text goes grey when it is done.

Cookies live in memory only, until browzer closes. A page, its pictures
and its scripts come down one connection to the site, hung up after 15
idle seconds.

A box in a form holds 512 KB of text, a page's boxes 640 KB together.

#### Error pages

When a page doesn't come, browzer tells you why twice: first the technical
error, such as an HTTP code or a failed DNS lookup, and then the same thing
in human. A site's own error page is shown as it is, and the status line
explains the code.

![A page that doesn't exist, explained in technical words and in human ones](../images/browzer-error.png)

### Pictures

A page shows up to 24 pictures, 512 KB each. One that can't be shown
says why in its box.\
**Esc** stops them from loading, and none load while browzer plays music.

| Format | What shows |
|---|---|
| JPEG | Plain and progressive pictures. |
| PNG | Interlaced ones too. See-through parts show the page beneath. |
| GIF | A moving one shows its first frame. See-through parts show the page beneath. |
| WebP | Lossy and lossless pictures. See-through parts show the page beneath. |
| SVG | In its own file or written into the page. Shapes and colours, no text. |

### Bookmarks

Your bookmarks are browzer's home page: **h** shows them. A new floppy
comes with a few curated to start from. They were picked because they
offer lightweight online services. They are kept in `BOOKMARK.TXT`[^3] on the
floppy, one on each line, the address and then its name, readable on any PC.

### Scripts

Scripts are off until you press **j** on a site. That choice is kept in
`SITES.TXT` on the floppy, a list of the sites you allowed, one on each line,
and covers the whole site. Scripts can change the page,
react to clicks and forms, use timers and fetch from their own site.
jQuery works. A page's scripts can be 640 KB together, so the biggest
modern sites won't fit.

#### How browzer attempts to run scripts safely

A site's scripts are a stranger's code running on your laptop. Seven
measures keep them from your files, your other sites and your network.
The tests that try to break them: Testing[^4].

| Measure | What it does |
|---|---|
| A wall around the scripts | Scripts run in memory of their own, and browzer's is locked away while they run.<br>They can't change their own code. One that crashes or breaks a rule is thrown out. |
| One narrow way out | Scripts can only pass browzer a note, and the kernel delivers it. They can never reach in.<br>The kernel hands over a copy, never an address, so a note can't point into browzer.<br>browzer checks it against a short list. One off it, or misshapen, stops the scripts. |
| No code made from text | A script can't turn text into code. There is no `eval`, and `new Function` is refused.<br>Timers given text, and click handlers or script tags written by a script, never run. |
| Scripts from other sites | They load only over an encrypted connection, so nobody on the way can swap them.<br>Your cookies for that site are never sent, so a tracker's script can't recognise you. |
| Reading other sites | A script can read another site only if that site allows it (CORS), without your cookies.<br>A public page can never reach into your own network, such as your router. |
| Forms | The key bar shows where a form goes before you send it.<br>An encrypted page's form to an unencrypted address asks first, as others could read it. |
| Time limits | A script gets two seconds while the page loads, fifteen for a big library like jQuery.<br>A click gets half a second. Past that the script is stopped, so the laptop never freezes. |

In the code: the room is `src/room/` and `src/kernel/room.c`, forms
`src/apps/browzer/browzer.c`, the rest `src/apps/browzer/script.c`.

### SSL/TLS Certificates

The padlock before the address is green and shut when the site proved who
it is, and red and open when the connection is encrypted but unproved.

browzer refuses a site that can't prove who it is, and says why:

- The certificate names another site.
- It is out of date.
- Nobody trusted vouches for it.
- A signature fails.
- The site can't sign with its key.
- The laptop's clock is far off.
- The certificate was withdrawn by its authority.
- Its authority gave no answer on whether the certificate still stands.

To go there anyway, press the **a** key. The page is marked "NOT checked,
could be anybody". Type nothing private there.\
A withdrawn certificate gets no such offer.\
The first visit to a site takes a few seconds longer while its authority is asked. Press **Esc** to stop it.\
A silent server is given up on after 15 seconds.

For more info on how FLOPOS implements TLS/SSL and encryption, see Protections[^5].

### Limitations

- No file uploads in forms.
- No treble above about 11 kHz on the radio, or in mp3, mp2, AAC, Ogg Vorbis and Opus files.
- No stations of nothing but speech in Opus.
- No HLS stations sealed with SAMPLE-AES, or cut from one long file.

How secure connections are built: Protections[^1].

[^1]: [Protections: TLS/SSL](../design/protections.md#tlsssl-in-transit)
[^2]: [Listen to online radio](#listen-to-online-radio)
[^3]: [BOOKMARK.TXT as a new floppy gets it](../../tools/build/mkimage.py#L36)
[^4]: [Testing](../development/testing.md)
[^5]: [Protections: encryption](../design/protections.md#implementing-encryption)
