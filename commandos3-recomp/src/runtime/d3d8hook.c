/*
 * d3d8hook.c: Commandos 3's picture. The game draws with Direct3D 8 and takes the
 * whole screen. Here the device is made for its window instead, and what it would
 * show is copied out of the back buffer and given to the presenter (host.c,
 * frame_put), as the DirectDraw games' pictures are.
 *
 * Windows' own d3d8.dll is used, not the one in the game's folder (a wrapper of
 * GOG's that turns Direct3D 8 into 9). The Windows SDK has no d3d8.h any more, so the
 * interfaces are called by their place in the vtable.
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "native32.h"
#include "d3d8hook.h"

#define ARG(n) MEM32(g_esp + 4 + 4 * (n))
#define VT(o) (*(void***)(o))

typedef struct {                          /* D3DPRESENT_PARAMETERS of Direct3D 8 */
    UINT w, h; DWORD format; UINT count; DWORD multisample, swap; HWND window;
    BOOL windowed, auto_depth; DWORD depth_format, flags; UINT refresh, interval;
} params8;
typedef struct { INT pitch; void* bits; } locked8;
enum { F_A8R8G8B8 = 21, F_X8R8G8B8 = 22, F_R5G6B5 = 23, F_X1R5G5B5 = 24 };

typedef HRESULT (WINAPI *create_t)(void*, UINT, DWORD, HWND, DWORD, params8*, void**);
typedef HRESULT (WINAPI *reset_t)(void*, params8*);
typedef HRESULT (WINAPI *present_t)(void*, const RECT*, const RECT*, HWND, const RGNDATA*);
typedef HRESULT (WINAPI *backbuffer_t)(void*, UINT, DWORD, void**);
typedef HRESULT (WINAPI *image_t)(void*, UINT, UINT, DWORD, void**);
typedef HRESULT (WINAPI *copyrects_t)(void*, void*, const RECT*, UINT, void*, const POINT*);
typedef HRESULT (WINAPI *lock_t)(void*, locked8*, const RECT*, DWORD);
typedef HRESULT (WINAPI *unlock_t)(void*);
typedef ULONG (WINAPI *release_t)(void*);

static create_t g_create;
static reset_t g_reset;
static present_t g_present;
static params8 g_pp;                      /* as the device has it */
static void* g_copy;                      /* the picture in ordinary memory */
int g_d3d8_native_present;                /* --classic */

static void patch(void** slot, void* with, void** was) {
    DWORD old;
    if (g_d3d8_census && *was) return;    /* the counter stands in front of ours: not a second time */
    if (*slot == with || !VirtualProtect(slot, sizeof *slot, PAGE_READWRITE, &old)) return;
    *was = *slot;
    *slot = with;
    VirtualProtect(slot, sizeof *slot, old, &old);
}

static void say(const char* what, const params8* p, HRESULT hr) {
    fprintf(stderr, "[d3d8] %s %ux%u format %lu x%u, swap %lu, %s, depth %lu, flags %lX, interval %X: %08lX\n", what, p->w, p->h,
            p->format, p->count, p->swap, p->windowed ? "windowed" : "full screen", p->auto_depth ? p->depth_format : 0, p->flags, p->interval, hr);
}

/* What the game asked for, made to fit a window: the back buffer in the desktop's
 * format (Direct3D 8 allows no other there), no rate and no interval of its own. */
static void in_window(params8* p) {
    if (g_d3d8_native_present) return;
    p->windowed = TRUE;
    p->refresh = 0;
    p->interval = 0;
    if (p->swap == 4) p->swap = 3;        /* COPY_VSYNC: COPY */
    if (p->format != F_X8R8G8B8 && p->format != F_A8R8G8B8) p->format = F_X8R8G8B8;
}

static void drop_copy(void) {
    if (g_copy) ((release_t)VT(g_copy)[2])(g_copy);
    g_copy = NULL;
}

/* ---- "draws" of --control: the next picture's draw calls in the log, each with its texture's size, its
 * first corners and the game's functions that asked for it (return addresses on its stack). */
int g_d3d8_draws;                         /* 1: from the next picture on; 2: writing */
typedef HRESULT (WINAPI *gettexture_t)(void*, DWORD, void**);
typedef HRESULT (WINAPI *leveldesc_t)(void*, UINT, DWORD*);
typedef HRESULT (WINAPI *getshader_t)(void*, DWORD*);
typedef HRESULT (WINAPI *getstream_t)(void*, UINT, void**, UINT*);
typedef HRESULT (WINAPI *lockvb_t)(void*, UINT, UINT, BYTE**, DWORD);
typedef HRESULT (WINAPI *draw_t)(void*, DWORD, UINT, UINT);
typedef HRESULT (WINAPI *drawi_t)(void*, DWORD, UINT, UINT, UINT, UINT);
typedef HRESULT (WINAPI *drawup_t)(void*, DWORD, UINT, const void*, UINT);
typedef HRESULT (WINAPI *drawiup_t)(void*, DWORD, UINT, UINT, UINT, const void*, DWORD, const void*, UINT);
static draw_t g_draw;
static drawi_t g_drawi;
static drawup_t g_drawup;
static drawiup_t g_drawiup;

