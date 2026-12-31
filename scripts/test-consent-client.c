// Run only against the ephemeral host spawned by test-consent.ps1.
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <windows.h>
#include <assert.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "../native/platform/haemo_platform.h"

static void send_frame(uint64_t tls, int kind, const char *msg) {
    uint8_t buf[1024] = {0};
    uint32_t n = (uint32_t)strlen(msg);
    assert(n < sizeof(buf)-8);
    buf[1] = (uint8_t)kind;
    memcpy(buf+4,&n,4);
    memcpy(buf+8,msg,n);
    assert(haemo_tls_send(tls,buf,n+8) == (int)n+8);
}
static void expect(uint64_t tls, int kind, const char *needle) {
    uint8_t hdr[8], data[4096] = {0};
    uint32_t n;
    assert(haemo_tls_recv_exact(tls,hdr,8)==8 && !hdr[0] && hdr[1]==kind);
    memcpy(&n,hdr+4,4);
    assert(n < sizeof(data) && haemo_tls_recv_exact(tls,data,n)==(int)n);
    assert(strstr((const char *)data,needle));
}
int main(int argc, char **argv) {
    WSADATA ws;
    assert(argc==4 && strlen(argv[2])==64 && !WSAStartup(MAKEWORD(2,2),&ws));
    SOCKET sock = socket(AF_INET,SOCK_STREAM,IPPROTO_TCP);
    struct sockaddr_in addr={0};
    addr.sin_family=AF_INET;
    addr.sin_port=htons((u_short)atoi(argv[1]));
    addr.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
    assert(!connect(sock,(SOCKADDR *)&addr,sizeof(addr)));
    uint64_t id=haemo_identity_create((const uint8_t *)"fixture",7,0);
    uint64_t tls=haemo_tls_connect(sock,id,5000);
    uint8_t pin[64];
    assert(tls && haemo_tls_peer_fingerprint(tls,pin,64)==64 && !memcmp(pin,argv[2],64));
    send_frame(tls,1,"v1|min=1|max=1|caps=cua_v1");
    expect(tls,1,"ok|v=1");
    send_frame(tls,2,"{\"method\":\"session.open\",\"params\":{\"version\":\"1\",\"id\":\"open1\",\"ttlMs\":5000,\"args\":{\"device\":\"local-host\"}}}");
    expect(tls,3,"\"session\":");
    Sleep(120);
    HWND banner=NULL;
    DWORD pid=0;
    while ((banner=FindWindowExW(NULL,banner,L"HaemoHostBannerClass",NULL))) {
        GetWindowThreadProcessId(banner,&pid);
        if (pid==strtoul(argv[3],NULL,10)) break;
    }
    assert(banner && IsWindowVisible(banner));
    ULONGLONG start=GetTickCount64();
    assert(PostMessageW(banner,WM_CLOSE,0,0));
    // Send no more client traffic. The blocked host must revoke and close.
    expect(tls,5,"revoked");
    uint8_t eof;
    assert(haemo_tls_recv_exact(tls,&eof,1)!=1 && GetTickCount64()-start < 3000);
    haemo_tls_close(tls);
    haemo_identity_destroy(id);
    WSACleanup();
    puts("PASS session.open, blocked receive, window loss, TLS revoke and EOF");
    return 0;
}
