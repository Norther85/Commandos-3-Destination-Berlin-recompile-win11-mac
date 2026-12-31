/* dp4hle.c -- dp4.c as IDirectPlay4A, IDirectPlay4 (16-bit names) and IDirectPlayLobby3A for a game on runtime/win32hle (macOS, Linux): what dp4com.c
 * is for a 32-bit Windows program, method by method. Only what a game needs that uses no groups, lobby or player data;
 * every other method says DPERR_UNSUPPORTED, with its number in the log.
 *
 * An object is an hle_com_new object with its dp4 at +8. What a callback gets lies in the guest's scratch memory for as
 * long as the call. Where dp4.c waits for the network, the machine is given to the game's other threads. */
#include <stdio.h>
#include <string.h>
#include "win32hle.h"
#include "dp4.h"
#include "dp4hle.h"

#define S_OK 0u
#define E_POINTER 0x80004003u
#define DPERR_UNAVAILABLE 0x8877005Au
#define DPERR_NOTLOBBIED 0x8877042Eu

void (*dp4_hle_sent)(uint32_t from, uint32_t to, const void *data, uint32_t size, uint32_t hr);
void (*dp4_hle_got)(uint32_t from, uint32_t to, const void *data, uint32_t size, uint32_t hr);

/* GUIDs as they lie in memory */
static const uint8_t AID_TOTAL[16]    = { 0x60, 0xF5, 0x18, 0x13, 0x2C, 0x91, 0xD0, 0x11, 0x9D, 0xAA, 0x00, 0xA0, 0xC9, 0x0A, 0x43, 0xCB };
static const uint8_t AID_PROVIDER[16] = { 0xC0, 0x16, 0xD9, 0x07, 0xAF, 0xE0, 0xCF, 0x11, 0x9C, 0x4E, 0x00, 0xA0, 0xC9, 0x05, 0x42, 0x5E };
static const uint8_t AID_INET[16]     = { 0xA0, 0x4D, 0xA5, 0xC4, 0xAF, 0xE0, 0xCF, 0x11, 0x9C, 0x4E, 0x00, 0xA0, 0xC9, 0x05, 0x42, 0x5E };
static const uint8_t SP_TCPIP[16]     = { 0xE0, 0x5E, 0xE9, 0x36, 0x77, 0x85, 0xCF, 0x11, 0x96, 0x0C, 0x00, 0x80, 0xC7, 0x53, 0x4E, 0x82 };
static const uint8_t CLASS_PLAY[16]   = { 0x20, 0x6D, 0xEB, 0xD1, 0x23, 0x89, 0xD0, 0x11, 0x9D, 0x97, 0x00, 0xA0, 0xC9, 0x0A, 0x43, 0xCB };
static const uint8_t CLASS_LOBBY[16]  = { 0x10, 0xF8, 0xE8, 0x2F, 0xA5, 0xB2, 0xD0, 0x11, 0xA7, 0x87, 0x00, 0x00, 0xF8, 0x03, 0xAB, 0xFC };

/* The compound address the lobby's CreateAddress makes: how long it is, TCP/IP, and whom to ask. */
static uint8_t *chunk(uint8_t *p, const uint8_t *what, const void *data, uint32_t n) {
    memcpy(p, what, 16), memcpy(p + 16, &n, 4), memcpy(p + 20, data, n);
    return p + 20 + n;
}
static uint32_t compound(uint8_t *out, uint32_t room, const char *host, uint32_t n) {
    uint32_t total = 24 + 36 + 20 + n;
    if (room < total) return 0;
    chunk(chunk(chunk(out, AID_TOTAL, &total, 4), AID_PROVIDER, SP_TCPIP, 16), AID_INET, host, n);
    return total;
}

/* ---- IDirectPlay4A ---- */
static dp4 *self_dp(void) { dp4 *g; memcpy(&g, (const uint8_t *)APTR(0) + 8, sizeof g); return g; }
static uint32_t put_text(const char *name) { uint8_t b[256]; uint32_t n = dp4_name_out(self_dp(), b, name); return hle_scratch_copy(b, n); }
static uint32_t put_name(const char *shorter, const char *longer) {      /* a DPNAME in scratch memory */
    uint32_t n[4] = { 16, 0, 0, 0 };
    if (shorter) n[2] = put_text(shorter);
    if (longer) n[3] = put_text(longer);
    return hle_scratch_copy(n, 16);
}
static const char *str_at(char b[128], uint32_t va) { return va ? dp4_name_in(self_dp(), b, hle_ptr(va)) : NULL; }

