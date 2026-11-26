/*
** fps_shared.h -- what GlideFPS.exe (the tray application) and GlideFPS.dll (the hook inside the game) share: one
** named block of memory.  The application creates it and writes the settings; the hook writes the live status and
** the frame times of a benchmark.  The hook never writes a file: the application does that when a run is finished.
*/
#ifndef FPS_SHARED_H
#define FPS_SHARED_H
#include <windows.h>
#include "fps_version.h"

#define FPS_MAP_NAME        "GlideFPS.Shared.2"
#define FPS_APP_CLASS       "GlideFPSWindow"
#define FPS_MAX_FRAMES      (1024 * 1024)       /* frames of one benchmark (2.7 hours at 100 fps) */
#define FPS_WM_BENCHDONE    (WM_APP + 1)        /* hook -> application: a benchmark is ready to be written */
#define FPS_WM_QUIT         (WM_APP + 2)        /* "GlideFPS.exe -quit" -> the running application */
#define FPS_WM_SHOW         (WM_APP + 3)        /* a second start -> show the running application */

enum { FPS_MODE_SIMPLE, FPS_MODE_DETAILED };
enum { FPS_CORNER_TL, FPS_CORNER_TR, FPS_CORNER_BL, FPS_CORNER_BR };
enum { FPS_BENCH_IDLE, FPS_BENCH_RECORDING, FPS_BENCH_DONE };

typedef struct {
    /* ---- written by the application ---- */
    LONG        appAlive;               /* 0: the hook passes everything through */
    HWND        appWnd;
    HHOOK       hookMsg, hookCbt;
    LONG        enabled;                /* show the display in the game */
    LONG        mode;                   /* FPS_MODE_* */
    LONG        corner;                 /* FPS_CORNER_* */
    LONG        color;                  /* index into the colour list */
    LONG        hotkey;                 /* virtual key that starts / stops a benchmark */
    /* ---- written by the hook: the game that swapped last ---- */
    DWORD       gamePid;
    DWORD       lastSwapTick;           /* GetTickCount of its last swap */
    LONG        glide;                  /* 2 or 3 */
    LONG        width, height;
    LONG        colorBits;              /* 16 or 32 */
    float       fps;
    char        gameExe[MAX_PATH];
    char        gameTitle[128];
    char        glideDll[MAX_PATH];
    char        glideInfo[256];
    /* ---- written by the hook: the benchmark ---- */
    LONG        benchState;             /* FPS_BENCH_*; the application sets it back to idle */
    DWORD       benchFrames;
    SYSTEMTIME  benchStart;
    double      benchCpuUs;             /* sum of the time between a swap's return and the next swap's call */
    double      benchWaitUs;            /* sum of the time inside the swap call */
    DWORD       frameUs[FPS_MAX_FRAMES];/* each frame's time in microseconds */
} FpsShared;

#endif
