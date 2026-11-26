/*
** fakeglide.c -- a stand-in glide3x.dll (or glide2x.dll with FAKE_GLIDE2) for testing GlideFPS without a Voodoo:
** it exports the functions GlideFPS.dll uses, draws its rectangles into a 640x480 picture, shows that in the game's
** window at every swap and saves it as shot_glide2.bmp / shot_glide3.bmp at the swap numbered in FAKE_SHOT.
** fakeglide.log gets the call counts, so a missing state restore shows.
*/
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define W 640
#define H 480
#define X __declspec(dllexport)
static DWORD s_fb[W * H];
static HWND  s_hwnd;
static int   s_swaps, s_get, s_set, s_getLayout, s_setLayout, s_rects, s_offXY = -1, s_offRGB = -1, s_offA = -1;
static int   s_origin = -1, s_blend[2];

static void fill(float fx0, float fy0, float fx1, float fy1, float r, float g, float b, float a)
{
    int x0 = (int)fx0, y0 = (int)fy0, x1 = (int)fx1, y1 = (int)fy1, x, y, ia = (int)a;
    if (x0 < 0) x0 = 0; if (y0 < 0) y0 = 0; if (x1 > W) x1 = W; if (y1 > H) y1 = H;
    for (y = y0; y < y1; y++)
        for (x = x0; x < x1; x++) {
            DWORD d = s_fb[y * W + x];
            int dr = (d >> 16) & 255, dg = (d >> 8) & 255, db = d & 255;
            dr = (dr * (255 - ia) + (int)r * ia) / 255; dg = (dg * (255 - ia) + (int)g * ia) / 255;
            db = (db * (255 - ia) + (int)b * ia) / 255;
            s_fb[y * W + x] = (DWORD)(dr << 16 | dg << 8 | db);
        }
    s_rects++;
}
static void rectOf(const float *v, int n, int stride, int offXY, int offRGB, int offA)
{
    float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
    const float *c = (const float *)((const char *)v + offRGB), *al = (const float *)((const char *)v + offA);
    int i;
    for (i = 0; i < n; i++) {
        const float *p = (const float *)((const char *)v + i * stride + offXY);
        if (p[0] < x0) x0 = p[0]; if (p[0] > x1) x1 = p[0];
        if (p[1] < y0) y0 = p[1]; if (p[1] > y1) y1 = p[1];
    }
    fill(x0, y0, x1, y1, c[0], c[1], c[2], al[0]);
}
static void saveBmp(const char *name)
{
    BITMAPFILEHEADER fh; BITMAPINFOHEADER ih; FILE *f = fopen(name, "wb");
    if (!f) return;
    memset(&fh, 0, sizeof(fh)); memset(&ih, 0, sizeof(ih));
    fh.bfType = 0x4d42; fh.bfOffBits = sizeof(fh) + sizeof(ih); fh.bfSize = fh.bfOffBits + W * H * 4;
    ih.biSize = sizeof(ih); ih.biWidth = W; ih.biHeight = -H; ih.biPlanes = 1; ih.biBitCount = 32;
    fwrite(&fh, sizeof(fh), 1, f); fwrite(&ih, sizeof(ih), 1, f); fwrite(s_fb, 4, W * H, f); fclose(f);
}
static void clearFb(void)
{
    int x, y;
    for (y = 0; y < H; y++) for (x = 0; x < W; x++)             /* a bright busy picture: the display must still read */
        s_fb[y * W + x] = ((x / 32 + y / 32) & 1) ? 0xf0f0e0 : 0x80c0ff;
}

