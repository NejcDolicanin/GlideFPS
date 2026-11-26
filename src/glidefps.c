/*
** glidefps.c -- GlideFPS.exe: frame rate display and benchmark for Glide 2 and Glide 3 games (Windows 98 and up).
**
** This is the window and the tray icon.  It keeps the settings (GlideFPS.ini beside the program), shares them with
** GlideFPS.dll through a named block of memory (fps_shared.h) and has that DLL loaded into the games as a message
** hook.  When a benchmark ends, the DLL has left the frame times in the shared memory; the numbers are worked out
** and the report and the frame time log are written here, into the folder Benchmarks beside the program.
**
**   GlideFPS.exe          start (a second start shows the running one)
**   GlideFPS.exe -tray    start in the tray
**   GlideFPS.exe -quit    close the running one
**
** Closing the window puts it in the tray; the tray menu has "Open App", "About" and "Close App".
*/
#include <windows.h>
#include <shellapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "fps_shared.h"

#define WM_TRAY         (WM_APP + 10)
#define ID_ENABLE       100
#define ID_MODE         101
#define ID_CORNER       102
#define ID_COLOR        103
#define ID_KEY          104
#define ID_FOLDER       105
#define ID_GAME         110
#define ID_FPS          111
#define ID_BENCH        112
#define ID_LAST         113
#define ID_TRAY_OPEN    200
#define ID_TRAY_CLOSE   201
#define ID_ABOUT        202
#define ID_LINK         203
#define FPS_URL         "https://github.com/NejcDolicanin/GlideFPS"

static const char *s_modes[]   = { "Simple (FPS only)", "Detailed" };
static const char *s_corners[] = { "Top left", "Top right", "Bottom left", "Bottom right" };
static const char *s_colors[]  = { "Orange", "White", "Yellow", "Cyan", "Blue", "Green", "Red" };
static const struct { const char *name; int vk; } s_keys[] = {
    { "Scroll Lock", VK_SCROLL }, { "Pause", VK_PAUSE }, { "F9", VK_F9 }, { "F10", VK_F10 }, { "F11", VK_F11 },
    { "F12", VK_F12 }
};
#define NKEYS ((int)(sizeof(s_keys) / sizeof(s_keys[0])))

static HINSTANCE  g_inst;
static HWND       g_wnd, g_about;
static HANDLE     g_map;
static FpsShared *g_sh;
static HMODULE    g_dll;
static UINT       g_taskbarMsg;
static char       g_dir[MAX_PATH], g_ini[MAX_PATH], g_out[MAX_PATH], g_lastFile[MAX_PATH];
static NOTIFYICONDATAA g_nid;

/* =================================================================================================================
** settings
*/
static void settingsLoad(void)
{
    int i, vk;

    g_sh->enabled = GetPrivateProfileIntA("GlideFPS", "Show", 1, g_ini) != 0;
    g_sh->mode = GetPrivateProfileIntA("GlideFPS", "Mode", FPS_MODE_SIMPLE, g_ini) == FPS_MODE_DETAILED;
    g_sh->corner = GetPrivateProfileIntA("GlideFPS", "Corner", FPS_CORNER_TL, g_ini) & 3;
    g_sh->color = GetPrivateProfileIntA("GlideFPS", "Colour", 0, g_ini);
    if (g_sh->color < 0 || g_sh->color > 6) g_sh->color = 0;
    vk = GetPrivateProfileIntA("GlideFPS", "BenchmarkKey", VK_SCROLL, g_ini);
    g_sh->hotkey = VK_SCROLL;
    for (i = 0; i < NKEYS; i++)
        if (s_keys[i].vk == vk) g_sh->hotkey = vk;
}
static void settingsSave(void)
{
    char s[16];

    sprintf(s, "%ld", g_sh->enabled); WritePrivateProfileStringA("GlideFPS", "Show", s, g_ini);
    sprintf(s, "%ld", g_sh->mode);    WritePrivateProfileStringA("GlideFPS", "Mode", s, g_ini);
    sprintf(s, "%ld", g_sh->corner);  WritePrivateProfileStringA("GlideFPS", "Corner", s, g_ini);
    sprintf(s, "%ld", g_sh->color);   WritePrivateProfileStringA("GlideFPS", "Colour", s, g_ini);
    sprintf(s, "%ld", g_sh->hotkey);  WritePrivateProfileStringA("GlideFPS", "BenchmarkKey", s, g_ini);
}

