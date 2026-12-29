# Building

How to build FLOPOS on a Linux PC and write it to a floppy disk.

Every command on this page is run in the project's top folder, the one that holds the `Makefile`.

**If the build fails, please tell me:** open an issue on GitHub and include
the last lines the build printed.

## Contents

| Section | Parts |
|---|---|
| [What you need](#what-you-need) | [Building the FLOPOS image](#building-the-flopos-image) · [Writing the image to a physical floppy disk](#writing-the-image-to-a-physical-floppy-disk) · [Usage examples](#usage-examples) |
| [Make commands](#make-commands) | [Settings](#settings) |
| [What the build checks](#what-the-build-checks) | |
| [What is in the project](#what-is-in-the-project) | [Folders](#folders) · [The build's tools](#the-builds-tools) |
| [Printing the floppy's label](#printing-the-floppys-label) | [Print settings](#print-settings) · [Print it from a PDF viewer](#print-it-from-a-pdf-viewer)<br>[Print it with one command](#print-it-with-one-command) · [Put it on the floppy](#put-it-on-the-floppy)<br>[Change the size](#change-the-size) · [Tested with](#tested-with) |

## What you need

### Building the FLOPOS image

These tools are required to build FLOPOS. The finished `flopos.img` appears in the `dist/` folder.

| Tool | What it is for |
|---|---|
| `gcc` | Compiles the code. It must be able to build 32-bit code (Debian and Ubuntu: `gcc-multilib`). |
| GNU `make` | Runs the build. |
| binutils | `as`, `ld`, `objcopy`, `objdump` and `nm` put the programs together. |
| `mtools` | Builds the floppy image without mounting anything. |
| `7z` | Packs the floppy's files (Debian and Ubuntu: `p7zip-full`). Install it.<br>Without it the build falls back to Python's zlib, and the floppy has 34 KB less free room. |
| `python3` | Runs the build's tools. |

Install them, on Debian and Ubuntu:

```sh
sudo apt install gcc-multilib make binutils mtools p7zip-full python3
```

### Writing the image to a physical floppy disk

The disk must be a 3.5-inch high-density floppy: 1.44 MB, marked HD or 2HD.\
You also need a Linux PC with a floppy drive. A USB-connected floppy drive is fine.

| Tool | Used by | Used for |
|---|---|---|
| `xxd` | [writefloppy.sh](../../tools/floppy/writefloppy.sh) | Giving each floppy its own serial number, so FLOPOS can tell floppies apart. |
| `ufiformat` | [writefloppy.sh](../../tools/floppy/writefloppy.sh) | Low-level formatting a floppy disk (`--lowlevel`). |

Install them, on Debian and Ubuntu:

```sh
sudo apt install xxd ufiformat
```

### Usage examples

**WARNING: Imaging a new build to a floppy will destroy the data on the floppy.**\
Back up your data first. Make sure the device that you're writing to is the floppy device.\
The script should refuse any device whose size does not match that of a floppy disk **but check anyway.**

#### writefloppy.sh options

| Option | What it does |
|---|---|
| `--dev` | Writes `dist/flopos.img`, the image that `make` built.<br>Without `--dev`, the script writes the newest image in `releases/`,<br>or `dist/flopos.img` if `releases/` holds none. |
| `--image FILE` | Writes the image you name. |
| `/dev/sdX` | Names the drive yourself. Without it, the script finds the floppy drive. |
| `-y` | Skips the question before writing. |
| `--fresh` | Starts clean. Nothing is carried over from the floppy's old contents. |
| `--full` | Writes all 1.44 MB.<br>Otherwise an empty inventory writes only the used part, and one with files writes it all. |
| `--lowlevel` | Low-level formats a suspect disk first (slow). |
| `--no-verify` | Skips reading the disk back afterwards (saves about 50 seconds).<br>Nothing checks the disk then. |
| `--wire` | Turns the serial wire on from the first start, for testing over it. |

**Write your build to a floppy:**

```sh
tools/floppy/writefloppy.sh --dev
```

**Or specify a release.** The newest `flopos-X.Y.Z.img` is in the zip on the Releases page on GitHub:

```sh
tools/floppy/writefloppy.sh --image flopos-X.Y.Z.img
```

The script finds the floppy drive itself and asks you to type `yes`. Unless otherwise specified with flags, it carries your inventory, bookmarks, journal and settings over, and writes nothing if they wouldn't fit.

**Excluding the floppy drive from sudo**

Typing in your sudo password every time you image a new floppy disk gets tiring.\
To write without a password, run this once, then replug the drive.

```sh
sudo cp tools/floppy/99-flopos-floppy.rules /etc/udev/rules.d/
sudo udevadm control --reload
```

## Make commands

`make` reads the `Makefile` in the project's top folder. There is no `./configure` and no `make install`.\
Most commands below are shortcuts: they build the image if the code has changed, then run one tool on it.

| Command | What it does |
|---|---|
| `make` | Compiles the code and builds the floppy image, `dist/flopos.img`. |
| `make run` | Starts the image in QEMU, the emulator, in a window with sound.<br>`MEM=32` gives it 32 MB, which the apps need. See [testing.md](testing.md#the-short-way). |
| `make shot` | Runs [shots.py](../../test/shots.py) on the image, which saves screenshots to `build/shots/`. |
| `make write` | Runs [writefloppy.sh](../../tools/floppy/writefloppy.sh) to write the newest release in `releases/` to a floppy,<br>or `dist/flopos.img` if there is no release. |
| `make write DEV=/dev/sdX` | The same, naming the drive yourself. |
| `make wire` | Runs [wire.py](../../tools/laptop/wire.py) to talk to the laptop over the serial line.<br>Everything sent both ways is kept in `logs/`, in a new file for each session. |
| `make size` | Shows how many bytes each part of the kernel takes. |
| `make release PART=major` | Makes a numbered release. See [releasing.md](releasing.md). `PART` is `major`, `minor` or `patch`.<br>It checks `CHANGELOG.md`, raises the version number and builds from scratch.<br>The image and its notes go into `releases/`. |
| `make clean` | Deletes what was built, `dist/flopos.img` included. The next `make` builds it all anew. |

### Settings

They go after `make`. See [testing.md](testing.md) for examples.

| Setting | What it does |
|---|---|
| `BUILD=build/x DIST=build/x/dist` | `BUILD` is where the compiled pieces go, `DIST` where the finished `flopos.img` goes.<br>Builds with other settings need new folders, not the usual `build/` and `dist/`.<br>In those, `make` would keep pieces built without the setting. |
| `WIRE=1` | The image starts with the wire on, for tests driven over it. |
| `EXTRA_CFLAGS=-DFLOPOS_TEST` | Makes a test build, for the tests that ask for one. See [testing.md](testing.md).<br>A test build starts with the wire on too. |
| `EXTRA_CFLAGS=-DFLOPOS_AB` | Makes a comparison build for the laptop: extra commands switch one thing on or off,<br>to hear or time the difference. Not intended for a release. |

## What the build checks

`mkimage.py` makes no image unless all of these pass.

| Check | What must hold |
|---|---|
| Jumps | The kernel, `ROOM.BIN` and most apps are packed with their jumps rewritten (how: [mkimage.py](../../tools/build/mkimage.py)).<br>Each is turned back and compared with the program as built, byte for byte. |
| The kernel's own unpacker | [unpackcheck.c](../../tools/build/unpackcheck.c) is [inflate.c](../../src/kernel/inflate.c) built as a Linux program. It unpacks every packed file as the kernel will. |
| Read back | Every file is taken off the finished image and unpacked both ways.<br>Each must be what was built. |
| Sounds | The key hit and the HUD's two chimes go on the floppy packed.<br>Each is unpacked again and must match its original in `data/` sample for sample. |
| Ozzy | His palette goes on in another order when that saves a cluster.<br>Every pixel must keep its colour. |

## What is in the project

Every file has one home, by what it is.

### Folders

| Folder | What is in it |
|---|---|
| `src/boot/` | The boot sectors: the floppy's, the hard disk's, and its MBR. |
| `src/kernel/` | The system, one file per job, and `linker.ld`.<br>It is linked without the functions nothing uses. |
| `src/room/` | The JavaScript engine. |
| `src/player/` | The music player, `PLAYER.BIN`. |
| `src/apps/` | The programs, one folder each. See [making-apps.md](making-apps.md). |
| `src/apps/sdk/` | What every app is built with: `app.h`, `crt.c`, `app.ld`. |
| `src/apps/lib/` | Code apps share, one folder each, listed in [making-apps.md](making-apps.md). |
| `gen/` | What a tool made, beside the code it belongs to:<br>font faces, keyboard layouts, Korean letters, tables.<br>Never edited by hand. |
| `data/` | What goes on the floppy beside the system: Saffran and Ozzy, the trusted authorities,<br>the wizard's words, the help text, the key hit and the HUD's chimes. |
| `tools/build/` | What the build runs, and what makes `gen/` and `data/`.<br>See [The build's tools](#the-builds-tools). |
| `tools/docs/` | [floppymap.py](../../tools/docs/floppymap.py) draws the map of the floppy in [architecture.md](../design/architecture.md#the-floppy-image).<br>[reviewpage.py](../../tools/docs/reviewpage.py) makes a page of the docs to read and comment on. |
| `tools/floppy/` | Writing a real floppy: `writefloppy.sh`, `keepfiles.sh` (carries your files over)<br>and the udev rule. Also the floppy's label. See [Printing the floppy's label](#printing-the-floppys-label). |
| `tools/laptop/` | `wire.py`, the serial line, and the tools for testing on the laptop, listed in [testing.md](testing.md). |
| `tools/release/` | Version numbers and release notes. |
| `tools/wizard/` | Training the wizard. See [training-the-wizard.md](training-the-wizard.md). |
| `test/` | Every test, and the emulator helpers (`shots.py`, `bench/`). |
| `build/` | Everything compiled, the tests' too, one folder per test. Not in git. |
| `dist/` | The finished floppy image. Not in git. |
| `releases/` | Every released image. Not in git. |
| `logs/` | The serial log. Not in git. |

### The build's tools

All in `tools/build/`. `make` runs the first four every time it builds the image.

The rest are run by hand when what they work from changes, such as a new photograph for the boot screen\
or a newer list of trusted authorities. What they make is kept in git, so `make` never needs them.

| Tool | What it makes |
|---|---|
| [mkimage.py](../../tools/build/mkimage.py) | The floppy image: puts every file on a real FAT12 floppy with `mtools`,<br>so any computer can read it. It packs most files and runs the build's checks. |
| [unpackcheck.c](../../tools/build/unpackcheck.c) | The kernel's unpacker built as a Linux program,<br>so the build can unpack every packed file the way the kernel will. |
| [mksym.py](../../tools/build/mksym.py) | `KERNEL.SYM`: the kernel's function names by address,<br>so the HUD can name the function the processor was in. |
| [wireon.py](../../tools/build/wireon.py) | Turns the wire on in a finished image's `STATE.BIN`, as `wire on` would.<br>Used by `WIRE=1` builds and `writefloppy.sh --wire`. |
| [mkfont.py](../../tools/build/mkfont.py) | `font.c` and `fontmap.h`: FLOPOS's font faces, from letter drawings in the script. |
| [fontwide.py](../../tools/build/fontwide.py) | Extra letters for `mkfont.py`: Romanian, Cyrillic, Hebrew and Yiddish. |
| [fontdos.py](../../tools/build/fontdos.py) | The DOS signs (code page 437) the system font lacks, for apps that show DOS text. |
| [mkkeymap.py](../../tools/build/mkkeymap.py) | `keymaps.c`: every keyboard layout, written out in the script key by key. |
| [mkhangul.py](../../tools/build/mkhangul.py) | `hangul.c`: every Korean syllable, built from its pieces. |
| [mksplash.py](../../tools/build/mksplash.py) | `data/saffran.pix`, the boot picture: a photograph turned into 320×200 in 256 colours. |
| [mkroots.py](../../tools/build/mkroots.py) | `data/roots.dat` and `data/withdrawn.dat`: the trusted authorities and the withdrawn ones,<br>from Mozilla's own published files. |
| [mkgibson.py](../../tools/build/mkgibson.py) | `data/gibson.raw`, the key hit of `gibson on`,<br>and `hudon.raw` and `hudoff.raw`, the HUD's chimes as it opens and closes. |
| [mkaactab.py](../../tools/build/mkaactab.py) | `aactab.h`: the fixed tables the AAC decoder needs, from the AAC standard. |
| [mkmp3tab.py](../../tools/build/mkmp3tab.py) | `mp3tab.h`: the fixed tables the mp3 decoder needs, from the MPEG-1 audio standard. |
| [mkopustab.py](../../tools/build/mkopustab.py) | `opustab.h`: the fixed tables the Opus decoder needs, taken from a libopus release. |
| [mkfir.py](../../tools/build/mkfir.py) | `fir.h`: the music player's filter, which fits CD music to the sound card's rate. |
| [mkpdftab.py](../../tools/build/mkpdftab.py) | `pdftab.h`: the PDF library's tables: hash constants, encodings, letter names and widths. |
| [mkrastertab.py](../../tools/build/mkrastertab.py) | `tables.h`: the font names and letter widths the drawing library needs for PDFs.<br>Needs Python's fontTools and ReportLab. |

## Printing the floppy's label

[![The floppy's label: FLOPOS 2.0, The Cyberdelic OS, Disk 1 of 1, two steps to start it and a QR code to www.flopos.org](../../tools/floppy/label-small.png)](../../tools/floppy/label.png)

[label.pdf](../../tools/floppy/label.pdf) is an A4 page with eight labels of 72 x 54 mm. You need a colour printer and self-adhesive A4 sheets made for that kind of printer, where the whole sheet is a single sticker.

### Print settings

| Setting | What to choose |
|---|---|
| Paper type | Labels, or heavy paper if your printer doesn't have it. |
| Page scaling | None, or 100%.<br>Shrinking or fitting to the printable area makes the labels too small. |
| Paper size | A4. |
| Two-sided | Off. |
| Colour | On. |

### Print it from a PDF viewer

1. Open `label.pdf`, press Ctrl+P and choose the settings above. In several Linux viewers the page scaling is on a tab of its own, called **Page Handling**.
2. Print it on plain paper first. That also shows which way up a sheet goes in the tray.
3. Measure the line at the top of the printed page with a ruler. If it isn't 100 mm long, the page was scaled.
4. Put one label sheet in the tray and print again.

### Print it with one command

On Linux this prints the page with every setting filled in:

```sh
lp -d [YOUR-PRINTER] -o PageSize=A4 -o MediaType=Labels -o Duplex=None \
   -o ColorModel=RGB -o print-scaling=none tools/floppy/label.pdf
```

Put your printer's name in place of `[YOUR-PRINTER]`. This lists the printers you have:

```sh
lpstat -e
```

Your printer can have other names for its settings. This shows them:

```sh
lpoptions -p [YOUR-PRINTER] -l
```

### Put it on the floppy

Cut the label out along the inside of the black line and stick it in the floppy's recess, with the rounded corners towards the shutter.

### Change the size

The recess for the label differs a little from one make of floppy to another, so measure yours. [label.py](../../tools/floppy/label.py) draws the page anew in the size you give it. It needs Python's numpy and Pillow, and the URW fonts (Debian and Ubuntu: `fonts-urw-base35`).

**Example: a label of 70 x 52 mm.** The files go into `build/label/`:

```sh
python3 tools/floppy/label.py build/label 70 52
```

### Tested with

| What | Which |
|---|---|
| Printer | HP Color LaserJet Pro MFP M281fdw, sheets in Tray 2 with the side to be printed up. |
| Label sheets | TopStick 8720. |
| Floppy | TDK MF-2HD. Its recess is 72.5 x 55 mm. |
