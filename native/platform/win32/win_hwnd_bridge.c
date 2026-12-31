// Haemo Remote — Minimal Win32 WNDPROC Message-Pump Bridge
// Strictly unavoidable C glue: Win32 WNDPROC callbacks dispatched asynchronously by DispatchMessageW
// on dedicated GUI threads with GWLP_USERDATA + CRITICAL_SECTION (Host Banner, Viewer, Synthetic Target).
// Consent dialogs, monitor enumeration, capture, SendInput, and telemetry live in pure Blood.

#define _WIN32_WINNT 0x0A00
#define WIN32_LEAN_AND_MEAN
#define UNICODE
#define _UNICODE
#define _CRT_SECURE_NO_WARNINGS

#include <winsock2.h>
#include <windows.h>
#include <commdlg.h>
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
    volatile LONG refs;
    SOCKET peer;
    HWND stop;
    CRITICAL_SECTION cs;
    int32_t       win_change; // 0 = none, 1 = grant shared_hwnd, -1 = revoke shared window
    uint64_t      shared_hwnd;
    wchar_t       label[256];
} HaemoHostBanner;

// The host owns the socket. Serialize cancellation with detach so a late
// window message cannot shut down a recycled socket descriptor.
static void banner_revoke(HaemoHostBanner *b) {
    EnterCriticalSection(&b->cs);
    if (!InterlockedExchange(&b->revoked, 1) && b->peer != INVALID_SOCKET) {
        // shutdown prevents the next read. Cancel a read already pending in Winsock.
        shutdown(b->peer, SD_RECEIVE);
        CancelIoEx((HANDLE)b->peer, NULL);
    }
    LeaveCriticalSection(&b->cs);
}

static int banner_live(HaemoHostBanner *b) {
    return !InterlockedCompareExchange(&b->revoked, 0, 0) &&
        IsWindowVisible(b->hwnd) && !IsIconic(b->hwnd) && IsWindowEnabled(b->hwnd) &&
        b->stop && GetParent(b->stop) == b->hwnd &&
        IsWindowVisible(b->stop) && IsWindowEnabled(b->stop);
}

static void banner_release(HaemoHostBanner *b) {
    if (InterlockedDecrement(&b->refs)) return;
    if (b->ready_evt) CloseHandle(b->ready_evt);
    DeleteCriticalSection(&b->cs);
    free(b);
}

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
            b->stop = CreateWindowExW(0, L"BUTTON", L"STOP / REVOKE (Ctrl+Alt+Shift+End)",
                            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | WS_TABSTOP,
                            506, 6, 256, 30, hwnd, (HMENU)(uintptr_t)ID_BTN_STOP_REVOKE, NULL, NULL);
            if (!b->stop || !SetTimer(hwnd, 1, 100, NULL)) return -1;
            RegisterHotKey(hwnd, HOTKEY_REVOKE_ID, MOD_CONTROL | MOD_ALT | MOD_SHIFT, VK_END);
            return 0;
        }
        case WM_TIMER:
            if (b && wp == 1 && !banner_live(b)) {
                banner_revoke(b);
                DestroyWindow(hwnd);
            }
            return 0;
        case WM_COMMAND:
            if (LOWORD(wp) == ID_BTN_STOP_REVOKE && b) { banner_revoke(b); DestroyWindow(hwnd); }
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
            if (wp == HOTKEY_REVOKE_ID && b) { banner_revoke(b); DestroyWindow(hwnd); }
            return 0;
        case WM_CLOSE:
            if (b) banner_revoke(b);
            DestroyWindow(hwnd);
            return 0;
        case WM_DESTROY:
            if (b) banner_revoke(b);
            KillTimer(hwnd, 1);
            UnregisterHotKey(hwnd, HOTKEY_REVOKE_ID);
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static HBRUSH g_banner_brush = NULL;

static DWORD WINAPI banner_thread(LPVOID p) {
    HaemoHostBanner *b = (HaemoHostBanner *)p;
    if (!g_banner_brush) {
        HBRUSH br = CreateSolidBrush(RGB(185, 28, 28));
        if (InterlockedCompareExchangePointer((PVOID *)&g_banner_brush, br, NULL) != NULL && br) {
            DeleteObject(br);
        }
    }
    WNDCLASSEXW wc = { sizeof(wc) };
    wc.lpfnWndProc = banner_proc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.hbrBackground = g_banner_brush;
    wc.lpszClassName = L"HaemoHostBannerClass";
    RegisterClassExW(&wc);
    int sx = GetSystemMetrics(SM_CXSCREEN), w = 776, h = 44;
    b->hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                              wc.lpszClassName, L"Haemo Remote — Active Session",
                              WS_POPUP | WS_BORDER | WS_VISIBLE,
                              (sx - w) / 2, 8, w, h, NULL, NULL, wc.hInstance, b);
    SetEvent(b->ready_evt);
    MSG msg;
    while (banner_live(b) && GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    banner_revoke(b);
    if (IsWindow(b->hwnd)) DestroyWindow(b->hwnd);
    banner_release(b);
    return 0;
}

uint64_t haemo_ui_banner_start(const uint8_t *status_text, size_t len) {
    HaemoHostBanner *b = (HaemoHostBanner *)calloc(1, sizeof(HaemoHostBanner));
    if (!b) return 0;
    InitializeCriticalSection(&b->cs);
    b->peer = INVALID_SOCKET;
    b->refs = 1;
    b->ready_evt = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!b->ready_evt) { banner_release(b); return 0; }
    if (status_text && len > 0) {
        int n = MultiByteToWideChar(CP_UTF8, 0, (const char *)status_text, (int)len, b->label, 255);
        b->label[n > 0 ? n : 0] = 0;
    } else wcscpy(b->label, L"Haemo Remote: Active Session");
    InterlockedIncrement(&b->refs);
    b->thread = CreateThread(NULL, 0, banner_thread, b, 0, NULL);
    if (!b->thread) { banner_release(b); banner_release(b); return 0; }
    if (WaitForSingleObject(b->ready_evt, 2000) != WAIT_OBJECT_0 || !banner_live(b)) {
        banner_revoke(b);
        CloseHandle(b->thread);
        banner_release(b);
        return 0;
    }
    return (uint64_t)(uintptr_t)b;
}

int32_t haemo_ui_banner_is_revoked(uint64_t h) {
    HaemoHostBanner *b = (HaemoHostBanner *)(uintptr_t)h;
    if (!b) return 1;
    if (!banner_live(b)) banner_revoke(b);
    return InterlockedCompareExchange(&b->revoked, 0, 0);
}

void haemo_ui_banner_watch(uint64_t h, uint64_t peer) {
    HaemoHostBanner *b = (HaemoHostBanner *)(uintptr_t)h;
    if (!b) return;
    EnterCriticalSection(&b->cs);
    b->peer = (SOCKET)peer;
    if (InterlockedCompareExchange(&b->revoked, 0, 0)) shutdown(b->peer, SD_RECEIVE);
    LeaveCriticalSection(&b->cs);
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
    EnterCriticalSection(&b->cs);
    b->peer = INVALID_SOCKET;
    LeaveCriticalSection(&b->cs);
    if (IsWindow(b->hwnd) && (HaemoHostBanner *)GetWindowLongPtrW(b->hwnd, GWLP_USERDATA) == b)
        PostMessageW(b->hwnd, WM_CLOSE, 0, 0);
    // The GUI thread keeps its own reference until its final message returns.
    WaitForSingleObject(b->thread, 2000);
    CloseHandle(b->thread);
    banner_release(b);
}

#define IDM_SESS_TOGGLE_IN  7001
#define IDM_SESS_FLUSH_KEYS 7002
#define IDM_SESS_DISCONNECT 7003
#define IDM_SESS_CLICK_MODE 7004
#define IDM_VIEW_NEXT_MON   7010
#define IDM_VIEW_FIT_TOGGLE 7011
#define IDM_CODEC_AUTO      7020
#define IDM_CODEC_H264      7021
#define IDM_CODEC_HRM1      7022
#define IDM_XFER_CLIP_SEND  7030
#define IDM_XFER_CLIP_GET   7031
#define IDM_XFER_FILE_SEND  7032
#define IDM_AUDIO_TOGGLE    7040

typedef struct HaemoViewerEvent {
    int32_t kind;
    int32_t a;
    int32_t b;
} HaemoViewerEvent;

#define VIEWER_EVT_CAP 128

