/* Sound Blaster (DSP 2.01) at 220h, IRQ 5, DMA 1 - what the game's own driver
   looks for.  DMA blocks the game starts are copied out of memory into a ring
   the mixer plays at the DSP rate; the "block done" interrupt is raised when
   that block's playing time has passed. */
#include <windows.h>
#include <string.h>
#include "cpu.h"
#include "dosrt.h"
#include "audio.h"

#define SB_BASE 0x220
#define SB_VEC  0x0d             /* IRQ 5 */

/* 8237 channel 1 */
static int ff; static u32 dma_addr, dma_count; static int dma_page, dma_masked = 1;
/* DSP */
static int reset_hi, cmd, nargs, args[4], nargc;
static unsigned char outq[16]; static int out_r, out_w;
static int speaker = 1;
static double rate = 11025;
double sb_irq_due;
/* sample ring */
static CRITICAL_SECTION cs; static int cs_ok;
static unsigned char ring[1 << 17]; static unsigned rr, rw;

static void out_push(int v) { outq[out_w++ & 15] = (unsigned char)v; }

static int pull(unsigned char *d, int n)
{
    EnterCriticalSection(&cs);
    int k = 0;
    while (k < n && rr != rw) d[k++] = ring[rr++ & ((1 << 17) - 1)];
    LeaveCriticalSection(&cs);
    while (k < n) d[k++] = 128;
    return n;
}

static void start_dma(int len)
{
    u32 phys = ((u32)dma_page << 16) | (dma_addr & 0xffff);
    int n = len < (int)dma_count + 1 ? len : (int)dma_count + 1;
    EnterCriticalSection(&cs);
    if (rw - rr > (1 << 17) - 70000) rr = rw;          /* way behind: drop old */
    for (int i = 0; i < n; i++) ring[rw++ & ((1 << 17) - 1)] = speaker ? MEM[(phys + i) & 0xfffff] : 128;
    LeaveCriticalSection(&cs);
    double t = dos_now();
    { static int nlog; if (nlog++ < 12) host_log("sb dma %d bytes at %05x rate %.0f", n, phys, rate); }
    sb_irq_due = t + (n < 64 ? 0.0001 : n / rate);
}

static void dsp_cmd(int v)
{
    if (nargs) { args[nargc++] = v; if (nargc < nargs) return; nargs = 0; }
    else {
        cmd = v; nargc = 0;
        switch (v) {
        case 0x40: nargs = 1; return;
        case 0x14: case 0x24: case 0x48: nargs = 2; return;
        case 0x10: nargs = 1; return;
        case 0xe0: nargs = 1; return;
        case 0xe1: out_push(2); out_push(1); return;
        case 0xd1: speaker = 1; return;
        case 0xd3: speaker = 0; return;
        case 0xd8: out_push(speaker ? 0xff : 0); return;
        case 0xd0: case 0xd4: return;
        case 0xf2: sb_irq_due = dos_now(); return;
        default: return;
        }
    }
    switch (cmd) {
    case 0x40: rate = 1000000.0 / (256 - args[0]); audio_set_sb(pull, (int)rate); break;
    case 0x14: start_dma((args[0] | (args[1] << 8)) + 1); break;
    case 0x24: sb_irq_due = dos_now() + ((args[0] | (args[1] << 8)) + 1) / rate; break;   /* recording: silence */
    case 0xe0: out_push(~args[0] & 0xff); break;
    }
}

int sb_in(u32 port, int *v)
{
    if (port >= 0x00 && port <= 0x0f) { *v = 0; return 1; }
    if ((port & ~0xf) != SB_BASE) return 0;
    switch (port & 0xf) {
    case 0xa: *v = out_r != out_w ? outq[out_r++ & 15] : 0xff; return 1;
    case 0xe: *v = out_r != out_w ? 0xff : 0x7f; return 1;            /* reading also acks the IRQ */
    case 0xc: *v = 0x7f; return 1;                                    /* always ready */
    case 0x8: case 0x9: return 0;                                     /* FM mirror: the OPL2 */
    }
    *v = 0xff; return 1;
}

int sb_out(u32 port, int v)
{
    if (!cs_ok) { InitializeCriticalSection(&cs); cs_ok = 1; audio_set_sb(pull, (int)rate); }
    switch (port) {
    case 0x0c: ff = 0; return 1;
    case 0x02: if (!ff) dma_addr = (dma_addr & 0xff00) | v; else dma_addr = (dma_addr & 0xff) | (v << 8); ff ^= 1; return 1;
    case 0x03: if (!ff) dma_count = (dma_count & 0xff00) | v; else dma_count = (dma_count & 0xff) | (v << 8); ff ^= 1; return 1;
    case 0x83: dma_page = v; return 1;
    case 0x0a: if ((v & 3) == 1) dma_masked = (v >> 2) & 1; return 1;
    case 0x0b: case 0x08: case 0x09: case 0x0d: case 0x0e: case 0x0f: return 1;
    case 0x00: case 0x01: case 0x04: case 0x05: case 0x06: case 0x07: case 0x81: case 0x82: case 0x87: return 1;
    }
    if ((port & ~0xf) != SB_BASE) return 0;
    switch (port & 0xf) {
    case 0x6:
        if (v & 1) reset_hi = 1;
        else if (reset_hi) { reset_hi = 0; out_r = out_w = 0; nargs = 0; out_push(0xaa); }
        return 1;
    case 0xc: dsp_cmd(v); return 1;
    case 0x8: case 0x9: return 0;
    }
    return 1;
}

int sb_vector(void) { return SB_VEC; }
