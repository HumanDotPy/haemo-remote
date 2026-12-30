// Haemo Dev Runner — Minimal Win32 Child Process & Accessible One-Click Activation/Status UI Shim
// Strictly unavoidable C glue: Win32 WNDPROC GUI window pump + CreateProcessW owned child handle.
// Never spawns arbitrary commands; manages only the exact staged/active haemo.exe child handle.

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

// Return directory containing this executable (UTF-8, no trailing slash)
int32_t runner_exe_dir(uint8_t *out, size_t out_cap) {
    if (!out || out_cap < 8) return -1;
    wchar_t wpath[MAX_PATH];
    DWORD n = GetModuleFileNameW(NULL, wpath, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return -2;
    wchar_t *slash = wcsrchr(wpath, L'\\');
    if (slash) *slash = 0;
    int u = WideCharToMultiByte(CP_UTF8, 0, wpath, -1, (char *)out, (int)out_cap, NULL, NULL);
    return (u > 1) ? (u - 1) : -3;
}

static wchar_t *utf8_to_wide_alloc(const uint8_t *s, size_t len) {
    int need = MultiByteToWideChar(CP_UTF8, 0, (const char *)s, (int)len, NULL, 0);
    if (need <= 0) return NULL;
    wchar_t *w = (wchar_t *)calloc((size_t)need + 1, sizeof(wchar_t));
    if (!w) return NULL;
    MultiByteToWideChar(CP_UTF8, 0, (const char *)s, (int)len, w, need);
    w[need] = 0;
    return w;
}

// Run a bounded smoke-test executable with exact command line and wait up to timeout_ms.
// Returns child exit code (0 on success), or <0 on timeout/spawn failure.
int32_t runner_proc_run_wait(const uint8_t *cmdline, size_t cmd_len, uint32_t timeout_ms) {
    if (!cmdline || cmd_len == 0) return -1;
    wchar_t *wcmd = utf8_to_wide_alloc(cmdline, cmd_len);
    if (!wcmd) return -2;
    STARTUPINFOW si; PROCESS_INFORMATION pi;
    memset(&si, 0, sizeof(si)); memset(&pi, 0, sizeof(pi));
    si.cb = sizeof(si);
    BOOL ok = CreateProcessW(NULL, wcmd, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi);
    free(wcmd);
    if (!ok) return -3;
    DWORD wr = WaitForSingleObject(pi.hProcess, timeout_ms ? timeout_ms : 5000);
    int32_t code = -4;
    if (wr == WAIT_OBJECT_0) {
        DWORD ec = 1;
        if (GetExitCodeProcess(pi.hProcess, &ec)) code = (int32_t)ec;
    } else {
        TerminateProcess(pi.hProcess, 1);
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return code;
}

typedef struct RunnerChild {
    HANDLE hProcess;
    DWORD  pid;
} RunnerChild;

// Spawn owned Haemo child process (strictly tracked by HANDLE so only this child is ever stopped!)
uint64_t runner_proc_spawn(const uint8_t *cmdline, size_t cmd_len, const uint8_t *workdir, size_t wd_len) {
    if (!cmdline || cmd_len == 0) return 0;
    wchar_t *wcmd = utf8_to_wide_alloc(cmdline, cmd_len);
    if (!wcmd) return 0;
    wchar_t *wwd = (workdir && wd_len > 0) ? utf8_to_wide_alloc(workdir, wd_len) : NULL;
    STARTUPINFOW si; PROCESS_INFORMATION pi;
    memset(&si, 0, sizeof(si)); memset(&pi, 0, sizeof(pi));
    si.cb = sizeof(si);
    BOOL ok = CreateProcessW(NULL, wcmd, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, wwd, &si, &pi);
    free(wcmd);
    if (wwd) free(wwd);
    if (!ok) return 0;
    CloseHandle(pi.hThread);
    RunnerChild *ch = (RunnerChild *)calloc(1, sizeof(RunnerChild));
    ch->hProcess = pi.hProcess;
    ch->pid = pi.dwProcessId;
    return (uint64_t)(uintptr_t)ch;
}

int32_t runner_proc_is_alive(uint64_t h) {
    RunnerChild *ch = (RunnerChild *)(uintptr_t)h;
    if (!ch || !ch->hProcess) return 0;
    return (WaitForSingleObject(ch->hProcess, 0) == WAIT_TIMEOUT) ? 1 : 0;
}

uint32_t runner_proc_pid(uint64_t h) {
    RunnerChild *ch = (RunnerChild *)(uintptr_t)h;
    return ch ? (uint32_t)ch->pid : 0;
}

void runner_proc_kill(uint64_t h) {
    RunnerChild *ch = (RunnerChild *)(uintptr_t)h;
    if (!ch) return;
    if (ch->hProcess) {
        TerminateProcess(ch->hProcess, 0);
        WaitForSingleObject(ch->hProcess, 3000);
        CloseHandle(ch->hProcess);
    }
    free(ch);
}

// ---------- Accessible One-Click Activation Dialog ----------
#define ID_R_IP     7001
#define ID_R_PORT   7002
#define ID_R_HPORT  7003
#define ID_R_DEV    7004
#define ID_R_PUB    7005
#define ID_R_ACT    7006
#define ID_R_CANCEL 7007

typedef struct ActDlgState {
    int32_t accepted;
    char runner_fp[80];
    char def_ip[64];
    char def_pub[80];
    char result[512];
    HWND h_ip, h_port, h_hport, h_dev, h_pub;
} ActDlgState;

static void read_edit_utf8(HWND h, char *out, size_t cap) {
    wchar_t w[256];
    int n = GetWindowTextW(h, w, 255);
    w[n > 0 ? n : 0] = 0;
    int u = WideCharToMultiByte(CP_UTF8, 0, w, -1, out, (int)cap - 1, NULL, NULL);
    if (u <= 0) out[0] = 0; else out[cap - 1] = 0;
}

static LRESULT CALLBACK act_dlg_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    ActDlgState *st = (ActDlgState *)(uintptr_t)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    switch (msg) {
        case WM_CREATE: {
            st = (ActDlgState *)((CREATESTRUCTW *)lp)->lpCreateParams;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)(uintptr_t)st);
            wchar_t wfp[128], wip[64], wpub[128];
            MultiByteToWideChar(CP_UTF8, 0, st->runner_fp, -1, wfp, 127);
            MultiByteToWideChar(CP_UTF8, 0, st->def_ip, -1, wip, 63);
            MultiByteToWideChar(CP_UTF8, 0, st->def_pub, -1, wpub, 127);

            CreateWindowExW(0, L"STATIC", L"This Runner's SPKI SHA-256 (for deployer --pin):", WS_CHILD | WS_VISIBLE,
                            16, 12, 460, 18, hwnd, NULL, NULL, NULL);
            CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", wfp, WS_CHILD | WS_VISIBLE | ES_READONLY | ES_AUTOHSCROLL | WS_TABSTOP,
                            16, 32, 480, 24, hwnd, NULL, NULL, NULL);

            CreateWindowExW(0, L"STATIC", L"Trusted Publisher SPKI SHA-256 (zerorequiem):", WS_CHILD | WS_VISIBLE,
                            16, 64, 460, 18, hwnd, NULL, NULL, NULL);
            st->h_pub = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", wpub, WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL | WS_TABSTOP,
                            16, 84, 480, 24, hwnd, (HMENU)(uintptr_t)ID_R_PUB, NULL, NULL);

            CreateWindowExW(0, L"STATIC", L"Bind IPv4 (Tailscale/Loopback):", WS_CHILD | WS_VISIBLE,
                            16, 118, 210, 18, hwnd, NULL, NULL, NULL);
            st->h_ip = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", wip, WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL | WS_TABSTOP,
                            230, 116, 140, 24, hwnd, (HMENU)(uintptr_t)ID_R_IP, NULL, NULL);

            CreateWindowExW(0, L"STATIC", L"Device:", WS_CHILD | WS_VISIBLE,
                            380, 118, 50, 18, hwnd, NULL, NULL, NULL);
            st->h_dev = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"raider", WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL | WS_TABSTOP,
                            434, 116, 62, 24, hwnd, (HMENU)(uintptr_t)ID_R_DEV, NULL, NULL);

            CreateWindowExW(0, L"STATIC", L"Runner Port:", WS_CHILD | WS_VISIBLE,
                            16, 150, 100, 18, hwnd, NULL, NULL, NULL);
            st->h_port = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"7444", WS_CHILD | WS_VISIBLE | ES_NUMBER | WS_TABSTOP,
                            120, 148, 80, 24, hwnd, (HMENU)(uintptr_t)ID_R_PORT, NULL, NULL);

            CreateWindowExW(0, L"STATIC", L"Haemo Host Port:", WS_CHILD | WS_VISIBLE,
                            230, 150, 120, 18, hwnd, NULL, NULL, NULL);
            st->h_hport = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"7443", WS_CHILD | WS_VISIBLE | ES_NUMBER | WS_TABSTOP,
                            356, 148, 80, 24, hwnd, (HMENU)(uintptr_t)ID_R_HPORT, NULL, NULL);

            CreateWindowExW(0, L"STATIC", L"Standard-user only. No startup persistence. Accepts only signed haemo-test updates.",
                            WS_CHILD | WS_VISIBLE, 16, 184, 480, 20, hwnd, NULL, NULL, NULL);

            CreateWindowExW(0, L"BUTTON", L"Activate Runner & Start Haemo",
                            WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON | WS_TABSTOP,
                            16, 214, 280, 34, hwnd, (HMENU)(uintptr_t)ID_R_ACT, NULL, NULL);
            CreateWindowExW(0, L"BUTTON", L"Cancel",
                            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | WS_TABSTOP,
                            316, 214, 180, 34, hwnd, (HMENU)(uintptr_t)ID_R_CANCEL, NULL, NULL);
            return 0;
        }
        case WM_COMMAND:
            if (st && LOWORD(wp) == ID_R_ACT) {
                char ip[64], port[16], hport[16], dev[64], pub[80];
                read_edit_utf8(st->h_ip, ip, sizeof(ip));
                read_edit_utf8(st->h_port, port, sizeof(port));
                read_edit_utf8(st->h_hport, hport, sizeof(hport));
                read_edit_utf8(st->h_dev, dev, sizeof(dev));
                read_edit_utf8(st->h_pub, pub, sizeof(pub));
                snprintf(st->result, sizeof(st->result), "%s|%s|%s|%s|%s", ip, port, hport, dev, pub);
                st->accepted = 1;
                DestroyWindow(hwnd);
            } else if (LOWORD(wp) == ID_R_CANCEL) {
                DestroyWindow(hwnd);
            }
            return 0;
        case WM_CLOSE: DestroyWindow(hwnd); return 0;
        case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