typedef struct HaemoViewer {
    HWND hwnd; HANDLE thread; HANDLE ready_evt;
    CRITICAL_SECTION cs;
    uint8_t *fb; int32_t fb_w, fb_h, rem_w, rem_h, fit_mode, gpu_mode;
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

static void viewer_fit_rect(int32_t cw, int32_t ch, int32_t rw, int32_t rh, int32_t *dx, int32_t *dy, int32_t *dw, int32_t *dh) {
    if (cw <= 0 || ch <= 0 || rw <= 0 || rh <= 0) { *dx = 0; *dy = 0; *dw = cw; *dh = ch; return; }
    if ((int64_t)cw * (int64_t)rh > (int64_t)ch * (int64_t)rw) {
        *dh = ch;
        *dw = (int32_t)(((int64_t)ch * (int64_t)rw) / (int64_t)rh);
        *dx = (cw - *dw) / 2;
        *dy = 0;
    } else {
        *dw = cw;
        *dh = (int32_t)(((int64_t)cw * (int64_t)rh) / (int64_t)rw);
        *dx = 0;
        *dy = (ch - *dh) / 2;
    }
}

static void viewer_map_xy(HaemoViewer *v, HWND hwnd, int32_t mx, int32_t my, int32_t *ox, int32_t *oy) {
    RECT cr; GetClientRect(hwnd, &cr);
    int32_t cw = cr.right - cr.left, ch = cr.bottom - cr.top;
    int32_t rw = v->rem_w > 0 ? v->rem_w : v->fb_w;
    int32_t rh = v->rem_h > 0 ? v->rem_h : v->fb_h;
    if (v->fit_mode && cw > 0 && ch > 0 && rw > 0 && rh > 0) {
        int32_t dx = 0, dy = 0, dw = cw, dh = ch;
        viewer_fit_rect(cw, ch, rw, rh, &dx, &dy, &dw, &dh);
        if (dw < 1) dw = 1;
        if (dh < 1) dh = 1;
        *ox = (int32_t)(((int64_t)(mx - dx) * rw) / dw);
        *oy = (int32_t)(((int64_t)(my - dy) * rh) / dh);
    } else {
        *ox = mx; *oy = my;
    }
    if (*ox < 0) *ox = 0;
    if (*oy < 0) *oy = 0;
    if (rw > 0 && *ox >= rw) *ox = rw - 1;
    if (rh > 0 && *oy >= rh) *oy = rh - 1;
}

// Some accessibility keyboards supply a virtual key without an OEM scan code.
// Never forward a missing scan or interpret a Unicode packet as a hardware key.
static int32_t viewer_scan(WPARAM key, LPARAM flags) {
    if (key == VK_PACKET || key == VK_PROCESSKEY) return 0;
    UINT scan = (UINT)((flags >> 16) & 0xff);
    if (!scan) scan = MapVirtualKeyW((UINT)key, MAPVK_VK_TO_VSC);
    if (!scan || scan > 0xff) return 0;
    return (int32_t)(scan | ((flags & (1 << 24)) ? 0xe000 : 0));
}

static HMENU create_viewer_menu(void) {
    HMENU bar = CreateMenu();
    HMENU m_sess = CreatePopupMenu();
    AppendMenuW(m_sess, MF_STRING, IDM_SESS_TOGGLE_IN, L"Toggle Input Control\tF8");
    AppendMenuW(m_sess, MF_STRING, IDM_SESS_CLICK_MODE, L"Toggle Click Compatibility");
    AppendMenuW(m_sess, MF_STRING, IDM_SESS_FLUSH_KEYS, L"Release Stuck Keys/Buttons");
    AppendMenuW(m_sess, MF_SEPARATOR, 0, NULL);
    AppendMenuW(m_sess, MF_STRING, IDM_SESS_DISCONNECT, L"Disconnect");
    AppendMenuW(bar, MF_POPUP, (UINT_PTR)m_sess, L"&Session");

    HMENU m_view = CreatePopupMenu();
    AppendMenuW(m_view, MF_STRING, IDM_VIEW_NEXT_MON, L"Next Monitor\tF9");
    AppendMenuW(m_view, MF_STRING, IDM_VIEW_FIT_TOGGLE, L"Toggle Aspect Fit / 1:1\tF11");
    AppendMenuW(bar, MF_POPUP, (UINT_PTR)m_view, L"&View");

    HMENU m_codec = CreatePopupMenu();
    AppendMenuW(m_codec, MF_STRING, IDM_CODEC_AUTO, L"Hybrid Auto (H.264 + Lossless Text)\tF10");
    AppendMenuW(m_codec, MF_STRING, IDM_CODEC_H264, L"GPU H.264 (Low Bandwidth)");
    AppendMenuW(m_codec, MF_STRING, IDM_CODEC_HRM1, L"Lossless HRM1 Tiles");
    AppendMenuW(bar, MF_POPUP, (UINT_PTR)m_codec, L"&Codec");

    HMENU m_xfer = CreatePopupMenu();
    AppendMenuW(m_xfer, MF_STRING, IDM_XFER_CLIP_SEND, L"Send Local Clipboard\tCtrl+Shift+V");
    AppendMenuW(m_xfer, MF_STRING, IDM_XFER_CLIP_GET, L"Get Remote Clipboard\tCtrl+Shift+G");
    AppendMenuW(m_xfer, MF_SEPARATOR, 0, NULL);
    AppendMenuW(m_xfer, MF_STRING, IDM_XFER_FILE_SEND, L"Send File...\tCtrl+Shift+F");
    AppendMenuW(bar, MF_POPUP, (UINT_PTR)m_xfer, L"&Transfer");

    HMENU m_aud = CreatePopupMenu();
    AppendMenuW(m_aud, MF_STRING, IDM_AUDIO_TOGGLE, L"Toggle Remote Audio\tF7");
    AppendMenuW(bar, MF_POPUP, (UINT_PTR)m_aud, L"&Audio");
    return bar;
}

static LRESULT CALLBACK viewer_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    HaemoViewer *v = (HaemoViewer *)(uintptr_t)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    switch (msg) {
        case WM_CREATE:
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)(uintptr_t)((CREATESTRUCTW *)lp)->lpCreateParams);
            return 0;
        case WM_COMMAND:
            if (!v) return 0;
            switch (LOWORD(wp)) {
                case IDM_SESS_TOGGLE_IN: viewer_push_evt(v, 21, 0, 0); break;
                case IDM_SESS_CLICK_MODE: viewer_push_evt(v, 27, 0, 0); break;
                case IDM_SESS_FLUSH_KEYS: viewer_push_evt(v, 22, 0, 0); break;
                case IDM_SESS_DISCONNECT: PostMessageW(hwnd, WM_CLOSE, 0, 0); break;
                case IDM_VIEW_NEXT_MON: viewer_push_evt(v, 6, 0, 0); break;
                case IDM_VIEW_FIT_TOGGLE: v->fit_mode = !v->fit_mode; InvalidateRect(hwnd, NULL, TRUE); break;
                case IDM_CODEC_AUTO: viewer_push_evt(v, 20, 1, 0); break;
                case IDM_CODEC_H264: viewer_push_evt(v, 20, 2, 0); break;
                case IDM_CODEC_HRM1: viewer_push_evt(v, 20, 3, 0); break;
                case IDM_XFER_CLIP_SEND: viewer_push_evt(v, 23, 0, 0); break;
                case IDM_XFER_CLIP_GET: viewer_push_evt(v, 24, 0, 0); break;
                case IDM_XFER_FILE_SEND: viewer_push_evt(v, 25, 0, 0); break;
                case IDM_AUDIO_TOGGLE: viewer_push_evt(v, 26, 0, 0); break;
            }
            return 0;
        case WM_KEYDOWN:
            if (!v) return 0;
            if ((GetKeyState(VK_CONTROL) & 0x8000) && (GetKeyState(VK_SHIFT) & 0x8000)) {
                if (wp == 'V') { viewer_push_evt(v, 23, 0, 0); return 0; }
                if (wp == 'G') { viewer_push_evt(v, 24, 0, 0); return 0; }
                if (wp == 'F') { viewer_push_evt(v, 25, 0, 0); return 0; }
            }
            if (wp == VK_F11) { v->fit_mode = !v->fit_mode; InvalidateRect(hwnd, NULL, TRUE); }
            else if (wp == VK_F10) { viewer_push_evt(v, 20, 0, 0); }
            else if (wp == VK_F9) { viewer_push_evt(v, 6, 0, 0); }
            else if (wp == VK_F8) { viewer_push_evt(v, 21, 0, 0); }
            else if (wp == VK_F7) { viewer_push_evt(v, 26, 0, 0); }
            else {
                int32_t sc = viewer_scan(wp, lp);
                if (sc) viewer_push_evt(v, 4, sc, 0);
            }
            return 0;
        case WM_KEYUP:
            if (v && wp != VK_F11 && wp != VK_F10 && wp != VK_F9 && wp != VK_F8 && wp != VK_F7) {
                int32_t sc = viewer_scan(wp, lp);
                if (sc) viewer_push_evt(v, 5, sc, 0);
            }
            return 0;
        case WM_LBUTTONDOWN:
            if (v) { SetCapture(hwnd); int32_t rx = 0, ry = 0; viewer_map_xy(v, hwnd, (short)LOWORD(lp), (short)HIWORD(lp), &rx, &ry); viewer_push_evt(v, 2, rx, ry); }
            return 0;
        case WM_LBUTTONUP:
            if (v) { ReleaseCapture(); int32_t rx = 0, ry = 0; viewer_map_xy(v, hwnd, (short)LOWORD(lp), (short)HIWORD(lp), &rx, &ry); viewer_push_evt(v, 3, rx, ry); }
            return 0;
        case WM_RBUTTONDOWN:
            if (v) { int32_t rx = 0, ry = 0; viewer_map_xy(v, hwnd, (short)LOWORD(lp), (short)HIWORD(lp), &rx, &ry); viewer_push_evt(v, 7, rx, ry); }
            return 0;
        case WM_RBUTTONUP:
            if (v) { int32_t rx = 0, ry = 0; viewer_map_xy(v, hwnd, (short)LOWORD(lp), (short)HIWORD(lp), &rx, &ry); viewer_push_evt(v, 8, rx, ry); }
            return 0;
        case WM_MBUTTONDOWN:
            if (v) { int32_t rx = 0, ry = 0; viewer_map_xy(v, hwnd, (short)LOWORD(lp), (short)HIWORD(lp), &rx, &ry); viewer_push_evt(v, 9, rx, ry); }
            return 0;
        case WM_MBUTTONUP:
            if (v) { int32_t rx = 0, ry = 0; viewer_map_xy(v, hwnd, (short)LOWORD(lp), (short)HIWORD(lp), &rx, &ry); viewer_push_evt(v, 10, rx, ry); }
            return 0;
        case WM_MOUSEMOVE:
            if (v) { int32_t rx = 0, ry = 0; viewer_map_xy(v, hwnd, (short)LOWORD(lp), (short)HIWORD(lp), &rx, &ry); viewer_push_evt(v, 1, rx, ry); }
            return 0;
        case WM_MOUSEWHEEL:
        case WM_MOUSEHWHEEL:
            if (v) {
                POINT pt = { (short)LOWORD(lp), (short)HIWORD(lp) };
                ScreenToClient(hwnd, &pt);
                int32_t rx = 0, ry = 0;
                viewer_map_xy(v, hwnd, pt.x, pt.y, &rx, &ry);
                int32_t packed = (rx & 0xFFFF) | ((ry & 0xFFFF) << 16);
                int32_t delta = (int32_t)(short)HIWORD(wp);
                viewer_push_evt(v, msg == WM_MOUSEWHEEL ? 11 : 12, packed, delta);
            }
            return 0;
        case WM_PAINT: {
            if (v && v->gpu_mode) { ValidateRect(hwnd, NULL); return 0; }
            PAINTSTRUCT ps; HDC hdc = BeginPaint(hwnd, &ps);
            if (v) {
                EnterCriticalSection(&v->cs);
                if (v->fb && v->fb_w > 0 && v->fb_h > 0) {
                    RECT cr; GetClientRect(hwnd, &cr);
                    int32_t cw = cr.right - cr.left, ch = cr.bottom - cr.top;
                    int32_t dx = 0, dy = 0, dw = v->fb_w, dh = v->fb_h;
                    if (v->fit_mode) viewer_fit_rect(cw, ch, v->fb_w, v->fb_h, &dx, &dy, &dw, &dh);
                    if (dx > 0 || dy > 0) {
                        HBRUSH blk = (HBRUSH)GetStockObject(BLACK_BRUSH);
                        FillRect(hdc, &cr, blk);
                    }
                    BITMAPINFO bmi; memset(&bmi, 0, sizeof(bmi));
                    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
                    bmi.bmiHeader.biWidth = v->fb_w; bmi.bmiHeader.biHeight = -v->fb_h;
                    bmi.bmiHeader.biPlanes = 1; bmi.bmiHeader.biBitCount = 32; bmi.bmiHeader.biCompression = BI_RGB;
                    SetStretchBltMode(hdc, HALFTONE);
                    StretchDIBits(hdc, dx, dy, dw, dh, 0, 0, v->fb_w, v->fb_h, v->fb, &bmi, DIB_RGB_COLORS, SRCCOPY);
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
    HMENU menu = create_viewer_menu();
    v->hwnd = CreateWindowExW(0, wc.lpszClassName, v->title, WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                              CW_USEDEFAULT, CW_USEDEFAULT, 1280, 760, NULL, menu, wc.hInstance, v);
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

void haemo_viewer_set_remote_dims(uint64_t h, int32_t w, int32_t h_px) {
    HaemoViewer *v = (HaemoViewer *)(uintptr_t)h;
    if (v && w > 0 && h_px > 0) { v->rem_w = w; v->rem_h = h_px; }
}

// Native Windows File Open dialog (for Transfer -> Send File...)
int32_t haemo_ui_pick_file_open(uint8_t *out_path, size_t cap) {
    if (!out_path || cap == 0) return 0;
    wchar_t wpath[1024] = {0};
    OPENFILENAMEW ofn; memset(&ofn, 0, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.lpstrFilter = L"All Files (*.*)\0*.*\0";
    ofn.lpstrFile = wpath;
    ofn.nMaxFile = 1023;
    ofn.lpstrTitle = L"Haemo Remote — Select File to Send";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&ofn)) return 0;
    int n = WideCharToMultiByte(CP_UTF8, 0, wpath, -1, (char *)out_path, (int)cap - 1, NULL, NULL);
    if (n <= 1) return 0;
    return n - 1;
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
#define ID_SYNTH_NOTE   5004
#define ID_SYNTH_STATUS 5005

#define ID_SYNTH_CLOSE 5006
typedef struct SandboxPart {
    int32_t id, x, y, w, h, radius;
    uint32_t fill, ink;
    int32_t font, weight;
    uint32_t text;
} SandboxPart;

typedef struct HaemoSynthTarget {
    HWND hwnd, h_status;
    HANDLE thread, ready_evt;
    volatile LONG invoke_count, check_state, refs, closing;
    SandboxPart parts[32];
    size_t count;
    wchar_t text[512], *labels[32];
    HFONT fonts[32];
    HBRUSH brushes[32];
    HICON icon;
} HaemoSynthTarget;

static COLORREF synth_color(uint32_t rgb) {
    return RGB(rgb >> 16, (rgb >> 8) & 255, rgb & 255);
}

static void synth_rect(HDC dc, RECT r, int radius, COLORREF color) {
    HGDIOBJ old = SelectObject(dc, GetStockObject(DC_BRUSH));
    HGDIOBJ pen = SelectObject(dc, GetStockObject(NULL_PEN));
    SetDCBrushColor(dc, color);
    if (radius) RoundRect(dc, r.left, r.top, r.right, r.bottom, radius*2, radius*2);
    else FillRect(dc, &r, GetStockObject(DC_BRUSH));
    SelectObject(dc, pen);
    SelectObject(dc, old);
}

// Paint the native BUTTON without changing its control type, accessibility
// provider or message handling. PrintWindow must see the same pixels as the user.
static LRESULT CALLBACK synth_button(HWND child, UINT msg, WPARAM wp, LPARAM lp) {
    WNDPROC original = (WNDPROC)GetWindowLongPtrW(child, GWLP_USERDATA);
    if (msg != WM_PRINTCLIENT && msg != WM_PAINT) {
        LRESULT result = CallWindowProcW(original, child, msg, wp, lp);
        if (msg == BM_SETCHECK || msg == BM_SETSTATE || msg == WM_ENABLE) InvalidateRect(child, NULL, FALSE);
        return result;
    }
    HaemoSynthTarget *t = (HaemoSynthTarget *)GetWindowLongPtrW(GetParent(child), GWLP_USERDATA);
    PAINTSTRUCT ps;
    HDC dc = wp ? (HDC)wp : BeginPaint(child, &ps);
    int saved = SaveDC(dc);
    RECT r;
    GetClientRect(child, &r);
    FillRect(dc, &r, t->brushes[1]);
    for (size_t i=0; i<t->count; ++i) {
        SandboxPart *p = &t->parts[i];
        if (p->id != GetDlgCtrlID(child)) continue;
        int check = p->id == ID_SYNTH_CHECK;
        int down = (SendMessageW(child, BM_GETSTATE, 0, 0) & BST_PUSHED) != 0;
        synth_rect(dc, r, p->radius, down ? RGB(136,19,55) : synth_color(p->fill));
        if (check) {
            int on = SendMessageW(child, BM_GETCHECK, 0, 0) == BST_CHECKED;
            synth_rect(dc, (RECT){0,7,38,29}, 11, on ? RGB(2,132,199) : RGB(58,72,93));
            int x = on ? 19 : 3;
            synth_rect(dc, (RECT){x,10,x+16,26}, 8, RGB(248,250,252));
            r.left += 48;
        }
        SelectObject(dc, t->fonts[i]);
        SetTextColor(dc, synth_color(p->ink));
        SetBkMode(dc, TRANSPARENT);
        if (check) TextOutW(dc, r.left, 8, t->labels[p->text], lstrlenW(t->labels[p->text]));
        else DrawTextW(dc, t->labels[p->text], -1, &r, DT_SINGLELINE | DT_VCENTER | DT_CENTER);
        break;
    }
    RestoreDC(dc, saved);
    if (!wp) EndPaint(child, &ps);
    return 0;
}

static LRESULT CALLBACK synth_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    HaemoSynthTarget *t = (HaemoSynthTarget *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    switch (msg) {
    case WM_CREATE: {
        t = ((CREATESTRUCTW *)lp)->lpCreateParams;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)t);
        t->icon = LoadImageW(GetModuleHandleW(NULL), MAKEINTRESOURCEW(1), IMAGE_ICON, 40, 40, LR_SHARED);
        for (size_t i=0; i<t->count; ++i) {
            SandboxPart *p = &t->parts[i];
            t->brushes[i] = CreateSolidBrush(synth_color(p->fill));
            if (p->text)
                t->fonts[i] = CreateFontW(-p->font,0,0,0,p->weight,0,0,0,DEFAULT_CHARSET,0,0,CLEARTYPE_QUALITY,0,L"Segoe UI");
            if (p->id <= 0) continue;
            DWORD flags = WS_CHILD | WS_VISIBLE;
            const wchar_t *cls = L"BUTTON";
            if (p->id == ID_SYNTH_STATUS) { cls = L"STATIC"; flags |= SS_CENTER | SS_CENTERIMAGE; }
            else if (p->id == ID_SYNTH_NOTE || p->id == ID_SYNTH_PWD) {
                cls = L"EDIT";
                flags |= WS_TABSTOP | ES_AUTOHSCROLL | (p->id == ID_SYNTH_PWD ? ES_PASSWORD : 0);
            } else flags |= WS_TABSTOP | (p->id == ID_SYNTH_CHECK ? BS_AUTOCHECKBOX : BS_PUSHBUTTON);
            HWND child = CreateWindowExW(0, cls, t->labels[p->text], flags, p->x,p->y,p->w,p->h,
                                         hwnd,(HMENU)(uintptr_t)p->id,NULL,NULL);
            if (!child) return -1;
            SendMessageW(child, WM_SETFONT, (WPARAM)t->fonts[i], FALSE);
            if (p->id == ID_SYNTH_STATUS) t->h_status = child;
            if (p->id == ID_SYNTH_PWD) SendMessageW(child, EM_SETPASSWORDCHAR, 0x2022, 0);
            if (p->id == ID_SYNTH_CHECK || p->id == ID_SYNTH_SUBMIT || p->id == ID_SYNTH_CLOSE) {
                SetWindowLongPtrW(child, GWLP_USERDATA, GetWindowLongPtrW(child, GWLP_WNDPROC));
                SetWindowLongPtrW(child, GWLP_WNDPROC, (LONG_PTR)synth_button);
            }
        }
        return 0;
    }
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLOREDIT:
        if (t) for (size_t i=0; i<t->count; ++i) {
            SandboxPart *p = &t->parts[i];
            if (p->id != GetDlgCtrlID((HWND)lp)) continue;
            SetBkColor((HDC)wp, synth_color(p->fill));
            SetTextColor((HDC)wp, synth_color(p->ink));
            return (LRESULT)t->brushes[i];
        }
        break;
    case WM_COMMAND:
        if (HIWORD(wp) != BN_CLICKED || !t) return 0;
        if (LOWORD(wp) == ID_SYNTH_SUBMIT) {
            wchar_t st[64];
            swprintf(st, 64, L"Submitted %ld", InterlockedIncrement(&t->invoke_count));
            SetWindowTextW(t->h_status, st);
        } else if (LOWORD(wp) == ID_SYNTH_CHECK) {
            InterlockedExchange(&t->check_state, SendMessageW((HWND)lp,BM_GETCHECK,0,0) == BST_CHECKED);
        } else if (LOWORD(wp) == ID_SYNTH_CLOSE) PostMessageW(hwnd,WM_CLOSE,0,0);
        return 0;
    case WM_LBUTTONDOWN:
        if (HIWORD(lp) < 74) SendMessageW(hwnd, WM_NCLBUTTONDOWN, HTCAPTION, GetMessagePos());
        return 0;
    case WM_ERASEBKGND: return 1;
    case WM_PRINTCLIENT:
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = wp ? (HDC)wp : BeginPaint(hwnd, &ps);
        int saved = SaveDC(dc);
        SetBkMode(dc, TRANSPARENT);
        for (size_t i=0; i<t->count; ++i) {
            SandboxPart *p = &t->parts[i];
            if (p->id > 0) continue;
            RECT r = {p->x,p->y,p->x+p->w,p->y+p->h};
            synth_rect(dc,r,p->radius,synth_color(p->fill));
            if (p->id < 0 && t->icon) DrawIconEx(dc,p->x,p->y,t->icon,p->w,p->h,0,NULL,DI_NORMAL);
            if (p->text) {
                SelectObject(dc,t->fonts[i]);
                SetTextColor(dc,synth_color(p->ink));
                DrawTextW(dc,t->labels[p->text],-1,&r,DT_SINGLELINE|DT_VCENTER|DT_LEFT);
            }
        }
        RestoreDC(dc,saved);
        if (!wp) EndPaint(hwnd,&ps);
        return 0;
    }
    case WM_CLOSE: DestroyWindow(hwnd); return 0;
    case WM_DESTROY: if (t) t->hwnd = NULL; PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(hwnd,msg,wp,lp);
}

static void synth_release(HaemoSynthTarget *t) {
    if (InterlockedDecrement(&t->refs) == 0) {
        CloseHandle(t->ready_evt);
        free(t);
    }
}

static DWORD WINAPI synth_thread(LPVOID p) {
    HaemoSynthTarget *t = p;
    WNDCLASSEXW wc = { sizeof(wc) };
    wc.lpfnWndProc = synth_proc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.lpszClassName = L"HaemoSynthTargetClass";
    RegisterClassExW(&wc);
    t->hwnd = CreateWindowExW(WS_EX_NOACTIVATE, wc.lpszClassName, L"Haemo Synthetic Target",
                             WS_POPUP | WS_CLIPCHILDREN, 60, 60, t->parts[0].w, t->parts[0].h,
                             NULL, NULL, wc.hInstance, t);
    if (t->hwnd) {
        ShowWindow(t->hwnd, SW_SHOWNOACTIVATE);
        UpdateWindow(t->hwnd);
    }
    SetEvent(t->ready_evt);
    MSG msg;
    if (t->hwnd && InterlockedCompareExchange(&t->closing,0,0)) DestroyWindow(t->hwnd);
    while (t->hwnd && GetMessageW(&msg,NULL,0,0)>0) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    for (size_t i=0; i<t->count; ++i) {
        if (t->fonts[i]) DeleteObject(t->fonts[i]);
        DeleteObject(t->brushes[i]);
    }
    synth_release(t);
    return 0;
}

uint64_t haemo_synth_target_open(const SandboxPart *parts, size_t count, const wchar_t *labels, size_t len) {
    if (!parts || count<2 || count>32 || !labels || !len || len>512 || labels[len-1]) return 0;
    HaemoSynthTarget *t = calloc(1,sizeof(*t));
    if (!t) return 0;
    memcpy(t->parts,parts,count*sizeof(*parts));
    t->count = count;
    memcpy(t->text,labels,len*sizeof(*labels));
    size_t n = 1;
    t->labels[n] = t->text;
    for (size_t i=0; i<len; ++i) if (t->text[i] == L'|') {
        if (n+1 >= 32) { free(t); return 0; }
        t->text[i] = 0;
        t->labels[++n] = &t->text[i+1];
    }
    for (size_t i=0; i<count; ++i) if (parts[i].text > n) { free(t); return 0; }
    t->ready_evt = CreateEventW(NULL,TRUE,FALSE,NULL);
    if (!t->ready_evt) { free(t); return 0; }
    t->refs = 2;
    t->thread = CreateThread(NULL,0,synth_thread,t,0,NULL);
    if (!t->thread) { CloseHandle(t->ready_evt); free(t); return 0; }
    if (WaitForSingleObject(t->ready_evt,2000) != WAIT_OBJECT_0 || !t->hwnd) {
        InterlockedExchange(&t->closing,1);
        if (t->hwnd) PostMessageW(t->hwnd,WM_CLOSE,0,0);
        CloseHandle(t->thread);
        synth_release(t);
        return 0;
    }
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
    synth_release(t);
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

// ---------- Polished Segoe UI Launcher v2: Address Book + Pairing Code + Trusted Peers Manager ----------

#define ID_V2_COPY_ID  6101
#define ID_V2_PEERS    6102
#define ID_V2_SAVE_P   6103
#define ID_V2_DEL_P    6104
#define ID_V2_IP       6105
#define ID_V2_PORT     6106
#define ID_V2_DEV      6107
#define ID_V2_PIN      6108
#define ID_V2_CODEC    6109
#define ID_V2_INPUT    6110
#define ID_V2_AUDIO    6111
#define ID_V2_HOST     6112
#define ID_V2_CONN     6113
#define ID_V2_TRUST_BT 6114

#define ID_TM_LIST     6201
#define ID_TM_FP       6202
#define ID_TM_ACTOR    6203
#define ID_TM_SC_IN    6204
#define ID_TM_SC_WIN   6205
#define ID_TM_SC_CLIP  6206
#define ID_TM_SC_FILE  6207
#define ID_TM_SC_AUD   6208
#define ID_TM_ENROLL   6209
#define ID_TM_REVOKE   6210
#define ID_TM_CLOSE    6211

typedef struct SavedPeerRow {
    char name[64], ip[64], port[16], pin[80], codec[16];
    int  allow_in;
} SavedPeerRow;

typedef struct TrustRow {
    char actor[64], fp[80], scopes[128];
    int  revoked;
} TrustRow;

typedef struct TrustMgrState {
    TrustRow rows[64];
    int      count;
    int32_t  action; // 0=close, 6=enroll, 7=revoke
    char     result[512];
    HFONT    font;
    HWND     h_list, h_fp, h_actor, h_in, h_win, h_clip, h_file, h_aud;
} TrustMgrState;

static void apply_ui_font(HWND h, HFONT f) {
    if (h && f) SendMessageW(h, WM_SETFONT, (WPARAM)f, TRUE);
}

static void set_ctrl_utf8(HWND h, const char *s) {
    wchar_t w[256];
    int n = MultiByteToWideChar(CP_UTF8, 0, s ? s : "", -1, w, 255);
    w[n > 0 ? n - 1 : 0] = 0;
    SetWindowTextW(h, w);
}

static void copy_utf8_to_clipboard(HWND hwnd, const char *s) {
    if (!s || !*s) return;
    if (!OpenClipboard(hwnd)) return;
    EmptyClipboard();
    size_t len = strlen(s) + 1;
    HGLOBAL hm = GlobalAlloc(GMEM_MOVEABLE, len);
    if (hm) {
        void *p = GlobalLock(hm);
        if (p) { memcpy(p, s, len); GlobalUnlock(hm); SetClipboardData(CF_TEXT, hm); }
    }
    CloseClipboard();
}

static LRESULT CALLBACK trust_mgr_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    TrustMgrState *t = (TrustMgrState *)(uintptr_t)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    switch (msg) {
        case WM_CREATE: {
            t = (TrustMgrState *)((CREATESTRUCTW *)lp)->lpCreateParams;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)(uintptr_t)t);
            HWND h;
            h = CreateWindowExW(0, L"STATIC", L"Enrolled Trusted Peers (trust.json):", WS_CHILD | WS_VISIBLE, 14, 12, 340, 20, hwnd, NULL, NULL, NULL); apply_ui_font(h, t->font);
            t->h_list = CreateWindowExW(WS_EX_CLIENTEDGE, L"LISTBOX", NULL, WS_CHILD | WS_VISIBLE | WS_VSCROLL | LBS_NOTIFY | WS_TABSTOP, 14, 34, 550, 120, hwnd, (HMENU)(uintptr_t)ID_TM_LIST, NULL, NULL); apply_ui_font(t->h_list, t->font);
            for (int i = 0; i < t->count; i++) {
                char line[320];
                snprintf(line, sizeof(line), "%s | %.16s... | %s | [%s]", t->rows[i].actor, t->rows[i].fp, t->rows[i].revoked ? "REVOKED" : "ACTIVE", t->rows[i].scopes);
                wchar_t wline[320];
                MultiByteToWideChar(CP_UTF8, 0, line, -1, wline, 319);
                SendMessageW(t->h_list, LB_ADDSTRING, 0, (LPARAM)wline);
            }
            h = CreateWindowExW(0, L"BUTTON", L"Revoke Selected Peer", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | WS_TABSTOP, 14, 160, 175, 28, hwnd, (HMENU)(uintptr_t)ID_TM_REVOKE, NULL, NULL); apply_ui_font(h, t->font);

            h = CreateWindowExW(0, L"STATIC", L"Enroll New Trusted Peer (64-hex SPKI SHA-256):", WS_CHILD | WS_VISIBLE, 14, 200, 380, 20, hwnd, NULL, NULL, NULL); apply_ui_font(h, t->font);
            t->h_fp = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL | WS_TABSTOP, 14, 222, 550, 24, hwnd, (HMENU)(uintptr_t)ID_TM_FP, NULL, NULL); apply_ui_font(t->h_fp, t->font);
            h = CreateWindowExW(0, L"STATIC", L"Peer Label:", WS_CHILD | WS_VISIBLE, 14, 254, 80, 20, hwnd, NULL, NULL, NULL); apply_ui_font(h, t->font);
            t->h_actor = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"my-device", WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL | WS_TABSTOP, 96, 252, 200, 24, hwnd, (HMENU)(uintptr_t)ID_TM_ACTOR, NULL, NULL); apply_ui_font(t->h_actor, t->font);

            h = CreateWindowExW(0, L"STATIC", L"Granted Scopes (connect + view always included):", WS_CHILD | WS_VISIBLE, 14, 284, 380, 20, hwnd, NULL, NULL, NULL); apply_ui_font(h, t->font);
            t->h_in   = CreateWindowExW(0, L"BUTTON", L"Input Control", WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX | WS_TABSTOP, 14, 306, 110, 22, hwnd, (HMENU)(uintptr_t)ID_TM_SC_IN, NULL, NULL); apply_ui_font(t->h_in, t->font);
            t->h_win  = CreateWindowExW(0, L"BUTTON", L"Window/UIA", WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX | WS_TABSTOP, 128, 306, 110, 22, hwnd, (HMENU)(uintptr_t)ID_TM_SC_WIN, NULL, NULL); apply_ui_font(t->h_win, t->font);
            t->h_clip = CreateWindowExW(0, L"BUTTON", L"Clipboard", WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX | WS_TABSTOP, 242, 306, 95, 22, hwnd, (HMENU)(uintptr_t)ID_TM_SC_CLIP, NULL, NULL); apply_ui_font(t->h_clip, t->font);
            t->h_file = CreateWindowExW(0, L"BUTTON", L"File Transfer", WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX | WS_TABSTOP, 342, 306, 110, 22, hwnd, (HMENU)(uintptr_t)ID_TM_SC_FILE, NULL, NULL); apply_ui_font(t->h_file, t->font);
            t->h_aud  = CreateWindowExW(0, L"BUTTON", L"Audio", WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX | WS_TABSTOP, 456, 306, 80, 22, hwnd, (HMENU)(uintptr_t)ID_TM_SC_AUD, NULL, NULL); apply_ui_font(t->h_aud, t->font);

            h = CreateWindowExW(0, L"BUTTON", L"Enroll Peer", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON | WS_TABSTOP, 326, 344, 115, 30, hwnd, (HMENU)(uintptr_t)ID_TM_ENROLL, NULL, NULL); apply_ui_font(h, t->font);
            h = CreateWindowExW(0, L"BUTTON", L"Close", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | WS_TABSTOP, 450, 344, 114, 30, hwnd, (HMENU)(uintptr_t)ID_TM_CLOSE, NULL, NULL); apply_ui_font(h, t->font);
            return 0;
        }
        case WM_COMMAND:
            if (!t) return 0;
            if (LOWORD(wp) == ID_TM_REVOKE) {
                LRESULT sel = SendMessageW(t->h_list, LB_GETCURSEL, 0, 0);
                if (sel >= 0 && sel < t->count) {
                    t->action = 7;
                    snprintf(t->result, sizeof(t->result), "%s", t->rows[sel].fp);
                    DestroyWindow(hwnd);
                }
            } else if (LOWORD(wp) == ID_TM_ENROLL) {
                char fp[80], actor[64], sc[128] = "connect,view";
                get_ctrl_utf8(t->h_fp, fp, sizeof(fp));
                get_ctrl_utf8(t->h_actor, actor, sizeof(actor));
                if (strlen(fp) == 64) {
                    if (SendMessageW(t->h_in, BM_GETCHECK, 0, 0) == BST_CHECKED) strcat(sc, ",input");
                    if (SendMessageW(t->h_win, BM_GETCHECK, 0, 0) == BST_CHECKED) strcat(sc, ",window,inspect,semantic");
                    if (SendMessageW(t->h_clip, BM_GETCHECK, 0, 0) == BST_CHECKED) strcat(sc, ",clipboard");
                    if (SendMessageW(t->h_file, BM_GETCHECK, 0, 0) == BST_CHECKED) strcat(sc, ",file");
                    if (SendMessageW(t->h_aud, BM_GETCHECK, 0, 0) == BST_CHECKED) strcat(sc, ",audio");
                    t->action = 6;
                    snprintf(t->result, sizeof(t->result), "%s|%s|%s", fp, actor[0] ? actor : "owner", sc);
                    DestroyWindow(hwnd);
                } else {
                    MessageBoxW(hwnd, L"Please enter a valid 64-character hex SPKI SHA-256 fingerprint.", L"Haemo Remote", MB_OK | MB_ICONWARNING);
                }
            } else if (LOWORD(wp) == ID_TM_CLOSE) {
                DestroyWindow(hwnd);
            }
            return 0;
        case WM_CLOSE: DestroyWindow(hwnd); return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

