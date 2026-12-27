# maelcum: backup to an audio cassette

> **Warning: maelcum is still under heavy development.**
> **It is not for important data.** maelcum may work. It also may not.
> Tapes stretch, wear, drop out and lose their treble, and a backup that
> reads today may not next year. Keep the files that matter somewhere
> else too. FLOPOS comes with no guarantee of any kind (see the licence).

`maelcum` keeps a copy of your files on an ordinary audio cassette, as
sound, the way 1980s home computers did.

The software is named after the pilot in William Gibson's *Neuromancer*.

- It needs a cassette recorder with EAR and MIC sockets.
- Type I, II and IV tapes all work.
- Type IV (metal) tapes are hard to erase.
  A recorder without a metal setting can leave the old recording faintly underneath.
  For a backup on Type IV, use a new tape or one wiped with a bulk eraser.
  This is general tape knowledge, not something tested with maelcum.

![maelcum's screen, in the emulator](../images/maelcum.png)

## What it keeps

- Your whole inventory[^1], from the floppy (FDD) or the CF card (HDD).
- It opens on the disk FLOPOS started from. **M** changes to the other one.
- Three system records: the bookmarks, the journal and the settings.

#### How much fits

| What | How much |
|---|---|
| One file | 1 MB at most. Bigger files are left out, and it says how many. |
| One backup | About 1 MB in all, and 200 files. |
| One side of a 90-minute tape | About 290 KB at normal speed, 590 KB at fast. |

The tape is the real limit, not maelcum.
A backup cannot continue on the other side.

#### The two warnings

Shown in red when you are ready to write.

| It says | What it means |
|---|---|
| **TOO LONG** | The backup needs more than 45 minutes of tape, one side of a C90.<br>Tick fewer files, turn Compress on, or use fast speed. |
| **LEFT OUT** | You ticked more than one backup holds, which is 1 MB.<br>Each file that did not fit says **LEFT OUT** in the list. Write those as a second backup. |

## Features

### Speed

| Speed | Bytes a second | 16 KB takes |
|---|---|---|
| **normal** | About 110 | 2½ minutes |
| **fast** | About 220 | 1¼ minutes |

- **fast** sends the data twice as quickly, so a file takes half the time and half the tape.
- **fast** wants a good recorder.
- **Compress** roughly halves the time for text.
- Reading hears by itself which speed a tape was written at.

### Pick & Mix

Back up everything, or only the files you tick.

### Verify

Reads the tape back straight after writing, and tells you if it matches.
The laptop can't hear the tape while it records, so this is the only way
to be sure.

#### How it checks

1. Every block of 256 bytes on the tape carries a checksum (CRC-16). A block that fails it is thrown away.
2. Every file carries a checksum of the whole file (CRC-16 too).
3. Each file that came whole is then compared with the file on the disk, byte by byte.

### Encryption

With Encrypt on, writing asks for a passphrase twice.
Each file's name and contents are sealed.
Reading needs Encrypt on and the same passphrase.
A wrong passphrase, or changed data, restores nothing.

| Cipher | What to know |
|---|---|
| **ChaCha20-Poly1305** | Quick on this laptop. The one to use. |
| **AES-256-GCM** | As strong, several times slower here. |
| **AES-128-GCM** | Sound today, not against a future quantum computer. |

**The passphrase is the weak point.**

- Use four or more random words.
- It is kept nowhere. Forget it and the tape is lost.
- It becomes the key by PBKDF2 with 10,000 rounds, which a fast computer can guess against.

### The tape sleeve

**G** saves `SLEEVE.PDF` for the last tape written or read.
It is one A4 page: the outside (front, spine and flap, with date and
verdict) and, upside down below it, the inside (the files).
An encrypted save's sleeve lists only how many files.

Click a picture to enlarge it.

| The whole page | The outside | The inside | An encrypted save |
|---|---|---|---|
| [![The whole A4 page](../images/maelcum-sleeve-page-small.png)](../images/maelcum-sleeve-page.png) | [![The outside: front, spine and flap](../images/maelcum-sleeve-outside-small.png)](../images/maelcum-sleeve-outside.png) | [![The inside: the files](../images/maelcum-sleeve-inside-small.png)](../images/maelcum-sleeve-inside.png) | [![The inside of an encrypted save's sleeve](../images/maelcum-sleeve-sealed-small.png)](../images/maelcum-sleeve-sealed.png) |

#### How to make it

1. Print at 100% ("actual size").
2. Cut round both parts as one piece.
3. Fold the lower part back along the dashed line.
4. Fold along the other lines.

## Settings

The keys, grouped as on the screen.

### Write Options

| Key | What it does |
|---|---|
| **J** | The job: **Standard Backup** (everything) or **Pick & Mix** (what you tick). |
| **C** | Compress (LZSS), on or off. |
| **F** | Speed: normal or fast. |
| **V** | Verify after writing, on or off. |
| **E** | Encrypt, on or off. |
| **K** | The cipher. |

### Read Options

| Key | What it does |
|---|---|
| **Tab** | Listen on line-in or the microphone. |
| **D** | Where restored files go. See below. |

#### Where restored files go

| Restore into | What happens |
|---|---|
| A folder named by the date | Creates a folder named after today's date, like `14112026`, and puts the files in it. This is the default. |
| Where each file came from | Puts each file back in the folder it was saved from. |
| The top of the inventory | Puts all files side by side at the first level of the inventory, outside every folder. That is what you see when `inventory` opens. |
| One of your folders | Puts all files side by side in the folder you pick from the list. |
| A folder you name | Creates a folder with that name at the top of the inventory, and puts all files in it side by side. |

> **Warning: files can be replaced.**
> Before a restore would replace files on the disk, maelcum says how many and waits: **Y** replaces them, any other key leaves them.
> With "where each file came from", that is your own original.

### Run 'Tingz

| Key | What it does |
|---|---|
| **W** | Write files to a tape. |
| **R** | Read a tape and restore from it. |
| **G** | Make a tape sleeve. |
| **S** | Stop a write or a read. |

### Files

Shown when no list is open.

| Key | What it does |
|---|---|
| **M** | Changes the disk: the floppy (FDD) or the CF card (HDD). The one in use is shown in green. |

Files are written from, and restored to, the disk in use.
The three system records are always FLOPOS's own, on the disk it started from.

### On the FDD: / or On the HDD: /

The list of your files, after **W**.

| Key | What it does |
|---|---|
| **Up**, **Down** | Move. |
| **Space** | Tick or untick. |
| **Enter** | Into a folder. |
| **Backspace** | Back out of it. |
| **Esc** | Empties the list. Again leaves maelcum. |

### On the cassette

The list of what a tape held, after **R**.

| Key | What it does |
|---|---|
| **Up**, **Down** | Move. |
| **Space** | Tick or untick. |
| **Enter** | Restores the ticked files. |
| **Esc** | Done, without restoring. |

## Usage examples

You might want to take a small test drive before a larger job: one small file, with Verify on.

### Writing

![Ready to write: your files, ticked](../images/maelcum-write.png)

#### How to write data:

1. Press **M** if your files are on the other disk.
2. Press **W**. Your files are listed, ticked by the job.
3. Tick or untick what you want.
4. Press **W** again. It says how much tape that needs, and warns in red if that is too much.
5. Run a cable from the laptop's headphone socket (front) to the recorder's MIC.
6. Start recording.
7. Press **Enter**. Eight seconds of tone come first, to get past the tape's leader.
8. A tune plays when it is done. Stop the recorder.

With Verify on, one more step: rewind and press PLAY.
The "successful" tune plays when the check passes.

### Reading

![A tape read back whole, with its verdict](../images/maelcum-read.png)

#### How to read data:

1. Run a cable from the recorder's EAR to the laptop's line-in (left side).
2. Press **R**.
3. Rewind the tape and press PLAY.
4. Watch the two bars and the line under them. See the tables below.
5. Files are listed as they are heard.
6. Wait for the tune.
7. Press STOP on the recorder.

#### The two bars

| Bar | What it shows |
|---|---|
| **progress** (red) | How much of the backup has been read so far. The percentage is at its right end. |
| **loudness** (green) | How strong the sound from the recorder is right now. Set the volume by this one. |

#### The line under the green bar

While you play the cassette, maelcum listens on the cable and says what it hears.

| It says | What it means | What to do |
|---|---|---|
| **silence** | Nothing is coming in. | Check the cable, press PLAY, turn the recorder up. |
| **sound, not a tape's** | It hears something, but not a backup: music, hiss or a voice. | Wind the tape to where the backup starts. |
| **a tape's tones** | It hears the beeping of a backup. All is well. | Nothing. Let it play. |

#### When does it stop?

maelcum stops listening by itself, in one of two ways:

- Every file has come whole.
- Or ten seconds of silence have passed.

The recorder does not stop by itself. You must press STOP on it yourself.

#### What the tune means

- **A happy tune:** everything came whole.
- **A sadder tune:** some files are missing pieces. It says how many came whole.

#### What the list shows

Nothing has been put on your disk yet. Each file is marked:

| Mark | What it means |
|---|---|
| **new** | You don't have this file. |
| **different** | You have it, but the tape's copy is not the same. |
| **same** | You already have exactly this. |

#### How to restore:

1. Tick the files you want.
2. Press **Enter** to put them on the disk. **Esc** leaves without.

They go to the disk that was in use when you pressed **R**. To restore to the other one, press **M** before **R**.

- By default they go into a new folder named after the day, like `14112026`.
- With no clock, the folder is `TAPE01`.
- If **D** is set to "where each file came from", only **new** files start ticked. Ticking a **different** one replaces your copy.

#### If pieces are missing

Rewind and read the tape again.
Only the gaps are filled.

## From the prompt

| Command | What it does |
|---|---|
| `maelcum` | Opens maelcum. |
| `maelcum save` | Opens it ready to write everything: start recording and press Enter. |
| `maelcum save LETTER.MD` | Ready to write only files called `LETTER.MD`, in any folder. |
| `maelcum save NOTES/LETTER.MD` | Only that one file. |
| `maelcum load` | Opens it listening: rewind and press PLAY. |

## Volume

These are starting points. They have not been measured on a real recorder.

- **Writing:** the laptop's volume at about half.
- **Reading:** the recorder's volume at a third.
  Turn it up until the green bar is half to three-quarters full.
  The line under the bar should then say "a tape's tones": maelcum's way of saying "I can hear your backup".
- Too loud is worse than too quiet.
- If the recorder has a TONE knob, turn it all the way to treble.

![While reading: red is progress, green is loudness, and under it what maelcum hears](../images/maelcum-level.png)

#### More than one backup on a tape

A cassette can hold several backups, one after another.
To read one, wind the tape to just before it, then press **R** and PLAY.

# Underneath the hood: How the files become sound

The code is in `src/apps/lib/tape/` and `src/apps/maelcum/`.

## On the tape

| Part | How it is made |
|---|---|
| **A bit** | Is a tone: one cycle of 1200 Hz for a 0, two cycles of 2400 Hz for a 1. Fast speed is an octave up. |
| **A byte** | Is a 0 followed by its eight bits and a 1 at the end. |
| **A file** | Is its name and size (twice), its bytes in blocks of 256, and an end mark (twice). |
| **Checks** | Every block has its own (CRC-16). The file has one of the whole. |
| **Compress** | LZSS: a 4096-byte window, copies of 3 to 18 bytes. A file is unpacked only when every block is in. |
| **Filling** | One byte repeated at a file's end is sent as a count. |

#### Why fast speed sounds higher

Think of a 33⅓ RPM record played at 45 RPM.
The same grooves pass the needle sooner, so the song is over earlier and sounds higher.
Fast speed does that to the tones, at exactly double: every wave takes half the time.
The higher pitch is a side effect. The saved time is the point.

#### Where the compression comes from

LZSS is Storer and Szymanski's (1982).
The layout of the packed bytes follows Haruhiko Okumura's LZSS.C (1989), with thanks.
The code in FLOPOS was written fresh from that description.

Tapes written by earlier FLOPOS versions still read.

## How it listens

- **Only timing is trusted.** Loudness, drift, an upside-down wave and a few percent off speed don't matter. Only the time between crossings is read, to a sixteenth of a sample.
- **Whole waves,** upward crossing to upward crossing, because a recorder plays the wave back lopsided.
- **Several listeners at once:** both speeds, each on upward and downward crossings, and for fast speed a treble-lifted copy for dull recorders.
- **A block lost by one listener** counts as lost only when every listener inside it has given up.
- **Missing beats wrong:** a block that fails its check is dropped. A second playing fills the gaps.

Normal speed has been read from a real recorder.
Fast speed has only been read from a simulated tape.

A test build of FLOPOS keeps what it plays and plays it back when asked
to listen, so maelcum can be tried without a recorder (see Testing[^2]).

[^1]: [inventory](inventory.md)
[^2]: [Testing](../development/testing.md)
