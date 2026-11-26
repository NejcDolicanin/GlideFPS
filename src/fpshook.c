/*
** fpshook.c -- GlideFPS.dll: the part of GlideFPS that runs inside the game.
**
** The application installs it as a system-wide message hook, which loads it into every program that has a window.
** In a program that has glide2x.dll or glide3x.dll loaded it redirects grBufferSwap: the first five bytes of the
** function become a jump to hookSwap, which draws the display, puts the original bytes back, calls the function and
** sets the jump again.  That needs no knowledge of the function's code, so it works with any build of Glide.
**
** The display is drawn with Glide itself, as blended rectangles in vertex colours: the state is saved with
** grGlideGetState and put back afterwards, so the game does not notice.  (Writing through the linear frame buffer
** would be simpler but makes Glide wait for the card on every frame, which changes the frame rate being measured.)
** The font is made once with GDI from Courier New, at a size that fits the resolution.
**
** Times: QueryPerformanceCounter at the swap call and at its return.
**   frame time = return to return;  CPU time = return to the next call;  wait = call to return.
*/
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include "fps_shared.h"

typedef void  (__stdcall *PF_V)(void);
typedef void  (__stdcall *PF_1)(DWORD);
typedef void  (__stdcall *PF_2)(DWORD, DWORD);
typedef void  (__stdcall *PF_3)(DWORD, DWORD, DWORD);
typedef void  (__stdcall *PF_4)(DWORD, DWORD, DWORD, DWORD);
typedef void  (__stdcall *PF_5)(DWORD, DWORD, DWORD, DWORD, DWORD);
typedef DWORD (__stdcall *PF_R0)(void);
typedef DWORD (__stdcall *PF_R1)(DWORD);
typedef DWORD (__stdcall *PF_R3)(DWORD, DWORD, void *);
typedef DWORD (__stdcall *PF_R7)(DWORD, DWORD, DWORD, DWORD, DWORD, DWORD, DWORD);

/* Glide constants (the same values in Glide 2 and 3) */
#define GR_COMBINE_FUNCTION_LOCAL       1
#define GR_COMBINE_FACTOR_NONE          0
#define GR_COMBINE_LOCAL_ITERATED       0
#define GR_COMBINE_OTHER_NONE           2
#define GR_BLEND_ZERO                   0
#define GR_BLEND_SRC_ALPHA              1
#define GR_BLEND_ONE                    4
#define GR_BLEND_ONE_MINUS_SRC_ALPHA    5
#define GR_BUFFER_BACKBUFFER            1
#define GR_ORIGIN_UPPER_LEFT            0
#define GR_CMP_ALWAYS                   7
/* Glide 3 only */
#define GR_WINDOW_COORDS                0
#define GR_PARAM_XY                     0x01
#define GR_PARAM_Z                      0x02
#define GR_PARAM_W                      0x03
#define GR_PARAM_Q                      0x04
#define GR_PARAM_FOG_EXT                0x05
#define GR_PARAM_A                      0x10
#define GR_PARAM_RGB                    0x20
#define GR_PARAM_PARGB                  0x30
#define GR_PARAM_ST0                    0x40
#define GR_PARAM_ST1                    0x41
#define GR_PARAM_Q0                     0x50
#define GR_PARAM_Q1                     0x51
#define GR_TRIANGLES                    6
#define GR_BITS_DEPTH                   0x01
#define GR_BITS_RGBA                    0x02
#define GR_GLIDE_STATE_SIZE             0x06
#define GR_GLIDE_VERTEXLAYOUT_SIZE      0x07
#define GR_VIEWPORT                     0x26
#define GR_HARDWARE                     0xa1
#define GR_VERSION                      0xa4

/* ---- the redirect of one function ---- */
typedef struct {
    BYTE   *target;
    BYTE    orig[5], jmp[5];
    int     on;
} Patch;

typedef struct {
    int         ver;                    /* 2 or 3 */
    const char *dll;
    HMODULE     mod;
    Patch       swap, open;
    int         infoDone;
    int         w, h;                   /* screen size (Glide 3: the largest viewport seen since the open) */
    int         stateSize, layoutSize;
    PF_1        GetState, SetState, GetLayout, SetLayout, SstOrigin, CoordinateSpace, CullMode, RenderBuffer,
                DepthMask, DepthBufferMode, FogMode, AlphaTestFunction, ChromakeyMode;
    PF_V        DisableAllEffects;
    PF_5        ColorCombine, AlphaCombine;
    PF_4        AlphaBlendFunction, ClipWindow, DrawArray;
    PF_3        VertexLayout;
    PF_2        ColorMask, DrawPlanar;
    PF_3        DrawTriangle;
    PF_R3       Get;
    PF_R1       GetString;
    PF_R0       ScreenWidth, ScreenHeight;
    PF_1        GetVersion;
} Api;

static HINSTANCE  g_inst;
static HANDLE     g_map;
static FpsShared *g_sh;
static int        g_isApp;
static Api        g_api[2] = { { 2, "glide2x.dll" }, { 3, "glide3x.dll" } };

/* ---- everything a game needs; allocated at the first swap, so the DLL costs other programs nothing ---- */
#define RING        16384               /* frame times of the last seconds */
#define HIST        5000                /* frame-time histogram: 0.1 ms steps up to 500 ms */
#define SESSION_DELAY_US 20000000.0     /* the session's numbers leave out the game's first 20 seconds (intro, logos) */
#define BENCH_DELAY_MS   2000           /* a benchmark begins 2 s after the key, past any hitch the key caused */
#define MAXRECT     6000
#define MAXGLYPH    16384
#define STATEBUF    32768

