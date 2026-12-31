/*
 * A mission in a wide picture: those of the game's functions that run_lift.py leaves to the host
 * (HOST_BODIES, HOST_WRAPS), and the numbers corrected in its archives. The same as in
 * src/runtime/host.c, the Windows host, where the reason stands at each; here is only what it does.
 * A change there belongs here too: in a network game a Mac and a PC must come to the same.
 *
 * One difference: the guest's memory is a block of its own here. What the game gets the address of
 * is taken from it (guest_block), never a variable of the host.
 */
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "win32hle.h"
#include "wide.h"

int g_size_w, g_size_h;                                  /* 0: the game's own */

static float f32(uint32_t a) { return MEMF(a); }
static uint32_t guest_block(uint32_t *block, uint32_t n) { if (!*block) *block = hle_va(hle_alloc(n)); return *block; }

/* Calls a function of the game: thiscall, stdcall or cdecl, the stack put back afterwards. */
static uint32_t guest_call(recomp_func_t fn, uint32_t self, int n, const uint32_t *arg) {
    uint32_t esp = g_esp;
    g_esp = esp - 4 * (uint32_t)(n + 1);
    MEM32(g_esp) = 0;
    for (int i = 0; i < n; i++) MEM32(g_esp + 4 + 4 * (uint32_t)i) = arg[i];
    g_ecx = self;
    fn();
    g_esp = esp;
    return g_eax;
}

/* ---- the size of a mission's picture -------------------------------------------
 * Asked for everywhere through these five (+0x48 of the settings object: the video mode); the
 * menus ask two others, always 800x600. */
static const int k_mode_w[4] = { 640, 800, 1024, 1280 }, k_mode_h[4] = { 480, 600, 768, 1024 };
static uint32_t mode_w(uint32_t m) { return (uint32_t)(g_size_w ? g_size_w : k_mode_w[m > 3 ? 0 : m]); }
static uint32_t mode_h(uint32_t m) { return (uint32_t)(g_size_w ? g_size_h : k_mode_h[m > 3 ? 0 : m]); }
void sub_00565900(void) { g_eax = mode_w(MEM32(g_esp + 4)); g_esp += 4 + 4; }
void sub_00565950(void) { g_eax = mode_h(MEM32(g_esp + 4)); g_esp += 4 + 4; }
void sub_005659A0(void) { g_eax = mode_w(MEM32(g_ecx + 0x48)); g_esp += 4; }
void sub_005659E0(void) { g_eax = mode_h(MEM32(g_ecx + 0x48)); g_esp += 4; }
void sub_00565A40(void) {
    uint32_t out = MEM32(g_esp + 4), m = MEM32(g_ecx + 0x48);
    MEM32(out) = mode_w(m), MEM32(out + 4) = mode_h(m);
    g_eax = out;
    g_esp += 4 + 4;
}

/* ---- numbers in the archives that are right for 800x600 only --------------------
 * Corrected as the game reads them; the files stay as they are. */