typedef struct LauncherV2State {
    int32_t      action;
    char         result[512];
    char         local_fp[80];
    char         pair_code[32];
    SavedPeerRow peers[64];
    int          peer_count;
    TrustRow     trusts[64];
    int          trust_count;
    HFONT        font, font_bold;
    HWND         h_peers, h_ip, h_port, h_dev, h_pin, h_codec, h_inp, h_aud;
} LauncherV2State;

static void parse_peers_lines(LauncherV2State *st, const uint8_t *buf, size_t len) {
    if (!buf || len == 0) return;
    size_t i = 0;
    while (i < len && st->peer_count < 64) {
        size_t s = i;
        while (i < len && buf[i] != '\n') i++;
        char line[320];
        size_t ln = i - s;
        if (ln > sizeof(line) - 1) ln = sizeof(line) - 1;
        memcpy(line, buf + s, ln); line[ln] = 0;
        if (i < len && buf[i] == '\n') i++;
        if (ln < 5) continue;
        SavedPeerRow *r = &st->peers[st->peer_count];
        memset(r, 0, sizeof(*r));
        char *p = line, *f[6] = {0};
        for (int k = 0; k < 6 && p; k++) {
            f[k] = p;
            char *bar = strchr(p, '|');
            if (bar) { *bar = 0; p = bar + 1; } else p = NULL;
        }
        if (f[0] && f[1] && f[2]) {
            strncpy(r->name, f[0], 63);
            strncpy(r->ip, f[1], 63);
            strncpy(r->port, f[2], 15);
            if (f[3]) strncpy(r->pin, f[3], 79);
            strncpy(r->codec, (f[4] && f[4][0]) ? f[4] : "auto", 15);
            r->allow_in = (f[5] && f[5][0] == '1') ? 1 : 0;
            st->peer_count++;
        }
    }
}

