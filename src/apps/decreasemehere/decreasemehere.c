/* ===========================================================================
 * decreasemehere -- FLOPOS onto the hard disk.
 *
 * Finds the disks, lets you pick one, and offers two ways (install.c):
 * Full Delulu (inst_install), a new MBR, one FAT32 partition over the
 * whole disk and everything on the floppy copied in, after telling you
 * plainly that everything on the disk goes and asking twice; and, on a
 * disk with FLOPOS on it already, Promote me (inst_upgrade), the
 * floppy's system in place, the disk's own things kept.  Started from a
 * hard disk, it lists that one too ("I dey live here") and takes the
 * floppy in the drive: Promote me works there, Full Delulu is refused.
 * The floppy is looked at first: none, or not FLOPOS's, is said and
 * nothing is written; which FLOPOS the floppy and the disk are is shown.
 * It speaks as a low-budget film: stage directions, mum's slipper, power
 * cuts, the prodigal son; the baggage lines are the owner's own.  One bar
 * runs once from 0 to 100 for the whole job, and the end says plainly
 * that it worked and that the floppy comes out before the restart (the
 * laptop starts from a floppy first).  The window wears FLOPOS's own
 * colours, as the inventory does.
 * ===========================================================================
 */
#include "app.h"
#include "install.h"
#pragma GCC optimize("Os")       /* small over fast: a few screens, and the disks are the wait */

static const Api *A;
static int W, H;

#define BAR 40

static struct { int dev, used, self; u32 sectors; char model[48]; } s_d[4];
static int s_n, s_sel;
static int s_stage, s_pct;               /* while it works */
static const char *s_line = "", *s_line2 = "";
static u8 s_col = A_TEXT;

static int len(const char *s) { int n = 0; while (s[n]) n++; return n; }

static void title(void)
{
    static const char n[] = "decreasemehere";
    int x, i;
    A->win_open(66, 16);
    W = A->win_width(); H = A->win_height();
    A->win_frame(0, A_GREY);
    x = A->win_text(2, 0, " ", A_GREY, A_PAPER);
    for (i = 0; n[i]; i++) A->win_put(x++, 0, n[i], (u8)(A_NEON + (i * 2) % A_NEON_N), A_PAPER, 0);
    A->win_text(x, 0, " ", A_GREY, A_PAPER);
}

static void keys(const char *t) { A->win_text(2, H - 2, t, A_DIM, A_PAPER); }

/* What is said, a big line and a smaller one. */
static void said(void)
{
    A->win_text(2, 2, s_line, s_col, A_PAPER);
    A->win_text(2, 3, s_line2, A_DIM, A_PAPER);
}

static void draw_list(void)
{
    char m[80];
    int i;
    title();
    said();
    for (i = 0; i < s_n; i++) {
        char mod[33];
        int k, y = 5 + i, on = i == s_sel;
        u8 bg = on ? A_HILITE : A_PAPER;
        for (k = 0; k < 32 && s_d[i].model[k]; k++) mod[k] = s_d[i].model[k];
        mod[k] = 0;
        A->win_band(y, 1, W - 2, bg);
        A->win_text(3, y, mod, on ? A_BRIGHT : A_TEXT, bg);
        A->format(m, sizeof m, "%6u MB", s_d[i].sectors / 2048);
        A->win_text(3 + 33, y, m, on ? A_BRIGHT : A_TEXT, bg);
        if (s_d[i].self) A->win_text(3 + 43, y, "I dey live here", A_DIM, bg);
        else if (s_d[i].used) A->win_text(3 + 43, y, "data dey inside", A_ACCENT, bg);
    }
    keys("\1up\1 \1down\1 choose   \1enter\1 na this one   \1esc\1 comot");
}

static void draw_work(void)
{
    char m[16];
    int i, cells = BAR * s_pct / 100;
    title();
    said();
    for (i = 0; i < BAR; i++) A->win_put(2 + i, 6, A_CH_BAR, i < cells ? A_BRIGHT : A_HILITE, A_PAPER, 0);
    A->format(m, sizeof m, "%u%%", (u32)s_pct);
    A->win_text(2 + BAR + 2, 6, m, A_TEXT, A_PAPER);
    if (s_stage == 2 || s_stage == 4) {                 /* the file going by */
        const char *f = inst_now();
        for (i = 0; i < 12; i++) A->win_put(2 + i, 7, ' ', A_DIM, A_PAPER, 0);
        A->win_text(2, 7, f ? f : "", A_DIM, A_PAPER);
    }
}

static int wait_key(void)
{
    int key, mods;
    do { key = A->key(&mods); if (key < 0) A->pump(0); } while (key < 0);
    return key;
}

/* Keys pressed while it worked, or one press too many, are thrown away
 * before a question or the end: they answer nothing they were not shown. */
static int fresh_key(void)
{
    int mods;
    A->pump(0);
    while (A->key(&mods) >= 0) { }
    return wait_key();
}

