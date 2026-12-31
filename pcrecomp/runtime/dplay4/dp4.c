/* dp4.c -- DirectPlay 4 (peer to peer, TCP/IP, with DPSESSION_DIRECTPLAYPROTOCOL) for a game that runs where
 * Microsoft's dplayx.dll is not: on a Mac, or on a Windows without its optional feature. It sends what
 * Microsoft's sends, so the original game can be the other player.
 *
 * Written from Microsoft's specifications [MC-DPL4CS] (sessions and players, over TCP, "system messages") and
 * [MC-DPL4R] (the game's own messages, over UDP, with receipts), and from recordings of dplayx.dll 5.3 (dp4tap.c)
 * where they leave something out. README.md lists those points.
 *
 * One thread does the network; g->lock guards everything. */
#include "dp4.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <process.h>
#include <objbase.h>
#include <mmsystem.h>
#ifdef _MSC_VER
#pragma comment(lib, "winmm.lib")
#endif
typedef SOCKET sock; typedef CRITICAL_SECTION mutex; typedef HANDLE thread; typedef int socklen;
#define NOSOCK INVALID_SOCKET
#define mutex_init InitializeCriticalSection
#define mutex_done DeleteCriticalSection
#define lock_(m) EnterCriticalSection(m)
#define unlock_(m) LeaveCriticalSection(m)
#define nap(ms) Sleep(ms)
#define tick() ((uint32_t)GetTickCount())
#define closesock closesocket
static int would_block(void) { int e = WSAGetLastError(); return e == WSAEWOULDBLOCK || e == WSAEINPROGRESS; }
static void nonblocking(sock s) { u_long on = 1; ioctlsocket(s, FIONBIO, &on); }
static void new_guid(dp4_guid* g) { CoCreateGuid((GUID*)g); }
#else
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <pthread.h>
#include <signal.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
typedef int sock; typedef pthread_mutex_t mutex; typedef pthread_t thread; typedef socklen_t socklen;
#define link dp4_link                                                       /* unistd.h has a function of that name */
#define NOSOCK (-1)
static void mutex_init(mutex* m) { pthread_mutexattr_t a; pthread_mutexattr_init(&a); pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE); pthread_mutex_init(m, &a); }
#define mutex_done pthread_mutex_destroy
#define lock_(m) pthread_mutex_lock(m)
#define unlock_(m) pthread_mutex_unlock(m)
#define nap(ms) usleep((ms) * 1000)
static uint32_t tick(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint32_t)((uint64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000); }
#define closesock close
static int would_block(void) { return errno == EWOULDBLOCK || errno == EAGAIN || errno == EINPROGRESS || errno == EINTR; }
static void nonblocking(sock s) { fcntl(s, F_SETFL, fcntl(s, F_GETFL, 0) | O_NONBLOCK); }
static void new_guid(dp4_guid* g) { FILE* f = fopen("/dev/urandom", "rb"); if (f) { if (fread(g, 1, 16, f) != 16) memset(g, 1, 16); fclose(f); } g->b[7] = (g->b[7] & 0x0F) | 0x40; g->b[8] = (g->b[8] & 0x3F) | 0x80; }
#endif

enum {
    PORT_ASK = 47624, PORT_TCP = 2300, PORT_UDP = 2350, PORT_END = 2400,
    M_SESSION = 1, M_ASK = 2, M_ENUMREPLY = 3, M_ENUMPLAYERS = 4, M_REQUESTID = 5, M_ID = 7, M_CREATE = 8, M_DELETE = 0xB, M_PLAYERDATA = 0xF, M_ADDFORWARDREQUEST = 0x13, M_PACKET = 0x15, M_PING = 0x16,
    M_PINGREPLY = 0x17, M_YOUAREDEAD = 0x18, M_DESC = 0x1A, M_ADDFORWARDREPLY = 0x24, M_SUPERENUM = 0x29, M_ADDFORWARD = 0x2E, M_ADDFORWARDACK = 0x2F, M_PACKET2 = 0x30, M_PACKET2ACK = 0x31,
    P_SYSTEM = 1, P_NAMESERVER = 2, P_GROUP = 4, P_LOCAL = 8, P_SERVER = 0x80,             /* a player's flags on the wire */
    F_EXT = 0x80, F_BIG = 0x40, F_CMD = 0x20, F_STA = 0x10, F_EOM = 8, F_SAK = 4, F_ACK = 2, F_RLY = 1,   /* a frame's */
    VERSION = 14, SERVER_ID = 1, SERVER_INDEX = 0xFFFE,
    PART = 1388, WINDOW = 24, FLIGHT = 32,                                 /* bytes in a frame; messages, frames on their way at once */
    MAXPLAYERS = 64, MAXCONNS = 64, MAXROUTES = 48, MAXSESSIONS = 32, MAXPARTS = 48
};
#define PLAY 0x79616C70u                                                   /* 'play' */
#define OURS 0x73753464u                                                   /* 'd4us' in an address's unused bytes: this is ours */
#define SEEN 0x70693464u                                                   /* 'd4ip': and here is the address the host saw it at */

typedef struct { uint32_t ip; uint16_t port; } addr;                       /* both as on the wire */
typedef struct { sock s; addr a; int used, open, incoming, route; uint32_t born; uint8_t *in, *out; uint32_t in_n, in_room, out_n, out_room; } conn;
/* Another machine: how it names itself (Microsoft's names its address on the Internet, asked from the router), and how to reach it. */
typedef struct { int used, ours, local; addr named, tcp[4], udp[4]; int tcp_n, udp_n; uint32_t from; uint32_t last; } route;
typedef struct part { struct part* next; dp4_guid id; uint32_t have, size, born; uint8_t* data; } part;

typedef struct omsg { struct omsg* next; uint8_t id, serial, reliable; uint32_t size, acked, sent, parts, last_sent, tries, first_sent; int resent, again; uint8_t data[1]; } omsg;
typedef struct { uint8_t done; uint32_t stride, tail, last, parts, room; uint8_t *data, *got; } imsg;   /* stride: bytes of every part but the last; last: how many parts, once known; parts: here without a gap */
enum { MOSTPARTS = 1024 };
/* One direction of the reliable protocol: from one player to one machine. Numbers start at 1 and wrap at 256. */
typedef struct link { struct link* next; int outgoing, reliable; uint16_t mine, theirs; uint32_t system;
    omsg *first; uint8_t next_id; int n; double rtt, dev; uint32_t last_sak;   /* outgoing */
    uint8_t want; uint32_t bytes; imsg in[256]; } link;                     /* incoming: want is the next to give the game */
typedef struct { uint32_t id, flags, system; int used, route; uint8_t sp[32]; char short_name[128], long_name[128]; int has_short, has_long; uint32_t data_n; uint8_t data[DP4_PLAYER_DATA]; } player;   /* data: what the game keeps with a player, for all to read */
typedef struct msg { struct msg* next; uint32_t from, to, size; int fixes; uint32_t fix[3]; uint8_t data[1]; } msg;
typedef struct { int used; uint32_t need; uint32_t wait[MAXPLAYERS]; int waits; uint32_t since; int route; } joiner;   /* the host: who has not said yet that it knows the new one */

struct dp4 {
    mutex lock; thread th; int quit, started;
    sock tcp, udp, ask_udp, ask_tcp, bcast;
    uint16_t tcp_port, udp_port;
    conn c[MAXCONNS]; route r[MAXROUTES]; player p[MAXPLAYERS]; link* links; part* parts;
    char host[256]; dp4_guid app; uint32_t ask_flags, asked; int asking;
    struct { int used, route; uint32_t seen; dp4_session s; } s[MAXSESSIONS];
    int open, hosting, host_route; dp4_session sess; uint32_t me, counter;
    int waiting; uint32_t answer, answer_id;                                /* a request to the host: the command waited for, 0 = answered */
    joiner j[8];
    msg *q, **q_end; int q_n;
    int wide;                                                               /* dp4_wide */
    void (*wake)(void*); void* wake_ctx;                                    /* dp4_wake */
};
int dp4_trace;
static int g_loss;                                                          /* DP4_LOSS=percent: a bad network, for tests */

static void say(int level, const char* f, ...) {
    if (dp4_trace < level) return;
    va_list a; char b[1024]; va_start(a, f); vsnprintf(b, sizeof b, f, a); va_end(a);
    fprintf(stderr, "[dp4] %u %s\n", tick(), b);
}
static uint32_t rd(const uint8_t* p) { uint32_t v; memcpy(&v, p, 4); return v; }
static void wr(uint8_t* p, uint32_t v) { memcpy(p, &v, 4); }
static const char* show(addr a) { static char b[4][40]; static int k; char* o = b[k++ & 3]; const uint8_t* i = (const uint8_t*)&a.ip; snprintf(o, 40, "%u.%u.%u.%u:%u", i[0], i[1], i[2], i[3], ntohs(a.port)); return o; }
static struct sockaddr_in to_sa(addr a) { struct sockaddr_in s; memset(&s, 0, sizeof s); s.sin_family = AF_INET; s.sin_port = a.port; s.sin_addr.s_addr = a.ip; return s; }
static addr of_sa(const struct sockaddr_in* s) { addr a = { s->sin_addr.s_addr, s->sin_port }; return a; }
/* SOCKADDR_IN of the wire: family 2, port, address, 8 unused bytes where ours says that it is ours */
static void put_sa(uint8_t* p, addr a, uint32_t mark, uint32_t seen) { memset(p, 0, 16); p[0] = 2; memcpy(p + 2, &a.port, 2); memcpy(p + 4, &a.ip, 4); wr(p + 8, mark); wr(p + 12, seen); }
static addr get_sa(const uint8_t* p) { addr a; memcpy(&a.port, p + 2, 2); memcpy(&a.ip, p + 4, 4); return a; }

/* ---- growing buffers for system messages: everything after 'play' ---- */
typedef struct { uint8_t* p; uint32_t n, room; } buf;
static void put(buf* b, const void* d, uint32_t n) {
    if (b->n + n > b->room) { b->room = (b->n + n) * 2 + 64; b->p = (uint8_t*)realloc(b->p, b->room); }
    if (d) memcpy(b->p + b->n, d, n); else memset(b->p + b->n, 0, n);
    b->n += n;
}
static void put4(buf* b, uint32_t v) { put(b, &v, 4); }
static void put_str(buf* b, const char* s) { do { uint8_t u[2] = { (uint8_t)*s, 0 }; put(b, u, 2); } while (*s++); }   /* the game's names are 8-bit; Unicode on the wire */
static buf begin(int command) { buf b = { 0 }; put4(&b, PLAY); put4(&b, (uint32_t)command | VERSION << 16); return b; }
static uint32_t str_bytes(const char* s) { return 2 * ((uint32_t)strlen(s) + 1); }
/* Unicode from the wire, never past end; returns the bytes used, 0 if it does not end */
static uint32_t get_str(char* out, int room, const uint8_t* p, const uint8_t* end) {
    int n = 0; const uint8_t* at = p;
    for (; at + 2 <= end; at += 2) {
        unsigned c = at[0] | at[1] << 8;
        if (n < room - 1) out[n++] = c < 256 ? (char)c : '?';
        if (!c) { out[n - 1] = 0; return (uint32_t)(at + 2 - p); }
    }
    out[0] = 0; return 0;
}

