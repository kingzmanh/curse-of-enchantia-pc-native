/* The PC side of a real-mode DOS game: memory, the CPU glue the recompiled code
   needs, DOS (int 21h) on host files, BIOS video/keyboard, the mouse driver
   (int 33h), the timer and keyboard interrupts and the I/O ports. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <windows.h>
#include "cpu.h"
#include "dosrt.h"
#include "opl2.h"
#include "audio.h"
int sb_in(u32 port, int *v); int sb_out(u32 port, int v); int sb_vector(void); extern double sb_irq_due;

CPU cpu;
u8 *MEM;
u8 rt_parity_tab[256];
volatile int rt_irq_pending = 1;
u32 rt_tail_ret;
u32 rt_seg_base[64];
const FuncEnt *rt_functab;
int rt_nfuncs;
u32 rt_hr_n, rt_hr_k, rt_hr_rowtab;
u8 vga_planes[4][65536]; int vga_rd_plane; u8 vga_wr_mask; u8 *vga_capture;
extern const FuncEnt cu_functab[];
extern const int cu_nfuncs;

#define BIOS_SEG 0xf000           /* far addresses here are the runtime's own BIOS / DOS handlers */
int dos_quit;
static u16 load_seg, psp_seg;
static u32 dta;                   /* linear */
static LARGE_INTEGER qpf, qp0;
double dos_now(void) { LARGE_INTEGER t; QueryPerformanceCounter(&t); return (double)(t.QuadPart - qp0.QuadPart) / qpf.QuadPart; }

void host_log(const char *fmt, ...);

/* ---------------- function lookup ---------------- */
static void (*find_fn(u32 off))(void)
{
    u32 a = (1u << 16) | (off & 0xffff);
    int lo = 0, hi = rt_nfuncs - 1;
    while (lo <= hi) { int m = (lo + hi) / 2; if (rt_functab[m].addr == a) return rt_functab[m].fn; if (rt_functab[m].addr < a) lo = m + 1; else hi = m - 1; }
    return NULL;
}
static void missing(u32 seg, u32 off, u32 at, const char *how)
{
    char p[300]; snprintf(p, sizeof p, "%s/misses.txt", host_dir);
    FILE *f = fopen(p, "a"); if (f) { fprintf(f, "%04x\n", off); fclose(f); }
    host_log("MISSING CODE: %s to %04x:%04x from 1:%04x - added to misses.txt", how, seg, off, at & 0xffff);
    dos_quit = 2;
    exit(3);
}
static void bios_iret(void) { cpu.r[R_ESP] = (u16)(cpu.r[R_ESP] + 6); }

void rt_call_far(u32 sel, u32 off, u32 at)
{
    if (sel == load_seg) { void (*f)(void) = find_fn(off); if (!f) missing(sel, off, at, "call"); f(); return; }
    missing(sel, off, at, "far call outside the program");
}
void rt_jump_far(u32 sel, u32 off, u32 at)
{
    if (sel == BIOS_SEG) {             /* chain to the original handler: our BIOS, then iret */
        if (off == 8) WR32(0x46c, RD32(0x46c) + 1);
        bios_iret(); return;
    }
    rt_call_far(sel, off, at);
}
void rt_jump(u32 target, u32 at) { void (*f)(void) = find_fn(target & 0xffff); if (!f) missing(load_seg, target & 0xffff, at, "jump"); f(); }
void rt_call(u32 target, u32 at) { rt_jump(target, at); }
void rt_load_seg(int idx, u16 sel) { cpu.sreg[idx] = sel; cpu.sbase[idx] = (u32)sel << 4; }
u32 rt_sel_limit(u16 sel) { (void)sel; return 0xffff; }
void rt_unimpl(u32 at, const char *what)
{
    if (!strcmp(what, "hlt")) { Sleep(0); return; }
    host_log("unimplemented at 1:%04x: %s", at & 0xffff, what);
}
void rt_bad_code(u32 at) { host_log("bad code at 1:%04x", at & 0xffff); exit(4); }
void rt_fell_off(u32 at) { host_log("fell off the end of a function at 1:%04x", at & 0xffff); exit(4); }
void rt_noreturn(u32 at) { (void)at; exit(0); }
void rt_divide_error(u32 at) { host_log("divide error at 1:%04x", at & 0xffff); exit(4); }
void rt_magic_chain(u32 ra) { (void)ra; }
void rt_trace_enter(u32 f) { (void)f; }
void rt_trace_leave(u32 f) { (void)f; }
void rt_trace_at(u32 at) { host_log("trace 1:%04x ax=%04x bx=%04x cx=%04x dx=%04x si=%04x di=%04x ds=%04x es=%04x", at & 0xffff, cpu.r[0] & 0xffff, cpu.r[3] & 0xffff, cpu.r[1] & 0xffff, cpu.r[2] & 0xffff, cpu.r[6] & 0xffff, cpu.r[7] & 0xffff, cpu.sreg[S_DS], cpu.sreg[S_ES]); }
void rt_cursor_steady(u32 sp) { (void)sp; }
void rt_text_probe(u32 sp) { (void)sp; }
long double rt_fround(long double v) { return v; }
s64 rt_fist(long double v, int bits) { (void)bits; return (s64)v; }
void rt_fpu_save(u32 a) { (void)a; }
void rt_fpu_restore(u32 a) { (void)a; }