static void draw_say(void* dev, const char* what, DWORD type, UINT count, const BYTE* v, UINT stride) {
    void* t = NULL;
    DWORD d[8] = { 0 }, fvf = 0;
    ((gettexture_t)VT(dev)[60])(dev, 0, &t);
    if (t) ((leveldesc_t)VT(t)[14])(t, 0, d), ((release_t)VT(t)[2])(t);
    ((getshader_t)VT(dev)[77])(dev, &fvf);
    fprintf(stderr, "[draw] %s type %lu x%u, texture %lux%lu, FVF %lX", what, type, count, d[6], d[7], fvf);
    if (v && (fvf & 0xE) == 4) {          /* XYZRHW: pixels */
        UINT at = 16 + (fvf & 0x40 ? 4 : 0) + (fvf & 0x80 ? 4 : 0);
        for (int i = 0; i < 4; i++) {
            const float* f = (const float*)(v + i * stride);
            const float* uv = (const float*)(v + i * stride + at);
            fprintf(stderr, " (%.0f,%.0f", f[0], f[1]);
            if (fvf & 0xF00) fprintf(stderr, " %.3f,%.3f", uv[0], uv[1]);
            fprintf(stderr, ")");
        }
    }
    fprintf(stderr, " from");
    for (uint32_t a = g_esp, n = 0; n < 12 && a < g_esp + 0x600; a += 4) {
        uint32_t r = MEM32(a);
        if (r < 0x401005 || r >= 0xB7C000) continue;
        const uint8_t* c = (const uint8_t*)(uintptr_t)r;
        if (c[-5] == 0xE8 || (c[-2] == 0xFF && (c[-1] & 0x38) == 0x10) || (c[-3] == 0xFF && (c[-2] & 0x38) == 0x10) ||
            (c[-6] == 0xFF && (c[-5] & 0x38) == 0x10)) fprintf(stderr, " %06X", r), n++;
    }
    fprintf(stderr, "\n");
}
static void draw_say_vb(void* dev, const char* what, DWORD type, UINT first, UINT count) {
    void* vb = NULL;
    UINT stride = 0;
    BYTE* v = NULL;
    ((getstream_t)VT(dev)[84])(dev, 0, &vb, &stride);
    if (vb && ((lockvb_t)VT(vb)[11])(vb, 0, 0, &v, 0x10) < 0) v = NULL;
    draw_say(dev, what, type, count, v ? v + first * stride : NULL, stride);
    if (v) ((unlock_t)VT(vb)[12])(vb);
    if (vb) ((release_t)VT(vb)[2])(vb);
}
static HRESULT WINAPI hook_draw(void* dev, DWORD type, UINT first, UINT count) {
    if (g_d3d8_draws == 2) draw_say_vb(dev, "DP", type, first, count);
    return g_draw(dev, type, first, count);
}
static HRESULT WINAPI hook_drawi(void* dev, DWORD type, UINT low, UINT nv, UINT start, UINT count) {
    if (g_d3d8_draws == 2) {              /* two textures: the water; the extent of its corners and of both textures' places */
        void *vb = NULL, *t = NULL; UINT stride = 0; BYTE* v = NULL; DWORD d[8] = { 0 };
        draw_say_vb(dev, "DIP", type, low, count);
        ((gettexture_t)VT(dev)[60])(dev, 1, &t);
        if (t) ((leveldesc_t)VT(t)[14])(t, 0, d), ((release_t)VT(t)[2])(t);
        ((getstream_t)VT(dev)[84])(dev, 0, &vb, &stride);
        if (vb && stride >= 36 && ((lockvb_t)VT(vb)[11])(vb, 0, 0, &v, 0x10) >= 0) {
            static const int at[6] = { 0, 1, 5, 6, 7, 8 };
            fprintf(stderr, "[water] %u corners, stage 1 %lux%lu:", nv, d[6], d[7]);
            for (int k = 0; k < 6; k++) {
                float lo = 1e9f, hi = -1e9f;
                for (UINT i = 0; i < nv; i++) { float f = ((const float*)(v + (low + i) * stride))[at[k]]; if (f < lo) lo = f; if (f > hi) hi = f; }
                fprintf(stderr, " %s %.3f..%.3f", (const char*[]){ "x", "y", "u0", "v0", "u1", "v1" }[k], lo, hi);
            }
            fprintf(stderr, "\n");
            ((unlock_t)VT(vb)[12])(vb);
        }
        if (vb) ((release_t)VT(vb)[2])(vb);
    }
    return g_drawi(dev, type, low, nv, start, count);
}
static HRESULT WINAPI hook_drawup(void* dev, DWORD type, UINT count, const void* v, UINT stride) {
    if (g_d3d8_draws == 2) draw_say(dev, "UP", type, count, v, stride);
    return g_drawup(dev, type, count, v, stride);
}
static HRESULT WINAPI hook_drawiup(void* dev, DWORD type, UINT low, UINT nv, UINT count, const void* ix, DWORD f, const void* v, UINT stride) {
    if (g_d3d8_draws == 2) draw_say(dev, "IUP", type, count, v, stride);
    return g_drawiup(dev, type, low, nv, count, ix, f, v, stride);
}