/* ---- machines ---- */
static int is_local(uint32_t ip) {                                          /* this computer? then the port is not ours but another's */
    sock s = socket(AF_INET, SOCK_DGRAM, 0); struct sockaddr_in a = to_sa((addr){ ip, htons(9) }), me; socklen n = sizeof me; int r = 0;
    if (s == NOSOCK) return 0;
    if (!connect(s, (struct sockaddr*)&a, sizeof a) && !getsockname(s, (struct sockaddr*)&me, &n)) r = me.sin_addr.s_addr == ip;
    closesock(s);
    return r;
}
static int is_private(uint32_t ip) { const uint8_t* b = (const uint8_t*)&ip; return b[0] == 10 || b[0] == 127 || (b[0] == 192 && b[1] == 168) || (b[0] == 172 && (b[1] & 0xF0) == 16) || (b[0] == 169 && b[1] == 254); }
static void reach(dp4* g, addr* out, int* n, addr named, uint32_t from, int local, uint16_t base, uint16_t mine) {
    *n = 0;
    if (!named.ip || named.ip == from || !is_private(from)) { out[(*n)++] = (addr){ named.ip && !is_private(named.ip) ? named.ip : from, named.port }; return; }
    /* The name is an address on the Internet but the machine is beside us: Microsoft's DirectPlay had the router
     * open a port. The router seldom leads back into its own network, so take the ports DirectPlay uses here. */
    for (int k = 0; k < 8 && *n < 3; k++) {
        int taken = local && base + k == mine;                              /* several players on one computer: not the ports known to be another's */
        for (int i = 0; i < MAXROUTES; i++) { route* r = &g->r[i]; if (r->used && r->from == from) taken |= (r->tcp_n == 1 && ntohs(r->tcp[0].port) == base + k) || (r->udp_n == 1 && ntohs(r->udp[0].port) == base + k); }
        if (!taken) out[(*n)++] = (addr){ from, htons((uint16_t)(base + k)) };
    }
}
static int route_of(dp4* g, addr named, uint32_t from, uint32_t mark, uint32_t seen) {
    int free_ = -1;
    if (mark == SEEN && seen) from = seen;
    for (int i = 0; i < MAXROUTES; i++) {
        route* r = &g->r[i];
        if (!r->used) { if (free_ < 0) free_ = i; continue; }
        if (r->named.port == named.port && ((r->named.ip == named.ip && named.ip) || (r->from == from && (!named.ip || !r->named.ip || r->named.ip == named.ip || named.ip == from)))) { r->last = tick(); return i; }
    }
    if (free_ < 0) return -1;
    route* r = &g->r[free_]; memset(r, 0, sizeof *r);
    r->used = 1; r->named = named; r->from = from; r->last = tick(); r->ours = mark == OURS; r->local = is_local(from);
    reach(g, r->tcp, &r->tcp_n, named, from, r->local, PORT_TCP, g->tcp_port);
    say(1, "machine %d: %s%s, to be reached at %s%s", free_, r->ours ? "ours, " : "", show(named), show(r->tcp[0]), r->tcp_n > 1 ? " and the next ports" : "");
    return free_;
}
static void route_udp(dp4* g, int k, addr named) { route* r = &g->r[k]; if (k >= 0 && !r->udp_n) { reach(g, r->udp, &r->udp_n, named, r->from, r->local, PORT_UDP, g->udp_port); say(1, "machine %d: UDP at %s", k, show(r->udp[0])); } }

/* ---- TCP ---- */
static void conn_drop(dp4* g, conn* c) { (void)g; if (!c->used) return; closesock(c->s); free(c->in); free(c->out); memset(c, 0, sizeof *c); }
static conn* conn_new(dp4* g, sock s, addr a, int open, int incoming) {
    for (int i = 0; i < MAXCONNS; i++) if (!g->c[i].used) {
        conn* c = &g->c[i]; int on = 1; memset(c, 0, sizeof *c); c->used = 1; c->s = s; c->a = a; c->open = open; c->incoming = incoming; c->route = -1; c->born = tick();
        nonblocking(s); setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (const char*)&on, sizeof on);
        return c;
    }
    closesock(s); return NULL;
}
static conn* conn_to(dp4* g, addr a) {
    sock s = socket(AF_INET, SOCK_STREAM, 0); struct sockaddr_in sa = to_sa(a);
    if (s == NOSOCK) return NULL;
    conn* c = conn_new(g, s, a, 0, 0);
    if (c && connect(s, (struct sockaddr*)&sa, sizeof sa) && !would_block()) { conn_drop(g, c); return NULL; }
    return c;
}
static void conn_flush(dp4* g, conn* c) {
    while (c->used && c->open && c->out_n) {
        int n = (int)send(c->s, (const char*)c->out, (int)c->out_n, 0);
        if (n <= 0) { if (n < 0 && would_block()) return; conn_drop(g, c); return; }
        c->out_n -= n; memmove(c->out, c->out + n, c->out_n);
    }
}
static void conn_put(dp4* g, conn* c, const void* d, uint32_t n) {
    if (c->out_n + n > c->out_room) { c->out_room = (c->out_n + n) * 2; c->out = (uint8_t*)realloc(c->out, c->out_room); }
    memcpy(c->out + c->out_n, d, n); c->out_n += n; conn_flush(g, c);
}
/* The 20 bytes before 'play': size and 0xFAB, then where this machine listens. No address: whoever gets it sees where it comes from. */
static buf framed(dp4* g, const buf* m) {
    buf f = { 0 }; uint8_t sa[16]; put_sa(sa, (addr){ 0, htons(g->tcp_port) }, OURS, 0);
    put4(&f, (m->n + 20) | 0xFAB00000u); put(&f, sa, 16); put(&f, m->p, m->n);
    return f;
}
static void sys_send(dp4* g, int k, buf* m, int wrap) {                     /* takes m */
    if (k < 0) { free(m->p); return; }
    route* r = &g->r[k]; int sent = 0;
    say(2, "to machine %d: command %X, %u bytes", k, rd(m->p + 4) & 0xFFFF, m->n);
    if (wrap) {                                                             /* DPSP_MSG_PACKET in one part, as dplayx.dll does with the protocol on */
        buf w = begin(M_PACKET); dp4_guid id; new_guid(&id);
        put(&w, &id, 16); put4(&w, 0); put4(&w, m->n); put4(&w, 0); put4(&w, 1); put4(&w, m->n); put4(&w, 0); put(&w, m->p, m->n);
        free(m->p); *m = w;
    }
    buf f = framed(g, m); free(m->p); m->p = NULL;
    if (r->ours) for (int i = 0; i < MAXCONNS && !sent; i++) if (g->c[i].used && g->c[i].open && g->c[i].route == k) { conn_put(g, &g->c[i], f.p, f.n); sent = 1; }   /* ours reads on every connection: no way back through a router needed */
    if (!sent && r->tcp_n) {                                                /* one guess at a time; conn_failed goes on to the next */
        conn* c = NULL;
        for (int i = 0; i < MAXCONNS && !c; i++) if (g->c[i].used && !g->c[i].incoming && g->c[i].route == k && g->c[i].a.ip == r->tcp[0].ip && g->c[i].a.port == r->tcp[0].port) c = &g->c[i];
        if (!c && (c = conn_to(g, r->tcp[0]))) c->route = k;
        if (c) conn_put(g, c, f.p, f.n);
    }
    free(f.p);
}

static void conn_failed(dp4* g, conn* c) {                                  /* what was to be said is said at the next port */
    int k = c->route; uint8_t* out = c->out; uint32_t n = c->out_n; addr a = c->a; c->out = NULL; conn_drop(g, c);
    if (k >= 0 && g->r[k].tcp_n > 1 && g->r[k].tcp[0].ip == a.ip && g->r[k].tcp[0].port == a.port) {
        route* r = &g->r[k]; memmove(r->tcp, r->tcp + 1, --r->tcp_n * sizeof *r->tcp);
        conn* d = conn_to(g, r->tcp[0]); if (d) { d->route = k; if (n) conn_put(g, d, out, n); }
    }
    free(out);
}

/* ---- messages for the game ---- */
static void give(dp4* g, uint32_t from, uint32_t to, const void* d, uint32_t n, int fixes, const uint32_t* fix) {
    msg* m = (msg*)calloc(1, sizeof *m + n); m->from = from; m->to = to; m->size = n; memcpy(m->data, d, n); m->fixes = fixes; if (fixes) memcpy(m->fix, fix, fixes * 4);
    *g->q_end = m; g->q_end = &m->next; g->q_n++; if (g->wake) g->wake(g->wake_ctx);
}
static void give_all(dp4* g, const buf* b, int fixes, const uint32_t* fix, uint32_t but) {   /* a system message, to each player here */
    for (int i = 0; i < MAXPLAYERS; i++) { player* p = &g->p[i]; if (p->used && !(p->flags & P_SYSTEM) && p->route < 0 && p->id != but) give(g, 0, p->id, b->p, b->n, fixes, fix); }
}
static uint32_t count(dp4* g) { uint32_t n = 0; for (int i = 0; i < MAXPLAYERS; i++) n += g->p[i].used && !(g->p[i].flags & P_SYSTEM); return n; }
static uint32_t api_flags(const player* p) { return p->id == SERVER_ID ? DP4_PLAYER_SERVER : 0; }
/* A name in a message for the game: 8-bit letters, or 16-bit ones if it has the other interface. */
static uint32_t game_bytes(const dp4* g, const char* s) { return ((uint32_t)strlen(s) + 1) << (g->wide != 0); }
static void put_game(const dp4* g, buf* b, const char* s) { if (g->wide) put_str(b, s); else put(b, s, (uint32_t)strlen(s) + 1); }
void dp4_wide(dp4* g, int on) { g->wide = on; }
int dp4_is_wide(const dp4* g) { return g->wide; }
const char* dp4_name_in(const dp4* g, char out[128], const void* name) {
    const uint8_t* p = (const uint8_t*)name; int i = 0;
    if (!p) return NULL;
    if (g->wide) for (; i < 127 && (p[2 * i] || p[2 * i + 1]); i++) out[i] = p[2 * i + 1] ? '?' : (char)p[2 * i];
    else for (; i < 127 && p[i]; i++) out[i] = (char)p[i];
    out[i] = 0; return out;
}
uint32_t dp4_name_out(const dp4* g, void* out, const char* name) {
    uint8_t* p = (uint8_t*)out; uint32_t n = (uint32_t)strlen(name); if (n > 127) n = 127;
    if (!g->wide) { memcpy(p, name, n); p[n] = 0; return n + 1; }
    for (uint32_t i = 0; i <= n; i++) p[2 * i] = i < n ? (uint8_t)name[i] : 0, p[2 * i + 1] = 0;
    return 2 * n + 2;
}
static int put_name(const dp4* g, buf* b, uint32_t* fix, const player* p, uint32_t after) {   /* DPNAME; the strings go behind the structure, the pointers are made in dp4_receive */
    int n = 0; uint32_t at = after;
    put4(b, 16); put4(b, 0);
    if (p->has_short) { fix[n++] = b->n; put4(b, at); at += game_bytes(g, p->short_name); } else put4(b, 0);
    if (p->has_long) { fix[n++] = b->n; put4(b, at); } else put4(b, 0);
    return n;
}
static void tell_player(dp4* g, const player* p, int gone) {
    buf b = { 0 }; uint32_t fix[3] = { 0 }; int n; uint32_t names = (p->has_short ? game_bytes(g, p->short_name) : 0) + (p->has_long ? game_bytes(g, p->long_name) : 0);
    if (p->flags & P_SYSTEM) return;
    if (gone) { put4(&b, 5); put4(&b, 1); put4(&b, p->id); put(&b, NULL, 8); put4(&b, p->data_n ? 52 + names : 0); put4(&b, p->data_n); n = put_name(g, &b, fix, p, 52); if (p->data_n) fix[n++] = 20; }
    else { put4(&b, 3); put4(&b, 1); put4(&b, p->id); put4(&b, count(g)); put4(&b, p->data_n ? 48 + names : 0); put4(&b, p->data_n); n = put_name(g, &b, fix, p, 48); if (p->data_n) fix[n++] = 16; }
    put4(&b, 0); put4(&b, api_flags(p));
    if (p->has_short) put_game(g, &b, p->short_name);
    if (p->has_long) put_game(g, &b, p->long_name);
    put(&b, p->data, p->data_n);
    give_all(g, &b, n, fix, p->id); free(b.p);
}
static void tell_data(dp4* g, const player* p) {                            /* DPMSG_SETPLAYERORGROUPDATA */
    buf b = { 0 }; uint32_t fix = 12;
    put4(&b, 0x102); put4(&b, 1); put4(&b, p->id); put4(&b, p->data_n ? 20 : 0); put4(&b, p->data_n); put(&b, p->data, p->data_n);
    give_all(g, &b, p->data_n != 0, &fix, 0); free(b.p);   /* to the one who set it, too: so does Microsoft's (recorded with Settlers 3) */
}
static void tell_desc(dp4* g) {
    buf b = { 0 }; uint32_t fix = 4 + 48; dp4_desc d = g->sess.d; d.name = 84; d.password = 0;
    put4(&b, 0x104); put(&b, &d, 80); put_game(g, &b, g->sess.name); give_all(g, &b, 1, &fix, 0); free(b.p);
}
static void tell_lost(dp4* g) { buf b = { 0 }; put4(&b, 0x31); give_all(g, &b, 0, NULL, 0); free(b.p); }

