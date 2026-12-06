#ifndef DOSRT_H
#define DOSRT_H
#include "cpu.h"
/* vga.c */
u32  vga_in(u32 port);
void vga_out(u32 port, u32 v);
void vga_set_mode(int m);
void vga_retrace(void);
void vga_frame(u32 *out);
extern int vga_mode;
/* dos.c */
int  dos_retrace(void);                 /* 1 while the emulated beam is in vertical retrace */
double dos_now(void);                   /* seconds since start */
void dos_key_event(int scancode, int down);   /* host keyboard -> the game's keyboard */
void dos_mouse_move(int dx, int dy);    /* host mouse motion (mickeys) */
void dos_mouse_button(int b, int down);
void dos_set_mouse_pos(int x, int y);   /* absolute, in 0..319 / 0..199 */
extern int dos_quit;
/* host.c */
int  host_init(int hidden);
void host_frame(void);                  /* pump messages, present the picture */
void host_log(const char *fmt, ...);
extern char host_dir[260];
#endif
