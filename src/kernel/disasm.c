/* ===========================================================================
 * disasm.c -- one x86 instruction as words, for the HUD's window on the
 * processor ("mov eax,[ebx+8]").
 *
 * 32-bit code only, Intel's order (where first, then what), numbers in hex
 * without 0x.  The instructions a C compiler for a 486 makes, the string
 * ones, the jumps and calls with where they go, the system's own (cli,
 * hlt, in, out, cpuid, rdtsc).  The floating-point unit's are named "fpu"
 * and the rest of what this does not know is shown as its first byte, db.
 * It never reads more than 15 bytes, which is the longest an instruction
 * can be.
 * ===========================================================================
 */
#include "flopos.h"

static const char *const R32[8] = { "eax", "ecx", "edx", "ebx", "esp", "ebp", "esi", "edi" };
static const char *const R16[8] = { "ax", "cx", "dx", "bx", "sp", "bp", "si", "di" };
static const char *const R8[8]  = { "al", "cl", "dl", "bl", "ah", "ch", "dh", "bh" };
static const char *const ALU[8] = { "add", "or", "adc", "sbb", "and", "sub", "xor", "cmp" };
static const char *const SHF[8] = { "rol", "ror", "rcl", "rcr", "shl", "shr", "sal", "sar" };
static const char *const G3[8]  = { "test", "test", "not", "neg", "mul", "imul", "div", "idiv" };
static const char *const CC[16] = { "o", "no", "b", "ae", "e", "ne", "be", "a",
                                    "s", "ns", "p", "np", "l", "ge", "le", "g" };

typedef struct {
    const u8 *p;                         /* the next byte                   */
    int n, w16;                          /* bytes taken; an operand-size prefix */
    char *o;
    int at, cap;
} D;

static u32 b8(D *d)  { d->n++; return *d->p++; }
static u32 b32(D *d) { u32 v = d->p[0] | (d->p[1] << 8) | ((u32)d->p[2] << 16) | ((u32)d->p[3] << 24); d->p += 4; d->n += 4; return v; }
static u32 b16(D *d) { u32 v = d->p[0] | (d->p[1] << 8); d->p += 2; d->n += 2; return v; }

static void put(D *d, const char *s) { while (*s && d->at < d->cap - 1) d->o[d->at++] = *s++; d->o[d->at] = 0; }
static void hex(D *d, u32 v)
{
    char t[12];
    fmt_str(t, sizeof t, "%x", v);
    put(d, t);
}
static void reg(D *d, int r, int size) { put(d, size == 1 ? R8[r & 7] : d->w16 ? R16[r & 7] : R32[r & 7]); }

/* The other side of a ModR/M byte: a register, or a place in memory. */
static void rm(D *d, u32 m, int size)
{
    u32 mod = m >> 6, r = m & 7;
    s32 disp = 0;
    int any = 0;
    if (mod == 3) { reg(d, (int)r, size); return; }
    put(d, "[");                         /* the size shows in the register beside it, mostly */
    if (r == 4) {                        /* a SIB byte follows              */
        u32 s = b8(d), base = s & 7, idx = (s >> 3) & 7, sc = s >> 6;
        if (!(base == 5 && mod == 0)) { put(d, R32[base]); any = 1; }
        if (idx != 4) {
            if (any) put(d, "+");
            put(d, R32[idx]);
            if (sc) { put(d, "*"); hex(d, 1u << sc); }
            any = 1;
        }
        if (base == 5 && mod == 0) disp = (s32)b32(d);
    } else if (r == 5 && mod == 0) disp = (s32)b32(d);
    else { put(d, R32[r]); any = 1; }
    if (mod == 1) disp = (s8)b8(d);
    else if (mod == 2) disp = (s32)b32(d);
    if (disp || !any) {
        if (any) put(d, disp < 0 ? "-" : "+");
        hex(d, disp < 0 && any ? (u32)-disp : (u32)disp);
    }
    put(d, "]");
}

static void imm(D *d, int size) { hex(d, size == 1 ? b8(d) : d->w16 ? b16(d) : b32(d)); }

/* Where a jump goes: from the end of the instruction. */
static void rel(D *d, u32 eip, int size)
{
    s32 o = size == 1 ? (s8)b8(d) : (s32)b32(d);
    hex(d, eip + (u32)d->n + (u32)o);
}

/* "op dst,src" with the ModR/M byte: dir 0 is rm,reg; 1 is reg,rm. */
static void two(D *d, const char *op, int size, int dir)
{
    u32 m = b8(d);
    put(d, op); put(d, " ");
    if (dir) { reg(d, (int)(m >> 3), size); put(d, ","); rm(d, m, size); }
    else     { rm(d, m, size); put(d, ","); reg(d, (int)(m >> 3), size); }
}