/* =================================================================================================================
** the computer, for the report
*/
static int cpuidOk(void)
{
    int ok = 0;
    __try {
        __asm {
            pushfd
            pop  eax
            mov  ecx, eax
            xor  eax, 200000h
            push eax
            popfd
            pushfd
            pop  eax
            xor  eax, ecx
            and  eax, 200000h
            mov  ok, eax
            push ecx
            popfd
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { ok = 0; }
    return ok != 0;
}
static void cpuid(DWORD leaf, DWORD *r)
{
    DWORD a, b, c, d;
    __asm {
        push ebx
        mov  eax, leaf
        xor  ecx, ecx
        _emit 0x0f
        _emit 0xa2
        mov  a, eax
        mov  eax, ebx
        mov  c, ecx
        mov  d, edx
        pop  ebx
        mov  b, eax
    }
    r[0] = a; r[1] = b; r[2] = c; r[3] = d;
}
static double cpuMHz(void)
{
    LARGE_INTEGER f, q0, q1;
    DWORD lo0, hi0, lo1, hi1;
    double us;

    if (!QueryPerformanceFrequency(&f) || f.QuadPart == 0) return 0.0;
    QueryPerformanceCounter(&q0);
    __asm { _emit 0x0f } __asm { _emit 0x31 } __asm { mov lo0, eax } __asm { mov hi0, edx }
    Sleep(150);
    QueryPerformanceCounter(&q1);
    __asm { _emit 0x0f } __asm { _emit 0x31 } __asm { mov lo1, eax } __asm { mov hi1, edx }
    us = (double)(q1.QuadPart - q0.QuadPart) * 1000000.0 / (double)f.QuadPart;
    if (us <= 0.0) return 0.0;
    return ((double)(hi1 - hi0) * 4294967296.0 + (double)lo1 - (double)lo0) / us;
}
static void cpuName(char *out, int size)
{
    DWORD r[4], max;
    char vendor[13], brand[49];
    double mhz = 0.0;
    int tsc = 0;

    strcpy(out, "unknown");
    if (!cpuidOk()) return;
    cpuid(0, r);
    memcpy(vendor, &r[1], 4); memcpy(vendor + 4, &r[3], 4); memcpy(vendor + 8, &r[2], 4); vendor[12] = 0;
    cpuid(1, r);
    tsc = (r[3] & 0x10) != 0;
    sprintf(brand, "family %lu model %lu stepping %lu", (r[0] >> 8) & 15, (r[0] >> 4) & 15, r[0] & 15);
    cpuid(0x80000000, r);
    max = r[0];
    if (max >= 0x80000004 && max < 0x80000100) {
        char *p = brand;
        cpuid(0x80000002, (DWORD *)brand); cpuid(0x80000003, (DWORD *)(brand + 16)); cpuid(0x80000004, (DWORD *)(brand + 32));
        brand[48] = 0;
        while (*p == ' ') p++;
        memmove(brand, p, strlen(p) + 1);
        for (p = brand + strlen(brand); p > brand && p[-1] == ' '; ) *--p = 0;
    }
    if (tsc) {
        __try { mhz = cpuMHz(); } __except (EXCEPTION_EXECUTE_HANDLER) { mhz = 0.0; }
    }
    if (mhz > 0.0) _snprintf(out, size - 1, "%s, %s, %.0f MHz", vendor, brand, mhz);
    else _snprintf(out, size - 1, "%s, %s", vendor, brand);
    out[size - 1] = 0;
}
static void osName(char *out, int size)
{
    OSVERSIONINFOA v;
    const char *name = "Windows";

    memset(&v, 0, sizeof(v));
    v.dwOSVersionInfoSize = sizeof(v);
    GetVersionExA(&v);
    if (v.dwPlatformId == VER_PLATFORM_WIN32_WINDOWS)
        name = v.dwMinorVersion >= 90 ? "Windows Me" : v.dwMinorVersion >= 10 ? "Windows 98" : "Windows 95";
    else if (v.dwPlatformId == VER_PLATFORM_WIN32_NT)
        name = v.dwMajorVersion == 5 ? (v.dwMinorVersion == 0 ? "Windows 2000" : "Windows XP") : "Windows NT";
    _snprintf(out, size - 1, "%s %lu.%lu.%lu %s", name, v.dwMajorVersion, v.dwMinorVersion,
              v.dwBuildNumber & 0xffff, v.szCSDVersion);
    out[size - 1] = 0;
}
/* the display adapter's name from the registry (Windows 9x: the first display class entry) */
static void regText(HKEY key, const char *name, char *out, DWORD size)
{
    DWORD type, n = size;
    if (RegQueryValueExA(key, name, NULL, &type, (BYTE *)out, &n) != ERROR_SUCCESS || type != REG_SZ) out[0] = 0;
    out[size - 1] = 0;
}
/* The display adapter and its driver, from the device's own registry entries (a 3dfx card first, if there are
** several).  The driver's name is the manufacturer line of its INF, which is where the driver package puts its
** version; the date is the INF's DriverVer. */
static void displayInfo(char *adapter, char *driver, DWORD size)
{
    static const char *enumRoot[] = { "Enum\\PCI", "System\\CurrentControlSet\\Enum\\PCI" };
    static const char *classRoot[] = { "System\\CurrentControlSet\\Services\\Class", "System\\CurrentControlSet\\Control\\Class" };
    char dev[256], inst[256], path[600], cls[64], drv[128], mfg[128], date[64], prov[128];
    HKEY root, node, key;
    DWORD r, i, j;
    int best = 0, rank;

    adapter[0] = driver[0] = 0;
    for (r = 0; r < 2; r++) {
        if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, enumRoot[r], 0, KEY_READ, &root) != ERROR_SUCCESS) continue;
        for (i = 0; RegEnumKeyA(root, i, dev, sizeof(dev)) == ERROR_SUCCESS; i++) {
            for (j = 0; ; j++) {
                sprintf(path, "%s\\%s", enumRoot[r], dev);
                if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, path, 0, KEY_READ, &node) != ERROR_SUCCESS) break;
                if (RegEnumKeyA(node, j, inst, sizeof(inst)) != ERROR_SUCCESS) { RegCloseKey(node); break; }
                RegCloseKey(node);
                sprintf(path, "%s\\%s\\%s", enumRoot[r], dev, inst);
                if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, path, 0, KEY_READ, &node) != ERROR_SUCCESS) continue;
                regText(node, "Class", cls, sizeof(cls));
                rank = _stricmp(cls, "Display") != 0 ? 0 : _strnicmp(dev, "VEN_121A", 8) == 0 ? 2 : 1;
                if (rank > best) {
                    best = rank;
                    regText(node, "DeviceDesc", adapter, size);
                    regText(node, "Mfg", mfg, sizeof(mfg));
                    regText(node, "Driver", drv, sizeof(drv));
                    date[0] = prov[0] = 0;
                    sprintf(path, "%s\\%s", classRoot[r], drv);
                    if (drv[0] && RegOpenKeyExA(HKEY_LOCAL_MACHINE, path, 0, KEY_READ, &key) == ERROR_SUCCESS) {
                        regText(key, "DriverDate", date, sizeof(date));
                        regText(key, "ProviderName", prov, sizeof(prov));
                        if (adapter[0] == 0) regText(key, "DriverDesc", adapter, size);
                        RegCloseKey(key);
                    }
                    if (mfg[0] == 0) strcpy(mfg, prov);
                    if (mfg[0] == 0) _snprintf(driver, size - 1, "%s", date);
                    else _snprintf(driver, size - 1, "%s%s%s%s", mfg, date[0] ? " (" : "", date, date[0] ? ")" : "");
                    driver[size - 1] = 0;
                }
                RegCloseKey(node);
            }
        }
        RegCloseKey(root);
    }
    if (adapter[0] == 0 && RegOpenKeyExA(HKEY_LOCAL_MACHINE, "System\\CurrentControlSet\\Services\\Class\\Display\\0000",
                                         0, KEY_READ, &key) == ERROR_SUCCESS) {
        regText(key, "DriverDesc", adapter, size);
        RegCloseKey(key);
    }
}
static void fileVersion(const char *path, char *out)
{
    DWORD dummy, n = GetFileVersionInfoSizeA((char *)path, &dummy);
    void *buf;
    VS_FIXEDFILEINFO *fi;
    UINT len;

    out[0] = 0;
    if (n == 0 || (buf = malloc(n)) == NULL) return;
    if (GetFileVersionInfoA((char *)path, 0, n, buf) && VerQueryValueA(buf, "\\", (void **)&fi, &len) && len >= sizeof(*fi))
        sprintf(out, "%u.%u.%u.%u", HIWORD(fi->dwFileVersionMS), LOWORD(fi->dwFileVersionMS),
                HIWORD(fi->dwFileVersionLS), LOWORD(fi->dwFileVersionLS));
    free(buf);
}