/* The game's full screen has 16 bits a pixel (0x00411926), and some of its pictures are written straight into the back
 * buffer that way (0x00410940: the train of a moving level, the mission menu's background). Ours has the desktop's 32.
 * So a lock of it by that function (host.c wraps it) gives a copy in 16 bits, and the unlock takes over the pixels that
 * were changed. The movies' lock is another: Bink asks for the buffer's format and writes 32 bits by itself. */
int g_d3d8_16;                            /* 1: that function is running */
static backbuffer_t g_backbuffer;
static lock_t g_lock;
static unlock_t g_unlock;
static void* g_back;                      /* the back buffer the game was given; compared only */
static DWORD g_asked;                     /* the format the game asked for */
static WORD *g_16, *g_16was;              /* the copy, and as it was handed out */
static RECT g_16at;
static locked8 g_32;
static HRESULT WINAPI hook_lock(void* o, locked8* l, const RECT* at, DWORD flags) {
    HRESULT hr = g_lock(o, l, at, flags);
    int w, h, x, y;
    if (hr < 0 || !g_d3d8_16 || o != g_back || g_asked != F_R5G6B5 || g_pp.format == F_R5G6B5 || g_16) return hr;
    if (at) g_16at = *at; else SetRect(&g_16at, 0, 0, (int)g_pp.w, (int)g_pp.h);
    w = g_16at.right - g_16at.left, h = g_16at.bottom - g_16at.top;
    g_16 = malloc((size_t)w * h * 2), g_16was = malloc((size_t)w * h * 2);
    if (!g_16 || !g_16was) { free(g_16), free(g_16was), g_16 = g_16was = NULL; return hr; }
    for (y = 0; y < h; y++) {
        const DWORD* p = (const DWORD*)((const BYTE*)l->bits + y * l->pitch);
        WORD* q = g_16 + (size_t)y * w;
        for (x = 0; x < w; x++) q[x] = (WORD)((p[x] >> 8 & 0xF800) | (p[x] >> 5 & 0x7E0) | (p[x] >> 3 & 0x1F));
    }
    memcpy(g_16was, g_16, (size_t)w * h * 2);
    g_32 = *l;
    l->bits = g_16, l->pitch = w * 2;
    return hr;
}
static HRESULT WINAPI hook_unlock(void* o) {
    if (o == g_back && g_16) {
        int w = g_16at.right - g_16at.left, h = g_16at.bottom - g_16at.top, x, y;
        for (y = 0; y < h; y++) {
            DWORD* p = (DWORD*)((BYTE*)g_32.bits + y * g_32.pitch);
            const WORD *q = g_16 + (size_t)y * w, *was = g_16was + (size_t)y * w;
            for (x = 0; x < w; x++) if (q[x] != was[x]) {
                DWORD v = q[x], r = v >> 11, g = v >> 5 & 63, b = v & 31;
                p[x] = 0xFF000000 | (r << 3 | r >> 2) << 16 | (g << 2 | g >> 4) << 8 | (b << 3 | b >> 2);
            }
        }
        free(g_16), free(g_16was), g_16 = g_16was = NULL;
    }
    return g_unlock(o);
}
static HRESULT WINAPI hook_backbuffer(void* dev, UINT i, DWORD type, void** out) {
    HRESULT hr = g_backbuffer(dev, i, type, out);
    if (hr >= 0 && !g_d3d8_native_present) {
        g_back = *out;
        d3d8_census_object(5, *out);
        patch(&VT(*out)[9], (void*)hook_lock, (void**)&g_lock);
        patch(&VT(*out)[10], (void*)hook_unlock, (void**)&g_unlock);
    }
    return hr;
}

