/*
 * Commandos 3: Destination Berlin, natively on macOS: the port's host on pcrecomp's win32hle
 * (runtime/win32hle/apphost.h; pcrecomp/docs/MACOS.md), and wide.c beside it. What it does and why
 * is src/runtime/host.c's, the Windows host, with the reasons in docs/plan.md and docs/mac.md.
 *
 * C:\ is the game's folder (--game), the GOG release as innoextract unpacks it. Direct3D 8 on Metal,
 * DirectSound, DirectInput and the Bink movies (ffmpeg) are win32hle's; ogg.dll and vorbis.dll are
 * the game's own, lifted with it.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <SDL.h>
#include "apphost.h"
#include "dplay4/dp4hle.h"
#include "wide.h"

#define VK_ADD      0x6Bu
#define VK_SUBTRACT 0x6Du
#define WM_CLOSE     0x0010u
#define WM_MOUSEMOVE 0x0200u

/* win32hle's own answer to a call this port answers first. */
static recomp_func_t theirs(const win32hle_shim *t, const char *name) {
    while (t->name && strcmp(t->name, name)) t++;
    return t->fn;
}

/* printf(format, ...) of the video code, cdecl: the release build puts the line together
 * and drops it. Not lifted (HOST_BODIES in run_lift.py), like the wait below. */
void sub_00410660(void) {
    char t[600];
    hle_guest_format(t, sizeof t, ASTR(0), g_esp + 8);
    fprintf(stderr, "[video] %s\n", t);
    g_esp += 4;
}

/* The only function that writes 16-bit pixels into the back buffer (snow, rain): d3d8.c hands it a
 * 16-bit copy and puts back what it changed. */
void game_00410940(void);
void sub_00410940(void) { hle_d3d8_lock16 = 1; game_00410940(); hle_d3d8_lock16 = 0; }

/* ---- the wait, and how evenly the pictures come -------------------------------
 * wait(float ms), cdecl: the rest of each picture's 40 ms (0x004BA093, 0x004BA261). The game's
 * own asks the clock until they have passed, a whole core busy; this one sleeps and asks only at
 * the very end. --pace: every 250 waits, how far apart they ended and how long the game worked
 * between them. */
static int g_pace;
static int by_size(const void *a, const void *b) { double x = *(const double *)a, y = *(const double *)b; return (x > y) - (x < y); }
static void pace(uint64_t from, uint64_t to) {
    static uint64_t last;
    static double gap[250], work[250];
    static int n;
    if (last) {
        gap[n] = (double)(to - last) / 1e6, work[n] = (double)(from - last) / 1e6;
        if (gap[n] > 55.0) fprintf(stderr, "[pace] %.1f ms after the last, %.1f of them work\n", gap[n], work[n]);
        if (++n == 250) {
            qsort(gap, 250, sizeof *gap, by_size), qsort(work, 250, sizeof *work, by_size);
            fprintf(stderr, "[pace] 250 pictures: gap median %.1f, 5%% %.1f, 95%% %.1f, longest %.1f ms; work median %.1f, 95%% %.1f, longest %.1f\n",
                    gap[125], gap[12], gap[237], gap[249], work[125], work[237], work[249]);
            n = 0;
        }
    }
    last = to;
}
void sub_009934A0(void) {
    float ms = MEMF(g_esp + 4);
    uint64_t from = hle_mono_ns(), now = from, need = ms > 0 ? (uint64_t)((double)ms * 1e6) : 0;
    if (need > 500000) {                                 /* the machine to the other threads meanwhile: movies, sound */
        hle_block_begin();
        hle_sleep_us((need - 300000) / 1000);
        hle_block_end();
    }
    while ((now = hle_mono_ns()) - from < need) {}
    if (g_pace) pace(from, now);
    g_esp += 4;
}

/* ---- the size of a mission's picture (wide.c) ----------------------------------
 * From the start only: a mission's views are made for the size it began in. `mission=` in
 * commandos3.window, chosen in the settings; as on Windows the game's own video options decide
 * until then. */
