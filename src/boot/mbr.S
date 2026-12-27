/* ===========================================================================
 * The master boot record DECREASEMEHERE writes to a hard disk -- 446 bytes
 * of code before the partition table.
 *
 * The BIOS loads it at 0000:7C00.  It moves itself to 0000:0600 to make
 * room, finds the partition marked active, reads that partition's first
 * sector (FLOPOS's own boot sector, hdboot.S) to 7C00 by the disk's
 * geometry, and jumps there with the drive still in DL.
 * ===========================================================================
 */
        .code16
        .section .mbr, "ax"
        .globl  _start

_start:
        cli
        xorw    %ax, %ax
        movw    %ax, %ds
        movw    %ax, %es
        movw    %ax, %ss
        movw    $0x7C00, %sp
        sti
        cld
        movw    $0x7C00, %si            /* out of the way: to 0600        */
        movw    $0x0600, %di
        movw    $256, %cx
        rep     movsw
        ljmp    $0, $moved

moved:
        movb    %dl, drive
        movw    $0x0600 + 446, %si      /* the four partitions            */
        movw    $4, %cx
1:      cmpb    $0x80, (%si)
        je      found
        addw    $16, %si
        loop    1b
        movw    $no_part, %si
        jmp     say

found:
        pushw   %si
        movb    $0x08, %ah              /* the geometry                   */
        movb    drive, %dl
        int     $0x13
        popw    %si
        andw    $0x3F, %cx
        movw    %cx, spt
        movzbw  %dh, %ax
        incw    %ax
        movw    %ax, heads

        movw    8(%si), %ax             /* the partition's first sector   */
        movw    10(%si), %dx
        divw    spt                     /* ax = track, dx = index         */
        movw    %dx, %cx
        incw    %cx                     /* sector, 1-based                */
        xorw    %dx, %dx
        divw    heads                   /* ax = cylinder, dx = head       */
        movb    %al, %ch
        shlb    $6, %ah
        orb     %ah, %cl
        movb    %dl, %dh
        movb    drive, %dl

        movb    $5, tries
2:      movw    $0x7C00, %bx
        movw    $0x0201, %ax            /* read one sector                */
        pushw   %cx
        pushw   %dx
        int     $0x13
        popw    %dx
        popw    %cx
        jnc     3f
        xorw    %ax, %ax                /* reset, and again               */
        int     $0x13
        decb    tries
        jnz     2b
        movw    $no_read, %si
        jmp     say
3:      cmpw    $0xAA55, 0x7DFE
        jne     4f
        ljmp    $0, $0x7C00             /* DL still the drive             */
4:      movw    $no_boot, %si

say:    lodsb
        testb   %al, %al
        jz      5f
        movb    $0x0E, %ah
        movw    $0x0007, %bx
        int     $0x10
        jmp     say
5:      hlt
        jmp     5b

no_part: .asciz "FLOPOS: no active partition."
no_read: .asciz "FLOPOS: the hard disk would not read."
no_boot: .asciz "FLOPOS: its partition does not boot."

drive:   .byte  0
tries:   .byte  0
spt:     .word  63
heads:   .word  16

        .org    446                     /* the table is DECREASEMEHERE's  */
