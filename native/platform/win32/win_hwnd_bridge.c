// Haemo Remote — Minimal Win32 WNDPROC Message-Pump Bridge
// Strictly unavoidable C glue: Win32 WNDPROC callbacks dispatched asynchronously by DispatchMessageW
// on dedicated GUI threads with GWLP_USERDATA + CRITICAL_SECTION (Host Banner, Viewer, Synthetic Target).
// Consent dialogs, monitor enumeration, capture, SendInput, and telemetry live in pure Blood.

#define _WIN32_WINNT 0x0A00
#define WIN32_LEAN_AND_MEAN
#define UNICODE
#define _UNICODE
#define _CRT_SECURE_NO_WARNINGS

#include <windows.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

#define ID_BTN_STOP_REVOKE 4001
#define HOTKEY_REVOKE_ID   4002
#define ID_BTN_PICK_WINDOW 4003
#define ID_BTN_UNSHARE_WIN 4004

typedef struct WinPickEntry {
    HWND    hwnd;
    wchar_t title[128];
} WinPickEntry;

typedef struct WinPickList {
    WinPickEntry items[64];
    int32_t      count;
} WinPickList;

static BOOL CALLBACK enum_shareable_win_cb(HWND hwnd, LPARAM lp) {
    WinPickList *wl = (WinPickList *)lp;
    if (wl->count >= 64) return FALSE;
    if (!IsWindowVisible(hwnd) || IsIconic(hwnd)) return TRUE;
    LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    if (ex & WS_EX_TOOLWINDOW) return TRUE;
    wchar_t cls[64] = {0};
    GetClassNameW(hwnd, cls, 63);
    if (wcscmp(cls, L"HaemoHostBannerClass") == 0 || wcscmp(cls, L"HaemoViewerWindowClass") == 0 ||
        wcscmp(cls, L"HaemoLauncherClass") == 0 || wcscmp(cls, L"HaemoWinPickerClass") == 0 ||
        wcscmp(cls, L"Progman") == 0 || wcscmp(cls, L"WorkerW") == 0) return TRUE;
    DWORD aff = 0;
    if (GetWindowDisplayAffinity(hwnd, &aff) && (aff == 0x11 || aff == 0x01)) return TRUE; // Skip WDA_EXCLUDEFROMCAPTURE!
    wchar_t title[128] = {0};
    int n = GetWindowTextW(hwnd, title, 127);
    if (n <= 0) return TRUE;
    wl->items[wl->count].hwnd = hwnd;
    wcsncpy(wl->items[wl->count].title, title, 127);
    wl->items[wl->count].title[127] = 0;
    wl->count++;
    return TRUE;
}

// Enumerate shareable standard-user top-level windows as UTF-8 lines "<hwnd_u64>|<title>\n"
int32_t haemo_enum_windows_raw(uint8_t *out, size_t cap) {
    if (!out || cap == 0) return 0;
    WinPickList wl; memset(&wl, 0, sizeof(wl));
    EnumWindows(enum_shareable_win_cb, (LPARAM)&wl);
    size_t pos = 0;
    for (int32_t i = 0; i < wl.count; i++) {
        char utf8_t[256];
        int u = WideCharToMultiByte(CP_UTF8, 0, wl.items[i].title, -1, utf8_t, sizeof(utf8_t) - 1, NULL, NULL);
        if (u <= 1) continue;
        char line[320];
        int ln = snprintf(line, sizeof(line), "%llu|%s\n", (unsigned long long)(uintptr_t)wl.items[i].hwnd, utf8_t);
        if (ln <= 0 || pos + (size_t)ln >= cap) break;
        memcpy(out + pos, line, (size_t)ln);
        pos += (size_t)ln;
    }
    return (int32_t)pos;
}

#define ID_WP_LIST   4101
#define ID_WP_SHARE  4102
#define ID_WP_CANCEL 4103

typedef struct WinPickerDlg {
    WinPickList wl;
    HWND        h_list;
    HWND        chosen;
} WinPickerDlg;