#define MSB_AT 16384u                                    /* INTERFAZ.MSB in Data3.pck */
static struct { uint32_t file, at, n; uint8_t was[12], now[12]; const char *what; } g_fix[8];
static int g_fixes = -1;
static uint8_t msb_key(uint32_t n) { uint32_t v = (n + 2) % 14; return (uint8_t)((n & 15) << 4 | (v < 7 ? v : v + 1)); }
static void fix_text(uint32_t at, const char *was, const char *now, const char *what) {
    uint32_t n = (uint32_t)strlen(was);
    if (n != strlen(now) || n > sizeof g_fix[0].was) return;
    g_fix[g_fixes].file = 825344, g_fix[g_fixes].at = MSB_AT + at, g_fix[g_fixes].n = n, g_fix[g_fixes].what = what;
    for (uint32_t i = 0; i < n; i++) {
        uint8_t k = (at + i) % 16 ? 0 : msb_key((at + i) / 16);
        g_fix[g_fixes].was[i] = (uint8_t)(was[i] ^ k), g_fix[g_fixes].now[i] = (uint8_t)(now[i] ^ k);
    }
    g_fixes++;
}
static void fixes_start(void) {
    static const uint32_t wrong = 1677, right = 163;
    char t[24];
    g_fixes = 0;
    if (!g_size_w) return;
    g_fix[0].file = 519475200, g_fix[0].at = 66338816u + 0xD58, g_fix[0].n = 4, g_fix[0].what = "the bar's right half";
    memcpy(g_fix[0].was, &wrong, 4), memcpy(g_fix[0].now, &right, 4);
    g_fixes = 1;
    snprintf(t, sizeof t, "( 0,%4d ) ]", g_size_h - 150);
    fix_text(34359, "( 0, 450 ) ]", t, "the portraits' place");
    snprintf(t, sizeof t, ".Y %-4d]", g_size_h - 73);
    fix_text(43675, ".Y 527 ]", t, "the weapons' list");
    fix_text(50017, ".Y 527 ]", t, "the things' list");
    fix_text(5375 + 8, "544", "-56", "the weapon in hand");
    fix_text(5414 + 8, "544", "-56", "the thing in hand");
    fix_text(5531 + 7, " 483", "-117", "the ninth of the many");
    fix_text(6194 + 1, "-390", " 410", "the third action");
}
void wide_read(uint32_t file_size, uint32_t start, uint8_t *to, uint32_t got) {
    uint32_t end = start + got;
    if (g_fixes < 0) fixes_start();
    for (int k = 0; k < g_fixes; k++) {
        uint32_t a = start > g_fix[k].at ? start : g_fix[k].at, z = end < g_fix[k].at + g_fix[k].n ? end : g_fix[k].at + g_fix[k].n;
        if (a >= z || file_size != g_fix[k].file) continue;
        if (memcmp(to + (a - start), g_fix[k].was + (a - g_fix[k].at), z - a)) continue;
        memcpy(to + (a - start), g_fix[k].now + (a - g_fix[k].at), z - a);
        fprintf(stderr, "[wide] %s\n", g_fix[k].what);
    }
}

/* ---- the moving train's landscape ----------------------------------------------- */
void game_004A7DB0(void);
void sub_004A7C30(void);                                 /* where the first strip is */
void sub_0041BE40(void);                                 /* a drawing by name */
void sub_004A4F30(void);                                 /* draws it */
static void train_part(uint32_t pic, uint32_t draw, int x, int w, int y0, int y1, int at, const int *all) {
    if (y0 < 0) y0 = 0;
    if (y1 > all[3]) y1 = all[3];
    if (y0 >= y1 || w <= 0) return;
    MEM32(pic + 4) = (uint32_t)(all[0] + (x > 0 ? x : 0)), MEM32(pic + 8) = (uint32_t)(all[1] + y0);
    MEM32(pic + 12) = (uint32_t)w, MEM32(pic + 16) = (uint32_t)(y1 - y0);
    uint32_t a[11] = { (uint32_t)(x < 0 ? x : 0), (uint32_t)(at - y0), draw, 0, 0, 1, 0x20, 0, 0, 0, 0x3F800000 };
    guest_call(sub_004A4F30, pic, 11, a);
}
void sub_004A7DB0(void) {
    uint32_t self = g_ecx, side = MEM32(g_esp + 0x14), pic = MEM32(g_esp + 0x18);
    if (g_size_w && side < 4) {
        static uint32_t block;                           /* the place asked for (two numbers), then the drawing's name */
        uint32_t at = guest_block(&block, 32), name = at + 8;
        snprintf(hle_ptr(name), 24, "FondoTren%u", side);
        uint32_t find[4] = { MEM32(g_esp + 0xC), side, at, 0x3F800000 };
        uint32_t draw = guest_call(sub_0041BE40, MEM32(MEM32(MEM32(0x00E3EF5C) + 0x448) + 0x24), 1, &name);
        int all[4], step = side & 1 ? 0x474 : -0x17C, up = side & 1 ? 350 : 400, down = 200;   /* from 600 on: the track */
        for (uint32_t i = 0; i < 4; i++) all[i] = (int)MEM32(pic + 4 + 4 * i);
        guest_call(sub_004A7C30, self, 4, find);
        if (draw) {
            int x = (int)MEM32(at), y = (int)MEM32(at + 4) + (int)MEM32(0x00BD2088 + 4 * side);
            int own = (int)MEM32(draw + 0x20), high = (int)MEM32(draw + 0x14);
            for (; x < all[2]; x += 1024, y += step) {
                int l = x > 0 ? x : 0, r = x + 1024 < all[2] ? x + 1024 : all[2], w = r - l, top = y - own, end = top + high;
                for (int t = top; t > 0; t -= up) train_part(pic, draw, x, w, t - up, t, y + t - up - top, all);
                for (int t = end; t < all[3]; t += down) train_part(pic, draw, x, w, t, t + down, y + t + down - end, all);
            }
        }
        for (uint32_t i = 0; i < 4; i++) MEM32(pic + 4 + 4 * i) = (uint32_t)all[i];
        g_ecx = self;
    }
    game_004A7DB0();
}

