/* Curse of Enchantia - PC native: window, picture, keyboard and mouse, start-up. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <windows.h>
#include "cpu.h"
#include "dosrt.h"
#include "glpresent.h"
#include "audio.h"
#include "opl2.h"

char host_dir[260];
static int grab_at = 0, grab_filter = -1; static char grab_file[260];
static HWND hwnd;
static int hidden, frames, max_frames, shot_every;
static char shot_dir[260];
static u32 pic[320 * 200], hdpic[640 * 400]; static u8 picidx[320 * 200]; static int hd_shown;
void hd_init(void); int hd_compose(const u8 *s, const u8 *dac, u32 *out); extern int hd_enabled;
void vga_frame_idx(u8 *out); const u8 *vga_dac(void);
static FILE *g_logf, *wavf; static double wav_acc; static long wav_n;
/* scripted test input: --key frame:scancode[:hold]  --click frame:x:y */
static struct { int frame, kind, a, b, hold; } ev[256]; static int nev;
static unsigned rnd_seed; static int rnd_from;
static unsigned rnd(void) { rnd_seed = rnd_seed * 1103515245u + 12345u; return rnd_seed >> 16; }
static void random_play(void)
{
    static int key_up_at = -1, key_held, btn_up_at = -1, btn;
    if (!rnd_seed || frames < rnd_from) return;
    if (frames == key_up_at) dos_key_event(key_held, 0);
    if (frames == btn_up_at) dos_mouse_button(btn, 0);
    if (frames % 7) return;
    static const int keys[] = { 0x148, 0x150, 0x14b, 0x14d, 0x148, 0x14b, 0x14d, 0x39, 0x1c, 0x0f, 0x01 };
    unsigned r = rnd() % 10;
    if (r < 5 && key_up_at < frames) { key_held = keys[rnd() % 9]; dos_key_event(key_held, 1); key_up_at = frames + 5 + rnd() % 60; }
    else if (r < 9 && btn_up_at < frames) { dos_set_mouse_pos(rnd() % 320, rnd() % 200); btn = rnd() % 4 == 0; dos_mouse_button(btn, 1); btn_up_at = frames + 4; }
    else dos_set_mouse_pos(rnd() % 320, rnd() % 200);
}
static void script_tick(void)
{
    random_play();
    for (int i = 0; i < nev; i++) {
        if (ev[i].kind == 0) { if (frames == ev[i].frame) dos_key_event(ev[i].a, 1); if (frames == ev[i].frame + ev[i].hold) dos_key_event(ev[i].a, 0); }
        else if (ev[i].kind == 3) { if (frames == ev[i].frame) { dos_set_mouse_pos(ev[i].a, ev[i].b); dos_mouse_button(1, 1); } if (frames == ev[i].frame + 4) dos_mouse_button(1, 0); }
        else if (ev[i].kind == 2) { if (frames == ev[i].frame) dos_set_mouse_pos(ev[i].a, ev[i].b); }
        else { if (frames == ev[i].frame) { dos_set_mouse_pos(ev[i].a, ev[i].b); dos_mouse_button(0, 1); } if (frames == ev[i].frame + 4) dos_mouse_button(0, 0); }
    }
}

void host_log(const char *fmt, ...)
{
    va_list ap; va_start(ap, fmt);
    if (!g_logf) { char p[300]; snprintf(p, sizeof p, "%s\\enchantia.log", host_dir); g_logf = fopen(p, "w"); }
    if (g_logf) { vfprintf(g_logf, fmt, ap); fputc('\n', g_logf); fflush(g_logf); }
    va_end(ap);
}

static void save_bmp(const char *path)
{
    FILE *f = fopen(path, "wb"); if (!f) return;
    u8 hd[54] = { 'B', 'M' };
    *(u32 *)(hd + 2) = 54 + 320 * 200 * 3; *(u32 *)(hd + 10) = 54; *(u32 *)(hd + 14) = 40;
    *(s32 *)(hd + 18) = 320; *(s32 *)(hd + 22) = -200; *(u16 *)(hd + 26) = 1; *(u16 *)(hd + 28) = 24;
    fwrite(hd, 1, 54, f);
    for (int i = 0; i < 320 * 200; i++) { u32 c = pic[i]; fputc(c & 255, f); fputc((c >> 8) & 255, f); fputc((c >> 16) & 255, f); }
    fclose(f);
}