enum { ID_SIZE = APPHOST_MENU };
static const struct { int w, h; } k_sizes[] = { { 0, 0 }, { 1280, 720 }, { 1600, 900 }, { 1920, 1080 }, { 2560, 1440 }, { 3440, 1440 } };
#define SIZES ((int)(sizeof k_sizes / sizeof *k_sizes))
static hle_menu_item_t g_sizes[SIZES] = {
    { "As in the game's video options", NULL, ID_SIZE }, { "1280 x 720", NULL, ID_SIZE + 1 }, { "1600 x 900", NULL, ID_SIZE + 2 },
    { "1920 x 1080", NULL, ID_SIZE + 3 }, { "2560 x 1440 (experimental)", NULL, ID_SIZE + 4 },
    { "3440 x 1440 (experimental)", NULL, ID_SIZE + 5 },
};
static hle_menu_item_t g_menu[] = { { "Mission picture (from the next start)", NULL, 0, 0, g_sizes, SIZES } };
static const char *g_size_arg;                           /* --size WxH */

static void size_check(int w, int h) {
    for (int i = 0; i < SIZES; i++) g_sizes[i].checked = k_sizes[i].w == w && k_sizes[i].h == h;
}
static void size_start(void) {
    const char *v = g_size_arg ? g_size_arg : apphost_setting("mission");
    int w = 0, h = 0;
    size_check(0, 0);
    if (!v || sscanf(v, "%dx%d", &w, &h) != 2) return;
    /* The map renderer's lists end there (tools/rebase.py, PATCHES). */
    if (w < 640 || h < 480 || w > 3840 || h > 2048 || (w & 7)) { fprintf(stderr, "[size] %s: not used\n", v); return; }
    g_size_w = w, g_size_h = h;
    size_check(w, h);
    fprintf(stderr, "[size] the mission's picture is %dx%d\n", w, h);
    /* The window in the mission's shape, as big as it fits; the menus are 4:3 in it. */
    SDL_Window *win = hle_screen_sdl_window();
    SDL_Rect desk;
    if (!win || w * 3 == h * 4 || SDL_GetDisplayUsableBounds(SDL_GetWindowDisplayIndex(win), &desk)) return;
    int ww = w, wh = h, max_w = desk.w * 9 / 10, max_h = desk.h * 9 / 10;
    if (ww > max_w) wh = (int)((long long)wh * max_w / ww), ww = max_w;
    if (wh > max_h) ww = (int)((long long)ww * max_h / wh), wh = max_h;
    SDL_SetWindowSize(win, ww, wh);
    SDL_SetWindowPosition(win, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED);
}
static void menu_chosen(int id) {
    int i = id - ID_SIZE;
    char t[32] = "game", note[80];
    if (i < 0 || i >= SIZES) return;
    if (i) snprintf(t, sizeof t, "%dx%d", k_sizes[i].w, k_sizes[i].h);
    apphost_set("mission", t);
    size_check(k_sizes[i].w, k_sizes[i].h);
    snprintf(note, sizeof note, "mission picture %s from the next start", i ? t : "as in the game's options");
    apphost_note(note);
}

/* A few numbers in the archives are right for 800x600 only (wide.c). */
static void p_ReadFile(void) {                           /* (file, to, n, &got, overlapped) */
    static recomp_func_t rest;
    int fd = g_size_w && !A32(4) ? hle_file_fd(A32(0)) : -1;
    uint8_t *to = APTR(1);
    uint32_t got = A32(3);
    off_t at = fd >= 0 ? lseek(fd, 0, SEEK_CUR) : -1;
    struct stat st;
    if (!rest) rest = theirs(win32hle_kernel32_ext, "ReadFile");
    rest();
    if (g_eax && at >= 0 && got && MEM32(got) && fstat(fd, &st) == 0 && st.st_size <= 0xFFFFFFFFll)
        wide_read((uint32_t)st.st_size, (uint32_t)at, to, MEM32(got));
}

/* ---- the wheel zooms --------------------------------------------------------
 * The game itself uses the wheel in its 3D rooms alone, to turn them (DirectInput's). To
 * zoom it has only keys, numpad + and - (ZOOM_IN, ZOOM_OUT in its MAPEADOINPUT.MSB), and
 * asks GetKeyState for them. So a notch is one press of one, long enough for the game's
 * 40 ms steps to see it; quick notches come one after the other. */
