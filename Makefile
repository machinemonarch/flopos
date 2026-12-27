# =============================================================================
#  FLOPOS -- a bootable 1.44MB psychedelic live environment
#
#    make            build dist/flopos.img
#    make run        boot it in QEMU with a window (MEM=32 AUDIO=alsa: its
#                    megabytes of memory, and QEMU's name for the sound system)
#    make shot       boot headless and grab PNG frames into build/shots/
#    make write DEV=/dev/sdX    write the image to a real floppy
#    make wire       talk to the laptop over serial (logs/serial-DATE-TIME.log)
# =============================================================================

CC      := gcc
AS      := as
LD      := ld
PYTHON  := python3

CFLAGS  := -m32 -std=gnu99 -ffreestanding -nostdlib -nostdinc \
           -fno-pie -fno-pic -fno-builtin -fno-common \
           -O2 -march=i386 -mtune=pentium \
           -mno-mmx -mno-sse -mno-sse2 -mno-80387 -msoft-float \
           -fno-asynchronous-unwind-tables -fno-unwind-tables \
           -fstack-protector-strong -mstack-protector-guard=global -fomit-frame-pointer \
           -fno-tree-loop-distribute-patterns \
           -Wall -Wextra -Wno-unused-parameter -Wno-array-bounds -Isrc/kernel \
           $(EXTRA_CFLAGS)
# -Wno-array-bounds: the boot info block genuinely lives at fixed low
# addresses, and gcc reads any absolute dereference as an array at zero.

# The kernel alone: every function in a section of its own, and the link
# drops the sections nothing reaches (linker.ld keeps what is reached only
# by place: the front part).  Not the apps, the script room or the player.
KSECT   := -ffunction-sections
KGC     := --gc-sections

ASFLAGS := --32
ASFLAGS += $(if $(filter -DFLOPOS_AB -DFLOPOS_TEST,$(EXTRA_CFLAGS)),--defsym FLOPOS_DIAG=1)   # test and A/B builds only

# Everything compiled goes in build/ (the tests' too, one folder per test);
# dist/ holds only the finished floppy image.
BUILD   := build
DIST    := dist
OBJDIR  := $(BUILD)/obj

# The source is under src/: boot/, src/kernel/, src/room/ and src/apps/.  What a tool
# makes (tools/build) is in a gen/ folder beside the code it belongs to.
CSRC    := $(wildcard src/kernel/*.c)
GSRC    := $(wildcard src/kernel/gen/*.c)
ASRC    := src/kernel/start.S src/kernel/isr.S src/kernel/bios.S src/kernel/rerate_dot.S
COBJ    := $(patsubst src/kernel/%.c,$(OBJDIR)/%.o,$(CSRC)) $(patsubst src/kernel/gen/%.c,$(OBJDIR)/%.o,$(GSRC))
AOBJ    := $(patsubst src/kernel/%.S,$(OBJDIR)/%.o,$(ASRC))
KHDRS   := $(wildcard src/kernel/*.h src/kernel/gen/*.h)

# start.o must come first: it owns physical 0x10000.
KOBJ    := $(OBJDIR)/start.o $(OBJDIR)/isr.o $(OBJDIR)/bios.o $(COBJ) $(OBJDIR)/rerate_dot.o $(OBJDIR)/bootinflate.o

IMG     := $(DIST)/flopos.img

# Apps: every folder under src/apps/ is one (but sdk/, what every app is
# built with, and lib/, code they share), built into its own file and put
# on the floppy beside the kernel.  They share the kernel's compiler flags
# but none of its code -- only src/apps/sdk/app.h.
SDK       := src/apps/sdk
APPNAMES  := $(filter-out lib sdk,$(patsubst src/apps/%/,%,$(wildcard src/apps/*/)))
APPFILES  := $(patsubst %,$(BUILD)/apps/%.app,$(APPNAMES))
APPCFLAGS := $(filter-out -Isrc/kernel,$(CFLAGS)) -I$(SDK)
# browzer plays songs and mp3s, which want the Pentium's FPU; nothing in the
# kernel uses it, so an app has it to itself.
APPFLAGS_browzer := -m80387 -mhard-float
# DECREASEMEHERE carries FLOPOS's boot sector for a hard disk and the MBR
# in front of it (src/boot/hdboot.S, mbr.S), as built.
APPFLAGS_decreasemehere := -DBLOBS='"$(BUILD)/"'