static void op0f(D *d, u32 eip)
{
    u32 c = b8(d), m;
    if (c >= 0x80 && c <= 0x8F) { put(d, "j"); put(d, CC[c & 15]); put(d, " "); rel(d, eip, 4); return; }
    if (c >= 0x90 && c <= 0x9F) { m = b8(d); put(d, "set"); put(d, CC[c & 15]); put(d, " "); rm(d, m, 1); return; }
    switch (c) {
    case 0x31: put(d, "rdtsc"); return;
    case 0xA2: put(d, "cpuid"); return;
    case 0xAF: two(d, "imul", 4, 1); return;
    case 0xB6: case 0xBE: m = b8(d); put(d, c == 0xB6 ? "movzx " : "movsx "); reg(d, (int)(m >> 3), 4); put(d, ","); rm(d, m, 1); return;
    case 0xB7: case 0xBF: m = b8(d); put(d, c == 0xB7 ? "movzx " : "movsx "); put(d, R32[(m >> 3) & 7]); put(d, ",");
                          d->w16 = 1; rm(d, m, 2); d->w16 = 0; return;
    case 0xA3: two(d, "bt", 4, 0); return;
    case 0xAB: two(d, "bts", 4, 0); return;
    case 0xB3: two(d, "btr", 4, 0); return;
    case 0xA4: case 0xAC: two(d, c == 0xA4 ? "shld" : "shrd", 4, 0); put(d, ","); hex(d, b8(d)); return;
    case 0xA5: case 0xAD: two(d, c == 0xA5 ? "shld" : "shrd", 4, 0); put(d, ",cl"); return;
    case 0x00: case 0x01: m = b8(d); put(d, "sys "); rm(d, m, 4); return;
    default: put(d, "db 0f "); hex(d, c); return;
    }
}

/* The instruction at p, which is at address eip, as words into out.
 * Returns its length in bytes. */