static LRESULT CALLBACK win_picker_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    WinPickerDlg *d = (WinPickerDlg *)(uintptr_t)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    switch (msg) {
        case WM_CREATE: {
            d = (WinPickerDlg *)((CREATESTRUCTW *)lp)->lpCreateParams;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)(uintptr_t)d);
            CreateWindowExW(0, L"STATIC", L"Select ONE standard-user window to share with remote peer (logical 'shared'):",
                            WS_CHILD | WS_VISIBLE, 12, 10, 440, 22, hwnd, NULL, NULL, NULL);
            d->h_list = CreateWindowExW(WS_EX_CLIENTEDGE, L"LISTBOX", NULL,
                                        WS_CHILD | WS_VISIBLE | WS_VSCROLL | LBS_NOTIFY | WS_TABSTOP,
                                        12, 36, 440, 200, hwnd, (HMENU)(uintptr_t)ID_WP_LIST, NULL, NULL);
            for (int32_t i = 0; i < d->wl.count; i++) {
                SendMessageW(d->h_list, LB_ADDSTRING, 0, (LPARAM)d->wl.items[i].title);
            }
            if (d->wl.count > 0) SendMessageW(d->h_list, LB_SETCURSEL, 0, 0);
            CreateWindowExW(0, L"BUTTON", L"Share Selected Window",
                            WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON | WS_TABSTOP,
                            12, 246, 210, 32, hwnd, (HMENU)(uintptr_t)ID_WP_SHARE, NULL, NULL);
            CreateWindowExW(0, L"BUTTON", L"Cancel",
                            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | WS_TABSTOP,
                            242, 246, 210, 32, hwnd, (HMENU)(uintptr_t)ID_WP_CANCEL, NULL, NULL);
            return 0;
        }
        case WM_COMMAND:
            if (d && (LOWORD(wp) == ID_WP_SHARE || (LOWORD(wp) == ID_WP_LIST && HIWORD(wp) == LBN_DBLCLK))) {
                LRESULT sel = SendMessageW(d->h_list, LB_GETCURSEL, 0, 0);
                if (sel >= 0 && sel < d->wl.count) d->chosen = d->wl.items[sel].hwnd;
                DestroyWindow(hwnd);
            } else if (LOWORD(wp) == ID_WP_CANCEL) {
                DestroyWindow(hwnd);
            }
            return 0;
        case WM_CLOSE: DestroyWindow(hwnd); return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static HWND run_modal_window_picker(HWND owner) {
    WinPickerDlg dlg; memset(&dlg, 0, sizeof(dlg));
    EnumWindows(enum_shareable_win_cb, (LPARAM)&dlg.wl);
    WNDCLASSEXW wc = { sizeof(wc) };
    wc.lpfnWndProc = win_picker_proc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    wc.lpszClassName = L"HaemoWinPickerClass";
    RegisterClassExW(&wc);
    HWND pw = CreateWindowExW(WS_EX_TOPMOST, wc.lpszClassName, L"Haemo Remote — Share Window",
                              WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_VISIBLE,
                              CW_USEDEFAULT, CW_USEDEFAULT, 480, 328, owner, NULL, wc.hInstance, &dlg);
    if (!pw) return NULL;
    MSG msg;
    while (IsWindow(pw) && GetMessageW(&msg, NULL, 0, 0) > 0) {
        if (!IsDialogMessageW(pw, &msg)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    }
    return dlg.chosen;
}

typedef struct HaemoHostBanner {
    HWND          hwnd;
    HANDLE        thread;
    HANDLE        ready_evt;
    volatile LONG revoked;
    CRITICAL_SECTION cs;
    int32_t       win_change; // 0 = none, 1 = grant shared_hwnd, -1 = revoke shared window
    uint64_t      shared_hwnd;
    wchar_t       label[256];
} HaemoHostBanner;

static LRESULT CALLBACK banner_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    HaemoHostBanner *b = (HaemoHostBanner *)(uintptr_t)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    switch (msg) {
        case WM_CREATE: {
            b = (HaemoHostBanner *)((CREATESTRUCTW *)lp)->lpCreateParams;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)(uintptr_t)b);
            CreateWindowExW(0, L"STATIC", b->label, WS_CHILD | WS_VISIBLE | SS_LEFT,
                            10, 10, 300, 26, hwnd, NULL, NULL, NULL);
            CreateWindowExW(0, L"BUTTON", L"Share Win...",
                            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | WS_TABSTOP,
                            316, 6, 102, 30, hwnd, (HMENU)(uintptr_t)ID_BTN_PICK_WINDOW, NULL, NULL);
            CreateWindowExW(0, L"BUTTON", L"Unshare",
                            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | WS_TABSTOP,
                            422, 6, 78, 30, hwnd, (HMENU)(uintptr_t)ID_BTN_UNSHARE_WIN, NULL, NULL);
            CreateWindowExW(0, L"BUTTON", L"STOP / REVOKE (Ctrl+Alt+Shift+End)",
                            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | WS_TABSTOP,
                            506, 6, 256, 30, hwnd, (HMENU)(uintptr_t)ID_BTN_STOP_REVOKE, NULL, NULL);
            RegisterHotKey(hwnd, HOTKEY_REVOKE_ID, MOD_CONTROL | MOD_ALT | MOD_SHIFT, VK_END);
            return 0;
        }
        case WM_COMMAND:
            if (LOWORD(wp) == ID_BTN_STOP_REVOKE && b) { InterlockedExchange(&b->revoked, 1); DestroyWindow(hwnd); }
            else if (LOWORD(wp) == ID_BTN_PICK_WINDOW && b) {
                HWND chosen = run_modal_window_picker(hwnd);
                if (chosen) {
                    EnterCriticalSection(&b->cs);
                    b->shared_hwnd = (uint64_t)(uintptr_t)chosen;
                    b->win_change = 1;
                    LeaveCriticalSection(&b->cs);
                }
            } else if (LOWORD(wp) == ID_BTN_UNSHARE_WIN && b) {
                EnterCriticalSection(&b->cs);
                b->shared_hwnd = 0;
                b->win_change = -1;
                LeaveCriticalSection(&b->cs);
            }
            return 0;
        case WM_HOTKEY:
            if (wp == HOTKEY_REVOKE_ID && b) { InterlockedExchange(&b->revoked, 1); DestroyWindow(hwnd); }
            return 0;
        case WM_CLOSE:
            if (b) InterlockedExchange(&b->revoked, 1);
            DestroyWindow(hwnd);
            return 0;
        case WM_DESTROY:
            UnregisterHotKey(hwnd, HOTKEY_REVOKE_ID);
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static DWORD WINAPI banner_thread(LPVOID p) {
    HaemoHostBanner *b = (HaemoHostBanner *)p;
    WNDCLASSEXW wc = { sizeof(wc) };
    wc.lpfnWndProc = banner_proc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.hbrBackground = CreateSolidBrush(RGB(185, 28, 28));
    wc.lpszClassName = L"HaemoHostBannerClass";
    RegisterClassExW(&wc);
    int sx = GetSystemMetrics(SM_CXSCREEN), w = 776, h = 44;
    b->hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                              wc.lpszClassName, L"Haemo Remote — Active Session",
                              WS_POPUP | WS_BORDER | WS_VISIBLE,
                              (sx - w) / 2, 8, w, h, NULL, NULL, wc.hInstance, b);
    SetEvent(b->ready_evt);
    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    return 0;
}