/* ---- players ---- */
static player* find(dp4* g, uint32_t id) { for (int i = 0; i < MAXPLAYERS; i++) if (g->p[i].used && g->p[i].id == id) return &g->p[i]; return NULL; }
static uint16_t index_of(dp4* g, uint32_t id) { return id == SERVER_ID ? SERVER_INDEX : (uint16_t)(id ^ g->sess.d.key); }
static player* by_index(dp4* g, uint16_t ix) { for (int i = 0; i < MAXPLAYERS; i++) if (g->p[i].used && index_of(g, g->p[i].id) == ix) return &g->p[i]; return NULL; }
static player* player_new(dp4* g, uint32_t id, uint32_t flags, uint32_t system, int k) {
    player* p = find(g, id);
    for (int i = 0; i < MAXPLAYERS && !p; i++) if (!g->p[i].used) p = &g->p[i];
    if (!p) return NULL;
    memset(p, 0, sizeof *p); p->used = 1; p->id = id; p->flags = flags; p->system = system; p->route = k;
    return p;
}
static void link_free(link* l) { while (l->first) { omsg* m = l->first; l->first = m->next; free(m); } for (int i = 0; i < 256; i++) { free(l->in[i].data); free(l->in[i].got); } free(l); }
static void links_drop(dp4* g, uint32_t system, int all) {
    for (link** l = &g->links; *l;) if (all || (*l)->system == system) { link* d = *l; *l = d->next; link_free(d); } else l = &(*l)->next;
}
static void player_gone(dp4* g, uint32_t id) {
    player* p = find(g, id), was;
    if (!p) return;
    was = *p; p->used = 0; g->sess.d.players = count(g);
    say(1, "player %X is gone", id);
    if (was.flags & P_SYSTEM) { for (int i = 0; i < MAXPLAYERS; i++) if (g->p[i].used && g->p[i].system == id) player_gone(g, g->p[i].id); links_drop(g, id, 0); }
    tell_player(g, &was, 1);
    if ((was.flags & P_NAMESERVER) && was.route >= 0) tell_lost(g);         /* no moving of the host to another player: the game does not ask for it (DPSESSION_MIGRATEHOST) */
}
static void machine_gone(dp4* g, int k) {                                   /* its connection broke */
    for (int i = 0; i < MAXPLAYERS; i++) if (g->p[i].used && (g->p[i].flags & P_SYSTEM) && g->p[i].route == k) player_gone(g, g->p[i].id);
}
static uint32_t id_new(dp4* g) {                                            /* [MC-DPL4CS] 3.2.5.4: a free index, a count above it, both mixed with the session's key */
    static uint32_t held[32], held_at[32];
    for (uint32_t ix = 0; ix < 0xFFF0; ix++) {
        int taken = 0;
        for (int i = 0; i < MAXPLAYERS; i++) taken |= g->p[i].used && index_of(g, g->p[i].id) == ix;
        for (int i = 0; i < 32; i++) taken |= held_at[i] && (int32_t)(tick() - held_at[i]) < 20000 && (uint16_t)(held[i] ^ g->sess.d.key) == ix && (held[i] >> 16) != 0;
        if (taken) continue;
        uint32_t id = ((g->counter += 0x10000) | ix) ^ g->sess.d.key; int o = 0;
        for (int i = 0; i < 32; i++) if (held_at[o] && (!held_at[i] || (int32_t)(held_at[i] - held_at[o]) < 0)) o = i;
        held[o] = id; held_at[o] = tick() | 1;
        return id;
    }
    return 0;
}

/* DPLAYI_PACKEDPLAYER */
static void put_packed(buf* b, const player* p) {
    uint32_t s = p->has_short ? str_bytes(p->short_name) : 0, l = p->has_long ? str_bytes(p->long_name) : 0;
    put4(b, 48 + s + l + 32 + p->data_n); put4(b, p->flags | P_LOCAL | (p->id == SERVER_ID ? P_SERVER : 0)); put4(b, p->id); put4(b, s); put4(b, l); put4(b, 32); put4(b, p->data_n); put4(b, 0); put4(b, p->system); put4(b, 48); put4(b, VERSION); put4(b, 0);
    if (s) put_str(b, p->short_name);
    if (l) put_str(b, p->long_name);
    put(b, p->sp, 32);
    put(b, p->data, p->data_n);
}
static int route_of_sp(dp4* g, const uint8_t* sp, int via) {                /* the machine whose addresses these are, heard of through via */
    addr t = get_sa(sp); int k = route_of(g, t, t.ip ? t.ip : via >= 0 ? g->r[via].from : 0, rd(sp + 8), rd(sp + 12));
    route_udp(g, k, get_sa(sp + 16)); return k;
}
static player* get_packed(dp4* g, const uint8_t* p, uint32_t n, int via, int is_via) {
    if (n < 48) return NULL;
    uint32_t s = rd(p + 12), l = rd(p + 16), sp = rd(p + 20), dn = rd(p + 24), fixed = rd(p + 36), sys = rd(p + 32), id = rd(p + 8), fl = rd(p + 4) & 7;
    if (fixed < 48 || fixed > n || s > n || l > n || sp > n || dn > n || fixed + s + l + sp + dn > n) return NULL;
    int k = via;
    if (sp >= 32 && !is_via) k = route_of_sp(g, p + fixed + s + l, via);
    else if (sp >= 32) route_udp(g, via, get_sa(p + fixed + s + l + 16));
    player* old = find(g, id);
    if (old && old->route < 0) return NULL;                                 /* nobody else may name ours */
    int known = old != NULL;
    player* q = player_new(g, id, fl, sys, k);
    if (!q) return NULL;
    if (s) q->has_short = get_str(q->short_name, sizeof q->short_name, p + fixed, p + fixed + s) != 0;
    if (l) q->has_long = get_str(q->long_name, sizeof q->long_name, p + fixed + s, p + fixed + s + l) != 0;
    if (sp >= 32) memcpy(q->sp, p + fixed + s + l, 32);
    if (dn <= sizeof q->data) { q->data_n = dn; memcpy(q->data, p + fixed + s + l + sp, dn); } else say(1, "player %X: %u bytes of data are too many", id, dn);
    q->used = known ? 2 : 1;
    return q;
}
/* As the host passes a machine's addresses on: with the address it was seen at. Where Microsoft's named one of the
 * Internet, that stays (its own kind can translate it) and the seen one goes into the unused bytes, for ours. */
static void fill_sp(dp4* g, player* p) {
    if (p->route < 0) return;
    route* r = &g->r[p->route];
    for (int i = 0; i < 32; i += 16) { addr a = get_sa(p->sp + i); if (!a.ip) { memcpy(p->sp + i + 4, &r->from, 4); wr(p->sp + i + 8, r->ours ? OURS : 0); } else if (!r->ours) { wr(p->sp + i + 8, SEEN); wr(p->sp + i + 12, r->from); } }
}
static void own_sp(dp4* g, uint8_t* sp) { put_sa(sp, (addr){ 0, htons(g->tcp_port) }, OURS, 0); put_sa(sp + 16, (addr){ 0, htons(g->udp_port) }, OURS, 0); }

