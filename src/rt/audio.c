/* Sound output: the game's AdLib (OPL2) register writes and Sound Blaster
   samples are mixed on a waveOut thread at 49716 Hz.  Register writes go
   through a small queue so the chip changes in step with the game. */
#include <windows.h>
#include <mmsystem.h>
#include <string.h>
#include <stdio.h>
#include "opl2.h"
#include "audio.h"

int audio_muted;
static CRITICAL_SECTION cs;
static struct { unsigned short r, v; } q[8192]; static volatile unsigned qr, qw;
static HWAVEOUT wo;
#define NBUF 4
#define BLEN 1024              /* ~20 ms each */
static short buf[NBUF][BLEN]; static WAVEHDR hdr[NBUF];
static HANDLE ev;
static int started, capturing;

/* Sound Blaster stream: 8-bit unsigned samples at sb_rate, pulled by the mixer */
static int (*sb_pull)(unsigned char *dst, int n);
static double sb_rate = 11025, sb_pos;
static unsigned char sbbuf[4096]; static int sb_have, sb_at;

void audio_set_sb(int (*pull)(unsigned char *, int), int rate) { EnterCriticalSection(&cs); sb_pull = pull; if (rate > 0) sb_rate = rate; LeaveCriticalSection(&cs); }

void audio_opl_write(int r, int v)
{
    if (!started) { opl2_write(r, v); return; }
    unsigned w = qw;
    if (w - qr >= 8192) return;
    q[w & 8191].r = (unsigned short)r; q[w & 8191].v = (unsigned short)v; qw = w + 1;
}

static int sb_sample(void)
{
    if (!sb_pull) return 0;
    if (sb_at >= sb_have) { sb_have = sb_pull(sbbuf, 256); sb_at = 0; if (sb_have <= 0) { sb_have = 0; return 0; } }
    int s = ((int)sbbuf[sb_at] - 128) << 7;
    sb_pos += sb_rate / OPL2_RATE;
    while (sb_pos >= 1.0) { sb_pos -= 1.0; sb_at++; }
    return s;
}

static void fill_n(short *o, int BLENX);
static void fill(short *o) { fill_n(o, BLEN); }
static void fill_n(short *o, int n)
{
    /* apply all register writes queued so far, then render */
    while (qr != qw) { opl2_write(q[qr & 8191].r, q[qr & 8191].v); qr++; }
    opl2_render(o, n);
    EnterCriticalSection(&cs);
    for (int i = 0; i < n; i++) {
        int s = o[i] + sb_sample();
        if (s > 32767) s = 32767; if (s < -32768) s = -32768;
        o[i] = (audio_muted && !capturing) ? 0 : (short)s;
    }
    LeaveCriticalSection(&cs);
}

static DWORD WINAPI thread(LPVOID p)
{
    (void)p;
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
    for (int i = 0; i < NBUF; i++) { fill(buf[i]); waveOutWrite(wo, &hdr[i], sizeof hdr[i]); }
    for (;;) {
        WaitForSingleObject(ev, INFINITE);
        for (int i = 0; i < NBUF; i++)
            if (hdr[i].dwFlags & WHDR_DONE) { hdr[i].dwFlags &= ~WHDR_DONE; fill(buf[i]); waveOutWrite(wo, &hdr[i], sizeof hdr[i]); }
    }
    return 0;
}

void audio_init(int muted)
{
    InitializeCriticalSection(&cs);
    opl2_reset();
    audio_muted = muted;
    if (muted) return;          /* test runs: no device opened at all */
    WAVEFORMATEX f = { WAVE_FORMAT_PCM, 1, OPL2_RATE, OPL2_RATE * 2, 2, 16, 0 };
    ev = CreateEvent(NULL, FALSE, FALSE, NULL);
    if (waveOutOpen(&wo, WAVE_MAPPER, &f, (DWORD_PTR)ev, 0, CALLBACK_EVENT) != MMSYSERR_NOERROR) return;
    for (int i = 0; i < NBUF; i++) { hdr[i].lpData = (LPSTR)buf[i]; hdr[i].dwBufferLength = BLEN * 2; waveOutPrepareHeader(wo, &hdr[i], sizeof hdr[i]); }
    started = 1;
    CreateThread(NULL, 0, thread, NULL, 0, NULL);
}

/* test runs: render the next n samples straight into a WAV file */
void audio_capture(FILE *f, int n)
{
    static short b[4096]; capturing = 1;
    while (n > 0) { int k = n > 4096 ? 4096 : n; fill_n(b, k); fwrite(b, 2, k, f); n -= k; }
}