/* Windows virtual key -> PC set-1 scan code (0x100 = E0 prefix) */
static int scancode(WPARAM vk, LPARAM lp)
{
    int sc = (lp >> 16) & 0xff, ext = (lp >> 24) & 1;
    (void)vk;
    return ext ? (sc | 0x100) : sc;
}

static void place(int *x, int *y, int *w, int *h)
{
    RECT r; GetClientRect(hwnd, &r);
    int cw = r.right, ch = r.bottom; *w = cw; *h = cw * 3 / 4;
    if (*h > ch) { *h = ch; *w = ch * 4 / 3; }
    *x = (cw - *w) / 2; *y = (ch - *h) / 2;
}

/* Alt+Enter / F11: borderless fullscreen on the window's monitor; remembered in enchantia.ini */
static int fullscreen; static WINDOWPLACEMENT wp_saved = { sizeof(WINDOWPLACEMENT) };
static void set_fullscreen(int on)
{
    if (on == fullscreen) return;
    fullscreen = on;
    if (on) {
        GetWindowPlacement(hwnd, &wp_saved);
        MONITORINFO mi = { sizeof mi }; GetMonitorInfo(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &mi);
        SetWindowLong(hwnd, GWL_STYLE, WS_POPUP | WS_VISIBLE);
        SetWindowPos(hwnd, HWND_TOP, mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right - mi.rcMonitor.left,
                     mi.rcMonitor.bottom - mi.rcMonitor.top, SWP_FRAMECHANGED | SWP_SHOWWINDOW);
    } else {
        SetWindowLong(hwnd, GWL_STYLE, WS_OVERLAPPEDWINDOW | WS_VISIBLE);
        SetWindowPlacement(hwnd, &wp_saved);
        SetWindowPos(hwnd, NULL, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);
    }
    char p[300]; snprintf(p, sizeof p, "%s\\enchantia.ini", host_dir);
    WritePrivateProfileString("video", "fullscreen", on ? "1" : "0", p);
}

static int filter = 3;          /* 3 CRT, 0 sharp, 1 smooth, 2 scanlines - F9 */
static int captured; static double mouse_speed = 1.0;
static void capture(int on)
{
    captured = on;
    if (on) { RECT r; GetClientRect(hwnd, &r); MapWindowPoints(hwnd, NULL, (POINT *)&r, 2); ClipCursor(&r); while (ShowCursor(FALSE) >= 0);
              SetCursorPos((r.left + r.right) / 2, (r.top + r.bottom) / 2); }
    else { ClipCursor(NULL); while (ShowCursor(TRUE) < 0); }
}