static void parse_trust_lines(LauncherV2State *st, const uint8_t *buf, size_t len) {
    if (!buf || len == 0) return;
    size_t i = 0;
    while (i < len && st->trust_count < 64) {
        size_t s = i;
        while (i < len && buf[i] != '\n') i++;
        char line[320];
        size_t ln = i - s;
        if (ln > sizeof(line) - 1) ln = sizeof(line) - 1;
        memcpy(line, buf + s, ln); line[ln] = 0;
        if (i < len && buf[i] == '\n') i++;
        if (ln < 5) continue;
        TrustRow *r = &st->trusts[st->trust_count];
        memset(r, 0, sizeof(*r));
        char *p = line, *f[4] = {0};
        for (int k = 0; k < 4 && p; k++) {
            f[k] = p;
            char *bar = strchr(p, '|');
            if (bar) { *bar = 0; p = bar + 1; } else p = NULL;
        }
        if (f[0] && f[1]) {
            strncpy(r->actor, f[0], 63);
            strncpy(r->fp, f[1], 79);
            r->revoked = (f[2] && f[2][0] == '1') ? 1 : 0;
            if (f[3]) strncpy(r->scopes, f[3], 127);
            st->trust_count++;
        }
    }
}

static const char *codec_from_combo(HWND h) {
    LRESULT idx = SendMessageW(h, CB_GETCURSEL, 0, 0);
    if (idx == 1) return "h264";
    if (idx == 2) return "hrm1";
    return "auto";
}

