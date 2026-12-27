# The inventory: your files

Everything you make lives in the `inventory`: On an imaged floppy it's a
folder called `INVENTORY` consisting of ordinary files and folders. Any
system files sit beside it and are never mixed with yours.

Inventory is thus both the name of the application and the root folder for
your userspace files.

The same principle applies when FLOPOS is installed permanently to a disk/cf
card (hdd).

## Usage

### Opening inventory from the CLI

    here> inventory
    here> inventory NOTES            start in a folder
    here> inventory NOTES/List.md    in its folder, the bar on that file
    here> inventory CD:              on the CD

## The screen

![The inventory showing a card's files, in the emulator](../images/inventory.png)

One device is shown at a time: **FDD** (the floppy), **HDD** (the CF card or hard disk) or **CD**. Unless invoked differently from the CLI, `inventory` will open on the device FLOPOS booted from.

From the top:

- **The top line:** The currently selected device is highlighted, as is the folder you hold selected. Pressing **Tab** will cycle between available storage mediums.
- **The list:** name, kind, size and when it changed; folders first, then files by name. A folder shows its first 400 things, and says so when it holds more.
- **A line for each device that is there:** a bar of how full it is, the system's own files counted. A CD's line says how much is in files, how many tracks of music and how long they play. A newly inserted floppy, card or CD appears by itself within a couple of seconds.
- **The key bar:** two rows showing the keys you can use at this moment; the others are hidden.
- **Details:** Shows file metadata, such as a song's title, artist, album, year, length and quality, a picture's size, a PDF's pages, a text's lines and words, a folder's count.
- **Music:** Shows the song playing, how far in it is and how long it lasts, or in red why a song will not play.
- **Status:** File operations are displayed here.

## Keys

| Key | What it does |
|---|---|
| **Up**, **Down** | Moves the selection bar one line. |
| **PgUp**, **PgDn**, **Home**, **End** | Moves a page, or to the top or bottom. |
| **Shift-Up**, **Shift-Down** | Select multiple objects. |
| **Enter**, **Right** | Opens a folder, plays a song, or opens a document in `scribe` or a book in `owl`. |
| **Backspace**, **Left** | Goes up one folder. |
| **Tab**, **Shift-Tab** | Switches to the next or the previous storage medium. |
| **C** | Marks selected item(s) for copying. |
| **X** | Marks selected item(s) for moving (cutting). |
| **P** | Pastes them into the folder shown.<br>**TIP:** You can move the highlighter to an empty space to be sure you're placing the file in the folder you're standing in. |
| **N** | Makes a new folder. Prompts you for a name. |
| **W** | Writes a new document in this folder. |
| **M** | Renames a file or folder. |
| **Del** | Deletes the marked files for good, after asking. |
| **R** | Reads (refreshes) the folder again. |
| **H**, **Shift-H** | Changes the unit sizes are shown in. |
| **Space** | Pauses or resumes the music. |
| **S** | Stops the music. |
| **Ctrl-Left**, **Ctrl-Right** | Plays the previous or next track. |
| **Ctrl-Shift-Left**, **Ctrl-Shift-Right** | Jumps ten seconds back or forward. |
| **Esc** | Cancels what is going on: a running copy (after asking), a waiting paste, or a selection.<br>A stopped copy leaves no half-copied file behind. With nothing to cancel, closes the inventory. |

## How copying behaves

- **Nothing is overwritten:** a file with the same name gets a number, as in `Dust (2).mp3`.
- **What won't fit** is refused before anything is written.
- **A moved file** is removed only once its copy is whole.

## If the power goes while saving

The file is still there afterwards, whole: either the old version or the new one.\
On a disk too full to hold both, the old version is removed first. There the file can be lost.

## Music

**Enter** on a sound or song file plays it, from any device; on a CD the rest of its folder follows. The music plays on after the inventory is closed; the music continues in the HUD[^1].

## CDs

With a disc in the CD drive, **Tab** reaches **CD**. Discs written as ISO 9660 are read, with Windows's long names (Joliet) or Linux's (Rock Ridge) where the disc has them.

## Filesizes

**H** changes the unit sizes are shown in. It steps from best fit to **bytes**, then **kilo** up to **yotta**, then **schmucks**.

**Shift-H** switches between counting in thousands (**kB**, **MB**) and in 1024s (**KiB**, **MiB**).

### Schmucks

**Schmucks** are FLOPOS's own unit. It's a measurement of how likely data is to upset the machine.

The larger the more likely FLOPOS starts acting like a schmuck[^2].

#### What a byte weighs

| What | Schmucks a byte |
|---|---|
| A program | 1000 |
| A web page | 700 |
| A song or sound | 500 |
| Text | 1 |
| Anything else | 20 |
| Any file on a CD | 20 |
| The FDD or HDD as a whole | 64, since a drive can carry the kernel |

One **schmuck**, two **schmux**. They go up from a **kiloSchmuck** to **teraSchmux**.

## Names

A name can be up to 255 characters long, with spaces and letters from any keyboard FLOPOS has.

Big and small letters count as the same name.

### Not allowed in a name

- The signs `\ / : * ? " < > |`.
- A dot at the start, or a dot or space at the end.
- Windows's device names, such as `CON`, `NUL` and `COM1`.
- A dot in a folder's name.

Folders nest up to seven deep.

Any computer can read your files. Each file and folder also gets a short name, such as `HOLIDA~1.MD`, for old programs.

[^1]: [The HUD](hud.md)
[^2]: [Schmuck](https://en.wiktionary.org/wiki/schmuck), Wiktionary
