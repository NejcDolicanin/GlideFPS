/*
** testgame.c -- a stand-in game for testing GlideFPS: opens a window, loads glide2x.dll or glide3x.dll (argument 2
** or 3; the fake ones of fakeglide.c under wine) and swaps 2000 frames of about 8 ms (18 s), every 50th one 30 ms.
** It presses the benchmark key (Scroll Lock) itself at frame 1300 and again at frame 1900 (as input and as a message:
** wine does not show the first to the hook).
*/
#include <windows.h>
#include <stdlib.h>
#include <string.h>
typedef DWORD (__stdcall *OPEN)(DWORD, DWORD, DWORD, DWORD, DWORD, DWORD, DWORD);
typedef void  (__stdcall *SWAP)(DWORD);
static LRESULT CALLBACK wp(HWND w, UINT m, WPARAM a, LPARAM b)
{ if (m == WM_DESTROY) { PostQuitMessage(0); return 0; } return DefWindowProcA(w, m, a, b); }
static void key(int vk) { keybd_event((BYTE)vk, 0, 0, 0); Sleep(30); keybd_event((BYTE)vk, 0, KEYEVENTF_KEYUP, 0); }
int WINAPI WinMain(HINSTANCE inst, HINSTANCE prev, LPSTR cmd, int show)
{
    WNDCLASSA wc; HWND w; MSG msg; RECT r; HMODULE g; OPEN open; SWAP swap; int i, ver = atoi(cmd) == 2 ? 2 : 3;
    LARGE_INTEGER f, t0, t;
    (void)prev; (void)show;
    memset(&wc, 0, sizeof(wc)); wc.lpfnWndProc = wp; wc.hInstance = inst; wc.lpszClassName = "FakeGame";
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    RegisterClassA(&wc);
    SetRect(&r, 0, 0, 640, 480); AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);
    w = CreateWindowA("FakeGame", ver == 2 ? "Fake Glide 2 game" : "Fake Glide 3 game", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                      40, 40, r.right - r.left, r.bottom - r.top, NULL, NULL, inst, NULL);
    SetForegroundWindow(w);
    g = LoadLibraryA(ver == 2 ? "glide2x.dll" : "glide3x.dll");
    if (!g) return 2;
    open = (OPEN)GetProcAddress(g, "_grSstWinOpen@28"); swap = (SWAP)GetProcAddress(g, "_grBufferSwap@4");
    if (!open || !swap) return 3;
    open((DWORD)w, 7, 0, 0, 1, 2, 1);
    QueryPerformanceFrequency(&f);
    for (i = 0; i < 2000; i++) {
        while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessageA(&msg); }
        if (i == 1300 || i == 1900) { key(VK_SCROLL); PostMessageA(w, WM_KEYDOWN, VK_SCROLL, 0); PostMessageA(w, WM_KEYUP, VK_SCROLL, 0xc0000000); }
        QueryPerformanceCounter(&t0);                           /* the game's work: 6 ms, a hitch now and then */
        do QueryPerformanceCounter(&t);
        while ((t.QuadPart - t0.QuadPart) * 1000 / f.QuadPart < (i % 50 == 49 ? 28 : 6));
        Sleep(2);
        swap(1);
    }
    FreeLibrary(g);
    DestroyWindow(w);
    return 0;
}
