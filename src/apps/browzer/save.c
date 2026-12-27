/* ===========================================================================
 * save.c -- Ctrl+S: a file from the web into the inventory.
 *
 * What is saved is the link picked, or else the page itself (or the sound
 * that came instead of a page), fetched again from its address.  First a
 * folder is chosen on the status line, named as the inventory names it
 * ("HDD:/Tunes"): enter saves into the folder shown; down picks one of the
 * folders inside it and enter then goes into that one; backspace or left
 * goes up, tab goes to the other drive, n makes a folder, p (or ctrl+s
 * again) saves into the folder shown wherever the cursor is, esc gives up.
 * It starts at the top of the drive FLOPOS started from (its INVENTORY
 * folder), and stays where it was last left until browzer closes.  The inventory's calls cannot reach above INVENTORY, so
 * nothing is ever saved beside the system's own files.
 *
 * The name is the server's (Content-Disposition), else the address's last
 * part, else "download": only its last part, made a name a FAT disk keeps
 * (lib/names), an ending from its type when it has none, and a number
 * when it is taken, so nothing is written over.  A name ending in .APP,
 * .BIN, .SYM, .PIX or .WIZ, the endings of what FLOPOS runs or loads, is
 * never saved: a download stays something to read or play.
 *
 * It goes to the disk as it comes, 32 KB at a time (inv_pipe): with a
 * length given, once the disk has said there is room; without one
 * (chunked, or till the server closes), until the disk runs out of room.
 * Esc, the line dropping, or the disk filling up stops it, and nothing of
 * it is left.  The music's memory is not touched: it plays on.
 * ===========================================================================
 */
#pragma GCC optimize("Os")        /* small over fast: it waits on the network and the disk */
#include "web.h"
#include "names.h"
#include "drives.h"

void browzer_say(const char *t, u8 col);     /* browzer.c: into the status line, shown now */

static int  s_on;                        /* 1 choosing a folder, 2 naming a new one, 3 saving */
static int  s_dr, s_hard = -1;           /* the drive (inv_drive's); which is the floppy */
static int  s_pick = -1, s_nsub, s_rp, s_rn;  /* the folder under the cursor (-1: none, the one shown), of how many; s_rb's */
static char s_dirs[2][INV_PATH];         /* each drive's folder, as last left */
static char s_url[URL_MAX], s_sub[NAME_BYTES], s_typed[NAME_BYTES], s_name[NAME_BYTES];
static char s_path[INV_PATH], s_msg[INV_PATH + 200];
static u8   s_pb[32768], s_rb[4096];     /* inv_pipe's; what came with the headers */
static u32  s_size, s_done, s_said;      /* s_size 0: not known */
static int  s_how;                       /* 0 a length given, 1 chunked, 2 till the server closes */
static Chunk s_ck;

static int  len(const char *s) { int n = 0; while (s[n]) n++; return n; }
static int  low(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }
static int  lower_eq(const char *a, const char *b, int n) { while (n--) if (low(*a++) != low(*b++)) return 0; return 1; }
static int  hexv(int c) { c = low(c); return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1; }
static int  s_wid = 100;                 /* browzer's width, as save_keys is told it */
static const char *dev(void) { return drive_word(s_dr, s_hard); }   /* lib/drives: FDD or HDD */
static const char *where(void)           /* "HDD:/Tunes", as the inventory says it */
{
    static char t[INV_PATH + 24];
    fmt_str(t, sizeof t, "%s:/%s", dev(), s_dirs[s_dr]);
    return t;
}
static int join(char *out, const char *dir, const char *name)
{
    if (len(dir) + 1 + len(name) >= INV_PATH) return 0;
    fmt_str(out, INV_PATH, *dir ? "%s/%s" : "%s%s", dir, name);
    return 1;
}
static void wire(const char *t) { A->wire("[save] "); A->wire(t); A->wire("\n"); }
static int  no(const char *t) { fmt_str(s_msg, sizeof s_msg, "%s", t); return 0; }   /* why, for the line */

/* ---- the folder ---------------------------------------------------------------- */
static void one(const InvItem *it, void *ctx) { (void)ctx; if (it->folder && s_nsub++ == s_pick) fmt_str(s_sub, NAME_BYTES, "%s", it->name); }
static void look(void)
{
    s_nsub = 0;
    s_msg[0] = 0;
    (void)A->inv_drive(s_dr);
    if (A->inv_list(s_dirs[s_dr], one, 0) < 0) { s_dirs[s_dr][0] = 0; s_pick = -1; s_nsub = 0; (void)A->inv_list("", one, 0); }
    if (s_pick >= s_nsub) s_pick = -1;
    wire(save_line());
}

