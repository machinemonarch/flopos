/* ===========================================================================
 * tabstore.c -- browzer's tabs, kept where nothing else lives.
 *
 * The kernel's heap stops at 7.5 MB and the music player's box starts at
 * 9 MB; the 1.5 MB between is the tab store.  An app (browzer) keeps numbered things in it
 * -- a tab's page as it came, and the tab's own notes -- writes them from
 * the start or onwards, and reads them back.  They are packed end to end:
 * the one being written goes last, so it can grow; one written again from
 * the start leaves a gap, which the rest close up (copied downwards, a
 * byte at a time from the front, so the overlap is safe).  Nothing here survives
 * the app leaving (it starts each time with tabs_clear).
 * ===========================================================================
 */
#include "flopos.h"
#include "io.h"

#define TS_BASE  0x00780000u
#define TS_SIZE  0x00180000u             /* to 9 MB: the music player has 9-12 */
#define TS_IDS   16

static u32 s_at[TS_IDS], s_len[TS_IDS], s_used;
static u8  s_has[TS_IDS];

static int usable(void) { return BOOTINFO_EXTKB >= 11u * 1024u; }   /* memory up to 12 MB */

static void drop(int id)
{
    u32 at = s_at[id], n = s_len[id];
    int i;
    if (!s_has[id]) return;
    memcpy8((u8 *)TS_BASE + at, (u8 *)TS_BASE + at + n, s_used - at - n);
    for (i = 0; i < TS_IDS; i++) if (s_has[i] && s_at[i] > at) s_at[i] -= n;
    s_used -= n;
    s_has[id] = 0; s_len[id] = 0;
}

void tabs_clear(void) { int i; for (i = 0; i < TS_IDS; i++) s_has[i] = 0, s_len[i] = 0; s_used = 0; }

/* n bytes of p into thing id at offset at: at 0 it starts again (n 0
 * empties it); otherwise at must be where it ends.  1 if it went. */
int tabs_write(int id, u32 at, const u8 *p, u32 n)
{
    if (id < 0 || id >= TS_IDS || !usable()) return 0;
    if (at == 0) drop(id);
    else if (!s_has[id] || at != s_len[id]) return 0;
    else if (s_at[id] + s_len[id] != s_used) {     /* not last: moved to the end */
        u32 len = s_len[id];
        if (s_used + len > TS_SIZE) return 0;
        memcpy8((u8 *)TS_BASE + s_used, (u8 *)TS_BASE + s_at[id], len);
        { u32 was = s_at[id]; s_at[id] = s_used; s_used += len;
          s_has[id] = 0;                              /* close the hole it left */
          memcpy8((u8 *)TS_BASE + was, (u8 *)TS_BASE + was + len, s_used - was - len);
          { int i; for (i = 0; i < TS_IDS; i++) if (s_has[i] && s_at[i] > was) s_at[i] -= len; }
          s_at[id] -= len; s_used -= len; s_has[id] = 1; }
    }
    if (!s_has[id]) { s_at[id] = s_used; s_len[id] = 0; s_has[id] = 1; }
    if (s_used + n > TS_SIZE) return 0;
    memcpy8((u8 *)TS_BASE + s_used, p, n);
    s_len[id] += n; s_used += n;
    return 1;
}

/* Up to n bytes of thing id from offset at; how many. */
u32 tabs_read(int id, u32 at, u8 *out, u32 n)
{
    if (id < 0 || id >= TS_IDS || !s_has[id] || at >= s_len[id]) return 0;
    if (n > s_len[id] - at) n = s_len[id] - at;
    memcpy8(out, (const u8 *)TS_BASE + s_at[id] + at, n);
    return n;
}
