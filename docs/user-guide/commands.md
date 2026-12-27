# Commands

Type a command at `here>` and press **Enter**. Capitals don't matter.

## Contents

| Section | Parts |
|---|---|
| [Controls](#controls) | [While typing a command](#while-typing-a-command) · [From anywhere](#from-anywhere) |
| [Usage examples](#usage-examples) | [Get help](#get-help) · [Change the keyboard](#change-the-keyboard) · [Switch off or reboot](#switch-off-or-reboot) |
| [All commands](#all-commands) | [Being here](#being-here) · [Light, sound and screen](#light-sound-and-screen) · [Remembering](#remembering) · [Programs](#programs)<br>[Network](#network) · [Time](#time) · [Stopping](#stopping) · [Behind the scenes](#behind-the-scenes) |
| [Features](#features) | [Talking to FLOPOS](#talking-to-flopos) · [Keyboards](#keyboards) |

![help, whoami and time typed at here>, in the emulator](../images/commands.png)

## Controls

### While typing a command

| Key | What it does |
|---|---|
| Left / Right | Moves along the line. With Ctrl, a word at a time. |
| Home / End, Ctrl-E | Goes to the start / end of the line. |
| Shift with the arrows, Home or End | Picks text. Typing replaces what is picked. |
| Ctrl-A | Picks the whole line. |
| Ctrl-C / Ctrl-X / Ctrl-V | Copies, cuts, pastes. The shell, browzer and scribe share one clipboard. |
| Backspace / Delete | Removes a character, or what is picked. |
| Ctrl-U / Ctrl-K | Removes the whole line / what is after the cursor. |
| Up / Down | Brings back earlier lines. |
| Tab | Autocompletion, as far as it goes. |
| PgUp / PgDn | Scrolls back. |
| Esc | Drops the line. |
| Ctrl-C, nothing picked | Interrupts. |

### From anywhere

| Key | What it does |
|---|---|
| Ctrl-Alt-Delete | Restarts FLOPOS, from the crash screen too. |
| Ctrl-Shift-F2 | Opens a list of every keyboard, with flags. Arrows pick, Enter chooses, Esc leaves.<br>![The keyboard list, Swedish picked](../images/commands-keyboards.png) |
| Ctrl-Shift-F5 | Snap back to reality. Tell FLOPOS to wake up the monitor in case it doesn't come on automatically. |
| Ctrl-Shift-F10 | See The HUD[^8]. |

## Usage examples

### Get help

1. Type `help` and press **Enter**. It lists the everyday commands.
2. Type `help` after any command or program to hear about it: `ping help`, `browzer help`.

### Change the keyboard

1. Type `keyboard` to list the layouts.
2. Type `keyboard` and a code, such as `keyboard de`. The choice is kept on the floppy.
3. Lost on a strange layout? Press **Ctrl-Shift-F2** and pick yours from the list.

### Switch off or reboot

1. Type `bye` to switch off, or `reboot` to start again. Either way, FLOPOS first writes
   everything to the floppy.
2. If you swapped floppies of FLOPOS mid-session, it asks for the one it started from. Put it back and press
   **Enter**, or press **Esc** to leave without saving.

## All commands

### Being here

| Command | What it does |
|---|---|
| `whoami`, `look`, `here` | Says who and where you are. |
| `sys` | Shows the processor, speed, memory, screen, panel and sound.<br>Also what FLOPOS started from. |
| `version` | Shows which FLOPOS this is. |

### Light, sound and screen

`mood`, `listen`, `sound`, `quiet`, `gibson`, `quirks` and `keyboard` are kept for the next start.

| Command | What it does |
|---|---|
| `mood` | Shows the next background colours, or the one you name:<br>STILL, WARM, DEEP, DUSK, VOID, FIBONACCI, TUNNEL, FRACTAL, ACTIVEMATRIXMAN.<br>Example: `mood dusk` |
| `listen` | Plays the next rhythm, or the one you name:<br>JUNGLE, BREAKS, DRIFT, ACID, TEMPLE, SPIRAL.<br>Example: `listen acid` |
| `sound` / `quiet` | `sound` turns on the background rhythm that `listen` picks.<br>`quiet`, or `shutup`, turns it off. Songs, radio and CDs play on. |
| `gibson on` / `gibson off` | Makes every key sound a thumpy pair of phone tones, like a film's mainframe.<br>Needs the Sound Blaster. |
| `whaaat` | Try it. Again to come back. |
| `quirks` | Stops text misbehaving, or lets it again. |
| `squint` | Changes the text size: easy (the default), roomy, close or fine. |
| `keyboard` | Changes the layout: `keyboard de`. Alone, it lists them. |
| `screen big` / `screen small` | Switches to 800×600 / 320×200. `screen` alone switches to the other. |
| `wide` | Fills the panel, at 320×200 only. |
| `clear` | Clears the screen. |

### Remembering

| Command | What it does |
|---|---|
| `journal` | Shows what FLOPOS wrote down, including every word it didn't know. |
| `remember` | Writes everything to the floppy now. |

The journal is `JOURNAL.TXT`, plain text any computer can read. FLOPOS saves the
journal and settings only to the floppy it started from, never to another one.

### Programs

| Command | What it does |
|---|---|
| `inventory` | Opens your files and folders. See The inventory[^1]. |
| `scribe` | Opens the word processor. `scribe letter` opens `LETTER.MD`. See scribe[^2]. |
| `maelcum` | Backs up to cassette. See maelcum[^3]. |
| `owl` | Opens the book reader, for EPUB, PDF and text files. See owl[^6]. |
| `browzer` | Opens the web browser. See browzer[^4]. |
| `decreasemehere` | Puts FLOPOS on a hard disk. See decreasemehere[^7]. |
| `stereo` | Plays a tone in the left ear, then the right, three times. **Esc** or **Ctrl-C** stops it. |
| `apps` | Lists the programs on the floppy. A program's name runs it. |

### Network

| Command | What it does |
|---|---|
| `network` | Opens the connection menu. |
| `ping example.com` | Checks that a place answers. |
| `browzer fetch example.com` | Shows a page as text in the terminal. |

More in The network[^5].

### Time

| Command | What it does |
|---|---|
| `time` | Shows the time and date, uptime and the clock battery.<br>Also how far off the network found the clock. |
| `clock` | Sets the time zone and where the time comes from.<br>Also how far to trust the network for it. |

More in The time[^9].

### Stopping

| Command | What it does |
|---|---|
| `wizard` | Locks the screen until his riddle is answered. |
| `bye` | Writes everything down and switches off. |
| `reboot` | Starts again. |

### Behind the scenes

These are for finding faults. `help` leaves them out, all but `report`.

| Command | What it does |
|---|---|
| `report` | Sends everything below but `dump` down the serial line. Needs `wire on`. |
| `vesa` | Shows the video card's memory and modes. |
| `card` | Shows the PC Card slots. `card raw` shows the bytes. |
| `net` | Switches the network card on and says what it found. |
| `dsp` | Plays a chime through the Sound Blaster and measures its rate. |
| `ip` | Shows the address, mask, gateway and name server.<br>`ip ADDR MASK GATEWAY` sets them by hand. `ip dhcp` asks the network again.<br>`ip names ADDR [PORT]` picks another name server.<br>`ip drop N` loses every Nth frame for testing. `ip drop 0` stops it. |
| `crypto` | Checks the encryption against known answers and times it. |
| `wire` | Shows the serial line: on or off, the settings the other end needs, and its traffic.<br>The other end needs COM1, 115200 8N1, no flow control and a null-modem cable.<br>`wire on` sends the session down it and lets the other end type. `wire off` sends nothing.<br>A new floppy starts with it off, and the choice is kept. |
| `speed` | Shows where each frame's time goes. |
| `disk` | Reads the first sector back. |
| `pull` | Takes a new build over the serial wire onto the start floppy, then reboots.<br>On the dev PC, `tools/laptop/push.py` sends only what changed.<br>Type `wire on` first.<br>Refused when FLOPOS started from a hard disk, as there is no start floppy to write. |
| `frames` | Draws the frame pieces. |
| `dump address [length]` | Shows the bytes at a place in memory, in hex: 256, or the length given, 4,096 at most. |

## Features

### Talking to FLOPOS

FLOPOS answers ordinary questions and pleasantries: *who are you*, *how are you*,
*hello* / *hej*, *thanks* / *tack*, *what time is it* and more. A word it doesn't know goes into the journal. The wizard will still answer it with his very finite knowledge.

### Keyboards

FLOPOS starts on Swedish, and so does every new release.

| Region | Codes |
|---|---|
| Nordic | `se` Swedish, `fi` Finnish, `no` Norwegian, `dk` Danish |
| English | `us` American, `uk` or `gb` British |
| Western Europe | `de` German, `fr` French, `be` Belgian, `es` Spanish, `it` Italian<br>`nl` Dutch (the American keys) |
| Eastern Europe | `ro` Romanian, `bg` Bulgarian (BDS), `ua` Ukrainian |
| Hebrew letters | `il` or `he` Hebrew, `yi` Yiddish |
| East Asia | `jp` Japanese, `kr` Korean |

#### Typing tips

| Topic | What to know |
|---|---|
| Latin letters | On the Bulgarian, Ukrainian, Hebrew and Yiddish keyboards, Alt+Shift switches to Latin letters and back.<br>Ctrl shortcuts always use the Latin letter. |
| Right to left | Hebrew and Yiddish are drawn right to left, with numbers and brackets the right way.<br>Text is saved in typed order, as ordinary Unicode. |
| Accent keys | They wait for the next letter: ´ then e is é.<br>Accent then space types the accent alone. |
| AltGr | The right Alt. On Swedish, AltGr-2 is `@`, AltGr-plus `\`, AltGr-E `€`. |
| Missing signs | Signs the font lacks (² º ª ¬ ½ ¤ № ₪) type nothing. |
| File names | Inventory names stay plain Latin letters and digits, as FAT12 expects. |

#### Yiddish

Di dozike klaviatur-oysleyg vet zikh bald farbaytn oyf epes veyniker meshuge.

The Hebrew keyboard, plus Yiddish's own letters on AltGr:

| Key | T | H | P | Y | G | J | U | F | A | C | Comma |
|---|---|---|---|---|---|---|---|---|---|---|---|
| AltGr | אַ | ײ | פּ | װ | ױ | יִ | וּ | כּ | שׂ | בֿ | תּ |
| AltGr-Shift | אָ | ײַ | פֿ | | | | | | | | |

#### Japanese

Type romaji on the American keys, and it becomes katakana as you go.

| Type | Gives |
|---|---|
| `ka` | カ |
| `kya` | キャ |
| `kk` | ッ |
| `n` before a consonant, or `n'` | ン |
| `-` | ー |
| `xa` or `la` | the small ァ |

Alt+Shift switches to Latin and back.

#### Korean

- The 2-set layout on the American keys: `r` is ㄱ, `k` is ㅏ, Shift gives ㄲ ㄸ ㅃ ㅆ ㅉ ㅒ ㅖ.
- Letters join into syllables as you type, and Backspace takes back one letter.
- Needs the big screen, else it shows as `?`.
- Alt+Shift switches to Latin and back.

[^1]: [The inventory](inventory.md)
[^2]: [scribe](scribe.md)
[^3]: [maelcum](maelcum.md)
[^4]: [browzer](browzer.md)
[^5]: [The network](network.md)
[^6]: [owl](owl.md)
[^7]: [decreasemehere](decreasemehere.md)
[^8]: [The HUD](hud.md)
[^9]: [The time](time.md)