/* ---- the name ------------------------------------------------------------------ */
/* n bytes of a name as a server gives it (UTF-8, or Latin-1; %XX undone
 * when pct) as a FLOPOS string: only what follows the last / or \, and
 * no drive letter. */
static void name_from(char *out, const char *s, int n, int pct)
{
    static u8 b[1024];
    int m = 0, i, k = 0;
    for (i = 0; i < n && m < (int)sizeof b; i++) {
        int c = (u8)s[i];
        if (pct && c == '%' && i + 2 < n && hexv(s[i + 1]) >= 0 && hexv(s[i + 2]) >= 0) { c = hexv(s[i + 1]) * 16 + hexv(s[i + 2]); i += 2; }
        if (c == '/' || c == '\\') m = 0;
        else b[m++] = (u8)c;
    }
    i = m > 1 && b[1] == ':' && low(b[0]) >= 'a' && low(b[0]) <= 'z' ? 2 : 0;
    while (i < m && k < NAME_BYTES - 8) {
        u32 c = b[i++];
        if (c >= 0xC0 && i < m && (b[i] & 0xC0) == 0x80) {
            int more = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : 1;
            c &= 0x3Fu >> more;
            while (more-- && i < m && (b[i] & 0xC0) == 0x80) c = c << 6 | (b[i++] & 63u);
        }
        c = c < 0x80 ? c : (u32)a_from_unicode(c);
        k += a_ch_put(out + k, c ? (int)c : '_');
    }
    out[k] = 0;
}

/* From Content-Disposition (filename*=UTF-8''..., else filename=), else
 * the address's last part, else "download"; kept as a disk keeps names,
 * with an ending from its type (its second half: "pdf", "html") when it
 * has none. */
static void name_pick(const char *cd, const char *path, const char *ctype)
{
    static char raw[NAME_BYTES];
    const char *v, *e;
    int star, n, k;
    raw[0] = 0;
    for (star = 1; star >= 0 && !raw[0]; star--)
        for (v = cd; *v; v++) {
            if (!lower_eq(v, star ? "filename*=" : "filename=", 9 + star)) continue;
            v += 9 + star;
            if (star) for (e = v; *e && *e != ';'; e++) if (e[0] == '\'' && e[1] == '\'') { v = e + 2; break; }
            if (*v == '"') v++;
            for (e = v; *e && *e != ';' && *e != '"'; e++) { }
            name_from(raw, v, (int)(e - v), star);
            break;
        }
    if (!raw[0]) {
        for (e = path; *e && *e != '?'; e++) { }
        name_from(raw, path, (int)(e - path), 1);
    }
    if (!raw[0] || (raw[0] == '.' && (!raw[1] || (raw[1] == '.' && !raw[2])))) fmt_str(raw, sizeof raw, "download");
    (void)name_keep(s_name, raw, 0);
    for (v = s_name; *v && *v != '.'; v++) { }
    if (*v) return;
    for (v = ctype; *v && *v != '/'; v++) { }
    if (*v) v++;
    for (e = v; (low(*e) >= 'a' && low(*e) <= 'z') || (*e >= '0' && *e <= '9'); e++) { }
    n = *e && *e != ';' && *e != ' ' ? 0 : (int)(e - v);
    if (n == 4 && lower_eq(v, "mpeg", 4)) v = "mp3", n = 3;
    if (n == 5 && lower_eq(v, "plain", 5)) v = "txt", n = 3;
    if (n < 2 || n > 4 || (k = len(s_name)) > 240) return;
    for (s_name[k++] = '.'; n--; ) s_name[k++] = (char)low(*v++);
    s_name[k] = 0;
}

/* The ending of what FLOPOS runs or loads: never a download's. */
static const char *code_like(void)
{
    static const char no3[][4] = { "APP", "BIN", "SYM", "PIX", "WIZ" };
    int i, d = 0;
    for (i = 0; s_name[i]; i++) if (s_name[i] == '.') d = i + 1;
    if (d && len(s_name + d) == 3) for (i = 0; i < 5; i++) if (lower_eq(s_name + d, no3[i], 3)) return no3[i];
    return 0;
}

/* The name, or with a number before its ending, "Notes (2).txt": the
 * first one not taken in the folder. */
