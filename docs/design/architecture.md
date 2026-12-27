# How it works

## The laptop

FLOPOS was made for one machine: a Toshiba Satellite Pro 430CDT from 1996.

### Parts

| Part | What is in it | Driver |
|---|---|---|
| Processor | Intel Pentium, 120 MHz, no MMX | |
| Memory | 32 MB | |
| Screen | 11.3" TFT, 800×600 | |
| Video | Chips & Technologies 65550, 2 MB | [vga.c](../../src/kernel/vga.c), [vbe.c](../../src/kernel/vbe.c) |
| Recorded sound | ESS 688 AudioDrive, for music files, CDs and radio | [audio.c](../../src/kernel/audio.c) |
| FM music | Yamaha YMF262 (OPL3) | [sound.c](../../src/kernel/sound.c) |
| Keyboard | Built in | [kbd.c](../../src/kernel/kbd.c) |
| Pointing stick | AccuPoint | Not used |
| Floppy | 1.44 MB, external, on a port of its own | [fdc.c](../../src/kernel/fdc.c) |
| Hard disk | IDE. Mine is a CompactFlash card in an adapter. | [ata.c](../../src/kernel/ata.c) |
| CD drive | Slim TEAC, IDE | [ata.c](../../src/kernel/ata.c) |
| Network | 3Com 3C589D, a PC Card, 10BASE-T | [el3.c](../../src/kernel/el3.c) |

### Ports

| Port | What it is | Driver |
|---|---|---|
| PC Card slots | PCMCIA 2.01, 16-bit: two Type II cards or one Type III | [pcic.c](../../src/kernel/pcic.c) |
| Serial | 9-pin, COM1, 16550 compatible | [serial.c](../../src/kernel/serial.c) |
| Sound | Headphones, microphone and line-in, 3.5 mm | [audio.c](../../src/kernel/audio.c) |
| PS/2 | One, for a keyboard or a mouse | No mouse driver |
| Parallel | 25-pin, ECP | Not used |
| Infrared | IrDA 1.0, 115.2 kbps | Not used |
| Monitor | VGA, 15-pin | Not used |

## How it fits together

One kernel runs the machine: the screen, keyboard, sound, disks, network and encryption.\
Three things run outside it, each walled off in memory of its own:

| Walled off | What it does |
|---|---|
| Apps | browzer, scribe and the others. Only one is open at a time, and it is loaded when you open it. |
| The music player | Keeps the music playing while you open, use and close apps. |
| The script room | Runs JavaScript for browzer, and can talk to nothing else. |

They must ask the kernel for everything they need. One that breaks is closed, and FLOPOS carries on.\
Read more in [making-apps.md](../development/making-apps.md#the-wall).

The drivers are part of the kernel: their code is in `src/kernel/`, and on the floppy they are in `KERNEL.BIN`.\
Once FLOPOS has started, it only uses the laptop's BIOS to set the video mode, read the battery,\
switch off, and reach the floppy if its own driver fails.

## The floppy image

![The files on the FLOPOS 2.0 floppy, drawn sector by sector](../images/floppy-map.png)

The 2.0 floppy: One square is one sector, 512 bytes.\
`python3 tools/docs/floppymap.py` draws it again from `dist/flopos.img`.

### Files on the floppy

| File | What it is |
|---|---|
| `SAFFRAN.PIX`<br>`KERNEL.BIN` | The boot picture and the system.<br>Each is in one unbroken run of sectors whose position is written into the boot sector. |
| `OZZY.PIX` | Ozzy, shown on `bye` and `reboot`. |
| `PLAYER.BIN` | The music player behind the inventory, the HUD and songs browzer downloads.<br>Live radio in browzer plays without it. |
| `*.APP` | The programs: browzer, decreasemehere, inventory, maelcum, owl, scribe and stereo. |
| `ROOM.BIN` | The memory-isolated JavaScript engine used by browzer. |
| `WIZARD.WIZ` | The wizard's soul (model). |
| `ROOTS.DAT` | The trusted authorities, with Mozilla's date and name limits.<br>Remade at every release by [mkroots.py](../../tools/build/mkroots.py) from Mozilla's own files. |
| `WITHDRAW.DAT` | The authority certificates Mozilla has withdrawn, as fingerprints.<br>Made together with `ROOTS.DAT`. |
| `JOURNAL.TXT`<br>`STATE.BIN`<br>`BOOKMARK.TXT`<br>`SITES.TXT`<br>`OWL.TXT` | The journal: what was written down, and the words FLOPOS did not know.<br>The settings, and how many times FLOPOS has started.<br>browzer's bookmarks.<br>The sites browzer may run scripts on.<br>Where each book was left in owl, and its bookmark.<br>Each is made at full size, so FLOPOS writes it in place. |
| `INVENTORY` | The user's folder, empty in a new image. |
| `HELP.TXT` | What `WORD help` shows, from `data/help.txt`. |
| `GIBSON.RAW`<br>`HUDON.RAW`, `HUDOFF.RAW` | The key hit and the HUD's chimes. |
| `KERNEL.SYM` | The kernel's function names, for the HUD. |

## Hardware: A deeper look at the specs

### The chips

| Part | Details |
|---|---|
| Video modes | VESA 2.0. FLOPOS uses mode 103: 800×600 in 256 colours, the panel's own size.<br>If that fails, it uses plain VGA at 320×200.<br>The card also has 640×400 (mode 100), 640×480 (101) and 1024×768 (105). |
| Video memory | One flat piece at 0x7000000. FLOPOS draws every pixel itself. |
| Colours | The panel shows six bits each of red, green and blue. |
| The `wide` command | Stretches 320×200 over the panel through the 65550's own registers.<br>They sit behind ports 0x3D0 and 0x3D1. Any mode change through the BIOS resets them. |
| ESS 688 | 16-bit stereo at 44,192 samples a second, by DMA on channel 1.<br>Its crystal can't make exactly 44,100, so FLOPOS converts the sound to fit. |
| Yamaha YMF262 | Answers at port 0x388. |
| Floppy controller | Has no buffer (FIFO) of its own. |
| PC Card controller | Works like an Intel 82365SL, at port 0x3E0. |

### Quirks

| Quirk | What FLOPOS does |
|---|---|
| Asked for the memory size (`INT 15h`, `AX=E801`),<br>the BIOS reports success and a size of zero. | Takes zero as no answer, and asks in an older way (`AH=88h`). |
| The BIOS needs the interrupt controllers and<br>the timer set its own way. Otherwise the clock stops. | Hands them over before each BIOS call and takes them back after.<br>Every call goes through [bioscall.c](../../src/kernel/bioscall.c). |
| The BIOS stops everything while it reads<br>the floppy, up to 0.4 seconds at a time. | Uses its own floppy driver, so the music keeps playing. |

## Read more

| Page | What it covers |
|---|---|
| [building.md](../development/building.md) | Building the image, and what is in each folder of the project. |
| [making-apps.md](../development/making-apps.md) | Writing an app, and what the wall lets it do. |
| [protections.md](protections.md) | The encryption, the wall, and what else keeps FLOPOS safe. |
| [references.md](../project/references.md) | The standards and datasheets FLOPOS was written from, and the files that follow them. |