int32_t runner_ui_activate_dialog(const uint8_t *rfp, size_t rfp_len,
                                  const uint8_t *def_ip, size_t ip_len,
                                  const uint8_t *def_pub, size_t pub_len,
                                  uint8_t *out_cfg, size_t out_cap) {
    ActDlgState st; memset(&st, 0, sizeof(st));
    if (rfp && rfp_len > 0) memcpy(st.runner_fp, rfp, rfp_len < 64 ? rfp_len : 64);
    if (def_ip && ip_len > 0) memcpy(st.def_ip, def_ip, ip_len < 60 ? ip_len : 60);
    if (def_pub && pub_len > 0) memcpy(st.def_pub, def_pub, pub_len < 64 ? pub_len : 64);

    WNDCLASSEXW wc = { sizeof(wc) };
    wc.lpfnWndProc = act_dlg_proc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    wc.lpszClassName = L"HaemoRunnerActClass";
    RegisterClassExW(&wc);

    HWND hwnd = CreateWindowExW(0, wc.lpszClassName, L"Haemo Dev Runner — One-Click Activation",
                                WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_VISIBLE,
                                CW_USEDEFAULT, CW_USEDEFAULT, 530, 300, NULL, NULL, wc.hInstance, &st);
    if (!hwnd) return 0;
    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        if (!IsDialogMessageW(hwnd, &msg)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    }
    if (st.accepted && out_cfg && out_cap > 0) {
        size_t rl = strlen(st.result);
        if (rl > out_cap) rl = out_cap;
        memcpy(out_cfg, st.result, rl);
    }
    return st.accepted;
}