typedef struct { BYTE x0, y0, x1, y1; } GlyphRect;
typedef struct { float x, y, z, r, g, b, ooz, a, oow, tmu[6]; } Vertex2;      /* Glide 2's GrVertex */
typedef struct { float x, y, r, g, b, a; } Vertex3;                           /* our Glide 3 layout */

/* what is kept of a stretch of frames: enough for average, lows, max and min */
typedef struct {
    double      us;                     /* its length */
    DWORD       n;                      /* its frames */
    DWORD       hist[HIST];             /* their frame times */
    double      binUs; DWORD binN;      /* the second being filled */
    float       maxFps, minFps;         /* best and worst full second */
} Acc;

typedef struct {
    double      freq;
    LARGE_INTEGER last;
    int         haveLast;
    /* the last second, for the FPS line */
    DWORD       ring[RING];
    DWORD       head, count;
    double      lifeUs;                 /* since the game's first frame: the session starts SESSION_DELAY_US in */
    Acc         sess, bench;            /* since then / since the benchmark began */
    /* what the display shows */
    double      sinceUpdate;
    float       fps, avg, frameMs, low1, low01, maxFps, minFps;
    int         haveStats;
    /* benchmark */
    int         rec;                    /* 0 off, 1 key pressed and waiting BENCH_DELAY_MS, 2 recording */
    DWORD       recAt;
    double      benchCpu, benchWait;
    DWORD       noteUntil; const char *note;
    int         keyDown;
    /* font */
    int         fontH, fontWant, fontWait, cw, ch;
    WORD        glyphFirst[97];
    GlyphRect   glyph[MAXGLYPH];
    /* the display as rectangles, rebuilt when its text changes */
    int         nrect, dirty, builtVer, builtW, builtH;
    LONG        builtMode, builtCorner, builtColor;
    Vertex3     v3[MAXRECT * 6];
    Vertex2     v2[MAXRECT * 4];
    BYTE        state[STATEBUF], layout[4096];
} Game;
static Game *g;

/* =================================================================================================================
** redirecting a function
*/
static void patchSet(Patch *p, int hooked)
{
    memcpy(p->target, hooked ? p->jmp : p->orig, 5);
    FlushInstructionCache(GetCurrentProcess(), p->target, 5);
}
static int patchInstall(Patch *p, BYTE *target, void *hook)
{
    DWORD old;

    p->on = 0;
    if (target == NULL || !VirtualProtect(target, 5, PAGE_EXECUTE_READWRITE, &old))
        return 0;
    p->target = target;
    memcpy(p->orig, target, 5);
    p->jmp[0] = 0xE9;
    *(DWORD *)(p->jmp + 1) = (DWORD)((BYTE *)hook - (target + 5));
    patchSet(p, 1);
    p->on = 1;
    return 1;
}
/* the jump is gone although the module is the same one: Glide was unloaded and loaded again at the same address
** (the code is the same, so the saved bytes still fit); put the jump back */
static void patchCheck(Patch *p)
{
    DWORD old;

    if (!p->on || memcmp(p->target, p->jmp, 5) == 0) return;
    if (IsBadWritePtr(p->target, 5) && !VirtualProtect(p->target, 5, PAGE_EXECUTE_READWRITE, &old)) return;
    patchSet(p, 1);
}
/* an export by its plain name: Glide's are __stdcall, "_name@bytes" */
static void *proc(HMODULE mod, const char *name, int bytes)
{
    char s[64];
    void *p;

    sprintf(s, "_%s@%d", name, bytes);
    p = (void *)GetProcAddress(mod, s);
    return p != NULL ? p : (void *)GetProcAddress(mod, name);
}

