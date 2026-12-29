# Testing

How to run FLOPOS in the emulator and on the laptop, and every test there is.\
Building the image is in [building.md](building.md).\
Every command on this page is run in the project's top folder, the one that holds the `Makefile`.

## Contents

| Section | Parts |
|---|---|
| [What you need](#what-you-need) | |
| [Running FLOPOS as a Virtual Machine](#running-flopos-as-a-virtual-machine) | [Starting the VM](#starting-the-vm) · [Running at the laptop's speed](#running-at-the-laptops-speed) · [Sound on your computer](#sound-on-your-computer)<br>[Hardware emulated by QEMU](#hardware-emulated-by-qemu) · [The short way](#the-short-way) |
| [Running it on the laptop](#running-it-on-the-laptop) | [PC Peripherals](#pc-peripherals) · [Booting](#booting) · [The serial line](#the-serial-line) |
| [How the tests work](#how-the-tests-work) | |
| [Tests running natively on your Linux PC](#tests-running-natively-on-your-linux-pc) | [Kernel and tools](#kernel-and-tools) · [The apps' libraries](#the-apps-libraries) · [Fuzzing](#fuzzing)<br>[FLOPOS's File System tests](#floposs-file-system-tests) · [Music and Sound tests](#music-and-sound-tests) |
| [Tests in QEMU](#tests-in-qemu) | [Running a test](#running-a-test) · [The bench](#the-bench) · [The test site](#the-test-site)<br>[Testing the kernel, saving and the serial line](#testing-the-kernel-saving-and-the-serial-line) · [Testing browzer](#testing-browzer)<br>[Testing FLOPOS's disks and inventory](#testing-floposs-disks-and-inventory) · [Testing owl and scribe](#testing-owl-and-scribe)<br>[Testing music in a QEMU VM instance](#testing-music-in-a-qemu-vm-instance) · [Testing maelcum without a recorder](#testing-maelcum-without-a-recorder) |
| [Testing on the Toshiba laptop itself](#testing-on-the-toshiba-laptop-itself) | [The laptop's tools](#the-laptops-tools) |

## What you need

What a build needs is in [building.md](building.md). The tests and the emulator also use these.

| Tool | Used by | Used for |
|---|---|---|
| `qemu-system-i386` | `make run`, `make shot` | Running FLOPOS without the laptop. |
| | [bench.py](../../test/bench/bench.py) | The bench: boots an image and works through a test's steps. |
| | [scoreboard.py](../../test/sites/scoreboard.py) | The scoreboard: grades browzer's scripts on common websites. |
| | [persisttest.py](../../test/persisttest.py) | Checking that saved files are still there after a reboot. |
| | [wiretest.py](../../test/wiretest.py) | Talking to FLOPOS over the serial line alone. |
| ImageMagick (`convert`) | [shots.py](../../test/shots.py) | Saving screenshots as PNG. |
| | [jpegtest.py](../../test/jpegtest/jpegtest.py) | Making a CMYK picture for the JPEG reader. |
| | [fuzz.py](../../test/fuzz/fuzz.py) | Making a CMYK picture, which the fuzz test then damages. |
| `openssl` | [tlstest.py](../../test/bench/tlstest.py) · [revoketest.py](../../test/bench/revoketest.py) · [escstop.sh](../../test/bench/escstop.sh) | Making test certificates and local https servers. |
| | [testca.py](../../test/bench/testca.py) | Making the test site's certificate. |
| | [fuzz.py](../../test/fuzz/fuzz.py) | Making certificates and https conversations, which the fuzz test then damages. |
| Pillow | [mksplash.py](../../tools/build/mksplash.py) | Turning a photograph into a boot picture in `data/`. |
| | [mkhangul.py](../../tools/build/mkhangul.py) | Previewing the Korean letters. |
| | [floppymap.py](../../tools/docs/floppymap.py) | Drawing the map of the floppy for the docs. |
| | [label.py](../../tools/floppy/label.py) | Drawing the floppy's label. It needs numpy as well. |
| | [jpegtest.py](../../test/jpegtest/jpegtest.py) | Making JPEG pictures, and comparing FLOPOS's reading of them. |
| | [fuzz.py](../../test/fuzz/fuzz.py) | Making all its other pictures, in every format browzer and owl read. |
| | [mkbooks.py](../../test/owltest/mkbooks.py) | Making the pictures in owl's test books. |
| | [mkdrawpdfs.py](../../test/pdfdrawtest/mkdrawpdfs.py) · [pagecompare.py](../../test/pdfdrawtest/pagecompare.py) | Making test PDFs, and comparing their drawn pages. |
| | [site.py](../../test/bench/site.py) | Making the test site's pictures. |
| | [errorpages.sh](../../test/bench/errorpages.sh) | Looking for the status line's cyan in a screenshot. |
| fontTools | [mkrastertab.py](../../tools/build/mkrastertab.py) | Remaking its tables in `gen/`. |
| | [mkfonts.py](../../test/rastertest/mkfonts.py) · [mkdrawpdfs.py](../../test/pdfdrawtest/mkdrawpdfs.py) | Making test fonts and PDFs. |
| ReportLab | [mkrastertab.py](../../tools/build/mkrastertab.py) | Remaking its tables in `gen/`. |

## Running FLOPOS as a Virtual Machine

FLOPOS also runs in QEMU/KVM. It needs QEMU and an image: a release, or your own from `make`.

Install QEMU, on Debian or Ubuntu:

```sh
sudo apt install qemu-system-x86
```

### Starting the VM

#### Manual method

These settings are tested on Ubuntu. Put the image's own path after `file=`.

```sh
mkdir -p ./flopos-vm

qemu-system-i386 \
  -machine pc,pcspk-audiodev=snd1 \
  -cpu pentium \
  -m 32 \
  -icount shift=4,sleep=on,align=on \
  -drive file="path/to/image.img",if=floppy,format=raw,snapshot=on \
  -boot a \
  -vga std \
  -audiodev pipewire,id=snd1 \
  -device sb16,audiodev=snd1 \
  -device adlib,audiodev=snd1 \
  -serial file:./flopos-vm/flopos-serial.log \
  -netdev user,id=n0 \
  -device ne2k_isa,netdev=n0,iobase=0x300,irq=9
```

A small window opens and FLOPOS boots in it.\
Type `quiet` at the prompt to turn the music off.

### Running at the laptop's speed

FLOPOS is made for old hardware and can run far too fast on a newer PC, so `-icount shift=4` holds it back.\
A higher number makes it slower. `align=on` keeps its clock in step with the real one, which web radio\
needs: without it, the sound arrives ten times too slowly.

### Sound on your computer

`-audiodev` must fit how your computer plays sound. Swap it for the line that fits:

| Your computer | Setting |
|---|---|
| Linux with PipeWire | `-audiodev pipewire,id=snd1` |
| Linux with PulseAudio | `-audiodev pa,id=snd1` |
| macOS | `-audiodev coreaudio,id=snd1` |
| Windows | `-audiodev dsound,id=snd1` |

### Hardware emulated by QEMU

| On the laptop | In QEMU |
|---|---|
| 32 MB of memory | `-m 32`. The apps need at least 24 MB. |
| The ESS sound card | A Sound Blaster 16 (`sb16`). |
| The Yamaha FM chip | An AdLib card (`adlib`). |
| A PC Card network card | An NE2000 (`ne2k_isa`), as QEMU has no PC Card slots. |

### The short way

```sh
make run
```

It boots `dist/flopos.img` in QEMU in a window, with sound.

- It needs a running sound server that speaks PulseAudio. PipeWire does.
- Without one, QEMU stops with "could not connect to PulseAudio server".
- It gives the VM 16 MB of memory. That is enough for the prompt, but the apps need 24 MB.

#### Example: with the apps

This gives the VM the laptop's 32 MB, so the apps open:

```sh
make run MEM=32
```

#### Example: without a sound server

This plays the sound straight through ALSA:

```sh
make run AUDIO=alsa
```

#### Settings

Both can be given at once.

| Setting | What it does |
|---|---|
| `MEM=N` | Gives the VM N megabytes of memory. Without it, 16. |
| `AUDIO=NAME` | Picks the sound system, by QEMU's name for it: `pa`, `pipewire` or `alsa`. Without it, `pa`. |

## Running it on the laptop

FLOPOS is built for the Toshiba Satellite Pro 430CDT.

It will likely work on its sister models and similar hardware, but I haven't tested that yet.

Please let me know if you get it to boot on something exotic!

### PC Peripherals

| Item | Used for |
|---|---|
| 3.5-inch 1.44 MB floppy disks, marked HD or 2HD,<br>and a drive to write them | Getting FLOPOS onto the laptop. See [building.md](building.md). |
| A USB-to-serial adapter and a null-modem cable, both DB9.<br>Mine has a Prolific PL2303 chip. | The serial line. The adapter goes into your PC,<br>and the cable from there to COM1 on the laptop. |
| A 3Com 3C589D EtherLink III PC Card with its dongle,<br>and a network cable to a router | The network. See [architecture.md](../design/architecture.md#parts). |
| A cassette recorder and two audio cables | maelcum's backup tapes. |
| A printer | maelcum's cassette sleeve. |

### Booting

1. Make sure the laptop is set to boot from the floppy drive, in its BIOS setup.
2. Put the floppy in and switch on.

Every command is in [commands.md](../user-guide/commands.md).

| Key | What it does |
|---|---|
| Hold **Shift** while it boots | Shows the 320×200 picture instead. |
| **Ctrl-Shift-F5** | Switches the screen again, from anywhere.<br>Use it if the screen stays black with FLOPOS running behind it. |

### The serial line

With the serial cable between the PC and the laptop, you can type at FLOPOS from the PC\
and see everything it prints. The line is COM1, 115200 baud, 8N1.

A new floppy starts with the wire off. Type `wire on` at FLOPOS's prompt first.

```sh
make wire
```

It finds the adapter, connects, and keeps the whole session in a file of its own in `logs/`,\
named by date and time. `logs/serial.log` always leads to the newest one.\
Type there to drive FLOPOS. Ctrl+] leaves.

On your Linux PC, your user needs to be in the `dialout` group. Run this once, then log in again:

```sh
sudo usermod -aG dialout $USER
```

**NOTE:** Over serial, Ctrl-I arrives as Tab and Ctrl-M as Enter. Use the laptop's keyboard for those.

## How the tests work

A test prints `ok` or `FAILED`. The files it leaves behind are in `build/`, and you can delete them.\
The scripts are in `test/`, and the wizard's own are in `tools/wizard/`.\
Each script's opening lines tell you the rest: its cases, its options and what it needs.

Where a test runs depends on what it needs:

| Where | What is tested there |
|---|---|
| [Natively on your Linux PC](#tests-running-natively-on-your-linux-pc) | Single parts of FLOPOS's code: readers, decoders, the file system, the script engine.<br>Each part is compiled into a small Linux program of its own. FLOPOS itself is not started. |
| [In QEMU](#tests-in-qemu) | Runs in FLOPOS: boot, both screen sizes, the shell, disks, serial,<br>network, encryption, the apps. |
| [On the laptop](#testing-on-the-toshiba-laptop-itself) | To test actual hardware that QEMU can't emulate: the PC Card slots, the 3Com card,<br>the 65550 video chip, the real sound. |

## Tests running natively on your Linux PC

These compile single parts of FLOPOS's source into Linux programs. They need no emulator.

### Kernel and tools

These scripts test parts of the kernel, and the tools that build FLOPOS and write it to a floppy.

| Test | What it checks |
|---|---|
| [jstest.sh](../../test/jstest/jstest.sh) | Runs the JavaScript engine on every script in its `tests` folder,<br>then again under memory stress. |
| [test262.py](../../test/jstest/test262.py) | Runs the engine against test262, the official JavaScript test suite, on every core.<br>The suite is fetched once into `~/.cache`.<br>Pass rates by feature go to `build/test262/report.txt`.<br>Options: `--only PATH-PART`, `--jobs N`. |
| [keytest.sh](../../test/keytest/keytest.sh) | Types on the keyboard layouts: dead keys, Alt+Shift, Ctrl shortcuts.<br>The font must have every letter a layout can type.<br>Hebrew must be drawn in its own order.<br>Japanese and Korean typing is not checked. |
| [tapetest.sh](../../test/tapetest/tapetest.sh) | Sends cassette sound through a pretend tape and back:<br>off speed, wavering, quiet, noisy, dull, upside down, with a dropout. |
| [packtest.py](../../test/packtest.py) `BUILD` | Packs made-up programs with their jumps rewritten, and unpacks them<br>with the kernel's own code under the compiler's memory checker.<br>Each must come back byte for byte. One with a byte turned over,<br>the wrong name or its end missing must be refused.<br>Run it after changing `inflate.c` or `mkimage.py`.<br>BUILD is a folder `make` has built in. Its real programs are tried as well.<br>Example: `test/packtest.py build/mytest` |
| [objsame.py](../../tools/build/objsame.py) `OLD NEW` | Proves that two builds of the kernel are the same program,<br>apart from where its parts lie. OLD and NEW are folders `make` has built in.<br>Run it after changing what the linker leaves out.<br>Example: `tools/build/objsame.py build/before build/after` |
| [zonetest.py](../../test/zonetest.py) | Compares the clock's time zone sums with Linux's own zone tables,<br>for every hour of twelve years. |
| [framecheck.py](../../test/framecheck/framecheck.py) | Checks that the screen is the same, frame for frame,<br>before and after a change to `mood.c` or `vga.c`.<br>Options: `--old REV`, `--frames N`, `--places N`,<br>`--palette` (the colours on the card), `--cost PLACE` (a frame's instructions). |
| [enginetest.py](../../tools/wizard/enginetest.py) `MODEL` | Checks the wizard's engine against the Python version, score by score.<br>MODEL is the wizard's file. See [training-the-wizard.md](training-the-wizard.md).<br>Example: `tools/wizard/enginetest.py data/wizard.wiz` |
| [keeptest.sh](../../test/keeptest.sh) | Tries what `writefloppy.sh` does to carry the user's files to a new release,<br>on images instead of a real floppy. |
| [doccheck.py](../../test/doccheck.py) | Checks that every link in the Markdown leads to a page and a heading. |

### The apps' libraries

These scripts test the libraries used by apps in FLOPOS.

| Test | What it checks |
|---|---|
| [jpegtest.py](../../test/jpegtest/jpegtest.py) | Compares the `jpeg` library with libjpeg, at every size it decodes to.<br>`--cost` counts what a scanned book page takes instead. |
| [pdftest.sh](../../test/pdftest/pdftest.sh) | Checks the `pdf` library on test PDFs made here.<br>`size` gives only its size as an app. `one F.pdf` prints what a file's pages say. |
| [pdfdrawtest.sh](../../test/pdfdrawtest/pdfdrawtest.sh) | Checks the `pdfdraw` library the same way. `size` gives only its size as an app. |
| [pdfdrawspeed.py](../../test/pdfdrawtest/pdfdrawspeed.py) | Estimates how long `pdfdraw` takes on the laptop. |
| [rastertest.py](../../test/rastertest/rastertest.py) | Checks the `raster` library under the memory checker:<br>shapes against their exact area, glyphs against FreeType, the font lookups.<br>`--pictures DIR` keeps pictures of what it drew. |
| [rasterspeed.py](../../test/rastertest/rasterspeed.py) | Estimates how long `raster` takes on the laptop. |
| [size.sh](../../test/rastertest/size.sh) | Gives the size of `raster` as an app. |
| [textfiletest.py](../../test/textfiletest/textfiletest.py) | Checks the `textfile` library: the DOS and Windows tables against Python's,<br>files read and written back byte for byte in each encoding, the guesses,<br>and what box drawing and blocks are drawn as. |

### Fuzzing

Fuzz testing is done with `test/fuzz/fuzz.py`, which feeds FLOPOS's readers damaged input,\
under the compiler's memory checker. Run it after changing a decoder, page reading, TLS or the network.

#### Example: damaged pictures

This gives the PNG reader and the GIF reader 5,000 damaged pictures each:

```sh
test/fuzz/fuzz.py png gif --runs 5000 --seed 2
```

It prints `ok` or `FAILED` for each reader. An input that broke something is kept in `build/fuzz/finds`.

#### Options

| Option | What it does |
|---|---|
| `TARGET ...` | Picks the readers to try. Without one, all are tried. |
| `--runs N` | Gives each reader N damaged inputs. Without it, 20,000. |
| `--seed S` | Damages the inputs another way. Without it, 1.<br>Run one process per target and seed, all at once. |
| `--slow SECS` | Calls an input that takes longer than this a hang. Without it, 20 seconds. |
| `--cover` | Prints the share of branches reached in each kernel file,<br>and leaves `.gcov` files in `build/fuzz/cover-TARGET`. |

#### Targets

| Target | What gets the damaged input |
|---|---|
| `audio`, `tracker` | The decoders for recordings, and the tracker songs' reader. |
| `x509`, `tls` | Certificates, and TLS: recorded conversations played back damaged. |
| `revoke` | What an authority says of a withdrawn certificate: its answers and its lists. |
| `nts` | Signed time: its key exchange and its answers. |
| `net` | Frames from the network: DHCP, names, ARP, pings, TCP. |
| `card` | The two network card drivers, behind a pretend card. |
| `browzer` | The whole app, on a pretend system. |
| `owl` | EPUB books: zip, chapters, style sheets, layout, pictures. |
| `png`, `gif`, `webp`, `jpeg` | The picture readers, as browzer and owl use them. |
| `svg` | browzer's SVG pictures, drawn. |
| `raster` | Shapes and font glyphs. |
| `pdf`, `pdfdraw` | PDF files, read and drawn. |
| `meta` | What the inventory reads from a file's own bytes. |
| `inflate` | The kernel's unpacker for packed files. |

#### Songs and recordings

The script makes its own inputs, except for two targets: `tracker` and `audio` fail until you give them some.\
The files go in `~/.cache/`, a folder in your home and outside the project, so they never end up in git.

1. Fetch the tracker songs from The Mod Archive:

   ```sh
   test/audiotest/fetch.py ~/.cache/flopos-songs
   ```

2. Copy a few mp3, ogg or flac recordings of your own into `~/.cache/flopos-fuzz/audio/`.\
   Name one of the mp3s `seed1.mp3`. The music tests and the test site use that one.

### FLOPOS's File System tests

`test/fstest/fstest.py` builds `fs.c` as a Linux program and works on a copy of the image.\
It makes thousands of random changes in the inventory, judged by `fsck.fat` and mtools.\
Then it cuts the power at random. Afterwards every file must be whole, old or new.\
Run it after changing `fs.c`.

#### Example: the full check

This makes 3,000 changes and cuts the power 150 times, with the compiler's memory checker on.\
It also cuts one change of each kind at every one of its writes:

```sh
test/fstest/fstest.py --sweep --san
```

#### Options

| Option | What it does |
|---|---|
| `IMAGE` | Works on a copy of this image. Without it, `dist/flopos.img`. |
| `--ops N` | Makes N changes. Without it, 3,000. |
| `--cuts N` | Cuts the power N times. Without it, 150. |
| `--seed S` | Makes other changes and cuts. |
| `--sweep` | Cuts one change of each kind at every one of its writes. |
| `--renames` | Makes half the changes renames, to names of 1 to 255 letters. |
| `--san` | Builds it with ASan and UBSan, the compiler's memory checker. |

#### FAT32 cards

[fat32.sh](../../test/fstest/fat32.sh) makes a FAT32 card image to test on:

```sh
test/fstest/fat32.sh build/card.img
```

With `--read` instead of a name, it checks that FLOPOS's code reads back what mtools put in the inventory.

### Music and Sound tests

These are all located in `test/audiotest/`. Most compare FLOPOS's own decoders with a known one.

#### Example: every recording format

This makes a short file in each format, decodes it with FLOPOS's code and with GStreamer's,\
and compares the two. It needs `seed1.mp3`. See [Songs and recordings](#songs-and-recordings).

```sh
test/audiotest/codecs.py
```

#### Scripts

| Script | What it does |
|---|---|
| [codecs.py](../../test/audiotest/codecs.py) | Checks the decoders against GStreamer on files it makes: mp3, mp2, M4A.<br>Opus is checked against libopus.<br>`--stereo` checks each side against GStreamer's same side. |
| [oddmp3.py](../../test/audiotest/oddmp3.py) | Makes mp3s with every odd property a downloaded one has:<br>48 and 32 kHz, the lower rates, VBR, mono, big tags in front, junk, APE tags.<br>It checks FLOPOS's decoding of each against libmpg123, and its way to the card. |
| [m4atest.py](../../test/audiotest/m4atest.py) | Checks M4A jumps and the index read where it lies, sample for sample.<br>`--long` tries three hours. `--big` makes the big files the test site serves. |
| [trackercompare.py](../../test/audiotest/trackercompare.py) | Holds a tracker song, played by [render.c](../../test/audiotest/render.c), against libopenmpt's. |
| [seektest.py](../../test/audiotest/seektest.py) | Checks that a jump in a tracker song sounds as if the song had played on. |
| [tracklen.py](../../test/audiotest/tracklen.py) | Checks a tracker song's length against libopenmpt's. |
| [pantest.py](../../test/audiotest/pantest.py) | Checks left and right, for each tracker format. |
| [mp3speed.py](../../test/audiotest/mp3speed.py) | Checks the mp3 decoder against itself at a commit:<br>the same samples, and the instructions each takes.<br>`--same` compares only the samples. `--card` goes on to the card. |
| [streamspeed.py](../../test/audiotest/streamspeed.py) | Counts the instructions a second of sound takes in browzer's stream refill. |
| [x87time.py](../../test/audiotest/x87time.py) | Times the Pentium's FPU code by hand's rules. |
| [fetch.py](../../test/audiotest/fetch.py) | Fetches the songs in `songs.txt` into a folder outside the repository. |
| [decode.c](../../test/audiotest/decode.c) | Runs any recording through FLOPOS's decoders.<br>`--pieces N` hands it over N bytes at a time, as a stream comes. |

## Tests in QEMU

These tests boot an image in QEMU and read what FLOPOS says over its serial line, called the wire.\
A normal image starts with the wire off, and the tests then stop with "no riddle on the serial wire".\
So they need an image of their own, built with the wire on.

### Running a test

1. Build an image that starts with the wire on. `mytest` can be any name you like:

   ```sh
   make BUILD=build/mytest DIST=build/mytest/dist WIRE=1
   ```

2. Run a test on it. This one runs an app that breaks FLOPOS's memory rules, one rule at a time:

   ```sh
   test/walltest/walltest.py build/mytest/dist/flopos.img
   ```

3. Read what it prints: `ok` or `FAILED` for each rule the app broke.

Every script in the tables below is run this way: its name, then the path to the image.\
If a script takes anything else, its row shows it, in order. IMAGE is then the path to the image.

#### Test builds

Some tests need a test build: an image with extra commands and messages in it, which only the tests use.\
Their rows end with "Needs a test build." It starts with the wire on too:

```sh
make BUILD=build/testbuild DIST=build/testbuild/dist EXTRA_CFLAGS=-DFLOPOS_TEST
```

### The bench

`test/bench/bench.py` boots an image and works through steps. Most other tests in QEMU are built on it.\
A step is one thing to do in FLOPOS: type something, press a key, open a page or wait.

#### Example: ask FLOPOS something

This boots the image, types `whoami`, and checks that FLOPOS answers "alright":

```sh
test/bench/bench.py build/mytest/dist/flopos.img build/mytest/out 'type:whoami\n=>alright'
```

| Part of the command | What it is |
|---|---|
| `build/mytest/dist/flopos.img` | The image to boot. |
| `build/mytest/out` | The folder where the bench puts its log, sound and screenshots.<br>It is made if it isn't there. |
| `'type:whoami\n=>alright'` | A step, in quotes. Give as many as you like, and they are done in order. |

The bench prints `ok` or `FAILED` for the step, and leaves these in the folder:

| File | What is in it |
|---|---|
| `serial.log` | Everything FLOPOS said on the wire. |
| `sound.wav` | Everything the Sound Blaster played. It can become large, so delete it after. |
| `page-N.png`, `shot-N.png` | The screenshots, if you asked for any. |

#### Steps

| Step | What it does |
|---|---|
| `ADDRESS` | Opens a page in browzer: a full `http://` address, or a path on the test site. |
| `STEP=>PATTERN` | Does the step, which passes only if PATTERN turns up on the wire during it.<br>PATTERN is a regular expression. |
| `key:a,b` | Presses keys, by QEMU's names: `key:ctrl-shift-f10`. |
| `now:a,b=>PATTERN` | Presses keys and goes on the moment PATTERN turns up. |
| `repeat:a,b=>PATTERN` | Presses them again and again until PATTERN turns up. |
| `type:TEXT` | Types TEXT. `\n` is Enter. |
| `wait:N` | Pauses N seconds. |
| `until:PATTERN:N` | Waits for PATTERN on the wire, N seconds at most. |
| `mon:LINE` | Sends LINE to QEMU's monitor. `mon:change floppy0 B.img raw` swaps the floppy. |
| `shot:` | Takes one screenshot. |

#### Options

| Option | What it does |
|---|---|
| `--slow` | Keeps the emulator's clock with the real one. Any timing needs it.<br>Without it the clock runs ahead, and the test is done sooner. |
| `--real` | Makes FLOPOS's waits last as long as real ones. `FLOPOS_REAL=1` does the same. |
| `--shots` | Takes a screenshot after every step. |
| `--listen S` | Waits S more seconds after each step, for sound to be recorded. |
| `--cd ISO` | Puts a CD in the drive. |
| `--hd IMAGE` | Adds a hard disk. `--boot-hd` starts from it. |
| `--mem N` | Gives the emulator N megabytes of memory. Without it, 32. |
| `--keep` | Keeps what FLOPOS writes on the image. Without it, that is thrown away. |
| `--site SONGS` | Names the folder of songs the test site serves. |

### The test site

[site.py](../../test/bench/site.py) is a small website that runs on your PC, for browzer to be tested on.\
It imitates pages browzer has had trouble with, and HLS radio of every kind browzer plays.\
Its pages are listed at the top of the file. The bench starts it by itself, on port 8150.

| Address in FLOPOS | What it is |
|---|---|
| `http://10.0.2.2:8150/` | The site over http. `10.0.2.2` is your PC, as seen from inside QEMU. |
| `https://10.0.2.2.nip.io:8151/` | The same site over https. |

A certificate for https is made out to a name, not a number, and that is what nip.io is for.\
It is a free public name service: any name ending in `10.0.2.2.nip.io` leads to `10.0.2.2`, your own PC.\
Only the name is looked up online, so the https pages need a connection. The pages stay on your PC.

[testca.py](../../test/bench/testca.py) makes the site's certificate, and an authority for browzer to trust.\
That authority goes only on copies of an image made for a test. A release never trusts it.

### Testing the kernel, saving and the serial line

These tests check what every app depends on: that a broken app is stopped, that files are really saved,\
and that the serial line works by itself.

| Test | What it checks |
|---|---|
| [walltest.py](../../test/walltest/walltest.py) | Runs an app that breaks each of the wall's rules (`rogue.c`).<br>FLOPOS must close it with the right sentence and carry on. |
| [roomtest.py](../../test/roomtest/roomtest.py) | Tries the script room: a script runs, one that never ends is stopped,<br>one that fills its memory is stopped.<br>Then a rogue room breaks one rule a task, and must be stopped each time. |
| [wiretest.py](../../test/wiretest.py) | Talks to FLOPOS over the serial line alone: no keyboard, no screen. |
| [persisttest.py](../../test/persisttest.py) | Checks with mtools that what FLOPOS saved is on the disk,<br>and that it is remembered after a reboot. |
| [shots.py](../../test/shots.py) | Takes screenshots (`make shot`).<br>`-m N` sets the memory, `--cpu 486` the processor. |
| [clockcheck.py](../../test/bench/clockcheck.py) | Boots under each QEMU clock at once and times each.<br>It is for choosing the clock the test tools run with. |

### Testing browzer

These tests check what browzer makes of web pages: scripts, forms, encryption, pictures, songs, saving.\
Most use the test site above. Only the scoreboard, its scripts and `bookmarktest.py` visit real websites.

| Test | What it checks |
|---|---|
| [scripttest.py](../../test/scripttest/scripttest.py) | Tries scripts, forms and styles on the test site's pages,<br>in pieces on many machines at once. |
| [scoreboard.py](../../test/sites/scoreboard.py) | Grades browzer's scripts on common sites.<br>`--jobs N` boots N machines at once, each with its share of the sites.<br>`--only a,b` picks sites. `--slow` runs at the laptop's speed. |
| [webprobe.py](../../test/bench/webprobe.py) | Looks inside browzer for each Baseline web feature a script can use.<br>The missing ones are ranked by how many sites use them. |
| [sitescripts.py](../../test/sites/sitescripts.py) (no image) | Fetches the scripts of the scoreboard's sites, for `webprobe.py` to count in. |
| [tlstest.py](../../test/bench/tlstest.py) `IMAGE FOLDER` | Starts a test authority and 18 local OpenSSL servers:<br>every TLS form FLOPOS takes, and those it must refuse.<br>FOLDER is where it puts its certificates and logs. |
| [revoketest.py](../../test/bench/revoketest.py) `IMAGE FOLDER` | Starts a test authority that can withdraw certificates, and tries 42 cases:<br>good and withdrawn by each way of asking, and a silent authority.<br>`--road IMAGE` and `--sha1off IMAGE` add the cases for a kernel built another way. |
| [bookmarktest.py](../../test/bench/bookmarktest.py) `IMAGE FOLDER` | Opens each secure default bookmark once over the real internet, and times its first page.<br>`--old IMAGE` times an older build beside it. Run it after any change to TLS or the network. |
| [keepalive.sh](../../test/bench/keepalive.sh) | Checks one connection a site: a page of pictures over one handshake,<br>servers that hang up after each answer, a form, a script, a save. |
| [twosites.sh](../../test/bench/twosites.sh) | Checks one handshake per server: a page on one,<br>its pictures on another. |
| [escstop.sh](../../test/bench/escstop.sh) | Presses Esc once at each stage of a page's loading,<br>at the laptop's speed: a handshake's sums, a silent secure server,<br>style sheets that never come, a name never answered,<br>an address nobody has, a cable with nobody on it.<br>Each must be answered within a second, and the next page must load. |
| [errorpages.sh](../../test/bench/errorpages.sh) | Checks that browzer explains a page that doesn't come, in technical words and in human ones:<br>an error code without a page, an unknown name, nobody there, a server that hangs up.<br>A site's own error page must be left alone, and the status line cyan only while browzer is busy. |
| [picscroll.sh](../../test/bench/picscroll.sh) | Checks that the page moves while a picture is still coming. |
| [typing.sh](../../test/bench/typing.sh) | Types in a page's boxes. |
| [tabsong.sh](../../test/bench/tabsong.sh) | Checks that a song goes on playing in its tab. |
| [bigsong.sh](../../test/bench/bigsong.sh) | Plays songs past 2 MB from borrowed memory.<br>The pages that refuse a file are kept as pictures. |
| [songroom.sh](../../test/bench/songroom.sh) | Plays the music player's big song beside a page's scripts. |
| [save.sh](../../test/fstest/save.sh) | Saves with Ctrl-S onto the floppy and a FAT32 card: big files,<br>odd names, a full floppy, a dropped line.<br>Every file is compared byte for byte. Needs a test build. |

### Testing FLOPOS's disks and inventory

These are all located in `test/fstest/`.\
They compare what FLOPOS wrote with Linux's own count, by mtools and `fsck.fat`.

#### Example: the inventory's figures

This opens the inventory with a floppy, a card and a CD, and checks\
the sizes and free room it shows for each:

```sh
test/fstest/inventory.sh build/mytest/dist/flopos.img
```

#### Scripts

| Script | What it checks |
|---|---|
| [inventory.sh](../../test/fstest/inventory.sh) | Checks the inventory's drive figures for the floppy, a FAT32 card and a CD.<br>It tabs between the drives, copies off the CD, and stops a copy with Esc. |
| [drives.sh](../../test/fstest/drives.sh) | Marks, copies, cuts, pastes, renames and removes between the floppy<br>and a card or hard disk. Renames a file to 10, 255, then 20 letters on both. |
| [cards.sh](../../test/fstest/cards.sh) `KIND IMAGE` | Checks the HDD's figures against Linux's own count ([room.py](../../test/fstest/room.py)),<br>after a copy and a removal too.<br>`KIND` is the card: `fat12`, `fat32`, `fat32-8g`,<br>or `fat16` and `fat16-12`, which FLOPOS must not read. |
| [copyplay.sh](../../test/fstest/copyplay.sh) | Copies long and odd names off a CD to the card and the floppy.<br>Plays a song off the card and the floppy, and opens a document and a PDF off the floppy. |
| [hd.sh](../../test/fstest/hd.sh) `IMAGE SIZE` | Puts FLOPOS on a blank disk with decreasemehere (Full Delulu),<br>starts from it, promotes it and wipes it again.<br>`SIZE` is the disk's: 64M, 512M, 4G or 8G. |
| [hdold.sh](../../test/fstest/hdold.sh) `NEW OLD SIZE` | Promotes a disk with the user's files on it.<br>`NEW` is the image to promote to, `OLD` the one that made the disk:<br>an image from before 1.50, or `-` for today's FAT32. |
| [promote.sh](../../test/fstest/promote.sh) `OLD NEW` | Promotes from the disk itself, with a newer floppy in the drive.<br>`OLD` is the image on the disk, `NEW` the one on the floppy.<br>No floppy, a floppy that is not FLOPOS's, and Full Delulu on that disk must write nothing. |
| [floppybios.sh](../../test/fstest/floppybios.sh) | Starts from the disk with the floppy's controller made mute.<br>The inventory and decreasemehere must read the floppy the BIOS's way. Needs a test build. |
| [swap.sh](../../test/fstest/swap.sh) | Swaps the floppy while FLOPOS runs.<br>Nothing may be written to any floppy but the one it started from. Needs a test build. |
| [moved.sh](../../test/fstest/moved.sh) | Checks that a `JOURNAL.TXT` deleted on another computer costs no document. |

### Testing owl and scribe

One script tests both apps, as they open the same text files: owl to read them, scribe to change them.

| Test | What it checks |
|---|---|
| [owltest.py](../../test/owltest/owltest.py) | **owl:** opens books made by `mkbooks.py`: good, broken and damaged ones,<br>PDFs, a 17 MB book on a card, a huge chapter on a CD, DOS text with box art.<br>`--only a,b` picks cases. `--shots` adds pictures of the pages.<br>Run it after changing owl or the `html` library. |
| [owltest.py](../../test/owltest/owltest.py) `IMAGE --only scribe` | **scribe:** opens text files, saves them, and checks they are the same byte for byte.<br>Run it after changing how scribe reads or writes a text file. |
| [music.py](../../test/owltest/music.py) | **owl:** opens it from the inventory while music plays off the same CD.<br>`--runs N` sets how many times. `--slow` runs at the laptop's speed. |

### Testing music in a QEMU VM instance

These play music in FLOPOS and check what comes out. All but the last are in `test/audiotest/`.

#### Example: the music bar

This plays three minutes of FLAC off a CD, and checks the length, time and jumps the HUD shows.\
The image is a [test build](#test-builds), and its path must be the full one, so `$PWD` goes in front:

```sh
POSTEST_IMAGE="$PWD/build/testbuild/dist/flopos.img" test/audiotest/postest.py flac
```

#### Example: an mp3 from start to finish

This makes an ordinary 320 kbps mp3, plays it off a CD, and prints the rate the sound card was set to:

```sh
ODDMP3_IMAGE=build/testbuild/dist/flopos.img test/audiotest/oddmp3.py --make --qemu base
```

#### Scripts

| Script | What it checks |
|---|---|
| [postest.py](../../test/audiotest/postest.py) `FORMAT` | Plays every kind of music off a CD and checks the HUD's music bar:<br>the length, the time going on, the jumps. `FORMAT` picks one kind.<br>The image is named as in the example. Needs a test build. |
| [oddmp3.py](../../test/audiotest/oddmp3.py) `--qemu NAME` | Plays each odd mp3 and says the rate the card was set to. `NAME` picks one.<br>The image is named as in the example. Needs a test build. |
| [m4along.py](../../test/audiotest/m4along.py) | Plays a three-hour M4A off a card, past two hours and to its end. Needs a test build. |
| [heard.py](../../test/audiotest/heard.py) `SOUND FILE` | Checks the bench's `sound.wav` (`SOUND`) against the file that was played. |
| [findsong.py](../../test/bench/findsong.py) `SOUND SONG` | Finds a tracker song in the bench's `sound.wav`.<br>`SONG` is the same song played on your PC by [render.c](../../test/audiotest/render.c). |

### Testing maelcum without a recorder

A test build keeps the sound maelcum plays, and plays it back when maelcum listens.\
That is about a minute of tape in the laptop's 32 MB.

1. Make a [test build](#test-builds).
2. Save to the pretend tape and load from it:

   ```sh
   test/bench/bench.py build/testbuild/dist/flopos.img build/testbuild/out \
     'type:maelcum save\n' 'key:ret=>\[tape\] saved files 3' 'key:esc' 'key:esc' \
     'type:maelcum load\n=>\[tape\] same STATE.BIN'
   ```

3. For hours of tape, enough for a 1 MB file, add `--mem 256`.\
   The step `until:saved files:4000` then waits for the save, 4,000 seconds at most.

## Testing on the Toshiba laptop itself

QEMU can't emulate the PC Card slots, the 3Com card or the 65550 video chip,\
and its sound is not the laptop's. So those must be tested on the actual laptop.\
Everything else is tested in QEMU first.

### The laptop's tools

These are all located in `tools/laptop/`. They work over the serial line, so `make wire` must be running.

| Tool | What it does |
|---|---|
| [wire.py](../../tools/laptop/wire.py) | Is the serial line itself (`make wire`).<br>Each session gets its own log. See [The serial line](#the-serial-line). |
| [push.py](../../tools/laptop/push.py) | Sends a new build over the wire instead of a new floppy.<br>Only the sectors that changed go. |
| [rig.py](../../tools/laptop/rig.py) | Types to the laptop, reads what it says,<br>and records its sound from your PC's Line In. |
| [view.py](../../tools/laptop/view.py) | Shows the wire for a person to watch. |
| [round.sh](../../tools/laptop/round.sh) | Holds the pieces of a test round, for a round script to use:<br>back to the prompt, push a build, type a command, record, play a song off the CD. |
| [holds.sh](../../tools/laptop/holds.sh) | Counts how often the resting sound card whistles. |
| [rms.py](../../tools/laptop/sound/rms.py) · [seg.py](../../tools/laptop/sound/seg.py) | Measure the level of a line-in recording. |
| [spec.py](../../tools/laptop/sound/spec.py) · [peaks.py](../../tools/laptop/sound/peaks.py) · [tone.py](../../tools/laptop/sound/tone.py) | Find the tones in a line-in recording. |
| [clicks.py](../../tools/laptop/sound/clicks.py) | Finds the clicks in a line-in recording. |
