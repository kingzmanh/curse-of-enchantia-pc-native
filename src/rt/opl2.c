/* AdLib / Sound Blaster FM music: the Yamaha YM3812 (OPL2) as plain C.
   9 two-operator voices (FM or additive), 4 waveforms, ADSR envelopes with
   key scaling, tremolo and vibrato, feedback, the 5 rhythm sounds and the two
   status timers games use to detect the card.  49716 samples a second. */
#include <math.h>
#include <string.h>
#include "opl2.h"

#define RATE 49716.0
static const double PI2 = 6.283185307179586;

typedef struct {
    double phase;          /* cycles */
    double env;            /* attenuation in dB, 0 = loud, 96 = silent */
    int stage;             /* 0 off, 1 attack, 2 decay, 3 sustain, 4 release */
    double out1, out2;     /* last outputs (feedback) */
} Op;
static Op op[18];
static unsigned char reg[256];
static int keyon[9];
static double trem_ph, vib_ph;
static unsigned noise = 1;
/* timers */
static double t1_left, t2_left; static int status;

/* operator slot -> register offset: slots 0..17 = channel ch's modulator (2*ch) and carrier (2*ch+1) */
static const int slot_off[18] = { 0, 3, 1, 4, 2, 5, 8, 11, 9, 12, 10, 13, 16, 19, 17, 20, 18, 21 };
static const double mult_tab[16] = { 0.5, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 10, 12, 12, 15, 15 };
/* times (ms) at rate 1..15 with no key scaling: attack to full, decay over 96 dB */
static const double att_ms[16] = { 0, 2826, 1413, 706, 353, 176, 88, 44, 22, 11, 5.5, 2.8, 1.4, 0.7, 0.35, 0.0 };
static const double dec_ms[16] = { 0, 39280, 19640, 9820, 4910, 2455, 1227, 614, 307, 153, 77, 38, 19, 9.6, 4.8, 2.4 };
static const double ksl_db[16] = { 0, 18, 24, 27.75, 30, 32.25, 33.75, 35.25, 36, 37.5, 38.25, 39, 39.75, 40.5, 41.25, 42 };

static int fnum(int ch) { return reg[0xa0 + ch] | ((reg[0xb0 + ch] & 3) << 8); }
static int block(int ch) { return (reg[0xb0 + ch] >> 2) & 7; }
static int keycode(int ch) { int f = fnum(ch), b = block(ch); return (b << 1) | ((reg[8] & 0x40) ? (f >> 8) & 1 : (f >> 9) & 1); }

static double rate_time(int r, int ch, int o, const double *tab)
{
    if (r == 0) return -1;
    int ksr = (reg[0x20 + slot_off[o]] >> 4) & 1;
    int rof = ksr ? keycode(ch) : keycode(ch) >> 2;
    double eff = r * 4 + rof;            /* 0..63 */
    int base = (int)(eff / 4); double frac = (eff - base * 4) / 4.0;
    if (base >= 15) return tab[15] / pow(2.0, frac + (base - 15));
    double t = tab[base] / pow(2.0, frac);
    return t;
}

static void key(int ch, int on)
{
    for (int k = 0; k < 2; k++) {
        Op *o = &op[ch * 2 + k];
        if (on) { o->stage = 1; o->phase = 0; }
        else if (o->stage) o->stage = 4;
    }
}

void opl2_reset(void) { memset(op, 0, sizeof op); memset(reg, 0, sizeof reg); memset(keyon, 0, sizeof keyon); for (int i = 0; i < 18; i++) op[i].env = 96; status = 0; }

