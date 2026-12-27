# Making apps

An **app** is a file on the floppy, `NAME.APP`, loaded and run when you type its name.\
Apps keep the system small, and can be added or replaced without touching it.

## Contents

| Section | Parts |
|---|---|
| [How an app runs](#how-an-app-runs) | [The apps](#the-apps) |
| [Usage examples](#usage-examples) | [Make a new app](#make-a-new-app) |
| [What an app can ask for](#what-an-app-can-ask-for) | [Screen, keys and time](#screen-keys-and-time) · [Files and disks](#files-and-disks) · [Network and sealing](#network-and-sealing)<br>[Sound and music](#sound-and-music) · [Memory and the rest](#memory-and-the-rest) |
| [The wall](#the-wall) | |
| [Libraries](#libraries) | [The libraries](#the-libraries) · [An app's settings in the Makefile](#an-apps-settings-in-the-makefile) |
| [Characters](#characters) | |
| [Keeping files](#keeping-files) | |

## How an app runs

Typing an app's name runs it. Anything after the name is passed on: `scribe letter`.\
`apps` lists the apps on the floppy.

An app gets 12 MB of memory of its own, so the machine needs 24 MB.\
With less, FLOPOS answers "Apps need 24MB of memory; this machine has less."

Apps are built like the system: 32-bit code for a 386 and up, tuned for the Pentium, with no C library.\
`src/apps/sdk/crt.c` gives `memset`, `memcpy` and `memmove`. The `Api` table gives everything else.\
When `app_main` returns, you are back at `here>`.

### The apps

Each folder under `src/apps/` is one app, apart from `sdk/` and `lib/`.

| App | What it is |
|---|---|
| [browzer](../user-guide/browzer.md) | The web browser. |
| [decreasemehere](../user-guide/decreasemehere.md) | Puts FLOPOS on a hard disk. |
| [inventory](../user-guide/inventory.md) | The file manager. |
| [maelcum](../user-guide/maelcum.md) | Backs files up to cassette. |
| [owl](../user-guide/owl.md) | Reads books. |
| [scribe](../user-guide/scribe.md) | The word processor. |
| stereo | Plays a tone in the left ear, then the right. |

## Usage examples

### Make a new app

1. Make a folder for it with one source file, `src/apps/hello/hello.c`:

   ```c
   #include "app.h"

   int app_main(const Api *api, int argc, char **argv)
   {
       api->print("Hello from the floppy.");
       api->newline();
       return 0;
   }
   ```

2. Give it an entry in `data/help.txt`, for `hello help`:

   ```
   [hello]
   hello         says hello
   ```

3. Build the image. The app becomes `HELLO.APP` on it.

   ```sh
   make
   ```

4. Type `hello` at FLOPOS's prompt.

A name longer than eight letters also needs a line in `s_long` in `src/kernel/apps.c`,
as `inventory` and `decreasemehere` have.

## What an app can ask for

Everything is in the `Api` table in [app.h](../../src/apps/sdk/app.h), which documents each call.\
The tables below say what there is, and the version each call came in.

New calls are only added at the end, and `APP_API_VERSION` goes up. It is 31 now.\
So an older app keeps working. An app built for a newer FLOPOS is refused with a line that says so.

### Screen, keys and time

| Calls | Since | What they do |
|---|---|---|
| `win_open`, `win_close`<br>`win_width`, `win_height`<br>`screen_cols`, `screen_rows` | 1 | Open a window over the terminal, in character cells,<br>and say how big it and the screen are. |
| `win_put`, `win_text`<br>`win_band`, `win_frame` | 1 | Put characters, text, a band of colour and a frame into the window,<br>with colours and bold, italic and underline.<br>An app that draws its own title draws its name in `A_NEON` colours,<br>which follow its frame. |
| `print`, `newline`, `colour`<br>`putc`, `plain` | 1, 2 | Write to the scrolling terminal, for apps that only print. |
| `win_ember` | 7 | Changes the frames' colours: maelcum's (1), ice (2),<br>or a terminal's greens (3), which also gives `A_RAMP`,<br>32 colours from green through yellow to red. |
| `win_picture` | 28 | Puts an 8-bit picture into the window over the text, clipped to it,<br>and says the window's size in pixels.<br>A negative height makes colour 0 see-through. |
| `palette` | 28 | Sets the colours from `A_PAL_APP` on, `A_PAL_APP_N` of them.<br>They are the moving background's, given back when the app leaves. |
| `letters` | 29 | Hands the system letters its font lacks, drawn as `A_CH_LETTER` + n<br>until the app leaves. `tools/build/mkfont.py` makes them. |
| `glyph` | 9 | Gives a letter's shape, for an app that makes a picture. |
| `key`, `pump`, `ms` | 1 | Read a key, keep music and screen going while waiting,<br>and count milliseconds. |
| `keys_text` | 17 | Says the app takes text now, so a keyboard with a second alphabet<br>types its own letters. Otherwise a letter key gives its Latin letter. |
| `clip_put`, `clip_get` | 13 | Write and read the one clipboard, which every app shares. |
| `clock` | 9 | Gives the date and time. |
| `format`, `os_version` | 1, 2 | Format text into a buffer, and say FLOPOS's version. |

### Files and disks

| Calls | Since | What they do |
|---|---|---|
| `inv_list`, `inv_stat`<br>`inv_read`, `inv_write`<br>`inv_mkdir`, `inv_remove`<br>`inv_move`, `inv_why` | 6 | Work in the user's inventory: list, read, make, write, move and remove.<br>A path that starts with `CD:` reads the CD.<br>`inv_why` is a sentence to show when a call failed. |
| `inv_room`, `inv_size` | 6, 12 | Say how full the floppy is.<br>When FLOPOS runs from a hard disk, they are that disk's. |
| `inv_copy` | 24 | Copies a file or folder from the inventory or a CD into the inventory. |
| `inv_read_at`, `inv_pipe` | 27 | Read part of a file, from a multiple of 2048 bytes.<br>Write a file 32 KB at a time, from a routine of the app's. |
| `inv_drive` | 27 | Points the inventory calls at the floppy or the hard disk.<br>Only inventory, owl, browzer and maelcum may pick the other drive. |
| `disk_hard`, `cd_size` | 23 | Say whether FLOPOS runs from a hard disk, and what a CD holds. |
| `disk_space` | 24 | Says how much room the floppy or the hard disk has,<br>in bytes or in 512-byte sectors, and a cluster's size. |
| `hd_probe` | 16 | Lists the hard disks. |
| `hd_sectors`, `hd_floppy` | 26 | Read and write whole sectors of a hard disk, and read the floppy.<br>They are decreasemehere's alone: it installs by itself. |
| `hd_install`, `hd_why`<br>`hd_flopos`, `hd_upgrade`<br>`hd_now` | 16, 24 | Retired in version 26. They answer 0 or "". |
| `file_find`, `file_read`<br>`file_write`, `file_each` | 1 | Find and read the system's own files.<br>`file_write` writes in place, and only to the five files FLOPOS remembers in:<br>`BOOKMARK.TXT`, `SITES.TXT`, `JOURNAL.TXT`, `STATE.BIN` and `OWL.TXT`. |
| `tabs_write`, `tabs_read` | 18 | Keep up to 3 MB outside the app, as browzer does with its tabs.<br>The store is empty each time an app starts. |
| `inflate` | 28 | Unpacks raw deflate with the system's own unpacker. |

### Network and sealing

| Calls | Since | What they do |
|---|---|---|
| `net_online` | 2 | Brings the network card up and finds an address. |
| `conn_open`, `conn_read`<br>`conn_write`, `conn_close` | 2 | Hold one connection at a time.<br>`conn_open` does TLS and the certificate check too. |
| `conn_why` | 2 | Is a sentence to show when a connection failed. |
| `conn_info`, `conn_check` | 2 | Say what a connection turned out to be:<br>its TLS version, keys and certificate.<br>`conn_check(0)` lets the next secure connection through unchecked,<br>for "go there anyway". |
| `conn_standing` | 31 | Says how the open connection's certificate was found to still stand. |
| `crypt_key`, `crypt_seal`<br>`crypt_open`, `random` | 8 | Make a key from a passphrase, seal and open with it,<br>and give bytes nobody can guess. |
| `crypt_cbc` | 12 | Undoes AES-128-CBC, for sealed radio. |

Esc stops whichever connection call is under way.\
The call fails, the connection is closed, `conn_why` says `Stopped.`, and the Esc is still there for `key`.\
`conn_read` for no bytes only asks whether an Esc waits.

### Sound and music

| Calls | Since | What they do |
|---|---|---|
| `audio_open`, `audio_write`<br>`audio_space`, `audio_queued`<br>`audio_close` | 3 | Play 8-bit samples through the sound card.<br>An app that opens the card stops the music player. |
| `audio_feeder` | 4 | Names a refill routine, which the timer calls whenever there is room. |
| `audio_listen`, `audio_heard` | 5 | Record from line-in or the microphone. |
| `audio_stereo` | 19 | Makes `audio_write` take left and right bytes by turns. |
| `hush` | 11 | Stops the background music while the app runs.<br>`hush(3)` stops the key sounds too. |
| `cd_track`, `cd_music`<br>`cd_play` | 20 | Find a track on a music CD, read it (16-bit stereo at 44,100),<br>or have the drive play it by itself. |
| `player_cd`, `player_key`<br>`player_now` | 21 | Drive the music player, which plays on whatever app is open:<br>play a CD track and those after it, pause, stop, skip or jump,<br>and ask how it is going. |
| `player_file`, `player_bytes` | 22 | Play a sound or song file, and a CD folder's others after it,<br>or one held in memory, up to `PLAYER_BYTES_MAX`. |

### Memory and the rest

| Calls | Since | What they do |
|---|---|---|
| `more` | 30 | Lends up to 7 MB (`APP_MORE_MAX`) beyond the app's own, at `APP_MORE_BASE`.<br>It is the script room's memory, lent while no page runs scripts<br>and no big song plays from it.<br>It answers 0 on a machine with under 31 MB, and 1 while the memory is in use.<br>It is wiped when lent and when given back: `more(0)`, or leaving. |
| `then` | 6 | Names an app to run when this one has left. |
| `wire` | 2 | Writes a line to the serial wire. |
| `room_open`, `room_task`<br>`room_why` | 10 | Run a page's scripts in the script room, for browzer. |

## The wall

An app runs in ring 3, and paging keeps it to its own 12 MB at `APP_BASE` and whatever `more` lent it.\
For everything else it asks the kernel through the `Api` table, and the kernel checks every pointer it gets.

If an app reaches outside its memory, uses a privileged instruction or divides by zero, it is closed,\
and a line on the screen and in the journal says why.\
The wall is built on the Pentium's 4 MB memory pages, so on an older processor apps run without it.

Before an app starts, the kernel also checks the header of its file, `AppHeader` in `app.h`.

## Libraries

Shared code lives in `src/apps/lib/<name>/`, with what is generated in its `gen/`.\
A library is built into each app that lists it in the Makefile:

```make
APPLIBS_scribe := textfile
```

### The libraries

| Library | Used by | What it does |
|---|---|---|
| `audio` | browzer<br>the music player | Turns tracker songs (mod, xm, s3m, it) and recordings<br>(mp3, AAC, Ogg Vorbis, Opus, FLAC, wav) into samples.<br>Needs `bits` and `dsp`. |
| `bits` | browzer<br>the music player | Reads bits and table-driven prefix codes. |
| `dsp` | browzer<br>the music player | Does fast rounding, the DCT and the inverse MDCT. |
| `drives` | browzer, inventory<br>owl | Says what the user is told about the drives: their names (FDD, HDD, CD),<br>the line a copy or a save shows as it goes,<br>and the colour a failed file operation is said in. |
| `names` | browzer, inventory | Makes names a FAT disk can keep from what a CD or a web server<br>calls a file. Letters a disk can't keep become `_`. |
| `html` | browzer, owl | Reads HTML a byte at a time into tags, attributes and characters,<br>with entities decoded. |
| `jpeg` | browzer, owl | Turns JPEG pictures into rows of pixels,<br>at full size or straight to 1/2, 1/4 or 1/8 of it. |
| `png` | browzer, owl | Turns PNG pictures into rows of pixels, every colour type and depth.<br>The system's `inflate` unpacks them. |
| `gif` | browzer | Turns a GIF's first frame into rows of pixels. |
| `webp` | browzer | Turns WebP pictures into rows of pixels: lossy, lossless, see-through,<br>a moving one's first frame. |
| `raster` | owl, browzer | Fills shapes, strokes and font glyphs (TrueType, CFF, Type 1)<br>with smooth edges into an 8-bit gray page.<br>browzer takes only its filler and lines, for SVG pictures. |
| `pdf` | owl | Reads PDF files: pages as paragraphs of text, and their drawing operators. |
| `pdfdraw` | owl | Draws a PDF page in grays at any zoom, stoppable halfway.<br>Needs `pdf`, `raster` and `jpeg`. |
| `textfile` | owl, scribe | Reads a text file's characters and writes them back byte for byte:<br>UTF-8, Windows' or DOS's (code page 437), guessed.<br>It also gives DOS's box art as the system draws it. |
| `tape` | maelcum | Turns files into cassette sound and back. |

### An app's settings in the Makefile

| Setting | What it does |
|---|---|
| `APPLIBS_<app>` | Lists the libraries built into the app. |
| `APPFLAGS_<app>` | Adds compiler flags for the app.<br>An app that uses floating point needs `-m80387 -mhard-float` here,<br>and an `fninit` at its start. |
| `APPSMALL_<app>` | Builds these of its libraries small (`-Os`). |
| `APPPICK_<app>_<library>` | Takes only these files of a library. |

## Characters

Characters are ints, not bytes: FLOPOS's own codes below 0x100, Unicode above.\
Keep them in `u16` or wider.

In a string, a wide one is four bytes starting with `A_CH_WIDE_ESC`.\
Read with `a_ch_next()`, write with `a_ch_put()`, convert with `a_unicode()` and `a_from_unicode()`.

Put Hebrew into a window in reading order. The system turns it.

## Keeping files

What the user makes goes in the inventory (`inv_*`), and is carried across upgrades by itself.

An app's own record, like browzer's bookmarks, is a file of a fixed size written in place.\
A new one needs these four:

1. [mkimage.py](../../tools/build/mkimage.py) makes the file at full size.
2. `may_write` in [apps.c](../../src/kernel/apps.c) names it, or `file_write` refuses it.
3. The app writes it with `file_write`.
4. [keepfiles.sh](../../tools/floppy/keepfiles.sh) names it, so it is carried to a new release.
