/* Builds the game folder (game\CURSE.EXE, game\DATA\...) from the player's own copy:
     - the 4 floppy disk images (.img / .ima, any names, all in one folder), or
     - the disk files themselves (CURSE.1 ... CURSE.4 in one folder), or
     - an installed DOS copy (CURSE.EXE with its DATA folder).
   What the game's INSTALL.EXE does: join CURSE.1-4, then for each file (name-length byte,
   name, u32 size, data) unpack it if the top bit of the name-length byte is set (Rob Northen
   ProPack); the rest stay packed because the game unpacks them itself. */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cpu.h"
#include "dosrt.h"

long rnc_unpack(const unsigned char *in, size_t n, unsigned char **out);

static u8 *slurp(const char *p, long *n)
{
    FILE *f = fopen(p, "rb"); if (!f) return NULL;
    fseek(f, 0, SEEK_END); *n = ftell(f); fseek(f, 0, SEEK_SET);
    u8 *d = malloc(*n + 1); if (fread(d, 1, *n, f) != (size_t)*n) { free(d); d = NULL; }
    fclose(f); return d;
}

/* FAT12 floppy image: find a root-directory file by 8.3 name, return its bytes */
static u8 *fat12_file(const u8 *img, long len, const char *want, long *outlen)
{
    if (len < 512) return NULL;
    int bps = img[11] | img[12] << 8, spc = img[13], res = img[14] | img[15] << 8, nfat = img[16];
    int roots = img[17] | img[18] << 8, spf = img[22] | img[23] << 8;
    if (bps != 512 || !spc || !nfat || !spf) return NULL;
    long fat = (long)res * bps, root = fat + (long)nfat * spf * bps, data = root + roots * 32L;
    for (int i = 0; i < roots; i++) {
        const u8 *e = img + root + i * 32; if (root + i * 32 + 32 > len) break;
        if (!e[0] || e[0] == 0xe5 || (e[11] & 0x18)) continue;
        char nm[13]; int k = 0;
        for (int j = 0; j < 8 && e[j] != ' '; j++) nm[k++] = e[j];
        if (e[8] != ' ') { nm[k++] = '.'; for (int j = 8; j < 11 && e[j] != ' '; j++) nm[k++] = e[j]; }
        nm[k] = 0;
        if (_stricmp(nm, want)) continue;
        long size = e[28] | e[29] << 8 | e[30] << 16 | (long)e[31] << 24, got = 0;
        u8 *out = malloc(size + 1); int cl = e[26] | e[27] << 8;
        while (got < size && cl >= 2 && cl < 0xff0) {
            long src = data + (long)(cl - 2) * spc * bps, n = spc * bps; if (n > size - got) n = size - got;
            if (src + n > len) break;
            memcpy(out + got, img + src, n); got += n;
            long fo = fat + cl * 3 / 2; int v = img[fo] | img[fo + 1] << 8; cl = (cl & 1) ? v >> 4 : v & 0xfff;
        }
        if (got != size) { free(out); return NULL; }
        *outlen = size; return out;
    }
    return NULL;
}

static int write_file(const char *path, const u8 *d, long n)
{
    char dir[MAX_PATH]; snprintf(dir, sizeof dir, "%s", path);
    for (char *p = dir + 3; *p; p++) if (*p == '\\') { *p = 0; CreateDirectoryA(dir, NULL); *p = '\\'; }
    FILE *f = fopen(path, "wb"); if (!f) return 0;
    int ok = fwrite(d, 1, n, f) == (size_t)n; fclose(f); return ok;
}

/* a whole installed copy: copy CURSE.EXE, SETUP.EXE and DATA\* */
static int copy_installed(const char *dir, const char *game)
{
    char p[MAX_PATH], q[MAX_PATH]; int n = 0;
    const char *top[] = { "CURSE.EXE", "SETUP.EXE" };
    for (int i = 0; i < 2; i++) { snprintf(p, sizeof p, "%s\\%s", dir, top[i]); snprintf(q, sizeof q, "%s\\%s", game, top[i]); long l; u8 *d = slurp(p, &l); if (d) { n += write_file(q, d, l); free(d); } }
    snprintf(p, sizeof p, "%s\\DATA\\*", dir);
    WIN32_FIND_DATAA fd; HANDLE h = FindFirstFileA(p, &fd); if (h == INVALID_HANDLE_VALUE) return 0;
    do { if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
         snprintf(p, sizeof p, "%s\\DATA\\%s", dir, fd.cFileName); snprintf(q, sizeof q, "%s\\DATA\\%s", game, fd.cFileName);
         long l; u8 *d = slurp(p, &l); if (d) { n += write_file(q, d, l); free(d); } } while (FindNextFileA(h, &fd));
    FindClose(h);
    host_log("import: copied %d files from installed copy %s", n, dir);
    return n > 100;
}