void rt_rep_movs16(int sz, u32 srcbase)
{
    u32 n = (u16)cpu.r[R_ECX];
    while (n) {
        u32 s = srcbase + (u16)cpu.r[R_ESI], d = cpu.sbase[S_ES] + (u16)cpu.r[R_EDI];
        if (sz == 1) WR8(d, RD8(s)); else if (sz == 2) WR16(d, RD16(s)); else WR32(d, RD32(s));
        u32 st = cpu.df ? (u32)-sz : (u32)sz;
        cpu.r[R_ESI] = (cpu.r[R_ESI] & 0xffff0000u) | (u16)(cpu.r[R_ESI] + st);
        cpu.r[R_EDI] = (cpu.r[R_EDI] & 0xffff0000u) | (u16)(cpu.r[R_EDI] + st);
        n--;
    }
    cpu.r[R_ECX] &= 0xffff0000u;
}
void rt_rep_stos16(int sz)
{
    u32 n = (u16)cpu.r[R_ECX], v = cpu.r[R_EAX];
    while (n) {
        u32 d = cpu.sbase[S_ES] + (u16)cpu.r[R_EDI];
        if (sz == 1) WR8(d, v); else if (sz == 2) WR16(d, v); else WR32(d, v);
        cpu.r[R_EDI] = (cpu.r[R_EDI] & 0xffff0000u) | (u16)(cpu.r[R_EDI] + (cpu.df ? (u32)-sz : (u32)sz));
        n--;
    }
    cpu.r[R_ECX] &= 0xffff0000u;
}

/* ---------------- DOS memory ---------------- */
typedef struct { u16 seg, size; int used; } Blk;
static Blk blk[64]; static int nblk;
static u16 mem_top = 0xa000;
static int blk_find(u16 seg) { for (int i = 0; i < nblk; i++) if (blk[i].used && blk[i].seg == seg) return i; return -1; }
static u16 largest_free(u16 *at)
{
    /* free space = gaps between used blocks, sorted */
    u16 best = 0, bseg = 0, cur = psp_seg;
    for (;;) {
        u16 next = mem_top; int ni = -1;
        for (int i = 0; i < nblk; i++) if (blk[i].used && blk[i].seg >= cur && blk[i].seg < next) { next = blk[i].seg; ni = i; }
        if (next - cur > best) { best = next - cur; bseg = cur; }
        if (ni < 0) break;
        cur = blk[ni].seg + blk[ni].size;
    }
    if (at) *at = bseg;
    return best;
}