static LRESULT CALLBACK launcher_v2_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    LauncherV2State *st = (LauncherV2State *)(uintptr_t)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    switch (msg) {
        case WM_CREATE: {
            st = (LauncherV2State *)((CREATESTRUCTW *)lp)->lpCreateParams;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)(uintptr_t)st);
            st->font = CreateFontW(-14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
            st->font_bold = CreateFontW(-15, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
            HWND h;

            // Top Identity Card
            char id_hdr[128];
            snprintf(id_hdr, sizeof(id_hdr), "This Device  |  Check Code: %s  (mTLS 1.3 SPKI SHA-256)", st->pair_code[0] ? st->pair_code : "000-000");
            wchar_t whdr[128]; MultiByteToWideChar(CP_UTF8, 0, id_hdr, -1, whdr, 127);
            h = CreateWindowExW(0, L"STATIC", whdr, WS_CHILD | WS_VISIBLE, 18, 14, 620, 22, hwnd, NULL, NULL, NULL); apply_ui_font(h, st->font_bold);
            wchar_t wfp[128]; MultiByteToWideChar(CP_UTF8, 0, st->local_fp, -1, wfp, 127);
            h = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", wfp, WS_CHILD | WS_VISIBLE | ES_READONLY | ES_AUTOHSCROLL | WS_TABSTOP, 18, 40, 590, 26, hwnd, NULL, NULL, NULL); apply_ui_font(h, st->font);
            h = CreateWindowExW(0, L"BUTTON", L"Copy ID", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | WS_TABSTOP, 616, 39, 108, 28, hwnd, (HMENU)(uintptr_t)ID_V2_COPY_ID, NULL, NULL); apply_ui_font(h, st->font);

            // Left Pane: Saved Computers
            h = CreateWindowExW(0, L"STATIC", L"Saved Computers", WS_CHILD | WS_VISIBLE, 18, 82, 240, 22, hwnd, NULL, NULL, NULL); apply_ui_font(h, st->font_bold);
            st->h_peers = CreateWindowExW(WS_EX_CLIENTEDGE, L"LISTBOX", NULL, WS_CHILD | WS_VISIBLE | WS_VSCROLL | LBS_NOTIFY | WS_TABSTOP, 18, 108, 270, 250, hwnd, (HMENU)(uintptr_t)ID_V2_PEERS, NULL, NULL); apply_ui_font(st->h_peers, st->font);
            for (int i = 0; i < st->peer_count; i++) {
                char row[192];
                snprintf(row, sizeof(row), "%s  (%s:%s) [%s]", st->peers[i].name, st->peers[i].ip, st->peers[i].port, st->peers[i].codec);
                wchar_t wrow[192]; MultiByteToWideChar(CP_UTF8, 0, row, -1, wrow, 191);
                SendMessageW(st->h_peers, LB_ADDSTRING, 0, (LPARAM)wrow);
            }
            h = CreateWindowExW(0, L"BUTTON", L"Save Current", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | WS_TABSTOP, 18, 366, 130, 30, hwnd, (HMENU)(uintptr_t)ID_V2_SAVE_P, NULL, NULL); apply_ui_font(h, st->font);
            h = CreateWindowExW(0, L"BUTTON", L"Delete Saved", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | WS_TABSTOP, 158, 366, 130, 30, hwnd, (HMENU)(uintptr_t)ID_V2_DEL_P, NULL, NULL); apply_ui_font(h, st->font);

            // Right Pane: Connect / Host Controls
            h = CreateWindowExW(0, L"STATIC", L"Session Target", WS_CHILD | WS_VISIBLE, 312, 82, 240, 22, hwnd, NULL, NULL, NULL); apply_ui_font(h, st->font_bold);
            h = CreateWindowExW(0, L"STATIC", L"IPv4 (Loopback / Tailscale / LAN):", WS_CHILD | WS_VISIBLE, 312, 112, 220, 20, hwnd, NULL, NULL, NULL); apply_ui_font(h, st->font);
            st->h_ip = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"127.0.0.1", WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL | WS_TABSTOP, 312, 134, 290, 26, hwnd, (HMENU)(uintptr_t)ID_V2_IP, NULL, NULL); apply_ui_font(st->h_ip, st->font);
            h = CreateWindowExW(0, L"STATIC", L"Port:", WS_CHILD | WS_VISIBLE, 612, 112, 60, 20, hwnd, NULL, NULL, NULL); apply_ui_font(h, st->font);
            st->h_port = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"7443", WS_CHILD | WS_VISIBLE | ES_NUMBER | WS_TABSTOP, 612, 134, 112, 26, hwnd, (HMENU)(uintptr_t)ID_V2_PORT, NULL, NULL); apply_ui_font(st->h_port, st->font);

            h = CreateWindowExW(0, L"STATIC", L"Device Name:", WS_CHILD | WS_VISIBLE, 312, 168, 120, 20, hwnd, NULL, NULL, NULL); apply_ui_font(h, st->font);
            st->h_dev = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"local-host", WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL | WS_TABSTOP, 312, 190, 200, 26, hwnd, (HMENU)(uintptr_t)ID_V2_DEV, NULL, NULL); apply_ui_font(st->h_dev, st->font);
            h = CreateWindowExW(0, L"STATIC", L"Video Codec:", WS_CHILD | WS_VISIBLE, 522, 168, 120, 20, hwnd, NULL, NULL, NULL); apply_ui_font(h, st->font);
            st->h_codec = CreateWindowExW(0, L"COMBOBOX", NULL, WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_TABSTOP, 522, 190, 202, 120, hwnd, (HMENU)(uintptr_t)ID_V2_CODEC, NULL, NULL); apply_ui_font(st->h_codec, st->font);
            SendMessageW(st->h_codec, CB_ADDSTRING, 0, (LPARAM)L"Hybrid Auto (Recommended)");
            SendMessageW(st->h_codec, CB_ADDSTRING, 0, (LPARAM)L"GPU H.264 (Low Bandwidth)");
            SendMessageW(st->h_codec, CB_ADDSTRING, 0, (LPARAM)L"Lossless HRM1 Tiles");
            SendMessageW(st->h_codec, CB_SETCURSEL, 0, 0);

            h = CreateWindowExW(0, L"STATIC", L"Host SPKI Pin (64-hex, recommended for remote peers):", WS_CHILD | WS_VISIBLE, 312, 224, 400, 20, hwnd, NULL, NULL, NULL); apply_ui_font(h, st->font);
            st->h_pin = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL | WS_TABSTOP, 312, 246, 412, 26, hwnd, (HMENU)(uintptr_t)ID_V2_PIN, NULL, NULL); apply_ui_font(st->h_pin, st->font);

            st->h_inp = CreateWindowExW(0, L"BUTTON", L"Request Remote Control (default: View-Only)", WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX | WS_TABSTOP, 312, 282, 412, 22, hwnd, (HMENU)(uintptr_t)ID_V2_INPUT, NULL, NULL); apply_ui_font(st->h_inp, st->font);
            st->h_aud = CreateWindowExW(0, L"BUTTON", L"Enable Remote Audio Stream (WASAPI Loopback)", WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX | WS_TABSTOP, 312, 308, 412, 22, hwnd, (HMENU)(uintptr_t)ID_V2_AUDIO, NULL, NULL); apply_ui_font(st->h_aud, st->font);

            h = CreateWindowExW(0, L"BUTTON", L"Connect Viewer", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON | WS_TABSTOP, 312, 344, 200, 36, hwnd, (HMENU)(uintptr_t)ID_V2_CONN, NULL, NULL); apply_ui_font(h, st->font_bold);
            h = CreateWindowExW(0, L"BUTTON", L"Start Hosting (Attended)", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | WS_TABSTOP, 524, 344, 200, 36, hwnd, (HMENU)(uintptr_t)ID_V2_HOST, NULL, NULL); apply_ui_font(h, st->font);

            h = CreateWindowExW(0, L"BUTTON", L"Manage Trusted Peers (Enroll / Revoke)...", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | WS_TABSTOP, 312, 390, 412, 30, hwnd, (HMENU)(uintptr_t)ID_V2_TRUST_BT, NULL, NULL); apply_ui_font(h, st->font);
            return 0;
        }
        case WM_COMMAND:
            if (!st) return 0;
            if (LOWORD(wp) == ID_V2_COPY_ID) {
                copy_utf8_to_clipboard(hwnd, st->local_fp);
            } else if (LOWORD(wp) == ID_V2_PEERS && (HIWORD(wp) == LBN_SELCHANGE || HIWORD(wp) == LBN_DBLCLK)) {
                LRESULT sel = SendMessageW(st->h_peers, LB_GETCURSEL, 0, 0);
                if (sel >= 0 && sel < st->peer_count) {
                    SavedPeerRow *r = &st->peers[sel];
                    set_ctrl_utf8(st->h_ip, r->ip);
                    set_ctrl_utf8(st->h_port, r->port);
                    set_ctrl_utf8(st->h_dev, r->name);
                    set_ctrl_utf8(st->h_pin, r->pin);
                    int ci = strcmp(r->codec, "h264") == 0 ? 1 : (strcmp(r->codec, "hrm1") == 0 ? 2 : 0);
                    SendMessageW(st->h_codec, CB_SETCURSEL, ci, 0);
                    SendMessageW(st->h_inp, BM_SETCHECK, r->allow_in ? BST_CHECKED : BST_UNCHECKED, 0);
                    if (HIWORD(wp) == LBN_DBLCLK) PostMessageW(hwnd, WM_COMMAND, ID_V2_CONN, 0);
                }
            } else if (LOWORD(wp) == ID_V2_SAVE_P) {
                char ip[64], port[16], dev[64], pin[80];
                get_ctrl_utf8(st->h_ip, ip, sizeof(ip));
                get_ctrl_utf8(st->h_port, port, sizeof(port));
                get_ctrl_utf8(st->h_dev, dev, sizeof(dev));
                get_ctrl_utf8(st->h_pin, pin, sizeof(pin));
                int want_in = (SendMessageW(st->h_inp, BM_GETCHECK, 0, 0) == BST_CHECKED) ? 1 : 0;
                st->action = 4;
                snprintf(st->result, sizeof(st->result), "%s|%s|%s|%s|%s|%d", dev, ip, port, pin, codec_from_combo(st->h_codec), want_in);
                DestroyWindow(hwnd);
            } else if (LOWORD(wp) == ID_V2_DEL_P) {
                LRESULT sel = SendMessageW(st->h_peers, LB_GETCURSEL, 0, 0);
                if (sel >= 0 && sel < st->peer_count) {
                    st->action = 5;
                    snprintf(st->result, sizeof(st->result), "%s", st->peers[sel].name);
                    DestroyWindow(hwnd);
                }
            } else if (LOWORD(wp) == ID_V2_TRUST_BT) {
                TrustMgrState tm; memset(&tm, 0, sizeof(tm));
                tm.font = st->font;
                tm.count = st->trust_count;
                memcpy(tm.rows, st->trusts, sizeof(tm.rows));
                WNDCLASSEXW wc = { sizeof(wc) };
                wc.lpfnWndProc = trust_mgr_proc;
                wc.hInstance = GetModuleHandleW(NULL);
                wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
                wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
                wc.lpszClassName = L"HaemoTrustMgrClass";
                RegisterClassExW(&wc);
                HWND tw = CreateWindowExW(WS_EX_TOPMOST, wc.lpszClassName, L"Haemo Remote — Trusted Peers",
                                          WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_VISIBLE,
                                          CW_USEDEFAULT, CW_USEDEFAULT, 594, 424, hwnd, NULL, wc.hInstance, &tm);
                if (tw) {
                    MSG m;
                    while (IsWindow(tw) && GetMessageW(&m, NULL, 0, 0) > 0) {
                        if (!IsDialogMessageW(tw, &m)) { TranslateMessage(&m); DispatchMessageW(&m); }
                    }
                    if (tm.action == 6 || tm.action == 7) {
                        st->action = tm.action;
                        strncpy(st->result, tm.result, sizeof(st->result) - 1);
                        DestroyWindow(hwnd);
                    }
                }
            } else if (LOWORD(wp) == ID_V2_HOST || LOWORD(wp) == ID_V2_CONN) {
                char ip[64], port[16], dev[64], pin[80];
                get_ctrl_utf8(st->h_ip, ip, sizeof(ip));
                get_ctrl_utf8(st->h_port, port, sizeof(port));
                get_ctrl_utf8(st->h_dev, dev, sizeof(dev));
                get_ctrl_utf8(st->h_pin, pin, sizeof(pin));
                int want_in = (SendMessageW(st->h_inp, BM_GETCHECK, 0, 0) == BST_CHECKED) ? 1 : 0;
                int want_aud = (SendMessageW(st->h_aud, BM_GETCHECK, 0, 0) == BST_CHECKED) ? 1 : 0;
                st->action = (LOWORD(wp) == ID_V2_HOST) ? 1 : (want_in ? 3 : 2);
                snprintf(st->result, sizeof(st->result), "%s|%s|%s|%s|%s|%d", ip, port, dev, pin, codec_from_combo(st->h_codec), want_aud);
                DestroyWindow(hwnd);
            }
            return 0;
        case WM_CLOSE: DestroyWindow(hwnd); return 0;
        case WM_DESTROY:
            if (st && st->font) DeleteObject(st->font);
            if (st && st->font_bold) DeleteObject(st->font_bold);
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