/* ---- no black beside the map -------------------------------------------------- */
#define MAP_ZOOM 2.0f
void game_006C87C0(void);
void game_00485570(void);
/* 1: x, y, zoom had to change */
static int map_fill(uint32_t view, float *x, float *y, float *zoom) {
    uint32_t owner = MEM32(view + 0x20), cam = owner ? MEM32(owner + 0xC8) : 0, map = cam ? MEM32(cam + 0xD4) : 0;
    uint32_t scene = owner ? MEM32(owner + 0x110) : 0;
    float w, h, vw, vh, least, z = *zoom, nx = *x, ny = *y;
    if (!g_size_w || !map || !scene || MEM32(scene + 0xDC) == 1 || MEM32(cam + 0x48) <= 800 || !MEM32(map + 0x34) || !(z > 0)) return 0;
    w = (float)MEM32(map + 0x14) * f32(map + 0x30), h = (float)MEM32(map + 0x18) * f32(map + 0x30);
    vw = (float)MEM32(cam + 0x48), vh = (float)MEM32(cam + 0x4C);
    if (!(w > 1 && h > 1)) return 0;
    /* A map that holds the view in a polygon (+0x24: 2) too small for this picture: the game would zoom
     * in without end, so that map gets the rectangle (1; +0x28, +0x2C its size). */
    {
        static uint32_t loose; static float loose_w, loose_h;
        if (MEM32(view + 0x24) == 2 && z > 4.1f && f32(view + 0x10) > 4.1f) loose = map, loose_w = w, loose_h = h;
        if (MEM32(view + 0x24) == 2 && map == loose && w == loose_w && h == loose_h)
            MEM32(view + 0x28) = (uint32_t)w, MEM32(view + 0x2C) = (uint32_t)h, MEM32(view + 0x24) = 1;
    }
    least = vw / w > vh / h ? vw / w : vh / h;
    if (least > MAP_ZOOM) least = MAP_ZOOM;
    if (z < least) nx += vw / 2 / z - vw / 2 / least, ny += vh / 2 / z - vh / 2 / least, z = least;   /* the middle stays */
    vw /= z, vh /= z;
    nx = vw >= w ? (w - vw) / 2 : nx < 0 ? 0 : nx > w - vw ? w - vw : nx;
    ny = vh >= h ? (h - vh) / 2 : ny < 0 ? 0 : ny > h - vh ? h - vh : ny;
    if (z == *zoom && fabsf(nx - *x) < 1 && fabsf(ny - *y) < 1) return 0;
    {   /* the log says it once for each map */
        static float was_w, was_h;
        if (w != was_w || h != was_h)
            fprintf(stderr, "[zoom] map %.0fx%.0f in %ux%u: %.0f,%.0f zoom %.3f -> %.0f,%.0f zoom %.3f\n", w, h, MEM32(cam + 0x48),
                    MEM32(cam + 0x4C), *x, *y, *zoom, nx, ny, z);
        was_w = w, was_h = h;
    }
    *x = nx, *y = ny, *zoom = z;
    return 1;
}
void sub_006C87C0(void) {
    uint32_t at = MEM32(g_esp + 4) + 0x10;
    float v[3] = { f32(at), f32(at + 4), f32(at + 8) };
    if (map_fill(g_ecx, &v[0], &v[1], &v[2])) MEMF(at) = v[0], MEMF(at + 4) = v[1], MEMF(at + 8) = v[2];
    game_006C87C0();
}
/* The view a camera belongs to, from the game's own list: six owners and the one in front. */
static uint32_t view_of(uint32_t cam) {
    uint32_t game = MEM32(0x00E3EF5C), list = game ? MEM32(game + 0x1C) : 0, owner, view;
    for (uint32_t i = 0; list && i < 8; i++)
        if (i != 6 && (owner = MEM32(list + 8 + 4 * i)) != 0 && MEM32(owner + 0xC8) == cam)
            return (view = MEM32(owner + 0xB0)) != 0 && MEM32(view + 0x20) == owner ? view : 0;
    return 0;
}
void sub_00485570(void) {
    uint32_t cam = g_ecx, view = g_size_w && cam ? view_of(cam) : 0;
    if (view) {
        float at[3] = { f32(view + 8), f32(view + 0xC), f32(view + 0x10) };
        if (map_fill(view, &at[0], &at[1], &at[2])) {
            uint32_t keep = g_esp, set = g_esp -= 0x1C;  /* the seven words 0x006C87C0 is given: no place in 3D, then x, y, zoom */
            for (uint32_t i = 0; i < 0x10; i += 4) MEM32(set + i) = 0;
            for (uint32_t i = 0; i < 3; i++) MEMF(set + 0x10 + 4 * i) = at[i];
            g_esp -= 8;
            MEM32(g_esp + 4) = set, MEM32(g_esp) = 0;
            g_ecx = view;
            game_006C87C0();
            g_esp = keep, g_ecx = cam;
        }
    }
    game_00485570();
}
/* The zoom may stay between two of its levels, where the map's edge stopped it. */
void game_0067E3B0(void);
void sub_0067E3B0(void) {
    game_0067E3B0();
    if (g_size_w && g_eax == 0xFFFFFFFF && f32(g_esp) < 1.4f) g_eax = 0;   /* +0: its argument, now that it has returned */
}

