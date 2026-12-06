#ifndef GLPRESENT_H
#define GLPRESENT_H
#include <windows.h>
int  gl_init(HWND hwnd);
int  gl_ok(void);
/* fb: sw x sh, 0x00RRGGBB; client cw x ch; picture placed at x,y (top-left) size w x h */
void gl_present(const unsigned *fb, int sw, int sh, int cw, int ch, int x, int y, int w, int h, int filter);
#endif
