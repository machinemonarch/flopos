/* ===========================================================================
 * room.c -- the script room: a second wall, beside the app's.
 *
 * browzer runs JavaScript, but not itself: the scripts run in a room of
 * their own (src/room/), 4 MB that browzer's own memory is hidden from, and
 * that cannot reach the network, the floppy, the hardware or anything
 * else.  While the room works, browzer's memory is marked the system's,
 * so the room cannot see it; while browzer works, the room's is.  They
 * take turns: the Pentium has one core.
 *
 * The room's memory is mapped in 4 KB pages, so each part is locked as
 * it should be: the engine's code read-only, a page that is not there on
 * either side of its stack, the rest its own to write.
 *
 * The only way out of the room is the door: the room asks, the kernel
 * copies the request into browzer's memory and calls browzer's door
 * routine, then copies the answer back.  No pointer ever crosses.
 *
 * The room is stopped -- not asked, stopped -- if it faults, if it asks
 * for anything but its three requests, or if it runs past its time.
 * Then it is unloaded, and must be loaded afresh before it runs again.
 * ===========================================================================
 */
#include "flopos.h"
#include "inflate.h"
#include "io.h"
#include "../apps/sdk/app.h"
#include "../room/room.h"

u32  wall_go(u32 eip, u32 usp, u32 *kesp, u32 *esp0);
void wall_back(u32 kesp, u32 value);
u32 *wall_pdir(void);
u32 *wall_esp0(void);
u32  wall_call(u32 fn, u32 a0, u32 a1, u32 a2);
extern int g_irq_depth;

#define ROOM_PAGES ((ROOM_SIZE + 0x3FFFFFu) >> 22)   /* 4 MB pages the room spans, each with its own table */
static u32 s_pt[1024 * ROOM_PAGES] __attribute__((aligned(4096)));
static int s_loaded;                     /* ROOM.BIN is in, and well       */
static int s_current;                    /* the room is the one running now */
static int s_in_task;
static u32 s_kesp, s_entry, s_ro_end, s_deadline, s_left_at;
static int s_irq_depth;
static const char *s_why = "";

static u32 s_door_fn, s_door_buf, s_door_cap;   /* browzer's, for this task */
static u32 s_more;                       /* bytes lent to the app (room_more): spoken for from the asking to the last wipe */
static u8  s_busy;                       /* inside room_open or room_more: neither starts inside the other */
int g_room_lent;                         /* the lent pages are in the directory */

const char *room_why(void) { return s_why; }
int room_current(void) { return s_current; }
int room_loaded(void) { return s_loaded; }

static void flush(void)
{
    u32 cr3;
    __asm__ __volatile__("movl %%cr3, %0; movl %0, %%cr3" : "=r"(cr3) :: "memory");
}

/* Who may touch what: the room, or the app. */
static void map(int room)
{
    u32 *pd = wall_pdir(), i;
    for (i = APP_BASE >> 22; i < (APP_BASE + APP_MAX) >> 22; i++) {
        if (room) pd[i] &= ~4u; else pd[i] |= 4u;
    }
    for (i = 0; i < ROOM_PAGES; i++)
        pd[(ROOM_BASE >> 22) + i] = room ? ((u32)&s_pt[i * 1024] | 7u) : ((ROOM_BASE + (i << 22)) | 0x83u);
    flush();
}

/* Called around every call into the app (wall_call): the app's memory
 * back while it runs, the room's again after.  The room's clock stops
 * meanwhile. */
int room_leave(void)
{
    if (!s_current) return 0;
    s_current = 0;
    s_left_at = ms_now();
    map(0);
    return 1;
}

void room_back(int was)
{
    if (!was) return;
    s_deadline += ms_now() - s_left_at;
    map(1);
    s_current = 1;
}

/* Test builds: how much of its heap and stack the scripts wrote to, said
 * whenever a loaded room goes: the pages' dirty bits. */