/* =================================================================================================================
** frame statistics
*/
static double usBetween(const LARGE_INTEGER *a, const LARGE_INTEGER *b)
{
    return (double)(b->QuadPart - a->QuadPart) * 1000000.0 / g->freq;
}
static int histBucket(double us)
{
    int b = (int)(us / 100.0);
    return b < 0 ? 0 : b >= HIST ? HIST - 1 : b;
}
/* the frame rate that all but the slowest `part` of n frames reach */
static float histLow(const DWORD *hist, DWORD n, DWORD part)
{
    DWORD k = (n + part / 2) / part, cum = 0;
    int b;

    if (n == 0) return 0.0f;
    if (k < 1) k = 1;
    for (b = HIST - 1; b > 0; b--) {
        cum += hist[b];
        if (cum >= k) break;
    }
    return (float)(1000000.0 / ((b + 0.5) * 100.0));
}
static void accAdd(Acc *a, double frameUs)
{
    a->us += frameUs; a->n++;
    a->hist[histBucket(frameUs)]++;
    a->binUs += frameUs; a->binN++;
    if (a->binUs >= 1000000.0) {                /* a full second: one value for max / min */
        float f = (float)(a->binN * 1000000.0 / a->binUs);
        if (a->maxFps == 0.0f || f > a->maxFps) a->maxFps = f;
        if (a->minFps == 0.0f || f < a->minFps) a->minFps = f;
        a->binUs = 0.0; a->binN = 0;
    }
}
/* twice a second: the numbers of the display.  FPS is the last second; the rest is the session (everything since
** 20 s after the game's first frame), or the run while a benchmark records */
static void statsUpdate(void)
{
    const Acc *a = g->rec == 2 ? &g->bench : &g->sess;
    DWORD i, n = 0;
    double t = 0.0;

    for (i = 0; i < g->count; i++) {
        DWORD us = g->ring[(g->head - 1 - i) & (RING - 1)];
        if (t + us > 1000000.0 && n > 0) break;
        t += us; n++;
    }
    g->fps = t > 0.0 ? (float)(n * 1000000.0 / t) : 0.0f;
    g->haveStats = a->n > 0;
    if (g->haveStats) {
        g->avg = (float)(a->n * 1000000.0 / a->us);
        g->frameMs = (float)(a->us / a->n / 1000.0);
        g->low1 = histLow(a->hist, a->n, 100);
        g->low01 = histLow(a->hist, a->n, 1000);
        g->maxFps = a->maxFps; g->minFps = a->minFps;
        if (g->maxFps == 0.0f) g->maxFps = g->minFps = g->avg;        /* no full second yet */
    }
    g->dirty = 1;
}
static void benchStop(const char *note);
static void benchBegin(void);
static void statsFrame(double frameUs, double cpuUs, double waitUs)
{
    DWORD us = frameUs < 1.0 ? 1 : frameUs > 4.0e9 ? 4000000000u : (DWORD)(frameUs + 0.5);

    g->ring[g->head & (RING - 1)] = us;
    g->head++;
    if (g->count < RING) g->count++;
    if (g->lifeUs >= SESSION_DELAY_US) accAdd(&g->sess, frameUs);
    else g->lifeUs += frameUs;
    if (g->rec == 1 && (LONG)(GetTickCount() - g->recAt) >= 0) {
        benchBegin();                           /* this frame is the last one before the run */
    } else if (g->rec == 2) {
        DWORD n = g_sh->benchFrames;
        if (n < FPS_MAX_FRAMES) {
            g_sh->frameUs[n] = us;
            g_sh->benchFrames = n + 1;
            accAdd(&g->bench, frameUs);
            g->benchCpu += cpuUs; g->benchWait += waitUs;
        } else {
            benchStop("FULL");
        }
    }
    g->sinceUpdate += frameUs;
    if (g->sinceUpdate >= 500000.0) {
        g->sinceUpdate = 0.0;
        statsUpdate();
    }
}

/* =================================================================================================================
** benchmark: the key reserves the run and fetches what could make the game hitch; recording begins BENCH_DELAY_MS
** later and ends at the second press
*/
static void benchArm(void)
{
    FpsShared *sh = g_sh;

    if (InterlockedCompareExchange((PVOID *)&sh->benchState, (PVOID)FPS_BENCH_RECORDING, (PVOID)FPS_BENCH_IDLE)
        != (PVOID)FPS_BENCH_IDLE) {
        g->note = "BUSY"; g->noteUntil = GetTickCount() + 3000; g->dirty = 1;   /* the last run is not written yet */
        return;
    }
    sh->benchFrames = 0;
    sh->gameTitle[0] = 0;
    GetWindowTextA(GetForegroundWindow(), sh->gameTitle, sizeof(sh->gameTitle));
    memset(&g->bench, 0, sizeof(g->bench));
    g->benchCpu = g->benchWait = 0.0;
    g->recAt = GetTickCount() + BENCH_DELAY_MS;
    g->rec = 1; g->dirty = 1;
}
static void benchBegin(void)
{
    GetLocalTime(&g_sh->benchStart);
    g->rec = 2; g->dirty = 1;
}
static void benchStop(const char *note)
{
    FpsShared *sh = g_sh;

    if (g->rec == 0) return;
    if (g->rec == 1) {                          /* pressed again before it began: nothing to write */
        g->rec = 0; g->dirty = 1;
        sh->benchState = FPS_BENCH_IDLE;
        return;
    }
    g->rec = 0;
    sh->benchCpuUs = g->benchCpu;
    sh->benchWaitUs = g->benchWait;
    sh->benchState = FPS_BENCH_DONE;
    PostMessageA(sh->appWnd, FPS_WM_BENCHDONE, 0, 0);
    g->note = note; g->noteUntil = GetTickCount() + 3000; g->dirty = 1;
}
/* the benchmark key: seen as a key message by the message hook, or by asking for its state at every swap (a game
** that reads the keyboard through DirectInput gets no key messages).  Both see the same press: one start or stop
** per 400 ms */
static LONG s_keyMsg;
static void hotkeyCheck(void)
{
    static DWORD lastToggle;
    int vk = g_sh->hotkey, down, pressed;
    DWORD now;

    if (vk == 0) return;
    down = (GetAsyncKeyState(vk) & 0x8000) != 0;
    pressed = (down && !g->keyDown) || InterlockedExchange(&s_keyMsg, 0);
    g->keyDown = down;
    now = GetTickCount();
    if (!pressed || now - lastToggle < 400) return;
    lastToggle = now;
    if (g->rec) benchStop("SAVED");
    else benchArm();
}