/* =================================================================================================================
** the report of a finished benchmark
*/
static int cmpDword(const void *a, const void *b)
{
    DWORD x = *(const DWORD *)a, y = *(const DWORD *)b;
    return x < y ? -1 : x > y;
}
/* the frame time that all but the slowest n / part frames stay under (the same rule as the DLL's display) */
static DWORD lowTime(const DWORD *sorted, DWORD n, DWORD part)
{
    DWORD k = (n + part / 2) / part;
    if (k < 1) k = 1;
    if (k > n) k = n;
    return sorted[n - k];
}
static void benchWrite(void)
{
    FpsShared *sh = g_sh;
    DWORD n = sh->benchFrames, i, binN = 0, *t, low1, low01;
    double total = 0.0, bin = 0.0, maxFps = 0.0, minFps = 0.0, avgFps, secs;
    char path[MAX_PATH], name[MAX_PATH], ver[64], text[512], text2[512], *p;
    SYSTEMTIME st = sh->benchStart;
    MEMORYSTATUS ms;
    FILE *f;

    if (n > FPS_MAX_FRAMES) n = FPS_MAX_FRAMES;
    if (n == 0 || (t = (DWORD *)malloc(n * sizeof(DWORD))) == NULL) {
        sh->benchState = FPS_BENCH_IDLE;
        return;
    }
    memcpy(t, sh->frameUs, n * sizeof(DWORD));
    for (i = 0; i < n; i++) {
        total += t[i];
        bin += t[i]; binN++;
        if (bin >= 1000000.0) {                 /* max / min: the frame rate of each full second, as Fraps does */
            double fps = binN * 1000000.0 / bin;
            if (maxFps == 0.0 || fps > maxFps) maxFps = fps;
            if (minFps == 0.0 || fps < minFps) minFps = fps;
            bin = 0.0; binN = 0;
        }
    }
    secs = total / 1000000.0;
    avgFps = total > 0.0 ? n * 1000000.0 / total : 0.0;
    if (maxFps == 0.0) maxFps = minFps = avgFps;                /* shorter than a second */
    qsort(t, n, sizeof(DWORD), cmpDword);
    low1 = lowTime(t, n, 100);
    low01 = lowTime(t, n, 1000);

    /* Benchmarks\<game>_<date>_<time>.txt */
    CreateDirectoryA(g_out, NULL);
    strcpy(name, sh->gameExe);
    p = strrchr(name, '\\');
    if (p != NULL) memmove(name, p + 1, strlen(p + 1) + 1);
    p = strrchr(name, '.');
    if (p != NULL) *p = 0;
    if (name[0] == 0) strcpy(name, "game");
    _snprintf(path, sizeof(path) - 1, "%s\\%s_%04d%02d%02d_%02d%02d%02d.txt", g_out, name, st.wYear, st.wMonth,
              st.wDay, st.wHour, st.wMinute, st.wSecond);
    path[sizeof(path) - 1] = 0;
    /* Benchmarks\<game> <date> <time, to 1/100 s> frametimes.csv: the time each frame was shown at, counted from the
    ** run's first one -- the name and the layout of Fraps's frame time log, for the tools that read those */
    _snprintf(text, sizeof(text) - 1, "%s\\%s %04d-%02d-%02d %02d-%02d-%02d-%02d frametimes.csv", g_out, name, st.wYear,
              st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, st.wMilliseconds / 10);
    text[sizeof(text) - 1] = 0;
    f = fopen(text, "wb");
    if (f != NULL) {
        double at = 0.0;
        fprintf(f, "Frame, Time (ms)\r\n");
        fprintf(f, "%5lu, %9.3f\r\n", 1UL, 0.0);
        for (i = 0; i < n; i++) {
            at += sh->frameUs[i];
            fprintf(f, "%5lu, %9.3f\r\n", i + 2, at / 1000.0);
        }
        fclose(f);
    }
    f = fopen(path, "w");
    if (f != NULL) {
        fprintf(f, FPS_NAME " benchmark\n=======================\n\n");
        fprintf(f, "Date                    %04d-%02d-%02d %02d:%02d:%02d\n", st.wYear, st.wMonth, st.wDay, st.wHour,
                st.wMinute, st.wSecond);
        fprintf(f, "Game                    %s\n", sh->gameExe);
        if (sh->gameTitle[0]) fprintf(f, "Window title            %s\n", sh->gameTitle);
        fileVersion(sh->glideDll, ver);
        fprintf(f, "API                     Glide %ld (%s%s%s)\n", sh->glide, sh->glideDll, ver[0] ? ", file version " : "", ver);
        if (sh->glideInfo[0]) fprintf(f, "Glide reports           %s\n", sh->glideInfo);
        if (sh->width > 0) fprintf(f, "Resolution              %ld x %ld, %ld bit\n", sh->width, sh->height, sh->colorBits);
        fprintf(f, "\nResults\n-------\n");
        fprintf(f, "Run time                %02lu:%02lu:%02lu (%.2f s)\n", (DWORD)secs / 3600, (DWORD)secs / 60 % 60,
                (DWORD)secs % 60, secs);
        fprintf(f, "Frames                  %lu\n", n);
        fprintf(f, "Average FPS             %.1f\n", avgFps);
        fprintf(f, "Average frametime       %.2f ms\n", total / n / 1000.0);
        fprintf(f, "1%% low                  %.1f FPS (%.2f ms)\n", 1000000.0 / low1, low1 / 1000.0);
        fprintf(f, "0.1%% low                %.1f FPS (%.2f ms)\n", 1000000.0 / low01, low01 / 1000.0);
        fprintf(f, "Max FPS                 %.1f\n", maxFps);
        fprintf(f, "Min FPS                 %.1f\n", minFps);
        fprintf(f, "Average CPU frametime   %.2f ms   (the game's work between two buffer swaps)\n",
                sh->benchCpuUs / n / 1000.0);
        fprintf(f, "Average GPU wait        %.2f ms   (time spent inside the buffer swap, waiting for the card)\n",
                sh->benchWaitUs / n / 1000.0);
        fprintf(f, "\nSystem\n------\n");
        cpuName(text, sizeof(text));
        fprintf(f, "CPU                     %s\n", text);
        memset(&ms, 0, sizeof(ms)); ms.dwLength = sizeof(ms);
        GlobalMemoryStatus(&ms);
        fprintf(f, "Memory                  %lu MB\n", (DWORD)((ms.dwTotalPhys + 1024 * 1024 - 1) / (1024 * 1024)));
        osName(text, sizeof(text));
        fprintf(f, "Windows                 %s\n", text);
        displayInfo(text, text2, sizeof(text));
        if (text[0]) fprintf(f, "Display adapter         %s\n", text);
        if (text2[0]) fprintf(f, "Display driver          %s\n", text2);
        fprintf(f, "\nNotes\n-----\n");
        fprintf(f, "1%% low / 0.1%% low: the frame rate that all but the slowest 1%% / 0.1%% of the frames reach.\n");
        fprintf(f, "Max / Min FPS: the best and the worst full second of the run.\n");
        fprintf(f, "GPU wait is not the card's render time: when the card is the limit, part of the wait happens\n"
                   "inside the game's drawing calls and is counted as CPU time.\n");
        fclose(f);
        strcpy(g_lastFile, path);
    } else {
        strcpy(g_lastFile, "(could not write the report)");
    }
    free(t);
    sh->benchState = FPS_BENCH_IDLE;            /* the DLL may record again */
}

