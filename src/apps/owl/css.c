/* ===========================================================================
 * css.c -- a book's style sheets, as far as a page of letters can follow.
 *
 * From CSS 2.1, what changes how text is set on owl's page: font-size
 * (big letters for headings), font-weight, font-style, text-decoration,
 * text-align, text-indent, the margins above, below and to the left,
 * display: none, page breaks, capitals (text-transform, small-caps) and
 * lists without bullets.  Colours, fonts and the rest are passed over.
 *
 * A rule is kept for the last part of each selector when that part is a
 * tag, a class, or a tag and a class ("p", ".first", "p.first"); a part
 * with an id, a pseudo-class or an attribute in it says too little to be
 * used, and so does a bare tag after others ("div p": not every p).
 * @media and the other @-rules are passed over whole.  Every sheet is
 * read afresh for each chapter that names it: they are small.
 * ===========================================================================
 */
#include "owl.h"
#pragma GCC optimize("Os")       /* small over fast: read once a chapter */

#define RULES 1024
#define HASH  256
static Rule s_rule[RULES];
static u16  s_next[RULES], s_head[HASH], s_tail[HASH];   /* chains in each bucket, in the sheet's order; index + 1 */
static int  s_n;

void css_reset(void) { s_n = 0; memset(s_head, 0, sizeof s_head); }

static int lcase(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }

/* A name's sum.  A tag's in lower case and cut as lib/html cuts it. */
u32 css_sum(const char *s, int n, int lower)
{
    u32 h = 2166136261u;
    int i;
    if (lower && n > 11) n = 11;
    for (i = 0; i < n; i++) h = (h ^ (u8)(lower ? lcase((u8)s[i]) : s[i])) * 16777619u;
    return h ? h : 1;
}

static int bucket(u32 tag, u32 cls) { return (int)((tag * 31u + cls) & (HASH - 1)); }

const Rule *css_next(const Rule *after, u32 tag, u32 cls)
{
    int i = after ? s_next[after - s_rule] : s_head[bucket(tag, cls)];
    for (; i; i = s_next[i - 1])
        if (s_rule[i - 1].tag == tag && s_rule[i - 1].cls == cls) return &s_rule[i - 1];
    return 0;
}

static void add(const Rule *r, u32 tag, u32 cls)
{
    int b = bucket(tag, cls);
    if (s_n >= RULES) return;
    s_rule[s_n] = *r;
    s_rule[s_n].tag = tag; s_rule[s_n].cls = cls;
    s_next[s_n] = 0;
    if (s_head[b]) s_next[s_tail[b] - 1] = (u16)(s_n + 1); else s_head[b] = (u16)(s_n + 1);
    s_tail[b] = (u16)(s_n + 1);
    s_n++;
}