/* Everything a newcomer has to know: DPSP_MSG_SUPERENUMPLAYERSREPLY */
static void send_everything(dp4* g, int k) {
    buf b = begin(M_SUPERENUM); uint32_t n = 0, name = str_bytes(g->sess.name); dp4_desc d = g->sess.d;
    for (int i = 0; i < MAXPLAYERS; i++) n += g->p[i].used != 0;
    d.name = d.password = 0; d.players = count(g);
    put4(&b, n); put4(&b, 0); put4(&b, 36 + 80 + name); put4(&b, 0); put4(&b, 36); put4(&b, 36 + 80); put4(&b, 0); put(&b, &d, 80); put_str(&b, g->sess.name);
    for (int i = 0; i < MAXPLAYERS; i++) if (g->p[i].used) {
        player* p = &g->p[i]; uint8_t len = 32;
        put4(&b, 16); put4(&b, (p->flags & (P_SYSTEM | P_NAMESERVER)) | P_GROUP | (p->route < 0 ? P_LOCAL : 0) | (p->id == SERVER_ID ? P_SERVER : 0));   /* P_SERVER: player 1's number is not mixed with the key; without it Microsoft's joiner crashes */ put4(&b, p->id); put4(&b, (uint32_t)(4 | (p->has_short ? 1 : 0) | (p->has_long ? 2 : 0) | (p->data_n ? 0x30 : 0)));
        put4(&b, p->flags & P_SYSTEM ? VERSION : p->system);
        if (p->has_short) put_str(&b, p->short_name);
        if (p->has_long) put_str(&b, p->long_name);
        if (p->data_n) { put4(&b, p->data_n); put(&b, p->data, p->data_n); }
        put(&b, &len, 1); put(&b, p->sp, 32);
    }
    sys_send(g, k, &b, 0);
}
static uint32_t field(const uint8_t** p, const uint8_t* end, int code) { uint32_t v = 0; int n = code == 3 ? 4 : code; if (*p + n > end) { *p = end + 1; return 0; } memcpy(&v, *p, n); *p += n; return v; }
static int get_everything(dp4* g, const uint8_t* m, uint32_t n, int k) {
    if (n < 36 + 80) return 0;
    uint32_t players = rd(m + 8), at = rd(m + 16), desc = rd(m + 24), name = rd(m + 28); const uint8_t *p, *end = m + n;
    if (at > n || desc > n - 80 || name >= n) return 0;
    memcpy(&g->sess.d, m + desc, 80); g->sess.name[0] = 0;
    if (name) get_str(g->sess.name, sizeof g->sess.name, m + name, end);
    p = m + at;
    for (uint32_t i = 0; i < players; i++) {
        if (p + 20 > end) return 0;
        uint32_t size = rd(p), fl = rd(p + 4), id = rd(p + 8), mask = rd(p + 12), sys = rd(p + 16), len; player t; memset(&t, 0, sizeof t);
        if (size < 16 || p + size + 4 > end) return 0;
        p += size + 4;
        if (mask & 1) { len = get_str(t.short_name, sizeof t.short_name, p, end); if (!len) return 0; p += len; t.has_short = 1; }
        if (mask & 2) { len = get_str(t.long_name, sizeof t.long_name, p, end); if (!len) return 0; p += len; t.has_long = 1; }
        if (mask >> 4 & 3) { len = field(&p, end, mask >> 4 & 3); if (p > end || len > (uint32_t)(end - p)) return 0; if (len <= sizeof t.data) { t.data_n = len; memcpy(t.data, p, len); } p += len; }
        if (mask >> 2 & 3) { len = field(&p, end, mask >> 2 & 3); if (p > end || len > (uint32_t)(end - p)) return 0; if (len >= 32) memcpy(t.sp, p, 32); p += len; }
        if (id == g->me) continue;
        int via = fl & P_NAMESERVER ? k : -1;
        if (via < 0 && !(fl & P_SYSTEM)) { player* s = find(g, sys); if (s) via = s->route; }
        if (via < 0) via = route_of_sp(g, t.sp, k); else if (!g->r[via].udp_n) route_udp(g, via, get_sa(t.sp + 16));
        player* q = player_new(g, id, fl & 7, fl & P_SYSTEM ? id : sys, via);
        if (!q) return 0;
        q->has_short = t.has_short; q->has_long = t.has_long; memcpy(q->short_name, t.short_name, sizeof t.short_name); memcpy(q->long_name, t.long_name, sizeof t.long_name); memcpy(q->sp, t.sp, 32); q->data_n = t.data_n; memcpy(q->data, t.data, t.data_n);
        say(1, "player %X of %X, flags %X, '%s'", id, q->system, fl, q->short_name);
    }
    return 1;
}
static void to_machines(dp4* g, const buf* b, int but) {                   /* a system message to every other machine */
    for (int i = 0; i < MAXPLAYERS; i++) { player* p = &g->p[i]; if (p->used && (p->flags & P_SYSTEM) && p->route >= 0 && p->route != but) { buf c = { 0 }; put(&c, b->p, b->n); sys_send(g, p->route, &c, 1); } }
}

/* ---- the system messages that arrive ---- */
static void joined(dp4* g, joiner* j) { j->used = 0; send_everything(g, j->route); }
static void got_ask(dp4* g, const uint8_t* m, uint32_t n, addr from, conn* c, int via_udp) {   /* m from its size on */
    if (!g->open || !g->hosting || n < 52 || memcmp(m + 28, &g->sess.d.app, 16)) return;
    uint32_t want = rd(m + 48);
    if (!(want & 2) && ((g->sess.d.flags & DP4_SESSION_JOINDISABLED) || (g->sess.d.max_players && count(g) >= g->sess.d.max_players))) return;
    buf b = begin(M_SESSION); dp4_desc d = g->sess.d; d.name = d.password = 0; d.players = count(g);
    put(&b, &d, 80); put4(&b, 92); put_str(&b, g->sess.name);
    addr named = get_sa(m + 4); int ours = rd(m + 12) == OURS;
    if (ours && (c || via_udp)) {                                          /* ours waits for the answer where it asked: works through routers */
        buf f = framed(g, &b); free(b.p);
        if (c) conn_put(g, c, f.p, f.n); else { struct sockaddr_in sa = to_sa(from); sendto(g->ask_udp, (const char*)f.p, (int)f.n, 0, (struct sockaddr*)&sa, sizeof sa); }
        free(f.p); return;
    }
    sys_send(g, route_of(g, named, from.ip, rd(m + 12), rd(m + 16)), &b, 0);
}
static void got_session(dp4* g, const uint8_t* p, uint32_t n, int k) {
    dp4_session s; uint32_t name; int slot = -1; memset(&s, 0, sizeof s);
    if (n < 92 || k < 0) return;
    memcpy(&s.d, p + 8, 80); name = rd(p + 88);
    if (memcmp(&s.d.app, &g->app, 16)) return;
    if (name && name < n) get_str(s.name, sizeof s.name, p + name, p + n);
    for (int i = MAXSESSIONS - 1; i >= 0; i--) if (!g->s[i].used) slot = i;
    for (int i = 0; i < MAXSESSIONS; i++) if (g->s[i].used && !memcmp(&g->s[i].s.d.instance, &s.d.instance, 16)) slot = i;
    if (slot < 0) return;
    if (!g->s[slot].used) say(1, "session '%s' at machine %d", s.name, k);
    g->s[slot].used = 1; g->s[slot].s = s; g->s[slot].seen = tick();
    if (!g->open) g->s[slot].route = k;
}
static void got_part(dp4* g, const uint8_t* p, uint32_t n, int k, int want_ack);
static void got_system(dp4* g, const uint8_t* p, uint32_t n, int k) {      /* p at 'play' */
    if (n < 8 || rd(p) != PLAY || k < 0) return;
    int cmd = rd(p + 4) & 0xFFFF;
    say(2, "from machine %d: command %X, %u bytes", k, cmd, n);
    switch (cmd) {
    case M_SESSION: got_session(g, p, n, k); return;
    case M_PACKET: case M_PACKET2: got_part(g, p, n, k, cmd == M_PACKET2); return;
    case M_REQUESTID: {
        if (!g->open || !g->hosting || n < 12) return;
        uint32_t system = rd(p + 8) & P_SYSTEM, why = 0, id = 0; buf b = begin(M_ID);
        if ((system && (g->sess.d.flags & DP4_SESSION_JOINDISABLED)) || (g->sess.d.flags & 1) || (g->sess.d.max_players && count(g) >= g->sess.d.max_players)) why = DP4_NONEWPLAYERS;
        else id = id_new(g);
        put4(&b, id); put(&b, NULL, 24 + 8); put4(&b, why); sys_send(g, k, &b, 0); return;
    }
    case M_ID:
        if (g->waiting != M_ID || n < 48) return;
        g->answer_id = rd(p + 8); g->answer = rd(p + 44); g->waiting = 0; return;
    case M_ADDFORWARDREQUEST: {
        if (!g->open || !g->hosting || n < 28 + 48) return;
        uint32_t at = rd(p + 20); if (at > n - 48) return;
        player* q = get_packed(g, p + at, n - at, k, 1); if (!q || !(q->flags & P_SYSTEM)) return;
        q->used = 1; q->system = q->id; fill_sp(g, q); say(1, "machine %d joins as %X", k, q->id);
        joiner* j = NULL; for (int i = 0; i < 8 && !j; i++) if (!g->j[i].used) j = &g->j[i];
        if (!j) { send_everything(g, k); return; }
        memset(j, 0, sizeof *j); j->used = 1; j->need = q->id; j->since = tick(); j->route = k;
        for (int i = 0; i < MAXPLAYERS; i++) { player* o = &g->p[i];
            if (o->used && (o->flags & P_SYSTEM) && o->route >= 0 && o->id != q->id) {
                buf b = begin(M_ADDFORWARD); put4(&b, o->id); put4(&b, q->id); put4(&b, 0); put4(&b, 28); put4(&b, 0); put_packed(&b, q); sys_send(g, o->route, &b, 1); j->wait[j->waits++] = o->id; } }
        if (!j->waits) joined(g, j);
        return;
    }
    case M_ADDFORWARD: {
        if (!g->open || n < 28 + 48) return;
        uint32_t at = rd(p + 20); if (at > n - 48) return;
        player* q = get_packed(g, p + at, n - at, k, 0); if (q) { q->used = 1; if (q->flags & P_SYSTEM) q->system = q->id; }
        buf b = begin(M_ADDFORWARDACK); put4(&b, rd(p + 12)); sys_send(g, k, &b, 1); return;
    }
    case M_ENUMPLAYERS: {                                                   /* who plays there, asked before joining: Settlers 3 lists the names */
        if (!g->open || !g->hosting) return;
        buf b = begin(M_ENUMREPLY); uint32_t name = str_bytes(g->sess.name); dp4_desc d = g->sess.d; d.name = d.password = 0; d.players = count(g);
        put4(&b, d.players); put4(&b, 0); put4(&b, 36 + 80 + name); put4(&b, 0); put4(&b, 36); put4(&b, 36 + 80); put4(&b, 0); put(&b, &d, 80); put_str(&b, g->sess.name);
        for (int i = 0; i < MAXPLAYERS; i++) if (g->p[i].used && !(g->p[i].flags & P_SYSTEM)) put_packed(&b, &g->p[i]);
        sys_send(g, k, &b, 0); return;
    }
    case M_ADDFORWARDACK:
        if (n < 12) return;
        for (int i = 0; i < 8; i++) { joiner* j = &g->j[i]; if (!j->used || j->need != rd(p + 8)) continue;
            for (int w = 0; w < j->waits; w++) { player* o = find(g, j->wait[w]); if (!o || o->route == k) { j->wait[w] = j->wait[--j->waits]; w--; } }
            if (!j->waits) joined(g, j); }
        return;
    case M_ADDFORWARDREPLY: if (g->waiting == M_SUPERENUM && n >= 12) { g->answer = rd(p + 8) ? rd(p + 8) : DP4_GENERIC; g->waiting = 0; } return;
    case M_SUPERENUM:
        if (g->waiting != M_SUPERENUM) return;
        g->answer = get_everything(g, p, n, k) ? 0 : DP4_GENERIC; g->waiting = 0; return;
    case M_CREATE: case 0x38: {                                            /* 0x38: the same again, to be sure ([MC-DPL4CS] 2.2.22) */
        if (!g->open || n < 28 + 48) return;
        uint32_t at = rd(p + 20); if (at > n - 48) return;
        player* q = get_packed(g, p + at, n - at, k, 1); if (!q) return;
        int known = q->used == 2; q->used = 1; player* sys = find(g, q->system); if (sys && sys->route >= 0) q->route = sys->route;
        fill_sp(g, q); g->sess.d.players = count(g); if (!known) { say(1, "player %X '%s'", q->id, q->short_name); tell_player(g, q, 0); }
        return;
    }
    case M_DELETE: { if (n < 16) return; player* q = find(g, rd(p + 12)); if (q && q->route == k) player_gone(g, q->id); return; }
    case M_PLAYERDATA: {                                                    /* DPSP_MSG_PLAYERDATACHANGED */
        if (!g->open || n < 24) return;
        player* q = find(g, rd(p + 12)); uint32_t size = rd(p + 16), at = rd(p + 20);
        if (!q || q->route < 0 || q->route != k || at > n || size > n - at || size > sizeof q->data) { say(1, "player data of %X, %u bytes at %u, of a message of %u, from machine %d (the player is at %d): left out", rd(p + 12), size, at, n, k, q ? q->route : -2); return; }
        q->data_n = size; memcpy(q->data, p + at, size); tell_data(g, q); return;
    }
    case M_DESC: {
        if (!g->open || g->hosting || n < 20 + 80 || k != g->host_route) return;
        uint32_t name = rd(p + 12); memcpy(&g->sess.d, p + 20, 80); g->sess.name[0] = 0;
        if (name && name < n) get_str(g->sess.name, sizeof g->sess.name, p + name, p + n);
        g->sess.d.players = count(g); tell_desc(g); return;
    }
    case M_PING: if (n >= 16) { buf b = begin(M_PINGREPLY); put(&b, p + 8, 8); sys_send(g, k, &b, 0); } return;
    case M_YOUAREDEAD: if (g->open && !g->hosting && k == g->host_route) tell_lost(g); return;
    default: say(1, "command %X from machine %d is not known here", cmd, k);
    }
}
static void got_part(dp4* g, const uint8_t* p, uint32_t n, int k, int want_ack) {   /* DPSP_MSG_PACKET, DPSP_MSG_PACKET2_DATA */
    if (n < 48) return;
    uint32_t index = rd(p + 24), len = rd(p + 28), at = rd(p + 32), total = rd(p + 36), size = rd(p + 40);
    if (len > n - 48 || size > 1 << 20 || at > size || len > size - at || !total) return;
    if (want_ack) { buf b = begin(M_PACKET2ACK); put(&b, p + 8, 16); put4(&b, index); sys_send(g, k, &b, 0); }
    if (total == 1) { got_system(g, p + 48, len, k); return; }
    part** l = &g->parts; while (*l && memcmp(&(*l)->id, p + 8, 16)) l = &(*l)->next;
    part* t = *l;
    if (!t) { t = (part*)calloc(1, sizeof *t); memcpy(&t->id, p + 8, 16); t->size = size; t->data = (uint8_t*)calloc(1, size + 1); t->born = tick(); *l = t; }
    if (at + len > t->size || at != t->have) return;                        /* TCP and one after another: in order */
    memcpy(t->data + at, p + 48, len); t->have += len;
    if (t->have == t->size) { *l = t->next; uint8_t* d = t->data; uint32_t s = t->size; free(t); got_system(g, d, s, k); free(d); }
}
/* A session of Microsoft's without its reliable protocol (DPSESSION_DIRECTPLAYPROTOCOL not set, as Settlers 3 opens
 * them): the game's messages go as they are, who from and to whom before them, by TCP the guaranteed ones and by UDP the
 * others. Only ours as the joiner meets it: a host of ours always sets the flag. */