#define PRESS_MS 60
#define WHEEL_NOTCH 120
static int g_wheel_rest, g_wheel_todo;                   /* of a notch; presses still to make, + in, - out */
static uint32_t g_wheel_key, g_wheel_next;               /* the one that is down; when to go on */
static void wheel(void) {
    static int seen;
    int total = hle_input_wheel_total(), turn = total - seen;
    uint32_t now = hle_ticks_ms();
    seen = total;
    if (turn && !hle_screen_menu_open()) {
        if ((turn > 0) != (g_wheel_todo > 0)) g_wheel_todo = 0;   /* turned back: forget the rest */
        if ((turn > 0) != (g_wheel_rest > 0)) g_wheel_rest = 0;
        g_wheel_rest += turn;
        g_wheel_todo += g_wheel_rest / WHEEL_NOTCH;
        g_wheel_rest %= WHEEL_NOTCH;
        g_wheel_todo = g_wheel_todo > 4 ? 4 : g_wheel_todo < -4 ? -4 : g_wheel_todo;
    }
    if (!(g_wheel_key || g_wheel_todo) || (int32_t)(now - g_wheel_next) < 0) return;
    if (g_wheel_key) g_wheel_key = 0;
    else g_wheel_key = g_wheel_todo > 0 ? VK_ADD : VK_SUBTRACT, g_wheel_todo += g_wheel_todo > 0 ? -1 : 1;
    g_wheel_next = now + PRESS_MS;
}
static void p_GetKeyState(void) {
    static recomp_func_t rest;
    if (g_wheel_key && A32(0) == g_wheel_key) RET(0xFFFF8000u, 1);
    if (!rest) rest = theirs(win32hle_user32, "GetKeyState");
    rest();
}

/* ---- the mouse ----------------------------------------------------------------
 * Held in the picture while the window has the focus (screen.c), as a full screen holds it:
 * the game scrolls while its pointer is on the picture's outermost pixel, and a free mouse
 * only passes that on its way out. Let go of (Ctrl+Cmd, or its line in the settings), the
 * window tells of it only while it is over it: just outside still counts as the edge,
 * further away, or with another app in front, the player is somewhere else.
 * A picture of another size (the menus' 800x600, a mission's) puts a mouse that has not
 * moved somewhere else in the game, which hears of it here. */
static void (*g_poll)(void);
static int g_outside;
static void poll(void) {
    if (g_poll) g_poll();
    wheel();
    SDL_Window *win = hle_screen_sdl_window();
    if (!win) return;
    static int last_x, last_y;
    int mx, my, ww, wh, x, y, nx, ny, w, h, bpp;
    if (!hle_screen_pointer(&mx, &my)) return;
    SDL_GetWindowSize(win, &ww, &wh);
    g_outside = !hle_screen_to_game(mx, my, &x, &y);
    if (hle_screen_menu_open() || hle_screen_relative()) return;
    hle_input_position(&nx, &ny);
    if (!(SDL_GetWindowFlags(win) & SDL_WINDOW_INPUT_FOCUS)) {
        x = nx, y = ny;                                  /* where it was */
    } else if (mx >= 0 && my >= 0 && mx < ww && my < wh) {
        int same = x == last_x && y == last_y;
        last_x = x, last_y = y;
        if (!same && (x != nx || y != ny)) hle_input_mouse(WM_MOUSEMOVE, x, y);
        return;
    } else if (mx >= -40 && my >= -40 && mx < ww + 40 && my < wh + 40) {
        if (x != nx || y != ny) hle_input_mouse(WM_MOUSEMOVE, x, y);
        return;
    }
    hle_dd_mode(&w, &h, &bpp);                           /* off the edge: the view stands still */
    x = x < 8 ? 8 : x > w - 9 ? w - 9 : x, y = y < 8 ? 8 : y > h - 9 ? h - 9 : y;
    if (x != nx || y != ny) hle_input_mouse(WM_MOUSEMOVE, x, y);
}
static int show_pointer(void) { return g_outside; }      /* over the picture the game draws its own */

/* ---- the network ----------------------------------------------------------------
 * DirectPlay is pcrecomp/runtime/dplay4's, which talks to Microsoft's on a PC as well.
 * --net: what the players' games send each other. The first number of a message is its kind; from
 * player 0 it is DirectPlay's own (3 a new player, 5 one gone, 0x31 the host is gone). */