unsigned g_d3d8_presents;
static HRESULT present_it(void* dev, const RECT* src, const RECT* dst, HWND w, const RGNDATA* dirty) {
    void* back = NULL;
    locked8 l;
    HRESULT hr;
    g_d3d8_presents++;
    if (g_d3d8_draws) g_d3d8_draws = g_d3d8_draws == 1 ? 2 : 0;
    if (g_d3d8_native_present) return g_present(dev, src, dst, w, dirty);
    hr = ((backbuffer_t)VT(dev)[16])(dev, 0, 0, &back);
    { static int said; if (hr < 0 && said++ < 5) fprintf(stderr, "[d3d8] no back buffer: %08lX\n", hr); }
    if (hr < 0) return hr;
    if (!g_copy) hr = ((image_t)VT(dev)[27])(dev, g_pp.w, g_pp.h, g_pp.format, &g_copy);
    if (hr >= 0) hr = ((copyrects_t)VT(dev)[28])(dev, back, NULL, 0, g_copy, NULL);
    ((release_t)VT(back)[2])(back);
    if (hr >= 0 && (hr = ((lock_t)VT(g_copy)[9])(g_copy, &l, NULL, 0x10 /* READONLY */)) >= 0) {
        frame_put(l.bits, (int)g_pp.w, (int)g_pp.h, l.pitch);
        ((unlock_t)VT(g_copy)[10])(g_copy);
    }
    { static int said; if (hr < 0 && said++ < 5) fprintf(stderr, "[d3d8] the picture could not be read: %08lX\n", hr); }
    return hr;
}

static HRESULT WINAPI hook_present(void* dev, const RECT* src, const RECT* dst, HWND w, const RGNDATA* dirty) {
    HRESULT hr;
    static unsigned short said; unsigned short cw;
    __asm { fnstcw cw }
    if (cw != said) fprintf(stderr, "[d3d8] x87 control word at Present: %04X\n", said = cw);
    g_d3d8_ours++;
    hr = present_it(dev, src, dst, w, dirty);
    g_d3d8_ours--;
    return hr;
}
static HRESULT WINAPI hook_reset(void* dev, params8* p) {
    params8 q = *p;
    HRESULT hr;
    drop_copy();
    say("Reset asked for", p, 0);
    g_asked = p->format;
    in_window(&q);
    hr = g_reset(dev, &q);
    say("Reset", &q, hr);
    if (hr >= 0) g_pp = q, d3d8_window(q.window, (int)q.w, (int)q.h);
    return hr;
}

static HRESULT WINAPI hook_create(void* d3d, UINT adapter, DWORD type, HWND focus, DWORD flags, params8* p, void** out) {
    params8 q = *p;
    HRESULT hr;
    say("CreateDevice asked for", p, 0);
    g_asked = p->format;
    in_window(&q);
    if (!q.window) q.window = focus;
    /* FPU_PRESERVE is left as the game has it: the lifted code's arithmetic is its own. */
    unsigned short cw0, cw1;
    __asm { fnstcw cw0 }
    hr = g_create(d3d, adapter, type, focus, flags, &q, out);
    __asm { fnstcw cw1 }
    /* Bits 8 and 9: 0 is single precision, which Direct3D 8 sets without FPU_PRESERVE. */
    fprintf(stderr, "[d3d8] x87 control word %04X before, %04X after\n", cw0, cw1);
    say("CreateDevice", &q, hr);
    fprintf(stderr, "[d3d8] type %lu, behaviour %lX\n", type, flags);
    if (hr >= 0) {
        void** vt = VT(*out);
        drop_copy();
        g_pp = q;
        patch(&vt[14], (void*)hook_reset, (void**)&g_reset);
        patch(&vt[15], (void*)hook_present, (void**)&g_present);
        patch(&vt[16], (void*)hook_backbuffer, (void**)&g_backbuffer);
        patch(&vt[70], (void*)hook_draw, (void**)&g_draw);
        patch(&vt[71], (void*)hook_drawi, (void**)&g_drawi);
        patch(&vt[72], (void*)hook_drawup, (void**)&g_drawup);
        patch(&vt[73], (void*)hook_drawiup, (void**)&g_drawiup);
        d3d8_census_object(1, *out);
        d3d8_window(q.window, (int)q.w, (int)q.h);
    }
    return hr;
}

void shim_Direct3DCreate8(void) {
    static void* (WINAPI *create)(UINT);
    void* o;
    if (!create) {
        char p[MAX_PATH];
        HMODULE m;
        UINT n = GetSystemDirectoryA(p, sizeof p - 16);
        strcpy_s(p + n, sizeof p - n, "\\d3d8.dll");
        m = LoadLibraryA(p);
        create = m ? (void* (WINAPI*)(UINT))GetProcAddress(m, "Direct3DCreate8") : NULL;
    }
    o = create ? create(ARG(0)) : NULL;
    fprintf(stderr, "[d3d8] Direct3DCreate8(%u): %p\n", ARG(0), o);
    if (o) patch(&VT(o)[15], (void*)hook_create, (void**)&g_create), d3d8_census_object(0, o);
    g_eax = (uint32_t)(uintptr_t)o;
    g_esp += 4 + 4;
}
