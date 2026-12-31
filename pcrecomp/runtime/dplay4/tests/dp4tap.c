/* dp4tap.c -- writes down every byte Microsoft's DirectPlay 4 gives to or takes from the sockets, by putting
 * itself into the import table of dpwsockx.dll. It asks GetProcAddress for the newer calls, so that is caught too. */
#include <winsock2.h>
#include <windows.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>

static CRITICAL_SECTION g_lock;
static void say(const char* what, SOCKET s, const struct sockaddr_in* a, const void* p, int n, int err) {
    int e = WSAGetLastError(), type = 0, tl = sizeof type;
    getsockopt(s, SOL_SOCKET, SO_TYPE, (char*)&type, &tl);
    EnterCriticalSection(&g_lock);
    fprintf(stderr, "[wire] %lu %s %s s%u", GetTickCount(), type == SOCK_STREAM ? "tcp" : type == SOCK_DGRAM ? "udp" : "?", what, (unsigned)s);
    if (a) fprintf(stderr, " %s:%u", inet_ntoa(a->sin_addr), ntohs(a->sin_port));
    if (err) fprintf(stderr, " error %d", err);
    if (n > 0) { fprintf(stderr, " %d:", n); for (int i = 0; i < n && i < 1600; i++) fprintf(stderr, "%s%02x", i % 4 ? "" : " ", ((const uint8_t*)p)[i]); }
    fprintf(stderr, "\n");
    LeaveCriticalSection(&g_lock);
    WSASetLastError(e);
}
#define ERR(r) ((r) < 0 ? WSAGetLastError() : 0)
#define IN4(a) ((const struct sockaddr_in*)(a))
static int WINAPI t_bind(SOCKET s, const struct sockaddr* a, int l) { int r = bind(s, a, l); say("bind", s, IN4(a), 0, 0, ERR(r)); return r; }
static int WINAPI t_connect(SOCKET s, const struct sockaddr* a, int l) { int r = connect(s, a, l); say("connect", s, IN4(a), 0, 0, ERR(r)); return r; }
static SOCKET WINAPI t_accept(SOCKET s, struct sockaddr* a, int* l) { SOCKET r = accept(s, a, l); say("accept", r, a ? IN4(a) : 0, 0, 0, r == INVALID_SOCKET ? WSAGetLastError() : 0); return r; }
static int WINAPI t_closesocket(SOCKET s) { say("close", s, 0, 0, 0, 0); return closesocket(s); }
static int WINAPI t_listen(SOCKET s, int n) { say("listen", s, 0, 0, 0, 0); return listen(s, n); }
static int WINAPI t_send(SOCKET s, const char* p, int n, int f) { int r = send(s, p, n, f); say("send", s, 0, p, r, ERR(r)); return r; }
static int WINAPI t_sendto(SOCKET s, const char* p, int n, int f, const struct sockaddr* a, int l) { int r = sendto(s, p, n, f, a, l); say("sendto", s, IN4(a), p, r, ERR(r)); return r; }
static int WINAPI t_recv(SOCKET s, char* p, int n, int f) { int r = recv(s, p, n, f); say("recv", s, 0, p, r, ERR(r)); return r; }
static int WINAPI t_recvfrom(SOCKET s, char* p, int n, int f, struct sockaddr* a, int* l) { int r = recvfrom(s, p, n, f, a, l); say("recvfrom", s, IN4(a), p, r, ERR(r)); return r; }
static int WINAPI t_WSASend(SOCKET s, LPWSABUF b, DWORD k, LPDWORD did, DWORD f, LPWSAOVERLAPPED o, LPWSAOVERLAPPED_COMPLETION_ROUTINE c) {
    for (DWORD i = 0; i < k; i++) say("WSASend", s, 0, b[i].buf, (int)b[i].len, 0);
    return WSASend(s, b, k, did, f, o, c);
}
static int WINAPI t_WSASendTo(SOCKET s, LPWSABUF b, DWORD k, LPDWORD did, DWORD f, const struct sockaddr* a, int l, LPWSAOVERLAPPED o, LPWSAOVERLAPPED_COMPLETION_ROUTINE c) {
    for (DWORD i = 0; i < k; i++) say("WSASendTo", s, IN4(a), b[i].buf, (int)b[i].len, 0);
    return WSASendTo(s, b, k, did, f, a, l, o, c);
}
static const struct { const char* name; void* fn; } g_taps[] = {
    { "bind", t_bind }, { "connect", t_connect }, { "accept", t_accept }, { "closesocket", t_closesocket }, { "listen", t_listen }, { "send", t_send },
    { "sendto", t_sendto }, { "recv", t_recv }, { "recvfrom", t_recvfrom }, { "WSASend", t_WSASend }, { "WSASendTo", t_WSASendTo } };
static FARPROC WINAPI t_GetProcAddress(HMODULE m, const char* name) {
    if ((uintptr_t)name > 0xFFFF) {
        fprintf(stderr, "[wire] asks for %s\n", name);
        for (int i = 0; i < (int)(sizeof g_taps / sizeof *g_taps); i++) if (!strcmp(name, g_taps[i].name)) return (FARPROC)g_taps[i].fn;
    }
    return GetProcAddress(m, name);
}
/* Loads the DLL first and stays: DirectPlay finds it loaded when it comes to it. */
int dp4_tap(void) {
    uint8_t* m = (uint8_t*)LoadLibraryA("dpwsockx.dll");
    if (!m) return 0;
    InitializeCriticalSection(&g_lock);
    IMAGE_NT_HEADERS* nt = (IMAGE_NT_HEADERS*)(m + ((IMAGE_DOS_HEADER*)m)->e_lfanew);
    IMAGE_IMPORT_DESCRIPTOR* d = (IMAGE_IMPORT_DESCRIPTOR*)(m + nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress);
    int n = 0;
    HMODULE ws = GetModuleHandleA("ws2_32.dll");
    for (; d->Name; d++)
        for (void** t = (void**)(m + d->FirstThunk); *t; t++) {
            void* to = NULL;
            for (int i = 0; ws && i < (int)(sizeof g_taps / sizeof *g_taps); i++) if (*t == (void*)GetProcAddress(ws, g_taps[i].name)) to = g_taps[i].fn;
            if (*t == (void*)GetProcAddress(GetModuleHandleA("kernel32.dll"), "GetProcAddress") || *t == (void*)GetProcAddress(GetModuleHandleA("kernelbase.dll"), "GetProcAddress")) to = (void*)t_GetProcAddress;
            DWORD old;
            if (to && VirtualProtect(t, sizeof *t, PAGE_READWRITE, &old)) { *t = to; VirtualProtect(t, sizeof *t, old, &old); n++; }
        }
    fprintf(stderr, "[wire] %d calls of dpwsockx.dll caught\n", n);
    return n;
}
