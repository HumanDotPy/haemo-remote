// Standalone Windows fixture. Use only windows created by this process and
// an ephemeral loopback socket. No desktop capture, global input or real peer.
#define _WIN32_WINNT 0x0A00
#define WIN32_LEAN_AND_MEAN
#define UNICODE
#define _UNICODE
#define _CRT_SECURE_NO_WARNINGS
#include <winsock2.h>
#include <windows.h>
// Exercise the real startup path with a test-only window creation failure.
static int fail_creation;
#define CreateWindowExW(...) (fail_creation ? NULL : (CreateWindowExW)(__VA_ARGS__))
#include "../native/platform/win32/win_hwnd_bridge.c"
#undef CreateWindowExW
#include <assert.h>

static DWORD WINAPI blocked_reader(void *arg) {
    char c;
    return recv(*(SOCKET *)arg, &c, 1, 0) > 0 ? 1 : 0;
}

static void run_case(int test) {
    SOCKET listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    struct sockaddr_in addr = {0};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    int n = sizeof(addr);
    assert(!bind(listener, (SOCKADDR *)&addr, n));
    assert(!getsockname(listener, (SOCKADDR *)&addr, &n));
    assert(!listen(listener, 1));
    SOCKET peer = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    assert(!connect(peer, (SOCKADDR *)&addr, n));
    SOCKET host = accept(listener, NULL, NULL);
    assert(host != INVALID_SOCKET);
    closesocket(listener);
    uint64_t handle = haemo_ui_banner_start((const uint8_t *)"Consent test (loopback only)", 28);
    assert(handle && !haemo_ui_banner_is_revoked(handle));
    HaemoHostBanner *b = (HaemoHostBanner *)(uintptr_t)handle;
    haemo_ui_banner_watch(handle, host);
    HANDLE pending = CreateThread(NULL, 0, blocked_reader, &host, 0, NULL);
    assert(pending && WaitForSingleObject(pending, 80) == WAIT_TIMEOUT);
    switch (test) {
    case 0: SendMessageW(b->stop, BM_CLICK, 0, 0); break;
    case 1: ShowWindow(b->hwnd, SW_HIDE); break;
    case 2: ShowWindow(b->stop, SW_HIDE); break;
    case 3: EnableWindow(b->stop, FALSE); break;
    case 4: PostMessageW(b->hwnd, WM_CLOSE, 0, 0); break;
    case 5: PostMessageW(b->stop, WM_CLOSE, 0, 0); break;
    }
    assert(WaitForSingleObject(pending, 2000) == WAIT_OBJECT_0);
    DWORD rc;
    assert(GetExitCodeThread(pending, &rc) && rc == 0);
    assert(haemo_ui_banner_is_revoked(handle));
    CloseHandle(pending);
    haemo_ui_banner_stop(handle);
    closesocket(host);
    closesocket(peer);
    printf("consent loss case %d passed\n", test);
}

int main(void) {
    // Preserve physical and extended keys. Ignore non-hardware packet messages.
    assert(viewer_scan('G', 0x00220000) == 0x22);
    assert(viewer_scan(VK_RIGHT, 0x014d0000) == 0xe04d);
    assert(viewer_scan('G', 0) == (int)MapVirtualKeyW('G', MAPVK_VK_TO_VSC));
    assert(viewer_scan(VK_PACKET, 0x00410000) == 0);
    assert(viewer_scan(VK_PROCESSKEY, 0) == 0);
    WSADATA ws;
    assert(!WSAStartup(MAKEWORD(2, 2), &ws));
    assert(haemo_ui_banner_is_revoked(0));
    fail_creation = 1;
    assert(!haemo_ui_banner_start(NULL, 0));
    fail_creation = 0;
    for (int i = 0; i < 6; ++i) run_case(i);
    WSACleanup();
    return 0;
}
