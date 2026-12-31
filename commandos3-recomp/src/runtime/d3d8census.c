/*
 * d3d8census.c: --d3d8-census: which of Direct3D 8's methods the game calls, how often and with which values.
 * For the Mac, where Direct3D 8 has to be made: what is not on this list need not be (docs/mac.md).
 *
 * Every slot of an interface's vtable gets a few bytes of code that call count() and then go on to the
 * real method. Direct3D changes slots of its own while it runs (state blocks, faster versions), so the code is put
 * back at each new scene, in front of what is there then. What the host itself calls to fetch the picture is left out (g_d3d8_ours).
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "d3d8hook.h"

enum { KINDS = 6, SLOTS = 97, VALUES = 1500 };
static const char* const KIND[KINDS] = { "D3D8", "Device", "Texture", "VertexBuffer", "IndexBuffer", "Surface" };
static const int METHODS[KINDS] = { 16, 97, 19, 14, 14, 11 };
int g_d3d8_census, g_d3d8_ours;
static unsigned g_n[KINDS][SLOTS];
static struct { int kind, slot, n; uint32_t v[6]; unsigned times; } g_v[VALUES];
static int g_vs;
static CRITICAL_SECTION g_cs;

static void value(int kind, int slot, int n, uint32_t a, uint32_t b, uint32_t c, uint32_t d, uint32_t e, uint32_t f) {
    uint32_t v[6] = { a, b, c, d, e, f };
    int i;
    for (i = 0; i < g_vs; i++) if (g_v[i].kind == kind && g_v[i].slot == slot && !memcmp(g_v[i].v, v, sizeof v)) { g_v[i].times++; return; }
    if (g_vs < VALUES) { g_v[i].kind = kind; g_v[i].slot = slot; g_v[i].n = n; memcpy(g_v[i].v, v, sizeof v); g_v[i].times = 1; g_vs++; }
}
void d3d8_census_object(int kind, void* o);
static struct { void** vt; int kind; } g_seen[32];
static int g_seen_n;
static void __cdecl count(int kind, int slot, const uint32_t* a);

/* The code in front of one method. Direct3D keeps copies of its slots, ours among them, and calls on through them:
 * so a method always keeps the code it got first, or two would call each other for ever. */
static uint8_t *g_code, *g_code_end;
static struct { int kind, slot; void* real; uint8_t* code; } g_front[2048];
static int g_fronts;
static void attach(int i);
typedef HRESULT (WINAPI *begin_t)(void*);
static begin_t g_begin;
static HRESULT WINAPI begin_block(void* dev) {                      /* BeginStateBlock puts other methods into the slots: count those, too */
    HRESULT hr = g_begin(dev);
    for (int i = 0; i < g_seen_n; i++) if (g_seen[i].kind == 1) attach(i);
    return hr;
}
static void* front(int kind, int s, void* real) {
    uint8_t *c, *p;
    int i;
    if ((uint8_t*)real >= g_code && (uint8_t*)real < g_code_end) return real;
    for (i = 0; i < g_fronts; i++) if (g_front[i].kind == kind && g_front[i].slot == s && g_front[i].real == real) return g_front[i].code;
    if (i == 2048) return real;
    if (!g_code) g_code = g_code_end = (uint8_t*)VirtualAlloc(NULL, 2048 * 32, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!g_code) return real;
    if (kind == 1 && s == 52 && !g_begin) g_begin = (begin_t)real, real = (void*)begin_block;
    p = c = g_code_end; g_code_end += 32;
    *p++ = 0x60;                                                    /* pushad */
    *p++ = 0x8D; *p++ = 0x44; *p++ = 0x24; *p++ = 0x24;             /* lea eax, [esp + 36]: past the registers and the return address */
    *p++ = 0x50;                                                    /* push eax */
    *p++ = 0x6A; *p++ = (uint8_t)s; *p++ = 0x6A; *p++ = (uint8_t)kind;
    *p++ = 0xE8; *(int32_t*)p = (int32_t)((uint8_t*)count - (p + 4)); p += 4;
    *p++ = 0x83; *p++ = 0xC4; *p++ = 12;                            /* add esp, 12 */
    *p++ = 0x61;                                                    /* popad */
    *p++ = 0xE9; *(int32_t*)p = (int32_t)((uint8_t*)real - (p + 4));
    g_front[g_fronts].kind = kind; g_front[g_fronts].slot = s; g_front[g_fronts].real = real; g_front[g_fronts++].code = c;
    return c;
}
static void attach(int i) {
    DWORD old;
    int n = METHODS[g_seen[i].kind];
    void** vt = g_seen[i].vt;
    if (!VirtualProtect(vt, n * sizeof *vt, PAGE_READWRITE, &old)) return;
    for (int s = 0; s < n; s++) vt[s] = front(g_seen[i].kind, s, vt[s]);
}
static uint32_t pow2(uint32_t n) { uint32_t p = 1; while (p < n) p *= 2; return p; }