static int space(int c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f'; }
static int namec(int c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c >= 0x80; }

/* Past spaces and comments. */
static u32 skip(const u8 *s, u32 n, u32 i)
{
    for (;;) {
        while (i < n && space(s[i])) i++;
        if (i + 1 < n && s[i] == '/' && s[i + 1] == '*') {
            i += 2;
            while (i + 1 < n && !(s[i] == '*' && s[i + 1] == '/')) i++;
            i = i + 2 > n ? n : i + 2;
            continue;
        }
        return i;
    }
}

/* One selector (no commas) for the rule r. */
static void selector(const char *s, int n, const Rule *r)
{
    int a, i, tn = 0, cls = -1, cn = 0, classes = 0, before;
    while (n && space((u8)s[n - 1])) n--;
    while (n && space((u8)*s)) s++, n--;
    for (a = n; a > 0 && !space((u8)s[a - 1]) && s[a - 1] != '>' && s[a - 1] != '+' && s[a - 1] != '~'; a--) { }
    before = a > 0;                          /* others before it: "div p" */
    s += a; n -= a;
    if (n && *s == '*') { s++; n--; }
    while (tn < n && namec((u8)s[tn])) tn++;
    for (i = tn; i < n; ) {
        if (s[i] != '.') return;             /* an id, a pseudo-class, an attribute */
        if (classes++) return;               /* two classes at once */
        cls = ++i;
        while (i < n && namec((u8)s[i])) i++;
        cn = i - cls;
        if (!cn) return;
    }
    if ((!tn && cls < 0) || (before && cls < 0)) return;
    add(r, tn ? css_sum(s, tn, 1) : 0, cls >= 0 ? css_sum(s + cls, cn, 0) : 0);
}

/* A length in hundredths of an em: em and % of the letters around, px,
 * and pt of the page's (16 px to an em).  *abs: 1 if of the page.
 * pct: what 100% is, in hundredths of an em. */
static int length(const char *v, int *abs, int pct)
{
    int neg = 0, x = 0, f = 0, d = 1;
    if (abs) *abs = 0;
    if (*v == '-') { neg = 1; v++; } else if (*v == '+') v++;
    if (!((*v >= '0' && *v <= '9') || *v == '.')) return 0;
    while (*v >= '0' && *v <= '9') { if (x < 100000) x = x * 10 + (*v - '0'); v++; }
    if (*v == '.') { v++; while (*v >= '0' && *v <= '9') { if (d < 100) { f = f * 10 + (*v - '0'); d *= 10; } v++; } }
    x = x * 100 + f * 100 / d;               /* hundredths of the number */
    if (*v == '%') x = x * pct / 10000;
    else if (v[0] == 'e' && v[1] == 'x') x /= 2;
    else if (v[0] == 'e' || v[0] == 'r') { }          /* em, rem */
    else {
        if (abs) *abs = 1;
        x = v[0] == 'p' && v[1] == 't' ? x / 12 : x / 16;     /* pt, else px */
    }
    return neg ? -x : x;
}

static int has(const char *v, const char *w)
{
    int n = 0, i;
    while (w[n]) n++;
    for (; *v; v++) {
        for (i = 0; i < n && v[i] == w[i]; i++) { }
        if (i == n) return 1;
    }
    return 0;
}

static void say(Rule *r, u16 bit, int on)
{
    r->set |= bit;
    if (on) r->val |= bit; else r->val &= (u16)~bit;
}

static void font_size(Rule *r, const char *v)
{
    static const struct { char k[9]; u8 size, abs; } kw[] = {
        { "xx-small", 60, 1 }, { "x-small", 75, 1 }, { "small", 89, 1 }, { "medium", 100, 1 }, { "large", 120, 1 },
        { "x-large", 150, 1 }, { "xx-large", 200, 1 }, { "larger", 120, 0 }, { "smaller", 83, 0 },
    };
    u32 i;
    int abs, x;
    for (i = 0; i < sizeof kw / sizeof kw[0]; i++)
        if (same_ci(v, kw[i].k)) { r->size = (u16)(kw[i].size | (kw[i].abs ? SZ_ABS : 0)); return; }
    x = length(v, &abs, 100);
    if (x > 0) r->size = (u16)((x > 2000 ? 2000 : x) | (abs ? SZ_ABS : 0));
}

static int weight_bold(const char *v) { return has(v, "bold") || (v[0] >= '6' && v[0] <= '9' && v[1] == '0' && v[2] == '0'); }

/* "name: value; ..." into r, which starts empty. */
void css_decls(const char *s, u32 n, Rule *r)
{
    u32 i = 0;
    memset(r, 0, sizeof *r);
    r->align = -1;
    while (i < n) {
        char name[24], v[64];
        int k = 0, m = 0;
        i = skip((const u8 *)s, n, i);
        while (i < n && (namec((u8)s[i])) && k < (int)sizeof name - 1) name[k++] = (char)lcase((u8)s[i++]);
        name[k] = 0;
        i = skip((const u8 *)s, n, i);
        if (i >= n || s[i] != ':') {         /* not a declaration: on to the next */
            while (i < n && s[i] != ';') i++;
            i++;
            continue;
        }
        i = skip((const u8 *)s, n, i + 1);
        while (i < n && s[i] != ';') {
            if (m < (int)sizeof v - 1 && !(s[i] == '/' && i + 1 < n && s[i + 1] == '*')) v[m++] = (char)lcase((u8)s[i]);
            i++;
        }
        i++;
        while (m && (space((u8)v[m - 1]) || v[m - 1] == '}')) m--;
        v[m] = 0;
        if (has(v, "!important")) { int j; for (j = 0; v[j] && v[j] != '!'; j++) { } v[j] = 0; while (j && space((u8)v[j - 1])) v[--j] = 0; }

        if (same_ci(name, "font-weight")) say(r, B_BOLD, weight_bold(v));
        else if (same_ci(name, "font-style")) say(r, B_ITAL, has(v, "italic") || has(v, "oblique"));
        else if (same_ci(name, "text-decoration") || same_ci(name, "text-decoration-line")) say(r, B_UNDER, has(v, "underline"));
        else if (same_ci(name, "text-align")) r->align = (signed char)(has(v, "center") ? 1 : has(v, "right") || has(v, "end") ? 2 : 0);
        else if (same_ci(name, "text-indent")) say(r, B_INDENT, length(v, 0, 3600) > 20);
        else if (same_ci(name, "margin-top") || same_ci(name, "padding-top")) say(r, B_MTOP, length(v, 0, 3600) >= 30);
        else if (same_ci(name, "margin-bottom") || same_ci(name, "padding-bottom")) say(r, B_MBOT, length(v, 0, 3600) >= 30);
        else if (same_ci(name, "margin-left")) say(r, B_LEFT, length(v, 0, 3600) >= 100);
        else if (same_ci(name, "margin")) {   /* top, right, bottom, left: one to four of them */
            int w[4], c = 0, j = 0;
            while (v[j] && c < 4) {
                while (space((u8)v[j])) j++;
                if (!v[j]) break;
                w[c++] = length(v + j, 0, 3600);
                while (v[j] && !space((u8)v[j])) j++;
            }
            if (c) {
                say(r, B_MTOP, w[0] >= 30);
                say(r, B_MBOT, w[c > 2 ? 2 : 0] >= 30);
                say(r, B_LEFT, w[c > 3 ? 3 : c > 1 ? 1 : 0] >= 100);
            }
        }
        else if (same_ci(name, "display")) say(r, B_HIDE, has(v, "none"));
        else if (same_ci(name, "page-break-before") || same_ci(name, "break-before"))
            say(r, B_PAGE, has(v, "always") || has(v, "page") || has(v, "left") || has(v, "right"));
        else if (same_ci(name, "text-transform")) say(r, B_CAPS, has(v, "uppercase"));
        else if (same_ci(name, "font-variant") || same_ci(name, "font-variant-caps")) say(r, B_CAPS, has(v, "small-caps"));
        else if (same_ci(name, "list-style-type") || same_ci(name, "list-style")) say(r, B_NOMARK, has(v, "none"));
        else if (same_ci(name, "font-size")) font_size(r, v);
    }
}

/* A style sheet, or a <style>'s text. */
void css_sheet(const u8 *s, u32 n)
{
    u32 i = 0;
    while (i < n) {
        u32 a, b, c, d;
        i = skip(s, n, i);
        if (i >= n) break;
        if (s[i] == '@' || s[i] == '}') {    /* an @-rule: to its ';', or past its block */
            int depth = 0;
            if (s[i] == '}') { i++; continue; }
            for (; i < n; i++) {
                if (s[i] == ';' && !depth) { i++; break; }
                if (s[i] == '{') depth++;
                else if (s[i] == '}' && --depth <= 0) { i++; break; }
            }
            continue;
        }
        a = i;
        while (i < n && s[i] != '{' && s[i] != '}') i++;
        if (i >= n) break;
        if (s[i] == '}') { i++; continue; }
        b = i; c = ++i;
        while (i < n && s[i] != '}') i++;
        d = i;
        if (i < n) i++;
        {
            Rule r;
            u32 k = a;
            css_decls((const char *)s + c, d - c, &r);
            if (!r.set && !r.size && r.align < 0) continue;
            while (k < b) {                   /* each selector the rule is for */
                u32 e = k;
                while (e < b && s[e] != ',') e++;
                selector((const char *)s + k, (int)(e - k), &r);
                k = e + 1;
            }
        }
    }
}