/* ---------------- files ---------------- */
static FILE *fh[32];
static char cwd[128] = "";             /* relative to host_dir, DOS style */
static void host_path(u32 lin, char *out, int n)
{
    char d[128]; int k = 0;
    while (k < 127 && MEM[lin + k]) { d[k] = MEM[lin + k]; k++; }
    d[k] = 0;
    char *p = d;
    if (p[0] && p[1] == ':') p += 2;
    char rel[256];
    if (p[0] == '\\' || p[0] == '/') snprintf(rel, sizeof rel, "%s", p + 1);
    else if (cwd[0]) snprintf(rel, sizeof rel, "%s\\%s", cwd, p);
    else snprintf(rel, sizeof rel, "%s", p);
    snprintf(out, n, "%s\\game\\%s", host_dir, rel);
}

static char find_pat[300]; static HANDLE find_h = INVALID_HANDLE_VALUE;
static int find_fill(WIN32_FIND_DATAA *fd)
{
    for (;;) {
        if (!(fd->dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) break;
        if (!FindNextFileA(find_h, fd)) return 0;
    }
    WR8(dta + 0x15, 0x20); WR16(dta + 0x16, 0); WR16(dta + 0x18, 0);
    WR32(dta + 0x1a, fd->nFileSizeLow);
    char *n = fd->cAlternateFileName[0] ? fd->cAlternateFileName : fd->cFileName;
    int i = 0; for (; n[i] && i < 12; i++) WR8(dta + 0x1e + i, toupper((unsigned char)n[i]));
    WR8(dta + 0x1e + i, 0);
    return 1;
}

#define AX (cpu.r[R_EAX] & 0xffff)
#define AH ((cpu.r[R_EAX] >> 8) & 0xff)
#define AL (cpu.r[R_EAX] & 0xff)
#define BX (cpu.r[R_EBX] & 0xffff)
#define CX (cpu.r[R_ECX] & 0xffff)
#define DX (cpu.r[R_EDX] & 0xffff)
#define SETAX(v) (cpu.r[R_EAX] = (cpu.r[R_EAX] & 0xffff0000u) | ((v) & 0xffff))
#define SETAL(v) (cpu.r[R_EAX] = (cpu.r[R_EAX] & 0xffffff00u) | ((v) & 0xff))
#define SETBX(v) (cpu.r[R_EBX] = (cpu.r[R_EBX] & 0xffff0000u) | ((v) & 0xffff))
#define SETCX(v) (cpu.r[R_ECX] = (cpu.r[R_ECX] & 0xffff0000u) | ((v) & 0xffff))
#define SETDX(v) (cpu.r[R_EDX] = (cpu.r[R_EDX] & 0xffff0000u) | ((v) & 0xffff))
#define OK() (cpu.cf = 0)
#define FAIL(e) do { cpu.cf = 1; SETAX(e); } while (0)

static void int21(u32 at)
{
    if (getenv("ENCH_TRACE21") && AH != 0x2c && AH != 0x0b) host_log("int21 %02x at %x", AH, at);
    u32 ds = cpu.sbase[S_DS];
    switch (AH) {
    case 0x25: WR16(AL * 4, DX); WR16(AL * 4 + 2, cpu.sreg[S_DS]); return;
    case 0x35: SETBX(RD16(AL * 4)); rt_load_seg(S_ES, RD16(AL * 4 + 2)); return;
    case 0x2f: rt_load_seg(S_ES, (u16)(dta >> 4)); SETBX(dta & 15); return;
    case 0x1a: dta = ds + DX; return;
    case 0x30: SETAX(0x0005); SETBX(0); SETCX(0); return;
    case 0x2c: { SYSTEMTIME t; GetLocalTime(&t); SETCX((t.wHour << 8) | t.wMinute); SETDX((t.wSecond << 8) | (t.wMilliseconds / 10)); return; }
    case 0x2a: { SYSTEMTIME t; GetLocalTime(&t); SETCX(t.wYear); SETDX((t.wMonth << 8) | t.wDay); SETAL(t.wDayOfWeek); return; }
    case 0x3b: {                                  /* chdir */
        char d[128]; int k = 0; u32 l = ds + DX;
        while (k < 127 && MEM[l + k]) { d[k] = MEM[l + k]; k++; } d[k] = 0;
        char *p = d; if (p[0] && p[1] == ':') p += 2;
        if (!strcmp(p, "\\") || !p[0]) cwd[0] = 0;
        else if (p[0] == '\\') snprintf(cwd, sizeof cwd, "%s", p + 1);
        else if (!strcmp(p, "..")) { char *s = strrchr(cwd, '\\'); if (s) *s = 0; else cwd[0] = 0; }
        else { char t[128]; snprintf(t, sizeof t, "%s%s%s", cwd, cwd[0] ? "\\" : "", p); snprintf(cwd, sizeof cwd, "%s", t); }
        OK(); return;
    }
    case 0x3c: case 0x3d: {
        char p[300]; host_path(ds + DX, p, sizeof p);
        FILE *f = fopen(p, AH == 0x3c ? "w+b" : ((AL & 3) == 0 ? "rb" : "r+b"));
        if (!f) { host_log("open failed: %s", p); FAIL(2); return; }
        if (getenv("ENCH_TRACE21")) host_log("  open %s", p);
        if (AH == 0x3c || (AL & 3)) host_log("%s for writing: %s", AH == 0x3c ? "create" : "open", p);
        for (int i = 5; i < 32; i++) if (!fh[i]) { fh[i] = f; SETAX(i); OK(); return; }
        fclose(f); FAIL(4); return;
    }
    case 0x3e: if (BX < 32 && fh[BX]) { fclose(fh[BX]); fh[BX] = NULL; } OK(); return;
    case 0x3f: {
        if (BX >= 32 || !fh[BX]) { FAIL(6); return; }
        u32 n = CX, d = ds + DX, got = 0; u8 buf[4096];
        if (getenv("ENCH_TRACE21")) host_log("  read %u bytes to %05x (pos %ld)", n, d, ftell(fh[BX]));
        while (got < n) { u32 k = n - got < sizeof buf ? n - got : sizeof buf; u32 r = (u32)fread(buf, 1, k, fh[BX]); for (u32 i = 0; i < r; i++) WR8(d + got + i, buf[i]); got += r; if (r < k) break; }
        SETAX(got); OK(); return;
    }
    case 0x40: {
        if (BX == 1 || BX == 2) { SETAX(CX); OK(); return; }
        if (BX >= 32 || !fh[BX]) { FAIL(6); return; }
        u32 n = CX, d = ds + DX; for (u32 i = 0; i < n; i++) fputc(RD8(d + i), fh[BX]);
        SETAX(n); OK(); return;
    }
    case 0x42: {
        if (BX >= 32 || !fh[BX]) { FAIL(6); return; }
        long off = (long)((CX << 16) | DX);
        fseek(fh[BX], off, AL == 0 ? SEEK_SET : AL == 1 ? SEEK_CUR : SEEK_END);
        long pos = ftell(fh[BX]); SETAX(pos & 0xffff); SETDX(pos >> 16); OK(); return;
    }
    case 0x4e: {
        char p[300]; host_path(ds + DX, p, sizeof p);
        if (find_h != INVALID_HANDLE_VALUE) FindClose(find_h);
        WIN32_FIND_DATAA fd; find_h = FindFirstFileA(p, &fd);
        if (find_h == INVALID_HANDLE_VALUE || !find_fill(&fd)) { FAIL(18); return; }
        OK(); return;
    }
    case 0x4f: {
        WIN32_FIND_DATAA fd;
        if (find_h == INVALID_HANDLE_VALUE || !FindNextFileA(find_h, &fd) || !find_fill(&fd)) { FAIL(18); return; }
        OK(); return;
    }
    case 0x48: {
        u16 at2; u16 big = largest_free(&at2);
        if (BX > big || nblk >= 64) { SETBX(big); FAIL(8); return; }
        blk[nblk].seg = at2; blk[nblk].size = BX; blk[nblk].used = 1; nblk++;
        SETAX(at2); OK(); return;
    }
    case 0x49: { int i = blk_find(cpu.sreg[S_ES]); if (i >= 0) blk[i].used = 0; OK(); return; }
    case 0x4a: {
        int i = blk_find(cpu.sreg[S_ES]); if (i < 0) { FAIL(9); return; }
        blk[i].size = BX; OK(); return;
    }
    case 0x4c: dos_quit = 1; host_log("game exit, code %d", AL); exit(0);
    case 0x0b: SETAL(0); return;
    case 0x06: case 0x07: case 0x08: SETAL(0); return;
    case 0x0e: SETAL(26); return;
    case 0x19: SETAL(2); return;
    case 0x47: WR8(cpu.sbase[S_DS] + (cpu.r[R_ESI] & 0xffff), 0); OK(); return;
    }
    host_log("int 21h AH=%02x not implemented (at 1:%04x)", AH, at & 0xffff);
    cpu.cf = 1;
}

/* ---------------- keyboard / mouse / timer ---------------- */
static u8 kq[64]; static int kq_r, kq_w; static u8 port60;
static int mx = 160, my = 100, mbut, mpress[3], mmick_x, mmick_y;
static double timer_period = 1.0 / 18.2065, next_timer, next_frame;
static int pit_latch_low, pit_lo;
static int in_irq;

void dos_key_event(int sc, int down)
{
    if (sc > 0xff) { kq[kq_w++ & 63] = 0xe0; sc &= 0xff; }
    kq[kq_w++ & 63] = (u8)(down ? sc : (sc | 0x80));
}
void dos_mouse_move(int dx, int dy) { mmick_x += dx; mmick_y += dy; mx += dx; my += dy; if (mx < 0) mx = 0; if (mx > 319) mx = 319; if (my < 0) my = 0; if (my > 199) my = 199; }
void dos_set_mouse_pos(int x, int y) { mmick_x += (x - mx) * 2; mmick_y += (y - my) * 2; mx = x; my = y; }
void dos_mouse_pending(int *x, int *y) { *x = mmick_x; *y = mmick_y; }
void dos_mouse_button(int b, int down) { if (down && !(mbut & (1 << b))) mpress[b]++; if (down) mbut |= 1 << b; else mbut &= ~(1 << b); }

static void int33(void)
{
    switch (AX) {
    case 0: SETAX(0xffff); SETBX(2); return;
    case 1: case 2: return;
    case 3: SETBX(mbut); SETCX(mx * 2); SETDX(my); return;
    case 4: mx = CX / 2; my = DX; return;
    case 5: { int b = BX & 3; SETAX(mbut); SETBX(mpress[b]); mpress[b] = 0; SETCX(mx * 2); SETDX(my); return; }
    case 7: case 8: case 0x0f: case 0x1a: case 0x0c: return;
    case 0x0b: { static double t0; static int n; n++; double t = dos_now(); if (t - t0 >= 2.0) { if (getenv("ENCH_RATE")) host_log("mouse reads %.1f/s", n / (t - t0)); n = 0; t0 = t; } }
        SETCX(mmick_x); SETDX(mmick_y); mmick_x = mmick_y = 0; return;
    }
    host_log("int 33h AX=%04x not implemented", AX);
}

static void raise_irq(int vec)
{
    u32 seg = RD16(vec * 4 + 2), off = RD16(vec * 4);
    if (seg == BIOS_SEG) { if (vec == 8) WR32(0x46c, RD32(0x46c) + 1); if (vec == 9) port60 = kq_r != kq_w ? kq[kq_r++ & 63] : port60; return; }
    void (*f)(void) = find_fn(off);
    if (seg != load_seg || !f) missing(seg, off, 0, "interrupt");
    /* the interrupted code's flags and registers stay as they were */
    CPU save = cpu;
    u32 sp = cpu.r[R_ESP];
    u32 *r = cpu.r; (void)r;
    cpu.r[R_ESP] = (u16)(sp - 2); WR16(cpu.sbase[S_SS] + (u16)cpu.r[R_ESP], 0x202);
    cpu.r[R_ESP] = (u16)(cpu.r[R_ESP] - 2); WR16(cpu.sbase[S_SS] + (u16)cpu.r[R_ESP], BIOS_SEG);
    cpu.r[R_ESP] = (u16)(cpu.r[R_ESP] - 2); WR16(cpu.sbase[S_SS] + (u16)cpu.r[R_ESP], 0xfff0);
    in_irq++;
    f();
    in_irq--;
    u32 esp_after = cpu.r[R_ESP];
    if ((u16)esp_after != (u16)sp) host_log("irq %d handler left sp %04x (was %04x)", vec, esp_after & 0xffff, sp & 0xffff);
    cpu = save;
}

static double retrace_t0;
int dos_retrace(void) { double t = dos_now(); double ph = (t - retrace_t0) * 70.086; ph -= (int)ph; return ph > 0.92; }

void irq_poll(void)
{
    if (in_irq) return;
    double t = dos_now();
    if (t >= next_frame) {
        next_frame = t + 1.0 / 70.086;
        vga_retrace();
        host_frame();
    }
    if (kq_r != kq_w && RD16(9 * 4 + 2) == load_seg) {
        port60 = kq[kq_r++ & 63];
        raise_irq(9);
    }
    if (sb_irq_due && t >= sb_irq_due) {
        sb_irq_due = 0;
        if (RD16(sb_vector() * 4 + 2) == load_seg) raise_irq(sb_vector());
    }
    if (t >= next_timer) {
        next_timer += timer_period;
        if (t - next_timer > 0.5) next_timer = t + timer_period;
        raise_irq(8);
    }
}

/* ---------------- ports ---------------- */
static int opl_idx;
static void port_note(u32 port, u32 v, int out)
{
    static unsigned char seen[2][0x1000];
    if (port < 0x1000 && !seen[out][port]) { seen[out][port] = 1; host_log("port %s %03x (%02x)", out ? "out" : "in", port, v); }
}
u32 rt_in8(u32 port, u32 at)
{
    (void)at;
    if (port >= 0x3c0 && port <= 0x3df) { if (port == 0x3da) irq_poll(); return vga_in(port); }
    { int v; if (sb_in(port, &v)) return (u32)v & 0xff; }
    switch (port) {
    case 0x60: return port60;
    case 0x61: return 0;
    case 0x21: case 0x20: return 0;
    case 0x40: { double t = dos_now(); u32 c = (u32)(t * 1193182.0) & 0xffff; return pit_lo++ & 1 ? (~c >> 8) & 0xff : ~c & 0xff; }
    case 0x388: case 0x389: { static double last; double t = dos_now(); if (last) opl2_advance_timers(t - last); last = t; return opl2_status(); }
    case 0x201: return 0xf0;
    case 0x331: return 0x80;
    }
    port_note(port, 0, 0);
    return 0xff;
}
u32 rt_in16(u32 port, u32 at) { return rt_in8(port, at) | (rt_in8(port + 1, at) << 8); }
u32 rt_in32(u32 port, u32 at) { return rt_in16(port, at) | (rt_in16(port + 2, at) << 16); }
void rt_out8(u32 port, u32 v, u32 at)
{
    (void)at;
    v &= 0xff;
    if (port >= 0x3c0 && port <= 0x3df) { vga_out(port, v); return; }
    if (sb_out(port, (int)v)) return;
    switch (port) {
    case 0x43: pit_latch_low = 0; return;
    case 0x40: {
        static u32 div; if (!pit_latch_low) { div = v; pit_latch_low = 1; } else { div |= v << 8; pit_latch_low = 0;
            u32 d = div ? div : 65536; timer_period = d / 1193182.0; next_timer = dos_now() + timer_period; host_log("timer set to %.2f Hz", 1.0 / timer_period); }
        return;
    }
    case 0x388: opl_idx = v; return;
    case 0x389: audio_opl_write(opl_idx, v); return;
    case 0x20: case 0x21: case 0x61: return;
    }
    port_note(port, v, 1);
}
void rt_out16(u32 port, u32 v, u32 at) { rt_out8(port, v & 0xff, at); rt_out8(port + 1, (v >> 8) & 0xff, at); }
void rt_out32(u32 port, u32 v, u32 at) { rt_out16(port, v & 0xffff, at); rt_out16(port + 2, v >> 16, at); }

/* ---------------- interrupts from code ---------------- */
void rt_int(u32 n, u32 at)
{
    u32 seg = RD16(n * 4 + 2);
    if (seg == load_seg) { u32 off = RD16(n * 4); /* the game's own handler: run it like an interrupt */
        cpu.r[R_ESP] = (u16)(cpu.r[R_ESP] - 2); WR16(cpu.sbase[S_SS] + (u16)cpu.r[R_ESP], 0x202);
        cpu.r[R_ESP] = (u16)(cpu.r[R_ESP] - 2); WR16(cpu.sbase[S_SS] + (u16)cpu.r[R_ESP], BIOS_SEG);
        cpu.r[R_ESP] = (u16)(cpu.r[R_ESP] - 2); WR16(cpu.sbase[S_SS] + (u16)cpu.r[R_ESP], 0xfff0);
        void (*f)(void) = find_fn(off); if (!f) missing(seg, off, at, "int"); f(); return; }
    switch (n) {
    case 0x21: int21(at); return;
    case 0x33: int33(); return;
    case 0x10:
        if (AH == 0x00) { vga_set_mode(AL & 0x7f); return; }
        if (AH == 0x0f) { SETAX((40 << 8) | vga_mode); return; }
        if (AX == 0x1a00) { SETAL(0x1a); SETBX(0x08); return; }
        return;
    case 0x16:
        if (AH == 0x00 || AH == 0x10) { SETAX(0); return; }
        if (AH == 0x01 || AH == 0x11) { cpu.zf = 1; return; }
        if (AH == 0x02) { SETAL(0); return; }
        return;
    case 0x11: SETAX(0x4026); return;
    case 0x12: SETAX(640); return;
    case 0x1a: { u32 tk = RD32(0x46c); SETCX(tk >> 16); SETDX(tk & 0xffff); SETAL(0); return; }
    case 0x15: cpu.cf = 1; return;
    case 0x2f: SETAX(0); return;
    }
    host_log("int %02xh AX=%04x not implemented (at 1:%04x)", n, AX, at & 0xffff);
}

/* ---------------- start ---------------- */
void dos_run(const u8 *image, u32 imglen, u16 load, u16 cs, u16 ip, u16 ss, u16 sp, u16 minalloc)
{
    QueryPerformanceFrequency(&qpf); QueryPerformanceCounter(&qp0);
    MEM = calloc(1, 0x110000 + 0x10000);
    for (int i = 0; i < 256; i++) { int p = 0; for (int b = 0; b < 8; b++) p ^= (i >> b) & 1; rt_parity_tab[i] = !p; }
    rt_functab = cu_functab; rt_nfuncs = cu_nfuncs;
    load_seg = load; psp_seg = load - 0x10;
    rt_seg_base[1] = (u32)load << 4;
    memcpy(MEM + ((u32)load << 4), image, imglen);
    for (int v = 0; v < 256; v++) { WR16(v * 4, v); WR16(v * 4 + 2, BIOS_SEG); }   /* every vector -> our BIOS */
    /* PSP: int 20h, top of memory, empty command line */
    u32 psp = (u32)psp_seg << 4;
    WR16(psp, 0x20cd); WR16(psp + 2, mem_top); WR8(psp + 0x80, 0); WR8(psp + 0x81, 0x0d);
    dta = psp + 0x80;
    /* the program owns all memory, like DOS gives it; the game shrinks it with 4Ah */
    blk[0].seg = psp_seg; blk[0].size = mem_top - psp_seg; blk[0].used = 1; nblk = 1;
    (void)minalloc;
    WR32(0x46c, 0); WR16(0x463, 0x3d4); WR8(0x449, 3); WR16(0x44a, 80);
    memset(&cpu, 0, sizeof cpu);
    rt_load_seg(S_DS, psp_seg); rt_load_seg(S_ES, psp_seg);
    rt_load_seg(S_SS, ss + load); cpu.r[R_ESP] = sp;
    cpu.sreg[S_CS] = cs + load;
    next_timer = dos_now() + timer_period; next_frame = dos_now();
    void (*f)(void) = find_fn(ip);
    if (!f) missing(load, ip, 0, "entry");
    f();
    host_log("program returned");
}