static int g_net;
static void net_line(const char *what, uint32_t from, uint32_t to, const void *data, uint32_t n, uint32_t hr) {
    const uint8_t *b = data;
    char hex[3 * 32 + 1] = "";
    for (uint32_t i = 0; b && i < n && i < 32; i++) snprintf(hex + 3 * i, 4, "%02X ", b[i]);
    fprintf(stderr, "[net] %u %s %X to %X: %u bytes, %X: %s\n", hle_ticks_ms(), what, from, to, n, hr, hex);
}
/* --check: are the players' missions still the same? The game can tell by itself, unless
 * that is switched off (USAR_COMPROBACION_CRC in COMM3.CFG, the byte at [0x00C250D0]+0xA0; 1 from
 * the first start on): each turn it sums up where everybody is (0x004D8640), sends that
 * (0x004D6C80) and compares what comes (0x004D42B7). Here the byte is on in any case while the
 * game works on a turn, and only then, or it would be saved with the settings: a Receive sets it,
 * the message loop puts it back. The messages of a turn travel packed
 * together, so the sums are taken inside the game; compared once more here, to say in the log how
 * many turns were the same and which was the first that was not. The lines are the Windows host's. */
#define G_SETTINGS 0x00C250D0u
static int g_check, g_check_held;
static uint8_t g_check_was;
static struct { uint32_t turn, sum, other; int own, got, bad; } g_sums[1024];
static void check_on(void) {
    uint32_t o = MEM32(G_SETTINGS);
    if (o && !g_check_held) g_check_was = MEM8(o + 0xA0), MEM8(o + 0xA0) = 1, g_check_held = 1;
}
static void check_off(void) {
    uint32_t o = MEM32(G_SETTINGS);
    if (g_check_held && o) MEM8(o + 0xA0) = g_check_was;
    g_check_held = 0;
}
static void check_sum(int own, uint32_t turn, uint32_t sum) {
    static unsigned same, differ;
    int i = (int)(turn & 1023), bad = 0;
    if (g_sums[i].turn != turn || (own && g_sums[i].own)) memset(&g_sums[i], 0, sizeof g_sums[i]), g_sums[i].turn = turn;
    if (g_net) fprintf(stderr, "[sum] %s turn %u %08X\n", own ? "own" : "got", turn, sum);
    if (own) {
        g_sums[i].sum = sum, g_sums[i].own = 1;
        bad = g_sums[i].got && g_sums[i].other != sum;
    } else {
        if (g_sums[i].own ? g_sums[i].sum != sum : g_sums[i].got && g_sums[i].other != sum) bad = 1;
        g_sums[i].other = sum, g_sums[i].got++;
    }
    if (bad && !g_sums[i].bad) {
        g_sums[i].bad = 1;
        if (++differ <= 5) fprintf(stderr, "[check] turn %u is NOT the same: %08X here, %08X there (%u the same before)\n", turn, g_sums[i].sum, g_sums[i].other, same);
    } else if (!bad && g_sums[i].own && (own ? g_sums[i].got > 0 : g_sums[i].got == 1) && (++same == 1 || same % 250 == 0))
        fprintf(stderr, "[check] turn %u: %u turns the same, %u not\n", turn, same, differ);
}
void game_004D6C80(void);
void game_00965AC0(void);
void sub_004D6C80(void) {                                /* our sum goes out: turn, type, sum */
    if (g_check && !MEM32(g_esp + 8)) check_sum(1, MEM32(g_esp + 4), MEM32(g_esp + 12));
    game_004D6C80();
}
void sub_00965AC0(void) {                                /* one that came: the game asks for its type first */
    uint32_t m = MEM32(g_ecx + 4);
    if (g_check && !MEM32(m + 9)) check_sum(0, MEM32(m + 1), MEM32(m + 5));
    game_00965AC0();
}
static void net_sent(uint32_t from, uint32_t to, const void *data, uint32_t n, uint32_t hr) {
    if (g_net) net_line("send", from, to, data, n, hr);
}
static void net_got(uint32_t from, uint32_t to, const void *data, uint32_t n, uint32_t hr) {
    if (g_check) check_on();
    if (!hr && g_net) net_line("got", from, to, data, n, hr);
}
static void p_PeekMessageA(void) {
    static recomp_func_t rest;
    if (!rest) rest = theirs(win32hle_user32, "PeekMessageA");
    check_off();
    rest();
}

