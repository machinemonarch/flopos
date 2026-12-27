/* The music player: linked to run at PL_BASE, header first.  Code and
 * constants come first and end on a page boundary, so the kernel can make
 * them read-only. */
OUTPUT_FORMAT("binary")
ENTRY(pl_main)

SECTIONS
{
    . = 0x00900000;                      /* PL_BASE (player.h) */
    .plhdr  : { KEEP(*(.plhdr)) }
    .text   : { *(.text) *(.text.*) }
    .rodata : { *(.rodata) *(.rodata.*) }
    . = ALIGN(4096);
    _pl_ro_end = .;
    .data   : { *(.data) *(.data.*) }
    . = ALIGN(16);
    _pl_image_end = .;
    .bss (NOLOAD) : { *(.bss) *(.bss.*) *(COMMON) }
    . = ALIGN(4096);
    _pl_bss_end = .;
    /* below PL_DATA: the box's end, less the mail, two gaps, the stack and the data */
    ASSERT(_pl_bss_end <= 0x00900000 + 0x00300000 - 0x1000 - 0x1000 - 0x10000 - 0x1000 - 0x80000, "the player does not fit its box")
    /DISCARD/ : { *(.comment*) *(.note*) *(.eh_frame*) }
}
