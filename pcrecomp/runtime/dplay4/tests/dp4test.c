/* dp4test.c -- DirectPlay 4 used the way Commandos 2 uses it, by Microsoft's object or by ours:
 *     --dptest host|join ms|ours ADDRESS SECONDS [wire]
 * The host sends back whatever it gets; a joining player sends numbered messages of many sizes, and says "OK" or
 * "FAILED" at the end. Three players: start "join" twice. */
#include "../dp4com.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int dp4_tap(void);
static const GUID CLSID_DP = { 0xd1eb6d20, 0x8923, 0x11d0, { 0x9d, 0x97, 0, 0xa0, 0xc9, 0x0a, 0x43, 0xcb } };
static const GUID IID_DP4A = { 0x0ab1c531, 0x4745, 0x11d1, { 0xa7, 0xa1, 0, 0, 0xf8, 0x03, 0xab, 0xfc } };
static const GUID APP = { 0x5a1d7e11, 0x0d42, 0x4c61, { 0x9a, 0x10, 0x64, 0x70, 0x34, 0x74, 0x73, 0x74 } };
static GUID g_found; static int g_sessions;
static DWORD g_t0;
static void say(const char* f, ...) { va_list a; va_start(a, f); fprintf(stderr, "[test] %lu ", GetTickCount() - g_t0); vfprintf(stderr, f, a); fputc('\n', stderr); va_end(a); }
static BOOL CALLBACK on_session(const DPDESC* d, DWORD* t, DWORD flags, void* ctx) {
    (void)t; (void)ctx;
    if (flags & 1) return FALSE;                                          /* DPESC_TIMEDOUT */
    say("session '%s' %lu of %lu players, flags %lX, user %lX %lX %lX %lX, r %lX %lX", d->name, d->players, d->max_players, d->flags, d->user[0], d->user[1], d->user[2], d->user[3], d->reserved1, d->reserved2);
    g_found = d->instance; g_sessions++;
    return TRUE;
}
static int g_players;
static DWORD g_host;                                                   /* whom a joining player talks to: the one named Hosty */
static BOOL CALLBACK on_player(DWORD id, DWORD type, const DPNAMES* n, DWORD flags, void* ctx) {
    (void)ctx; g_players++;
    say("player %lX type %lu flags %lX '%s' '%s'", id, type, flags, n->short_name ? n->short_name : "-", n->long_name ? n->long_name : "-");
    if (n->short_name && !strcmp(n->short_name, "Hosty")) g_host = id;
    return TRUE;
}
static int g_several, g_die;                                              /* three players; end without a word */
static uint8_t g_buf[70000], g_out[70000];
static DWORD size_of(DWORD k) { static const DWORD s[] = { 8, 14, 9, 55, 31, 900, 14, 1400, 1500, 14, 3000, 33, 14, 12000, 14, 51 }; return s[k % 16]; }
int dp4_test(int argc, char** argv) {
    if (argc < 4) { fprintf(stderr, "--dptest host|join ms|ours ADDRESS SECONDS [wire]\n"); return 2; }
    int host = !strcmp(argv[0], "host"), ours = !strcmp(argv[1], "ours");
    const char* where = strcmp(argv[2], "-") ? argv[2] : "";
    DWORD ms = (DWORD)(atof(argv[3]) * 1000), size;
    dp4_iface* dp = NULL;
    uint8_t addr[256]; HRESULT hr;
    g_several = getenv("DPT_SEVERAL") != NULL; g_die = getenv("DPT_DIE") != NULL;
    g_t0 = GetTickCount();
    CoInitialize(NULL);
    if (argc > 4 && !strcmp(argv[4], "wire") && !ours) dp4_tap();
    hr = ours ? dp4_com_create((void**)&dp) : CoCreateInstance(&CLSID_DP, NULL, CLSCTX_INPROC_SERVER, &IID_DP4A, (void**)&dp);
    if (hr) { say("no DirectPlay: %lX", hr); return 1; }
    dp4_com_address(addr, sizeof addr, where);
    hr = dp->v->InitializeConnection(dp, addr, 0); say("InitializeConnection: %lX", hr);
    DPDESC d; memset(&d, 0, sizeof d); d.size = sizeof d; d.app = APP;
    if (host) {
        d.flags = 0x2000; d.max_players = 8; d.name = "Test session"; d.user[0] = 0x11111111; d.user[1] = 0x22222222; d.user[2] = 0x33333333;
        hr = dp->v->Open(dp, &d, 2); say("Open, create: %lX", hr);
    } else {
        while (!g_sessions && GetTickCount() - g_t0 < ms) { hr = dp->v->EnumSessions(dp, &d, 0, on_session, NULL, 0x11); if (hr && hr != 0x8877015E) say("EnumSessions: %lX", hr); Sleep(100); }
        if (!g_sessions) { say("FAILED: no session"); return 1; }
        d.instance = g_found;
        hr = dp->v->Open(dp, &d, 1); say("Open, join: %lX", hr);
    }
    if (hr) return 1;
    DWORD me = 0; DPNAMES nm = { sizeof nm, 0, host ? "Hosty" : "Joiny", NULL };
    hr = dp->v->CreatePlayer(dp, &me, &nm, NULL, NULL, 0, host ? 0x100 : 0);   /* DPPLAYER_SERVERPLAYER, as the game */ say("CreatePlayer: %lX, id %lX", hr, me);
    g_players = 0; dp->v->EnumPlayers(dp, NULL, on_player, NULL, 0);
    size = sizeof g_buf; hr = dp->v->GetSessionDesc(dp, g_buf, &size);
    { DPDESC* s = (DPDESC*)g_buf; say("GetSessionDesc: %lX, %lu bytes, '%s' flags %lX players %lu/%lu user %lX", hr, size, s->name ? s->name : "-", s->flags, s->players, s->max_players, s->user[0]); }
    DWORD next = 0, got = 0, bad = 0, changed = 0, other = 0, worst = 0, total = 0, sent_at[400], begun = GetTickCount();
    enum { MANY = 400 };
    while (GetTickCount() - g_t0 < ms) {
        DWORD from, to;
        for (;;) {
            size = sizeof g_buf; hr = dp->v->Receive(dp, &from, &to, 1, g_buf, &size);
            if (hr) { if (hr != 0x887700BE) say("Receive: %lX", hr); break; }
            if (!from) {
                DWORD kind = *(DWORD*)g_buf;
                fprintf(stderr, "[test] %lu system message %lX for %lX, %lu bytes:", GetTickCount() - g_t0, kind, to, size);
                for (DWORD i = 0; i < size && i < 128; i++) fprintf(stderr, "%s%02x", i % 4 ? "" : " ", g_buf[i]);
                fputc('\n', stderr);
                if (kind == 3 && host) { DWORD id = *(DWORD*)(g_buf + 8); other = id; dp->v->SendEx(dp, me, id, 0x601, "hello", 5, 0, 0, NULL, NULL); }
                if (kind == 0x31) { say("the host is gone"); goto out; }
            } else if (host) {
                hr = dp->v->SendEx(dp, me, g_several ? from : got % 2 ? from : 0, 0x601, g_buf, size, 0, 0, NULL, NULL);   /* to everybody, too */
                if (hr && hr != 0x8000000A) say("SendEx back: %lX", hr);
                got++;
            } else if (size == 5) say("got '%.5s' from %lX", g_buf, from);
            else {
                DWORD k = *(DWORD*)g_buf, ok = k == got && size == size_of(k);
                for (DWORD i = 4; ok && i < size; i++) ok = g_buf[i] == (uint8_t)(k * 7 + i);
                if (!ok) { if (bad++ < 5) say("BAD answer: number %lu, %lu bytes, expected %lu", k, size, got); }
                else { DWORD t = GetTickCount() - sent_at[k]; total += t; if (t > worst) worst = t; }
                got++;
                if (got == MANY) { say("%s: %lu answers, %lu bad, there and back %lu ms on average, %lu at worst", bad ? "FAILED" : "OK", got, bad, total / got, worst); }
            }
        }
        if (!host && next < MANY && GetTickCount() - begun >= next * 10) {
            DWORD n = size_of(next);
            memcpy(g_out, &next, 4); for (DWORD i = 4; i < n; i++) g_out[i] = (uint8_t)(next * 7 + i);
            sent_at[next++] = GetTickCount();
            hr = dp->v->SendEx(dp, me, g_host, 0x601, g_out, n, 0, 0, NULL, NULL);
            if (hr && hr != 0x8000000A) say("SendEx: %lX", hr);
        }
        if (host && !changed && got > 200) {         /* as the game does when a mission starts: closed for others */
            changed = 1; size = sizeof g_buf; dp->v->GetSessionDesc(dp, g_buf, &size); ((DPDESC*)g_buf)->flags |= 0x20; ((DPDESC*)g_buf)->user[0]++;
            hr = dp->v->SetSessionDesc(dp, (DPDESC*)g_buf, 0); say("SetSessionDesc: %lX", hr);
        }
        Sleep(2);
    }
out:
    if (g_die && !host) { say("gone without a word"); TerminateProcess(GetCurrentProcess(), 0); }
    if (host) say("%lu messages sent back", got); else if (got < MANY) say("FAILED: %lu of %d answers", got, MANY);
    hr = dp->v->DestroyPlayer(dp, me); say("DestroyPlayer: %lX", hr);
    hr = dp->v->Close(dp); say("Close: %lX", hr);
    dp->v->Release(dp); say("done"); (void)other;
    return host ? 0 : bad || got < MANY;
}