void opl2_write(int r, int v)
{
    r &= 0xff; v &= 0xff;
    if (r == 0x04) {
        if (v & 0x80) { status = 0; return; }
        if (v & 1) t1_left = (256 - reg[2]) * 0.080e-3; else t1_left = 0;
        if (v & 2) t2_left = (256 - reg[3]) * 0.320e-3; else t2_left = 0;
        reg[4] = v; return;
    }
    if (r >= 0xb0 && r <= 0xb8) {
        int ch = r - 0xb0, on = (v >> 5) & 1;
        reg[r] = v;
        if (on != keyon[ch]) { keyon[ch] = on; key(ch, on); }
        return;
    }
    if (r == 0xbd) {
        int old = reg[0xbd]; reg[0xbd] = v;
        if (v & 0x20) {      /* rhythm: BD ch6 both ops; SD ch7 car, HH ch7 mod, TT ch8 mod, CY ch8 car */
            int bits[5][2] = { { 0x10, 12 }, { 0x08, 15 }, { 0x04, 16 }, { 0x02, 17 }, { 0x01, 14 } };
            for (int i = 0; i < 5; i++) {
                int was = old & bits[i][0], now = v & bits[i][0], s = bits[i][1];
                if (now && !was) { op[s].stage = 1; op[s].phase = 0; if (i == 0) { op[13].stage = 1; op[13].phase = 0; } }
                if (!now && was) { if (op[s].stage) op[s].stage = 4; if (i == 0 && op[13].stage) op[13].stage = 4; }
            }
        }
        return;
    }
    reg[r] = v;
}

int opl2_status(void) { return status; }

void opl2_advance_timers(double sec)
{
    if (t1_left > 0) { t1_left -= sec; if (t1_left <= 0) { if (!(reg[4] & 0x40)) status |= 0xc0; t1_left = (reg[4] & 1) ? (256 - reg[2]) * 0.080e-3 : 0; } }
    if (t2_left > 0) { t2_left -= sec; if (t2_left <= 0) { if (!(reg[4] & 0x20)) status |= 0xa0; t2_left = (reg[4] & 2) ? (256 - reg[3]) * 0.320e-3 : 0; } }
}

/* one operator: phase input in cycles (modulation added), returns -1..1 */
static double calc(int s, int ch, double pm, double trem, double vibmul)
{
    Op *o = &op[s];
    int ro = slot_off[s];
    int r20 = reg[0x20 + ro], r40 = reg[0x40 + ro], r60 = reg[0x60 + ro], r80 = reg[0x80 + ro];
    /* envelope */
    double sl = ((r80 >> 4) == 15 ? 93 : (r80 >> 4) * 3.0);
    switch (o->stage) {
    case 1: {
        double t = rate_time(r60 >> 4, ch, s, att_ms);
        if (t == 0) { o->env = 0; o->stage = 2; break; }
        if (t < 0) break;
        /* exponential approach: covers 96 dB in t ms */
        double step = 96.0 / (t * RATE / 1000.0);
        o->env -= step * (1.0 + o->env / 12.0);
        if (o->env <= 0) { o->env = 0; o->stage = 2; }
        break;
    }
    case 2: {
        double t = rate_time(r60 & 15, ch, s, dec_ms);
        if (t > 0) o->env += 96.0 / (t * RATE / 1000.0);
        if (o->env >= sl) { o->env = sl; o->stage = 3; }
        break;
    }
    case 3:
        if (!(r20 & 0x20)) {      /* percussive: keeps going down at the release rate */
            double t = rate_time(r80 & 15, ch, s, dec_ms);
            if (t > 0) o->env += 96.0 / (t * RATE / 1000.0);
        }
        break;
    case 4: {
        double t = rate_time(r80 & 15, ch, s, dec_ms);
        if (t > 0) o->env += 96.0 / (t * RATE / 1000.0);
        break;
    }
    }
    if (o->env >= 96) { o->env = 96; if (o->stage == 4) o->stage = 0; }
    if (!o->stage && o->env >= 96) { return 0; }
    /* frequency */
    double f = fnum(ch) * pow(2.0, block(ch)) * mult_tab[r20 & 15];     /* cycles per sample x 2^20 */
    if (r20 & 0x40) f *= vibmul;
    o->phase += f / 1048576.0;
    if (o->phase >= 1.0) o->phase -= floor(o->phase);
    double ph = o->phase + pm; ph -= floor(ph);
    /* waveform */
    int wf = (reg[1] & 0x20) ? reg[0xe0 + ro] & 3 : 0;
    double w = sin(ph * PI2);
    if (wf == 1) w = w > 0 ? w : 0;
    else if (wf == 2) w = fabs(w);
    else if (wf == 3) { double q = ph - floor(ph * 2) / 2; w = q < 0.25 ? fabs(sin(ph * PI2)) : 0; }
    /* attenuation */
    double att = o->env + (r40 & 63) * 0.75;
    int ksl = r40 >> 6;
    if (ksl) {
        double k = ksl_db[(fnum(ch) >> 6) & 15] - 6.0 * (7 - block(ch)); if (k < 0) k = 0;
        att += k * (ksl == 1 ? 0.5 : ksl == 2 ? 0.25 : 1.0);
    }
    if (r20 & 0x80) att += trem;
    if (att >= 96) return 0;
    return w * pow(10.0, -att / 20.0);
}