uint64_t haemo_ui_banner_start(const uint8_t *status_text, size_t len) {
    HaemoHostBanner *b = (HaemoHostBanner *)calloc(1, sizeof(HaemoHostBanner));
    if (!b) return 0;
    InitializeCriticalSection(&b->cs);
    b->ready_evt = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (status_text && len > 0) {
        int n = MultiByteToWideChar(CP_UTF8, 0, (const char *)status_text, (int)len, b->label, 255);
        b->label[n > 0 ? n : 0] = 0;
    } else wcscpy(b->label, L"Haemo Remote: Active Session");
    b->thread = CreateThread(NULL, 0, banner_thread, b, 0, NULL);
    if (b->thread) WaitForSingleObject(b->ready_evt, 2000);
    return (uint64_t)(uintptr_t)b;
}

int32_t haemo_ui_banner_is_revoked(uint64_t h) {
    HaemoHostBanner *b = (HaemoHostBanner *)(uintptr_t)h;
    if (!b || !b->hwnd || !IsWindow(b->hwnd)) return 1;
    return InterlockedCompareExchange(&b->revoked, 0, 0) ? 1 : 0;
}

int32_t haemo_ui_banner_poll_window(uint64_t h, uint64_t *out_hwnd1, size_t len) {
    HaemoHostBanner *b = (HaemoHostBanner *)(uintptr_t)h;
    if (!b || !out_hwnd1 || len < 1) return 0;
    int32_t chg = 0;
    EnterCriticalSection(&b->cs);
    chg = b->win_change;
    out_hwnd1[0] = b->shared_hwnd;
    b->win_change = 0;
    LeaveCriticalSection(&b->cs);
    return chg;
}

void haemo_ui_banner_stop(uint64_t h) {
    HaemoHostBanner *b = (HaemoHostBanner *)(uintptr_t)h;
    if (!b) return;
    if (b->hwnd && IsWindow(b->hwnd)) PostMessageW(b->hwnd, WM_CLOSE, 0, 0);
    if (b->thread) { WaitForSingleObject(b->thread, 2000); CloseHandle(b->thread); }
    if (b->ready_evt) CloseHandle(b->ready_evt);
    DeleteCriticalSection(&b->cs);
    free(b);
}

typedef struct HaemoViewerEvent {
    int32_t kind; // 1=move, 2=left_click, 3=right_click, 4=key_down, 5=key_up
    int32_t a;    // remote x or scan code
    int32_t b;    // remote y or 0
} HaemoViewerEvent;

#define VIEWER_EVT_CAP 64

typedef struct HaemoViewer {
    HWND hwnd; HANDLE thread; HANDLE ready_evt;
    CRITICAL_SECTION cs;
    uint8_t *fb; int32_t fb_w, fb_h, fit_mode, gpu_mode;
    volatile LONG closed;
    wchar_t title[256];
    HaemoViewerEvent evts[VIEWER_EVT_CAP];
    int32_t evt_head, evt_tail;
} HaemoViewer;

