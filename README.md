# FLOPOS

The Cyberdelic OS that fits on a 1.44MB floppy. Built with AI and rigorously tested on a Toshiba Satellite Pro 430CDT by me, a [real mensch](https://machinemonarch.com).

<p align="center">
  <img src="docs/images/floppy-disk.png" alt="The FLOPOS 2.0 floppy disk, Disk 1 of 1" width="360">
</p>

## What it runs on

It should run on any 1990s PC with at least a 120 MHz Pentium CPU and 32 MB of RAM. The entire OS fits on a 1.44 MB (MF2HD) floppy disk and can be installed to the local hard drive.

Getting online needs a 3Com 3C589 PC Card on a real PC, or an NE2000 network card in QEMU.

## Philosophy

* **The constraints are the point.** One floppy, one 1996 laptop. No outside machine does FLOPOS's computing for it.
* **Clean provenance.** Rendered from scratch against published standards, which the [references](docs/project/references.md) credit. No code from any GNU/Linux project, and nothing proprietary. Where a standard explicitly calls for another project's code, FLOPOS follows it. Whatever comes from other open-source projects is [credited](licenses/THIRD-PARTY.txt), with its licence.
* **JavaScript only where allowed, and walled off.** None runs until you allow a site. Then it runs in an isolated JavaScript engine room, and every request it makes goes through one door browzer checks.
* **Ask before anything risky.** Features that open the machine to the outside world are discussed first.
* **The nice things are the default.** You shouldn't need a command to get the good version.
* **Never freeze.** A feature may arrive rough; the machine may not hang.
* **Everything it keeps is readable anywhere.** A normal DOS disk, plain-text journal, Markdown documents. The exception is what you choose to encrypt.
* **Every release is numbered, kept and described** in [CHANGELOG.md](CHANGELOG.md).

## Why

FLOPOS is as much an experiment as an art project.

The intention is to bridge 30-year-old vintage computers with modern technology, push the limits of what old hardware can run and see what modern AI is capable of building in the process.

The requested features are based on my experience working as an infrastructure engineer within tech. Not a single line of code was written by hand. Everything was requested in human written language. Mainly English.

## Screenshots

Click one to see it in full size.

| [![Saffran the cat behind the boot lines](docs/images/saffran-small.png)](docs/images/saffran.png)<br>Saffran on the boot screen | [![The wizard asleep above his riddle](docs/images/wizard-small.png)](docs/images/wizard.png)<br>The wizard and his riddle | [![A few commands and their answers](docs/images/terminal-small.png)](docs/images/terminal.png)<br>The terminal, once inside |
|:---:|:---:|:---:|
| [![Wikipedia's page about the floppy disk, with its pictures](docs/images/browzer-small.png)](docs/images/browzer-wikipedia.png)<br>**browzer: the web browser** | [![An angry letter in scribe](docs/images/scribe-small.png)](docs/images/scribe.png)<br>**scribe: the text editor** | [![A list of files in the inventory](docs/images/inventory-small.png)](docs/images/inventory.png)<br>**inventory: holds your files** |
| [![A page with a cat asleep on a basket](docs/images/owl-small.png)](docs/images/owl.png)<br>**owl: a PDF/EPUB reader** | [![A cassette read back, ready to restore](docs/images/maelcum-small.png)](docs/images/maelcum-read.png)<br>**maelcum: Read/Write data to cassettes** | [![The HUD rolled down over a web page](docs/images/hud-small.png)](docs/images/hud.png)<br>**The HUD** |

## Disclaimer

FLOPOS is not meant to be your daily-driver operating system. It is designed [with security in mind](docs/design/protections.md), but its code has not been thoroughly audited, and it comes with no warranty. The full legal text is in the [MIT License](LICENSE).

## What can it do?

| Feature | What it does |
|---|---|
| **Everything is its own** | The boot sector, the kernel, the drivers, the network stack and the encryption<br>are all rendered from scratch.<br>Where a routine follows another project's, it is [credited](licenses/THIRD-PARTY.txt).<br><br>[![A map of the floppy, every file in its own colour](docs/images/feature-own.png)](docs/images/floppy-map.png) |
| **Post-quantum encryption** | Secure websites open over TLS 1.3 with post-quantum key exchange, wherever the site<br>supports it. That's Post-Quantum Cryptography on a 120 MHz CPU! And it [works](docs/design/protections.md#post-quantum-key-exchange).<br><br>[![Cloudflare's test page saying the connection is post-quantum secure](docs/images/feature-post-quantum.png)](docs/images/browzer-post-quantum.png) |
| **JavaScript** | Web pages' scripts run in FLOPOS's own engine, [walled](docs/design/protections.md#the-wall-memory-protection) off from everything else<br>and only on the sites you allow.<br><br>[![The Mandelbrot set, drawn by a web page's script](docs/images/feature-javascript.png)](docs/images/browzer-javascript.png) |
| **A TLM on the floppy** | [The wizard](docs/development/training-the-wizard.md) who guards the shell is a Tiny Language Model that runs on the laptop itself.<br>Type a command that doesn't exist, and he will guide you with his finite wisdom.<br><br>[![The wizard answering four questions](docs/images/feature-wizard.png)](docs/images/wizard-answers.png) |
| **Web radio and music** | It plays MP3, AAC, Ogg Vorbis, Opus, FLAC, tracker songs and music CDs.<br><br>[![A radio station playing in browzer](docs/images/feature-radio.png)](docs/images/browzer-radio-bulgaria.png) |
| **Cassette backups** | Your files become sound on an ordinary audio cassette, encrypted if you like.<br><br>[![maelcum ready to write a tape](docs/images/feature-cassette.png)](docs/images/maelcum-write.png) |
| **Memory protection** | Every app runs behind a [wall](docs/design/protections.md#the-wall-memory-protection). One that crashes is closed, and FLOPOS carries on.<br><br>[![An app closed for reaching outside its own memory](docs/images/feature-wall.png)](docs/images/wall.png) |
| **Nineteen keyboards** | From **Swedish** to **Japanese** and **Korean**, with **Hebrew** and even **Yiddish**(!) written right to left.<br><br>[![The list of keyboards with their flags](docs/images/feature-keyboards.png)](docs/images/commands-keyboards.png) |
| **A HUD** | Press `Ctrl-Shift-F10` anywhere to see how hard the 'puterz brain is **'Thunking**,<br>and how much it is **'Membering**.<br><br>[![The HUD's brain and meters](docs/images/feature-hud.png)](docs/images/hud.png) |
| **Generated music** | C-rendered tunez. |
| **A wireframe banana** | It tumbles in the upper right corner, for good morale.<br><br>[![The banana](docs/images/feature-banana.png)](docs/images/wizard.png) |

### Apps to help you out

| App | What it is |
|---|---|
| [browzer](docs/user-guide/browzer.md) | A web browser with pictures, tabs and bookmarks. It plays online web radio across many streaming<br>formats, and runs JavaScript only on the sites you allow. |
| [scribe](docs/user-guide/scribe.md) | A word processor which can save files to the floppy. Document your experience. |
| [maelcum](docs/user-guide/maelcum.md) | The coolest data cassette backup program you've ever used. (Probably the only one you've ever used.)<br>Inspired by a former spaceship pilot in William Gibson's Neuromancer, Maelcum transports your data<br>between cyberdelia and the ferro-oxide realms of your backup tape. |
| [inventory](docs/user-guide/inventory.md) | Where your persistent data goes. It copies files between the floppy and the hard disk, reads CDs, and plays<br>your music, music CDs included. |
| [owl](docs/user-guide/owl.md) | A book reader for EPUB, PDF and text files. |
| [decreasemehere](docs/user-guide/decreasemehere.md) | Puts FLOPOS on a hard disk or a CF card, so it starts without the floppy.<br>It speaks in a mix of Nollywood, viral skits and slang. |