# Libraries apps share: src/apps/lib/<name>/, built into each app that lists
# it.  audio turns songs into samples, for browzer and whatever plays sound
# next.
APPLIBS_browzer := audio bits dsp html names drives jpeg png gif webp raster
APPLIBS_inventory := names drives
APPLIBS_maelcum := tape
APPLIBS_owl := html pdf pdfdraw raster jpeg png drives textfile
APPLIBS_scribe := textfile
# Libraries built small (-Os), each file apart, for an app that waits on
# them less than it carries them: the PDF reader is 52 KB so, 71 at -O2.
# pdfdraw, raster and jpeg choose for themselves, file by file (their
# pragmas): small, but the per-pixel work fast.
APPSMALL_owl := pdf
# browzer's pictures are small: the JPEG reader and the SVG filler built small there.
APPSMALL_browzer := jpeg raster
# Of a library, only these files where an app wants no more of it:
# browzer draws SVG pictures with raster's filler and lines, not its fonts.
APPPICK_browzer_raster := fill stroke
libc = $(if $(APPPICK_$(1)_$(2)),$(patsubst %,src/apps/lib/$(2)/%.c,$(APPPICK_$(1)_$(2))),$(wildcard src/apps/lib/$(2)/*.c))

.PHONY: all clean run shot write wire size release
all: $(IMG)

$(OBJDIR):
	@mkdir -p $(OBJDIR)

# Every object is rebuilt when a header changes: a table such as the apps'
# (src/apps/sdk/app.h) is laid out in more than one file, and a stale one misleads.
$(OBJDIR)/%.o: src/kernel/%.c $(KHDRS) $(SDK)/app.h | $(OBJDIR)
	$(CC) $(CFLAGS) $(KSECT) -c $< -o $@
# The file code waits on the disk, never on the processor: built small,
# it made room for FAT32 under the kernel's 448 KB.
$(OBJDIR)/fs.o: CFLAGS += -Os
# A second copy of the unpacker, kept in the kernel's front part (linker.ld)
# for start.S to unpack the rest with before any of it is in place: no
# stack canary (its guard is in the part not yet unpacked).
$(OBJDIR)/bootinflate.o: src/kernel/inflate.c $(KHDRS) | $(OBJDIR)
	$(CC) $(CFLAGS) -fno-stack-protector -DBOOT_INFLATE -c $< -o $@.tmp
	objcopy --redefine-sym inflate_zlib=boot_inflate --redefine-sym inflate_jumps=boot_inflate_jumps --rename-section .text=.lowtext \
	        --rename-section .rodata=.lowdata --rename-section .data=.lowdata --rename-section .bss=.lowbss $@.tmp $@
	@rm -f $@.tmp
	@objdump -h $@ | awk '$$2 ~ /^\./ && $$2 !~ /^\.low|^\.comment|^\.note/ { print "bootinflate.o has a section that would not be in the front part: " $$2; bad = 1 } END { exit bad }'
	@! nm -u $@ | grep -q . || (echo "bootinflate.o calls out of the front part:"; nm -u $@; exit 1)
$(OBJDIR)/%.o: src/kernel/gen/%.c $(KHDRS) | $(OBJDIR)
	$(CC) $(CFLAGS) $(KSECT) -c $< -o $@

# The wizard's talk and the ESS's rate correction are sums in floating
# point: the kernel files that use the FPU (wizsay.c, rerate.c).
$(OBJDIR)/wizsay.o: CFLAGS += -m80387 -mhard-float
$(OBJDIR)/rerate.o: CFLAGS += -m80387 -mhard-float
$(OBJDIR)/ata.o: CFLAGS += -Os           # its time is spent waiting on the ports: small costs nothing there
$(OBJDIR)/pull.o $(OBJDIR)/selftest.o $(OBJDIR)/hdinst.o $(OBJDIR)/disasm.o: CFLAGS += -Os   # test tools, the hard disk calls, the HUD's few lines of code: size, not speed
$(OBJDIR)/fdc.o $(OBJDIR)/disk.o $(OBJDIR)/iso.o: CFLAGS += -Os   # and these on the disks, and the CD's files
# The prompt's words (each runs once, typed), the network and clock menus
# (a key at a time; the terminal draws them) and the saved settings (the
# floppy is the wait): size, not speed.
$(OBJDIR)/shell.o $(OBJDIR)/netui.o $(OBJDIR)/clockui.o $(OBJDIR)/store.o: CFLAGS += -Os
# Asking the time servers and reading or setting the clock chip: the wait
# is the network or the chip's ports.
$(OBJDIR)/nts.o $(OBJDIR)/rtc.o: CFLAGS += -Os

$(OBJDIR)/%.o: src/kernel/%.S | $(OBJDIR)
	$(AS) $(ASFLAGS) $< -o $@

$(BUILD)/boot.bin: src/boot/boot.S | $(OBJDIR)
	$(AS) $(ASFLAGS) $< -o $(OBJDIR)/boot.o
	$(LD) -m elf_i386 --section-start=.boot=0x7c00 --oformat binary \
	      $(OBJDIR)/boot.o -o $@
	@test $$(stat -c%s $@) -eq 512 || (echo "boot sector is not 512 bytes"; exit 1)

# What DECREASEMEHERE writes to a hard disk, carried inside the app:
# FLOPOS's boot sector for a partition, and the MBR in front of it.
$(BUILD)/hdboot.bin: src/boot/hdboot.S | $(OBJDIR)
	$(AS) $(ASFLAGS) $< -o $(OBJDIR)/hdboot.o
	$(LD) -m elf_i386 --section-start=.boot=0x7c00 --oformat binary \
	      $(OBJDIR)/hdboot.o -o $@
	@test $$(stat -c%s $@) -eq 512 || (echo "hard disk boot sector is not 512 bytes"; exit 1)

$(BUILD)/mbr.bin: src/boot/mbr.S | $(OBJDIR)
	$(AS) $(ASFLAGS) $< -o $(OBJDIR)/mbr.o
	$(LD) -m elf_i386 --section-start=.mbr=0x600 --oformat binary \
	      $(OBJDIR)/mbr.o -o $@
	@test $$(stat -c%s $@) -eq 446 || (echo "MBR code is not 446 bytes"; exit 1)
$(BUILD)/apps/decreasemehere.app: $(BUILD)/hdboot.bin $(BUILD)/mbr.bin

# The kernel is linked once, as ELF: only there does the linker leave out
# what nothing reaches (KGC; each kernel function is a section of its own
# for it, KSECT).  KERNEL.BIN is that link's bytes, and KERNEL.SYM (the
# HUD's names) is read from the same file, so names and addresses agree.
$(BUILD)/kernel.elf: $(KOBJ) src/kernel/linker.ld
	$(LD) -m elf_i386 -T src/kernel/linker.ld --oformat elf32-i386 $(KGC) -o $@ $(KOBJ) --no-warn-rwx-segments -z noexecstack

$(BUILD)/kernel.bin: $(BUILD)/kernel.elf
	objcopy -O binary $< $@
	@echo "   kernel.bin: $$(stat -c%s $@) bytes"

$(BUILD)/kernel.sym: $(BUILD)/kernel.elf tools/build/mksym.py
	$(PYTHON) tools/build/mksym.py $< $@

.SECONDEXPANSION:
$(BUILD)/apps/%.app: $$(wildcard src/apps/%/*.c) $$(wildcard src/apps/%/*.h) \
                     $$(foreach l,$$(APPLIBS_$$*),$$(wildcard src/apps/lib/$$(l)/*.[ch] src/apps/lib/$$(l)/gen/*.h)) \
                     $(SDK)/crt.c $(SDK)/app.h $(SDK)/gen/app_glyphs.h $(SDK)/app.ld
	@mkdir -p $(BUILD)/apps
	$(foreach l,$(APPSMALL_$*),$(foreach f,$(call libc,$*,$(l)),\
	    $(CC) $(APPCFLAGS) $(APPFLAGS_$*) -Os $(foreach k,$(APPLIBS_$*),-Isrc/apps/lib/$(k)) -c $(f) -o $(BUILD)/apps/$*-$(l)-$(notdir $(f:.c=.o)) &&)) true
	$(CC) $(APPCFLAGS) $(APPFLAGS_$*) $(foreach l,$(APPLIBS_$*),-Isrc/apps/lib/$(l)) \
	      -DAPP_NAME='"$*"' -static -Wl,-T,$(SDK)/app.ld -Wl,--no-warn-rwx-segments -o $@ \
	      $(SDK)/crt.c $(wildcard src/apps/$*/*.c) $(foreach l,$(filter-out $(APPSMALL_$*),$(APPLIBS_$*)),$(call libc,$*,$(l))) \
	      $(foreach l,$(APPSMALL_$*),$(foreach f,$(call libc,$*,$(l)),$(BUILD)/apps/$*-$(l)-$(notdir $(f:.c=.o))))
	@echo "   $*.app: $$(stat -c%s $@) bytes"

# The script room's engine (src/room/): its own program, linked to run in
# the room's memory, never an app (there is no word that starts it).
# Built for the floppy's room: no padding to align code (it buys a Pentium
# next to nothing) except in vm.c, the interpreter's loop; and the compiler,
# run once a script, inlines nothing on its own (12 KB less, 3% slower).
ROOMSRC := $(wildcard src/room/*.c)
ROOMOBJ := $(patsubst src/room/%.c,$(BUILD)/room/%.o,$(ROOMSRC))
ROOM_NOALIGN := -fno-align-functions -fno-align-jumps -fno-align-loops -fno-align-labels
ROOMFLAGS_compile := $(ROOM_NOALIGN) -fno-inline-functions -fno-inline-small-functions
ROOMFLAGS_vm :=
$(BUILD)/room/%.o: src/room/%.c $(wildcard src/room/*.h)
	@mkdir -p $(BUILD)/room
	$(CC) $(APPCFLAGS) -m80387 -mhard-float -Isrc/room $(if $(filter undefined,$(origin ROOMFLAGS_$*)),$(ROOM_NOALIGN),$(ROOMFLAGS_$*)) -c -o $@ $<
$(BUILD)/room.bin: $(ROOMOBJ) src/room/room.ld
	$(CC) $(APPCFLAGS) -static -Wl,-T,src/room/room.ld -Wl,--no-warn-rwx-segments -o $@ $(ROOMOBJ)
	@echo "   room.bin: $$(stat -c%s $@) bytes"

# The music player (src/player/): its own program in a box of its own,
# never an app.  It plays on whatever app is open (kernel/player.c).
PLAYER_LIBS := audio bits dsp
$(BUILD)/player.bin: $(wildcard src/player/*.c src/player/*.S src/player/*.h src/player/gen/*.h) src/player/player.ld \
                     $(foreach l,$(PLAYER_LIBS),$(wildcard src/apps/lib/$(l)/*.[ch] src/apps/lib/$(l)/gen/*.h)) $(SDK)/app.h
	@mkdir -p $(BUILD)
	$(CC) $(APPCFLAGS) -m80387 -mhard-float -Isrc/player $(foreach l,$(PLAYER_LIBS),-Isrc/apps/lib/$(l)) -D'VORBIS_POOL=(640u<<10)' \
	      -static -Wl,-T,src/player/player.ld -Wl,--no-warn-rwx-segments -o $@ \
	      $(wildcard src/player/*.c src/player/*.S) $(foreach l,$(PLAYER_LIBS),$(wildcard src/apps/lib/$(l)/*.c))
	@echo "   player.bin: $$(stat -c%s $@) bytes"

# Test apps (test/walltest): built like any app, never put on the floppy.
$(BUILD)/walltest/%.app: test/walltest/%.c $(SDK)/crt.c $(SDK)/app.h $(SDK)/app.ld
	@mkdir -p $(@D)
	$(CC) $(APPCFLAGS) -DAPP_NAME='"$*"' -static -Wl,-T,$(SDK)/app.ld -Wl,--no-warn-rwx-segments -o $@ $(SDK)/crt.c $<

# The script room's tests (test/roomtest): an app that drives it, and a
# room that breaks the rules on purpose.  Never put on the floppy.
$(BUILD)/roomtest/roomt.app: test/roomtest/roomt.c $(SDK)/crt.c $(SDK)/app.h $(SDK)/app.ld src/room/room.h
	@mkdir -p $(@D)
	$(CC) $(APPCFLAGS) -DAPP_NAME='"roomt"' -static -Wl,-T,$(SDK)/app.ld -Wl,--no-warn-rwx-segments -o $@ $(SDK)/crt.c $<
$(BUILD)/roomtest/rogueroom.bin: test/roomtest/rogueroom.c src/room/room.h src/room/room.ld
	@mkdir -p $(@D)
	$(CC) $(APPCFLAGS) -static -Wl,-T,src/room/room.ld -Wl,--no-warn-rwx-segments -o $@ $<

# The kernel's own unpacker (src/kernel/inflate.c) built for this PC: with
# it mkimage.py unpacks every packed file as the kernel will, jumps turned
# back and all, and makes no image unless each comes out byte for byte as
# the build made it.
$(BUILD)/unpackcheck: tools/build/unpackcheck.c src/kernel/inflate.c src/kernel/inflate.h
	@mkdir -p $(BUILD)
	$(CC) -O2 -Wall -Wextra -o $@ tools/build/unpackcheck.c

$(IMG): $(BUILD)/boot.bin $(BUILD)/kernel.bin $(BUILD)/kernel.sym $(APPFILES) $(BUILD)/room.bin $(BUILD)/player.bin $(BUILD)/unpackcheck data/saffran.pix data/ozzy.pix data/roots.dat data/withdrawn.dat data/wizard.wiz data/help.txt data/gibson.raw data/hudon.raw data/hudoff.raw tools/build/mkimage.py
	@mkdir -p $(DIST)
	$(PYTHON) tools/build/mkimage.py $(BUILD)/boot.bin $(BUILD)/kernel.bin $@ $(APPFILES)
	$(if $(WIRE),$(PYTHON) tools/build/wireon.py $@)   # WIRE=1: the wire on from the first start, for tests driven over it

size: $(BUILD)/kernel.bin
	@$(LD) -m elf_i386 -T src/kernel/linker.ld --oformat elf32-i386 $(KGC) -o /dev/null $(KOBJ) --no-warn-rwx-segments -M 2>/dev/null \
	 | grep -E "^\.(text|rodata|data|bss)|_bss|_image_end" | head -20

MEM   := 16
AUDIO := pa

run: $(IMG)
	qemu-system-i386 -machine pc -cpu pentium -m $(MEM) \
	  -drive file=$(IMG),if=floppy,format=raw -boot a \
	  -vga std -audiodev $(AUDIO),id=sp -machine pcspk-audiodev=sp

shot: $(IMG)
	$(PYTHON) test/shots.py $(IMG)

write: $(IMG)
	tools/floppy/writefloppy.sh $(DEV)

wire:
	@$(PYTHON) tools/laptop/wire.py

# Every image handed over gets its own number, its own archived copy, and
# its own notes.  Nothing is bumped or built unless CHANGELOG.md says what
# changed; the notes are stamped with the version only once the image exists.
release:
	@$(PYTHON) tools/release/changelog.py check && \
	 v=$$($(PYTHON) tools/release/release.py $(PART)) && \
	 $(MAKE) --no-print-directory clean >/dev/null && \
	 $(MAKE) --no-print-directory all && \
	 mkdir -p releases && \
	 cp $(IMG) releases/flopos-$$v.img && \
	 { cp -f $(IMG).used releases/flopos-$$v.img.used 2>/dev/null || true; } && \
	 $(PYTHON) tools/release/releasezip.py $$v && \
	 $(PYTHON) tools/release/changelog.py stamp $$v releases/flopos-$$v.txt && \
	 echo "   released flopos-$$v.zip, notes in releases/flopos-$$v.txt"

clean:
	rm -rf $(OBJDIR) $(BUILD)/apps $(BUILD)/*.bin $(BUILD)/unpackcheck $(IMG) $(IMG).used
