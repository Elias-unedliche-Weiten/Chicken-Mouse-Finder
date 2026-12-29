/* Mouse Finder Chicken - Windows layer (built-in Windows APIs only, no networking) */
#define WIN32_LEAN_AND_MEAN
#define UNICODE
#define _UNICODE
#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include <shellapi.h>
#include "chicken.h"

#define CLASS_NAME L"MouseFinderChickenWindow"
#define WM_LEAVE (WM_APP + 1)
#define WM_TRAY (WM_APP + 2)

enum { MENU_QUIT = 1, MENU_SMALL, MENU_NORMAL, MENU_LARGE };

static Chicken H;
static Input E;
static Image B;
static HWND win;
static NOTIFYICONDATAW nid;
static UINT taskbarCreatedMsg;
static float sizeChoice = 1.f;
static int cursorBase = 32;
static LARGE_INTEGER qf, qt;
static double lastTopT, lastBaseT;
static CRITICAL_SECTION lock;
static Ground groundNow, groundNew;
static volatile LONG stopping;

static struct {
    float x, y, vx, h, s;
    int active;
} request;

static HDC memDC;
static HBITMAP dib;
static uint8_t *dibPx;
static int dibW, dibH;
typedef HRESULT(WINAPI *GetDpiForMonitorFn)(HMONITOR, int, UINT *, UINT *);
static GetDpiForMonitorFn getDpiForMonitor;

static float dpi_scale(HMONITOR m) {
    UINT x = 96, y = 96;
    if (getDpiForMonitor && SUCCEEDED(getDpiForMonitor(m, 0, &x, &y)) && x) {
        return x / 96.f;
    }
    HDC d = GetDC(NULL);
    int v = GetDeviceCaps(d, LOGPIXELSX);
    ReleaseDC(NULL, d);
    return v ? v / 96.f : 1.f;
}

static void read_cursor_size(void) {
    DWORD v = 0, n = sizeof v;
    if (RegGetValueW(HKEY_CURRENT_USER, L"Control Panel\\Cursors", L"CursorBaseSize", RRF_RT_REG_DWORD, NULL,
                     &v, &n) == ERROR_SUCCESS &&
        v >= 32 && v <= 256) {
        cursorBase = (int)v;
    } else {
        cursorBase = 32;
    }
}