/* =================================================================================================================
** font: Courier New drawn by GDI into a small bitmap, each glyph kept as rectangles
*/
static void fontBuild(int pixelH)
{
    BITMAPINFO bi;
    HDC dc;
    HBITMAP bmp, oldBmp;
    HFONT font, oldFont;
    TEXTMETRICA tm;
    DWORD *bits = NULL;
    int c, x, y, n = 0;
    enum { CELL = 64 };

    g->fontH = pixelH;                          /* also when it fails: do not try again every frame */
    g->cw = g->ch = 0;
    dc = CreateCompatibleDC(NULL);
    if (dc == NULL) return;
    memset(&bi, 0, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = CELL; bi.bmiHeader.biHeight = -CELL;       /* top row first */
    bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32; bi.bmiHeader.biCompression = BI_RGB;
    bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, (void **)&bits, NULL, 0);
    font = CreateFontA(-pixelH, 0, 0, 0, FW_BOLD, 0, 0, 0, ANSI_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                       NONANTIALIASED_QUALITY, FIXED_PITCH | FF_MODERN, "Courier New");
    if (bmp != NULL && bits != NULL && font != NULL) {
        oldBmp = (HBITMAP)SelectObject(dc, bmp);
        oldFont = (HFONT)SelectObject(dc, font);
        SetTextColor(dc, RGB(255, 255, 255)); SetBkColor(dc, 0); SetBkMode(dc, OPAQUE);
        GetTextMetricsA(dc, &tm);
        g->cw = tm.tmAveCharWidth > CELL ? CELL : tm.tmAveCharWidth;
        g->ch = tm.tmHeight > CELL ? CELL : tm.tmHeight;
        for (c = 32; c < 127; c++) {
            GlyphRect open[CELL]; int nopen = 0;        /* rectangles that reach the row above */
            char ch = (char)c;
            g->glyphFirst[c - 32] = (WORD)n;
            memset(bits, 0, CELL * CELL * 4);
            TextOutA(dc, 0, 0, &ch, 1);
            GdiFlush();
            for (y = 0; y <= g->ch; y++) {
                GlyphRect next[CELL]; int nnext = 0, i;
                for (x = 0; y < g->ch && x < g->cw; x++) {
                    int x0;
                    if ((bits[y * CELL + x] & 0x00ff00) < 0x008000) continue;
                    x0 = x;
                    while (x < g->cw && (bits[y * CELL + x] & 0x00ff00) >= 0x008000) x++;
                    for (i = 0; i < nopen; i++)         /* the same run as in the row above: one taller rectangle */
                        if (open[i].x0 == x0 && open[i].x1 == x) break;
                    if (i < nopen) { next[nnext] = open[i]; open[i].x1 = 0; }
                    else { next[nnext].x0 = (BYTE)x0; next[nnext].x1 = (BYTE)x; next[nnext].y0 = (BYTE)y; }
                    next[nnext++].y1 = (BYTE)(y + 1);
                }
                for (i = 0; i < nopen; i++)             /* the ones that ended */
                    if (open[i].x1 != 0 && n < MAXGLYPH) g->glyph[n++] = open[i];
                memcpy(open, next, sizeof(GlyphRect) * nnext);
                nopen = nnext;
            }
        }
        g->glyphFirst[95] = g->glyphFirst[96] = (WORD)n;
        SelectObject(dc, oldFont);
        SelectObject(dc, oldBmp);
    }
    if (font != NULL) DeleteObject(font);
    if (bmp != NULL) DeleteObject(bmp);
    DeleteDC(dc);
    g->dirty = 1;
}