/* =================================================================================================================
** the window
*/
static void trayAdd(void)
{
    memset(&g_nid, 0, sizeof(g_nid));
    g_nid.cbSize = sizeof(g_nid);
    g_nid.hWnd = g_wnd;
    g_nid.uID = 1;
    g_nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    g_nid.uCallbackMessage = WM_TRAY;
    g_nid.hIcon = (HICON)LoadImageA(GetModuleHandleA(NULL), MAKEINTRESOURCEA(1), IMAGE_ICON, 16, 16, 0);
    strcpy(g_nid.szTip, FPS_NAME);
    Shell_NotifyIconA(NIM_ADD, &g_nid);
}
static void showApp(void)
{
    ShowWindow(g_wnd, SW_SHOW);
    ShowWindow(g_wnd, SW_RESTORE);
    SetForegroundWindow(g_wnd);
}
static HWND ctl(const char *cls, const char *text, DWORD style, int x, int y, int w, int h, int id)
{
    HWND c = CreateWindowExA(0, cls, text, WS_CHILD | WS_VISIBLE | style, x, y, w, h, g_wnd, (HMENU)id, g_inst, NULL);
    SendMessageA(c, WM_SETFONT, (WPARAM)GetStockObject(DEFAULT_GUI_FONT), TRUE);
    return c;
}
/* =================================================================================================================
** the About window
*/
static const char s_aboutText[] =
    "GlideFPS shows the frame rate inside games that use 3dfx Glide 2 or Glide 3, and records benchmarks. "
    "It draws its numbers with Glide itself, so it works on a Voodoo in full screen.\r\n"
    "\r\n"
    "How to use it\r\n"
    "Start GlideFPS, then the game. Press the benchmark key in the game to start a run: recording begins "
    "2 seconds later, so the key press itself is not measured. Press the key again to end the run. The report is "
    "written into the folder Benchmarks beside the program, with a second file \"... frametimes.csv\" that lists "
    "the time of every frame (the format of Fraps's frame time log).\r\n"
    "\r\n"
    "How the numbers are calculated\r\n"
    "FPS: the frames of the last second.\r\n"
    "AVG: all frames divided by all the time.\r\n"
    "FRAME: the average time of one frame, in milliseconds.\r\n"
    "1% LOW, 0.1%: the frame rate that all but the slowest 1% / 0.1% of the single frames reach. They show "
    "short hitches.\r\n"
    "MAX, MIN: the best and the worst full second, each averaged over that second. A short hitch can therefore "
    "put 0.1% below MIN.\r\n"
    "\r\n"
    "In the game, all lines but FPS cover the whole session. The session starts 20 seconds after the game's first "
    "frame, to leave out logos and intro videos; until then they show a dash. While a benchmark records they "
    "cover that run only.\r\n"
    "\r\n"
    "The report adds the average CPU frametime (the game's work between two frames) and the average GPU wait "
    "(the time the game waits for the card when it hands over a frame).";