#if defined(FLOPOS_AB) || defined(FLOPOS_TEST)
static void used(void)
{
    RoomHeader *h = (RoomHeader *)ROOM_BASE;
    u32 a, n = 0, top = 0, st = 0;
    if (!s_loaded) return;
    for (a = h->bss_end; a < ROOM_SONG; a += 4096)
        if (s_pt[(a - ROOM_BASE) >> 12] & 0x40u) { n++; top = a + 4096 - h->bss_end; }
    for (a = ROOM_STACK; a < ROOM_GAP2; a += 4096) if (s_pt[(a - ROOM_BASE) >> 12] & 0x40u) st++;
    serial_printf("[room] heap: %u KB written to, the highest %u KB up, of %u KB; stack %u KB of %u KB\n",
                  n * 4, top >> 10, (ROOM_SONG - h->bss_end) >> 10, st * 4, ROOM_STACK_SIZE >> 10);
}
#else
#define used() ((void)0)
#endif

/* The app has gone (left or was closed): the room goes with it. */
void room_drop(void)
{
    if (s_current || s_in_task) map(0);
    used();
    s_current = 0;
    s_in_task = 0;
    s_loaded = 0;
    s_busy = 0;                          /* closed inside room_open or room_more: that call is over */
}

static int memory_for_room(void)
{
    u32 top = 0x00100000u + BOOTINFO_EXTKB * 1024u;
    return !heap_is_low() && top >= ROOM_END;
}

static __attribute__((noinline)) int open_room(void)
{
    FsFile f;
    RoomHeader *h = (RoomHeader *)ROOM_BASE;
    u32 i;
    if (s_loaded) return 1;
    if (s_more) { s_why = "the script room is busy"; return 0; }   /* lent to the app (room_more) */
    if (!wall_on()) { s_why = "this machine cannot keep scripts apart from the rest (no 4 MB pages)"; return 0; }
    if (!memory_for_room()) { s_why = "scripts need 31 MB of memory; this machine has less"; return 0; }
    if (!fs_mount() || !fs_find("ROOM.BIN", &f)) { s_why = "ROOM.BIN is not on the floppy"; return 0; }
    player_room_back();                  /* what the music player was lent of this memory (a song in ROOM_SONG stays) */
    map(0);
    {
        const char *why = "";
        int got = load_packed(&f, (u8 *)ROOM_BASE, ROOM_SONG - ROOM_BASE, &why);   /* packed or not */
        if (got < 0) { s_why = "ROOM.BIN did not load"; serial_printf("[room] ROOM.BIN: %s\n", why); return 0; }
        if (got < (int)sizeof(RoomHeader)) { s_why = "ROOM.BIN is not the script room"; return 0; }
        f.size = (u32)got;
    }
    if (h->magic[0] != 'F' || h->magic[4] != 'R' || h->magic[7] != 'M' || h->version != ROOM_VERSION ||
        h->load_addr != ROOM_BASE || (h->ro_end & 0xFFF) || h->ro_end < ROOM_BASE || h->ro_end > h->image_end ||
        h->image_end > h->bss_end || h->bss_end > ROOM_SONG || h->entry < ROOM_BASE || h->entry >= h->ro_end ||
        h->guard < h->ro_end || h->guard > h->bss_end - 4) {
        s_why = "ROOM.BIN is not the script room";
        return 0;
    }
    memset8((void *)h->image_end, 0, h->bss_end - h->image_end);
    {                                    /* its stack canary: random, low byte zero */
        u32 g;
        rand_bytes((u8 *)&g, 4);
        *(u32 *)h->guard = (g & ~0xFFu) ? (g & ~0xFFu) : 0x2A2A2A00u;
    }
    s_entry = h->entry;
    s_ro_end = h->ro_end;
    /* The pages: code read-only; the gaps and the music player's megabyte
     * not there; the rest the room's. */
    for (i = 0; i < 1024 * ROOM_PAGES; i++) {
        u32 a = ROOM_BASE + i * 4096u;
        if (a >= ROOM_END || (a >= ROOM_SONG && a <= ROOM_GAP1) || a == ROOM_GAP2) s_pt[i] = 0;   /* past its end: not there */
        else if (a < s_ro_end) s_pt[i] = a | 5u;          /* present, user, read-only */
        else s_pt[i] = a | 7u;                            /* present, user, writable  */
    }
    s_loaded = 1;
    serial_printf("[room] loaded: %u bytes, code read-only to %x\n", f.size, s_ro_end);
    return 1;
}