/* =================================================================================================================
** the display
*/
static const BYTE s_colors[7][3] = {
    { 255, 160, 0 }, { 255, 255, 255 }, { 255, 255, 0 }, { 0, 255, 255 }, { 70, 140, 255 }, { 0, 255, 0 }, { 255, 40, 40 }
};
static void rectAdd(Api *a, int x0, int y0, int x1, int y1, const BYTE *rgb, int alpha)
{
    int i;

    if (g->nrect >= MAXRECT) return;
    if (a->ver == 3) {
        static const BYTE cx[6] = { 0, 1, 1, 0, 1, 0 }, cy[6] = { 0, 0, 1, 0, 1, 1 };
        Vertex3 *v = g->v3 + g->nrect * 6;
        for (i = 0; i < 6; i++, v++) {
            v->x = (float)(cx[i] ? x1 : x0); v->y = (float)(cy[i] ? y1 : y0);
            v->r = rgb[0]; v->g = rgb[1]; v->b = rgb[2]; v->a = (float)alpha;
        }
    } else {
        static const BYTE cx[4] = { 0, 1, 1, 0 }, cy[4] = { 0, 0, 1, 1 };
        Vertex2 *v = g->v2 + g->nrect * 4;
        memset(v, 0, sizeof(Vertex2) * 4);
        for (i = 0; i < 4; i++, v++) {
            v->x = (float)(cx[i] ? x1 : x0); v->y = (float)(cy[i] ? y1 : y0);
            v->r = rgb[0]; v->g = rgb[1]; v->b = rgb[2]; v->a = (float)alpha;
            v->ooz = 65535.0f; v->oow = 1.0f;
        }
    }
    g->nrect++;
}
static void displayBuild(Api *a)
{
    static const BYTE black[3] = { 0, 0, 0 }, red[3] = { 255, 40, 40 }, white[3] = { 255, 255, 255 };
    FpsShared *sh = g_sh;
    char line[10][24];
    const BYTE *lineColor[10];
    int lineScale[10], scale, y;
    const BYTE *color = s_colors[(DWORD)sh->color < 7 ? sh->color : 0];
    int n = 0, i, len, maxLen = 0, pad, margin = 8, bw, bh, bx, by;

    if (sh->enabled) {
        if (sh->mode == FPS_MODE_DETAILED) {
            sprintf(line[n++], "FPS    %5.0f", g->fps);
            if (g->haveStats) {
                sprintf(line[n++], "AVG    %7.1f", g->avg);
                sprintf(line[n++], "FRAME  %7.2f ms", g->frameMs);
                sprintf(line[n++], "1%% LOW %7.1f", g->low1);
                sprintf(line[n++], "0.1%%   %7.1f", g->low01);
                sprintf(line[n++], "MAX    %7.1f", g->maxFps);
                sprintf(line[n++], "MIN    %7.1f", g->minFps);
            } else {                            /* the session has not begun (or the run has no frame yet) */
                static const char *name[6] = { "AVG", "FRAME", "1% LOW", "0.1%", "MAX", "MIN" };
                for (i = 0; i < 6; i++) sprintf(line[n++], "%-7s      -", name[i]);
            }
        } else {
            sprintf(line[n++], "%.0f", g->fps);
        }
        for (i = 0; i < n; i++) { lineColor[i] = color; lineScale[i] = sh->mode == FPS_MODE_DETAILED ? 1 : 2; }
        if (g->rec == 1) {
            LONG ms = (LONG)(g->recAt - GetTickCount());
            sprintf(line[n], "REC IN %ld", ms > 0 ? (ms + 999) / 1000 : 0);
            lineScale[n] = 1;
            lineColor[n++] = color == s_colors[6] ? white : red;
        } else if (g->rec == 2) {
            DWORD s = (DWORD)(g->bench.us / 1000000.0);
            sprintf(line[n], "REC %02lu:%02lu", s / 60, s % 60);
            lineScale[n] = 1;
            lineColor[n++] = color == s_colors[6] ? white : red;
        } else if (g->note != NULL) {
            strcpy(line[n], g->note);
            lineScale[n] = 1;
            lineColor[n++] = color == s_colors[6] ? white : red;
        }
    }
    g->nrect = 0;
    g->dirty = 0;
    g->builtVer = a->ver; g->builtW = a->w; g->builtH = a->h;
    g->builtMode = sh->mode; g->builtCorner = sh->corner; g->builtColor = sh->color;
    if (n == 0 || g->cw == 0) return;
    pad = g->cw / 2;
    bh = 2 * pad;
    for (i = 0; i < n; i++) {                   /* the simple display's number is twice the size */
        len = (int)strlen(line[i]) * lineScale[i];
        if (len > maxLen) maxLen = len;
        bh += g->ch * lineScale[i];
    }
    bw = maxLen * g->cw + 2 * pad;
    bx = (sh->corner == FPS_CORNER_TR || sh->corner == FPS_CORNER_BR) ? a->w - margin - bw : margin;
    by = (sh->corner == FPS_CORNER_BL || sh->corner == FPS_CORNER_BR) ? a->h - margin - bh : margin;
    if (bx < 0) bx = 0;
    if (by < 0) by = 0;
    rectAdd(a, bx, by, bx + bw, by + bh, black, 150);                 /* a dark backing so it reads on anything */
    y = by + pad;
    for (i = 0; i < n; i++) {
        const char *s = line[i];
        int x = bx + pad, k;
        scale = lineScale[i];
        for (; *s; s++, x += g->cw * scale) {
            int c = (BYTE)*s;
            if (c < 32 || c > 126) continue;
            for (k = g->glyphFirst[c - 32]; k < g->glyphFirst[c - 31]; k++) {
                const GlyphRect *r = &g->glyph[k];
                rectAdd(a, x + r->x0 * scale, y + r->y0 * scale, x + r->x1 * scale, y + r->y1 * scale, lineColor[i], 255);
            }
        }
        y += g->ch * scale;
    }
}
static void displayDraw(Api *a)
{
    FpsShared *sh = g_sh;
    int i, want;

    /* the screen size */
    if (a->ver == 2) {
        if (a->ScreenWidth && a->ScreenHeight) { a->w = (int)a->ScreenWidth(); a->h = (int)a->ScreenHeight(); }
    } else if (a->Get) {
        LONG vp[4] = { 0, 0, 0, 0 };
        a->Get(GR_VIEWPORT, sizeof(vp), vp);
        if (vp[0] + vp[2] > a->w) a->w = vp[0] + vp[2];
        if (vp[1] + vp[3] > a->h) a->h = vp[1] + vp[3];
    }
    if (a->w < 64 || a->h < 64 || a->w > 8192 || a->h > 8192) return;
    /* the font for it; made from the message hook (fpsPoll), here only when that does not come */
    want = a->h / 34;
    if (want < 12) want = 12;
    if (want > 44) want = 44;
    g->fontWant = want;
    if (g->fontH != want) {
        if (++g->fontWait < 30) return;
        fontBuild(want);
    }
    g->fontWait = 0;
    if (g->note != NULL && (LONG)(GetTickCount() - g->noteUntil) >= 0) { g->note = NULL; g->dirty = 1; }
    if (g->dirty || g->builtVer != a->ver || g->builtW != a->w || g->builtH != a->h || g->builtMode != sh->mode ||
        g->builtCorner != sh->corner || g->builtColor != sh->color)
        displayBuild(a);
    if (g->nrect == 0) return;
    if (a->GetState == NULL || a->SetState == NULL || a->stateSize > STATEBUF) return;
    if (a->ver == 3 && (a->DrawArray == NULL || a->VertexLayout == NULL || a->GetLayout == NULL ||
                        a->SetLayout == NULL || a->layoutSize > (int)sizeof(g->layout))) return;
    if (a->ver == 2 && a->DrawPlanar == NULL && a->DrawTriangle == NULL) return;

    a->GetState((DWORD)g->state);
    if (a->ver == 3) a->GetLayout((DWORD)g->layout);

    if (a->SstOrigin) a->SstOrigin(GR_ORIGIN_UPPER_LEFT);
    if (a->DisableAllEffects) a->DisableAllEffects();
    if (a->DepthBufferMode) a->DepthBufferMode(0);
    if (a->FogMode) a->FogMode(0);
    if (a->AlphaTestFunction) a->AlphaTestFunction(GR_CMP_ALWAYS);
    if (a->ChromakeyMode) a->ChromakeyMode(0);
    if (a->CullMode) a->CullMode(0);
    if (a->RenderBuffer) a->RenderBuffer(GR_BUFFER_BACKBUFFER);
    if (a->ColorMask) a->ColorMask(1, 0);
    if (a->DepthMask) a->DepthMask(0);
    if (a->ClipWindow) a->ClipWindow(0, 0, (DWORD)a->w, (DWORD)a->h);
    if (a->ColorCombine) a->ColorCombine(GR_COMBINE_FUNCTION_LOCAL, GR_COMBINE_FACTOR_NONE,
                                         GR_COMBINE_LOCAL_ITERATED, GR_COMBINE_OTHER_NONE, 0);
    if (a->AlphaCombine) a->AlphaCombine(GR_COMBINE_FUNCTION_LOCAL, GR_COMBINE_FACTOR_NONE,
                                         GR_COMBINE_LOCAL_ITERATED, GR_COMBINE_OTHER_NONE, 0);
    if (a->AlphaBlendFunction) a->AlphaBlendFunction(GR_BLEND_SRC_ALPHA, GR_BLEND_ONE_MINUS_SRC_ALPHA,
                                                     GR_BLEND_ONE, GR_BLEND_ZERO);
    if (a->ver == 3) {
        static const DWORD off[] = { GR_PARAM_Z, GR_PARAM_W, GR_PARAM_Q, GR_PARAM_FOG_EXT, GR_PARAM_PARGB,
                                     GR_PARAM_ST0, GR_PARAM_ST1, GR_PARAM_Q0, GR_PARAM_Q1 };
        if (a->CoordinateSpace) a->CoordinateSpace(GR_WINDOW_COORDS);
        for (i = 0; i < (int)(sizeof(off) / sizeof(off[0])); i++) a->VertexLayout(off[i], 0, 0);
        a->VertexLayout(GR_PARAM_XY, 0, 1);
        a->VertexLayout(GR_PARAM_RGB, 8, 1);
        a->VertexLayout(GR_PARAM_A, 20, 1);
        for (i = 0; i < g->nrect; i += 100) {
            int n = g->nrect - i > 100 ? 100 : g->nrect - i;
            a->DrawArray(GR_TRIANGLES, (DWORD)(n * 6), (DWORD)(g->v3 + i * 6), sizeof(Vertex3));
        }
        a->SetLayout((DWORD)g->layout);
    } else {
        for (i = 0; i < g->nrect; i++) {
            Vertex2 *v = g->v2 + i * 4;
            if (a->DrawPlanar) a->DrawPlanar(4, (DWORD)v);
            else { a->DrawTriangle((DWORD)v, (DWORD)(v + 1), (DWORD)(v + 2)); a->DrawTriangle((DWORD)v, (DWORD)(v + 2), (DWORD)(v + 3)); }
        }
    }
    a->SetState((DWORD)g->state);
}