/* ---- a mission's title in the middle, and the black at its end ------------------- */
void game_004EBCC0(void);
void game_004EC180(void);
void game_0041DEB0(void);
static uint32_t g_title_w, g_title_h;
static void title_layer(uint32_t layer, float x, const uint32_t *arg) {
    uint32_t a[7];
    memcpy(a, arg, sizeof a);
    a[0] = layer, memcpy(&a[1], &x, 4);
    for (int i = 6; i >= 0; i--) g_esp -= 4, MEM32(g_esp) = a[i];
    g_esp -= 4, MEM32(g_esp) = 0;
    game_004EC180();
    g_esp += 28;
}
void sub_004EBCC0(void) {
    uint32_t pic = MEM32(g_esp + 4);
    g_title_w = g_size_w && pic ? MEM32(pic + 0xC) : 0, g_title_h = g_title_w ? MEM32(pic + 0x10) : 0;
    game_004EBCC0();
    g_title_w = 0;
}
void sub_004EC180(void) {
    uint32_t arg[7], keep = g_esp;
    for (uint32_t i = 0; i < 7; i++) arg[i] = MEM32(g_esp + 4 + 4 * i);
    if (g_title_w > 800) {
        static uint32_t block;                           /* a copy of the layer: six numbers */
        uint32_t part = guest_block(&block, 24);
        float x, scale, left, right, w; int own, n;
        memcpy(&x, &arg[1], 4), memcpy(&scale, &arg[3], 4);
        x += (float)((int)g_title_w - 800) / 2;
        for (uint32_t i = 0; i < 24; i += 4) MEM32(part + i) = MEM32(arg[0] + i);
        own = (int)MEM32(part + 8);
        if (own >= 780 && (arg[5] & 0xFF) && scale > 0.05f) {
            left = x + (int)MEM32(part + 16) - own * scale / 2, right = left + own * scale - 1;
            MEM32(part + 8) = 200, MEM32(part + 16) = 0, w = 200 * scale - 1;
            for (n = (int)(((float)g_title_w - right) / w); n >= 0; n--) title_layer(part, right + n * w + 100 * scale, arg);
            title_layer(arg[0], x, arg);
            for (left += 1; left > 0; left -= w) title_layer(part, left - 100 * scale, arg);
        } else title_layer(arg[0], x, arg);
        g_esp = keep + 4;                                /* as its own ret; the caller takes the arguments off */
        return;
    }
    game_004EC180();
}
void sub_0041DEB0(void) {                                /* (rectangle, its size in floats, colours, place, ...) */
    if (g_title_w > 800) {
        uint32_t rect = MEM32(g_esp + 4), size = MEM32(g_esp + 8);
        if (MEM32(rect + 8) == 800 && MEM32(rect + 12) == 600) {
            MEM32(rect + 8) = g_title_w, MEM32(rect + 12) = g_title_h;
            MEMF(size) = (float)g_title_w, MEMF(size + 4) = (float)g_title_h;
        }
    }
    game_0041DEB0();
}