X DWORD __stdcall grSstWinOpen(DWORD hwnd, DWORD res, DWORD ref, DWORD fmt, DWORD origin, DWORD cb, DWORD ab)
{ (void)res; (void)ref; (void)fmt; (void)cb; (void)ab; s_hwnd = (HWND)hwnd; s_origin = (int)origin; clearFb(); return 1; }
X void __stdcall grBufferSwap(DWORD interval)
{
    const char *shot = getenv("FAKE_SHOT");
    BITMAPINFO bi; HDC dc;
    (void)interval;
    s_swaps++;
    if (shot && atoi(shot) == s_swaps) {
#ifdef FAKE_GLIDE2
        saveBmp("shot_glide2.bmp");
#else
        saveBmp("shot_glide3.bmp");
#endif
    }
    memset(&bi, 0, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader); bi.bmiHeader.biWidth = W; bi.bmiHeader.biHeight = -H;
    bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32;
    dc = GetDC(s_hwnd);
    SetDIBitsToDevice(dc, 0, 0, W, H, 0, 0, 0, H, s_fb, &bi, DIB_RGB_COLORS);
    ReleaseDC(s_hwnd, dc);
    clearFb();
#ifdef FAKE_GLIDE2
    if (getenv("FAKE_WRAP")) {                  /* as a Glide 2 wrapper on Glide 3: the swap goes on to glide3x.dll */
        static void (__stdcall *swap3)(DWORD);
        if (!swap3) {
            HMODULE g3 = LoadLibraryA("glide3x.dll");
            DWORD (__stdcall *open3)(DWORD, DWORD, DWORD, DWORD, DWORD, DWORD, DWORD);
            open3 = (void *)GetProcAddress(g3, "_grSstWinOpen@28");
            swap3 = (void *)GetProcAddress(g3, "_grBufferSwap@4");
            if (open3) open3((DWORD)s_hwnd, 7, 0, 0, 1, 2, 1);
        }
        if (swap3) swap3(interval);
    }
#endif
}
X void __stdcall grGlideGetState(void *p) { memset(p, 0xAB, 316); s_get++; }
X void __stdcall grGlideSetState(const void *p) { if (*(const BYTE *)p == 0xAB) s_set++; s_origin = -1; }
X void __stdcall grSstOrigin(DWORD o) { s_origin = (int)o; }
X void __stdcall grDisableAllEffects(void) {}
X void __stdcall grDepthBufferMode(DWORD a) { (void)a; }
X void __stdcall grFogMode(DWORD a) { (void)a; }
X void __stdcall grAlphaTestFunction(DWORD a) { (void)a; }
X void __stdcall grChromakeyMode(DWORD a) { (void)a; }
X void __stdcall grCullMode(DWORD a) { (void)a; }
X void __stdcall grRenderBuffer(DWORD a) { (void)a; }
X void __stdcall grDepthMask(DWORD a) { (void)a; }
X void __stdcall grColorMask(DWORD a, DWORD b) { (void)a; (void)b; }
X void __stdcall grClipWindow(DWORD a, DWORD b, DWORD c, DWORD d) { (void)a; (void)b; (void)c; (void)d; }
X void __stdcall grColorCombine(DWORD a, DWORD b, DWORD c, DWORD d, DWORD e) { (void)a; (void)b; (void)c; (void)d; (void)e; }
X void __stdcall grAlphaCombine(DWORD a, DWORD b, DWORD c, DWORD d, DWORD e) { (void)a; (void)b; (void)c; (void)d; (void)e; }
X void __stdcall grAlphaBlendFunction(DWORD a, DWORD b, DWORD c, DWORD d) { s_blend[0] = (int)a; s_blend[1] = (int)b; (void)c; (void)d; }
#ifdef FAKE_GLIDE2
X DWORD __stdcall grSstScreenWidth(void) { return W; }
X DWORD __stdcall grSstScreenHeight(void) { return H; }
X void __stdcall grGlideGetVersion(char *v) { strcpy(v, "2.61.00.fake"); }
X void __stdcall grDrawPlanarPolygonVertexList(int n, const float *v) { if (s_origin == 0) rectOf(v, n, 60, 0, 12, 28); }
X void __stdcall grDrawTriangle(const void *a, const void *b, const void *c) { (void)a; (void)b; (void)c; }
#else
X DWORD __stdcall grGet(DWORD pname, DWORD len, LONG *p)
{
    (void)len;
    switch (pname) {
      case 0x26: p[0] = 0; p[1] = 0; p[2] = W; p[3] = H; return 16;
      case 0x06: p[0] = 316; return 4;
      case 0x07: p[0] = 64; return 4;
      case 0x02: p[0] = 5; p[1] = 6; p[2] = 5; p[3] = 0; return 16;
      case 0x01: p[0] = 16; return 4;
    }
    return 0;
}
X const char *__stdcall grGetString(DWORD pname) { return pname == 0xa1 ? "Fake Voodoo" : pname == 0xa4 ? "3.10.00.fake" : "?"; }
X void __stdcall grGlideGetVertexLayout(void *p) { memset(p, 0xCD, 64); s_getLayout++; }
X void __stdcall grGlideSetVertexLayout(const void *p) { if (*(const BYTE *)p == 0xCD) s_setLayout++; s_offXY = s_offRGB = s_offA = -1; }
X void __stdcall grCoordinateSpace(DWORD a) { (void)a; }
X void __stdcall grVertexLayout(DWORD param, LONG off, DWORD mode)
{
    if (!mode) return;
    if (param == 0x01) s_offXY = off; else if (param == 0x20) s_offRGB = off; else if (param == 0x10) s_offA = off;
}
X void __stdcall grDrawVertexArrayContiguous(DWORD mode, DWORD count, const float *v, DWORD stride)
{
    DWORD i;
    if (mode != 6 || s_origin != 0 || s_offXY < 0 || s_offRGB < 0 || s_offA < 0) return;
    for (i = 0; i + 6 <= count; i += 6)
        rectOf((const float *)((const char *)v + i * stride), 6, (int)stride, s_offXY, s_offRGB, s_offA);
}
#endif
BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID reserved)
{
    (void)inst; (void)reserved;
    if (reason == DLL_PROCESS_DETACH) {
        FILE *f = fopen("fakeglide.log", "a");
        if (f) {
            fprintf(f, "swaps %d  getState %d  setState %d  getLayout %d  setLayout %d  rects %d  blend %d/%d\n",
                    s_swaps, s_get, s_set, s_getLayout, s_setLayout, s_rects, s_blend[0], s_blend[1]);
            fclose(f);
        }
    }
    return TRUE;
}