## Quick start

### What you need

- The newest `flopos-X.Y.Z.zip` from the [Releases](../../releases) page. Unzip it: the floppy image, `flopos-X.Y.Z.img`, is inside. Use its real name in the commands below.
- A 3.5" high-density floppy (1.44 MB).
- A floppy drive for your PC. So far only a USB one has been used. A built-in one should work the same way.

**Everything on the floppy will be erased.** If it holds an older FLOPOS, copy its `INVENTORY` folder to your computer first, because your files are in there.

### Write the floppy on Linux

1. Put the floppy in the drive, open a terminal in the folder with the image, and list your disks:

   ```sh
   lsblk
   ```

   The floppy is the one of 1.4M. A USB drive has a name like `sde`, a built-in one is `fd0`.
   If your desktop has opened the floppy, unmount it.

2. Write the image, with the name you found in place of `sdX`:

   ```sh
   sudo dd if=flopos-X.Y.Z.img of=/dev/sdX bs=36k conv=fsync
   ```

   **Check the name twice: `dd` overwrites whatever you name, hard disks included.**

3. Compare the floppy with the image:

   ```sh
   sudo cmp flopos-X.Y.Z.img /dev/sdX
   ```

   No answer means that every byte is right. If it reports a difference, try another floppy.

### Write the floppy with FLOPOS's own script