static void viewer_push_evt(HaemoViewer *v, int32_t kind, int32_t a, int32_t b) {
    if (!v) return;
    EnterCriticalSection(&v->cs);
    int32_t next = (v->evt_tail + 1) % VIEWER_EVT_CAP;
    if (next != v->evt_head) {
        v->evts[v->evt_tail].kind = kind;
        v->evts[v->evt_tail].a = a;
        v->evts[v->evt_tail].b = b;
        v->evt_tail = next;
    }
    LeaveCriticalSection(&v->cs);
}

static void viewer_map_xy(HaemoViewer *v, HWND hwnd, LPARAM lp, int32_t *ox, int32_t *oy) {
    int32_t mx = (int32_t)(short)LOWORD(lp);
    int32_t my = (int32_t)(short)HIWORD(lp);
    RECT cr; GetClientRect(hwnd, &cr);
    int32_t cw = cr.right - cr.left, ch = cr.bottom - cr.top;
    if (v->fit_mode && cw > 0 && ch > 0 && v->fb_w > 0 && v->fb_h > 0) {
        *ox = (int32_t)(((int64_t)mx * v->fb_w) / cw);
        *oy = (int32_t)(((int64_t)my * v->fb_h) / ch);
    } else {
        *ox = mx; *oy = my;
    }
    if (*ox < 0) *ox = 0;
    if (*oy < 0) *oy = 0;
}