static int name_free(void)
{
    static InvItem st;
    static char base[NAME_BYTES];
    const char *e = 0, *p;
    int k, n;
    for (p = s_name; *p; p++) if (*p == '.') e = p;
    if (!e) e = p;
    fmt_str(base, sizeof base, "%s", s_name);
    for (k = 2; k < 1000; k++) {
        if (!join(s_path, s_dirs[s_dr], base)) return 0;
        if (A->inv_stat(s_path, &st) != 1) { fmt_str(s_name, sizeof s_name, "%s", base); return 1; }
        n = (int)(e - s_name);
        memcpy(base, s_name, (u32)n);
        fmt_str(base + n, sizeof base - (u32)n, " (%u)%s", (u32)k, e);
    }
    return 0;
}

/* ---- the bytes ------------------------------------------------------------------ */
static int s_told;                       /* the status line is the save's (save_told) */
static void show(void)
{
    static char t[NAME_BYTES + 100];
    char tail[80];
    u32 a = s_done, b = s_size, pct = b > 0x1000000 ? a / (b / 100) : b ? a * 100 / b : 0;
    if (a != b && A->ms() - s_said < 300) return;
    s_said = A->ms();
    if (b >= 1048576)
        fmt_str(tail, sizeof tail, " to %s: %u%% (%u.%u of %u.%u MB)", dev(), pct,
                a >> 20, (a & 0xFFFFF) * 10 >> 20, b >> 20, (b & 0xFFFFF) * 10 >> 20);
    else if (b) fmt_str(tail, sizeof tail, " to %s: %u%% (%u of %u KB)", dev(), pct, (a + 1023) >> 10, (b + 1023) >> 10);
    else if (a >= 1048576) fmt_str(tail, sizeof tail, " to %s: %u.%u MB so far", dev(), a >> 20, (a & 0xFFFFF) * 10 >> 20);
    else fmt_str(tail, sizeof tail, " to %s: %u KB so far", dev(), a >> 10);
    progress_text(t, (int)sizeof t, "Saving", s_name, tail, s_wid - 14);   /* lib/drives: a long name cut, the count kept */
    s_told = 1;
    browzer_say(t, C_BUSY);
}
static int stopped(void) { int m; return A->key(&m) == K_ESC && !no("Stopped: nothing was kept."); }
static int dropped(void) { return no("The connection dropped: nothing was kept.") - 1; }

/* inv_pipe's: the next n bytes off the line, fewer only at the end of
 * one with no length. */
static int fill(u32 n)
{
    u32 got = 0, k;
    int r;
    while (got < n) {
        if (s_rp < s_rn) {
            k = (u32)(s_rn - s_rp) < n - got ? (u32)(s_rn - s_rp) : n - got;
            memcpy(s_pb + got, s_rb + s_rp, k);
            s_rp += (int)k;
        } else {
            if (s_ck.done) break;                /* the last chunk came */
            if (stopped()) return -1;
            if ((r = A->conn_read(s_pb + got, (int)(n - got), 30000)) <= 0) {
                if (stopped()) return -1;        /* Esc ends the wait too, and looks like an end or a drop */
                if (!r && s_how == 2) break;     /* the server closed: the end */
                return dropped();
            }
            k = s_how == 1 ? (u32)dechunk(&s_ck, s_pb + got, r) : (u32)r;
        }
        got += k; s_done += k;
        show();
    }
    return (int)got;
}

/* A header's value (key with its colon, any case), 0-ended, or 0. */
static const char *s_hend;
static char *hv(char *h, const char *key)
{
    int n = len(key);
    for (h++; h < s_hend; h++)
        if (h[-1] == '\n' && lower_eq(h, key, n)) { for (h += n; *h == ' '; h++) { } return h; }
    return 0;
}

/* From s_url, following where it is sent: once the headers have come,
 * the name and the length are known, and the rest goes to the disk.  0,
 * and s_msg says why (or it is the disk's reason). */