/* =================================================================================================================
** the redirected functions
*/
static void apiInfo(Api *a)
{
    FpsShared *sh = g_sh;

    a->infoDone = 1;
    sh->glide = a->ver;
    GetModuleFileNameA(NULL, sh->gameExe, sizeof(sh->gameExe));
    GetModuleFileNameA(a->mod, sh->glideDll, sizeof(sh->glideDll));
    sh->glideInfo[0] = 0;
    sh->colorBits = 16;                         /* Glide 2 has nothing else; its wrapper's Glide 3 may */
    {
        Api *q = a->ver == 3 ? a : &g_api[1];
        LONG c[4] = { 0, 0, 0, 0 };
        if (q->mod && q->Get && q->Get(GR_BITS_RGBA, sizeof(c), c) && c[0] + c[1] + c[2] + c[3] > 16) sh->colorBits = 32;
    }
    if (a->ver == 3 && a->GetString) {
        const char *hw = (const char *)a->GetString(GR_HARDWARE), *ver = (const char *)a->GetString(GR_VERSION);
        LONG rgba[4] = { 0, 0, 0, 0 }, depth = 0;
        if (a->Get) { a->Get(GR_BITS_RGBA, sizeof(rgba), rgba); a->Get(GR_BITS_DEPTH, sizeof(depth), &depth); }
        _snprintf(sh->glideInfo, sizeof(sh->glideInfo) - 1, "%s, Glide %s, colour bits %ld/%ld/%ld/%ld, depth bits %ld",
                  hw ? hw : "?", ver ? ver : "?", rgba[0], rgba[1], rgba[2], rgba[3], depth);
    } else if (a->ver == 2 && a->GetVersion) {
        char v[96];
        memset(v, 0, sizeof(v));
        a->GetVersion((DWORD)v);
        _snprintf(sh->glideInfo, sizeof(sh->glideInfo) - 1, "Glide %s", v);
    }
    sh->glideInfo[sizeof(sh->glideInfo) - 1] = 0;
}
/* A glide2x.dll can be a wrapper that calls glide3x.dll (the Voodoo 4 / 5 one is): the game's one swap then comes
** through both redirects.  The outer one, the API the game uses, counts and draws; the one inside it only passes on */
static int s_inSwap;
static void onSwap(Api *a, DWORD interval)
{
    FpsShared *sh = g_sh;
    LARGE_INTEGER t0, t1;
    int active = sh != NULL && sh->appAlive;

    if (s_inSwap) {
        patchSet(&a->swap, 0);
        ((PF_1)a->swap.target)(interval);
        patchSet(&a->swap, 1);
        return;
    }

    if (active && g == NULL) {
        LARGE_INTEGER f;
        g = (Game *)VirtualAlloc(NULL, sizeof(Game), MEM_COMMIT, PAGE_READWRITE);
        if (g != NULL) { QueryPerformanceFrequency(&f); g->freq = f.QuadPart ? (double)f.QuadPart : 1.0; }
    }
    if (g == NULL) active = 0;
    if (active) {
        QueryPerformanceCounter(&t0);
        if (!a->infoDone) apiInfo(a);
        hotkeyCheck();
        if (sh->enabled) displayDraw(a);
    }
    s_inSwap = 1;
    patchSet(&a->swap, 0);
    ((PF_1)a->swap.target)(interval);
    patchSet(&a->swap, 1);
    s_inSwap = 0;
    if (active) {
        QueryPerformanceCounter(&t1);
        if (g->haveLast)
            statsFrame(usBetween(&g->last, &t1), usBetween(&g->last, &t0), usBetween(&t0, &t1));
        g->last = t1; g->haveLast = 1;
        sh->gamePid = GetCurrentProcessId();
        sh->lastSwapTick = GetTickCount();
        sh->glide = a->ver; sh->width = a->w; sh->height = a->h;
        sh->fps = g->fps;
    } else if (g != NULL) {
        g->haveLast = 0;
    }
}
static void __stdcall hookSwap2(DWORD interval) { onSwap(&g_api[0], interval); }
static void __stdcall hookSwap3(DWORD interval) { onSwap(&g_api[1], interval); }
/* Glide 3 has no call for the screen size: a new screen starts the search for it again (displayDraw) */
static DWORD __stdcall hookOpen3(DWORD hwnd, DWORD res, DWORD refresh, DWORD format, DWORD origin, DWORD colBuf, DWORD auxBuf)
{
    Api *a = &g_api[1];
    DWORD r;

    patchSet(&a->open, 0);
    r = ((PF_R7)a->open.target)(hwnd, res, refresh, format, origin, colBuf, auxBuf);
    patchSet(&a->open, 1);
    a->w = a->h = 0;
    a->infoDone = 0;
    return r;
}