__attribute__((optimize("Os"))) int room_open(void)
{
    int r;
    if (s_busy) { s_why = "the script room is busy"; return 0; }
    s_busy = 1;
    r = open_room();
    s_busy = 0;
    return r;
}

/* ---- the room's memory, lent to the app -----------------------------------
 * While no page runs scripts the room's 7 MB stand idle, and the app may
 * borrow them (Api.more): browzer keeps a song there that is too big for
 * its own memory.  There are never two owners: the room cannot be loaded
 * while any of it is lent, a room at work and a big song of the music
 * player's are never taken from, and what is lent is wiped when it is
 * handed over and again when it comes back.  The pages past what is lent,
 * to the room's end and the megabyte above it, are the system's alone, so
 * reaching past the end closes the app as reaching anywhere else does. */
_Static_assert(APP_MORE_BASE == ROOM_BASE && APP_MORE_MAX == ROOM_SIZE, "what an app borrows (more) is the room's memory");
u32 room_lent(void) { return s_more; }

/* The directory, changed in one piece (the music player's turn must find
 * it whole): the first n bytes the app's and the rest, to 32 MB, the
 * system's alone; or, n 0, all of it the room's own again. */
static __attribute__((noinline, optimize("Os"))) void lend(u32 n)
{
    u32 f = irq_save(), i;
    g_room_lent = n != 0;
    if (!n) map(0);
    else {
        for (i = 0; i < 1024 * ROOM_PAGES; i++) s_pt[i] = (ROOM_BASE + i * 4096u) | (i * 4096u < n ? 7u : 3u);
        for (i = 0; i < ROOM_PAGES; i++) wall_pdir()[(ROOM_BASE >> 22) + i] = (u32)&s_pt[i * 1024] | 7u;
        flush();
    }
    irq_restore(f);
}

/* n bytes for the app, at ROOM_BASE, all zero; more than it has keeps
 * what is there; 0 gives it all back.  How many it has now; 0: this
 * machine cannot lend any; 1: a page's scripts or a big song have them.
 * Wiped a piece at a time, the screen drawn between. */
__attribute__((optimize("Os"))) u32 room_more(u32 n)
{
    u32 had = s_more, at = had, k;
    int was;
    if (s_busy) return 1;
    if (n) {
        if (!wall_on() || !memory_for_room()) return 0;
        n = n > ROOM_SIZE ? ROOM_SIZE : (n + 4095u) & ~4095u;
        if (n <= had) return had;
        if (s_in_task || s_current) return 1;
        s_more = n;                      /* spoken for, before the player's next turn can ask */
        if (player_big()) { s_more = had; return 1; }
        used();
        s_loaded = 0;                    /* an idle room is unloaded: the app's own, and it asked */
    } else {
        if (!had) return 0;
        lend(0);                         /* out of the app's reach first */
        at = 0; n = had;
    }
    s_busy = 1;
    was = busy_share(60);
    for (; at < n; at += k) {
        k = n - at > 0x40000u ? 0x40000u : n - at;
        memset32((void *)(ROOM_BASE + at), 0, k / 4);
        busy_breathe();
    }
    busy_share(was);
    if (at == had) n = 0;                /* that was all of it, given back */
    else lend(n);
    s_more = n;
    s_busy = 0;
    return n;
}

/* Is [at, at+len) the room's own writable memory? */
static int room_writable(u32 at, u32 len)
{
    if (at < s_ro_end || at > ROOM_END || len > ROOM_END - at) return 0;
    if (at < ROOM_GAP1 + 4096u && at + len > ROOM_SONG) return 0;
    if (at < ROOM_GAP2 + 4096u && at + len > ROOM_GAP2) return 0;
    return 1;
}
static int room_readable(u32 at, u32 len)
{
    if (at < ROOM_BASE || at > ROOM_END || len > ROOM_END - at) return 0;
    if (at < ROOM_GAP1 + 4096u && at + len > ROOM_SONG) return 0;
    if (at < ROOM_GAP2 + 4096u && at + len > ROOM_GAP2) return 0;
    return 1;
}