This way is for Linux too. The script finds the floppy by itself, refuses to write to anything that isn't a 1.44 MB floppy, and carries your files and settings over from an older FLOPOS.

1. Install what it needs, on Debian or Ubuntu:

   ```sh
   sudo apt install git mtools xxd
   ```

2. Clone the repository into the folder with the image:

   ```sh
   git clone https://github.com/machinemonarch/flopos
   ```

3. Put the floppy in the drive and start the script:

   ```sh
   flopos/tools/floppy/writefloppy.sh --image flopos-X.Y.Z.img
   ```

4. Type `yes` when it asks, and your password if it needs it. It writes the floppy, then reads it back and checks every byte.

### Write the floppy on a Mac

1. Put the floppy in the drive, open Terminal in the folder with the image, and list your disks:

   ```sh
   diskutil list
   ```

   The floppy is the external one of 1.5 MB, with a name like `disk4`.

2. Unmount it and write the image, with your floppy's number in place of `N`:

   ```sh
   diskutil unmountDisk /dev/diskN
   sudo dd if=flopos-X.Y.Z.img of=/dev/rdiskN bs=36k
   ```

   **Check the number twice: `dd` overwrites whatever you name, hard disks included.**

3. When `dd` says that 1474560 bytes were transferred, take the floppy out:

   ```sh
   diskutil eject /dev/diskN
   ```

### Write the floppy on Windows