static int fetch(void)
{
    static char head[8192];
    char req[URL_PATH_MAX + 400], *v, *cd;
    Url u;
    Head hd;
    int hops, n, status;
    u32 clen;

    for (hops = 0; hops < 6; hops++) {
        if (!url_parse(s_url, &u)) return no("Not saved: not a web address.");
        fmt_str(req, sizeof req, "Asking %s...", u.host);
        browzer_say(req, C_BUSY);
        web_forget_kept();
        A->conn_check(1);                    /* a save always has the site prove who it is */
        if (!A->conn_open(u.host, u.port, u.secure, 0)) { fmt_str(s_msg, sizeof s_msg, "Not saved: %s", A->conn_why()); return 0; }
        fmt_str(req, sizeof req, "GET %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: " BROWZER_UA "\r\nAccept: */*\r\nConnection: close\r\n",
                u.path, u.host, A->os_version());
        A->conn_write((const u8 *)req, len(req));
        if ((n = cookie_header(&u, head, (int)sizeof head)) != 0) A->conn_write((const u8 *)head, n);
        A->conn_write((const u8 *)"\r\n", 2);

        hd.len = hd.line = hd.skip = 0; hd.last = 0;
        for (s_rp = s_rn = 0; ; ) {              /* the headers */
            if (s_rp == s_rn) {
                if (stopped()) return 0;
                s_rp = 0;
                if ((s_rn = A->conn_read(s_rb, sizeof s_rb, 30000)) <= 0) return stopped() ? 0 : no("Not saved: the site did not answer.");
            }
            if (head_byte(&hd, head, (int)sizeof head, s_rb[s_rp++])) break;
        }
        s_hend = head + hd.len;
        for (v = head; v < s_hend; v++) if (*v == '\r') *v = 0;   /* each value ends */
        for (v = head; *v && *v != ' '; v++) { }
        for (status = 0; *v == ' '; v++) { }
        while (*v >= '0' && *v <= '9') status = status * 10 + *v++ - '0';
        if (lower_eq(head, "ICY", 3) || hv(head, "icy-")) return no("Not saved: a live station never ends.");
        for (v = head; (v = hv(v, "set-cookie:")) != 0; ) cookie_set(&u, v);
        if (status >= 300 && status < 400 && (v = hv(head, "location:")) != 0) {
            url_text(&u, req, (int)sizeof req);
            if (!url_resolve(req, v, s_url, (int)sizeof s_url)) break;
            continue;
        }
        if (status < 200 || status >= 300) {
            char why[128];
            http_code_line(why, sizeof why, status);
            fmt_str(s_msg, sizeof s_msg, "Not saved: %s", why);
            return 0;
        }
        cd = hv(head, "content-disposition:");
        name_pick(cd ? cd : "", u.path, (v = hv(head, "content-type:")) != 0 ? v : "");
        if (code_like()) { fmt_str(s_msg, sizeof s_msg, "Not saved: FLOPOS never keeps a downloaded .%s file.", code_like()); return 0; }
        clen = 0; n = 0;
        if ((v = hv(head, "content-length:")) != 0)
            for (n = 1; *v >= '0' && *v <= '9'; v++) {
                if (clen > 429496729u || (clen == 429496729u && *v > '5')) return no("Not saved: over 4 GB, more than a file can be.");
                clen = clen * 10 + (u32)(*v - '0');
            }
        v = hv(head, "transfer-encoding:");
        if (v && lower_eq(v, "chunked", 7)) n = 2;
        if (s_dr == s_hard) (void)A->inv_drive(s_dr | 2);   /* the floppy in the drive now */
        if (!name_free()) return no("Not saved: no free name for it there.");
        s_done = s_said = 0;
        s_how = n == 1 ? 0 : n ? 1 : 2;
        s_ck.st = s_ck.line = s_ck.done = 0; s_ck.left = 0;
        if (s_how == 1) s_rn = s_rp + dechunk(&s_ck, s_rb + s_rp, s_rn - s_rp);   /* what came with the headers */
        s_size = s_how ? 0 : clen;
        return s_how || clen ? A->inv_pipe(s_path, s_how ? ~0u : clen, s_pb, fill, 0) : A->inv_write(s_path, s_pb, 0);
    }
    return no("Not saved: it keeps sending me somewhere else.");
}

/* ---- browzer's side ---------------------------------------------------------- */
int save_active(void) { return s_on != 0; }
/* Is the status line the save's to say: while it saves, and what came of
 * it until the next key (seen) -- over a picked link's address too. */
int save_told(int seen) { if (seen) s_told = 0; return s_told; }
int save_typing(void) { return s_on == 2; }

/* Ctrl+S on url: a folder for it, chosen on the status line. */
void save_open(const char *url)
{
    Url u;
    if (!url_parse(url, &u) || !(lower_eq(url, "http://", 7) || lower_eq(url, "https://", 8))) {
        wire("nothing to save");
        browzer_say("Nothing to save here: pick a link with tab.", C_ACCENT);
        return;
    }
    fmt_str(s_url, sizeof s_url, "%s", url);
    if (s_hard < 0) s_hard = A->disk_hard();
    s_on = 1;
    s_pick = -1;
    look();
}

