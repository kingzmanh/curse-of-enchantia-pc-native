#ifndef OPL2_H
#define OPL2_H
#define OPL2_RATE 49716
void opl2_reset(void);
void opl2_write(int reg, int val);
int  opl2_status(void);
void opl2_advance_timers(double sec);
void opl2_render(short *out, int n);     /* n mono samples at OPL2_RATE */
#endif