static void say(const char *a, const char *b, u8 col) { s_line = a; s_line2 = b; s_col = col; }

static void note(int stage, int pct)
{
    if (stage == 1) say("*thunder* Oya, we flatten the drive. No shaking!", "", A_TEXT);
    if (stage == 2) say("You wait. I bring baggage!", "", A_TEXT);
    if (stage == 4) say("Old FLOPOS go, new FLOPOS come. Baggage stay!", "", A_TEXT);
    if (stage == 5) say("I dey switch over. No unplug! NEPA, load shedding: not now!", "", A_TEXT);
    if (stage == 6) say("Baggage don land. I dey write the house map. No unplug!", "", A_TEXT);
#ifdef FLOPOS_TEST
    if (stage != s_stage || pct / 10 != s_pct / 10) {   /* the bar, down the wire */
        char m[32];
        A->format(m, sizeof m, "[install] bar %u%%\n", (u32)pct);
        A->wire(m);
    }
#endif
    s_stage = stage; s_pct = pct;
    draw_work();
    A->pump(0);
}

static int ask(const char *a, const char *b, u8 col, const char *k)
{
    int key;
    say(a, b, col);
    title();
    said();
    keys(k);
    key = fresh_key();
    return key == 'y' || key == 'Y';
}

static int done(void)
{
    title();
    said();
    keys("\1any key\1 The End?");
    fresh_key();
    A->win_close();
    return 0;
}

/* It worked: said so, and what to do now, step by step. */
static int finished(const char *a, const char *b)
{
    A->wire("[install] finished: take the floppy out, then restart\n");
    title();
    A->win_text(2, 2, a, A_BRIGHT, A_PAPER);
    A->win_text(2, 3, b, A_TEXT, A_PAPER);
    A->win_text(2, 5, "Oya, the last scene. Do these two, in this order:", A_TEXT, A_PAPER);
    A->win_text(4, 7, "1. Take the floppy out of the drive.", A_BRIGHT, A_PAPER);
    A->win_text(4, 8, "2. Restart the computer: off, then on again.", A_BRIGHT, A_PAPER);
    A->win_text(2, 10, "Floppy still inside? The computer starts the floppy again.", A_DIM, A_PAPER);
    A->win_text(2, 11, "No floppy: FLOPOS starts from the hard disk. Wizard dey wait.", A_DIM, A_PAPER);
    keys("\1any key\1 The End");
    fresh_key();
    A->win_close();
    return 0;
}

/* The two ways, each under its name in the owner's words; Promote me
 * only where FLOPOS lives already. */
static int choose(int there)
{
    title();
    said();
    A->win_text(2, 5, "Full Delulu", A_BRIGHT, A_PAPER);
    A->win_text(4, 6, "Complete reformat of CF and bring baggage from floppy to CF.", A_DIM, A_PAPER);
    if (there) {
        A->win_text(2, 8, "Promote me", A_BRIGHT, A_PAPER);
        A->win_text(4, 9, "You already have a locally CF-installed copy of flopos and", A_DIM, A_PAPER);
        A->win_text(4, 10, "only want the system updates. Does not overwrite your", A_DIM, A_PAPER);
        A->win_text(4, 11, "personal inventory. Just upgrades the system by pulling", A_DIM, A_PAPER);
        A->win_text(4, 12, "system files from floppy.", A_DIM, A_PAPER);
    }
    keys(there ? "\1f Full Delulu\1   \1p Promote me\1   any other key: comot"
               : "\1f Full Delulu\1   any other key: comot");
    return wait_key();
}