/* a: the arguments, a[0] the object */
static void __cdecl count(int kind, int slot, const uint32_t* a) {
    if (g_d3d8_ours) return;
    EnterCriticalSection(&g_cs);
    g_n[kind][slot]++;
    if (kind == 1 && slot == 34) for (int i = 0; i < g_seen_n; i++) attach(i);   /* BeginScene */
#define V(n, a, b, c, d, e, f) value(kind, slot, n, a, b, c, d, e, f)
    if (kind == 0) {
        if (slot == 9) V(4, a[2], a[3], a[4], a[5], 0, 0);          /* CheckDeviceType */
        if (slot == 10) V(5, a[2], a[3], a[4], a[5], a[6], 0);      /* CheckDeviceFormat: type, adapter's, usage, resource, format */
    } else if (kind == 1) switch (slot) {
        case 20: V(6, a[1], a[2], a[3], a[4], a[5], a[6]); break;   /* CreateTexture */
        case 23: V(4, a[1], a[2], a[3], a[4], 0, 0); break;         /* CreateVertexBuffer: size, usage, FVF, pool */
        case 24: V(4, a[1], a[2], a[3], a[4], 0, 0); break;
        case 25: case 26: case 27: V(3, a[1], a[2], a[3], 0, 0, 0); break;
        case 28: {                                                  /* CopyRects: from and to, each format, usage, size; how many */
            uint32_t d[2][8] = { 0 };                               /* D3DSURFACE_DESC: format, type, usage, pool, bytes, samples, width, height */
            g_d3d8_ours++;
            for (int i = 0; i < 2; i++) { void* o = (void*)(uintptr_t)a[i ? 4 : 1]; ((HRESULT (WINAPI*)(void*, void*))(*(void***)o)[8])(o, d[i]); }
            g_d3d8_ours--;
            V(6, d[0][0] << 8 | d[0][2], d[0][3], d[0][6] << 16 | d[0][7], d[1][0] << 8 | d[1][2], d[1][6] << 16 | d[1][7], a[3]);
            break; }
        case 31: {                                                  /* SetRenderTarget: format, usage, size; with a depth buffer */
            uint32_t d[8] = { 0 };
            g_d3d8_ours++;
            if (a[1]) ((HRESULT (WINAPI*)(void*, void*))(*(void***)(uintptr_t)a[1])[8])((void*)(uintptr_t)a[1], d);
            g_d3d8_ours--;
            V(3, d[0] << 8 | d[2], d[6] << 16 | d[7], a[2] != 0, 0, 0, 0);
            break; }
        case 36: V(3, a[1], a[3], a[4], 0, 0, 0); break;            /* Clear: rectangles, flags, colour */
        case 37: V(1, a[1], 0, 0, 0, 0, 0); break;                  /* SetTransform */
        case 50: V(2, a[1], a[2], 0, 0, 0, 0); break;               /* SetRenderState */
        case 61: V(2, a[1], a[2] != 0, 0, 0, 0, 0); if (a[2]) d3d8_census_object(2, (void*)(uintptr_t)a[2]); break;
        case 63: V(3, a[1], a[2], a[3], 0, 0, 0); break;            /* SetTextureStageState */
        case 70: V(2, a[1], pow2(a[3]), 0, 0, 0, 0); break;         /* draws: kind, how many (up to) */
        case 71: V(2, a[1], pow2(a[5]), 0, 0, 0, 0); break;
        case 72: V(3, a[1], pow2(a[2]), a[4], 0, 0, 0); break;
        case 73: V(4, a[1], pow2(a[4]), a[6], a[8], 0, 0); break;
        case 76: V(1, a[1], 0, 0, 0, 0, 0); break;                  /* SetVertexShader: an FVF or a shader */
        case 83: V(2, a[1], a[3], 0, 0, 0, 0); if (a[2]) d3d8_census_object(3, (void*)(uintptr_t)a[2]); break;
        case 85: if (a[1]) d3d8_census_object(4, (void*)(uintptr_t)a[1]); break;
        case 88: V(1, a[1], 0, 0, 0, 0, 0); break;
    } else if (kind == 2) {
        if (slot == 16) V(3, a[1], a[3] != 0, a[4], 0, 0, 0);       /* LockRect: level, part, flags */
        if (slot == 15) V(1, a[1], 0, 0, 0, 0, 0);
    } else if (kind == 3 || kind == 4) {
        if (slot == 11) V(2, a[2] != 0, a[4], 0, 0, 0, 0);          /* Lock: part, flags */
    } else if (slot == 9) V(2, a[2] != 0, a[3], 0, 0, 0, 0);
    LeaveCriticalSection(&g_cs);
}

void d3d8_census_object(int kind, void* o) {
    void** vt = *(void***)o;
    if (!g_d3d8_census) return;
    if (!g_seen_n) InitializeCriticalSection(&g_cs);
    for (int i = 0; i < g_seen_n; i++) if (g_seen[i].vt == vt) return;
    if (g_seen_n == 32) return;
    g_seen[g_seen_n].vt = vt; g_seen[g_seen_n].kind = kind;
    attach(g_seen_n++);
}

void d3d8_census_say(void) {
    if (!g_d3d8_census) return;
    for (int k = 0; k < KINDS; k++) for (int s = 0; s < METHODS[k]; s++) {
        if (g_n[k][s]) fprintf(stderr, "[census] %s %d: %u\n", KIND[k], s, g_n[k][s]);
        for (int i = 0; i < g_vs; i++) if (g_v[i].kind == k && g_v[i].slot == s) {
            fprintf(stderr, "[census]     %s %d (", KIND[k], s);
            for (int j = 0; j < g_v[i].n; j++) fprintf(stderr, "%s%X", j ? " " : "", g_v[i].v[j]);
            fprintf(stderr, ") x%u\n", g_v[i].times);
        }
    }
    fflush(stderr);
}