static int plain(dp4* g) { return g->open && !(g->sess.d.flags & DP4_SESSION_PROTOCOL); }
static void got_message(dp4* g, const uint8_t* d, uint32_t n, uint32_t sender);
static void got_plain(dp4* g, const uint8_t* d, uint32_t n) {
    player* p; if (!plain(g) || n < 9 || !(p = find(g, rd(d))) || p->route < 0) return;
    got_message(g, d, n, p->id);
}
static void conn_read(dp4* g, conn* c) {
    for (;;) {
        if (c->in_room - c->in_n < 4096) { c->in_room = c->in_room * 2 + 8192; c->in = (uint8_t*)realloc(c->in, c->in_room); }
        int n = (int)recv(c->s, (char*)c->in + c->in_n, (int)(c->in_room - c->in_n), 0), k = c->route;
        if (n <= 0) {
            if (n < 0 && would_block()) return;
            int ours = k >= 0 && g->r[k].ours, others = 0; conn_drop(g, c);
            for (int i = 0; i < MAXCONNS; i++) others |= g->c[i].used && g->c[i].route == k;
            /* Microsoft's never tells the game about a player whose program died; with ours at the other end we know it. */
            if (ours && !others && g->open) machine_gone(g, k);
            return;
        }
        c->in_n += n;
        while (c->used && c->in_n >= 28) {
            uint32_t size = rd(c->in) & 0xFFFFF;
            if ((rd(c->in) >> 20) < 0xBAB || size < 28) { conn_drop(g, c); return; }   /* not DirectPlay */
            if (c->in_n < size) break;
            uint8_t* m = (uint8_t*)malloc(size); memcpy(m, c->in, size); c->in_n -= size; memmove(c->in, c->in + size, c->in_n);
            if (rd(m + 20) == PLAY && (rd(m + 24) & 0xFFFF) == M_ASK) got_ask(g, m, size, c->a, c, 0);
            else { int r = route_of(g, get_sa(m + 4), c->a.ip, rd(m + 12), rd(m + 16)); if (c->route < 0) c->route = r; if (rd(m + 20) == PLAY) got_system(g, m + 20, size - 20, r); else got_plain(g, m + 20, size - 20); }
            free(m);
        }
        if (!c->used) return;
    }
}