/* src: a disk image, a CURSE.n file, CURSE.EXE, or a folder holding any of them */
int game_import(const char *src)
{
    char dir[MAX_PATH], game[MAX_PATH], p[MAX_PATH];
    snprintf(game, sizeof game, "%s\\game", host_dir);
    DWORD a = GetFileAttributesA(src);
    if (a == INVALID_FILE_ATTRIBUTES) { host_log("import: %s not found", src); return 0; }
    snprintf(dir, sizeof dir, "%s", src);
    if (!(a & FILE_ATTRIBUTE_DIRECTORY)) { char *s = strrchr(dir, '\\'); if (!s) s = strrchr(dir, '/'); if (s) *s = 0; }
    /* installed copy? */
    snprintf(p, sizeof p, "%s\\DATA\\SPRITES.PAL", dir);
    if (GetFileAttributesA(p) != INVALID_FILE_ATTRIBUTES) return copy_installed(dir, game);
    /* collect CURSE.1-4: loose files, or inside every disk image in the folder */
    u8 *part[5] = { 0 }; long plen[5] = { 0 };
    for (int k = 1; k <= 4; k++) { snprintf(p, sizeof p, "%s\\CURSE.%d", dir, k); part[k] = slurp(p, &plen[k]); }
    const char *pats[] = { "*.img", "*.ima", "*.dsk", "*.vfd", "*.flp" };
    for (int pi = 0; pi < 5; pi++) {
        snprintf(p, sizeof p, "%s\\%s", dir, pats[pi]);
        WIN32_FIND_DATAA fd; HANDLE h = FindFirstFileA(p, &fd); if (h == INVALID_HANDLE_VALUE) continue;
        do {
            char ip[MAX_PATH]; snprintf(ip, sizeof ip, "%s\\%s", dir, fd.cFileName);
            long il; u8 *img = slurp(ip, &il); if (!img) continue;
            for (int k = 1; k <= 4; k++) if (!part[k]) { char nm[16]; snprintf(nm, sizeof nm, "CURSE.%d", k); part[k] = fat12_file(img, il, nm, &plen[k]); if (part[k]) host_log("import: %s from %s", nm, fd.cFileName); }
            free(img);
        } while (FindNextFileA(h, &fd));
        FindClose(h);
    }
    for (int k = 1; k <= 4; k++) if (!part[k]) { host_log("import: CURSE.%d not found in %s", k, dir); return 0; }
    long total = plen[1] + plen[2] + plen[3] + plen[4]; u8 *blob = malloc(total); long o = 0;
    for (int k = 1; k <= 4; k++) { memcpy(blob + o, part[k], plen[k]); o += plen[k]; free(part[k]); }
    int files = 0, unpacked = 0; o = 4;
    while (o + 5 < total) {
        int flag = blob[o], nl = flag & 0x7f; char name[128]; if (nl >= (int)sizeof name || o + 1 + nl + 4 > total) break;
        memcpy(name, blob + o + 1, nl); name[nl] = 0;
        long size = blob[o + 1 + nl] | blob[o + 2 + nl] << 8 | blob[o + 3 + nl] << 16 | (long)blob[o + 4 + nl] << 24;
        const u8 *d = blob + o + 5 + nl; o += 5 + nl + size;
        if (o > total) { host_log("import: archive cut short at %s", name); free(blob); return 0; }
        snprintf(p, sizeof p, "%s\\%s", game, name);
        if ((flag & 0x80) && size >= 18 && !memcmp(d, "RNC", 3)) {
            u8 *u; long ul = rnc_unpack(d, size, &u);
            if (ul < 0) { host_log("import: unpack failed: %s", name); free(blob); return 0; }
            if (!write_file(p, u, ul)) { free(u); free(blob); return 0; }
            free(u); unpacked++;
        } else if (!write_file(p, d, size)) { free(blob); return 0; }
        files++;
    }
    free(blob);
    host_log("import: %d files (%d unpacked) into %s", files, unpacked, game);
    snprintf(p, sizeof p, "%s\\CURSE.EXE", game);
    return files > 100 && GetFileAttributesA(p) != INVALID_FILE_ATTRIBUTES;
}