int app_main(const Api *api, int argc, char **argv)
{
    static char warn[80], vers[80], line[96];
    const char *fv, *hv;
    int i, key, there, self, fl, cmp;
    (void)argc; (void)argv;
    A = api;
    inst_api(api);

    say("*dramatic zoom* I dey find new house for FLOPOS...", "", A_TEXT);
    title();
    said();
    A->pump(0);
    for (i = 0; i < 4; i++) {
        int used;
        if (!A->hd_probe(i, &s_d[s_n].sectors, s_d[s_n].model, 48, &used)) continue;
        s_d[s_n].dev = i;
        s_d[s_n].used = used;
        s_d[s_n].self = i == 0 && A->disk_hard();     /* the disk FLOPOS runs from */
        s_n++;
    }
    if (!s_n) { say("Chai! No house here. I no see any disk.", "No hard disk for FLOPOS to enter. Village people at work.", A_TEXT); return done(); }

    say("Oya, show me the house you want!", "", A_TEXT);
    for (;;) {
        draw_list();
        key = wait_key();
        if (key == K_ESC || key == 'q') { A->win_close(); return 0; }
        if (key == K_UP && s_sel > 0) s_sel--;
        if (key == K_DOWN && s_sel < s_n - 1) s_sel++;
        if (key == K_ENTER) break;
    }

    there = inst_flopos(s_d[s_sel].dev);
    self = s_d[s_sel].self;

    /* The floppy everything comes from: there, FLOPOS's, and which. */
    say("*dramatic zoom* I dey check the floppy...", "", A_TEXT);
    title();
    said();
    A->pump(0);
    fl = inst_floppy(s_d[s_sel].dev, there);
    if (fl == -1) {
        A->wire("[install] no floppy in the drive: nothing written\n");
        say("Chai! The floppy drive empty. No baggage to bring.",
            "Put FLOPOS floppy inside, then call me again. Nothing written.", A_ACCENT);
        return done();
    }
    if (fl == -2) {
        A->wire("[install] the floppy is not FLOPOS's: nothing written\n");
        say("Ehn? This floppy no be FLOPOS floppy. Wrong cast!",
            "Only FLOPOS floppy fit bring baggage. Nothing written.", A_ACCENT);
        return done();
    }
    if (fl != 1) {
        static char why[80];
        A->format(why, sizeof why, "%s. Nothing written.", inst_why());
        A->wire("[install] the floppy would not read: nothing written\n");
        say("Chai! The floppy no gree read.", why, A_ACCENT);
        return done();
    }
    fv = inst_fver(); hv = inst_hver(); cmp = inst_cmp(fv, hv);
    if (there) {
        const char *w = cmp > 0 ? "Floppy own newer." : cmp < 0 ? "Floppy own OLDER!" : fv[0] ? "Same same." : "Which newer? I no know.";
        A->format(vers, sizeof vers, "Floppy: FLOPOS %s. Disk: FLOPOS %s. %s", fv[0] ? fv : "old", hv[0] ? hv : "old", w);
        if (len(vers) > W - 4) A->format(vers, sizeof vers, "Floppy %s, disk %s. %s", fv[0] ? fv : "old", hv[0] ? hv : "old", w);
        A->format(line, sizeof line, "[install] floppy: FLOPOS %s, disk %u: FLOPOS %s\n",
                  fv[0] ? fv : "old", (u32)s_d[s_sel].dev, hv[0] ? hv : "old");
        A->wire(line);
    }
    say(there ? "FLOPOS lives on disk already."
              : "*dramatic zoom* New house! Which film we dey show?",
        there ? vers : "Choose well. Mummy dey watch, slipper for hand.", A_TEXT);
    key = choose(there);
    if (there && (key == 'p' || key == 'P')) {   /* Promote me: the system new, the user's things kept */
        if (cmp < 0 &&
            !ask("Ehn! Floppy own older pass the disk own. Go back in time?", vers, A_ACCENT,
                 "\1y\1 promote am anyway   any other key: comot"))
            { A->win_close(); return 0; }
        note(4, 0);
        if (!inst_upgrade(s_d[s_sel].dev, note)) {
            static char why[80];
            A->format(why, sizeof why, "%s.", inst_why());
            say("Chai! Wahala don happen. Old FLOPOS still dey on disk.", why, A_ACCENT);
            return done();
        }
        return finished("Promoted! Your baggage stay.",
                        cmp < 0 ? "The disk FLOPOS don waka back in time, as you talk."
                                : "Old FLOPOS don retire. Disk now carry the latest, e dey shine!");
    }
    if (key != 'f' && key != 'F') { A->win_close(); return 0; }
    if (self) {                                  /* never the disk FLOPOS runs from */
        A->wire("[install] Full Delulu refused: FLOPOS runs from that disk\n");
        say("Full Delulu? On the house I dey live? Abeg, no.",
            "I no go wipe the disk I dey run from. Boot from floppy first.", A_ACCENT);
        return done();
    }

    /* Full Delulu: everything on the disk goes, so asked twice. */
    if ((s_d[s_sel].used || there) &&
        !ask("Ehn! Data dey live there. We go destroy am?",
             there ? "Old FLOPOS and the card's own baggage go. Floppy own come." : "", A_ACCENT,
             "\1y\1 destroy am   any other key: leave am alone"))
        { A->win_close(); return 0; }
    {
        char mod[33];
        int k;
        for (k = 0; k < 32 && s_d[s_sel].model[k]; k++) mod[k] = s_d[s_sel].model[k];
        mod[k] = 0;
        A->format(warn, sizeof warn, "*thunder* Everything on %s will be destroyed.", mod);
        if (len(warn) > W - 4) A->format(warn, sizeof warn, "*thunder* Everything on that disk will be destroyed.");
    }
    if (!ask(warn, "For good o. No prayer fit bring am back. Last time I ask.", A_ACCENT,
             "\1y\1 destroy am, put FLOPOS there   any other key: comot"))
        { A->win_close(); return 0; }

    note(1, 0);
    if (!inst_install(s_d[s_sel].dev, note)) {
        static char why[80];
        A->format(why, sizeof why, "%s.", inst_why());
        say("Chai! Wahala don happen. No new house.", why, A_ACCENT);
        return done();
    }
    return finished("It is finished! FLOPOS don enter the new house.",
                    "Everything on the floppy is on the hard disk now.");
}