static void apiInstall(Api *a, HMODULE mod)
{
    a->mod = mod;
    a->infoDone = 0; a->w = a->h = 0;
    a->GetState = (PF_1)proc(mod, "grGlideGetState", 4);
    a->SetState = (PF_1)proc(mod, "grGlideSetState", 4);
    a->SstOrigin = (PF_1)proc(mod, "grSstOrigin", 4);
    a->DisableAllEffects = (PF_V)proc(mod, "grDisableAllEffects", 0);
    a->DepthBufferMode = (PF_1)proc(mod, "grDepthBufferMode", 4);
    a->FogMode = (PF_1)proc(mod, "grFogMode", 4);
    a->AlphaTestFunction = (PF_1)proc(mod, "grAlphaTestFunction", 4);
    a->ChromakeyMode = (PF_1)proc(mod, "grChromakeyMode", 4);
    a->CullMode = (PF_1)proc(mod, "grCullMode", 4);
    a->RenderBuffer = (PF_1)proc(mod, "grRenderBuffer", 4);
    a->DepthMask = (PF_1)proc(mod, "grDepthMask", 4);
    a->ColorMask = (PF_2)proc(mod, "grColorMask", 8);
    a->ClipWindow = (PF_4)proc(mod, "grClipWindow", 16);
    a->ColorCombine = (PF_5)proc(mod, "grColorCombine", 20);
    a->AlphaCombine = (PF_5)proc(mod, "grAlphaCombine", 20);
    a->AlphaBlendFunction = (PF_4)proc(mod, "grAlphaBlendFunction", 16);
    a->stateSize = 0; a->layoutSize = 0;
    if (a->ver == 3) {
        LONG n = 0;
        a->Get = (PF_R3)proc(mod, "grGet", 12);
        a->GetString = (PF_R1)proc(mod, "grGetString", 4);
        a->GetLayout = (PF_1)proc(mod, "grGlideGetVertexLayout", 4);
        a->SetLayout = (PF_1)proc(mod, "grGlideSetVertexLayout", 4);
        a->CoordinateSpace = (PF_1)proc(mod, "grCoordinateSpace", 4);
        a->VertexLayout = (PF_3)proc(mod, "grVertexLayout", 12);
        a->DrawArray = (PF_4)proc(mod, "grDrawVertexArrayContiguous", 16);
        if (a->Get) {
            if (a->Get(GR_GLIDE_STATE_SIZE, sizeof(n), &n)) a->stateSize = n;
            n = 0;
            if (a->Get(GR_GLIDE_VERTEXLAYOUT_SIZE, sizeof(n), &n)) a->layoutSize = n;
        }
        patchInstall(&a->open, (BYTE *)proc(mod, "grSstWinOpen", 28), (void *)hookOpen3);
    } else {
        a->ScreenWidth = (PF_R0)proc(mod, "grSstScreenWidth", 0);
        a->ScreenHeight = (PF_R0)proc(mod, "grSstScreenHeight", 0);
        a->GetVersion = (PF_1)proc(mod, "grGlideGetVersion", 4);
        a->DrawPlanar = (PF_2)proc(mod, "grDrawPlanarPolygonVertexList", 8);
        a->DrawTriangle = (PF_3)proc(mod, "grDrawTriangle", 12);
    }
    patchInstall(&a->swap, (BYTE *)proc(mod, "grBufferSwap", 4), a->ver == 3 ? (void *)hookSwap3 : (void *)hookSwap2);
}
static UINT  s_timer;
static DWORD s_timerThread;
/* from the message hooks, a few times a second: is Glide loaded here, and is our jump still in it */
static void fpsPoll(void)
{
    static DWORD last;
    DWORD now;
    int i;

    if (g_isApp || g_sh == NULL || !g_sh->appAlive) return;
    /* a game that reads its input through DirectInput may get no messages for minutes: a timer on this thread makes
    ** one a second for as long as the game looks at its queue, so Glide loaded later is still found */
    if (s_timer == 0) { s_timer = SetTimer(NULL, 0, 1000, NULL); s_timerThread = GetCurrentThreadId(); }
    now = GetTickCount();
    if (now - last < 250) return;
    last = now;
    for (i = 0; i < 2; i++) {
        Api *a = &g_api[i];
        HMODULE mod = GetModuleHandleA(a->dll);
        if (mod == NULL) { a->mod = NULL; a->swap.on = a->open.on = 0; continue; }
        if (mod != a->mod) apiInstall(a, mod);
        else { patchCheck(&a->swap); patchCheck(&a->open); }
    }
    if (g != NULL && g->fontWant != 0 && g->fontH != g->fontWant) fontBuild(g->fontWant);
}
static LRESULT CALLBACK hookMsgProc(int code, WPARAM wp, LPARAM lp)
{
    if (code >= 0) {
        const MSG *m = (const MSG *)lp;
        fpsPoll();
        if (!g_isApp && g_sh != NULL && wp == PM_REMOVE && m != NULL && m->message == WM_KEYDOWN &&
            (LONG)m->wParam == g_sh->hotkey && !(m->lParam & 0x40000000))      /* not a repeat */
            InterlockedExchange(&s_keyMsg, 1);
    }
    return CallNextHookEx(g_sh ? g_sh->hookMsg : NULL, code, wp, lp);
}
static LRESULT CALLBACK hookCbtProc(int code, WPARAM wp, LPARAM lp)
{
    if (code >= 0) fpsPoll();
    return CallNextHookEx(g_sh ? g_sh->hookCbt : NULL, code, wp, lp);
}