static LRESULT CALLBACK viewer_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    HaemoViewer *v = (HaemoViewer *)(uintptr_t)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    switch (msg) {
        case WM_CREATE:
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)(uintptr_t)((CREATESTRUCTW *)lp)->lpCreateParams);
            return 0;
        case WM_KEYDOWN:
            if (wp == VK_F11 && v) { v->fit_mode = !v->fit_mode; InvalidateRect(hwnd, NULL, FALSE); }
            else if (wp == VK_F9 && v) { viewer_push_evt(v, 6, 0, 0); }
            else if (v) {
                int32_t sc = (int32_t)((lp >> 16) & 0xFF);
                if (lp & (1 << 24)) sc |= 0xE000;
                viewer_push_evt(v, 4, sc, 0);
            }
            return 0;
        case WM_KEYUP:
            if (v && wp != VK_F11 && wp != VK_F9) {
                int32_t sc = (int32_t)((lp >> 16) & 0xFF);
                if (lp & (1 << 24)) sc |= 0xE000;
                viewer_push_evt(v, 5, sc, 0);
            }
            return 0;
        case WM_LBUTTONDOWN:
            if (v) { int32_t rx = 0, ry = 0; viewer_map_xy(v, hwnd, lp, &rx, &ry); viewer_push_evt(v, 2, rx, ry); }
            return 0;
        case WM_RBUTTONDOWN:
            if (v) { int32_t rx = 0, ry = 0; viewer_map_xy(v, hwnd, lp, &rx, &ry); viewer_push_evt(v, 3, rx, ry); }
            return 0;
        case WM_MOUSEMOVE:
            if (v) { int32_t rx = 0, ry = 0; viewer_map_xy(v, hwnd, lp, &rx, &ry); viewer_push_evt(v, 1, rx, ry); }
            return 0;
        case WM_PAINT: {
            if (v && v->gpu_mode) { ValidateRect(hwnd, NULL); return 0; }
            PAINTSTRUCT ps; HDC hdc = BeginPaint(hwnd, &ps);
            if (v) {
                EnterCriticalSection(&v->cs);
                if (v->fb && v->fb_w > 0 && v->fb_h > 0) {
                    RECT cr; GetClientRect(hwnd, &cr);
                    BITMAPINFO bmi; memset(&bmi, 0, sizeof(bmi));
                    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
                    bmi.bmiHeader.biWidth = v->fb_w; bmi.bmiHeader.biHeight = -v->fb_h;
                    bmi.bmiHeader.biPlanes = 1; bmi.bmiHeader.biBitCount = 32; bmi.bmiHeader.biCompression = BI_RGB;
                    SetStretchBltMode(hdc, HALFTONE);
                    StretchDIBits(hdc, 0, 0, v->fit_mode ? (cr.right - cr.left) : v->fb_w,
                                  v->fit_mode ? (cr.bottom - cr.top) : v->fb_h,
                                  0, 0, v->fb_w, v->fb_h, v->fb, &bmi, DIB_RGB_COLORS, SRCCOPY);
                }
                LeaveCriticalSection(&v->cs);
            }
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_CLOSE:
            if (v) InterlockedExchange(&v->closed, 1);
            DestroyWindow(hwnd);
            return 0;
        case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static DWORD WINAPI viewer_thread(LPVOID p) {
    HaemoViewer *v = (HaemoViewer *)p;
    WNDCLASSEXW wc = { sizeof(wc) };
    wc.lpfnWndProc = viewer_proc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
    wc.lpszClassName = L"HaemoViewerWindowClass";
    RegisterClassExW(&wc);
    v->hwnd = CreateWindowExW(0, wc.lpszClassName, v->title, WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                              CW_USEDEFAULT, CW_USEDEFAULT, 1280, 760, NULL, NULL, wc.hInstance, v);
    SetEvent(v->ready_evt);
    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    return 0;
}

uint64_t haemo_viewer_open(const uint8_t *title, size_t len) {
    HaemoViewer *v = (HaemoViewer *)calloc(1, sizeof(HaemoViewer));
    if (!v) return 0;
    InitializeCriticalSection(&v->cs);
    v->fit_mode = 1;
    v->ready_evt = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (title && len > 0) {
        int n = MultiByteToWideChar(CP_UTF8, 0, (const char *)title, (int)len, v->title, 255);
        v->title[n > 0 ? n : 0] = 0;
    } else wcscpy(v->title, L"Haemo Remote Viewer");
    v->thread = CreateThread(NULL, 0, viewer_thread, v, 0, NULL);
    if (v->thread) WaitForSingleObject(v->ready_evt, 2000);
    return (uint64_t)(uintptr_t)v;
}

int32_t haemo_viewer_present(uint64_t h, const uint8_t *bgra, size_t len, int32_t w, int32_t h_px) {
    HaemoViewer *v = (HaemoViewer *)(uintptr_t)h;
    if (!v || InterlockedCompareExchange(&v->closed, 0, 0)) return -1;
    size_t need = (size_t)w * (size_t)h_px * 4;
    if (!bgra || len < need || w <= 0 || h_px <= 0) return -2;
    EnterCriticalSection(&v->cs);
    if (v->fb_w != w || v->fb_h != h_px) {
        uint8_t *nb = (uint8_t *)realloc(v->fb, need);
        if (!nb) { LeaveCriticalSection(&v->cs); return -3; }
        v->fb = nb; v->fb_w = w; v->fb_h = h_px;
    }
    memcpy(v->fb, bgra, need);
    LeaveCriticalSection(&v->cs);
    InvalidateRect(v->hwnd, NULL, FALSE);
    return 0;
}

int32_t haemo_viewer_is_open(uint64_t h) {
    HaemoViewer *v = (HaemoViewer *)(uintptr_t)h;
    return (v && !InterlockedCompareExchange(&v->closed, 0, 0) && v->hwnd && IsWindow(v->hwnd)) ? 1 : 0;
}

uint64_t haemo_viewer_hwnd(uint64_t h) {
    HaemoViewer *v = (HaemoViewer *)(uintptr_t)h;
    return (v && v->hwnd) ? (uint64_t)(uintptr_t)v->hwnd : 0;
}

void haemo_viewer_set_gpu_mode(uint64_t h, int32_t enabled) {
    HaemoViewer *v = (HaemoViewer *)(uintptr_t)h;
    if (v) v->gpu_mode = enabled ? 1 : 0;
}

void haemo_viewer_set_title(uint64_t h, const uint8_t *title, size_t len) {
    HaemoViewer *v = (HaemoViewer *)(uintptr_t)h;
    if (!v || !v->hwnd || !IsWindow(v->hwnd) || !title || len == 0) return;
    wchar_t wbuf[256];
    int n = MultiByteToWideChar(CP_UTF8, 0, (const char *)title, (int)len, wbuf, 255);
    wbuf[n > 0 ? n : 0] = 0;
    SetWindowTextW(v->hwnd, wbuf);
}

// Pop next viewer input event into out3 = [kind, a, b]. Returns 1 if event popped, 0 if empty.
int32_t haemo_viewer_poll_event(uint64_t h, int32_t *out3, size_t len) {
    HaemoViewer *v = (HaemoViewer *)(uintptr_t)h;
    if (!v || !out3 || len < 3) return 0;
    int32_t has = 0;
    EnterCriticalSection(&v->cs);
    if (v->evt_head != v->evt_tail) {
        out3[0] = v->evts[v->evt_head].kind;
        out3[1] = v->evts[v->evt_head].a;
        out3[2] = v->evts[v->evt_head].b;
        v->evt_head = (v->evt_head + 1) % VIEWER_EVT_CAP;
        has = 1;
    }
    LeaveCriticalSection(&v->cs);
    return has;
}

void haemo_viewer_close(uint64_t h) {
    HaemoViewer *v = (HaemoViewer *)(uintptr_t)h;
    if (!v) return;
    InterlockedExchange(&v->closed, 1);
    if (v->hwnd && IsWindow(v->hwnd)) PostMessageW(v->hwnd, WM_CLOSE, 0, 0);
    if (v->thread) { WaitForSingleObject(v->thread, 2000); CloseHandle(v->thread); }
    if (v->ready_evt) CloseHandle(v->ready_evt);
    DeleteCriticalSection(&v->cs);
    if (v->fb) free(v->fb);
    free(v);
}

#define ID_SYNTH_SUBMIT 5001
#define ID_SYNTH_CHECK  5002
#define ID_SYNTH_PWD    5003

typedef struct HaemoSynthTarget {
    HWND hwnd; HANDLE thread; HANDLE ready_evt;
    volatile LONG invoke_count; volatile LONG check_state;
} HaemoSynthTarget;

static LRESULT CALLBACK synth_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    HaemoSynthTarget *t = (HaemoSynthTarget *)(uintptr_t)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    switch (msg) {
        case WM_CREATE: {
            t = (HaemoSynthTarget *)((CREATESTRUCTW *)lp)->lpCreateParams;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)(uintptr_t)t);
            CreateWindowExW(0, L"BUTTON", L"Submit", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | WS_TABSTOP,
                            20, 20, 120, 32, hwnd, (HMENU)(uintptr_t)ID_SYNTH_SUBMIT, NULL, NULL);
            CreateWindowExW(0, L"BUTTON", L"EnableSync", WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX | WS_TABSTOP,
                            20, 64, 160, 28, hwnd, (HMENU)(uintptr_t)ID_SYNTH_CHECK, NULL, NULL);
            CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"TopSecretPassword123!",
                            WS_CHILD | WS_VISIBLE | ES_PASSWORD | ES_AUTOHSCROLL | WS_TABSTOP,
                            20, 104, 240, 26, hwnd, (HMENU)(uintptr_t)ID_SYNTH_PWD, NULL, NULL);
            return 0;
        }
        case WM_COMMAND:
            if (LOWORD(wp) == ID_SYNTH_SUBMIT && t) InterlockedIncrement(&t->invoke_count);
            else if (LOWORD(wp) == ID_SYNTH_CHECK && t) {
                LRESULT st = SendMessageW((HWND)lp, BM_GETCHECK, 0, 0);
                InterlockedExchange(&t->check_state, (LONG)(st == BST_CHECKED ? 1 : 0));
            }
            return 0;
        case WM_PAINT: {
            PAINTSTRUCT ps; HDC hdc = BeginPaint(hwnd, &ps);
            RECT r = { 20, 148, 360, 240 };
            HBRUSH br = CreateSolidBrush(RGB(28, 72, 128));
            FillRect(hdc, &r, br); DeleteObject(br);
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_CLOSE: DestroyWindow(hwnd); return 0;
        case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static DWORD WINAPI synth_thread(LPVOID p) {
    HaemoSynthTarget *t = (HaemoSynthTarget *)p;
    WNDCLASSEXW wc = { sizeof(wc) };
    wc.lpfnWndProc = synth_proc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    wc.lpszClassName = L"HaemoSynthTargetClass";
    RegisterClassExW(&wc);
    t->hwnd = CreateWindowExW(WS_EX_NOACTIVATE, wc.lpszClassName, L"Haemo Synthetic Target",
                              WS_OVERLAPPEDWINDOW, 60, 60, 420, 300, NULL, NULL, wc.hInstance, t);
    ShowWindow(t->hwnd, SW_SHOWNOACTIVATE);
    UpdateWindow(t->hwnd);
    SetEvent(t->ready_evt);
    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    return 0;
}

uint64_t haemo_synth_target_open(void) {
    HaemoSynthTarget *t = (HaemoSynthTarget *)calloc(1, sizeof(HaemoSynthTarget));
    if (!t) return 0;
    t->ready_evt = CreateEventW(NULL, TRUE, FALSE, NULL);
    t->thread = CreateThread(NULL, 0, synth_thread, t, 0, NULL);
    if (t->thread) WaitForSingleObject(t->ready_evt, 2000);
    return (uint64_t)(uintptr_t)t;
}
uint64_t haemo_synth_target_hwnd(uint64_t h) {
    HaemoSynthTarget *t = (HaemoSynthTarget *)(uintptr_t)h;
    return t ? (uint64_t)(uintptr_t)t->hwnd : 0;
}
int32_t haemo_synth_target_invokes(uint64_t h) {
    HaemoSynthTarget *t = (HaemoSynthTarget *)(uintptr_t)h;
    return t ? (int32_t)InterlockedCompareExchange(&t->invoke_count, 0, 0) : -1;
}
int32_t haemo_synth_target_checked(uint64_t h) {
    HaemoSynthTarget *t = (HaemoSynthTarget *)(uintptr_t)h;
    return t ? (int32_t)InterlockedCompareExchange(&t->check_state, 0, 0) : -1;
}
void haemo_synth_target_close(uint64_t h) {
    HaemoSynthTarget *t = (HaemoSynthTarget *)(uintptr_t)h;
    if (!t) return;
    if (t->hwnd && IsWindow(t->hwnd)) PostMessageW(t->hwnd, WM_CLOSE, 0, 0);
    if (t->thread) { WaitForSingleObject(t->thread, 2000); CloseHandle(t->thread); }
    if (t->ready_evt) CloseHandle(t->ready_evt);
    free(t);
}

// Accessible Win32 Host/Connect Launcher Dialog (when haemo.exe is double-clicked with no CLI args)
// Returns: 1 = Host, 2 = Connect (view-only), 3 = Connect (with input), 0 = Cancelled.
// Writes "ip|port|device|pin" UTF-8 into out_cfg.
#define ID_L_IP      6001
#define ID_L_PORT    6002
#define ID_L_DEV     6003
#define ID_L_PIN     6004
#define ID_L_INPUT   6005
#define ID_L_HOST    6006
#define ID_L_CONN    6007

typedef struct LauncherState {
    int32_t action;
    char    result[512];
    char    local_fp[80];
    HWND    h_ip, h_port, h_dev, h_pin, h_inp;
} LauncherState;

static void get_ctrl_utf8(HWND h, char *out, size_t cap) {
    wchar_t w[256];
    int n = GetWindowTextW(h, w, 255);
    w[n > 0 ? n : 0] = 0;
    int u = WideCharToMultiByte(CP_UTF8, 0, w, -1, out, (int)cap - 1, NULL, NULL);
    if (u <= 0) out[0] = 0;
    else out[cap - 1] = 0;
}

static LRESULT CALLBACK launcher_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    LauncherState *st = (LauncherState *)(uintptr_t)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    switch (msg) {
        case WM_CREATE: {
            st = (LauncherState *)((CREATESTRUCTW *)lp)->lpCreateParams;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)(uintptr_t)st);
            wchar_t wfp[128];
            MultiByteToWideChar(CP_UTF8, 0, st->local_fp, -1, wfp, 127);
            CreateWindowExW(0, L"STATIC", L"Local SPKI SHA-256 Fingerprint:", WS_CHILD | WS_VISIBLE,
                            16, 14, 240, 20, hwnd, NULL, NULL, NULL);
            CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", wfp, WS_CHILD | WS_VISIBLE | ES_READONLY | ES_AUTOHSCROLL | WS_TABSTOP,
                            16, 36, 440, 24, hwnd, NULL, NULL, NULL);

            CreateWindowExW(0, L"STATIC", L"Bind / Remote IPv4:", WS_CHILD | WS_VISIBLE,
                            16, 72, 140, 20, hwnd, NULL, NULL, NULL);
            st->h_ip = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"127.0.0.1", WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL | WS_TABSTOP,
                            160, 70, 170, 24, hwnd, (HMENU)(uintptr_t)ID_L_IP, NULL, NULL);

            CreateWindowExW(0, L"STATIC", L"Port:", WS_CHILD | WS_VISIBLE,
                            340, 72, 40, 20, hwnd, NULL, NULL, NULL);
            st->h_port = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"7443", WS_CHILD | WS_VISIBLE | ES_NUMBER | WS_TABSTOP,
                            386, 70, 70, 24, hwnd, (HMENU)(uintptr_t)ID_L_PORT, NULL, NULL);

            CreateWindowExW(0, L"STATIC", L"Device Name:", WS_CHILD | WS_VISIBLE,
                            16, 106, 140, 20, hwnd, NULL, NULL, NULL);
            st->h_dev = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"local-host", WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL | WS_TABSTOP,
                            160, 104, 296, 24, hwnd, (HMENU)(uintptr_t)ID_L_DEV, NULL, NULL);

            CreateWindowExW(0, L"STATIC", L"Host Pin (optional):", WS_CHILD | WS_VISIBLE,
                            16, 140, 140, 20, hwnd, NULL, NULL, NULL);
            st->h_pin = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL | WS_TABSTOP,
                            160, 138, 296, 24, hwnd, (HMENU)(uintptr_t)ID_L_PIN, NULL, NULL);

            st->h_inp = CreateWindowExW(0, L"BUTTON", L"Request Remote Input (default: View-Only)",
                            WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX | WS_TABSTOP,
                            16, 174, 340, 24, hwnd, (HMENU)(uintptr_t)ID_L_INPUT, NULL, NULL);

            CreateWindowExW(0, L"BUTTON", L"Start Hosting (Attended)", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | WS_TABSTOP,
                            16, 212, 210, 34, hwnd, (HMENU)(uintptr_t)ID_L_HOST, NULL, NULL);
            CreateWindowExW(0, L"BUTTON", L"Connect Viewer", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON | WS_TABSTOP,
                            246, 212, 210, 34, hwnd, (HMENU)(uintptr_t)ID_L_CONN, NULL, NULL);
            return 0;
        }
        case WM_COMMAND:
            if (st && (LOWORD(wp) == ID_L_HOST || LOWORD(wp) == ID_L_CONN)) {
                char ip[64], port[16], dev[64], pin[80];
                get_ctrl_utf8(st->h_ip, ip, sizeof(ip));
                get_ctrl_utf8(st->h_port, port, sizeof(port));
                get_ctrl_utf8(st->h_dev, dev, sizeof(dev));
                get_ctrl_utf8(st->h_pin, pin, sizeof(pin));
                int want_in = (SendMessageW(st->h_inp, BM_GETCHECK, 0, 0) == BST_CHECKED) ? 1 : 0;
                st->action = (LOWORD(wp) == ID_L_HOST) ? 1 : (want_in ? 3 : 2);
                snprintf(st->result, sizeof(st->result), "%s|%s|%s|%s", ip, port, dev, pin);
                DestroyWindow(hwnd);
            }
            return 0;
        case WM_CLOSE: DestroyWindow(hwnd); return 0;
        case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

