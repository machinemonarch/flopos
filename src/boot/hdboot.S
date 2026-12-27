/* ===========================================================================
 * FLOPOS's boot sector on a hard disk  --  512 bytes, the first sector of
 * its partition, loaded at 0000:7C00 by the MBR (mbr.S) that DECREASEMEHERE
 * writes.  The floppy's (boot.S) with four changes: the drive is the one
 * the BIOS says, a hard disk; its geometry is asked of the BIOS rather
 * than a floppy's assumed; every sector is counted from the start of the
 * partition (the BPB's hidden sectors) instead of the disk; and where the
 * two files start is a 32-bit sector number, since on a FAT32 disk they
 * can lie past the 65,536th.  DECREASEMEHERE (hdinst.c) fills in the BPB,
 * FAT12's or FAT32's, and where the two files are, in the last twelve
 * bytes before the signature.
 *
 * The floppy's notes follow.
 *
 * Job list, in order:
 *   1. sane segments + stack
 *   2. remember the BIOS boot drive (DL)
 *   3. switch to VGA mode 13h straight away, so the load is visible
 *   4. pull SAFFRAN.PIX off the disk into 8000:0000 -- his palette, then
 *      his picture -- painting him onto the screen as each chunk arrives,
 *      so he appears exactly as fast as the disk delivers him
 *   5. pull KERNEL.BIN into 1000:0000 underneath him, one track per
 *      INT 13h call, with a thin bar along the bottom for how far it has
 *      got.  The bar stops at half way: the kernel fills in the rest as
 *      it really does get ready.
 *   6. far jump into the kernel's own 16-bit stub
 *
 * Bytes 3..89 hold the BPB: FAT32's is that long, FAT12's ends at 61 and
 * leaves the rest unused.  Most working variables live just past the
 * sector, at 7E00, so the sector carries no room for them.
 * ===========================================================================
 */

        .code16
        .section .boot, "ax"
        .globl  _start

/* Working variables, past the end of the sector (nothing loads there),
 * and the drive in the boot info block, where the kernel looks for it. */
boot_drive      = 0x502                 /* byte                          */
retries         = 0x7E05
spt             = 0x7E06                /* word                          */
heads           = 0x7E08

_start:
        jmp     after_bpb
        nop

/* ---- offset 3: BPB placeholder, filled in by hdinst.c ------------------ */
        .ascii  "FLOPOS  "              /* 3   OEM name, 8 bytes           */
        .org    90

after_bpb:
        cli
        xorw    %ax, %ax
        movw    %ax, %ds
        movw    %ax, %es
        movw    %ax, %ss
        movw    $0x7C00, %sp            /* stack grows down from us        */
        sti
        cld

        /* DL holds the hard disk the MBR came from; the kernel is told it
         * too (boot info block @ 0x500).  Its geometry, as the BIOS
         * translates it: sectors a track in CL's low six bits, heads less
         * one in DH. */
        movb    %dl, boot_drive
        movb    $0x08, %ah
        int     $0x13
        andw    $0x3F, %cx
        movw    %cx, spt
        movzbw  %dh, %ax
        incw    %ax
        movw    %ax, heads

        /* Mode 13h: 320x200, 256 colours, linear framebuffer at A000:0000.
         * Doing this before the load means the stripes below are visible. */
        movw    $0x0013, %ax
        int     $0x10
        /* On the 430CDT's C&T 65550 the panel is 800x600 and 13h comes out
         * 640x400 in the middle of it.  The chip can stretch it to the
         * edges (data sheet rev. 1.5, 15-30 to 15-35): FR4D (how often a
         * line is repeated) and FR48 bit 2 (repeat lines) first, then FR40
         * bit 5 (stretch across) -- the values the kernel's panel.c sets,
         * so nothing moves when it takes over.  (Its FR41 bit 2 is for
         * 1024-column modes and changes nothing here.)  The chip is asked who it is first, read only: XR02 says
         * E4h on a 65550 alone, and any other card is left as it was.
         * What each register held goes to 0x50D, after an E4h at 0x50C,
         * for the kernel's `wide` to put back. */
        movw    $0x3D6, %dx             /* XR index; XR02: device ID low   */
        movb    $0x02, %al
        outb    %al, %dx
        incw    %dx
        inb     %dx, %al
        cmpb    $0xE4, %al
        jne     2f
        pushw   %ds                     /* 0                               */
        popw    %es
        movw    $0x50C, %di
        stosb
        movb    $0xD0, %dl              /* FR index at 3D0, data 3D1       */
        movw    $fr_wide, %si
        movw    $3, %cx
1:      outsb                           /* the register                    */
        incw    %dx
        inb     %dx, %al                /* what it held, kept              */
        stosb
        outsb                           /* what it holds now               */
        decw    %dx
        loop    1b
2:
        call    load                    /* Saffran, painted on as he comes */

        movl    kernel_lba, %eax        /* then the kernel, under him    */
        movl    %eax, lba
        movw    kernel_sectors, %ax
        movw    %ax, sectors_left
        movw    $0x1000, dest_seg
        call    load

        /* Hand over to the kernel's 16-bit stub at 1000:0000. */
        movb    boot_drive, %dl
        ljmp    $0x1000, $0x0000

