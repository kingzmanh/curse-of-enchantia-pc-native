/* Smooth mouse pointer.  The game redraws its screen only 4-11 times a second and draws the
   pointer as part of that, so the pointer moved in jumps.  On the main game screen the game's
   pointer routine (1:e9d8, called from 1:5206 and 1:eb30) now only records which pointer to show and
   where; the PC side draws it every displayed frame (70 a second) at the live mouse position.
   The icon bar, menus and every other caller still get the game's own routine. */
#include <string.h>
#include <stdlib.h>
#include "cpu.h"
#include "dosrt.h"

void cu_01_e9d8_orig(void);
void dos_mouse_pending(int *mx, int *my);
#define DS0 0x1f410u                     /* the game's data segment */
int smooth_pointer = 1;
static int active;                       /* main screen: we draw the pointer */
static u32 spr;                          /* linear address of the pointer sprite */
static int dx0, dy0, gx0, gy0;           /* where the game asked for it (page coords) and its mouse pos then */
static u32 page;                         /* page base in plane bytes */
static int idle;                         /* displayed frames since the game last asked */

void cu_01_e9d8(void)
{
    u32 sp = cpu.r[R_ESP] & 0xffff, ret = RD16(cpu.sbase[S_SS] + sp);
    { static int n; if (getenv("ENCH_PTR") && n++ < 20) host_log("e9d8 ret %04x es %04x vis %d", ret, cpu.sreg[S_ES], RD8(0x1f410 + 0x2c0a)); }
    if (!smooth_pointer || (ret != 0x5209 && ret != 0xeb33)) { active = 0; cu_01_e9d8_orig(); return; }
    u32 cs = cpu.sbase[S_CS];
    u16 es = cpu.sreg[S_ES];
    /* do what the game does with the pointer hidden: nothing to restore later */
    WR16(cs + (es == 0xa001 ? 0xeacf : 0xead3), 0);
    if (!RD8(DS0 + 0x2c0a)) active = 0;
    else {
        u32 bank = RD16(DS0 + 0x2c29), type = RD8(DS0 + 0x2c0b);
        spr = (bank + RD16(bank * 16 + type * 2)) * 16;
        dx0 = (s16)cpu.r[R_EAX]; dy0 = (s16)cpu.r[R_EBX];
        gx0 = (s16)RD16(DS0 + 0x9912); gy0 = (s16)RD16(DS0 + 0x9914);
        page = (es - 0xa000u) * 16;
        active = 1; idle = 0;
    }
    cpu.r[R_ESP] = (cpu.r[R_ESP] & 0xffff0000u) | ((sp + 2) & 0xffff);   /* ret */
}

void pointer_hide(void) { active = 0; }

/* draw onto the finished 320x200 frame (scale 1) or the 640x400 HD frame (scale 2) */
void pointer_draw(u32 *out, int scale, u32 vga_start, const u8 *dac)
{
    if (!active || ++idle > 700) return;    /* the game stopped its main screen (10 s): no pointer */
    /* live position: the game's own, plus the movement it will read next, inside its limits */
    int mx, my; dos_mouse_pending(&mx, &my);
    int gx = (s16)RD16(DS0 + 0x9912) + mx / 2, gy = (s16)RD16(DS0 + 0x9914) + my / 2;
    int lx0 = (s16)RD16(DS0 + 0x9916), lx1 = (s16)RD16(DS0 + 0x9918), ly0 = (s16)RD16(DS0 + 0x991a), ly1 = (s16)RD16(DS0 + 0x991c);
    if (gx < lx0) gx = lx0; if (gx > lx1) gx = lx1; if (gy < ly0) gy = ly0; if (gy > ly1) gy = ly1;
    int px = dx0 + gx - gx0, py = dy0 + gy - gy0;             /* page coords */
    if (getenv("ENCH_PTR")) host_log("ptr live %d,%d game %d,%d pend %d,%d draw %d,%d", gx, gy, (s16)RD16(DS0 + 0x9912), (s16)RD16(DS0 + 0x9914), mx, my, px, py);
    /* page coords -> screen: the shown start address is this page plus scroll */
    long off = (long)vga_start - (long)page; if (off > 0x4000) off -= 0x5860; if (off < -0x4000) off += 0x5860;
    int sy0 = (int)(off >= 0 ? off / 112 : -((-off + 111) / 112)), sx0 = (int)((off - (long)sy0 * 112) * 4);
    int ox = px - sx0, oy = py - sy0;
    /* the game's sprite format: w, h, 3 stream offsets, then 4 column streams (column%4 -> 0,3,2,1) */
    int w = RD16(spr), h = RD16(spr + 2);
    if (w <= 0 || w > 64 || h <= 0 || h > 64) return;
    u32 base = spr + 10, st[4] = { base, base + RD16(spr + 8), base + RD16(spr + 6), base + RD16(spr + 4) };
    int W = 320 * scale;
    for (int p = 0; p < 4; p++) {
        u32 q = st[p];
        for (int y = 0; y < h; y++) {
            int x = p;
            for (int guard = 0; guard < 64; guard++) {
                int c = (s8)RD8(q++); if (!c) break;
                if (c < 0) { x += -4 * c; continue; }
                for (int k = 0; k < c; k++, x += 4) {
                    u8 v = RD8(q++); int sx = ox + x, sy = oy + y;
                    if (x >= w || sx < 0 || sx >= 320 || sy < 0 || sy >= 200) continue;
                    u32 col = ((dac[v * 3] * 255 / 63) << 16) | ((dac[v * 3 + 1] * 255 / 63) << 8) | (dac[v * 3 + 2] * 255 / 63);
                    for (int j = 0; j < scale; j++) for (int i = 0; i < scale; i++) out[(sy * scale + j) * W + sx * scale + i] = col;
                }
            }
        }
    }
}