int32_t haemo_ui_launcher(const uint8_t *local_fp, size_t fp_len, uint8_t *out_cfg, size_t out_cap) {
    LauncherState st; memset(&st, 0, sizeof(st));
    size_t n = fp_len < 64 ? fp_len : 64;
    if (local_fp && n > 0) memcpy(st.local_fp, local_fp, n);

    WNDCLASSEXW wc = { sizeof(wc) };
    wc.lpfnWndProc = launcher_proc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    wc.lpszClassName = L"HaemoLauncherClass";
    RegisterClassExW(&wc);

    HWND hwnd = CreateWindowExW(0, wc.lpszClassName, L"Haemo Remote — Host or Connect",
                                WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_VISIBLE,
                                CW_USEDEFAULT, CW_USEDEFAULT, 490, 300, NULL, NULL, wc.hInstance, &st);
    if (!hwnd) return 0;
    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        if (!IsDialogMessageW(hwnd, &msg)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    }
    if (st.action > 0 && out_cfg && out_cap > 0) {
        size_t rlen = strlen(st.result);
        if (rlen > out_cap) rlen = out_cap;
        memcpy(out_cfg, st.result, rlen);
    }
    return st.action;
}

// Tiny callback adapter for EnumDisplayMonitors so Blood receives flat monitor rects without a C callback thunk
typedef struct MonRect { int32_t x, y, w, h; uint32_t primary; uint64_t hmon; } MonRect;
typedef struct MonList { MonRect items[16]; int32_t count; } MonList;
static BOOL CALLBACK enum_mon_cb(HMONITOR hMon, HDC hdc, LPRECT lprc, LPARAM data) {
    (void)hdc; (void)lprc;
    MonList *ml = (MonList *)data;
    if (ml->count >= 16) return FALSE;
    MONITORINFO mi; mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(hMon, &mi)) return TRUE;
    MonRect *r = &ml->items[ml->count++];
    r->x = mi.rcMonitor.left; r->y = mi.rcMonitor.top;
    r->w = mi.rcMonitor.right - mi.rcMonitor.left;
    r->h = mi.rcMonitor.bottom - mi.rcMonitor.top;
    r->primary = (mi.dwFlags & MONITORINFOF_PRIMARY) ? 1u : 0u;
    r->hmon = (uint64_t)(uintptr_t)hMon;
    return TRUE;
}
// Returns number of monitors; fills 6 i64s per monitor: [x, y, w, h, primary, hmon]
int32_t haemo_enum_monitors_raw(int64_t *out_rows, size_t out_cap_i64) {
    MonList ml; memset(&ml, 0, sizeof(ml));
    EnumDisplayMonitors(NULL, NULL, enum_mon_cb, (LPARAM)&ml);
    int32_t max_m = (int32_t)(out_cap_i64 / 6);
    int32_t n = ml.count < max_m ? ml.count : max_m;
    for (int32_t i = 0; i < n; i++) {
        out_rows[i * 6 + 0] = ml.items[i].x;
        out_rows[i * 6 + 1] = ml.items[i].y;
        out_rows[i * 6 + 2] = ml.items[i].w;
        out_rows[i * 6 + 3] = ml.items[i].h;
        out_rows[i * 6 + 4] = ml.items[i].primary;
        out_rows[i * 6 + 5] = (int64_t)ml.items[i].hmon;
    }
    return n;
}
