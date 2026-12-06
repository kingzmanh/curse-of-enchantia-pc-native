/* Puts the finished frame on screen with the graphics card (OpenGL): one small
   texture upload per frame, the enlargement done by the GPU.
   Filters: 0 sharp (crisp pixels, smoothed edges only between them),
            1 smooth (bilinear), 2 scanlines (sharp with dark gaps between lines),
            3 CRT (the 1992 VGA monitor: beam blur, 400 double-scanned lines, mask, glow). */
#include <windows.h>
#include <GL/gl.h>
#include <stdio.h>
#include "glpresent.h"

#define GL_BGRA 0x80E1
#define GL_CLAMP_TO_EDGE 0x812F
#define GL_FRAGMENT_SHADER 0x8B30
#define GL_VERTEX_SHADER 0x8B31
#define GL_COMPILE_STATUS 0x8B81
#define GL_LINK_STATUS 0x8B82
typedef char GLchar;
typedef GLuint (APIENTRY *PCS)(GLenum);
typedef void (APIENTRY *PSS)(GLuint, GLsizei, const GLchar *const *, const GLint *);
typedef void (APIENTRY *PCMP)(GLuint);
typedef GLuint (APIENTRY *PCP)(void);
typedef void (APIENTRY *PAS)(GLuint, GLuint);
typedef void (APIENTRY *PLP)(GLuint);
typedef void (APIENTRY *PUP)(GLuint);
typedef GLint (APIENTRY *PGUL)(GLuint, const GLchar *);
typedef void (APIENTRY *PU2F)(GLint, GLfloat, GLfloat);
typedef void (APIENTRY *PU1I)(GLint, GLint);
typedef void (APIENTRY *PGIV)(GLuint, GLenum, GLint *);
typedef BOOL (WINAPI *PSWAP)(int);
static PCS glCreateShader_; static PSS glShaderSource_; static PCMP glCompileShader_; static PCP glCreateProgram_;
static PAS glAttachShader_; static PLP glLinkProgram_; static PUP glUseProgram_; static PGUL glGetUniformLocation_;
static PU2F glUniform2f_; static PU1I glUniform1i_; static PGIV glGetShaderiv_, glGetProgramiv_;

const char *gl_grab_path;
static HDC dc; static HGLRC rc; static GLuint tex, prog; static int ok, have_shader;
static GLint u_size, u_scale, u_mode, u_hd;
#define TW 1024
#define TH 512

static const char *vs =
    "varying vec2 uv; void main(){ uv = gl_MultiTexCoord0.xy; gl_Position = gl_Vertex; }";
static const char *fs =
    "uniform sampler2D tex; uniform vec2 size; uniform vec2 scale; uniform int mode; uniform float hd; varying vec2 uv;\n"
    "vec3 lin(vec2 p){ vec3 c = texture2D(tex, (p + 0.5) / size).rgb; return c * c * (0.6 + 0.4 * c); }\n"
    /* mode 3: the VGA monitor - 320x200 double-scanned to 400 lines, the beam's soft spot spreading each
       pixel into its neighbours, light gaps between the lines, a fine aperture-grille mask, glow */
    "vec3 crt(vec2 texel){\n"
    "  float ly = texel.y * 2.0 / hd; float line = floor(ly);\n"
    "  vec3 acc = vec3(0.0);\n"
    "  for (int dy = -1; dy <= 1; dy++) {\n"
    "    float l = line + float(dy); float sy = floor(l * hd * 0.5);\n"
    "    vec3 row = vec3(0.0); float wsum = 0.0;\n"
    "    float px = texel.x - 0.5; float fx = floor(px);\n"
    "    for (int dx = -1; dx <= 2; dx++) {\n"
    "      float d = (px - (fx + float(dx))) / hd; float w = exp(-d * d * 2.2);\n"
    "      row += lin(vec2(fx + float(dx), sy)) * w; wsum += w;\n"
    "    }\n"
    "    row /= wsum;\n"
    "    float dist = ly - (l + 0.5); float lum = dot(row, vec3(0.3, 0.59, 0.11));\n"
    "    float beam = 0.30 + 0.20 * sqrt(lum);\n"
    "    acc += row * exp(-dist * dist / (2.0 * beam * beam)) * 1.0;\n"
    "  }\n"
    "  vec3 col = acc * 1.15;\n"
    "  float mx = mod(gl_FragCoord.x, 3.0);\n"
    "  vec3 mask = mx < 1.0 ? vec3(1.0, 0.82, 0.82) : (mx < 2.0 ? vec3(0.82, 1.0, 0.82) : vec3(0.82, 0.82, 1.0));\n"
    "  col *= mask * 1.12;\n"
    "  return pow(max(col, 0.0), vec3(1.0 / 2.2));\n"
    "}\n"
    "void main(){\n"
    "  vec2 texel = uv * size; vec2 c = uv;\n"
    "  if (mode == 3) { gl_FragColor = vec4(crt(texel), 1.0); return; }\n"
    "  if (mode != 1) {\n"
    "    vec2 fl = floor(texel); vec2 s = fract(texel) - 0.5; vec2 r = 0.5 - 0.5 / scale;\n"
    "    vec2 f = (s - clamp(s, -r, r)) * scale + 0.5; c = (fl + f) / size;\n"
    "  }\n"
    "  vec3 col = texture2D(tex, c).rgb;\n"
    "  if (mode == 2) { float l = fract(texel.y); col *= mix(1.0, 0.45, smoothstep(0.5, 0.95, l)); col *= 1.12; }\n"
    "  gl_FragColor = vec4(col, 1.0);\n"
    "}\n";

