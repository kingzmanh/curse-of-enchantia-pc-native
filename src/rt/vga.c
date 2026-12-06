#include <stdlib.h>
#include <stdio.h>
/* VGA as the game drives it: 256-colour planar memory (Mode X / unchained and
   mode 13h chain-4), sequencer map mask, graphics-controller latches and write
   modes, CRTC start address and row offset, DAC palette.  Turned into a 320x200
   RGB picture by vga_frame(). */
#include <string.h>
#include "cpu.h"
#include "dosrt.h"

static u8 plane[4][65536];
static u8 latch[4];
static u8 seq_idx, seq[8] = { 0, 0, 0x0f, 0, 0x0e };     /* [2] map mask, [4] memory mode (bit 3 chain-4) */
static u8 gc_idx, gc[9] = { 0, 0, 0, 0, 0, 0x40, 0x05, 0x0f, 0xff };
static u8 crtc_idx, crtc[0x19];
static u8 dac[256][3], dac_w, dac_r, dac_wc, dac_rc;
int vga_mode = 3;
u32 vga_start;                       /* latched at retrace (what is on screen) */
static u32 start_pending;
static int pal_dirty = 1;
u32 vga_pal[256];

static inline int chain4(void) { return (seq[4] & 8) != 0; }

u32 vga_rd8(u32 o)
{
    if (chain4()) { u32 p = o & 3, a = o >> 2; for (int i = 0; i < 4; i++) latch[i] = plane[i][a]; return plane[p][a]; }
    for (int i = 0; i < 4; i++) latch[i] = plane[i][o];
    if (gc[5] & 8) {                                    /* read mode 1: colour compare */
        u8 r = 0xff;
        for (int i = 0; i < 4; i++) if (gc[7] & (1 << i)) r &= ~(latch[i] ^ ((gc[2] & (1 << i)) ? 0xff : 0));
        return r;
    }
    return latch[gc[4] & 3];
}

static inline u8 alu(int i, u8 v)
{
    switch ((gc[3] >> 3) & 3) {
    case 1: return v & latch[i];
    case 2: return v | latch[i];
    case 3: return v ^ latch[i];
    }
    return v;
}

void vga_wr8(u32 o, u32 v)
{
    u8 mask = seq[2] & 0x0f;
    if (chain4()) { u32 p = o & 3; if (mask & (1 << p)) plane[p][o >> 2] = (u8)v; return; }
    int wm = gc[5] & 3;
    for (int i = 0; i < 4; i++) {
        if (!(mask & (1 << i))) continue;
        u8 r;
        if (wm == 1) r = latch[i];
        else {
            u8 d;
            if (wm == 0) {
                u8 rot = gc[3] & 7; u8 x = (u8)((v >> rot) | (v << (8 - rot)));
                d = (gc[1] & (1 << i)) ? ((gc[0] & (1 << i)) ? 0xff : 0) : x;
                d = alu(i, d);
                r = (d & gc[8]) | (latch[i] & ~gc[8]);
            } else if (wm == 2) {
                d = (v & (1 << i)) ? 0xff : 0; d = alu(i, d);
                r = (d & gc[8]) | (latch[i] & ~gc[8]);
            } else {
                u8 rot = gc[3] & 7; u8 x = (u8)((v >> rot) | (v << (8 - rot)));
                u8 bm = x & gc[8]; d = (gc[0] & (1 << i)) ? 0xff : 0;
                r = (d & bm) | (latch[i] & ~bm);
            }
        }
        plane[i][o] = r;
    }
}

void vga_set_mode(int m)
{
    vga_mode = m;
    if (m == 0x13) {
        memset(plane, 0, sizeof plane);
        seq[2] = 0x0f; seq[4] = 0x0e; gc[5] = 0x40; gc[6] = 0x05; gc[8] = 0xff; gc[3] = 0; gc[1] = 0;
        memset(crtc, 0, sizeof crtc); crtc[0x13] = 40; crtc[0x14] = 0x40; crtc[0x17] = 0xa3; crtc[0x09] = 0x41;
        for (int i = 0; i < 256; i++) dac[i][0] = dac[i][1] = dac[i][2] = 0;
        vga_start = start_pending = 0; pal_dirty = 1;
    }
}