/* ---- the reliable protocol ---- */
static int put_index(uint8_t* p, uint16_t v) { int n = 0; while (v > 127) { p[n++] = (uint8_t)(v | 0x80); v >>= 7; } p[n++] = (uint8_t)v; return n; }
static int get_index(const uint8_t* p, int n, uint16_t* v) { uint32_t r = 0; for (int i = 0; i < 3 && i < n; i++) { r |= (uint32_t)(p[i] & 0x7F) << 7 * i; if (!(p[i] & 0x80)) { *v = (uint16_t)r; return i + 1; } } return 0; }
static link* link_get(dp4* g, int outgoing, int reliable, uint16_t mine, uint16_t theirs, uint32_t system) {
    link* l; for (l = g->links; l; l = l->next) if (l->outgoing == outgoing && l->reliable == reliable && l->mine == mine && l->theirs == theirs && l->system == system) return l;
    l = (link*)calloc(1, sizeof *l); l->outgoing = outgoing; l->reliable = reliable; l->mine = mine; l->theirs = theirs; l->system = system; l->next_id = l->want = 1; l->rtt = 150; l->dev = 50;
    l->next = g->links; g->links = l; return l;
}
static int lose(void) { static uint32_t s = 1; s = s * 1103515245u + 12345u; return g_loss && (int)(s >> 16) % 100 < g_loss; }
static void udp_send(dp4* g, int k, const uint8_t* p, int n) {
    if (k < 0 || lose()) return;
    route* r = &g->r[k];
    if (r->udp_n) { struct sockaddr_in a = to_sa(r->udp[0]); sendto(g->udp, (const char*)p, n, 0, (struct sockaddr*)&a, sizeof a); }
}
static void link_pump(dp4* g, link* l) {                                    /* sends what is new, and what was not acknowledged in time */
    player* to = find(g, l->system); uint32_t now = tick(); int window = 0, flight = 0;
    if (!to) return;
    for (omsg *m = l->first, **pm = &l->first; m && window < WINDOW && flight < FLIGHT; window++) {
        uint32_t late = (uint32_t)(l->rtt + 3 * l->dev) + 20; if (late < 40) late = 40; if (late > 1000) late = 1000;
        late <<= m->tries > 3 ? 3 : m->tries; if (late > 2000) late = 2000;
        int retry = m->sent > m->acked && (m->again || now - m->last_sent >= late);
        if (retry && !m->again && to->route >= 0 && g->r[to->route].udp_n > 1) { route* q = &g->r[to->route]; addr a = q->udp[0]; q->udp[0] = q->udp[1]; if (q->udp_n > 2) q->udp[1] = q->udp[2]; q->udp[q->udp_n - 1] = a; }   /* the next guess */
        if (retry) { m->sent = m->acked; if (!m->again) m->tries++; m->again = 0; m->resent = 1; say(2, "message %u to %X again, from part %u", m->id, l->system, m->acked + 1); }
        while (m->sent < m->parts && flight + (int)(m->sent - m->acked) < FLIGHT) {
            uint8_t f[16 + PART]; uint32_t at = m->sent * PART, len = m->size - at < PART ? m->size - at : PART; int n = put_index(f, l->mine);
            n += put_index(f + n, index_of(g, l->system));
            uint8_t fl = F_CMD | (m->reliable ? F_RLY : 0) | (m->sent == 0 ? F_STA : 0) | (m->sent + 1 == m->parts ? F_EOM : 0);
            int last = m->sent + 1 == m->parts || flight + (int)(m->sent + 1 - m->acked) >= FLIGHT;   /* of this burst: its receipt says what is missing */
            if ((m->resent && last) || (m->reliable && now - l->last_sak > 50)) { fl |= F_SAK; l->last_sak = now; }
            f[n++] = fl; f[n++] = m->id; f[n++] = (uint8_t)(m->sent + 1); f[n++] = m->serial++;
            memcpy(f + n, m->data + at, len); udp_send(g, to->route, f, n + (int)len);
            if (!m->first_sent) m->first_sent = now | 1;
            m->sent++; m->last_sent = now;
        }
        flight += (int)(m->sent - m->acked);
        if (!m->reliable && m->sent == m->parts) { *pm = m->next; free(m); m = *pm; l->n--; } else { pm = &m->next; m = m->next; }
    }
}
static void got_ack(dp4* g, link* l, uint8_t id, uint8_t seq, uint8_t serial) {
    for (omsg** pm = &l->first; *pm; pm = &(*pm)->next) {
        omsg* m = *pm; if (m->id != id) continue;
        /* the part's number wraps at 256: the nearest above what is known */
        uint32_t part_ = m->acked + (uint8_t)(seq - (uint8_t)m->acked); if (part_ > m->sent && !m->resent) return; if (part_ > m->parts) return;
        if (part_ > m->acked) m->acked = part_, m->tries = 0;
        if (m->sent < m->acked) m->sent = m->acked;
        /* Receipts show a loss long before the time is up: one for the frame sent last that still names an earlier
         * part, and one for a message sent after another that has none yet. */
        if (m->acked < m->sent && serial == (uint8_t)(m->serial - 1)) m->again = 1;
        for (omsg* o = l->first; o && o != m; o = o->next) if (o->sent == o->parts && (int32_t)(m->last_sent - o->last_sent) > 0 && serial == (uint8_t)(m->serial - 1)) o->again = 1;
        if (m->acked == m->parts) {
            if (!m->resent) { double t = tick() - m->last_sent, e = t - l->rtt; l->rtt += e / 8; l->dev += ((e < 0 ? -e : e) - l->dev) / 4; }
            *pm = m->next; free(m); l->n--;
        } else if (!m->again) m->last_sent = tick();
        link_pump(g, l); return;
    }
}
static void ack(dp4* g, player* from, link* l, uint8_t id, uint8_t seq, uint8_t serial, int reliable) {
    uint8_t f[24]; player* me = find(g, g->me); if (!me) return;
    int n = put_index(f, index_of(g, me->id)); n += put_index(f + n, index_of(g, from->id));
    f[n++] = (uint8_t)(F_ACK | (reliable ? F_RLY : 0)); f[n++] = id; f[n++] = seq; f[n++] = serial; wr(f + n, l->bytes); wr(f + n + 4, tick());
    udp_send(g, from->route, f, n + 8);
}
static void got_message(dp4* g, const uint8_t* d, uint32_t n, uint32_t sender) {   /* idFrom, idTo, the game's bytes */
    if (n < 8) return;
    /* A system message among the game's: Microsoft's sends changes of player data so (UDP, 'play' after 20 bytes, or at once) */
    for (uint32_t at = 0; at <= 20; at += 20) if (n >= at + 8 && rd(d + at) == PLAY) {
        player* p = find(g, sender); say(2, "a system message by UDP: command %X", rd(d + at + 4) & 0xFFFF);
        if (p && p->route >= 0 && (rd(d + at + 4) & 0xFFFF) == M_PLAYERDATA) got_system(g, d + at, n - at, p->route);
        return;
    }
    uint32_t from = rd(d), to = rd(d + 4); if (from != sender) { say(2, "a message of %X in the name of %X: left out", sender, from); return; }
    for (int i = 0; i < MAXPLAYERS; i++) { player* p = &g->p[i]; if (p->used && p->route < 0 && !(p->flags & P_SYSTEM) && (!to || p->id == to)) give(g, from, p->id, d + 8, n - 8, 0, NULL); }
}
static void got_frame(dp4* g, const uint8_t* p, int n, addr a) {
    uint16_t f, t; int k = get_index(p, n, &f), k2 = k ? get_index(p + k, n - k, &t) : 0;
    if (!k || !k2 || !g->open || n < k + k2 + 4) return;
    player *from = by_index(g, f), *to = by_index(g, t);
    if (!from || !to || from->route < 0 || to->route >= 0) say(2, "UDP from %s: %d bytes from index %X to %X, not known here", show(a), n, f, t);
    if (!from || !to || from->route < 0 || to->route >= 0) return;         /* not yet known: it will be sent again */
    route* r = &g->r[from->route]; uint32_t sys = from->flags & P_SYSTEM ? from->id : from->system;
    if (a.ip == r->from || r->udp_n == 0 || a.ip == r->udp[0].ip) { if (r->udp_n != 1 || r->udp[0].ip != a.ip || r->udp[0].port != a.port) { say(1, "machine %d: UDP comes from %s", from->route, show(a)); r->udp[0] = a; r->udp_n = 1; } }
    p += k + k2; n -= k + k2;
    uint8_t fl = p[0], id = p[1], seq, serial;
    if (fl & (F_EXT | F_BIG)) say(2, "UDP: a frame with flags %X, %d bytes", fl, n);
    if (fl & (F_EXT | F_BIG)) return;                                      /* never made by Microsoft's */
    seq = p[2]; serial = p[3];
    if (fl & F_ACK) { link* l = link_get(g, 1, fl & F_RLY, t, index_of(g, sys), sys); got_ack(g, l, id, seq, serial); return; }
    if (!(fl & F_CMD)) return;
    int reliable = fl & F_RLY; link* l = link_get(g, 0, reliable, t, f, sys); imsg* m = &l->in[id];
    l->bytes += (uint32_t)n; p += 4; n -= 4;
    uint8_t ahead = (uint8_t)(id - l->want);
    if (reliable && ahead >= WINDOW) { if (ahead > 128 && (fl & (F_EOM | F_SAK))) ack(g, from, l, id, seq, serial, 1); return; }   /* had it: the receipt was lost */
    if (reliable && m->done) { if (fl & (F_EOM | F_SAK)) ack(g, from, l, id, (uint8_t)m->last, serial, 1); return; }
    /* Unreliable: a number seen before is a new message. Its parts are not asked for again. */
    if (!reliable && (m->done || (m->got && (fl & F_STA)))) { free(m->data); free(m->got); memset(m, 0, sizeof *m); }
    if (!m->got) m->got = (uint8_t*)calloc(1, MOSTPARTS);
    /* The part's number is 8 bits: take it as the nearest one to what is here. */
    int32_t num = (int32_t)m->parts + (int8_t)(uint8_t)(seq - 1 - m->parts);
    if (num < 0 || num >= MOSTPARTS || n > 2000) return;
    if (!(fl & F_EOM)) m->stride = (uint32_t)n;
    if (num && !m->stride) return;                                         /* the last part before any other: where it goes is not known yet */
    if (!m->got[num]) {
        uint32_t at = (uint32_t)num * m->stride;
        if (at + n > m->room) { m->room = (at + (uint32_t)n) * 2 + 64; m->data = (uint8_t*)realloc(m->data, m->room); }
        memcpy(m->data + at, p, n); m->got[num] = 1;
        if (fl & F_EOM) { m->last = (uint32_t)num + 1; m->tail = (uint32_t)n; }
        while (m->parts < MOSTPARTS && m->got[m->parts]) m->parts++;
    }
    m->done = m->last && m->parts >= m->last;
    if ((m->done || (fl & F_SAK)) && m->parts) ack(g, from, l, id, (uint8_t)m->parts, serial, reliable);
    if (!reliable) { if (m->done) got_message(g, m->data, (m->last - 1) * m->stride + m->tail, from->id); return; }
    while (l->in[l->want].done) {                                          /* in the order they were sent */
        imsg* w = &l->in[l->want++]; uint8_t* d = w->data; uint32_t size = (w->last - 1) * w->stride + w->tail;
        free(w->got); memset(w, 0, sizeof *w); got_message(g, d, size, from->id); free(d);
    }
}

/* ---- the network thread ---- */
static void read_udp(dp4* g, sock s) {
    uint8_t b[4096];
    for (;;) {
        struct sockaddr_in sa; socklen l = sizeof sa; int n = (int)recvfrom(s, (char*)b, sizeof b, 0, (struct sockaddr*)&sa, &l);
        if (n < 0) { if (would_block()) return;
#ifdef _WIN32
            if (WSAGetLastError() == WSAECONNRESET) continue;               /* a port that nobody has: Windows says so here */
#endif
            return; }
        if (n >= 28 && rd(b + 20) == PLAY && (rd(b) & 0xFFFFF) == (uint32_t)n) {
            if ((rd(b + 24) & 0xFFFF) == M_ASK) got_ask(g, b, (uint32_t)n, of_sa(&sa), NULL, 1);
            else if ((rd(b + 24) & 0xFFFF) == M_PLAYERDATA && g->open && n >= 44) { player* p = find(g, rd(b + 32)); if (p && p->route >= 0) got_system(g, b + 20, (uint32_t)n - 20, p->route); }
            else if ((rd(b + 24) & 0xFFFF) == M_SESSION && !g->open) got_session(g, b + 20, (uint32_t)n - 20, route_of(g, get_sa(b + 4), sa.sin_addr.s_addr, rd(b + 12), rd(b + 16)));
        } else if (s == g->udp && plain(g)) got_plain(g, b, (uint32_t)n);
        else if (s == g->udp && !lose()) got_frame(g, b, n, of_sa(&sa));
    }
}
static sock udp_new(uint16_t first, uint16_t last, uint16_t* got) {
    for (uint32_t p = first; p <= last; p++) {
        sock s = socket(AF_INET, SOCK_DGRAM, 0); struct sockaddr_in a = to_sa((addr){ 0, htons((uint16_t)p) }); int on = 1, room = 1 << 20;
        if (s == NOSOCK) return s;
        if (!bind(s, (struct sockaddr*)&a, sizeof a)) { nonblocking(s); setsockopt(s, SOL_SOCKET, SO_BROADCAST, (const char*)&on, sizeof on); setsockopt(s, SOL_SOCKET, SO_RCVBUF, (const char*)&room, sizeof room); if (got) *got = (uint16_t)p; return s; }
        closesock(s);
    }
    return NOSOCK;
}
static sock tcp_new(uint16_t first, uint16_t last, uint16_t* got) {
    for (uint32_t p = first; p <= last; p++) {
        sock s = socket(AF_INET, SOCK_STREAM, 0); struct sockaddr_in a = to_sa((addr){ 0, htons((uint16_t)p) });
        if (s == NOSOCK) return s;
#ifndef _WIN32
        int on = 1; setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);    /* a port just given back; on Windows this would share one in use */
#endif
        if (!bind(s, (struct sockaddr*)&a, sizeof a) && !listen(s, 16)) { nonblocking(s); if (got) *got = (uint16_t)p; return s; }
        closesock(s);
    }
    return NOSOCK;
}
static void ask_now(dp4* g) {                                               /* DPSP_MSG_ENUMSESSIONS */
    buf b = begin(M_ASK); addr to = { 0, htons(PORT_ASK) };
    put(&b, &g->app, 16); put4(&b, 0); put4(&b, g->ask_flags); buf f = framed(g, &b); free(b.p); g->asked = tick();
    if (g->host[0]) {
        struct addrinfo hint, *r = NULL; memset(&hint, 0, sizeof hint); hint.ai_family = AF_INET; hint.ai_socktype = SOCK_STREAM;
        to.ip = inet_addr(g->host);
        if (to.ip == INADDR_NONE) { to.ip = 0; if (!getaddrinfo(g->host, NULL, &hint, &r) && r) to.ip = ((struct sockaddr_in*)r->ai_addr)->sin_addr.s_addr; if (r) freeaddrinfo(r); }
        if (to.ip) {
            struct sockaddr_in sa = to_sa(to); conn* c = NULL; sendto(g->bcast, (const char*)f.p, (int)f.n, 0, (struct sockaddr*)&sa, sizeof sa);
            for (int i = 0; i < MAXCONNS; i++) if (g->c[i].used && !g->c[i].incoming && g->c[i].a.ip == to.ip && g->c[i].a.port == to.port) c = &g->c[i];   /* kept, for the answer */
            if (!c) c = conn_to(g, to);
            if (c && !c->out_n) conn_put(g, c, f.p, f.n);
        }
    } else {
        uint32_t all[34]; int n = 0; all[n++] = 0xFFFFFFFFu; all[n++] = htonl(0x7F000001);
#ifdef _WIN32
        INTERFACE_INFO info[32]; DWORD got = 0;
        if (!WSAIoctl(g->bcast, SIO_GET_INTERFACE_LIST, NULL, 0, info, sizeof info, &got, NULL, NULL)) for (DWORD i = 0; i < got / sizeof *info && n < 34; i++) if ((info[i].iiFlags & IFF_UP) && !(info[i].iiFlags & IFF_LOOPBACK)) all[n++] = info[i].iiAddress.AddressIn.sin_addr.s_addr | ~info[i].iiNetmask.AddressIn.sin_addr.s_addr;
#else
        struct ifaddrs *l = NULL; if (!getifaddrs(&l)) for (struct ifaddrs* i = l; i && n < 34; i = i->ifa_next) if (i->ifa_addr && i->ifa_addr->sa_family == AF_INET && (i->ifa_flags & IFF_UP) && (i->ifa_flags & IFF_BROADCAST) && i->ifa_broadaddr) all[n++] = ((struct sockaddr_in*)i->ifa_broadaddr)->sin_addr.s_addr;
        if (l) freeifaddrs(l);
#endif
        for (int i = 0; i < n; i++) { struct sockaddr_in sa = to_sa((addr){ all[i], to.port }); sendto(g->bcast, (const char*)f.p, (int)f.n, 0, (struct sockaddr*)&sa, sizeof sa); }
    }
    free(f.p);
}
static void step(dp4* g, int ms) {
    fd_set r, w, x; sock top = 0; struct timeval tv = { 0, ms * 1000 }; int any = 0;
    FD_ZERO(&r); FD_ZERO(&w); FD_ZERO(&x);
#define WATCH(s, set) do { if ((s) != NOSOCK) { FD_SET(s, set); any = 1; if ((s) > top) top = (s); } } while (0)
    lock_(&g->lock);
    WATCH(g->tcp, &r); WATCH(g->udp, &r); WATCH(g->ask_udp, &r); WATCH(g->ask_tcp, &r); WATCH(g->bcast, &r);
    for (int i = 0; i < MAXCONNS; i++) if (g->c[i].used) { if (g->c[i].open) WATCH(g->c[i].s, &r); if (!g->c[i].open || g->c[i].out_n) { WATCH(g->c[i].s, &w); WATCH(g->c[i].s, &x); } }
    unlock_(&g->lock);
    if (!any) { nap(ms); return; }
    int n = select((int)top + 1, &r, &w, &x, &tv);
    lock_(&g->lock);
    if (n > 0) {
        sock l[2] = { g->tcp, g->ask_tcp };
        for (int i = 0; i < 2; i++) if (l[i] != NOSOCK && FD_ISSET(l[i], &r)) { struct sockaddr_in sa; socklen k = sizeof sa; sock s = accept(l[i], (struct sockaddr*)&sa, &k); if (s != NOSOCK) conn_new(g, s, of_sa(&sa), 1, 1); }
        if (g->udp != NOSOCK && FD_ISSET(g->udp, &r)) read_udp(g, g->udp);
        if (g->ask_udp != NOSOCK && FD_ISSET(g->ask_udp, &r)) read_udp(g, g->ask_udp);
        if (g->bcast != NOSOCK && FD_ISSET(g->bcast, &r)) read_udp(g, g->bcast);
        for (int i = 0; i < MAXCONNS; i++) {
            conn* c = &g->c[i];
            if (c->used && !c->open && (FD_ISSET(c->s, &w) || FD_ISSET(c->s, &x))) {
                int e = 0; socklen k = sizeof e; getsockopt(c->s, SOL_SOCKET, SO_ERROR, (char*)&e, &k);
                if (e || FD_ISSET(c->s, &x)) { say(1, "no way to %s (%d)", show(c->a), e);
                    conn_failed(g, c); } else { c->open = 1; conn_flush(g, c); }
            } else if (c->used && c->open) { if (FD_ISSET(c->s, &w)) conn_flush(g, c); if (c->used && FD_ISSET(c->s, &r)) conn_read(g, c); }
        }
    }
    uint32_t now = tick();
    for (int i = 0; i < MAXCONNS; i++) if (g->c[i].used && !g->c[i].open && now - g->c[i].born > 8000) conn_drop(g, &g->c[i]);
    for (link* l = g->links; l; l = l->next) if (l->outgoing && l->first) link_pump(g, l);
    if (g->asking && !g->open && now - g->asked > 1500) ask_now(g);
    for (int i = 0; i < MAXSESSIONS; i++) if (g->s[i].used && !g->open && now - g->s[i].seen > 12000) g->s[i].used = 0;
    for (int i = 0; i < 8; i++) if (g->j[i].used && now - g->j[i].since > 3000) joined(g, &g->j[i]);
    for (part** t = &g->parts; *t;) if (now - (*t)->born > 60000) { part* d = *t; *t = d->next; free(d->data); free(d); } else t = &(*t)->next;
    unlock_(&g->lock);
}
#ifdef _WIN32
static unsigned __stdcall run(void* v) { dp4* g = (dp4*)v; while (!g->quit) step(g, 3); return 0; }
#else
static void* run(void* v) { dp4* g = (dp4*)v; while (!g->quit) step(g, 3); return NULL; }
#endif