/* ---- the words "HELP" and "CLOSE" in the two help windows, and the manual's mouse ---- */
static int g_help, g_help_x, g_help_y;                   /* 1 the hint, 2 the manual is being drawn; how far to move */
void game_005FAC00(void);
void game_005FB810(void);
void game_005FBAE0(void);
void game_0045C250(void);
void game_00975180(void);
void sub_005FAC00(void) {
    uint32_t pic = MEM32(g_esp + 4);
    if (g_size_w && pic) g_help = 1, g_help_x = (int)MEM32(pic + 0xC) / 2 - 400, g_help_y = (int)MEM32(pic + 0x10) / 2 - 300;
    game_005FAC00();
    g_help = 0;
}
void sub_005FB810(void) {
    if (g_size_w) g_help = 2, g_help_x = (int)MEM32(g_ecx + 0x58) - 400, g_help_y = (int)MEM32(g_ecx + 0x5C) - 300;
    game_005FB810();
    g_help = 0;
}
void sub_005FBAE0(void) {
    uint32_t win = g_ecx, event = MEM32(g_esp + 4), y;
    if (!g_size_w || MEM32(event) != 0x201 /* the mouse moved */ || !(MEM8(win + 0x68) | MEM8(win + 0x69))) { game_005FBAE0(); return; }
    y = MEM32(event + 8);
    MEM32(event + 8) = y - (MEM32(win + 0x5C) - 300);
    game_005FBAE0();
    MEM32(event + 8) = y;
}
static void help_move(uint32_t at) { MEM32(at) += (uint32_t)g_help_x, MEM32(at + 4) += (uint32_t)g_help_y; }
void sub_0045C250(void) {
    uint32_t x = MEM32(g_esp + 8), y = MEM32(g_esp + 12);
    if ((g_help == 1 && x == 400 && y == 218) || (g_help == 2 && ((x == 402 && y == 97) || (x == 482 && y == 493)))) help_move(g_esp + 8);
    game_0045C250();
}
void sub_00975180(void) {
    if (g_help == 1 && MEM32(g_esp + 4) == 400 && MEM32(g_esp + 8) == 383) help_move(g_esp + 4);
    game_00975180();
}