int32_t haemo_ui_launcher_v2(const uint8_t *local_fp, size_t fp_len,
                             const uint8_t *pair_code, size_t pc_len,
                             const uint8_t *peers_lines, size_t pl_len,
                             const uint8_t *trust_lines, size_t tl_len,
                             uint8_t *out_cfg, size_t out_cap) {
    LauncherV2State st; memset(&st, 0, sizeof(st));
    size_t n = fp_len < 64 ? fp_len : 64;
    if (local_fp && n > 0) memcpy(st.local_fp, local_fp, n);
    size_t pn = pc_len < 31 ? pc_len : 31;
    if (pair_code && pn > 0) memcpy(st.pair_code, pair_code, pn);
    parse_peers_lines(&st, peers_lines, pl_len);
    parse_trust_lines(&st, trust_lines, tl_len);

    WNDCLASSEXW wc = { sizeof(wc) };
    wc.lpfnWndProc = launcher_v2_proc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    wc.lpszClassName = L"HaemoLauncherV2Class";
    RegisterClassExW(&wc);

    HWND hwnd = CreateWindowExW(0, wc.lpszClassName, L"Haemo Remote — Blood-Native Remote Desktop",
                                WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_VISIBLE,
                                CW_USEDEFAULT, CW_USEDEFAULT, 756, 474, NULL, NULL, wc.hInstance, &st);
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

// ---------- Visible Local Owner Mesh Enrollment Dialog (Segoe UI, Clear Device/Scope/Expiry Consent) ----------

#define ID_ME_ACTOR   6101
#define ID_ME_FP      6102
#define ID_ME_FSROOT  6103
#define ID_ME_CUAWIN  6104
#define ID_ME_HOURS   6105
#define ID_ME_DEPTH   6106
#define ID_ME_CHK_FS  6107
#define ID_ME_CHK_RES 6108
#define ID_ME_CHK_CMP 6109
#define ID_ME_CHK_AGT 6110
#define ID_ME_CHK_CUA 6111
#define ID_ME_CHK_JEA 6112
#define ID_ME_OK      6120
#define ID_ME_CANCEL  6121

typedef struct MeshEnrollState {
    wchar_t dev[64];
    wchar_t lfp[80];
    wchar_t actor[64];
    wchar_t pfp[80];
    wchar_t fsroot[260];
    wchar_t cuawin[128];
    HFONT   font;
    HWND    h_actor, h_fp, h_fs, h_cua, h_hrs, h_dep;
    HWND    c_fs, c_res, c_cmp, c_agt, c_cua, c_jea;
    int     approved;
    char    result[1024];
} MeshEnrollState;

static void me_utf8_to_w(const uint8_t *s, size_t n, wchar_t *dst, int cap) {
    if (!s || n == 0 || cap <= 1) { if (cap > 0) dst[0] = 0; return; }
    int r = MultiByteToWideChar(CP_UTF8, 0, (const char *)s, (int)n, dst, cap - 1);
    dst[r > 0 ? r : 0] = 0;
}

static void me_get_u8(HWND h, char *out, int cap) {
    wchar_t w[260] = {0};
    GetWindowTextW(h, w, 259);
    int r = WideCharToMultiByte(CP_UTF8, 0, w, -1, out, cap - 1, NULL, NULL);
    out[r > 0 ? r - 1 : 0] = 0;
}

static LRESULT CALLBACK mesh_enroll_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    MeshEnrollState *st = (MeshEnrollState *)(uintptr_t)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    switch (msg) {
        case WM_CREATE: {
            st = (MeshEnrollState *)((CREATESTRUCTW *)lp)->lpCreateParams;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)(uintptr_t)st);
            st->font = CreateFontW(-14, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
            wchar_t hdr[256];
            _snwprintf(hdr, 255, L"Local Device: %s   |   Mode: owner_agent_mesh (separate from attended support)\nLocal SPKI: %.24s...", st->dev, st->lfp);
            HWND h0 = CreateWindowExW(0, L"STATIC", hdr, WS_CHILD | WS_VISIBLE, 16, 12, 580, 38, hwnd, NULL, NULL, NULL);
            SendMessageW(h0, WM_SETFONT, (WPARAM)st->font, TRUE);

            HWND l1 = CreateWindowExW(0, L"STATIC", L"Authorized Lead Actor:", WS_CHILD | WS_VISIBLE, 16, 58, 160, 22, hwnd, NULL, NULL, NULL);
            st->h_actor = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", st->actor, WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL | WS_TABSTOP, 180, 56, 416, 24, hwnd, (HMENU)ID_ME_ACTOR, NULL, NULL);
            HWND l2 = CreateWindowExW(0, L"STATIC", L"Lead SPKI SHA-256 Pin:", WS_CHILD | WS_VISIBLE, 16, 88, 160, 22, hwnd, NULL, NULL, NULL);
            st->h_fp = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", st->pfp, WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL | WS_TABSTOP, 180, 86, 416, 24, hwnd, (HMENU)ID_ME_FP, NULL, NULL);
            HWND l3 = CreateWindowExW(0, L"STATIC", L"Confined FS/Compute Root:", WS_CHILD | WS_VISIBLE, 16, 118, 160, 22, hwnd, NULL, NULL, NULL);
            st->h_fs = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", st->fsroot, WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL | WS_TABSTOP, 180, 116, 416, 24, hwnd, (HMENU)ID_ME_FSROOT, NULL, NULL);
            HWND l4 = CreateWindowExW(0, L"STATIC", L"Permitted CUA Window:", WS_CHILD | WS_VISIBLE, 16, 148, 160, 22, hwnd, NULL, NULL, NULL);
            st->h_cua = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", st->cuawin, WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL | WS_TABSTOP, 180, 146, 416, 24, hwnd, (HMENU)ID_ME_CUAWIN, NULL, NULL);
            HWND l5 = CreateWindowExW(0, L"STATIC", L"Expiry (hours) / Max Depth:", WS_CHILD | WS_VISIBLE, 16, 178, 160, 22, hwnd, NULL, NULL, NULL);
            st->h_hrs = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"24", WS_CHILD | WS_VISIBLE | WS_TABSTOP, 180, 176, 80, 24, hwnd, (HMENU)ID_ME_HOURS, NULL, NULL);
            st->h_dep = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"2", WS_CHILD | WS_VISIBLE | WS_TABSTOP, 276, 176, 60, 24, hwnd, (HMENU)ID_ME_DEPTH, NULL, NULL);

            st->c_fs  = CreateWindowExW(0, L"BUTTON", L"fs (list, stat, read, write, patch, digest under root)", WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX | WS_TABSTOP, 16, 214, 570, 22, hwnd, (HMENU)ID_ME_CHK_FS, NULL, NULL);
            st->c_res = CreateWindowExW(0, L"BUTTON", L"resource (live CPU/RAM/disk/WinBlood sample & bounded reserve)", WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX | WS_TABSTOP, 16, 238, 570, 22, hwnd, (HMENU)ID_ME_CHK_RES, NULL, NULL);
            st->c_cmp = CreateWindowExW(0, L"BUTTON", L"compute (non-destructive workspace-hash / veins-stats / blood check)", WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX | WS_TABSTOP, 16, 262, 570, 22, hwnd, (HMENU)ID_ME_CHK_CMP, NULL, NULL);
            st->c_agt = CreateWindowExW(0, L"BUTTON", L"agent (native harness & read-only codex/opencode version probes)", WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX | WS_TABSTOP, 16, 286, 570, 22, hwnd, (HMENU)ID_ME_CHK_AGT, NULL, NULL);
            st->c_cua = CreateWindowExW(0, L"BUTTON", L"cua (background-first UIA & screenshot for permitted window only)", WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX | WS_TABSTOP, 16, 310, 570, 22, hwnd, (HMENU)ID_ME_CHK_CUA, NULL, NULL);
            st->c_jea = CreateWindowExW(0, L"BUTTON", L"admin_jea (read-only status/winget.list; privileged verbs still require separate UAC service)", WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX | WS_TABSTOP, 16, 334, 580, 22, hwnd, (HMENU)ID_ME_CHK_JEA, NULL, NULL);
            SendMessageW(st->c_fs, BM_SETCHECK, BST_CHECKED, 0);
            SendMessageW(st->c_res, BM_SETCHECK, BST_CHECKED, 0);
            SendMessageW(st->c_cmp, BM_SETCHECK, BST_CHECKED, 0);
            SendMessageW(st->c_agt, BM_SETCHECK, BST_CHECKED, 0);
            SendMessageW(st->c_cua, BM_SETCHECK, BST_CHECKED, 0);
            // admin_jea intentionally UNCHECKED by default!

            HWND b_ok = CreateWindowExW(0, L"BUTTON", L"Approve & Save Local Policy", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON | WS_TABSTOP, 290, 372, 200, 32, hwnd, (HMENU)ID_ME_OK, NULL, NULL);
            HWND b_ca = CreateWindowExW(0, L"BUTTON", L"Cancel", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | WS_TABSTOP, 502, 372, 94, 32, hwnd, (HMENU)ID_ME_CANCEL, NULL, NULL);
            HWND ws[] = { l1, st->h_actor, l2, st->h_fp, l3, st->h_fs, l4, st->h_cua, l5, st->h_hrs, st->h_dep, st->c_fs, st->c_res, st->c_cmp, st->c_agt, st->c_cua, st->c_jea, b_ok, b_ca };
            for (size_t i = 0; i < sizeof(ws) / sizeof(ws[0]); i++) SendMessageW(ws[i], WM_SETFONT, (WPARAM)st->font, TRUE);
            return 0;
        }
        case WM_COMMAND: {
            int cid = LOWORD(wp);
            if (cid == ID_ME_OK && st) {
                char act[64], fp[80], fsr[260], cuaw[128], hrs[16], dep[16];
                me_get_u8(st->h_actor, act, sizeof(act));
                me_get_u8(st->h_fp, fp, sizeof(fp));
                me_get_u8(st->h_fs, fsr, sizeof(fsr));
                me_get_u8(st->h_cua, cuaw, sizeof(cuaw));
                me_get_u8(st->h_hrs, hrs, sizeof(hrs));
                me_get_u8(st->h_dep, dep, sizeof(dep));
                int f_fs  = (SendMessageW(st->c_fs, BM_GETCHECK, 0, 0) == BST_CHECKED) ? 1 : 0;
                int f_res = (SendMessageW(st->c_res, BM_GETCHECK, 0, 0) == BST_CHECKED) ? 1 : 0;
                int f_cmp = (SendMessageW(st->c_cmp, BM_GETCHECK, 0, 0) == BST_CHECKED) ? 1 : 0;
                int f_agt = (SendMessageW(st->c_agt, BM_GETCHECK, 0, 0) == BST_CHECKED) ? 1 : 0;
                int f_cua = (SendMessageW(st->c_cua, BM_GETCHECK, 0, 0) == BST_CHECKED) ? 1 : 0;
                int f_jea = (SendMessageW(st->c_jea, BM_GETCHECK, 0, 0) == BST_CHECKED) ? 1 : 0;
                snprintf(st->result, sizeof(st->result), "%s|%s|%s|%s|%s|%s|%d%d%d%d%d%d",
                         act, fp, fsr, cuaw, hrs, dep, f_fs, f_res, f_cmp, f_agt, f_cua, f_jea);
                st->approved = 1;
                DestroyWindow(hwnd);
                return 0;
            }
            if (cid == ID_ME_CANCEL) { DestroyWindow(hwnd); return 0; }
            break;
        }
        case WM_DESTROY:
            if (st && st->font) { DeleteObject(st->font); st->font = NULL; }
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