static const double fb_tab[8] = { 0, 1.0 / 32, 1.0 / 16, 1.0 / 8, 1.0 / 4, 1.0 / 2, 1, 2 };   /* cycles per full output */

void opl2_render(short *out, int n)      /* mono */
{
    for (int i = 0; i < n; i++) {
        trem_ph += 3.7 / RATE; if (trem_ph >= 1) trem_ph -= 1;
        vib_ph += 6.1 / RATE; if (vib_ph >= 1) vib_ph -= 1;
        double trem = ((reg[0xbd] & 0x80) ? 4.8 : 1.0) * 0.5 * (1 - cos(trem_ph * PI2));
        double vibmul = pow(2.0, ((reg[0xbd] & 0x40) ? 14.0 : 7.0) / 1200.0 * sin(vib_ph * PI2));
        double mix = 0;
        int rhythm = reg[0xbd] & 0x20;
        for (int ch = 0; ch < 9; ch++) {
            if (rhythm && ch >= 6) continue;
            int c0 = reg[0xc0 + ch], fb = (c0 >> 1) & 7, con = c0 & 1;
            Op *m = &op[ch * 2];
            double fbpm = fb ? (m->out1 + m->out2) * 0.5 * fb_tab[fb] : 0;
            double mo = calc(ch * 2, ch, fbpm, trem, vibmul);
            m->out2 = m->out1; m->out1 = mo;
            double co = calc(ch * 2 + 1, ch, con ? 0 : mo * 2.0, trem, vibmul);
            mix += con ? mo + co : co;
        }
        if (rhythm) {
            noise = noise & 1 ? (noise >> 1) ^ 0x400181 : noise >> 1;
            double nz = (noise & 1) ? 1 : -1;
            /* bass drum: ch6 normal 2-op */
            int c6 = reg[0xc6]; Op *m = &op[12];
            double fbpm = ((c6 >> 1) & 7) ? (m->out1 + m->out2) * 0.5 * fb_tab[(c6 >> 1) & 7] : 0;
            double mo = calc(12, 6, fbpm, trem, vibmul); m->out2 = m->out1; m->out1 = mo;
            double bd = calc(13, 6, (c6 & 1) ? 0 : mo * 2.0, trem, vibmul);
            double hh = calc(14, 7, 0, trem, vibmul) * (0.6 + 0.4 * nz);
            double sd = calc(15, 7, 0, trem, vibmul) * (0.5 + 0.5 * nz);
            double tt = calc(16, 8, 0, trem, vibmul);
            double cy = calc(17, 8, 0, trem, vibmul) * nz;
            mix += 2 * bd + hh + sd + tt + cy;
        }
        double v = mix * 4096.0;
        if (v > 32767) v = 32767; if (v < -32768) v = -32768;
        out[i] = (short)v;
    }
}