1. Download [Rawrite32](https://www.netbsd.org/~martin/rawrite32/) and start it. It needs Windows 10 or later. If Windows asks for administrator access, say yes.
2. Put the floppy in the drive. Click **Open...** and choose the image. If it isn't listed, set the file type to **All files**.
3. Choose the floppy drive under **Target**, usually A:, and click **Write to disk...**

### Start the laptop

1. Put the floppy in the laptop and switch it on.
2. Answer the wizard.

If the laptop starts something else, **set it to boot from the floppy drive in its BIOS setup.**

### Try it without the laptop

FLOPOS also runs in QEMU, a virtual machine. These steps are for Linux.

1. Install QEMU, on Debian or Ubuntu:

   ```sh
   sudo apt install qemu-system-x86
   ```

2. Start FLOPOS from the folder with the image:

   ```sh
   qemu-system-i386 \
     -machine pc,pcspk-audiodev=snd1 \
     -cpu pentium \
     -m 32 \
     -icount shift=4,sleep=on,align=on \
     -drive file=flopos-X.Y.Z.img,if=floppy,format=raw,snapshot=on \
     -boot a \
     -vga std \
     -audiodev pa,id=snd1 \
     -device sb16,audiodev=snd1 \
     -device adlib,audiodev=snd1 \
     -netdev user,id=n0 \
     -device ne2k_isa,netdev=n0,iobase=0x300,irq=9
   ```

3. Answer the wizard in the window that opens.

What you save in it is gone when you close the window. Remove `,snapshot=on` to keep it in the image.

If there is no sound, or you are on a Mac or Windows, the [Testing](docs/development/testing.md#sound-on-your-computer) page lists the other sound settings.

### Build it yourself

Details in [Building](docs/development/building.md).

## Documentation

### Using it

| Page | What it covers |
|---|---|
| [Getting started](docs/development/building.md) | Putting it on a floppy. |
| [Commands](docs/user-guide/commands.md) | Every word it knows, and the keys at the prompt and on the keyboards. |
| [browzer](docs/user-guide/browzer.md) | The web browser: keys, music and radio, forms, and pages' styles and scripts. |
| [scribe](docs/user-guide/scribe.md) | The word processor and its Markdown view. |
| [inventory](docs/user-guide/inventory.md) | Your files and folders, copying them, music and CDs. |
| [maelcum](docs/user-guide/maelcum.md) | Your files on an audio cassette. |
| [owl](docs/user-guide/owl.md) | The book reader, for EPUB, PDF and text files. |
| [decreasemehere](docs/user-guide/decreasemehere.md) | Putting FLOPOS on a hard disk. |
| [The HUD](docs/user-guide/hud.md) | The panel over everything, and the music keys. |
| [The network](docs/user-guide/network.md) | The network menu, `ip` and `ping`. |
| [The time](docs/user-guide/time.md) | The clock, time zones and signed time. |

### Working on it

| Page | What it covers |
|---|---|
| [Building](docs/development/building.md) | The tools, the project's files and the floppy image. |
| [Testing](docs/development/testing.md) | The emulator, the tests, and testing on the real laptop. |
| [Making apps](docs/development/making-apps.md) | Programs that live on the floppy beside the system. |
| [Releasing](docs/development/releasing.md) | Version numbers, the changelog, making a release. |
| [Training the wizard](docs/development/training-the-wizard.md) | How his TLM is taught. |

### System Design

| Page | What it covers |
|---|---|
| [Architecture](docs/design/architecture.md) | The laptop's hardware, how FLOPOS fits together, and what is on the floppy. |
| [Protections](docs/design/protections.md) | The encryption, the wall, and what else keeps FLOPOS safe. |

### The project

| Page | What it covers |
|---|---|
| [Roadmap](docs/project/roadmap.md) | Ideas waiting their turn. |
| [References](docs/project/references.md) | Standards, datasheets, tools and inspiration. |
| [CHANGELOG.md](CHANGELOG.md) | What changed in each release. |
| [SECURITY.md](SECURITY.md) | Reporting a security problem. |
| [CONTRIBUTING.md](CONTRIBUTING.md) | Taking part, and the rules FLOPOS is built by. |

## Provenance

Rendered from scratch against published standards and the publicly documented PC interfaces. See [References](docs/project/references.md). The tables and routines that come from other open-source projects are listed with their licences in [THIRD-PARTY.txt](licenses/THIRD-PARTY.txt).

All product names, brands and trademarks mentioned here and in the documentation (Toshiba, Satellite Pro, Sound Blaster, Pentium and the rest) are the property of their respective owners. FLOPOS is not affiliated with or endorsed by any of them.

No copyrighted material is included without permission.

## Licence

Everything, the code, the documentation and the pictures of Saffran and Ozzy the cats, is under the [MIT License](LICENSE). The tables that came from other projects keep their own licences, listed in [licenses/THIRD-PARTY.txt](licenses/THIRD-PARTY.txt).

Created and directed by [Max](https://machinemonarch.com) with code rendered using Claude.
