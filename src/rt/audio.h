#ifndef AUDIO_H
#define AUDIO_H
extern int audio_muted;
void audio_init(int muted);
void audio_opl_write(int reg, int val);
void audio_set_sb(int (*pull)(unsigned char *dst, int n), int rate);
#include <stdio.h>
void audio_capture(FILE *f, int n);
#endif