static void d_Release(void) {
    uint32_t self = A32(0), n = --MEM32(self + 4);
    if (!n) {
        dp4 *g = self_dp();
        hle_block_begin(); dp4_free(g); hle_block_end();
        hle_com_free(self);
    }
    RET(n, 1);
}
static void d_Close(void) { dp4 *g = self_dp(); hle_block_begin(); dp4_close(g); hle_block_end(); RET(S_OK, 1); }
static void d_CreatePlayer(void) {                       /* (this, &id, name, event, data, size, flags) */
    dp4 *g = self_dp();
    uint32_t id = 0, hr, name = A32(2), flags = A32(6);
    char shorter[128], longer[128];
    const char *s = name ? str_at(shorter, MEM32(name + 8)) : NULL, *l = name ? str_at(longer, MEM32(name + 12)) : NULL;
    if (A32(3) || (A32(4) && A32(5))) RET(DP4_UNSUPPORTED, 7);
    hle_block_begin(); hr = dp4_create_player(g, &id, s, l, NULL, 0, flags); hle_block_end();
    if (!hr && A32(1)) MEM32(A32(1)) = id;
    RET(hr, 7);
}
static void d_DestroyPlayer(void) {
    dp4 *g = self_dp();
    uint32_t id = A32(1), hr;
    hle_block_begin(); hr = dp4_destroy_player(g, id); hle_block_end();
    RET(hr, 2);
}
static void d_EnumPlayers(void) {                        /* (this, instance, callback, ctx, flags) */
    static dp4_player p[64];
    uint32_t cb = A32(2), ctx = A32(3);
    int n = dp4_players(self_dp(), p, 64);
    for (int i = 0; i < n; i++) {
        uint32_t mark = hle_scratch_mark(), id = p[i].id, more;
        uint32_t a[5] = { id, 1, put_name(p[i].has_short ? p[i].short_name : NULL, p[i].has_long ? p[i].long_name : NULL), p[i].flags, ctx };
        more = hle_call_guest(cb, 5, a);
        hle_scratch_release(mark);
        if (!more) break;
    }
    RET(S_OK, 5);
}
static void d_EnumSessions(void) {                       /* (this, desc, timeout, callback, ctx, flags) */
    static dp4_session s[32];
    dp4 *g = self_dp();
    uint32_t desc = A32(1), timeout = A32(2), cb = A32(3), ctx = A32(4), flags = A32(5), mark;
    if (flags & 0x20) { dp4_ask(g, NULL, 0, 0); RET(S_OK, 6); }          /* DPENUMSESSIONS_STOPASYNC */
    if (!desc) RET(DP4_INVALIDPARAMS, 6);
    dp4_ask(g, (const dp4_guid *)hle_ptr(desc + 24), flags, 1);
    if (!(flags & 0x10)) {                               /* DPENUMSESSIONS_ASYNC */
        hle_block_begin(); hle_sleep_us((timeout ? timeout : 1000) * 1000u); hle_block_end();
        dp4_ask(g, NULL, 0, 0);
    }
    int n = dp4_sessions(g, s, 32);
    for (int i = 0; i < n; i++) {
        mark = hle_scratch_mark();
        dp4_desc d = s[i].d;
        d.name = put_text(s[i].name), d.password = 0;
        uint32_t a[4] = { hle_scratch_copy(&d, sizeof d), hle_scratch_copy(&timeout, 4), 0, ctx }, more = hle_call_guest(cb, 4, a);
        hle_scratch_release(mark);
        if (!more) RET(S_OK, 6);
    }
    mark = hle_scratch_mark();
    { uint32_t a[4] = { 0, hle_scratch_copy(&timeout, 4), 1, ctx }; hle_call_guest(cb, 4, a); }   /* DPESC_TIMEDOUT */
    hle_scratch_release(mark);
    RET(S_OK, 6);
}
static void d_GetMessageCount(void) {
    if (!A32(2)) RET(DP4_INVALIDPARAMS, 3);
    MEM32(A32(2)) = (uint32_t)dp4_waiting(self_dp(), A32(1));
    RET(S_OK, 3);
}
static void d_GetSessionDesc(void) {                     /* (this, out, &size) */
    dp4_session s;
    uint8_t w[256];
    uint32_t out = A32(1), size = A32(2), hr = dp4_get_desc(self_dp(), &s), need, room;
    if (hr) RET(hr, 3);
    if (!size) RET(DP4_INVALIDPARAMS, 3);
    need = 80 + dp4_name_out(self_dp(), w, s.name), room = out ? MEM32(size) : 0;
    MEM32(size) = need;
    if (room < need) RET(DP4_TOOSMALL, 3);
    s.d.name = out + 80, s.d.password = 0;
    memcpy(hle_ptr(out), &s.d, 80), memcpy(hle_ptr(out + 80), w, need - 80);
    RET(S_OK, 3);
}
static void d_SetSessionDesc(void) {                     /* (this, desc, flags) */
    if (!A32(1)) RET(DP4_INVALIDPARAMS, 3);
    dp4_desc d;
    char name[128];
    memcpy(&d, APTR(1), sizeof d);
    RET(dp4_set_desc(self_dp(), &d, str_at(name, d.name)), 3);
}
static void d_Open(void) {                               /* (this, desc, flags: 1 join, 2 create) */
    dp4 *g = self_dp();
    dp4_desc d;
    char name[128];
    uint32_t flags = A32(2), hr;
    if (!A32(1)) RET(DP4_INVALIDPARAMS, 3);
    memcpy(&d, APTR(1), sizeof d);
    if (!str_at(name, d.name)) name[0] = 0;
    hle_block_begin(); hr = flags & 2 ? dp4_host(g, &d, name) : dp4_join(g, &d.instance); hle_block_end();
    RET(hr, 3);
}
static void d_Receive(void) {                            /* (this, &from, &to, flags, data, &size) */
    uint32_t from = 0, to = 0, data = A32(4), size = A32(5), n, hr;
    if (A32(3) & 6) RET(DP4_UNSUPPORTED, 6);             /* for one player only: nobody asks for that */
    if (!size) RET(DP4_INVALIDPARAMS, 6);
    n = MEM32(size);
    hr = dp4_receive(self_dp(), &from, &to, A32(3) & 8, data ? hle_ptr(data) : NULL, data, &n);
    if (hr != DP4_NOMESSAGES) {
        if (A32(1)) MEM32(A32(1)) = from;
        if (A32(2)) MEM32(A32(2)) = to;
        MEM32(size) = n;
    }
    if (dp4_hle_got) dp4_hle_got(from, to, hr ? NULL : hle_ptr(data), hr == DP4_NOMESSAGES ? 0 : n, hr);
    RET(hr, 6);
}
static uint32_t send_it(void) {                          /* (this, from, to, flags, data, size ...) */
    const void *data = A32(4) ? APTR(4) : NULL;
    uint32_t hr = dp4_send(self_dp(), A32(1), A32(2), A32(3), data, A32(5));
    if (dp4_hle_sent) dp4_hle_sent(A32(1), A32(2), data, A32(5), hr);
    return hr;
}
static void d_Send(void) { uint32_t hr = send_it(); RET(hr, 6); }
static void d_SendEx(void) {                             /* (..., priority, timeout, ctx, &id) */
    uint32_t hr = send_it();
    if (A32(9)) MEM32(A32(9)) = 0;
    RET(hr, 10);
}
static void d_EnumConnections(void) {                    /* (this, app, callback, ctx, flags) */
    uint8_t a[128];
    uint32_t cb = A32(2), ctx = A32(3), n = compound(a, sizeof a, "", 1) - 21, mark = hle_scratch_mark();
    memcpy(a + 20, &n, 4);                               /* no address in it: TCP/IP alone */
    uint32_t v[6] = { hle_scratch_copy(SP_TCPIP, 16), hle_scratch_copy(a, n), n,
                      put_name("Internet TCP/IP Connection For DirectPlay", NULL), 1, ctx };   /* DPCONNECTION_DIRECTPLAY */
    hle_call_guest(cb, 6, v);
    hle_scratch_release(mark);
    RET(S_OK, 5);
}
static void d_InitializeConnection(void) {               /* (this, connection, flags) */
    const uint8_t *p = A32(1) ? (const uint8_t *)APTR(1) : NULL, *end;
    uint32_t total, n;
    char host[128] = "";
    int tcp = 0;
    if (!p || memcmp(p, AID_TOTAL, 16)) RET(DP4_INVALIDPARAMS, 3);
    memcpy(&total, p + 20, 4);
    for (end = p + total, p += 24; p + 20 <= end; p += 20 + n) {
        memcpy(&n, p + 16, 4);
        if (n > (uint32_t)(end - p - 20)) break;
        if (!memcmp(p, AID_PROVIDER, 16) && n == 16) tcp = !memcmp(p + 20, SP_TCPIP, 16);
        if (!memcmp(p, AID_INET, 16)) {
            uint32_t k = n < sizeof host ? n : (uint32_t)sizeof host - 1;
            memcpy(host, p + 20, k), host[k] = 0;
        }
    }
    if (!tcp) RET(DPERR_UNAVAILABLE, 3);                 /* IPX, modem, cable */
    dp4_address(self_dp(), host);
    RET(S_OK, 3);
}
#define NO(k, args) static void no_##k(void) { fprintf(stderr, "[dp4] method %d of IDirectPlay4 is not made\n", k); RET(DP4_UNSUPPORTED, (args) + 1); }
NO(3, 2) NO(5, 5) NO(7, 2) NO(8, 1) NO(10, 5) NO(11, 4) NO(14, 2) NO(15, 4) NO(16, 3) NO(18, 3) NO(19, 3) NO(20, 4) NO(21, 3)
NO(23, 1) NO(27, 4) NO(28, 3) NO(29, 4) NO(30, 3) NO(32, 2) NO(33, 6) NO(34, 2) NO(36, 5) NO(37, 4) NO(39, 4) NO(40, 4) NO(41, 3)
NO(42, 2) NO(43, 2) NO(44, 2) NO(45, 4) NO(46, 2) NO(47, 2) NO(48, 2) NO(50, 5) NO(51, 2) NO(52, 3)