int32_t haemo_ui_mesh_enroll_dialog(const uint8_t *dev, size_t dev_len,
                                    const uint8_t *lfp, size_t lfp_len,
                                    const uint8_t *actor, size_t actor_len,
                                    const uint8_t *pfp, size_t pfp_len,
                                    const uint8_t *fsroot, size_t fs_len,
                                    const uint8_t *cuawin, size_t cua_len,
                                    uint8_t *out_cfg, size_t out_cap) {
    MeshEnrollState st; memset(&st, 0, sizeof(st));
    me_utf8_to_w(dev, dev_len, st.dev, 64);
    me_utf8_to_w(lfp, lfp_len, st.lfp, 80);
    me_utf8_to_w(actor, actor_len, st.actor, 64);
    me_utf8_to_w(pfp, pfp_len, st.pfp, 80);
    me_utf8_to_w(fsroot, fs_len, st.fsroot, 260);
    me_utf8_to_w(cuawin, cua_len, st.cuawin, 128);

    WNDCLASSEXW wc = { sizeof(wc) };
    wc.lpfnWndProc = mesh_enroll_proc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    wc.lpszClassName = L"HaemoMeshEnrollClass";
    RegisterClassExW(&wc);

    HWND hwnd = CreateWindowExW(WS_EX_TOPMOST, wc.lpszClassName, L"Haemo Mesh — Local Owner Authorization",
                                WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_VISIBLE,
                                CW_USEDEFAULT, CW_USEDEFAULT, 624, 452, NULL, NULL, wc.hInstance, &st);
    if (!hwnd) return 0;
    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        if (!IsDialogMessageW(hwnd, &msg)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    }
    if (st.approved && out_cfg && out_cap > 0) {
        size_t n = strlen(st.result);
        if (n > out_cap) n = out_cap;
        memcpy(out_cfg, st.result, n);
    }
    return st.approved;
}