static void stop(const char *why)
{
    s_why = why;
    serial_printf("[room] stopped: %s\n", why);
    wall_back(s_kesp, 0xFFFFFFFFu);
}

/* One task: in goes the task, out comes the answer's length, or -1 if the
 * room had to be stopped (room_why says why; it is unloaded). */
int room_task(const u8 *task, u32 len, u8 *answer, u32 cap, u32 ms, u32 door_fn, u8 *door_buf, u32 door_cap)
{
    u32 *st, r, keep_esp0, i;
    if (!s_loaded) { s_why = "the script room is not loaded"; return -1; }
    if (s_in_task) { s_why = "the script room is busy"; return -1; }
    if (!len || len > ROOM_MAIL_SIZE) { s_why = "a task too big for the room"; return -1; }
    for (i = 0; i < len; i++) ((u8 *)ROOM_MAIL)[i] = task[i];
    s_door_fn = door_fn; s_door_buf = (u32)door_buf; s_door_cap = door_cap;
    s_in_task = 1;
    s_irq_depth = g_irq_depth;
    map(1);
    s_current = 1;
    s_deadline = ms_now() + ms + 1500;   /* the engine stops itself at ms; this is the backstop */
    st = (u32 *)(ROOM_GAP2 - 16u);
    st[0] = 0;                           /* nowhere to return to: room_main never returns */
    st[1] = len;
    keep_esp0 = *wall_esp0();
    r = wall_go(s_entry, (u32)st, &s_kesp, wall_esp0());
    *wall_esp0() = keep_esp0;
    s_current = 0;
    map(0);
    s_in_task = 0;
    g_irq_depth = s_irq_depth;
    sti();
    if (r == 0xFFFFFFFFu) { used(); s_loaded = 0; return -1; }
    if (r > cap) r = cap;
    for (i = 0; i < r; i++) answer[i] = ((u8 *)ROOM_MAIL)[i];
    return (int)r;
}

/* The room knocked: INT 0x80 from inside it. */
int room_trap(Regs *r)
{
    if (r->vector == 0x81) stop("it answered a call nobody made");
    if (r->vector != 0x80) return 0;
    switch (r->eax) {
    case RS_DONE:
        wall_back(s_kesp, r->ebx <= ROOM_MAIL_SIZE ? r->ebx : 0);
        return 1;
    case RS_MS:
        r->eax = ms_now();
        return 1;
    case RS_DOOR: {
        u32 in = r->ebx, len = r->ecx, out = r->edx, cap = r->esi, got, i;
        if (!room_readable(in, len) || !room_writable(out, cap)) stop("it pointed the door outside its own memory");
        if (len > s_door_cap || !s_door_fn) { r->eax = 0xFFFFFFFFu; return 1; }
        for (i = 0; i < len; i++) ((u8 *)s_door_buf)[i] = ((const u8 *)in)[i];
        sti();
        got = wall_call(s_door_fn, s_door_buf, len, s_door_cap);   /* browzer answers */
        cli();
        if ((s32)got < 0 || got > cap || got > s_door_cap) { r->eax = 0xFFFFFFFFu; return 1; }
        for (i = 0; i < got; i++) ((u8 *)out)[i] = ((const u8 *)s_door_buf)[i];
        r->eax = got;
        return 1;
    }
    }
    stop("it asked for something that does not exist");
    return 1;
}

void room_fault(Regs *r, const char *what)
{
    u32 cr2;
    __asm__ __volatile__("movl %%cr2, %0" : "=r"(cr2));
    serial_printf("[room] fault: %s at %x, reaching for %x\n", what, r->eip, cr2);
    stop(r->vector == 14 ? "it reached outside its own memory" :
         r->vector == 6 && r->eax == STACK_SMASHED ? "its stack was overrun, and it was stopped before that could be used" :
         "it tried something only the system may do");
}

/* From the timer, after the interrupt is acknowledged: a room that has run
 * past its time while it had the processor is stopped. */
void room_tick(Regs *r)
{
    if (s_current && (r->cs & 3) == 3 && (s32)(ms_now() - s_deadline) > 0) stop("it ran past its time, and the system stopped it");
    if (s_current && (r->cs & 3) == 3 && (g_esc_hit || serial_esc())) stop("Esc stopped it");
}