// ---------- Always-Visible Runner Status & Emergency STOP/REVOKE Window ----------
#define ID_BTN_RUNNER_STOP  7101
#define HOTKEY_RUNNER_STOP  7102
#define WM_RUNNER_STATUS    (WM_USER + 11)

typedef struct RunnerStatusWin {
    HWND          hwnd;
    HWND          hLabel;
    HANDLE        thread;
    HANDLE        ready_evt;
    CRITICAL_SECTION cs;
    volatile LONG revoked;
    wchar_t       status_text[512];
} RunnerStatusWin;

static LRESULT CALLBACK status_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    RunnerStatusWin *w = (RunnerStatusWin *)(uintptr_t)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    switch (msg) {
        case WM_CREATE: {
            w = (RunnerStatusWin *)((CREATESTRUCTW *)lp)->lpCreateParams;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)(uintptr_t)w);
            w->hLabel = CreateWindowExW(0, L"STATIC", w->status_text, WS_CHILD | WS_VISIBLE | SS_LEFT,
                                        12, 10, 440, 56, hwnd, NULL, NULL, NULL);
            CreateWindowExW(0, L"BUTTON", L"STOP / REVOKE RUNNER\n(Ctrl+Alt+Shift+R)",
                            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | BS_MULTILINE | WS_TABSTOP,
                            460, 12, 190, 52, hwnd, (HMENU)(uintptr_t)ID_BTN_RUNNER_STOP, NULL, NULL);
            RegisterHotKey(hwnd, HOTKEY_RUNNER_STOP, MOD_CONTROL | MOD_ALT | MOD_SHIFT, 'R');
            return 0;
        }
        case WM_RUNNER_STATUS:
            if (w && w->hLabel) {
                EnterCriticalSection(&w->cs);
                SetWindowTextW(w->hLabel, w->status_text);
                LeaveCriticalSection(&w->cs);
            }
            return 0;
        case WM_COMMAND:
            if (LOWORD(wp) == ID_BTN_RUNNER_STOP && w) { InterlockedExchange(&w->revoked, 1); DestroyWindow(hwnd); }
            return 0;
        case WM_HOTKEY:
            if (wp == HOTKEY_RUNNER_STOP && w) { InterlockedExchange(&w->revoked, 1); DestroyWindow(hwnd); }
            return 0;
        case WM_CLOSE:
            if (w) InterlockedExchange(&w->revoked, 1);
            DestroyWindow(hwnd);
            return 0;
        case WM_DESTROY:
            UnregisterHotKey(hwnd, HOTKEY_RUNNER_STOP);
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static DWORD WINAPI status_thread_fn(LPVOID p) {
    RunnerStatusWin *w = (RunnerStatusWin *)p;
    WNDCLASSEXW wc = { sizeof(wc) };
    wc.lpfnWndProc = status_wnd_proc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    wc.lpszClassName = L"HaemoRunnerStatusClass";
    RegisterClassExW(&wc);
    w->hwnd = CreateWindowExW(WS_EX_TOPMOST, wc.lpszClassName, L"Haemo Dev Runner — Active (Standard User)",
                              WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_VISIBLE,
                              24, 60, 675, 114, NULL, NULL, wc.hInstance, w);
    SetEvent(w->ready_evt);
    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    return 0;
}