static LRESULT CALLBACK wndproc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_CLOSE: dos_quit = 1; return 0;
    case WM_KEYDOWN: case WM_SYSKEYDOWN:
        if (wp == VK_F4 && (lp & 0x20000000)) { capture(0); dos_quit = 1; return 0; }   /* Alt+F4 */
        if (((wp == VK_RETURN && (lp & 0x20000000)) || wp == VK_F11) && !(lp & 0x40000000)) { set_fullscreen(!fullscreen); return 0; }
        if (wp == VK_F8 && !(lp & 0x40000000)) {
            hd_enabled = !hd_enabled; char p[300]; snprintf(p, sizeof p, "%s%cenchantia.ini", host_dir, 92);
            WritePrivateProfileString("video", "hd_backgrounds", hd_enabled ? "1" : "0", p); return 0; }
        if (wp == VK_F9 && !(lp & 0x40000000)) {
            static const int order[4] = { 3, 0, 1, 2 }; static const char *nm[4] = { "sharp", "smooth", "scanlines", "crt" };
            int k = 0; while (order[k] != filter) k++; filter = order[(k + 1) & 3];
            char p[300]; snprintf(p, sizeof p, "%s\\enchantia.ini", host_dir); WritePrivateProfileString("video", "filter", nm[filter], p); return 0; }
        if (wp == VK_F12 && !(lp & 0x40000000)) { CreateDirectory("screenshots", NULL); char p[100]; snprintf(p, sizeof p, "screenshots\\enchantia_%d.bmp", frames); save_bmp(p); return 0; }
        if (!(lp & 0x40000000)) dos_key_event(scancode(wp, lp), 1);
        return 0;
    case WM_KEYUP: case WM_SYSKEYUP: dos_key_event(scancode(wp, lp), 0); return 0;
    case WM_SYSCOMMAND: if ((wp & 0xfff0) == SC_KEYMENU) return 0; break;
    /* mouse: raw movement like a real DOS mouse (no window edges), captured on the first click */
    /* mouse: moves exactly like the Windows pointer (your pointer speed and acceleration):
       each move is measured from the window centre, turned into game pixels for the size the
       picture has on screen, and the pointer is put back in the centre, so it never hits an edge */
    case WM_MOUSEMOVE: {
        if (!captured) break;
        RECT r; GetClientRect(h, &r); POINT c = { r.right / 2, r.bottom / 2 };
        int dx = (short)LOWORD(lp) - c.x, dy = (short)HIWORD(lp) - c.y;
        if (!dx && !dy) break;
        int px, py, pw, ph; place(&px, &py, &pw, &ph);
        static double ax, ay;
        ax += dx * 640.0 / (pw ? pw : 1) * mouse_speed; ay += dy * 400.0 / (ph ? ph : 1) * mouse_speed;   /* mickeys: 2 per game pixel */
        int mx = (int)ax, my = (int)ay; ax -= mx; ay -= my;
        if (mx || my) dos_mouse_move(mx, my);
        ClientToScreen(h, &c); SetCursorPos(c.x, c.y);
        break;
    }
    case WM_LBUTTONDOWN: if (!captured) { capture(1); return 0; } dos_mouse_button(0, 1); return 0;
    case WM_LBUTTONUP: if (captured) dos_mouse_button(0, 0); return 0;
    case WM_RBUTTONDOWN: if (captured) dos_mouse_button(1, 1); return 0;
    case WM_RBUTTONUP: if (captured) dos_mouse_button(1, 0); return 0;
    case WM_KILLFOCUS: capture(0); dos_mouse_button(0, 0); dos_mouse_button(1, 0); break;
    case WM_ACTIVATE: if (LOWORD(wp) == WA_INACTIVE) capture(0); break;
    case WM_SETCURSOR: if (LOWORD(lp) == HTCLIENT && captured) { SetCursor(NULL); return TRUE; } break;
    case WM_SIZE: case WM_MOVE: if (captured) capture(1); break;
    }
    return DefWindowProc(h, msg, wp, lp);
}

