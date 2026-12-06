/* HD backgrounds: AI-upscaled room pictures (hd/<ROOM>.hd, made by tools/make_hd.py).
   Each frame the screen's colour indices are matched against the original room pictures to
   find which room is showing and where (sideways scroll, icon bar pushing it down).  Where a
   screen pixel still equals the room picture, the 2x2 HD pixels are drawn; everything the
   game draws on top (Brad, objects, pointer, icon bar, text) stays the game's own pixels.
   Fades: each HD pixel is scaled by how far its colour is faded from the room palette. */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cpu.h"
#include "dosrt.h"

typedef struct { char name[16]; int w, h; u8 *idx; u8 pal[768]; u8 *rgb; } Room;
static Room rooms[64]; static int nrooms;
static int cur = -1, cur_dx, cur_dy;
int hd_enabled = 1;

void hd_init(void)
{
    char pat[300]; snprintf(pat, sizeof pat, "%s\\hd\\*.hd", host_dir);
    WIN32_FIND_DATAA fd; HANDLE h = FindFirstFileA(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (nrooms >= 64) break;
        char p[400]; snprintf(p, sizeof p, "%s\\hd\\%s", host_dir, fd.cFileName);
        FILE *f = fopen(p, "rb"); if (!f) continue;
        u8 hd[8]; Room *r = &rooms[nrooms];
        if (fread(hd, 1, 8, f) == 8 && !memcmp(hd, "ENHD", 4)) {
            r->w = hd[4] | hd[5] << 8; r->h = hd[6] | hd[7] << 8;
            r->idx = malloc(r->w * r->h); r->rgb = malloc(r->w * r->h * 12);
            if (fread(r->idx, 1, r->w * r->h, f) == (size_t)(r->w * r->h) && fread(r->pal, 1, 768, f) == 768 &&
                fread(r->rgb, 1, r->w * r->h * 12, f) == (size_t)(r->w * r->h * 12)) {
                snprintf(r->name, sizeof r->name, "%.*s", (int)(strchr(fd.cFileName, '.') - fd.cFileName), fd.cFileName);
                host_log("hd background: %s %dx%d", r->name, r->w, r->h); nrooms++;
            }
        }
        fclose(f);
    } while (FindNextFileA(h, &fd));
    FindClose(h);
}

/* share of sampled screen pixels that equal room r shown at (dx, dy) */
static int score(const u8 *s, Room *r, int dx, int dy)
{
    int hit = 0, n = 0;
    for (int y = 4; y < 200; y += 7) {
        int ry = y - dy; if (ry < 0 || ry >= r->h) continue;
        for (int x = 3; x < 320; x += 11) { n++; if (s[y * 320 + x] == r->idx[ry * r->w + x + dx]) hit++; }
    }
    return n > 40 ? hit * 100 / n : 0;
}

static int find(const u8 *s)
{
    if (cur >= 0 && score(s, &rooms[cur], cur_dx, cur_dy) >= 60) return 1;
    int best = 0;
    for (int i = 0; i < nrooms; i++) {
        Room *r = &rooms[i];
        for (int dy = 0; dy <= 40; dy++)
            for (int dx = 0; dx <= r->w - 320; dx++) {
                int sc = score(s, r, dx, dy);
                if (sc > best) { best = sc; cur = i; cur_dx = dx; cur_dy = dy; }
            }
    }
    if (best < 60) { cur = -1; return 0; }
    return 1;
}

/* s: 320x200 colour indices, dac: current palette (6-bit), out: 640x400.  0 = no HD room. */
int hd_compose(const u8 *s, const u8 *dac, u32 *out)
{
    if (!hd_enabled || !nrooms || !find(s)) return 0;
    Room *r = &rooms[cur];
    u32 pal[256];
    for (int i = 0; i < 256; i++) pal[i] = ((dac[i * 3] * 255 / 63) << 16) | ((dac[i * 3 + 1] * 255 / 63) << 8) | (dac[i * 3 + 2] * 255 / 63);
    /* fade per colour: current level against the room's own palette (fixed point /256) */
    int fade[256][3];
    for (int i = 0; i < 256; i++)
        for (int c = 0; c < 3; c++) { int o = r->pal[i * 3 + c]; fade[i][c] = o ? dac[i * 3 + c] * 256 / o : 256; if (fade[i][c] > 256) fade[i][c] = 256; }
    for (int y = 0; y < 200; y++) {
        int ry = y - cur_dy;
        for (int x = 0; x < 320; x++) {
            u8 v = s[y * 320 + x]; u32 *o = out + (y * 2) * 640 + x * 2;
            if (ry >= 0 && ry < r->h && v == r->idx[ry * r->w + x + cur_dx]) {
                for (int k = 0; k < 4; k++) {
                    int hx = (x + cur_dx) * 2 + (k & 1), hy = ry * 2 + (k >> 1);
                    const u8 *p = r->rgb + (hy * r->w * 2 + hx) * 3;
                    u32 R = p[0] * fade[v][0] >> 8, G = p[1] * fade[v][1] >> 8, B = p[2] * fade[v][2] >> 8;
                    o[(k >> 1) * 640 + (k & 1)] = (R << 16) | (G << 8) | B;
                }
            } else { u32 c = pal[v]; o[0] = o[1] = o[640] = o[641] = c; }
        }
    }
    return 1;
}