/* ---- a player that plays nothing ----------------------------------------------
 * The game makes DirectShow's filter graph at its start (0x004B3860), to play music from files that no release
 * has, and it leaves without a word where the graph or one of its four other interfaces is missing. Later it
 * only stops it, to the start first (0x004B37B0), and sets its volume (0x004B3820). */
static const uint8_t CLSID_FilterGraph[16] = { 0xB3, 0xEB, 0x36, 0xE4, 0x4F, 0x52, 0xCE, 0x11, 0x9F, 0x53, 0x00, 0x20, 0xAF, 0x0B, 0xA7, 0x70 };
static uint32_t g_graph[5];                              /* IGraphBuilder, IMediaControl, IMediaSeeking, IMediaEvent, IBasicAudio */
static void fg_QueryInterface(void) {                    /* by the IID's first number; the rest of it is the same in all */
    uint32_t iid = MEM32(A32(1)), o = iid == 0x56A868B1 ? 1 : iid == 0x36B73880 ? 2 : iid == 0x56A868B6 ? 3 : iid == 0x56A868B3 ? 4 : 0;
    MEM32(A32(2)) = g_graph[o];
    RET(0, 3);
}
static void fg_refs(void) { RET(1, 1); }                 /* AddRef, Release: they stay */
static void fg_ok1(void) { RET(0, 1); }
static void fg_ok2(void) { RET(0, 2); }
static void fg_ok3(void) { RET(0, 3); }
static void fg_ok5(void) { RET(0, 5); }
static void fg_RenderFile(void) { RET(0x80040218u, 3); } /* VFW_E_CANNOT_RENDER */
static void fg_GetDuration(void) { MEM32(A32(1)) = MEM32(A32(1) + 4) = 0; RET(0, 2); }
static void fg_none(void) { hle_fatal("[port] a call to the filter graph that Commandos 3 was not seen to make"); }
#define UNKNOWN(i) { i "QueryInterface", fg_QueryInterface }, { i "AddRef", fg_refs }, { i "Release", fg_refs }
#define NONE(i) { i "other", fg_none }
static uint32_t graph_create(const uint8_t *iid, uint32_t *out) {
    static const win32hle_shim graph[] = { UNKNOWN("IGraphBuilder::"), NONE("IGraphBuilder::"), NONE("IGraphBuilder::"), NONE("IGraphBuilder::"),
        NONE("IGraphBuilder::"), NONE("IGraphBuilder::"), NONE("IGraphBuilder::"), NONE("IGraphBuilder::"), NONE("IGraphBuilder::"),
        NONE("IGraphBuilder::"), NONE("IGraphBuilder::"), { "IGraphBuilder::RenderFile", fg_RenderFile }, { 0, 0 } };
    static const win32hle_shim control[] = { UNKNOWN("IMediaControl::"), NONE("IMediaControl::"), NONE("IMediaControl::"), NONE("IMediaControl::"),
        NONE("IMediaControl::"), { "IMediaControl::Run", fg_ok1 }, { "IMediaControl::Pause", fg_ok1 }, { "IMediaControl::Stop", fg_ok1 }, { 0, 0 } };
    static const win32hle_shim seeking[] = { UNKNOWN("IMediaSeeking::"), NONE("IMediaSeeking::"), NONE("IMediaSeeking::"), NONE("IMediaSeeking::"),
        NONE("IMediaSeeking::"), NONE("IMediaSeeking::"), NONE("IMediaSeeking::"), NONE("IMediaSeeking::"), { "IMediaSeeking::GetDuration", fg_GetDuration },
        NONE("IMediaSeeking::"), NONE("IMediaSeeking::"), NONE("IMediaSeeking::"), { "IMediaSeeking::SetPositions", fg_ok5 }, { 0, 0 } };
    static const win32hle_shim event[] = { UNKNOWN("IMediaEvent::"), NONE("IMediaEvent::"), NONE("IMediaEvent::"), NONE("IMediaEvent::"), NONE("IMediaEvent::"),
        { "IMediaEvent::GetEventHandle", fg_ok2 }, NONE("IMediaEvent::"), { "IMediaEvent::WaitForCompletion", fg_ok3 }, { 0, 0 } };
    static const win32hle_shim audio[] = { UNKNOWN("IBasicAudio::"), NONE("IBasicAudio::"), NONE("IBasicAudio::"), NONE("IBasicAudio::"), NONE("IBasicAudio::"),
        { "IBasicAudio::put_Volume", fg_ok2 }, { 0, 0 } };
    static const win32hle_shim *const all[5] = { graph, control, seeking, event, audio };
    (void)iid;
    for (int i = 0; i < 5 && !g_graph[i]; i++) g_graph[i] = hle_com_new(hle_com_vtable(all[i]), 12);
    *out = g_graph[0];
    return 0;
}

