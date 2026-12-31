/* dp4posix.c -- dp4.c by itself, without a game and without Windows: a host and two players in one program, each its own
 * DirectPlay, over this computer's loopback. Each player sends numbered messages of 8 to 12000 bytes, the host sends them
 * back, every byte is checked. On a Mac or Linux:
 *     cc -O2 -I.. dp4posix.c ../dp4.c -lpthread -o dp4posix && ./dp4posix [ADDRESS]
 * ADDRESS: whom the players ask, 127.0.0.1 without it, "" everybody on the network. DP4_LOSS=10: a bad network. */
#include "dp4.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

enum { MANY = 400, PLAYERS = 2 };
static uint32_t ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint32_t)(t.tv_sec * 1000 + t.tv_nsec / 1000000); }
static uint32_t size_of(uint32_t k) { static const uint32_t s[] = { 8, 14, 9, 55, 31, 900, 14, 1400, 1500, 14, 3000, 33, 14, 12000, 14, 51 }; return s[k % 16]; }
static int g_bad;
static void check(int ok, const char *what) { printf("%s %s\n", ok ? "ok  " : "FAIL", what); if (!ok) g_bad++; }

typedef struct { dp4 *g; uint32_t id, host, next, got, wrong, total, worst, at[MANY]; int gone; } side;
static uint8_t buf[70000], out[70000];

int main(int argc, char **argv) {
    const char *where = argc > 1 ? argv[1] : "127.0.0.1";
    static const dp4_guid app = { { 0x11, 0x7e, 0x1d, 0x5a, 0x42, 0x0d, 0x61, 0x4c, 0x9a, 0x10, 0x64, 0x70, 0x34, 0x74, 0x73, 0x74 } };
    static side h, p[PLAYERS];
    dp4_desc d; dp4_session s[4]; dp4_player pl[8]; uint32_t r, t0 = ms(), seen = 0; int joined = 0, left = 0;
    memset(&d, 0, sizeof d); d.size = sizeof d; d.app = app; d.max_players = 8; d.flags = 0x2000; d.user[0] = 0x11111111;
    h.g = dp4_new(); dp4_address(h.g, "");
    r = dp4_host(h.g, &d, "Test session"); check(r == 0, "a session is made");
    r = dp4_create_player(h.g, &h.id, "Hosty", NULL, NULL, 0, DP4_PLAYER_SERVER); check(r == 0 && h.id == 1, "the host's player is number 1");
    for (int i = 0; i < PLAYERS; i++) {
        side *q = &p[i]; int n = 0;
        q->g = dp4_new(); dp4_address(q->g, where); dp4_ask(q->g, &app, 1, 1);
        for (uint32_t t = ms(); !n && ms() - t < 5000; usleep(20000)) n = dp4_sessions(q->g, s, 4);
        dp4_ask(q->g, NULL, 0, 0);
        check(n == 1 && !strcmp(s[0].name, "Test session") && s[0].d.user[0] == 0x11111111, "a player finds it");
        if (!n) return 1;
        r = dp4_join(q->g, &s[0].d.instance); check(r == 0, "and joins");
        r = dp4_create_player(q->g, &q->id, i ? "Second" : "Joiny", NULL, NULL, 0, 0); check(r == 0 && q->id > 1, "with a number of its own");
        n = dp4_players(q->g, pl, 8); check(n == i + 2, "and sees everybody");
        for (int k = 0; k < n; k++) if (pl[k].has_short && !strcmp(pl[k].short_name, "Hosty")) q->host = pl[k].id;
        check(q->host == h.id, "the host by its name");
    }
    for (uint32_t begun = ms(); ms() - begun < 30000; usleep(500)) {
        uint32_t from, to, size; int all = 1;
        while (size = sizeof buf, (r = dp4_receive(h.g, &from, &to, 0, buf, 0x1000, &size)) == 0) {
            if (!from) { uint32_t kind; memcpy(&kind, buf, 4); if (kind == 3) joined++; if (kind == 5) left++; seen++; continue; }
            dp4_send(h.g, h.id, from, 0x601, buf, size);
        }
        for (int i = 0; i < PLAYERS; i++) {
            side *q = &p[i];
            if (q->next < MANY && ms() - begun >= q->next * 5) {
                uint32_t n = size_of(q->next); memcpy(out, &q->next, 4); for (uint32_t k = 4; k < n; k++) out[k] = (uint8_t)(q->next * 7 + k + i);
                q->at[q->next++] = ms(); r = dp4_send(q->g, q->id, q->host, 0x601, out, n); if (r != 0 && r != DP4_PENDING) q->wrong++;
            }
            while (size = sizeof buf, (r = dp4_receive(q->g, &from, &to, 0, buf, 0x1000, &size)) == 0) {
                uint32_t k; if (!from) continue;
                memcpy(&k, buf, 4); int good = k == q->got && size == size_of(k);
                for (uint32_t b = 4; good && b < size; b++) good = buf[b] == (uint8_t)(k * 7 + b + i);
                if (good) { uint32_t t = ms() - q->at[k]; q->total += t; if (t > q->worst) q->worst = t; } else q->wrong++;
                q->got++;
            }
            if (q->got < MANY) all = 0;
        }
        if (all) break;
    }
    for (int i = 0; i < PLAYERS; i++) {
        char t[120]; side *q = &p[i];
        snprintf(t, sizeof t, "%u of %d answers, %u wrong, there and back %.1f ms on average, %u at worst", q->got, MANY, q->wrong, q->got ? (double)q->total / q->got : 0, q->worst);
        check(q->got == MANY && !q->wrong, t);
    }
    check(joined == PLAYERS, "the host was told of both players");
    r = dp4_get_desc(h.g, &s[0]); s[0].d.flags |= DP4_SESSION_JOINDISABLED; s[0].d.user[0]++; r = dp4_set_desc(h.g, &s[0].d, s[0].name); check(r == 0, "the session is closed for others");
    usleep(300000); r = dp4_get_desc(p[0].g, &s[1]); check(r == 0 && s[1].d.user[0] == 0x11111112, "the players hear of the change");
    dp4_destroy_player(p[1].g, p[1].id); dp4_free(p[1].g);
    for (uint32_t t = ms(); !left && ms() - t < 3000; usleep(5000)) { uint32_t from, to, size = sizeof buf, kind; if (dp4_receive(h.g, &from, &to, 0, buf, 0x1000, &size) == 0 && !from) { memcpy(&kind, buf, 4); left += kind == 5; } }
    check(left == 1, "and the host of a player that leaves");
    dp4_free(h.g);
    { int lost = 0; for (uint32_t t = ms(); !lost && ms() - t < 5000; usleep(5000)) { uint32_t from, to, size = sizeof buf, kind; if (dp4_receive(p[0].g, &from, &to, 0, buf, 0x1000, &size) == 0 && !from) { memcpy(&kind, buf, 4); lost = kind == 0x31; } } check(lost, "the last player hears that the host is gone"); }
    dp4_free(p[0].g);
    printf("%s, %.1f s\n", g_bad ? "FAILED" : "all right", (ms() - t0) / 1000.0); (void)seen;
    return g_bad != 0;
}