u32 vga_in(u32 port)
{
    switch (port) {
    case 0x3c4: return seq_idx;
    case 0x3c5: return seq_idx < 8 ? seq[seq_idx] : 0xff;
    case 0x3ce: return gc_idx;
    case 0x3cf: return gc_idx < 9 ? gc[gc_idx] : 0xff;
    case 0x3d4: return crtc_idx;
    case 0x3d5: return crtc_idx < 0x19 ? crtc[crtc_idx] : 0xff;
    case 0x3c7: return 3;
    case 0x3c8: return dac_w;
    case 0x3c9: { u8 v = dac[dac_r][dac_rc]; if (++dac_rc == 3) { dac_rc = 0; dac_r++; } return v; }
    case 0x3da: return dos_retrace() ? 0x09 : 0x00;
    case 0x3cc: return 0xe3;
    }
    return 0xff;
}

void vga_out(u32 port, u32 v)
{
    v &= 0xff;
    switch (port) {
    case 0x3c0: { static int n; if (n++ < 20) host_log("attr 3c0 = %02x", v); } break;
    case 0x3c4: seq_idx = v & 7; break;
    case 0x3c5: seq[seq_idx] = v; break;
    case 0x3ce: gc_idx = v & 15; break;
    case 0x3cf: if (gc_idx < 9) gc[gc_idx] = v; break;
    case 0x3d4: crtc_idx = v & 0x1f; break;
    case 0x3d5:
        if (crtc_idx < 0x19) { static u8 seen[32]; if (!seen[crtc_idx] && crtc_idx != 0x0c && crtc_idx != 0x0d) { seen[crtc_idx] = 1; host_log("crtc %02x = %02x", crtc_idx, v); } crtc[crtc_idx] = v; }
        if (crtc_idx == 0x0c || crtc_idx == 0x0d) start_pending = (crtc[0x0c] << 8) | crtc[0x0d];
        break;
    case 0x3c7: dac_r = v; dac_rc = 0; break;
    case 0x3c8: dac_w = v; dac_wc = 0; break;
    case 0x3c9: dac[dac_w][dac_wc] = v & 63; if (++dac_wc == 3) { dac_wc = 0; dac_w++; } pal_dirty = 1; break;
    }
}

/* the CRTC latches the start address at the start of vertical retrace */
void vga_retrace(void)
{
    static double t0; static int flips, n;
    if (vga_start != start_pending) flips++;
    n++; double t = dos_now(); if (t - t0 >= 2.0) { if (getenv("ENCH_RATE")) host_log("page flips %.1f/s (retraces %.1f/s)", flips / (t - t0), n / (t - t0)); flips = n = 0; t0 = t; }
    vga_start = start_pending;
}

/* 320x200 picture, 0x00RRGGBB */
void vga_frame(u32 *out)
{
    if (pal_dirty) {
        for (int i = 0; i < 256; i++) {
            u32 r = dac[i][0] * 255 / 63, g = dac[i][1] * 255 / 63, b = dac[i][2] * 255 / 63;
            vga_pal[i] = (r << 16) | (g << 8) | b;
        }
        pal_dirty = 0;
    }
    if (vga_mode != 0x13) { memset(out, 0, 320 * 200 * 4); return; }
    u32 pitch = crtc[0x13] * 2;                 /* bytes per row in each plane (unchained) */
    int dbl = (crtc[0x09] & 0x80) || (crtc[0x09] & 0x1f) == 1 ? 1 : 0;   /* 200 lines from 400 */
    (void)dbl;
    if (chain4()) {
        for (int y = 0; y < 200; y++)
            for (int x = 0; x < 320; x++) {
                u32 a = (vga_start * 4 + y * 320 + x) & 0xffff;
                out[y * 320 + x] = vga_pal[plane[a & 3][a >> 2]];
            }
        return;
    }
    for (int y = 0; y < 200; y++) {
        u32 row = vga_start + y * pitch;
        for (int x = 0; x < 320; x++)
            out[y * 320 + x] = vga_pal[plane[x & 3][(row + (x >> 2)) & 0xffff]];
    }
}

void vga_dump_pal(const char *path) { FILE *f = fopen(path, "wb"); if (f) { fwrite(dac, 1, sizeof dac, f); fclose(f); } }

/* the displayed 320x200 colour indices and the palette, for the HD background matcher */
void vga_frame_idx(u8 *out)
{
    if (vga_mode != 0x13) { memset(out, 0, 320 * 200); return; }
    u32 pitch = crtc[0x13] * 2;
    if (chain4()) { for (int i = 0; i < 64000; i++) { u32 a = (vga_start * 4 + i) & 0xffff; out[i] = plane[a & 3][a >> 2]; } return; }
    for (int y = 0; y < 200; y++) { u32 row = vga_start + y * pitch; for (int x = 0; x < 320; x++) out[y * 320 + x] = plane[x & 3][(row + (x >> 2)) & 0xffff]; }
}
const u8 *vga_dac(void) { return &dac[0][0]; }

u32 vga_get_start(void) { return vga_start; }