/* ---- calls of Windows' this port answers -------------------------------------- */

/* The window's close button: to the game, which was full screen, only a destroyed window. */
static void p_DefWindowProcA(void) {
    if (A32(1) == WM_CLOSE && A32(0) == hle_first_hwnd()) {
        fprintf(stderr, "[port] the window was closed\n");
        hle_exit(0);
    }
    theirs(win32hle_user32, "DefWindowProcA")();
}
/* The programmers' dialogs: a font, a file to save to, round buttons. */
static void p_ChooseFontA(void) { RET(0, 1); }
static void p_GetSaveFileNameA(void) { RET(0, 1); }
static void p_CheckRadioButton(void) { RET(1, 4); }

static const win32hle_shim shims[] = {
    { "ReadFile", p_ReadFile }, { "GetKeyState", p_GetKeyState }, { "PeekMessageA", p_PeekMessageA },
    { "DefWindowProcA", p_DefWindowProcA },
    { "ChooseFontA", p_ChooseFontA }, { "GetSaveFileNameA", p_GetSaveFileNameA }, { "CheckRadioButton", p_CheckRadioButton },
    { "dplayx.dll#4", dp4_hle_LobbyCreateA },
    { NULL, NULL },
};

recomp_func_t recomp_lookup_manual(uint32_t va) { (void)va; return NULL; }

/* As GOG's installer writes it. DirIns is ".\", as the Windows host has it: the game runs in its folder. */
static const apphost_reg registry[] = {
    { APPHOST_HKLM, "SOFTWARE\\Pyro\\Comm3\\3.0", "DirCd", ".\\" },
    { APPHOST_HKLM, "SOFTWARE\\Pyro\\Comm3\\3.0", "DirIns", ".\\" },
    { APPHOST_HKLM, "SOFTWARE\\Pyro\\Comm3\\3.0", "Type", "dword:4" },
    { APPHOST_HKLM, "SOFTWARE\\Pyro\\Comm3\\3.0", "Version", "142" },
    { 0, NULL, NULL, NULL },
};

static int option(int argc, char **argv, int i) {
    if (!strcmp(argv[i], "--pace")) { g_pace = 1; return 1; }
    if (!strcmp(argv[i], "--net")) { g_net = 1; return 1; }
    if (!strcmp(argv[i], "--check")) { g_check = 1; return 1; }
    if (!strcmp(argv[i], "--size") && i + 1 < argc) { g_size_arg = argv[i + 1]; return 2; }
    return 0;
}
static void setup(int argc, char **argv) {
    (void)argc, (void)argv;
    size_start();
    dp4_hle_register();
    hle_com_register_class(CLSID_FilterGraph, graph_create);
    if (g_net || g_check) dp4_hle_sent = net_sent, dp4_hle_got = net_got;
    hle_dinput_shared_moves = 1;                         /* a mouse taken only to look around, with the pointer hidden */
    g_poll = hle_screen_poll_hook, hle_screen_poll_hook = poll;
    hle_screen_cursor_hook = show_pointer;
}

int main(int argc, char **argv) {
    static const char *const modules[] = { "ogg.dll", "vorbis.dll", NULL };
    static const apphost_game game = {
        .title = "Commandos 3: Destination Berlin",
        .id = "commandos3",
        .exe = "Commandos3.exe",
        .modules = modules,
        .shims = shims,
        .registry = registry,
        .setup = setup,
        .option = option,
        .usage = "  --size WxH        the mission's picture, 640x480 to 3840x2048, the width a multiple of 8\n"
                 "  --pace            how evenly the pictures come, in the log\n"
                 "  --net             the players' messages, in the log\n"
                 "  --check           are the players' missions the same, in the log (all of them need it)",
        .scale = "fsr",                                  /* painted art, not pixel by pixel */
        .game_keys = 1,                                  /* F9 is the map, F11 the camera */
        .menu = g_menu, .menu_n = 1, .menu_chosen = menu_chosen,
    };
    return apphost_main(&game, argc, argv);
}