void host_frame(void)
{
    MSG m;
    while (PeekMessage(&m, NULL, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessage(&m); }
    if (dos_quit) exit(0);
    vga_frame(pic);
    { void pointer_draw(u32 *, int, u32, const u8 *); u32 vga_get_start(void); pointer_draw(pic, 1, vga_get_start(), vga_dac()); }
    if (getenv("ENCH_MESHTEST")) {    /* test only: the game's own icon mesh (ds:bc10) over two icons */
        const u8 *sp = MEM + 0x1f410 + 0xbc10; int w = sp[0], h = sp[2]; int o[4] = { 10, 10 + (sp[4] | sp[5] << 8), 10 + (sp[6] | sp[7] << 8), 10 + (sp[8] | sp[9] << 8) };
        for (int ix = 0; ix < 2; ix++) for (int p = 0; p < 4; p++) { const u8 *q = sp + o[p];
            for (int y = 0; y < h; y++) { int x = p; for (;;) { signed char c = (signed char)*q++; if (!c) break; if (c < 0) x += -4 * c; else for (int k = 0; k < c; k++) { int X = (ix ? 0x44 : 0x24) + x, Y = 4 + y; if (x < w) pic[Y * 320 + X] = 0; q++; x += 4; } } } }
    }
    frames++;
    if (wavf) { wav_acc += OPL2_RATE / 70.086; int k = (int)wav_acc; wav_acc -= k; audio_capture(wavf, k); wav_n += k;
        long sz = wav_n * 2; fseek(wavf, 4, SEEK_SET); long a = 36 + sz; fwrite(&a, 4, 1, wavf); fseek(wavf, 40, SEEK_SET); fwrite(&sz, 4, 1, wavf); fseek(wavf, 0, SEEK_END); }
    script_tick();
    if (shot_every && frames % shot_every == 0) { char p[400]; snprintf(p, sizeof p, "%s\\f%05d.bmp", shot_dir, frames); save_bmp(p); }
    if (max_frames && frames >= max_frames) { { void vga_dump_pal(const char *); if (getenv("ENCH_PAL")) vga_dump_pal(getenv("ENCH_PAL")); } host_log("test run done: %d frames", frames); exit(0); }
    { extern const char *gl_grab_path; static char gp[300]; if (grab_filter >= 0) filter = grab_filter; if (grab_at && frames == grab_at) { snprintf(gp, sizeof gp, "%s", grab_file); gl_grab_path = gp; } }
    if (gl_ok()) {
        int x, y, w, h; RECT r; GetClientRect(hwnd, &r); place(&x, &y, &w, &h);
        vga_frame_idx(picidx);
        hd_shown = hd_compose(picidx, vga_dac(), hdpic);
        if (hd_shown) { void pointer_draw(u32 *, int, u32, const u8 *); u32 vga_get_start(void); pointer_draw(hdpic, 2, vga_get_start(), vga_dac()); }
        if (hd_shown) gl_present(hdpic, 640, 400, r.right, r.bottom, x, y, w, h, filter);
        else gl_present(pic, 320, 200, r.right, r.bottom, x, y, w, h, filter);
    }
}

int main(int argc, char **argv)
{
    GetModuleFileName(NULL, host_dir, sizeof host_dir);
    char *s = strrchr(host_dir, '\\'); if (s) *s = 0;
    SetCurrentDirectory(host_dir);
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--hidden") && i + 1 < argc) { hidden = 1; max_frames = atoi(argv[++i]); }
        else if (!strcmp(argv[i], "--key") && i + 1 < argc && nev < 256) { int fr, sc, h = 6; if (sscanf(argv[++i], "%d:%x:%d", &fr, &sc, &h) >= 2) { ev[nev].frame = fr; ev[nev].kind = 0; ev[nev].a = sc; ev[nev].hold = h; nev++; } }
        else if (!strcmp(argv[i], "--random") && i + 2 < argc) { rnd_seed = atoi(argv[++i]); rnd_from = atoi(argv[++i]); }
        else if (!strcmp(argv[i], "--rclick") && i + 1 < argc && nev < 256) { int fr, x, y; if (sscanf(argv[++i], "%d:%d:%d", &fr, &x, &y) == 3) { ev[nev].frame = fr; ev[nev].kind = 3; ev[nev].a = x; ev[nev].b = y; nev++; } }
        else if (!strcmp(argv[i], "--glshot") && i + 3 < argc) { grab_at = atoi(argv[++i]); snprintf(grab_file, sizeof grab_file, "%s", argv[++i]); grab_filter = atoi(argv[++i]); }
        else if (!strcmp(argv[i], "--move") && i + 1 < argc && nev < 256) { int fr, x, y; if (sscanf(argv[++i], "%d:%d:%d", &fr, &x, &y) == 3) { ev[nev].frame = fr; ev[nev].kind = 2; ev[nev].a = x; ev[nev].b = y; nev++; } }
        else if (!strcmp(argv[i], "--click") && i + 1 < argc && nev < 256) { int fr, x, y; if (sscanf(argv[++i], "%d:%d:%d", &fr, &x, &y) == 3) { ev[nev].frame = fr; ev[nev].kind = 1; ev[nev].a = x; ev[nev].b = y; nev++; } }
        else if (!strcmp(argv[i], "--wav") && i + 1 < argc) { wavf = fopen(argv[++i], "wb");
            if (wavf) { u8 h[44] = { 'R','I','F','F',0,0,0,0,'W','A','V','E','f','m','t',' ',16,0,0,0,1,0,1,0 }; *(u32 *)(h + 24) = OPL2_RATE; *(u32 *)(h + 28) = OPL2_RATE * 2; h[32] = 2; h[34] = 16; memcpy(h + 36, "data", 4); fwrite(h, 1, 44, wavf); } }
        else if (!strcmp(argv[i], "--shots") && i + 2 < argc) { snprintf(shot_dir, sizeof shot_dir, "%s", argv[++i]); shot_every = atoi(argv[++i]); }
        else if (!strcmp(argv[i], "--import") && i + 1 < argc) { int game_import(const char *); return game_import(argv[++i]) ? 0 : 1; }
    }
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    /* the game's own program, loaded like DOS does */
    char p[300]; snprintf(p, sizeof p, "%s\\game\\CURSE.EXE", host_dir);
    FILE *f = fopen(p, "rb");
    while (!f && !hidden) {     /* first start: build the game folder from the player's own copy */
        int game_import(const char *);
        if (MessageBox(NULL, "Curse of Enchantia needs your own copy of the DOS game.\n\n"
                       "Pick disk 1 of your 4 floppy disk images (.img) - keep all 4 in the same folder -\n"
                       "or CURSE.EXE from an installed DOS copy.", "Curse of Enchantia", MB_OKCANCEL | MB_ICONINFORMATION) != IDOK) return 1;
        char pick[MAX_PATH] = "";
        OPENFILENAMEA of = { sizeof of }; of.lpstrFile = pick; of.nMaxFile = sizeof pick;
        of.lpstrFilter = "Disk images or CURSE.EXE\0*.img;*.ima;*.dsk;*.vfd;*.flp;CURSE.EXE;CURSE.1\0All files\0*.*\0";
        of.lpstrTitle = "Your Curse of Enchantia disk 1 image or CURSE.EXE"; of.Flags = OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR;
        if (!GetOpenFileNameA(&of)) return 1;
        if (!game_import(pick)) MessageBox(NULL, "The game files could not be built from that copy.\nSee enchantia.log for what was missing.", "Curse of Enchantia", MB_OK | MB_ICONERROR);
        f = fopen(p, "rb");
    }
    if (!f) { MessageBox(NULL, "game\\CURSE.EXE not found.", "Curse of Enchantia", MB_OK | MB_ICONERROR); return 1; }
    static u8 d[200000]; int n = (int)fread(d, 1, sizeof d, f); fclose(f);
    u16 *e = (u16 *)d; int hdr = e[4] * 16, size = (e[2] - 1) * 512 + (e[1] ? e[1] : 512);
    static u8 img[200000]; memcpy(img, d + hdr, size - hdr);
    const u16 LOAD = 0x1010;
    for (int i = 0; i < e[3]; i++) { u16 off = *(u16 *)(d + e[12] + 4 * i), sg = *(u16 *)(d + e[12] + 4 * i + 2); *(u16 *)(img + sg * 16 + off) += LOAD; }
    (void)n;
    /* config: AdLib music, Sound Blaster effects, mouse, full detail */
    snprintf(p, sizeof p, "%s\\game\\CURSE.CFG", host_dir);
    if (GetFileAttributes(p) == INVALID_FILE_ATTRIBUTES) { f = fopen(p, "wb"); u8 cfg[12] = { 0, 0, 0, 0, 0, 0, 0, 0, 2, 3, 1, 1 }; if (f) { fwrite(cfg, 1, 12, f); fclose(f); } }
    WNDCLASS wc = { 0 }; wc.lpfnWndProc = wndproc; wc.hInstance = GetModuleHandle(NULL); wc.lpszClassName = "enchantia";
    wc.hCursor = LoadCursor(NULL, IDC_ARROW); wc.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH); wc.hIcon = LoadIcon(wc.hInstance, MAKEINTRESOURCE(1));
    RegisterClass(&wc);
    RECT r = { 0, 0, 960, 720 }; AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);
    hwnd = CreateWindow("enchantia", "Curse of Enchantia", WS_OVERLAPPEDWINDOW | (hidden ? 0 : WS_VISIBLE), CW_USEDEFAULT, CW_USEDEFAULT,
                        r.right - r.left, r.bottom - r.top, NULL, NULL, wc.hInstance, NULL);
    gl_init(hwnd);
    hd_init();
    { char ini[300]; snprintf(ini, sizeof ini, "%s\\enchantia.ini", host_dir);
      if (!hidden && GetPrivateProfileInt("video", "fullscreen", 0, ini)) set_fullscreen(1);
      { char fm[32]; static const char *nm[4] = { "sharp", "smooth", "scanlines", "crt" };
        GetPrivateProfileString("video", "filter", "crt", fm, sizeof fm, ini);
        for (int k = 0; k < 4; k++) if (!_stricmp(fm, nm[k])) filter = k; }
      hd_enabled = GetPrivateProfileInt("video", "hd_backgrounds", 1, ini);
      char sp[32]; GetPrivateProfileString("mouse", "speed", "1.0", sp, sizeof sp, ini); mouse_speed = atof(sp); if (mouse_speed <= 0) mouse_speed = 1.0;
      if (GetFileAttributes(ini) == INVALID_FILE_ATTRIBUTES || !GetPrivateProfileInt("mouse", "written", 0, ini)) { WritePrivateProfileString("mouse", "speed", sp, ini); WritePrivateProfileString("mouse", "written", "1", ini); }
      if (!hidden && GetForegroundWindow() == hwnd) capture(1); }
    audio_init(hidden);
    timeBeginPeriod(1);
    void dos_run(const u8 *image, u32 imglen, u16 load, u16 cs, u16 ip, u16 ss, u16 sp, u16 minalloc);
    dos_run(img, size - hdr, LOAD, e[11], e[10], e[7], e[8], e[5]);
    return 0;
}