static GLuint compile(GLenum type, const char *src)
{
    GLuint s = glCreateShader_(type); GLint okc = 0;
    glShaderSource_(s, 1, &src, NULL); glCompileShader_(s); glGetShaderiv_(s, GL_COMPILE_STATUS, &okc);
    return okc ? s : 0;
}

int gl_init(HWND hwnd)
{
    PIXELFORMATDESCRIPTOR pfd = { sizeof pfd, 1, PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER, PFD_TYPE_RGBA, 32 };
    dc = GetDC(hwnd);
    int pf = ChoosePixelFormat(dc, &pfd);
    if (!pf || !SetPixelFormat(dc, pf, &pfd)) return 0;
    rc = wglCreateContext(dc);
    if (!rc || !wglMakeCurrent(dc, rc)) return 0;
    PSWAP swap = (PSWAP)wglGetProcAddress("wglSwapIntervalEXT");
    if (swap) swap(0);                                  /* the game keeps its own 59.64 Hz pace */
    glGenTextures(1, &tex); glBindTexture(GL_TEXTURE_2D, tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, TW, TH, 0, GL_BGRA, GL_UNSIGNED_BYTE, NULL);
    glEnable(GL_TEXTURE_2D);
#define LOAD(v, t, n) v = (t)wglGetProcAddress(n)
    LOAD(glCreateShader_, PCS, "glCreateShader"); LOAD(glShaderSource_, PSS, "glShaderSource"); LOAD(glCompileShader_, PCMP, "glCompileShader");
    LOAD(glCreateProgram_, PCP, "glCreateProgram"); LOAD(glAttachShader_, PAS, "glAttachShader"); LOAD(glLinkProgram_, PLP, "glLinkProgram");
    LOAD(glUseProgram_, PUP, "glUseProgram"); LOAD(glGetUniformLocation_, PGUL, "glGetUniformLocation"); LOAD(glUniform2f_, PU2F, "glUniform2f");
    LOAD(glUniform1i_, PU1I, "glUniform1i"); LOAD(glGetShaderiv_, PGIV, "glGetShaderiv"); LOAD(glGetProgramiv_, PGIV, "glGetProgramiv");
    if (glCreateShader_ && glShaderSource_ && glCompileShader_ && glCreateProgram_ && glAttachShader_ && glLinkProgram_ && glUseProgram_ &&
        glGetUniformLocation_ && glUniform2f_ && glUniform1i_ && glGetShaderiv_ && glGetProgramiv_) {
        GLuint v = compile(GL_VERTEX_SHADER, vs), f = compile(GL_FRAGMENT_SHADER, fs); GLint linked = 0;
        if (v && f) {
            prog = glCreateProgram_(); glAttachShader_(prog, v); glAttachShader_(prog, f); glLinkProgram_(prog);
            glGetProgramiv_(prog, GL_LINK_STATUS, &linked);
            if (linked) {
                have_shader = 1; glUseProgram_(prog);
                u_size = glGetUniformLocation_(prog, "size"); u_scale = glGetUniformLocation_(prog, "scale"); u_mode = glGetUniformLocation_(prog, "mode"); u_hd = glGetUniformLocation_(prog, "hd");
                glUniform1i_(glGetUniformLocation_(prog, "tex"), 0);
            }
        }
    }
    ok = 1;
    return 1;
}

void gl_present(const unsigned *fb, int sw, int sh, int cw, int ch, int x, int y, int w, int h, int filter)
{
    if (!ok) return;
    glViewport(0, 0, cw, ch);
    glClearColor(0, 0, 0, 1); glClear(GL_COLOR_BUFFER_BIT);
    glViewport(x, ch - y - h, w, h);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, sw, sh, GL_BGRA, GL_UNSIGNED_BYTE, fb);
    float u1 = (float)sw / TW, v1 = (float)sh / TH;
    if (have_shader) {
        glUniform2f_(u_size, TW, TH); glUniform2f_(u_scale, (float)w / sw, (float)h / sh); glUniform1i_(u_mode, filter); { typedef void (APIENTRY *PU1F)(GLint, GLfloat); static PU1F u1f; if (!u1f) u1f = (PU1F)wglGetProcAddress("glUniform1f"); if (u1f) u1f(u_hd, sw >= 640 ? 2.0f : 1.0f); }
    } else {
        GLint f = filter == 1 ? GL_LINEAR : GL_NEAREST;
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, f); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, f);
    }
    glBegin(GL_QUADS);
    glTexCoord2f(0, v1); glVertex2f(-1, -1);
    glTexCoord2f(u1, v1); glVertex2f(1, -1);
    glTexCoord2f(u1, 0); glVertex2f(1, 1);
    glTexCoord2f(0, 0); glVertex2f(-1, 1);
    glEnd();
    if (gl_grab_path) {   /* test runs: save what the GPU drew */
        static unsigned char buf[2000 * 1500 * 3]; int gw = w, gh = h; if (gw > 2000) gw = 2000; if (gh > 1500) gh = 1500;
        glReadBuffer(GL_BACK); glPixelStorei(GL_PACK_ALIGNMENT, 1);
        glReadPixels(x, ch - y - h, gw, gh, GL_RGB, GL_UNSIGNED_BYTE, buf);
        FILE *f = fopen(gl_grab_path, "wb"); if (f) { fprintf(f, "P6 %d %d 255%c", gw, gh, 10); for (int r = gh - 1; r >= 0; r--) fwrite(buf + r * gw * 3, 1, gw * 3, f); fclose(f); }
        gl_grab_path = NULL;
    }
    SwapBuffers(dc);
}

int gl_ok(void) { return ok; }