int disasm(const u8 *p, u32 eip, char *out, int cap)
{
    D d;
    u32 c, m;
    int rep = 0;
    d.p = p; d.n = 0; d.w16 = 0; d.o = out; d.at = 0; d.cap = cap;
    out[0] = 0;
    for (;;) {                           /* prefixes                        */
        c = *d.p;
        if (c == 0x66) d.w16 = 1;
        else if (c == 0xF3 || c == 0xF2) rep = (int)c;
        else if (c == 0xF0) put(&d, "lock ");
        else if (!(c == 0x26 || c == 0x2E || c == 0x36 || c == 0x3E || c == 0x64 || c == 0x65)) break;
        b8(&d);
        if (d.n > 4) break;
    }
    c = b8(&d);
    if (rep && ((c >= 0xA4 && c <= 0xA7) || (c >= 0xAA && c <= 0xAF))) put(&d, rep == 0xF3 ? "rep " : "repne ");
    if (c < 0x40 && (c & 7) < 6) {       /* add or adc sbb and sub xor cmp  */
        const char *op = ALU[c >> 3];
        switch (c & 7) {
        case 0: two(&d, op, 1, 0); break;
        case 1: two(&d, op, 4, 0); break;
        case 2: two(&d, op, 1, 1); break;
        case 3: two(&d, op, 4, 1); break;
        case 4: put(&d, op); put(&d, " al,"); imm(&d, 1); break;
        default: put(&d, op); put(&d, d.w16 ? " ax," : " eax,"); imm(&d, 4); break;
        }
        return d.n;
    }
    if (c >= 0x40 && c <= 0x5F) {
        static const char *const ops[4] = { "inc ", "dec ", "push ", "pop " };
        put(&d, ops[(c - 0x40) >> 3]); reg(&d, (int)c, 4);
        return d.n;
    }
    if (c >= 0x70 && c <= 0x7F) { put(&d, "j"); put(&d, CC[c & 15]); put(&d, " "); rel(&d, eip, 1); return d.n; }
    if (c >= 0x91 && c <= 0x97) { put(&d, "xchg eax,"); reg(&d, (int)c, 4); return d.n; }
    if (c >= 0xB0 && c <= 0xB7) { put(&d, "mov "); reg(&d, (int)c, 1); put(&d, ","); imm(&d, 1); return d.n; }
    if (c >= 0xB8 && c <= 0xBF) { put(&d, "mov "); reg(&d, (int)c, 4); put(&d, ","); imm(&d, 4); return d.n; }
    if (c >= 0xD8 && c <= 0xDF) { m = b8(&d); put(&d, "fpu "); if ((m >> 6) != 3) rm(&d, m, 4); return d.n; }
    switch (c) {
    case 0x0F: op0f(&d, eip); break;
    case 0x60: put(&d, "pusha"); break;
    case 0x61: put(&d, "popa"); break;
    case 0x68: put(&d, "push "); imm(&d, 4); break;
    case 0x6A: put(&d, "push "); hex(&d, b8(&d)); break;
    case 0x69: case 0x6B: two(&d, "imul", 4, 1); put(&d, ","); imm(&d, c == 0x6B ? 1 : 4); break;
    case 0x80: case 0x81: case 0x83:
        m = b8(&d); put(&d, ALU[(m >> 3) & 7]); put(&d, " "); rm(&d, m, c == 0x80 ? 1 : 4); put(&d, ",");
        imm(&d, c == 0x81 ? 4 : 1); break;
    case 0x84: two(&d, "test", 1, 0); break;
    case 0x85: two(&d, "test", 4, 0); break;
    case 0x86: two(&d, "xchg", 1, 0); break;
    case 0x87: two(&d, "xchg", 4, 0); break;
    case 0x88: two(&d, "mov", 1, 0); break;
    case 0x89: two(&d, "mov", 4, 0); break;
    case 0x8A: two(&d, "mov", 1, 1); break;
    case 0x8B: two(&d, "mov", 4, 1); break;
    case 0x8D: two(&d, "lea", 4, 1); break;
    case 0x8F: m = b8(&d); put(&d, "pop "); rm(&d, m, 4); break;
    case 0x90: put(&d, rep == 0xF3 ? "pause" : "nop"); break;
    case 0x98: put(&d, "cwde"); break;
    case 0x99: put(&d, "cdq"); break;
    case 0x9C: put(&d, "pushf"); break;
    case 0x9D: put(&d, "popf"); break;
    case 0xA0: put(&d, "mov al,["); hex(&d, b32(&d)); put(&d, "]"); break;
    case 0xA1: put(&d, "mov eax,["); hex(&d, b32(&d)); put(&d, "]"); break;
    case 0xA2: put(&d, "mov ["); hex(&d, b32(&d)); put(&d, "],al"); break;
    case 0xA3: put(&d, "mov ["); hex(&d, b32(&d)); put(&d, "],eax"); break;
    case 0xA4: put(&d, "movsb"); break;
    case 0xA5: put(&d, d.w16 ? "movsw" : "movsd"); break;
    case 0xA8: put(&d, "test al,"); imm(&d, 1); break;
    case 0xA9: put(&d, "test eax,"); imm(&d, 4); break;
    case 0xAA: put(&d, "stosb"); break;
    case 0xAB: put(&d, d.w16 ? "stosw" : "stosd"); break;
    case 0xAC: put(&d, "lodsb"); break;
    case 0xAD: put(&d, "lodsd"); break;
    case 0xC0: case 0xC1: case 0xD0: case 0xD1: case 0xD2: case 0xD3:
        m = b8(&d); put(&d, SHF[(m >> 3) & 7]); put(&d, " "); rm(&d, m, (c & 1) ? 4 : 1); put(&d, ",");
        if (c <= 0xC1) hex(&d, b8(&d)); else if (c <= 0xD1) put(&d, "1"); else put(&d, "cl");
        break;
    case 0xC2: put(&d, "ret "); hex(&d, b16(&d)); break;
    case 0xC3: put(&d, "ret"); break;
    case 0xC6: case 0xC7: m = b8(&d); put(&d, "mov "); rm(&d, m, c == 0xC6 ? 1 : 4); put(&d, ","); imm(&d, c == 0xC6 ? 1 : 4); break;
    case 0xC9: put(&d, "leave"); break;
    case 0xCC: put(&d, "int3"); break;
    case 0xCD: put(&d, "int "); hex(&d, b8(&d)); break;
    case 0xCF: put(&d, "iret"); break;
    case 0xE4: put(&d, "in al,"); hex(&d, b8(&d)); break;
    case 0xE6: put(&d, "out "); hex(&d, b8(&d)); put(&d, ",al"); break;
    case 0xE8: put(&d, "call "); rel(&d, eip, 4); break;
    case 0xE9: put(&d, "jmp "); rel(&d, eip, 4); break;
    case 0xEB: put(&d, "jmp "); rel(&d, eip, 1); break;
    case 0xEC: put(&d, "in al,dx"); break;
    case 0xED: put(&d, "in eax,dx"); break;
    case 0xEE: put(&d, "out dx,al"); break;
    case 0xEF: put(&d, "out dx,eax"); break;
    case 0xF4: put(&d, "hlt"); break;
    case 0xF6: case 0xF7:
        m = b8(&d); put(&d, G3[(m >> 3) & 7]); put(&d, " "); rm(&d, m, c == 0xF6 ? 1 : 4);
        if (((m >> 3) & 7) < 2) { put(&d, ","); imm(&d, c == 0xF6 ? 1 : 4); }
        break;
    case 0xFA: put(&d, "cli"); break;
    case 0xFB: put(&d, "sti"); break;
    case 0xFC: put(&d, "cld"); break;
    case 0xFD: put(&d, "std"); break;
    case 0xFE: m = b8(&d); put(&d, ((m >> 3) & 7) ? "dec " : "inc "); rm(&d, m, 1); break;
    case 0xFF: {
        static const char *const g5[8] = { "inc ", "dec ", "call ", "callf ", "jmp ", "jmpf ", "push ", "db ff " };
        m = b8(&d); put(&d, g5[(m >> 3) & 7]); rm(&d, m, 4); break;
    }
    default: put(&d, "db "); hex(&d, c); break;
    }
    return d.n;
}