/* ---- read one file's sectors to dest_seg -------------------------------
 * Never with nothing to read: DECREASEMEHERE writes both files' lengths. */
load:
        movb    $5, retries
retry:
        /* LBA -> CHS by the disk's geometry, from the partition's start:
         *   index  = lba % spt         sector = index + 1
         *   track  = lba / spt
         *   head   = track % heads     cylinder = track / heads
         * In 32 bits, so a sector past the 65,536th divides right.
         * Cylinder bits 8-9 go in the top of CL. */
        movl    lba, %eax
        addl    0x7C00 + 28, %eax       /* + hidden sectors (the BPB)    */
        xorl    %edx, %edx
        movzwl  spt, %ecx
        divl    %ecx                    /* eax = track, edx = index      */
        movw    %dx, %si                /* si = index within track       */
        xorl    %edx, %edx
        movw    heads, %cx
        divl    %ecx                    /* eax = cylinder, edx = head    */
        movb    %dl, %dh
        movw    %si, %cx
        incw    %cx
        shlb    $6, %ah
        orb     %ah, %cl
        movb    %al, %ch

        /* As much as is left, but never past the end of the track.  The
         * floppy's limit at 64K boundaries is not needed: a hard disk is
         * not read by the DMA controller. */
        movw    spt, %ax
        subw    %si, %ax
        cmpw    sectors_left, %ax
        jbe     3f
        movw    sectors_left, %ax
3:      pushw   %ax                     /* the chunk                     */
        movw    dest_seg, %es
        xorw    %bx, %bx
        movb    $0x02, %ah              /* INT 13h AH=02: read sectors   */
        movb    boot_drive, %dl
        int     $0x13
        popw    %ax
        jnc     read_ok

        xorw    %ax, %ax                /* AH=00: recalibrate the drive  */
        movb    boot_drive, %dl
        int     $0x13
        decb    retries
        jnz     retry

/* ---- unrecoverable read error ----------------------------------------- */
        /* Back to text mode so the message is legible, then say so. */
        movw    $0x0003, %ax
        int     $0x10
        movw    $err_msg, %si
1:      lodsb
        testb   %al, %al
        jz      2f
        movb    $0x0E, %ah
        xorw    %bx, %bx
        int     $0x10
        jmp     1b
2:      xorw    %ax, %ax                /* wait for a key, then reboot   */
        int     $0x16
        ljmp    $0xFFFF, $0x0000

read_ok:
        cwtl                            /* the chunk, under 64           */
        addl    %eax, lba
        subw    %ax, sectors_left
        pushf                           /* all of it read?               */
        shlw    $5, %ax                 /* sectors * 512 / 16 paragraphs */
        addw    %ax, dest_seg
        call    progress
        popf
        jnz     load
        ret

/* ---- after every chunk: show how far the load has got -------------------
 * While Saffran is loading (dest_seg at 8000 or above), everything of him
 * that has arrived goes on the screen: his palette, as much of it as has
 * come, then his pixels, as many rows as have come.  He fills in from the
 * top down, at the speed of the drive.  (His file is 64,768 bytes, so the
 * last sector's spare bytes land past the 64,000 on screen, out of sight.)
 *
 * While the kernel is loading, a two-pixel bar along the bottom grows to
 * half the width of the screen, in palette entry 254: the bright green the
 * picture keeps back for text.
 */
progress:
        pusha
        pushw   %ds
        pushw   $0xA000
        popw    %es
        movw    dest_seg, %cx
        subb    $0x80, %ch              /* paragraphs of Saffran so far    */
        jb      bar                     /* below 8000: it is the kernel    */

        pushw   $0x8000
        popw    %ds
        xorw    %si, %si
        movw    $0x3C8, %dx             /* the DAC, from entry 0           */
        xorb    %al, %al
        outb    %al, %dx
        incw    %dx
        pushw   %cx
        movw    $768, %cx
        rep     outsb                   /* si ends at 768: the pixels      */
        popw    %cx
        shlw    $4, %cx                 /* bytes of him loaded so far      */
        subw    $768, %cx
        jbe     shown                   /* nothing past the palette yet    */
        xorw    %di, %di
        rep     movsb
        jmp     shown

bar:    movw    sectors_left, %ax       /* width = 160 - left * 160 / total */
        movw    $160, %cx
        mulw    %cx
        divw    kernel_sectors          /* the total, never counted down */
        subw    %ax, %cx
        movb    $254, %al
        movw    $198 * 320, %di
        pushw   %cx
        rep     stosb
        popw    %cx
        movw    $199 * 320, %di
        rep     stosb
shown:  popw    %ds
        popa
        ret

err_msg:
        .asciz  "FLOPOS: the hard disk would not read. Any key reboots."
fr_wide:        .byte   0x4D, 0x40, 0x48, 0x1F, 0x40, 0x3F
dest_seg:       .word   0x8000          /* Saffran first                 */

        /* Where the two files are, filled in by hdinst.c at these fixed
         * places: SAFFRAN.PIX's first sector (from the partition's start)
         * and length, then KERNEL.BIN's.  lba and sectors_left are
         * Saffran's to start with, and set to the kernel's for the second
         * load. */
        .org    498
lba:            .long   0
sectors_left:   .word   0
kernel_lba:     .long   0
kernel_sectors: .word   0

        /* boot signature at 510 */
        .word   0xAA55