/* The status line while choosing, and the keys under it; 0: none. */
const char *save_line(void)
{
    static char t[INV_PATH + NAME_BYTES + 80];
    if (s_on != 1 && s_on != 2) return 0;
    if (s_msg[0]) return s_msg;
    if (s_on == 2) fmt_str(t, sizeof t, "New folder in %s: %s_", where(), s_typed);
    else if (s_pick >= 0) fmt_str(t, sizeof t, "Save to: %s   > %s (%u of %u): enter opens it", where(), s_sub, (u32)s_pick + 1, (u32)s_nsub);
    else if (s_nsub) fmt_str(t, sizeof t, "Save to: %s   enter saves here, down picks one of its %u folder%s", where(), (u32)s_nsub, s_nsub == 1 ? "" : "s");
    else fmt_str(t, sizeof t, "Save to: %s   enter saves here", where());
    return t;
}
const char *save_keys(int w)
{
    s_wid = w;
    return s_on == 3 ? " \1esc\1 stops it "
         : s_on == 2 ? " \1enter\1 make it  \1esc\1 back "
         : s_on ? " \1enter\1 save here  \1up down\1 folder  \1bksp\1 up  \1tab\1 drive  \1n\1 new folder  \1esc\1 " : 0;
}
u8 save_col(void) { return s_msg[0] ? DRIVES_FAIL : C_ACCENT; }   /* while choosing, s_msg is only ever what failed */

void save_key(int k)
{
    static char p[INV_PATH];
    char *d = s_dirs[s_dr];
    int n = len(s_typed), ok;
    s_msg[0] = 0;
    if (s_on == 2) {                                 /* the new folder's name */
        if (k == K_ESC) s_on = 1;
        else if (k == K_BKSP) {
            const char *q = s_typed, *last = q;
            while (*q) { last = q; (void)a_ch_next(&q); }
            s_typed[last - s_typed] = 0;
        } else if (k == K_ENTER && n) {
            s_on = 1;
            if (!join(p, d, s_typed)) no("That is too many folders deep.");
            else if (!A->inv_mkdir(p)) fmt_str(s_msg, sizeof s_msg, "Not made: %s", A->inv_why());
            else { fmt_str(d, INV_PATH, "%s", p); s_pick = -1; look(); }
            if (s_msg[0]) wire(s_msg);
        } else if (k >= 32 && k < 0x110000 && n < 250) {
            int g = k < 128 ? k : a_from_unicode((unsigned)k);
            s_typed[n + a_ch_put(s_typed + n, g ? g : '_')] = 0;
        }
        return;
    }
    switch (k) {
    case K_UP: case K_DOWN:
        if (k == K_UP ? s_pick >= 0 : s_pick + 1 < s_nsub) { s_pick += k == K_UP ? -1 : 1; look(); }
        break;
    case K_ENTER: case K_RIGHT:
        if (s_pick < 0) { if (k == K_ENTER) goto save; break; }    /* no folder picked: enter saves into the one shown */
        if (join(p, d, s_sub)) { fmt_str(d, INV_PATH, "%s", p); s_pick = -1; look(); }
        else wire(s_msg + no("That is too many folders deep."));
        break;
    case K_BKSP: case K_LEFT:
        for (k = n = 0; d[k]; k++) if (d[k] == '/') n = k;
        d[n] = 0;
        s_pick = -1;
        look();
        break;
    case K_TAB:
        if (A->inv_drive(!s_dr) < 0) {
            (void)A->inv_drive(s_dr);
            wire(s_msg + no(s_dr == s_hard ? "There is no HDD to save to." : "There is no floppy in the drive."));
            break;
        }
        s_dr = !s_dr; s_pick = -1;
        look();
        break;
    case 'n': case 'N': s_on = 2; s_typed[0] = 0; break;
    case 'p': case 'P': case UK_SAVE:
    save:
        s_on = 3;
        s_msg[0] = 0;
        ok = fetch();
        A->conn_close();
        if (ok) fmt_str(s_msg, sizeof s_msg, "Saved %s to %s", s_name, where());
        else if (!s_msg[0]) fmt_str(s_msg, sizeof s_msg, "Not saved: %s", A->inv_why());
        s_on = 0;
        wire(s_msg);
        s_told = 1;
        browzer_say(s_msg, ok ? C_TEXT : DRIVES_FAIL);
        break;
    case K_ESC:
        s_on = 0;
        wire("Not saved.");
        s_told = 1;
        browzer_say("Not saved.", C_DIM);
        break;
    default: break;
    }
}
