/* ===========================================================================
 * panel.c -- make the picture fill the laptop's screen.
 *
 * A Satellite Pro 430CDT has an 800x600 panel, but mode 13h is 320x200,
 * which the VGA hardware outputs as 640x400.  The Chips & Technologies
 * 65550 then *centres* that in the panel rather than scaling it, which is
 * why FLOPOS sits in a letterbox with black all around it.  Toshiba's own
 * setup exposes "Text Mode Stretch" and nothing for graphics.
 *
 * The chip can do it anyway.  Its flat-panel register file is reached
 * through an index at 0x3D0 and data at 0x3D1, and two registers in it
 * turn graphics expansion on (data sheet rev. 1.5, 15-30 to 15-35):
 *
 *      FR40 bit 5   stretch across
 *      FR48 bit 2   repeat lines, to stretch down
 *
 * with FR41, FR4D and FR4E carrying setup that is written either way.
 *
 * Provenance: these register numbers and values were determined by
 * disassembling VEXP 1.3, a 1997 freeware utility by Adrian Gradwell that
 * does the same job for DOS.  What was taken is what the *hardware* does --
 * facts about a C&T chip, not his program.  None of his code is here; this
 * is written from scratch and works differently, because it can.  VEXP
 * needed a memory-resident program to keep the settings, since the video
 * BIOS rewrites these registers on every mode change.  FLOPOS sets them
 * after each of its own.  The boot sector sets FR4D, FR48 and FR40 right
 * after its mode 13h, so Saffran fills the glass from the start, and
 * leaves what they held at 0x50D, behind an E4h at 0x50C.
 *
 * Nothing here assumes the chip is present.  The old values are read back
 * and kept, so this is always reversible, and if the register file does not
 * answer at all the whole thing declines to act.
 * ===========================================================================
 */
#include "flopos.h"
#include "io.h"

#define FP_INDEX 0x3D0
#define FP_DATA  0x3D1

#define FR_PANEL_FORMAT  0x40
#define FR_PANEL_CTRL    0x41
#define FR_STRETCH       0x48
#define FR_HORZ_RATIO    0x4D
#define FR_VERT_RATIO    0x4E

static const u8 s_regs[] = {
    FR_PANEL_FORMAT, FR_PANEL_CTRL, FR_STRETCH, FR_HORZ_RATIO, FR_VERT_RATIO
};
#define NREGS ((int)(sizeof s_regs / sizeof s_regs[0]))

/* Expansion on, graphics only.  The font-stretch variant sets FR48 to 0x17
 * instead, which matters for text modes; FLOPOS has no text mode. */
static const u8 s_wide[NREGS] = { 0x3F, 0x07, 0x1F, 0x40, 0x3F };

/* What the boot sector left (boot.S, hdboot.S): E4h, then what FR4D, FR48
 * and FR40 held before it stretched them: s_regs[3], [2] and [0]. */
#define BOOT_WIDE  ((volatile u8 *)0x50C)

static u8 s_saved[NREGS];
static u8 s_lit[16];                     /* FR00-FR0F while the glass was lit */
static int s_present;
static int s_on;

static u8 fp_read(u8 reg)
{
    outb(FP_INDEX, reg);
    io_wait();
    return inb(FP_DATA);
}

static void fp_write(u8 reg, u8 val)
{
    outb(FP_INDEX, reg);
    io_wait();
    outb(FP_DATA, val);
    io_wait();
}

void panel_init(void)
{
    int i, all_ff = 1;

    /* 0x3D0/0x3D1 are not standard VGA registers, so on a machine with no
     * flat-panel controller behind them the reads come back off an open
     * bus as 0xFF.  That is the only evidence available without a chip ID
     * worth trusting, and it is enough to keep us from poking at hardware
     * that is not there. */
    for (i = 0; i < NREGS; i++) {
        s_saved[i] = fp_read(s_regs[i]);
        if (s_saved[i] != 0xFF) all_ff = 0;
    }

    s_present = !all_ff;
    s_on = 0;
    /* Stretched already by the boot sector, if its mark is there (only
     * ever on a 65550): then what the three held before is its note, for
     * `wide` to go back to.  The mark is wiped; one left by an earlier
     * start would hold the same anyway, what this video BIOS sets for 13h. */
    if (BOOT_WIDE[0] == 0xE4) {
        s_saved[3] = BOOT_WIDE[1];
        s_saved[2] = BOOT_WIDE[2];
        s_saved[0] = BOOT_WIDE[3];
        BOOT_WIDE[0] = 0;
    }
    /* At this moment the panel is known to be lit -- Saffran is on it --
     * so what its power and output registers hold now is what "on" looks
     * like.  panel_wake() compares against it. */
    if (s_present) for (i = 0; i < 16; i++) s_lit[i] = fp_read((u8)i);
}

/* After a mode switch: the panel's own two ways of going dark, put back
 * as they were while it was lit.  FR01 picks where the picture goes (the
 * panel, an outside monitor, or both) and FR05 can power the panel down;
 * a video BIOS that leaves either wrong leaves the machine running behind
 * a black screen, which is exactly what was seen.  Returns 1 if anything
 * had to be put right. */
int panel_wake(void)
{
    static const u8 regs[] = { 0x01, 0x05 };
    int i, fixed = 0;
    if (!s_present) return 0;
    for (i = 0; i < (int)sizeof regs; i++) {
        u8 now = fp_read(regs[i]), want = s_lit[regs[i]];
        if (now != want) {
            serial_printf("[panel] FR%x was %x, lit it is %x: put back\n", (u32)regs[i], (u32)now, (u32)want);
            fp_write(regs[i], want);
            fixed = 1;
        }
    }
    return fixed;
}

int panel_present(void) { return s_present; }

/* The chip's flat-panel registers down the wire, for telling a start where
 * the glass stayed dark from one where it lit: the first sixteen (which
 * hold the panel's power and its sequencing) and the stretch ones. */
void panel_tell(const char *when)
{
    int i;
    if (!s_present || !serial_present()) return;
    serial_printf("[panel] %s: FR00-0F", when);
    for (i = 0; i < 16; i++) serial_printf(" %x", (u32)fp_read((u8)i));
    serial_printf("; FR40 %x FR48 %x\n", (u32)fp_read(FR_PANEL_FORMAT), (u32)fp_read(FR_STRETCH));
    /* All of the chip, read only, for a black start to be told from a lit
     * one wherever the difference is: the flat-panel registers, and the
     * extension registers (memory, clocks, the panel's timing) behind
     * 0x3D6/0x3D7. */
    serial_printf("[panel] %s: FR", when);
    for (i = 0; i < 0x80; i++) serial_printf("%s%x", i % 16 ? " " : (i ? " | " : " "), (u32)fp_read((u8)i));
    serial_printf("\n[panel] %s: XR", when);
    for (i = 0; i < 0x100; i++) {
        outb(0x3D6, (u8)i); io_wait();
        serial_printf("%s%x", i % 16 ? " " : (i ? " | " : " "), (u32)inb(0x3D7));
    }
    serial_printf("\n");
}
int panel_wide(void)    { return s_on; }

void panel_set_wide(int on)
{
    int i;

    if (!s_present) return;

    if (on) {
        for (i = 0; i < NREGS; i++) fp_write(s_regs[i], s_wide[i]);
    } else {
        /* Put back exactly what was there at boot, rather than what the
         * manual says should have been. */
        for (i = 0; i < NREGS; i++) fp_write(s_regs[i], s_saved[i]);
    }
    s_on = on;
}