/* ---- what the game calls ---- */
dp4* dp4_new(void) {
#ifdef _WIN32
    WSADATA w; WSAStartup(0x202, &w); timeBeginPeriod(1);                  /* waits of 3 ms, not 16 */
#else
    signal(SIGPIPE, SIG_IGN);
#endif
    dp4* g = (dp4*)calloc(1, sizeof *g); const char* e = getenv("DP4_LOSS"); if (e) g_loss = atoi(e); if ((e = getenv("DP4_TRACE")) != NULL) dp4_trace = atoi(e);
    mutex_init(&g->lock); g->q_end = &g->q; g->tcp = g->udp = g->ask_udp = g->ask_tcp = g->bcast = NOSOCK;
    return g;
}
static int start(dp4* g) {
    if (g->tcp == NOSOCK) g->tcp = tcp_new(PORT_TCP, PORT_END, &g->tcp_port);
    if (g->udp == NOSOCK) g->udp = udp_new(PORT_UDP, PORT_END, &g->udp_port);
    if (g->bcast == NOSOCK) { struct sockaddr_in a = to_sa((addr){ 0, 0 }); int on = 1; g->bcast = socket(AF_INET, SOCK_DGRAM, 0); if (g->bcast != NOSOCK) { bind(g->bcast, (struct sockaddr*)&a, sizeof a); nonblocking(g->bcast); setsockopt(g->bcast, SOL_SOCKET, SO_BROADCAST, (const char*)&on, sizeof on); } }
    if (g->tcp == NOSOCK || g->udp == NOSOCK) return 0;
    if (!g->started) {
        g->quit = 0;
#ifdef _WIN32
        g->th = (HANDLE)_beginthreadex(NULL, 0, run, g, 0, NULL); g->started = g->th != 0;
#else
        g->started = !pthread_create(&g->th, NULL, run, g);
#endif
    }
    return g->started;
}
static void stop(dp4* g) {
    if (g->started) { g->quit = 1;
#ifdef _WIN32
        WaitForSingleObject(g->th, INFINITE); CloseHandle(g->th);
#else
        pthread_join(g->th, NULL);
#endif
        g->started = 0; }
    sock* s[] = { &g->tcp, &g->udp, &g->ask_udp, &g->ask_tcp, &g->bcast };
    for (int i = 0; i < 5; i++) if (*s[i] != NOSOCK) { closesock(*s[i]); *s[i] = NOSOCK; }
    for (int i = 0; i < MAXCONNS; i++) conn_drop(g, &g->c[i]);
}
void dp4_address(dp4* g, const char* host) { lock_(&g->lock); snprintf(g->host, sizeof g->host, "%s", host ? host : ""); memset(g->s, 0, sizeof g->s); g->asked = tick() - 100000; unlock_(&g->lock); }
void dp4_ask(dp4* g, const dp4_guid* app, uint32_t flags, int on) {
    lock_(&g->lock);
    if (!on) g->asking = 0;
    else if (!g->open && start(g)) { if (!g->asking || memcmp(&g->app, app, 16)) { g->app = *app; g->ask_flags = flags; g->asking = 1; ask_now(g); } }
    unlock_(&g->lock);
}
int dp4_sessions(dp4* g, dp4_session* out, int room) { int n = 0; lock_(&g->lock); for (int i = 0; i < MAXSESSIONS && n < room; i++) if (g->s[i].used) out[n++] = g->s[i].s; unlock_(&g->lock); return n; }
uint32_t dp4_host(dp4* g, const dp4_desc* d, const char* name) {
    if (g->open) return DP4_CANTCREATESESSION;
    lock_(&g->lock);
    if (!start(g)) { unlock_(&g->lock); return DP4_NOCONNECTION; }
    g->ask_udp = udp_new(PORT_ASK, PORT_ASK, NULL); g->ask_tcp = tcp_new(PORT_ASK, PORT_ASK, NULL);
    if (g->ask_udp == NOSOCK) say(0, "port %d is taken: nobody will find this game (another host on this computer?)", PORT_ASK);
    memset(&g->sess, 0, sizeof g->sess); g->sess.d = *d; g->sess.d.size = 80; g->sess.d.flags |= DP4_SESSION_PROTOCOL; g->sess.d.players = 0;
    snprintf(g->sess.name, sizeof g->sess.name, "%s", name ? name : "");
    new_guid(&g->sess.d.instance); dp4_guid r; new_guid(&r); memcpy(&g->sess.d.key, &r, 4); g->sess.d.key |= 0x10000; g->sess.d.reserved2 = 0; g->counter = 0;
    g->open = g->hosting = 1; g->asking = 0; g->me = g->sess.d.key;         /* index 0, count 0 */
    player* p = player_new(g, g->me, P_SYSTEM | P_NAMESERVER | P_GROUP, g->me, -1); own_sp(g, p->sp);
    say(1, "hosting '%s', TCP %u, UDP %u", g->sess.name, g->tcp_port, g->udp_port);
    unlock_(&g->lock); return DP4_OK;
}
static uint32_t request(dp4* g, buf* b, int answer, uint32_t ms, int wrap) {   /* lock held; asks the host and waits */
    uint32_t t = tick(); g->waiting = answer; g->answer = 0; sys_send(g, g->host_route, b, wrap);
    while (g->waiting && tick() - t < ms) { unlock_(&g->lock); nap(2); lock_(&g->lock); }
    if (g->waiting) { g->waiting = 0; return DP4_TIMEOUT; }
    return g->answer;
}
uint32_t dp4_join(dp4* g, const dp4_guid* instance) {
    uint32_t r = DP4_NOSESSIONS; int k = -1;
    if (g->open) return DP4_CANTCREATESESSION;
    lock_(&g->lock);
    for (int i = 0; i < MAXSESSIONS; i++) if (g->s[i].used && !memcmp(&g->s[i].s.d.instance, instance, 16)) k = i;
    if (k >= 0 && !start(g)) k = -1, r = DP4_NOCONNECTION;
    if (k >= 0) {
        g->sess = g->s[k].s; g->host_route = g->s[k].route; g->asking = 0; g->hosting = 0;
        buf b = begin(M_REQUESTID); put4(&b, P_SYSTEM | P_LOCAL);
        if (!(r = request(g, &b, M_ID, 5000, 1))) {
            g->me = g->answer_id; g->open = 1; player* p = player_new(g, g->me, P_SYSTEM | P_GROUP, g->me, -1); own_sp(g, p->sp);
            b = begin(M_ADDFORWARDREQUEST); put4(&b, 0); put4(&b, g->me); put4(&b, 0); put4(&b, 28); put4(&b, 28 + 80); { player q = *p; q.flags = P_SYSTEM; put_packed(&b, &q); } put(&b, NULL, 2); put4(&b, g->sess.d.key);   /* the document says a tick count; it is the session's key, and a wrong one is refused */
            r = request(g, &b, M_SUPERENUM, 8000, 1);
        }
        say(1, "joining '%s' as %X: %X", g->sess.name, g->me, r);
        if (r) { g->open = 0; memset(g->p, 0, sizeof g->p); links_drop(g, 0, 1); }
    }
    unlock_(&g->lock); return r;
}
static uint32_t remove_player(dp4* g, uint32_t id) {
    player* p = find(g, id); if (!p || p->route >= 0) return DP4_INVALIDPLAYER;
    buf b = begin(M_DELETE); put4(&b, 0); put4(&b, id); put(&b, NULL, 12); to_machines(g, &b, -1); free(b.p); player_gone(g, id); return DP4_OK;
}
void dp4_close(dp4* g) {
    lock_(&g->lock); int was = g->open; g->asking = 0;
    if (was) {
        for (uint32_t t = tick(); tick() - t < 1500;) {                     /* what was said last still goes out */
            int left = 0; for (link* l = g->links; l; l = l->next) left += l->outgoing && l->first; if (!left) break;
            unlock_(&g->lock); nap(5); lock_(&g->lock);
        }
        for (int i = 0; i < MAXPLAYERS; i++) if (g->p[i].used && g->p[i].route < 0 && !(g->p[i].flags & P_SYSTEM)) remove_player(g, g->p[i].id);
        remove_player(g, g->me);
        for (uint32_t t = tick(); tick() - t < 1500;) { int left = 0; for (int i = 0; i < MAXCONNS; i++) left += g->c[i].used && g->c[i].out_n && (g->c[i].open || tick() - g->c[i].born < 500); if (!left) break; unlock_(&g->lock); nap(5); lock_(&g->lock); }
    }
    g->open = g->hosting = 0; unlock_(&g->lock);
    stop(g);
    lock_(&g->lock); links_drop(g, 0, 1); memset(g->p, 0, sizeof g->p); memset(g->r, 0, sizeof g->r); memset(g->s, 0, sizeof g->s); memset(g->j, 0, sizeof g->j);
    while (g->q) { msg* m = g->q; g->q = m->next; free(m); } g->q_end = &g->q; g->q_n = 0;
    while (g->parts) { part* d = g->parts; g->parts = d->next; free(d->data); free(d); }
    unlock_(&g->lock);
}
void dp4_free(dp4* g) { dp4_close(g); mutex_done(&g->lock); free(g); }
uint32_t dp4_create_player(dp4* g, uint32_t* id, const char* s, const char* l, const void* data, uint32_t data_n, uint32_t flags) {
    uint32_t r = 0, n = 0; if (!data) data_n = 0; lock_(&g->lock);
    if (!g->open) r = DP4_NOCONNECTION;
    else if (data_n > DP4_PLAYER_DATA) r = DP4_INVALIDPARAMS;
    else if (flags & DP4_PLAYER_SERVER) { if (!g->hosting || find(g, SERVER_ID)) r = DP4_ACCESSDENIED; else n = SERVER_ID; }
    else if (g->hosting) { if (g->sess.d.max_players && count(g) >= g->sess.d.max_players) r = DP4_NONEWPLAYERS; else n = id_new(g); }
    else { buf b = begin(M_REQUESTID); put4(&b, P_LOCAL); r = request(g, &b, M_ID, 5000, 1); n = g->answer_id; }
    if (!r) {
        player *me = find(g, g->me), *p = me ? player_new(g, n, me->flags & 0, g->me, -1) : NULL;
        if (!p) r = DP4_GENERIC;
        else {
            if (s) p->has_short = 1, snprintf(p->short_name, sizeof p->short_name, "%s", s);
            if (l) p->has_long = 1, snprintf(p->long_name, sizeof p->long_name, "%s", l);
            p->data_n = data_n; if (data_n) memcpy(p->data, data, data_n);
            own_sp(g, p->sp); g->sess.d.players = count(g); *id = n;
            buf b = begin(M_CREATE); put4(&b, 0); put4(&b, n); put4(&b, 0); put4(&b, 28); put4(&b, 0); put_packed(&b, p); put(&b, NULL, 6); to_machines(g, &b, -1); free(b.p);
            tell_player(g, p, 0);                                          /* to other players on this computer */
        }
    }
    unlock_(&g->lock); return r;
}
uint32_t dp4_set_data(dp4* g, uint32_t id, const void* data, uint32_t n) {
    uint32_t r = DP4_OK; if (!data) n = 0; lock_(&g->lock); player* p = find(g, id);
    if (!g->open) r = DP4_NOCONNECTION; else if (!p || (p->flags & P_SYSTEM)) r = DP4_INVALIDPLAYER; else if (p->route >= 0) r = DP4_ACCESSDENIED; else if (n > DP4_PLAYER_DATA) r = DP4_INVALIDPARAMS;
    else {
        p->data_n = n; if (n) memcpy(p->data, data, n);
        buf b = begin(M_PLAYERDATA); put4(&b, 0); put4(&b, id); put4(&b, n); put4(&b, 24); put(&b, p->data, n); to_machines(g, &b, -1); free(b.p); tell_data(g, p);
    }
    unlock_(&g->lock); return r;
}
uint32_t dp4_get_data(dp4* g, uint32_t id, void* data, uint32_t* n) {
    uint32_t r = DP4_OK, room = data ? *n : 0; lock_(&g->lock); player* p = find(g, id);
    if (!p || (p->flags & P_SYSTEM)) r = DP4_INVALIDPLAYER;
    else { *n = p->data_n; if (room < p->data_n) r = DP4_TOOSMALL; else if (p->data_n) memcpy(data, p->data, p->data_n); }
    unlock_(&g->lock); return r;
}
uint32_t dp4_destroy_player(dp4* g, uint32_t id) { lock_(&g->lock); uint32_t r = remove_player(g, id); unlock_(&g->lock); return r; }
int dp4_players(dp4* g, dp4_player* out, int room) {
    int n = 0; lock_(&g->lock);
    for (int here = 1; here >= 0; here--) for (int i = 0; i < MAXPLAYERS && n < room; i++) { player* p = &g->p[i];
        if (!p->used || (p->flags & P_SYSTEM) || (p->route < 0) != here) continue;
        out[n].id = p->id; out[n].flags = api_flags(p); out[n].has_short = p->has_short; out[n].has_long = p->has_long; memcpy(out[n].short_name, p->short_name, 128); memcpy(out[n].long_name, p->long_name, 128); n++; }
    unlock_(&g->lock); return n;
}
uint32_t dp4_get_desc(dp4* g, dp4_session* out) { lock_(&g->lock); uint32_t r = g->open ? DP4_OK : DP4_NOSESSIONS; if (!r) { *out = g->sess; out->d.players = count(g); } unlock_(&g->lock); return r; }
uint32_t dp4_set_desc(dp4* g, const dp4_desc* d, const char* name) {
    lock_(&g->lock); uint32_t r = !g->open ? DP4_NOSESSIONS : !g->hosting ? DP4_ACCESSDENIED : DP4_OK;
    if (!r) {
        g->sess.d.flags = d->flags | DP4_SESSION_PROTOCOL; g->sess.d.max_players = d->max_players; memcpy(g->sess.d.user, d->user, 16);
        if (name) snprintf(g->sess.name, sizeof g->sess.name, "%s", name);
        dp4_desc w = g->sess.d; w.name = w.password = 0; w.players = count(g);
        buf b = begin(M_DESC); put4(&b, 0); put4(&b, 100); put4(&b, 0); put(&b, &w, 80); put_str(&b, g->sess.name); to_machines(g, &b, -1); free(b.p); tell_desc(g);
    }
    unlock_(&g->lock); return r;
}
uint32_t dp4_send(dp4* g, uint32_t from, uint32_t to, uint32_t flags, const void* data, uint32_t size) {
    lock_(&g->lock); player *f = find(g, from), *t = to ? find(g, to) : NULL; uint32_t r = DP4_OK;
    if (!g->open) r = DP4_NOCONNECTION; else if (!f || f->route >= 0 || (to && !t)) r = DP4_INVALIDPLAYER; else if (!size || !data || size > PART * (MOSTPARTS - 2)) r = DP4_INVALIDPARAMS;
    if (!r) for (int i = 0; i < MAXPLAYERS; i++) {
        player* p = &g->p[i]; if (!p->used) continue;
        if (p->route < 0) { if (!(p->flags & P_SYSTEM) && p->id != from && (!to || p == t)) give(g, from, p->id, data, size, 0, NULL); continue; }
        if (!(p->flags & P_SYSTEM) || (to && t->system != p->id && t != p)) continue;   /* once to every machine */
        if (!to) { int any = 0; for (int q = 0; q < MAXPLAYERS; q++) any |= g->p[q].used && !(g->p[q].flags & P_SYSTEM) && g->p[q].system == p->id; if (!any) continue; }
        if (plain(g)) {
            buf b = { 0 }; put4(&b, from); put4(&b, to); put(&b, data, size);
            if ((flags & DP4_SEND_GUARANTEED) || size > 1024) sys_send(g, p->route, &b, 0); else { udp_send(g, p->route, b.p, (int)b.n); free(b.p); }
            continue;
        }
        link* l = link_get(g, 1, flags & DP4_SEND_GUARANTEED, index_of(g, from), index_of(g, p->id), p->id);
        omsg *m = (omsg*)calloc(1, sizeof *m + size + 8), **e = &l->first;
        m->id = l->next_id++; m->reliable = flags & DP4_SEND_GUARANTEED; m->size = size + 8; m->parts = (m->size + PART - 1) / PART; wr(m->data, from); wr(m->data + 4, to); memcpy(m->data + 8, data, size);
        while (*e) e = &(*e)->next;
        *e = m; l->n++; link_pump(g, l);
    }
    unlock_(&g->lock); return r ? r : flags & DP4_SEND_ASYNC ? DP4_PENDING : DP4_OK;
}
uint32_t dp4_receive(dp4* g, uint32_t* from, uint32_t* to, int peek, void* data, uint32_t at, uint32_t* size) {
    lock_(&g->lock); msg* m = g->q; uint32_t r = DP4_OK, n;
    if (!m) { unlock_(&g->lock); return DP4_NOMESSAGES; }
    *from = m->from; *to = m->to; n = data ? *size : 0; *size = m->size;
    if (n < m->size) r = DP4_TOOSMALL;
    else {
        memcpy(data, m->data, m->size);
        for (int i = 0; i < m->fixes; i++) wr((uint8_t*)data + m->fix[i], rd(m->data + m->fix[i]) + at);
        if (!peek) { g->q = m->next; if (!g->q) g->q_end = &g->q; g->q_n--; free(m); }
    }
    unlock_(&g->lock); return r;
}
void dp4_wake(dp4* g, void (*wake)(void*), void* ctx) { lock_(&g->lock); g->wake_ctx = ctx; g->wake = wake; if (wake && g->q) wake(ctx); unlock_(&g->lock); }
int dp4_waiting(dp4* g, uint32_t to) { int n = 0; lock_(&g->lock); for (msg* m = g->q; m; m = m->next) n += !to || m->to == to; unlock_(&g->lock); return n; }