uint64_t runner_ui_status_start(const uint8_t *initial, size_t len) {
    RunnerStatusWin *w = (RunnerStatusWin *)calloc(1, sizeof(RunnerStatusWin));
    if (!w) return 0;
    InitializeCriticalSection(&w->cs);
    w->ready_evt = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (initial && len > 0) {
        int n = MultiByteToWideChar(CP_UTF8, 0, (const char *)initial, (int)len, w->status_text, 511);
        w->status_text[n > 0 ? n : 0] = 0;
    }
    w->thread = CreateThread(NULL, 0, status_thread_fn, w, 0, NULL);
    if (w->thread) WaitForSingleObject(w->ready_evt, 2000);
    return (uint64_t)(uintptr_t)w;
}

void runner_ui_status_update(uint64_t h, const uint8_t *text, size_t len) {
    RunnerStatusWin *w = (RunnerStatusWin *)(uintptr_t)h;
    if (!w || !w->hwnd || !IsWindow(w->hwnd) || !text) return;
    EnterCriticalSection(&w->cs);
    int n = MultiByteToWideChar(CP_UTF8, 0, (const char *)text, (int)len, w->status_text, 511);
    w->status_text[n > 0 ? n : 0] = 0;
    LeaveCriticalSection(&w->cs);
    PostMessageW(w->hwnd, WM_RUNNER_STATUS, 0, 0);
}

int32_t runner_ui_status_is_revoked(uint64_t h) {
    RunnerStatusWin *w = (RunnerStatusWin *)(uintptr_t)h;
    if (!w || !w->hwnd || !IsWindow(w->hwnd)) return 1;
    return InterlockedCompareExchange(&w->revoked, 0, 0) ? 1 : 0;
}

void runner_ui_status_stop(uint64_t h) {
    RunnerStatusWin *w = (RunnerStatusWin *)(uintptr_t)h;
    if (!w) return;
    if (w->hwnd && IsWindow(w->hwnd)) PostMessageW(w->hwnd, WM_CLOSE, 0, 0);
    if (w->thread) { WaitForSingleObject(w->thread, 2000); CloseHandle(w->thread); }
    if (w->ready_evt) CloseHandle(w->ready_evt);
    DeleteCriticalSection(&w->cs);
    free(w);
}