static void read_input(int first) {
    POINT p;
    if (GetCursorPos(&p)) {
        E.mx = (float)p.x;
        E.my = (float)p.y;
    }
    POINT hp = {first ? p.x : (LONG)H.x, first ? p.y : (LONG)H.groundY}, mp = {(LONG)E.mx, (LONG)E.my};
    HMONITOR hm = MonitorFromPoint(hp, MONITOR_DEFAULTTONEAREST),
             mm = H.leaving ? hm : MonitorFromPoint(mp, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi = {.cbSize = sizeof mi};
    if (GetMonitorInfoW(mm, &mi)) {
        E.left = (float)mi.rcMonitor.left;
        E.top = (float)mi.rcMonitor.top;
        E.right = (float)mi.rcMonitor.right;
        E.bottom = (float)mi.rcMonitor.bottom;
    }
    E.scale = dpi_scale(hm);
    E.density = 1;
    E.baseSize = 2.f * cursorBase * E.scale * sizeChoice;
    E.ground = &groundNow;
}

/* looks at the area around the chicken: separate thread, so that the animation stays smooth */
static DWORD WINAPI watcher_thread(void *u) {
    (void)u;
    HDC mdc = CreateCompatibleDC(NULL);
    HBITMAP bm = NULL;
    uint8_t *px = NULL, *mk = NULL;
    int bw = 0, bh = 0;
    while (!stopping) {
        EnterCriticalSection(&lock);
        float x = request.x, y = request.y, vx = request.vx, h = request.h, s = request.s;
        int active = request.active;
        LeaveCriticalSection(&lock);
        if (h > 0) {
            int gx, gy, w, hh;
            ground_region(x, y, vx, h, s, &gx, &gy, &w, &hh);
            if (w != bw || hh != bh) {
                if (bm) {
                    SelectObject(mdc, GetStockObject(BLACK_PEN));
                    DeleteDC(mdc);
                    DeleteObject(bm);
                    mdc = CreateCompatibleDC(NULL);
                }
                BITMAPINFO bi = {.bmiHeader = {sizeof(BITMAPINFOHEADER), w, -hh, 1, 32, BI_RGB}};
                bm = CreateDIBSection(mdc, &bi, DIB_RGB_COLORS, (void **)&px, NULL, 0);
                free(mk);
                mk = malloc((size_t)w * hh);
                if (!bm || !mk) {
                    bw = bh = 0;
                    Sleep(500);
                    continue;
                }
                SelectObject(mdc, bm);
                bw = w;
                bh = hh;
            }
            memset(px, 0, (size_t)w * hh * 4);
            HDC sd = GetDC(NULL);
            BOOL ok = sd && BitBlt(mdc, 0, 0, w, hh, sd, gx, gy, SRCCOPY);
            GdiFlush();
            if (sd) {
                ReleaseDC(NULL, sd);
            }
            if (ok) {
                EnterCriticalSection(&lock);
                mask_build(mk, gx, gy, w, hh);
                LeaveCriticalSection(&lock);
                ground_detect(&groundNew, px, w, hh, (float)gx, (float)gy, s, mk);
                EnterCriticalSection(&lock);
                groundNow = groundNew;
                LeaveCriticalSection(&lock);
                memset(px, 0, (size_t)w * hh * 4);
            }
        }
        Sleep(active ? 70 : 450);
    }
    return 0;
}

static void present(void) {
    int ox, oy;
    chicken_draw(&H, &E, &B, &ox, &oy);
    mask_remember(&B, ox, oy, 1);
    if (B.w > dibW || B.h > dibH) {
        HBITMAP prev = dib;
        dibW = B.w + 32;
        dibH = B.h + 32;
        BITMAPINFO bi = {.bmiHeader = {sizeof(BITMAPINFOHEADER), dibW, -dibH, 1, 32, BI_RGB}};
        dib = CreateDIBSection(memDC, &bi, DIB_RGB_COLORS, (void **)&dibPx, NULL, 0);
        if (!dib) {
            dib = prev;
            dibW = dibH = 0;
            return;
        }
        SelectObject(memDC, dib);
        if (prev) {
            DeleteObject(prev);
        }
    }
    for (int y = 0; y < B.h; y++) {
        memcpy(dibPx + (size_t)y * dibW * 4, B.px + (size_t)y * B.w * 4, (size_t)B.w * 4);
    }
    GdiFlush();
    POINT z = {ox, oy}, q = {0, 0};
    SIZE g = {B.w, B.h};
    BLENDFUNCTION bf = {AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    UpdateLayeredWindow(win, NULL, &z, &g, memDC, &q, 0, &bf, ULW_ALPHA);
}

static double now(void) {
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return (double)(t.QuadPart - qt.QuadPart) / qf.QuadPart;
}

static void tick(void) {
    static double prev;
    static int nr;
    double t = now();
    if (t - prev < .012) {
        return;
    }
    if (chicken_is_calm(&H) && (++nr & 1) && t - prev < .03) {
        return;
    }
    float dt = (float)(t - prev);
    prev = t;
    if (H.state == ST_GONE) {
        return;
    }
    if (t - lastBaseT > 2) {
        lastBaseT = t;
        read_cursor_size();
    }
    if (t - lastTopT > 1) {
        lastTopT = t;
        SetWindowPos(win, HWND_TOPMOST, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
    }
    read_input(0);
    E.dt = dt;
    EnterCriticalSection(&lock);
    chicken_step(&H, &E);
    request.x = H.x;
    request.y = H.groundY;
    request.vx = H.vx;
    request.h = E.baseSize * H.size;
    request.s = E.scale;
    request.active = H.state != ST_PECKING;
    present();
    LeaveCriticalSection(&lock);
    if (H.state == ST_GONE) {
        DestroyWindow(win);
    }
}

static LRESULT CALLBACK proc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    if (taskbarCreatedMsg && m == taskbarCreatedMsg) {
        Shell_NotifyIconW(NIM_ADD, &nid);
        return 0;
    }
    switch (m) {
    case WM_LEAVE:
        if (H.t > 2) {
            chicken_leave(&H);
        }
        return 0; /* program was started a second time */
    case WM_TIMER:
        tick();
        return 0;
    case WM_TRAY:
        if (LOWORD(lp) == WM_LBUTTONUP || LOWORD(lp) == WM_RBUTTONUP || LOWORD(lp) == WM_CONTEXTMENU) {
            HMENU k = CreatePopupMenu();
            POINT p;
            GetCursorPos(&p);
            AppendMenuW(k, MF_STRING | (sizeChoice < .9f ? MF_CHECKED : 0), MENU_SMALL, L"Small");
            AppendMenuW(k, MF_STRING | (sizeChoice > .9f && sizeChoice < 1.1f ? MF_CHECKED : 0), MENU_NORMAL,
                        L"Normal");
            AppendMenuW(k, MF_STRING | (sizeChoice > 1.1f ? MF_CHECKED : 0), MENU_LARGE, L"Large");
            AppendMenuW(k, MF_SEPARATOR, 0, NULL);
            AppendMenuW(k, MF_STRING, MENU_QUIT, L"Say goodbye to the chicken (quit)");
            SetForegroundWindow(w);
            SetTimer(w, 1, 15, NULL);
            int c = TrackPopupMenu(k, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON, p.x, p.y, 0, w, NULL);
            KillTimer(w, 1);
            DestroyMenu(k);
            if (c == MENU_QUIT) {
                chicken_leave(&H);
            } else if (c == MENU_SMALL) {
                sizeChoice = .75f;
            } else if (c == MENU_NORMAL) {
                sizeChoice = 1;
            } else if (c == MENU_LARGE) {
                sizeChoice = 1.5f;
            }
        }
        return 0;
    case WM_CLOSE:
        chicken_leave(&H);
        return 0;
    case WM_DESTROY:
        Shell_NotifyIconW(NIM_DELETE, &nid);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(w, m, wp, lp);
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE v, PWSTR cmdLine, int showCmd) {
    (void)v;
    (void)cmdLine;
    (void)showCmd;
    CreateMutexW(NULL, FALSE, L"Local\\MouseFinderChicken");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        HWND a = FindWindowW(CLASS_NAME, NULL);
        if (a) {
            PostMessageW(a, WM_LEAVE, 0, 0);
        }
        return 0;
    }
    typedef BOOL(WINAPI * SetDpiAwarenessFn)(HANDLE);
    SetDpiAwarenessFn setDpiAwareness = (SetDpiAwarenessFn)(void *)GetProcAddress(
        GetModuleHandleW(L"user32.dll"), "SetProcessDpiAwarenessContext");
    if (!setDpiAwareness || !setDpiAwareness((HANDLE)(LONG_PTR)-4)) {
        SetProcessDPIAware();
    }
    HMODULE sc = LoadLibraryExW(L"shcore.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (sc) {
        getDpiForMonitor = (GetDpiForMonitorFn)(void *)GetProcAddress(sc, "GetDpiForMonitor");
    }
    QueryPerformanceFrequency(&qf);
    QueryPerformanceCounter(&qt);
    InitializeCriticalSection(&lock);
    WNDCLASSW wc = {.lpfnWndProc = proc, .hInstance = inst, .lpszClassName = CLASS_NAME};
    RegisterClassW(&wc);
    win = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_TOOLWINDOW |
                              WS_EX_NOACTIVATE,
                          CLASS_NAME, L"Chicken", WS_POPUP, 0, 0, 64, 64, NULL, NULL, inst, NULL);
    if (!win) {
        return 1;
    }
    memDC = CreateCompatibleDC(NULL);
    read_cursor_size();
    read_input(1);
    chicken_init(&H, &E, (uint32_t)qt.QuadPart);
    present();
    ShowWindow(win, SW_SHOWNOACTIVATE);
    taskbarCreatedMsg = RegisterWindowMessageW(L"TaskbarCreated");
    nid.cbSize = sizeof nid;
    nid.hWnd = win;
    nid.uID = 1;
    nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    nid.uCallbackMessage = WM_TRAY;
    nid.hIcon = (HICON)LoadImageW(inst, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON),
                                  GetSystemMetrics(SM_CYSMICON), 0);
    lstrcpyW(nid.szTip, L"Mouse Finder Chicken");
    Shell_NotifyIconW(NIM_ADD, &nid);
    HANDLE f = CreateThread(NULL, 0, watcher_thread, NULL, 0, NULL);
    HANDLE timer = CreateWaitableTimerExW(NULL, NULL, 0x2 /* high resolution */, TIMER_ALL_ACCESS);
    if (!timer) {
        timer = CreateWaitableTimerW(NULL, FALSE, NULL);
    }
    MSG m;
    double next = now();
    for (;;) {
        while (PeekMessageW(&m, NULL, 0, 0, PM_REMOVE)) {
            if (m.message == WM_QUIT) {
                goto done;
            }
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
        tick();
        next += 1 / 60.;
        double r = next - now();
        if (r < .001) {
            next = now() + .001;
            r = .001;
        }
        LARGE_INTEGER d;
        d.QuadPart = -(LONGLONG)(r * 1e7);
        SetWaitableTimer(timer, &d, 0, NULL, NULL, FALSE);
        MsgWaitForMultipleObjectsEx(1, &timer, 100, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
    }
done:
    InterlockedExchange(&stopping, 1);
    if (f) {
        WaitForSingleObject(f, 1500);
    }
    return 0;
}