/* ---- IDirectPlayLobby3A: makes addresses, and says that no lobby started the game ---- */
static void l_CreateAddress(void) {                      /* (this, provider, type, data, n, address, &size) */
    uint8_t b[256];
    char host[128];
    uint32_t n = A32(4), out = A32(5), size = A32(6), need;
    if (!A32(1) || !A32(2) || memcmp(APTR(1), SP_TCPIP, 16) || memcmp(APTR(2), AID_INET, 16)) RET(DP4_UNSUPPORTED, 7);
    if (n >= sizeof host || !size) RET(DP4_INVALIDPARAMS, 7);
    if (n) memcpy(host, APTR(3), n);
    host[n] = 0;
    need = compound(b, sizeof b, host, (uint32_t)strlen(host) + 1);
    if (!out || MEM32(size) < need) { MEM32(size) = need; RET(DP4_TOOSMALL, 7); }
    memcpy(hle_ptr(out), b, need);
    MEM32(size) = need;
    RET(S_OK, 7);
}
static void l_1(void) { RET(DPERR_NOTLOBBIED, 2); }
static void l_2(void) { RET(DP4_UNSUPPORTED, 3); }
static void l_3(void) { RET(DPERR_NOTLOBBIED, 4); }
static void l_4(void) { RET(DPERR_NOTLOBBIED, 5); }
static void l_5(void) { RET(DPERR_NOTLOBBIED, 6); }