static LRESULT CALLBACK aboutProc(HWND w, UINT m, WPARAM wp, LPARAM lp)
{
    static HFONT bold, link;
    static HCURSOR hand;
    LOGFONTA lf;
    HWND c;

    switch (m) {
      case WM_CREATE:
        GetObjectA(GetStockObject(DEFAULT_GUI_FONT), sizeof(lf), &lf);
        lf.lfUnderline = TRUE;
        link = CreateFontIndirectA(&lf);
        lf.lfUnderline = FALSE; lf.lfWeight = FW_BOLD; lf.lfHeight = lf.lfHeight * 2;
        bold = CreateFontIndirectA(&lf);
        hand = LoadCursorA(NULL, MAKEINTRESOURCEA(32649));      /* IDC_HAND */
        if (hand == NULL) hand = LoadCursor(NULL, IDC_ARROW);
        c = CreateWindowExA(0, "STATIC", NULL, WS_CHILD | WS_VISIBLE | SS_ICON, 12, 12, 32, 32, w, NULL, g_inst, NULL);
        SendMessageA(c, STM_SETICON, (WPARAM)LoadIconA(g_inst, MAKEINTRESOURCEA(1)), 0);
        c = CreateWindowExA(0, "STATIC", FPS_NAME, WS_CHILD | WS_VISIBLE, 56, 10, 360, 24, w, NULL, g_inst, NULL);
        SendMessageA(c, WM_SETFONT, (WPARAM)bold, TRUE);
        c = CreateWindowExA(0, "STATIC", FPS_URL, WS_CHILD | WS_VISIBLE | SS_NOTIFY, 56, 36, 250, 16, w,
                            (HMENU)ID_LINK, g_inst, NULL);
        SendMessageA(c, WM_SETFONT, (WPARAM)link, TRUE);
        c = CreateWindowExA(WS_EX_CLIENTEDGE, "EDIT", s_aboutText, WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_MULTILINE |
                            ES_READONLY, 12, 62, 416, 300, w, NULL, g_inst, NULL);
        SendMessageA(c, WM_SETFONT, (WPARAM)GetStockObject(DEFAULT_GUI_FONT), TRUE);
        c = CreateWindowExA(0, "BUTTON", "OK", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON, 348, 372, 80, 24,
                            w, (HMENU)IDOK, g_inst, NULL);
        SendMessageA(c, WM_SETFONT, (WPARAM)GetStockObject(DEFAULT_GUI_FONT), TRUE);
        SetFocus(c);
        return 0;
      case WM_CTLCOLORSTATIC:
        if (GetDlgCtrlID((HWND)lp) == ID_LINK) {
            SetTextColor((HDC)wp, RGB(0, 0, 255));
            SetBkMode((HDC)wp, TRANSPARENT);
            return (LRESULT)GetSysColorBrush(COLOR_BTNFACE);
        }
        break;
      case WM_SETCURSOR:
        if (GetDlgCtrlID((HWND)wp) == ID_LINK) { SetCursor(hand); return TRUE; }
        break;
      case WM_COMMAND:
        if (LOWORD(wp) == ID_LINK) ShellExecuteA(w, "open", FPS_URL, NULL, NULL, SW_SHOWNORMAL);
        else if (LOWORD(wp) == IDOK || LOWORD(wp) == IDCANCEL) DestroyWindow(w);
        return 0;
      case WM_CLOSE:
        DestroyWindow(w);
        return 0;
      case WM_DESTROY:
        DeleteObject(bold); DeleteObject(link);
        g_about = NULL;
        return 0;
    }
    return DefWindowProcA(w, m, wp, lp);
}
static void showAbout(void)
{
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU;
    RECT r;

    if (g_about == NULL) {
        SetRect(&r, 0, 0, 440, 408);
        AdjustWindowRect(&r, style, FALSE);
        g_about = CreateWindowExA(0, FPS_APP_CLASS "About", "About GlideFPS", style, CW_USEDEFAULT, CW_USEDEFAULT,
                                  r.right - r.left, r.bottom - r.top, NULL, NULL, g_inst, NULL);
    }
    if (g_about == NULL) return;
    ShowWindow(g_about, SW_SHOWNORMAL);
    SetForegroundWindow(g_about);
}
static HWND combo(const char *label, int y, int id)
{
    ctl("STATIC", label, 0, 12, y + 3, 100, 18, -1);
    return ctl("COMBOBOX", "", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, 116, y, 236, 200, id);
}
static void statusUpdate(void)
{
    FpsShared *sh = g_sh;
    char s[400], *exe;
    int live = sh->gamePid != 0 && GetTickCount() - sh->lastSwapTick < 2000;

    if (live) {
        exe = strrchr(sh->gameExe, '\\');
        sprintf(s, "Game:  %s  (Glide %ld, %ld x %ld)", exe ? exe + 1 : sh->gameExe, sh->glide, sh->width, sh->height);
    } else {
        strcpy(s, "Game:  none running");
    }
    SetDlgItemTextA(g_wnd, ID_GAME, s);
    if (live) sprintf(s, "FPS:  %.0f", sh->fps); else strcpy(s, "FPS:  -");
    SetDlgItemTextA(g_wnd, ID_FPS, s);
    if (sh->benchState == FPS_BENCH_RECORDING) sprintf(s, "Benchmark:  recording, %lu frames", sh->benchFrames);
    else strcpy(s, "Benchmark:  not running");
    SetDlgItemTextA(g_wnd, ID_BENCH, s);
    exe = strrchr(g_lastFile, '\\');          /* the name only: the button below opens the folder */
    _snprintf(s, sizeof(s) - 1, "Last report:  %s", g_lastFile[0] ? (exe ? exe + 1 : g_lastFile) : "-");
    s[sizeof(s) - 1] = 0;
    SetDlgItemTextA(g_wnd, ID_LAST, s);
}
static LRESULT CALLBACK wndProc(HWND w, UINT m, WPARAM wp, LPARAM lp)
{
    int i;

    if (m == g_taskbarMsg && g_taskbarMsg != 0) { trayAdd(); return 0; }       /* Explorer started again */
    switch (m) {
      case WM_CREATE: {
        HWND c;
        g_wnd = w;
        c = ctl("BUTTON", "Show the frame rate in the game", BS_AUTOCHECKBOX | WS_TABSTOP, 12, 10, 340, 20, ID_ENABLE);
        SendMessageA(c, BM_SETCHECK, g_sh->enabled ? BST_CHECKED : BST_UNCHECKED, 0);
        c = combo("Display:", 38, ID_MODE);
        for (i = 0; i < 2; i++) SendMessageA(c, CB_ADDSTRING, 0, (LPARAM)s_modes[i]);
        SendMessageA(c, CB_SETCURSEL, g_sh->mode, 0);
        c = combo("Corner:", 66, ID_CORNER);
        for (i = 0; i < 4; i++) SendMessageA(c, CB_ADDSTRING, 0, (LPARAM)s_corners[i]);
        SendMessageA(c, CB_SETCURSEL, g_sh->corner, 0);
        c = combo("Colour:", 94, ID_COLOR);
        for (i = 0; i < 7; i++) SendMessageA(c, CB_ADDSTRING, 0, (LPARAM)s_colors[i]);
        SendMessageA(c, CB_SETCURSEL, g_sh->color, 0);
        c = combo("Benchmark key:", 122, ID_KEY);
        for (i = 0; i < NKEYS; i++) {
            SendMessageA(c, CB_ADDSTRING, 0, (LPARAM)s_keys[i].name);
            if (s_keys[i].vk == g_sh->hotkey) SendMessageA(c, CB_SETCURSEL, i, 0);
        }
        ctl("STATIC", "Press the benchmark key in the game to start a run, and again to end it.", 0, 12, 152, 340, 30, -1);
        ctl("STATIC", "", SS_NOPREFIX, 12, 190, 340, 16, ID_GAME);
        ctl("STATIC", "", SS_NOPREFIX, 12, 208, 340, 16, ID_FPS);
        ctl("STATIC", "", SS_NOPREFIX, 12, 226, 340, 16, ID_BENCH);
        ctl("STATIC", "", SS_NOPREFIX, 12, 244, 340, 30, ID_LAST);      /* two lines for a long name */
        ctl("BUTTON", "Open the reports folder", BS_PUSHBUTTON | WS_TABSTOP, 12, 282, 160, 24, ID_FOLDER);
        ctl("BUTTON", "About", BS_PUSHBUTTON | WS_TABSTOP, 272, 282, 80, 24, ID_ABOUT);
        trayAdd();
        SetTimer(w, 1, 500, NULL);
        statusUpdate();
        return 0;
      }
      case WM_COMMAND:
        switch (LOWORD(wp)) {
          case ID_ENABLE:
            g_sh->enabled = SendDlgItemMessageA(w, ID_ENABLE, BM_GETCHECK, 0, 0) == BST_CHECKED;
            settingsSave();
            break;
          case ID_MODE: case ID_CORNER: case ID_COLOR: case ID_KEY:
            if (HIWORD(wp) == CBN_SELCHANGE) {
                i = (int)SendDlgItemMessageA(w, LOWORD(wp), CB_GETCURSEL, 0, 0);
                if (i < 0) break;
                if (LOWORD(wp) == ID_MODE) g_sh->mode = i;
                else if (LOWORD(wp) == ID_CORNER) g_sh->corner = i;
                else if (LOWORD(wp) == ID_COLOR) g_sh->color = i;
                else if (i < NKEYS) g_sh->hotkey = s_keys[i].vk;
                settingsSave();
            }
            break;
          case ID_FOLDER:
            CreateDirectoryA(g_out, NULL);
            ShellExecuteA(w, "open", g_out, NULL, NULL, SW_SHOWNORMAL);
            break;
          case ID_TRAY_OPEN: showApp(); break;
          case ID_ABOUT: showAbout(); break;
          case ID_TRAY_CLOSE: DestroyWindow(w); break;
        }
        return 0;
      case WM_TRAY:
        if (lp == WM_LBUTTONDBLCLK || lp == WM_LBUTTONUP) {
            showApp();
        } else if (lp == WM_RBUTTONUP) {
            HMENU menu = CreatePopupMenu();
            POINT pt;
            AppendMenuA(menu, MF_STRING, ID_TRAY_OPEN, "Open App");
            AppendMenuA(menu, MF_STRING, ID_ABOUT, "About");
            AppendMenuA(menu, MF_STRING, ID_TRAY_CLOSE, "Close App");
            GetCursorPos(&pt);
            SetForegroundWindow(w);             /* or the menu does not go away on a click elsewhere */
            TrackPopupMenu(menu, TPM_RIGHTBUTTON, pt.x, pt.y, 0, w, NULL);
            PostMessageA(w, WM_NULL, 0, 0);
            DestroyMenu(menu);
        }
        return 0;
      case WM_TIMER:
        if (g_sh->benchState == FPS_BENCH_DONE) benchWrite();    /* in case the message was lost */
        if (IsWindowVisible(w)) statusUpdate();
        return 0;
      case FPS_WM_BENCHDONE:
        if (g_sh->benchState == FPS_BENCH_DONE) benchWrite();
        statusUpdate();
        return 0;
      case FPS_WM_SHOW: showApp(); return 0;
      case FPS_WM_QUIT: DestroyWindow(w); return 0;
      case WM_CLOSE:                            /* the X button: into the tray */
        ShowWindow(w, SW_HIDE);
        return 0;
      case WM_DESTROY:
        KillTimer(w, 1);
        if (g_about != NULL) DestroyWindow(g_about);
        Shell_NotifyIconA(NIM_DELETE, &g_nid);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcA(w, m, wp, lp);
}

int WINAPI WinMain(HINSTANCE inst, HINSTANCE prev, LPSTR cmd, int show)
{
    WNDCLASSA wc;
    MSG msg;
    HWND other;
    RECT r;
    char path[MAX_PATH], *p;
    BOOL (*install)(void);
    void (*uninstall)(void);
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;

    (void)prev;
    g_inst = inst;
    other = FindWindowA(FPS_APP_CLASS, NULL);
    if (strstr(cmd, "-quit") != NULL) {
        if (other != NULL) PostMessageA(other, FPS_WM_QUIT, 0, 0);
        return 0;
    }
    if (other != NULL) {
        PostMessageA(other, FPS_WM_SHOW, 0, 0);
        return 0;
    }
    GetModuleFileNameA(NULL, g_dir, sizeof(g_dir));
    p = strrchr(g_dir, '\\');
    if (p != NULL) *p = 0;
    sprintf(g_ini, "%s\\GlideFPS.ini", g_dir);
    sprintf(g_out, "%s\\Benchmarks", g_dir);

    g_map = CreateFileMappingA(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, sizeof(FpsShared), FPS_MAP_NAME);
    if (g_map != NULL) g_sh = (FpsShared *)MapViewOfFile(g_map, FILE_MAP_ALL_ACCESS, 0, 0, 0);
    if (g_sh == NULL) {
        MessageBoxA(NULL, "Could not create the shared memory.", "GlideFPS", MB_ICONERROR);
        return 1;
    }
    g_sh->appAlive = 0;
    g_sh->gamePid = 0;
    if (g_sh->benchState != FPS_BENCH_DONE) g_sh->benchState = FPS_BENCH_IDLE;
    settingsLoad();

    memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc = wndProc;
    wc.hInstance = inst;
    wc.hIcon = LoadIconA(inst, MAKEINTRESOURCEA(1));
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.lpszClassName = FPS_APP_CLASS;
    RegisterClassA(&wc);
    wc.lpfnWndProc = aboutProc;
    wc.lpszClassName = FPS_APP_CLASS "About";
    RegisterClassA(&wc);
    g_taskbarMsg = RegisterWindowMessageA("TaskbarCreated");
    SetRect(&r, 0, 0, 364, 318);
    AdjustWindowRect(&r, style, FALSE);
    CreateWindowExA(0, FPS_APP_CLASS, FPS_NAME, style, CW_USEDEFAULT, CW_USEDEFAULT, r.right - r.left,
                    r.bottom - r.top, NULL, NULL, inst, NULL);
    if (g_wnd == NULL) return 1;
    g_sh->appWnd = g_wnd;

    sprintf(path, "%s\\GlideFPS.dll", g_dir);
    g_dll = LoadLibraryA(path);
    install = g_dll ? (BOOL (*)(void))GetProcAddress(g_dll, "FpsInstall") : NULL;
    uninstall = g_dll ? (void (*)(void))GetProcAddress(g_dll, "FpsUninstall") : NULL;
    if (install == NULL || !install()) {
        MessageBoxA(NULL, "GlideFPS.dll is missing or could not be installed. It must be beside GlideFPS.exe.",
                    "GlideFPS", MB_ICONERROR);
        DestroyWindow(g_wnd);
        return 1;
    }
    g_sh->appAlive = 1;
    if (strstr(cmd, "-tray") == NULL) ShowWindow(g_wnd, show);

    while (GetMessageA(&msg, NULL, 0, 0) > 0) {
        if (g_about != NULL && IsDialogMessageA(g_about, &msg)) continue;
        if (IsDialogMessageA(g_wnd, &msg)) continue;
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
    }
    g_sh->appAlive = 0;
    if (uninstall != NULL) uninstall();
    if (g_sh->benchState == FPS_BENCH_DONE) benchWrite();        /* a run that ended while we were closing */
    FreeLibrary(g_dll);
    UnmapViewOfFile(g_sh);
    CloseHandle(g_map);
    return 0;
}