/* ---- for the application ---- */
__declspec(dllexport) BOOL FpsInstall(void)
{
    g_isApp = 1;
    if (g_sh == NULL) return FALSE;
    g_sh->hookMsg = SetWindowsHookExA(WH_GETMESSAGE, hookMsgProc, g_inst, 0);
    g_sh->hookCbt = SetWindowsHookExA(WH_CBT, hookCbtProc, g_inst, 0);
    return g_sh->hookMsg != NULL;
}
__declspec(dllexport) void FpsUninstall(void)
{
    if (g_sh == NULL) return;
    if (g_sh->hookMsg) UnhookWindowsHookEx(g_sh->hookMsg);
    if (g_sh->hookCbt) UnhookWindowsHookEx(g_sh->hookCbt);
    g_sh->hookMsg = g_sh->hookCbt = NULL;
}

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID reserved)
{
    int i;

    if (reason == DLL_PROCESS_ATTACH) {
        g_inst = inst;
        DisableThreadLibraryCalls(inst);
        g_map = OpenFileMappingA(FILE_MAP_ALL_ACCESS, FALSE, FPS_MAP_NAME);
        if (g_map != NULL) g_sh = (FpsShared *)MapViewOfFile(g_map, FILE_MAP_ALL_ACCESS, 0, 0, 0);
    } else if (reason == DLL_PROCESS_DETACH) {
        if (g != NULL && g->rec && g_sh != NULL) benchStop("SAVED");      /* the game ended in the middle of a run */
        if (reserved == NULL) {                         /* unloaded from a running program: take the jumps out */
            for (i = 0; i < 2; i++) {
                Api *a = &g_api[i];
                if (a->mod == NULL || GetModuleHandleA(a->dll) != a->mod) continue;
                if (a->swap.on && memcmp(a->swap.target, a->swap.jmp, 5) == 0) patchSet(&a->swap, 0);
                if (a->open.on && memcmp(a->open.target, a->open.jmp, 5) == 0) patchSet(&a->open, 0);
            }
            if (g != NULL) VirtualFree(g, 0, MEM_RELEASE);
            if (s_timer != 0 && s_timerThread == GetCurrentThreadId()) KillTimer(NULL, s_timer);
        }
        if (g_sh != NULL) UnmapViewOfFile(g_sh);
        if (g_map != NULL) CloseHandle(g_map);
    }
    return TRUE;
}