static uint32_t new_play(const uint8_t *iid, uint32_t *out) {
    static uint32_t vt;
    static const uint8_t IID_4W[16] = { 0x30, 0xC5, 0xB1, 0x0A, 0x45, 0x47, 0xD1, 0x11, 0xA7, 0xA1, 0x00, 0x00, 0xF8, 0x03, 0xAB, 0xFC };
    if (!vt) {
        static const win32hle_shim m[] = {
#define M(name, f) { "IDirectPlay4A::" name, f }
            M("QueryInterface", hle_com_QueryInterface), M("AddRef", hle_com_AddRef), M("Release", d_Release),
            M("AddPlayerToGroup", no_3), M("Close", d_Close), M("CreateGroup", no_5), M("CreatePlayer", d_CreatePlayer),
            M("DeletePlayerFromGroup", no_7), M("DestroyGroup", no_8), M("DestroyPlayer", d_DestroyPlayer),
            M("EnumGroupPlayers", no_10), M("EnumGroups", no_11), M("EnumPlayers", d_EnumPlayers),
            M("EnumSessions", d_EnumSessions), M("GetCaps", no_14), M("GetGroupData", no_15), M("GetGroupName", no_16),
            M("GetMessageCount", d_GetMessageCount), M("GetPlayerAddress", no_18), M("GetPlayerCaps", no_19),
            M("GetPlayerData", no_20), M("GetPlayerName", no_21), M("GetSessionDesc", d_GetSessionDesc),
            M("Initialize", no_23), M("Open", d_Open), M("Receive", d_Receive), M("Send", d_Send),
            M("SetGroupData", no_27), M("SetGroupName", no_28), M("SetPlayerData", no_29), M("SetPlayerName", no_30),
            M("SetSessionDesc", d_SetSessionDesc), M("AddGroupToGroup", no_32), M("CreateGroupInGroup", no_33),
            M("DeleteGroupFromGroup", no_34), M("EnumConnections", d_EnumConnections), M("EnumGroupsInGroup", no_36),
            M("GetGroupConnectionSettings", no_37), M("InitializeConnection", d_InitializeConnection),
            M("SecureOpen", no_39), M("SendChatMessage", no_40), M("SetGroupConnectionSettings", no_41),
            M("StartSession", no_42), M("GetGroupFlags", no_43), M("GetGroupParent", no_44), M("GetPlayerAccount", no_45),
            M("GetPlayerFlags", no_46), M("GetGroupOwner", no_47), M("SetGroupOwner", no_48), M("SendEx", d_SendEx),
            M("GetMessageQueue", no_50), M("CancelMessage", no_51), M("CancelPriority", no_52), { NULL, NULL },
#undef M
        };
        vt = hle_com_vtable(m);
    }
    if (!out) return E_POINTER;
    dp4 *g = dp4_new();
    if (iid && !memcmp(iid, IID_4W, 16)) dp4_wide(g, 1);
    uint32_t o = hle_com_new(vt, 16);
    memcpy((uint8_t *)hle_ptr(o) + 8, &g, sizeof g);
    fprintf(stderr, "[net] our own DirectPlay\n");
    *out = o;
    return S_OK;
}
static uint32_t new_lobby(const uint8_t *iid, uint32_t *out) {
    static uint32_t vt;
    (void)iid;
    if (!vt) {
        static const win32hle_shim m[] = {
#define M(name, f) { "IDirectPlayLobby3A::" name, f }
            M("QueryInterface", hle_com_QueryInterface), M("AddRef", hle_com_AddRef), M("Release", hle_com_Release),
            M("Connect", l_3), M("CreateAddress", l_CreateAddress), M("EnumAddress", l_4), M("EnumAddressTypes", l_4),
            M("EnumLocalApplications", l_3), M("GetConnectionSettings", l_3), M("ReceiveLobbyMessage", l_5),
            M("RunApplication", l_4), M("SendLobbyMessage", l_4), M("SetConnectionSettings", l_3),
            M("SetLobbyMessageEvent", l_3), M("CreateCompoundAddress", l_4), M("ConnectEx", l_4),
            M("RegisterApplication", l_2), M("UnregisterApplication", l_2), M("WaitForConnectionSettings", l_1), { NULL, NULL },
#undef M
        };
        vt = hle_com_vtable(m);
    }
    if (!out) return E_POINTER;
    *out = hle_com_new(vt, 8);
    return S_OK;
}
void dp4_hle_LobbyCreateA(void) {                        /* (guid, &out, outer, data, size) */
    uint32_t hr = new_lobby(NULL, A32(1) ? (uint32_t *)APTR(1) : NULL);
    RET(hr, 5);
}
void dp4_hle_register(void) {
    hle_com_register_class(CLASS_PLAY, new_play);
    hle_com_register_class(CLASS_LOBBY, new_lobby);
}
