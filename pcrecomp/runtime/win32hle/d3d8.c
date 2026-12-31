/*
 * d3d8.c - Direct3D 8: IDirect3D8, its device, textures, surfaces and buffers,
 * for a game that draws without shaders (FVF vertices, texture stages). Made
 * for Commandos 3; what that game asks for was counted on Windows and is all
 * here (its docs/mac.md), the rest answers with an error and says so once.
 *
 * The game's objects are ours, in guest memory. What it draws becomes the
 * state and the vertices of d3d_gpu.h's draw(), which Metal draws
 * (d3d_metal.m), or d3d_raster.c in software (HLE_D3DSOFT=1, or no Metal):
 * that one knows a single texture stage, and is there to tell a wrong state
 * from a wrong shader.
 *
 * - Vertices and indices are copied at each draw. So a lock of their buffer
 *   gives the memory as it is and never waits, whatever its flags.
 * - The back buffer always has 32 bits, whatever the game asks for. Present
 *   puts its picture into a second surface, which is DirectDraw's primary for
 *   the presenter (hle_dd_show); the back buffer keeps its own.
 * - The device's whole state is an array of numbers, so a state block is a
 *   list of places and values. While one is recorded nothing is set.
 *
 * HLE_D3D8TRACE=1: every 5 s what was drawn and how long Present took;
 * a number above 1 also lists the draws of the picture of that number.
 */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "win32hle.h"
#include "ddraw_int.h"
#include "d3d_raster.h"
#include "d3d_gpu.h"

#define D3D_OK         0u
#define INVALIDCALL    0x8876086Cu
#define NOTAVAILABLE   0x8876086Au

int hle_d3d8_lock16;                     /* a host's: 1 while a function runs that writes 16-bit pixels into the back buffer */

static int g_trace = -1;
static int trace(void) { if (g_trace < 0) { const char *e = getenv("HLE_D3D8TRACE"); g_trace = e ? atoi(e) : 0; } return g_trace; }
/* Something a game wants and this file does not have: said once each. */
static void once(const char *what, uint32_t a, uint32_t b) {
    static struct { const char *what; uint32_t a; } seen[64];
    static int n;
    for (int i = 0; i < n; i++) if (seen[i].what == what && seen[i].a == a) return;
    if (n < 64) seen[n].what = what, seen[n++].a = a;
    fprintf(stderr, "[d3d8] not here: %s %u (0x%X)\n", what, a, b);
}

/* ---- formats ---- */
typedef struct { uint32_t id; int bpp; uint32_t r, g, b, a; } fmt_t;
static const fmt_t g_fmt[] = {
    { 21, 32, 0xFF0000, 0xFF00, 0xFF, 0xFF000000u }, { 22, 32, 0xFF0000, 0xFF00, 0xFF, 0 },   /* A8R8G8B8, X8R8G8B8 */
    { 23, 16, 0xF800, 0x07E0, 0x1F, 0 }, { 24, 16, 0x7C00, 0x03E0, 0x1F, 0 },                 /* R5G6B5, X1R5G5B5 */
    { 25, 16, 0x7C00, 0x03E0, 0x1F, 0x8000 }, { 26, 16, 0xF00, 0xF0, 0xF, 0xF000 },           /* A1R5G5B5, A4R4G4B4 */
    { 30, 16, 0xF00, 0xF0, 0xF, 0 }, { 28, 8, 0, 0, 0, 0xFF },                                /* X4R4G4B4, A8 */
};
static const fmt_t *fmt_of(uint32_t id) {
    for (size_t i = 0; i < sizeof g_fmt / sizeof *g_fmt; i++) if (g_fmt[i].id == id) return &g_fmt[i];
    return NULL;
}
/* D16 (also lockable), D15S1, D24S8, D24X8, D24X4S4, D32: 16 bits stay 16. */
static int depth_bits(uint32_t id) { return id == 80 || id == 70 || id == 73 ? 16 : id == 75 || id == 77 || id == 79 || id == 71 ? 32 : 0; }

/* ---- objects ----
 * `refs` is the count the game sees, `held` who holds it here: the device's
 * state, a state block, a texture its levels. It goes when both are 0. */
enum { K_D3D, K_DEVICE, K_TEXTURE, K_SURFACE, K_VB, K_IB };
typedef struct { uint32_t vt, refs, held, kind; } obj_t;
typedef struct {
    obj_t o;
    surf_t *s;
    uint32_t format, usage, pool, owner;                 /* owner: the texture it is a level of */
    int l, t, r, b;                                      /* the lock's rectangle */
    uint32_t lock_flags;
    uint16_t *p16, *was16;                               /* the lock in 16 bits: the copy, and as it was handed out */
} srf8_t;
typedef struct { obj_t o; uint32_t w, h, levels, usage, format, pool, level[16]; } tex8_t;
typedef struct { obj_t o; uint32_t data, size, usage, format, pool; } buf8_t;
#define OBJ(va) ((obj_t *)hle_ptr(va))
#define SRF(va) ((srf8_t *)hle_ptr(va))
#define TEX(va) ((tex8_t *)hle_ptr(va))
#define BUF(va) ((buf8_t *)hle_ptr(va))

static uint32_t g_vt[6];                                 /* by kind */
static uint32_t g_d3d;

static uint32_t new_obj(int kind, uint32_t size) {
    obj_t *o = (obj_t *)hle_alloc(size);
    o->vt = g_vt[kind], o->refs = 1, o->kind = (uint32_t)kind;
    return hle_va(o);
}
static void touch(surf_t *s) { if (hle_d3d_gpu) { if (hle_dd_sync_hook) hle_dd_sync_hook(s); } else d3d_raster_flush(); }
static void changed(surf_t *s, int l, int t, int r, int b) {
    if (hle_d3d_gpu && hle_d3d_gpu->changed) hle_d3d_gpu->changed(s, l, t, r, b); else hle_dd_mark(s);
}
/* A big one keeps a tail behind its last row, as ddraw.c's have. */
static surf_t *new_surf(int w, int h, const fmt_t *f, int depth) {
    surf_t *s = (surf_t *)hle_alloc(sizeof *s);
    s->w = w, s->h = h, s->bpp = depth ? depth : f->bpp;
    s->pitch = (w * (s->bpp / 8) + 3) & ~3;
    s->px = s->own_px = (uint8_t *)hle_alloc((uint32_t)s->pitch * (uint32_t)h + (w * h >= 640 * 480 ? 65536u : 64u));
    if (!s->px) hle_fatal("no guest memory for a %dx%d surface", w, h);
    if (f) s->rmask = f->r, s->gmask = f->g, s->bmask = f->b, s->amask = f->a;
    s->pf_flags = depth ? 0x400u : f->id == 28 ? 2u : 0x40u | (f->a ? 1u : 0);   /* DDPF_ZBUFFER, _ALPHA, _RGB, _ALPHAPIXELS */
    s->gen = 1;
    return s;
}
static void free_surf(surf_t *s) {
    if (!hle_d3d_gpu) d3d_raster_flush();                /* queued triangles may draw with it */
    if (hle_dd_free_hook) hle_dd_free_hook(s);
    free(s->argb), free(s->keyed);
    hle_free(s->own_px);
    hle_free(s);
}
static uint32_t new_surface(int w, int h, const fmt_t *f, int depth, uint32_t format, uint32_t usage, uint32_t pool, uint32_t owner) {
    uint32_t o = new_obj(K_SURFACE, sizeof(srf8_t));
    srf8_t *x = SRF(o);
    x->s = new_surf(w, h, f, depth), x->s->self = o;
    x->format = format, x->usage = usage, x->pool = pool, x->owner = owner;
    return o;
}
static void destroy(obj_t *o) {
    if (o->kind == K_SURFACE) {
        srf8_t *x = (srf8_t *)o;
        hle_free(x->p16), free(x->was16);
        free_surf(x->s);
    } else if (o->kind == K_TEXTURE) {
        tex8_t *t = (tex8_t *)o;
        for (uint32_t i = 0; i < t->levels; i++) destroy(OBJ(t->level[i]));
    } else if (o->kind == K_VB || o->kind == K_IB) {
        hle_free(hle_ptr(((buf8_t *)o)->data));
    }
    hle_free(o);
}
/* A texture's levels count as the texture itself. */
static obj_t *root(uint32_t va) {
    obj_t *o = OBJ(va);
    return o->kind == K_SURFACE && ((srf8_t *)o)->owner ? OBJ(((srf8_t *)o)->owner) : o;
}
static void hold(uint32_t va) { if (va) root(va)->held++; }
static void drop(uint32_t va) {
    if (!va) return;
    obj_t *o = root(va);
    if (!--o->held && !o->refs) destroy(o);
}
static void ob_QueryInterface(void) {                    /* one interface each, so any is this one */
    uint32_t self = A32(0);
    if (A32(2)) MEM32(A32(2)) = self;
    root(self)->refs++;
    RET(D3D_OK, 3);
}
static void ob_AddRef(void) { RET(++root(A32(0))->refs, 1); }
static void ob_Release(void) {
    obj_t *o = root(A32(0));
    uint32_t n = o->refs ? --o->refs : 0;
    if (!n && !o->held) destroy(o);
    RET(n, 1);
}
uint32_t hle_d3d8_format(uint32_t surface) {             /* bink.c's */
    return surface && MEM32(surface) == g_vt[K_SURFACE] ? SRF(surface)->format : 0;
}

/* ---- the device's state ---- */
enum {
    S_RS = 0,                                            /* render states, by their number */
    S_TSS = 256,                                         /* 8 stages, 32 states each */
    S_TEX = 512, S_FVF = 520, S_PS, S_VB, S_STRIDE, S_IB, S_BASE,
    S_VP = 526,                                          /* x, y, width, height, near, far */
    S_XF = 532,                                          /* matrices: view, projection, world, 8 of textures */
    S_N = S_XF + 11 * 16
};
typedef struct { uint32_t at, v; } pair_t;
typedef struct { int n, cap; pair_t *p; } block_t;
static struct {
    uint32_t self, window;
    uint32_t v[S_N];
    block_t *rec;                                        /* the state block being recorded */
    block_t *block[1024];                                /* by handle - 1 */
    uint32_t back, depth;                                /* its own surfaces */
    uint32_t target, zbuf;                               /* those drawn into */
    surf_t *front;
    int w, h;
    uint32_t asked;                                      /* the format the game asked for */
} D;
/* A trace's counts since the last line. */
static struct { uint32_t pictures, draws, vertices, locks, copies, applied, made; double wait; } T;
static uint32_t g_presents;

static float fl(uint32_t v) { float f; memcpy(&f, &v, 4); return f; }
static uint32_t bits(float f) { uint32_t v; memcpy(&v, &f, 4); return v; }
static int holds(uint32_t at) { return (at >= S_TEX && at < S_TEX + 8) || at == S_VB || at == S_IB; }
static void put(uint32_t at, uint32_t v) {
    if (D.rec) {
        block_t *b = D.rec;
        int i = 0;
        while (i < b->n && b->p[i].at != at) i++;
        if (holds(at)) { hold(v); if (i < b->n) drop(b->p[i].v); }
        if (i == b->n) {
            if (b->n == b->cap) b->cap = b->cap ? b->cap * 2 : 64, b->p = (pair_t *)realloc(b->p, sizeof *b->p * (size_t)b->cap);
            b->p[b->n++].at = at;
        }
        b->p[i].v = v;
        return;
    }
    if (holds(at)) { hold(v); drop(D.v[at]); }
    D.v[at] = v;
}
static void defaults(void) {
    static const struct { uint16_t s; uint32_t v; } rs[] = {
        { 8, 3 }, { 9, 2 }, { 14, 1 }, { 16, 1 }, { 19, 2 }, { 20, 1 }, { 22, 3 }, { 23, 4 }, { 25, 8 }, { 37, 0x3F800000u }, { 38, 0x3F800000u },
        { 53, 1 }, { 54, 1 }, { 55, 1 }, { 56, 8 }, { 58, 0xFFFFFFFFu }, { 59, 0xFFFFFFFFu }, { 60, 0xFFFFFFFFu }, { 136, 1 }, { 137, 1 },
        { 141, 1 }, { 142, 1 }, { 145, 1 }, { 146, 2 }, { 154, 0x3F800000u }, { 155, 0x3F800000u }, { 158, 0x3F800000u }, { 161, 1 },
        { 162, 0xFFFFFFFFu }, { 164, 0x3F800000u }, { 166, 0x42800000u }, { 168, 0xF }, { 171, 1 } };
    for (uint32_t i = 0; i < S_N; i++) if (holds(i)) put(i, 0);
    memset(D.v, 0, sizeof D.v);
    for (size_t i = 0; i < sizeof rs / sizeof *rs; i++) D.v[rs[i].s] = rs[i].v;
    D.v[7] = D.depth != 0;                               /* ZENABLE: with a depth buffer */
    for (uint32_t s = 0; s < 8; s++) {
        uint32_t *t = &D.v[S_TSS + 32 * s];
        t[1] = s ? 1 : 4, t[2] = 2, t[3] = 1, t[4] = s ? 1 : 2, t[5] = 2, t[6] = 1;   /* the operations and their arguments */
        t[11] = s, t[13] = t[14] = t[25] = 1, t[16] = t[17] = 1, t[21] = 1, t[26] = t[27] = t[28] = 1;
    }
    for (int k = 0; k < 11; k++) for (int i = 0; i < 16; i += 5) D.v[S_XF + 16 * k + i] = 0x3F800000u;
}
static void whole_viewport(void) {
    surf_t *t = SRF(D.target)->s;
    block_t *rec = D.rec;
    D.rec = NULL;                                        /* the device's own doing, never recorded */
    put(S_VP, 0), put(S_VP + 1, 0), put(S_VP + 2, (uint32_t)t->w), put(S_VP + 3, (uint32_t)t->h), put(S_VP + 4, 0), put(S_VP + 5, 0x3F800000u);
    D.rec = rec;
}
/* What the next draw goes into: the target with the depth buffer of now. */
static surf_t *target(void) {
    surf_t *t = SRF(D.target)->s, *z = D.zbuf ? SRF(D.zbuf)->s : NULL;
    if (z && (z->w < t->w || z->h < t->h)) z = NULL;
    if (t->zbuf != z) { if (!hle_d3d_gpu) d3d_raster_flush(); t->zbuf = z; }
    return t;
}
/* The part of the target the viewport leaves. Direct3D 8 keeps to it for
 * vertices in pixels, too. */
static void clip_of(const surf_t *t, int c[4]) {
    const uint32_t *v = &D.v[S_VP];
    int64_t l = v[0], tp = v[1], r = l + v[2], b = tp + v[3];
    c[0] = (int)(l < t->w ? l : t->w), c[1] = (int)(tp < t->h ? tp : t->h);
    c[2] = (int)(r < t->w ? r : t->w), c[3] = (int)(b < t->h ? b : t->h);
}

/* ---- drawing ---- */
typedef struct { int rhw, dif, spec, ntex; uint32_t off_dif, off_spec, off_tex[8], dim[8], stride; } fvf_t;
static int fvf_parse(uint32_t v, fvf_t *f) {
    memset(f, 0, sizeof *f);
    uint32_t pos = v & 0xE, o;
    if (v >> 31) return 0;                               /* a vertex shader's handle */
    if (pos == 4) f->rhw = 1, o = 16;
    else if (pos == 2) o = 12;
    else return 0;                                       /* blend weights */
    if (v & 0x10) o += 12;                               /* a normal: nothing here is lit */
    if (v & 0x20) o += 4;                                /* a point's size */
    if (v & 0x40) f->dif = 1, f->off_dif = o, o += 4;
    if (v & 0x80) f->spec = 1, f->off_spec = o, o += 4;
    f->ntex = (int)(v >> 8 & 0xF);
    if (f->ntex > 8) return 0;
    for (int i = 0; i < f->ntex; i++) {
        static const uint8_t dim[4] = { 2, 3, 4, 1 };
        f->dim[i] = dim[v >> (16 + 2 * i) & 3], f->off_tex[i] = o, o += 4 * f->dim[i];
    }
    f->stride = o;
    return 1;
}
static void mul(const float *a, const float *b, float *o) {
    float r[16];
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++) r[4 * i + j] = a[4 * i] * b[j] + a[4 * i + 1] * b[4 + j] + a[4 * i + 2] * b[8 + j] + a[4 * i + 3] * b[12 + j];
    memcpy(o, r, sizeof r);
}
static void color4(uint32_t c, float *o) {
    o[0] = (float)(c >> 16 & 0xFF) / 255.f, o[1] = (float)(c >> 8 & 0xFF) / 255.f, o[2] = (float)(c & 0xFF) / 255.f, o[3] = (float)(c >> 24) / 255.f;
}
/* From the game's vertices to clip space over the whole target. Direct3D 8
 * has a pixel's middle at a whole number, the GPU half a pixel on: hence the
 * 1 / size in bx and by. */
typedef struct { float mvp[16], ax, bx, ay, by, az, bz; } pipe_t;
static void pipe_init(pipe_t *p, const surf_t *t, const fvf_t *f) {
    float tw = (float)t->w, th = (float)t->h;
    if (f->rhw) {
        p->ax = 2.f / tw, p->bx = 1.f / tw - 1.f, p->ay = -2.f / th, p->by = 1.f - 1.f / th, p->az = 1, p->bz = 0;
        return;
    }
    const uint32_t *v = &D.v[S_VP];
    float vx = (float)v[0], vy = (float)v[1], vw = (float)v[2], vh = (float)v[3], n = fl(v[4]), z = fl(v[5]);
    float vm[16], m[11][16];
    memcpy(m, &D.v[S_XF], sizeof m);
    mul(m[2], m[0], vm), mul(vm, m[1], p->mvp);
    p->ax = vw / tw, p->bx = (2.f * vx + 1.f + vw) / tw - 1.f;
    p->ay = vh / th, p->by = 1.f - (2.f * vy + 1.f + vh) / th;
    p->az = z - n, p->bz = n;
}
static void vertex(const pipe_t *p, const fvf_t *f, const uint8_t *v, gvert_t *o) {
    float c[4], w;
    uint32_t dif = 0xFFFFFFFFu, spec = 0xFF000000u;
    memcpy(c, v, f->rhw ? 16 : 12);
    if (f->rhw) {
        w = c[3] > 0 && isfinite(c[3]) ? 1.f / c[3] : 1.f;
        o->p[0] = (p->ax * c[0] + p->bx) * w, o->p[1] = (p->ay * c[1] + p->by) * w, o->p[2] = c[2] * w, o->p[3] = w;
    } else {
        float q[4];
        for (int j = 0; j < 4; j++) q[j] = c[0] * p->mvp[j] + c[1] * p->mvp[4 + j] + c[2] * p->mvp[8 + j] + p->mvp[12 + j];
        o->p[0] = p->ax * q[0] + p->bx * q[3], o->p[1] = p->ay * q[1] + p->by * q[3];
        o->p[2] = p->az * q[2] + p->bz * q[3], o->p[3] = q[3];
    }
    if (f->dif) memcpy(&dif, v + f->off_dif, 4);
    if (f->spec) memcpy(&spec, v + f->off_spec, 4);
    color4(dif, o->dif), color4(spec, o->spec);
    for (int s = 0; s < 2; s++) {
        uint32_t set = D.v[S_TSS + 32 * s + 11] & 0xFFFF;
        o->uv[s][0] = o->uv[s][1] = 0;
        if ((int)set < f->ntex) memcpy(o->uv[s], v + f->off_tex[set], f->dim[set] > 1 ? 8 : 4);
    }
}
static surf_t *texture_of(int stage) { uint32_t t = D.v[S_TEX + stage]; return t ? SRF(TEX(t)->level[0])->s : NULL; }
static void state(rstate_t *st, surf_t *t, const int c[4]) {
    const uint32_t *rs = D.v;
    memset(st, 0, sizeof *st);
    st->v7 = 1, st->target = t, st->zbuf = t->zbuf;
    st->clip_l = c[0], st->clip_t = c[1], st->clip_r = c[2], st->clip_b = c[3];
    st->zenable = rs[7] != 0, st->zwrite = rs[14] != 0, st->zfunc = (int)rs[23], st->zbias = (float)(rs[47] & 31);
    st->alphatest = rs[15] != 0, st->alphafunc = (int)rs[25], st->alpharef = (float)(rs[24] & 0xFF);
    st->blend = rs[27] != 0, st->srcblend = (int)rs[19], st->dstblend = (int)rs[20], st->blendop = (int)rs[171];
    st->specular = rs[29] != 0, st->cull = 1;            /* culling is done here */
    color4(rs[60], st->tfactor);
    for (int s = 0; s < 2; s++) {
        const uint32_t *ts = &D.v[S_TSS + 32 * s];
        st->filter[s][0] = ts[16] == 3 ? 5 : (int)ts[16], st->filter[s][1] = (int)ts[17], st->filter[s][2] = (int)ts[18] + 1;   /* in Direct3D 7's numbers */
        st->address[s][0] = (int)ts[13], st->address[s][1] = (int)ts[14];
        st->anisotropy[s] = (int)ts[21], st->maxmip[s] = (int)ts[20], st->lodbias[s] = fl(ts[19]);
    }
    const uint32_t *a = &D.v[S_TSS], *b = &D.v[S_TSS + 32];
    st->tex = texture_of(0), st->tex1 = texture_of(1);
    st->colorop = (int)a[1], st->colorarg1 = (int)a[2], st->colorarg2 = (int)a[3], st->alphaop = (int)a[4], st->alphaarg1 = (int)a[5], st->alphaarg2 = (int)a[6];
    st->bilinear = a[16] >= 2 || a[17] >= 2, st->wrap_u = a[13] == 1, st->wrap_v = a[14] == 1;
    st->colorop1 = st->colorop == 1 ? 1 : (int)b[1], st->colorarg1_1 = (int)b[2], st->colorarg2_1 = (int)b[3];   /* a stage that is off ends them */
    st->alphaop1 = st->colorop1 == 1 ? 1 : (int)b[4], st->alphaarg1_1 = (int)b[5], st->alphaarg2_1 = (int)b[6];
    if (st->colorop1 != 1 && D.v[S_TSS + 64 + 1] != 1) once("a third texture stage, operation", D.v[S_TSS + 64 + 1], 0);
    if (rs[28]) once("fog", 0, rs[28]);
    if (rs[52]) once("stencil", 0, rs[52]);
    if (rs[8] != 3) once("fill mode", rs[8], rs[8]);
    if (rs[168] != 0xF) once("a mask for the colours written", rs[168], rs[168]);
    if (a[24] | b[24]) once("a matrix for texture coordinates", a[24] | b[24], 0);
}
/* Which way round a triangle lies: above 0 against the clock. In clip space
 * and with w, so it holds for one that is partly behind the eye. */
static double winding(const gvert_t *a, const gvert_t *b, const gvert_t *c) {
    return (double)a->p[0] * ((double)b->p[1] * c->p[3] - (double)c->p[1] * b->p[3]) - (double)a->p[1] * ((double)b->p[0] * c->p[3] - (double)c->p[0] * b->p[3])
         + (double)a->p[3] * ((double)b->p[0] * c->p[1] - (double)c->p[0] * b->p[1]);
}
static gvert_t *g_v;
static uint32_t *g_i, g_vcap, g_icap;

static void say_draw(uint32_t type, uint32_t count, const fvf_t *f, uint32_t fvf, const uint8_t *src, uint32_t stride, const rstate_t *st) {
    surf_t *t = st->tex, *u = st->tex1;
    fprintf(stderr, "[draw] type %u x%u, %dx%d, texture %dx%d", type, count, st->target->w, st->target->h, t ? t->w : 0, t ? t->h : 0);
    if (st->colorop1 != 1) fprintf(stderr, " and %dx%d", u ? u->w : 0, u ? u->h : 0);
    fprintf(stderr, ", FVF %X, colour %d(%d,%d) %d(%d,%d) alpha %d(%d,%d) %d(%d,%d)", fvf, st->colorop, st->colorarg1, st->colorarg2, st->colorop1, st->colorarg1_1,
            st->colorarg2_1, st->alphaop, st->alphaarg1, st->alphaarg2, st->alphaop1, st->alphaarg1_1, st->alphaarg2_1);
    if (st->blend) fprintf(stderr, " blend %d %d op %d", st->srcblend, st->dstblend, st->blendop);
    if (st->alphatest) fprintf(stderr, " test %d %.0f", st->alphafunc, st->alpharef);
    if (st->zenable) fprintf(stderr, " z %d%s", st->zfunc, st->zwrite ? "w" : "");
    fprintf(stderr, " cull %u filter %d%d clip %d,%d-%d,%d", D.v[22], st->filter[0][0], st->filter[0][1], st->clip_l, st->clip_t, st->clip_r, st->clip_b);
    for (uint32_t i = 0; i < 4 && i < count + 2; i++) {
        const float *p = (const float *)(const void *)(src + i * stride);
        fprintf(stderr, " (%.1f,%.1f,%.3f", p[0], p[1], p[2]);
        if (f->dif) fprintf(stderr, " %08X", MEM32(hle_va((void *)(uintptr_t)(src + i * stride + f->off_dif))));
        if (f->ntex) { const float *uv = (const float *)(const void *)(src + i * stride + f->off_tex[0]); fprintf(stderr, " %.3f,%.3f", uv[0], uv[1]); }
        fprintf(stderr, ")");
    }
    fprintf(stderr, "\n");
}

/* `count` primitives from the vertices at src, nv of them; through idx (each
 * less `low`), or in order. */
static void draw(uint32_t type, uint32_t count, const uint8_t *src, uint32_t stride, uint32_t nv, const uint16_t *idx, uint32_t low) {
    fvf_t f;
    uint32_t fvf = D.v[S_FVF];
    if (!D.target || !count || !src) return;
    if (!fvf_parse(fvf, &f)) { once("vertices of format", fvf, fvf); return; }
    if (!stride) stride = f.stride;
    if (!f.rhw && D.v[137]) once("lighting", 0, 0);
    uint32_t n = type == 4 ? 3 * count : type == 5 || type == 6 ? count + 2 : type == 2 ? 2 * count : type == 3 ? count + 1 : count;
    if (!idx) nv = n;
    if (!nv || nv > 1u << 20 || n > 1u << 22) return;
    surf_t *t = target();
    int c[4];
    clip_of(t, c);
    rstate_t st;
    state(&st, t, c);
    if (trace() > 1 && g_presents + 1 == (uint32_t)trace()) say_draw(type, count, &f, fvf, src, stride, &st);
    T.draws++, T.vertices += nv;
    if (c[0] >= c[2] || c[1] >= c[3]) return;
    uint32_t most = type == 4 ? n : type == 5 || type == 6 ? 3 * count : 2 * n;
    if (nv > g_vcap) g_vcap = nv + 1024, g_v = (gvert_t *)realloc(g_v, sizeof *g_v * g_vcap);
    if (most > g_icap) g_icap = most + 4096, g_i = (uint32_t *)realloc(g_i, sizeof *g_i * g_icap);
    pipe_t p;
    pipe_init(&p, t, &f);
    for (uint32_t i = 0; i < nv; i++) vertex(&p, &f, src + (size_t)stride * i, &g_v[i]);
    uint32_t k = 0, cull = D.v[22];
    int kind = type <= 1 ? 2 : type <= 3 ? 1 : 0;
#define IX(i) (idx ? (uint32_t)idx[i] - low : (i))
    if (kind == 0) for (uint32_t i = 0; i < count; i++) {
        uint32_t a, b, d;
        if (type == 4) a = IX(3 * i), b = IX(3 * i + 1), d = IX(3 * i + 2);
        else if (type == 6) a = IX(0), b = IX(i + 1), d = IX(i + 2);
        else if (i & 1) a = IX(i + 1), b = IX(i), d = IX(i + 2);   /* a strip: every other one turned round */
        else a = IX(i), b = IX(i + 1), d = IX(i + 2);
        if (a >= nv || b >= nv || d >= nv || a == b || b == d || a == d) continue;
        if (cull == 2 || cull == 3) {                    /* 2: those with the clock go, 3: those against it */
            double w = winding(&g_v[a], &g_v[b], &g_v[d]);
            if (cull == 2 ? w < 0 : w > 0) continue;
        }
        g_i[k++] = a, g_i[k++] = b, g_i[k++] = d;
    } else if (kind == 1) for (uint32_t i = 0; i < count; i++) {
        uint32_t a = IX(type == 2 ? 2 * i : i), b = IX(type == 2 ? 2 * i + 1 : i + 1);
        if (a < nv && b < nv) g_i[k++] = a, g_i[k++] = b;
    } else for (uint32_t i = 0; i < n; i++) if (IX(i) < nv) g_i[k++] = IX(i);
#undef IX
    if (!k) return;
    if (hle_d3d_gpu && hle_d3d_gpu->draw) { hle_d3d_gpu->draw(&st, kind, g_v, nv, g_i, k); return; }
    d3d_raster_prepare(&st);
    for (uint32_t i = 0; kind < 2 && i + 2 - (uint32_t)kind < k; i += 3 - (uint32_t)kind) {
        rvert_t r[3];
        int j = 0;
        for (; j < 3 - kind; j++) {
            const gvert_t *g = &g_v[g_i[i + (uint32_t)j]];
            float w = g->p[3];
            if (w <= 1e-6f) break;                       /* behind the eye: only the GPU cuts it off */
            r[j] = (rvert_t){ (g->p[0] / w + 1) * 0.5f * (float)t->w, (1 - g->p[1] / w) * 0.5f * (float)t->h, g->p[2] / w, 1 / w,
                              g->dif[0], g->dif[1], g->dif[2], g->dif[3], g->spec[0], g->spec[1], g->spec[2], g->spec[3], g->uv[0][0], g->uv[0][1] };
        }
        if (j < 3 - kind) continue;
        if (kind) d3d_raster_submit_line(&st, &r[0], &r[1]); else d3d_raster_submit_triangle(&st, &r[0], &r[1], &r[2]);
    }
    hle_dd_mark(t);
}
static void dv_DrawPrimitive(void) {                     /* (this, type, first, count) */
    uint32_t vb = D.v[S_VB], stride = D.v[S_STRIDE];
    if (vb) draw(A32(1), A32(3), (const uint8_t *)hle_ptr(BUF(vb)->data) + (size_t)stride * A32(2), stride, 0, NULL, 0);
    RET(D3D_OK, 4);
}
static void dv_DrawIndexedPrimitive(void) {              /* (this, type, low, vertices, first, count) */
    uint32_t vb = D.v[S_VB], ib = D.v[S_IB], stride = D.v[S_STRIDE], low = A32(2);
    if (vb && ib) draw(A32(1), A32(5), (const uint8_t *)hle_ptr(BUF(vb)->data) + (size_t)stride * (D.v[S_BASE] + low), stride, A32(3),
                       (const uint16_t *)hle_ptr(BUF(ib)->data) + A32(4), low);
    RET(D3D_OK, 6);
}
static void dv_DrawPrimitiveUP(void) {                   /* (this, type, count, vertices, stride) */
    draw(A32(1), A32(2), (const uint8_t *)APTR(3), A32(4), 0, NULL, 0);
    put(S_VB, 0), put(S_STRIDE, 0);                      /* it leaves stream 0 empty */
    RET(D3D_OK, 5);
}
static void dv_DrawIndexedPrimitiveUP(void) {            /* (this, type, low, vertices, count, indices, their format, data, stride) */
    uint32_t low = A32(2), stride = A32(8);
    if (A32(6) != 101) once("indices of format", A32(6), 0);
    else draw(A32(1), A32(4), (const uint8_t *)APTR(7) + (size_t)stride * low, stride, A32(3), (const uint16_t *)APTR(5), low);
    put(S_VB, 0), put(S_STRIDE, 0), put(S_IB, 0);
    RET(D3D_OK, 9);
}
static void clear(int l, int tp, int r, int b, uint32_t flags, uint32_t argb, float z) {
    surf_t *t = target();
    int c[4];
    clip_of(t, c);
    if (l < c[0]) l = c[0];
    if (tp < c[1]) tp = c[1];
    if (r > c[2]) r = c[2];
    if (b > c[3]) b = c[3];
    if (l >= r || tp >= b) return;
    if (hle_d3d_gpu) { hle_d3d_gpu->clear(t, l, tp, r, b, flags & 3, argb, z); return; }
    d3d_raster_flush();
    if (flags & 1) {
        float f[4];
        color4(argb, f);
        uint32_t v = d3d_pack(t, f[0], f[1], f[2], f[3]);
        for (int y = tp; y < b; y++)
            for (int x = l; x < r; x++) {
                uint8_t *p = t->px + (size_t)y * (size_t)t->pitch;
                if (t->bpp == 16) ((uint16_t *)(void *)p)[x] = (uint16_t)v; else ((uint32_t *)(void *)p)[x] = v;
            }
        hle_dd_mark(t);
    }
    if (flags & 2 && t->zbuf) for (int y = tp; y < b; y++) {   /* d3d_raster.c's are 16 bits in every format */
        uint16_t *p = (uint16_t *)(void *)(t->zbuf->px + (size_t)y * (size_t)t->zbuf->pitch);
        for (int x = l; x < r; x++) p[x] = (uint16_t)((z < 0 ? 0 : z > 1 ? 1 : z) * 65535.f);
    }
}
static void dv_Clear(void) {                             /* (this, n, rectangles, flags, colour, z, stencil) */
    uint32_t n = A32(1), at = A32(2), fl_ = A32(3), argb = A32(4);
    float z = fl(A32(5));
    if (!D.target) RET(INVALIDCALL, 7);
    if (!n || !at) clear(0, 0, 1 << 20, 1 << 20, fl_, argb, z);
    else for (uint32_t i = 0; i < n; i++, at += 16) clear((int)MEM32(at), (int)MEM32(at + 4), (int)MEM32(at + 8), (int)MEM32(at + 12), fl_, argb, z);
    RET(D3D_OK, 7);
}

/* ---- the device: size, picture ---- */
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (double)t.tv_sec + (double)t.tv_nsec * 1e-9; }
static void let_go(void) {                               /* of all that the device made itself, and of its state */
    if (D.rec) { block_t *r = D.rec; D.rec = NULL; free(r->p), free(r); }
    for (uint32_t i = 0; i < S_N; i++) if (holds(i)) put(i, 0);
    uint32_t old[4] = { D.target, D.zbuf, D.back, D.depth };
    D.target = D.zbuf = D.back = D.depth = 0;
    for (int i = 0; i < 4; i++) drop(old[i]);
    if (D.front) { surf_t *f = D.front; D.front = NULL; hle_dd_show(NULL); free_surf(f); }
}
/* The back buffer in 32 bits, its depth buffer, and the surface to show. */
static void made_for(uint32_t pp, uint32_t window, const char *what) {
    int w = (int)MEM32(pp), h = (int)MEM32(pp + 4);
    if (w <= 0 || h <= 0) w = 800, h = 600;              /* "as the window": no game here asks for it */
    let_go();
    D.w = w, D.h = h, D.asked = MEM32(pp + 8), D.window = MEM32(pp + 24) ? MEM32(pp + 24) : window;
    D.back = new_surface(w, h, fmt_of(22), 0, 22, 1, 0, 0), OBJ(D.back)->refs = 0, hold(D.back);
    if (MEM32(pp + 32)) {
        uint32_t df = MEM32(pp + 36);
        D.depth = new_surface(w, h, NULL, depth_bits(df) ? depth_bits(df) : 16, df, 2, 0, 0), OBJ(D.depth)->refs = 0, hold(D.depth);
    }
    D.target = D.back, D.zbuf = D.depth;
    hold(D.target), hold(D.zbuf);
    D.front = new_surf(w, h, fmt_of(22), 0);
    D.front->primary = 1;
    defaults();
    whole_viewport();
    hle_dd_set_mode(w, h, 32);
    hle_dd_show(D.front);
    /* The window covers the screen, as Direct3D makes it do on Windows: else
     * the mouse stops at the window's first size. */
    hle_set_full_window(D.window);
    fprintf(stderr, "[d3d8] %s %dx%d, asked for format %u, %s, depth %u; drawn %s\n", what, w, h, D.asked, MEM32(pp + 28) ? "windowed" : "full screen",
            MEM32(pp + 32) ? MEM32(pp + 36) : 0, hle_d3d_gpu ? hle_d3d_gpu->name : "in software");
}
static void dv_Reset(void) {                             /* (this, parameters): the state blocks stay the game's to delete */
    made_for(A32(1), D.window, "Reset");
    RET(D3D_OK, 2);
}
static void dv_Present(void) {                           /* (this, from, to, window, dirty) */
    static double since;
    double t0 = now();
    surf_t *b = D.back ? SRF(D.back)->s : NULL, *f = D.front;
    g_presents++, T.pictures++;
    if (!b || !f) RET(INVALIDCALL, 5);
    if (A32(1) || A32(2)) once("Present of a part", 0, 0);
    if (!hle_d3d_gpu) d3d_raster_flush();
    if (!hle_d3d_gpu || !hle_d3d_gpu->present || !hle_d3d_gpu->present(b, f)) memcpy(f->px, b->px, (size_t)b->pitch * (size_t)b->h);
    T.wait += now() - t0;
    /* Not as a flip: the presenter would hold each one for whole refreshes of
     * the display, and the game keeps its own time. */
    hle_dd_mark(f);
    if (trace() && now() - since >= 5) {
        double d = now() - since, n = T.pictures;
        if (since) fprintf(stderr, "[d3d8] %.1f pictures/s; each %.0f draws of %.0f vertices, %.1f locks, %.1f copies, %.1f blocks, %.1f new textures; Present %.2f ms\n",
                           n / d, T.draws / n, T.vertices / n, T.locks / n, T.copies / n, T.applied / n, T.made / n, T.wait * 1000 / n);
        memset(&T, 0, sizeof T), since = now();
    }
    RET(D3D_OK, 5);
}
static void give(uint32_t out, uint32_t o) { MEM32(out) = o; if (o) root(o)->refs++; }
static void dv_GetBackBuffer(void) { give(A32(3), D.back); RET(D3D_OK, 4); }
static void dv_GetRenderTarget(void) { give(A32(1), D.target); RET(D3D_OK, 2); }
static void dv_GetDepthStencilSurface(void) { give(A32(1), D.zbuf); RET(D.zbuf ? D3D_OK : 0x88760866u, 2); }   /* NOTFOUND */
static void dv_SetRenderTarget(void) {                   /* (this, target or NULL: the same, depth or NULL: none) */
    uint32_t t = A32(1), z = A32(2), t0 = D.target, z0 = D.zbuf;
    if (t) hold(t), D.target = t, drop(t0), whole_viewport();
    hold(z), D.zbuf = z, drop(z0);
    RET(D3D_OK, 3);
}

/* ---- pixels ---- */
static void rect_of(srf8_t *x, uint32_t rect) {
    surf_t *s = x->s;
    x->l = x->t = 0, x->r = s->w, x->b = s->h;
    if (rect) x->l = (int)MEM32(rect), x->t = (int)MEM32(rect + 4), x->r = (int)MEM32(rect + 8), x->b = (int)MEM32(rect + 12);
}
static uint32_t lock(uint32_t o, uint32_t out, uint32_t rect, uint32_t flags) {
    srf8_t *x = SRF(o);
    surf_t *s = x->s;
    T.locks++;
    rect_of(x, rect);
    if (x->l < 0 || x->t < 0 || x->r > s->w || x->b > s->h || x->l >= x->r || x->t >= x->b) return INVALIDCALL;
    touch(s);
    x->lock_flags = flags;
    MEM32(out) = (uint32_t)s->pitch;
    MEM32(out + 4) = hle_va(s->px + (size_t)x->t * (size_t)s->pitch + (size_t)x->l * (size_t)(s->bpp / 8));
    if (hle_d3d8_lock16 && o == D.back && D.asked == 23 && !x->p16) {
        /* The game's code writes the 16 bits it asked for: it gets a copy in
         * 565, and Unlock takes over what it changed in it. */
        size_t w = (size_t)(x->r - x->l), n = w * (size_t)(x->b - x->t);
        x->p16 = (uint16_t *)hle_alloc((uint32_t)n * 2 + 65536), x->was16 = (uint16_t *)malloc(n * 2);
        for (size_t y = 0; y < n / w; y++) {
            const uint32_t *p = (const uint32_t *)(const void *)(s->px + ((size_t)x->t + y) * (size_t)s->pitch) + x->l;
            uint16_t *q = x->p16 + y * w;
            for (size_t i = 0; i < w; i++) q[i] = (uint16_t)((p[i] >> 8 & 0xF800) | (p[i] >> 5 & 0x7E0) | (p[i] >> 3 & 0x1F));
        }
        memcpy(x->was16, x->p16, n * 2);
        MEM32(out) = (uint32_t)w * 2, MEM32(out + 4) = hle_va(x->p16);
    }
    return D3D_OK;
}
static void unlock(uint32_t o) {
    srf8_t *x = SRF(o);
    surf_t *s = x->s;
    if (x->p16) {
        size_t w = (size_t)(x->r - x->l), h = (size_t)(x->b - x->t);
        for (size_t y = 0; y < h; y++) {
            uint32_t *p = (uint32_t *)(void *)(s->px + ((size_t)x->t + y) * (size_t)s->pitch) + x->l;
            const uint16_t *q = x->p16 + y * w, *was = x->was16 + y * w;
            if (!memcmp(q, was, w * 2)) continue;
            for (size_t i = 0; i < w; i++) {
                uint32_t v = q[i], r = v >> 11, g = v >> 5 & 63, b = v & 31;
                uint32_t c = 0xFF000000u | (r << 3 | r >> 2) << 16 | (g << 2 | g >> 4) << 8 | (b << 3 | b >> 2);
                p[i] = v != was[i] ? c : p[i];
            }
        }
        hle_free(x->p16), free(x->was16), x->p16 = x->was16 = NULL;
    }
    if (!(x->lock_flags & 0x10)) changed(s, x->l, x->t, x->r, x->b);   /* READONLY */
}
static void sf_LockRect(void) { uint32_t hr = lock(A32(0), A32(1), A32(2), A32(3)); RET(hr, 4); }
static void sf_UnlockRect(void) { unlock(A32(0)); RET(D3D_OK, 1); }
static void put_desc(uint32_t d, const srf8_t *x) {      /* D3DSURFACE_DESC of Direct3D 8 */
    MEM32(d) = x->format, MEM32(d + 4) = 1, MEM32(d + 8) = x->usage, MEM32(d + 12) = x->pool;
    MEM32(d + 16) = (uint32_t)x->s->pitch * (uint32_t)x->s->h, MEM32(d + 20) = 0, MEM32(d + 24) = (uint32_t)x->s->w, MEM32(d + 28) = (uint32_t)x->s->h;
}
static void sf_GetDesc(void) { put_desc(A32(1), SRF(A32(0))); RET(D3D_OK, 2); }
static void sf_GetContainer(void) { uint32_t o = SRF(A32(0))->owner ? SRF(A32(0))->owner : D.self; give(A32(2), o); RET(D3D_OK, 3); }

static uint32_t level_of(uint32_t t, uint32_t n) { return n < TEX(t)->levels ? TEX(t)->level[n] : 0; }
static void tx_LockRect(void) {                          /* (this, level, &locked, rect, flags) */
    uint32_t o = level_of(A32(0), A32(1)), hr = o ? lock(o, A32(2), A32(3), A32(4)) : INVALIDCALL;
    RET(hr, 5);
}
static void tx_UnlockRect(void) { uint32_t o = level_of(A32(0), A32(1)); if (o) unlock(o); RET(o ? D3D_OK : INVALIDCALL, 2); }
static void tx_GetSurfaceLevel(void) { uint32_t o = level_of(A32(0), A32(1)); give(A32(2), o); RET(o ? D3D_OK : INVALIDCALL, 3); }
static void tx_GetLevelDesc(void) { uint32_t o = level_of(A32(0), A32(1)); if (o) put_desc(A32(2), SRF(o)); RET(o ? D3D_OK : INVALIDCALL, 3); }
static void tx_GetLevelCount(void) { RET(TEX(A32(0))->levels, 1); }
static void tx_AddDirtyRect(void) { RET(D3D_OK, 2); }

/* Rows from one surface to another of the same format. */
static void copy_part(surf_t *d, int dx, int dy, surf_t *s, int l, int t, int r, int b) {
    if (l < 0 || t < 0 || r > s->w || b > s->h || dx < 0 || dy < 0 || dx + r - l > d->w || dy + b - t > d->h || r <= l || b <= t) return;
    size_t bytes = (size_t)(s->bpp / 8);
    for (int y = 0; y < b - t; y++)
        memmove(d->px + (size_t)(dy + y) * (size_t)d->pitch + (size_t)dx * bytes, s->px + (size_t)(t + y) * (size_t)s->pitch + (size_t)l * bytes, (size_t)(r - l) * bytes);
    changed(d, dx, dy, dx + r - l, dy + b - t);
}
static void dv_CopyRects(void) {                         /* (this, from, rectangles, n, to, points) */
    surf_t *s = SRF(A32(1))->s, *d = SRF(A32(4))->s;
    uint32_t rects = A32(2), n = A32(3), at = A32(5);
    if (s->bpp != d->bpp) { once("CopyRects between formats", SRF(A32(1))->format, SRF(A32(4))->format); RET(INVALIDCALL, 6); }
    touch(s), touch(d);
    T.copies++;
    if (!rects || !n) copy_part(d, at ? (int)MEM32(at) : 0, at ? (int)MEM32(at + 4) : 0, s, 0, 0, s->w, s->h);
    else for (uint32_t i = 0; i < n; i++) {
        uint32_t q = rects + 16 * i;
        int l = (int)MEM32(q), t = (int)MEM32(q + 4);
        copy_part(d, at ? (int)MEM32(at + 8 * i) : l, at ? (int)MEM32(at + 8 * i + 4) : t, s, l, t, (int)MEM32(q + 8), (int)MEM32(q + 12));
    }
    RET(D3D_OK, 6);
}
static void dv_UpdateTexture(void) {                     /* (this, from, to) */
    tex8_t *a = TEX(A32(1)), *b = TEX(A32(2));
    for (uint32_t i = 0; i < a->levels && i < b->levels; i++) {
        surf_t *s = SRF(a->level[i])->s, *d = SRF(b->level[i])->s;
        touch(s), touch(d);
        if (s->bpp == d->bpp) copy_part(d, 0, 0, s, 0, 0, s->w, s->h);
    }
    RET(D3D_OK, 3);
}
static void dv_GetFrontBuffer(void) {                    /* (this, to): A8R8G8B8, of the display's size */
    const uint8_t *px;
    const uint32_t *pal;
    int w, h, pitch, bpp;
    surf_t *d = SRF(A32(1))->s;
    if (!hle_dd_frame(&px, &w, &h, &pitch, &bpp, &pal, NULL) || bpp != 32 || d->bpp != 32) RET(INVALIDCALL, 2);
    for (int y = 0; y < h && y < d->h; y++) memcpy(d->px + (size_t)y * (size_t)d->pitch, px + (size_t)y * (size_t)pitch, (size_t)(w < d->w ? w : d->w) * 4);
    changed(d, 0, 0, d->w, d->h);
    RET(D3D_OK, 2);
}

/* ---- making things ---- */
static void dv_CreateTexture(void) {                     /* (this, w, h, levels, usage, format, pool, &out) */
    uint32_t w = A32(1), h = A32(2), n = A32(3), usage = A32(4), format = A32(5), pool = A32(6), out = A32(7);
    const fmt_t *f = fmt_of(format);
    MEM32(out) = 0;
    if (!f || !w || !h || w > 8192 || h > 8192) { once("a texture of format", format, w << 16 | h); RET(NOTAVAILABLE, 8); }
    uint32_t most = 1;
    for (uint32_t m = w > h ? w : h; m > 1; m >>= 1) most++;
    if (!n || n > most) n = most;
    uint32_t o = new_obj(K_TEXTURE, sizeof(tex8_t));
    tex8_t *t = TEX(o);
    t->w = w, t->h = h, t->levels = n, t->usage = usage, t->format = format, t->pool = pool;
    for (uint32_t i = 0; i < n; i++) {
        t->level[i] = new_surface((int)(w >> i ? w >> i : 1), (int)(h >> i ? h >> i : 1), f, 0, format, usage, pool, o);
        if (i) SRF(t->level[i - 1])->s->mip = SRF(t->level[i])->s;
    }
    T.made++;
    MEM32(out) = o;
    RET(D3D_OK, 8);
}
static void new_plain(uint32_t w, uint32_t h, uint32_t format, uint32_t usage, uint32_t pool, uint32_t out, int argc) {
    const fmt_t *f = fmt_of(format);
    int depth = usage == 2 ? depth_bits(format) : 0;
    MEM32(out) = 0;
    if ((usage == 2 ? !depth : !f) || !w || !h || w > 8192 || h > 8192) { once("a surface of format", format, w << 16 | h); RET(NOTAVAILABLE, argc); }
    MEM32(out) = new_surface((int)w, (int)h, f, depth, format, usage, pool, 0);
    RET(D3D_OK, argc);
}
static void dv_CreateRenderTarget(void) { new_plain(A32(1), A32(2), A32(3), 1, 0, A32(6), 7); }        /* (this, w, h, format, samples, lockable, &out) */
static void dv_CreateDepthStencilSurface(void) { new_plain(A32(1), A32(2), A32(3), 2, 0, A32(5), 6); } /* (this, w, h, format, samples, &out) */
static void dv_CreateImageSurface(void) { new_plain(A32(1), A32(2), A32(3), 0, 2, A32(4), 5); }        /* (this, w, h, format, &out) */
static void new_buffer(int kind, uint32_t format) {      /* (this, bytes, usage, format, pool, &out) */
    uint32_t o = new_obj(kind, sizeof(buf8_t));
    buf8_t *b = BUF(o);
    b->size = A32(1), b->usage = A32(2), b->format = format, b->pool = A32(4);
    b->data = hle_va(hle_alloc(b->size + 256));
    MEM32(A32(5)) = o;
    RET(D3D_OK, 6);
}
static void dv_CreateVertexBuffer(void) { new_buffer(K_VB, A32(3)); }
static void dv_CreateIndexBuffer(void) {
    if (A32(3) != 101) { once("indices of format", A32(3), 0); RET(NOTAVAILABLE, 6); }
    new_buffer(K_IB, 101);
}
static void bf_Lock(void) {                              /* (this, offset, bytes, &out, flags) */
    MEM32(A32(3)) = BUF(A32(0))->data + A32(1);
    RET(D3D_OK, 5);
}
static void bf_Unlock(void) { RET(D3D_OK, 1); }
static void bf_GetDesc(void) {
    buf8_t *b = BUF(A32(0));
    uint32_t d = A32(1);
    MEM32(d) = b->o.kind == K_VB ? 100 : b->format, MEM32(d + 4) = b->o.kind == K_VB ? 6 : 7, MEM32(d + 8) = b->usage, MEM32(d + 12) = b->pool;
    MEM32(d + 16) = b->size;
    if (b->o.kind == K_VB) MEM32(d + 20) = b->format;
    RET(D3D_OK, 2);
}

/* ---- setting and asking ---- */
static void dv_SetRenderState(void) { if (A32(1) < 256) put(A32(1), A32(2)); RET(D3D_OK, 3); }
static void dv_GetRenderState(void) { MEM32(A32(2)) = A32(1) < 256 ? D.v[A32(1)] : 0; RET(D3D_OK, 3); }
static void dv_SetTextureStageState(void) { if (A32(1) < 8 && A32(2) < 32) put(S_TSS + 32 * A32(1) + A32(2), A32(3)); RET(D3D_OK, 4); }
static void dv_GetTextureStageState(void) { MEM32(A32(3)) = A32(1) < 8 && A32(2) < 32 ? D.v[S_TSS + 32 * A32(1) + A32(2)] : 0; RET(D3D_OK, 4); }
static void dv_SetTexture(void) { if (A32(1) < 8) put(S_TEX + A32(1), A32(2)); RET(D3D_OK, 3); }
static void dv_GetTexture(void) { give(A32(2), A32(1) < 8 ? D.v[S_TEX + A32(1)] : 0); RET(D3D_OK, 3); }
static void dv_SetVertexShader(void) { put(S_FVF, A32(1)); RET(D3D_OK, 2); }
static void dv_GetVertexShader(void) { MEM32(A32(1)) = D.v[S_FVF]; RET(D3D_OK, 2); }
static void dv_SetPixelShader(void) { if (A32(1)) once("a pixel shader", A32(1), A32(1)); put(S_PS, A32(1)); RET(D3D_OK, 2); }
static void dv_GetPixelShader(void) { MEM32(A32(1)) = D.v[S_PS]; RET(D3D_OK, 2); }
static void dv_SetStreamSource(void) {
    if (A32(1)) { if (A32(2)) once("a second stream", A32(1), 0); RET(D3D_OK, 4); }
    put(S_VB, A32(2)), put(S_STRIDE, A32(3));
    RET(D3D_OK, 4);
}
static void dv_GetStreamSource(void) { give(A32(2), A32(1) ? 0 : D.v[S_VB]); MEM32(A32(3)) = A32(1) ? 0 : D.v[S_STRIDE]; RET(D3D_OK, 4); }
static void dv_SetIndices(void) { put(S_IB, A32(1)), put(S_BASE, A32(2)); RET(D3D_OK, 3); }
static void dv_GetIndices(void) { give(A32(1), D.v[S_IB]); MEM32(A32(2)) = D.v[S_BASE]; RET(D3D_OK, 3); }
static void dv_SetViewport(void) { for (uint32_t i = 0; i < 6; i++) put(S_VP + i, MEM32(A32(1) + 4 * i)); RET(D3D_OK, 2); }
static void dv_GetViewport(void) { memcpy(APTR(1), &D.v[S_VP], 24); RET(D3D_OK, 2); }
/* A matrix's place, or 0 for one that nothing here uses (the world's 1 to 255, for blending). */
static uint32_t xf_of(uint32_t s) { return s == 2 ? S_XF : s == 3 ? S_XF + 16 : s == 256 ? S_XF + 32 : s >= 16 && s < 24 ? S_XF + 48 + 16 * (s - 16) : 0; }
static void dv_SetTransform(void) {
    uint32_t at = xf_of(A32(1));
    for (uint32_t i = 0; at && i < 16; i++) put(at + i, MEM32(A32(2) + 4 * i));
    RET(D3D_OK, 3);
}
static void dv_GetTransform(void) { uint32_t at = xf_of(A32(1)); if (at) memcpy(APTR(2), &D.v[at], 64); RET(at ? D3D_OK : INVALIDCALL, 3); }
static void dv_MultiplyTransform(void) {                 /* what is there becomes given * there */
    uint32_t at = xf_of(A32(1));
    if (at) { float a[16], b[16]; memcpy(a, APTR(2), 64), memcpy(b, &D.v[at], 64); mul(a, b, b); for (uint32_t i = 0; i < 16; i++) put(at + i, bits(b[i])); }
    RET(D3D_OK, 3);
}

/* ---- state blocks ---- */
static uint32_t keep(block_t *b) {
    for (uint32_t i = 0; i < 1024; i++) if (!D.block[i]) { D.block[i] = b; return i + 1; }
    hle_fatal("[d3d8] more than 1024 state blocks");
    return 0;
}
static block_t *block(uint32_t h) { return h && h <= 1024 ? D.block[h - 1] : NULL; }
static void dv_BeginStateBlock(void) { if (D.rec) RET(INVALIDCALL, 1); D.rec = (block_t *)calloc(1, sizeof(block_t)); RET(D3D_OK, 1); }
static void dv_EndStateBlock(void) {
    if (!D.rec) RET(INVALIDCALL, 2);
    MEM32(A32(1)) = keep(D.rec);
    D.rec = NULL;
    RET(D3D_OK, 2);
}
static void dv_ApplyStateBlock(void) {
    block_t *b = block(A32(1));
    if (!b) RET(INVALIDCALL, 2);
    T.applied++;
    for (int i = 0; i < b->n; i++) put(b->p[i].at, b->p[i].v);
    RET(D3D_OK, 2);
}
static void dv_CaptureStateBlock(void) {
    block_t *b = block(A32(1));
    if (!b) RET(INVALIDCALL, 2);
    for (int i = 0; i < b->n; i++) {
        uint32_t at = b->p[i].at, v = D.v[at];
        if (holds(at)) { hold(v); drop(b->p[i].v); }
        b->p[i].v = v;
    }
    RET(D3D_OK, 2);
}
static void dv_DeleteStateBlock(void) {
    block_t *b = block(A32(1));
    if (!b) RET(INVALIDCALL, 2);
    D.block[A32(1) - 1] = NULL;
    for (int i = 0; i < b->n; i++) if (holds(b->p[i].at)) drop(b->p[i].v);
    free(b->p), free(b);
    RET(D3D_OK, 2);
}
static void dv_CreateStateBlock(void) {                  /* (this, which, &out): all of it, whichever part is asked for */
    if (D.rec) RET(INVALIDCALL, 3);
    D.rec = (block_t *)calloc(1, sizeof(block_t));
    for (uint32_t i = 0; i < S_N; i++) put(i, D.v[i]);
    MEM32(A32(2)) = keep(D.rec);
    D.rec = NULL;
    RET(D3D_OK, 3);
}

/* ---- what the machine can do ---- */
static void put_mode(uint32_t m, int w, int h) { MEM32(m) = (uint32_t)w, MEM32(m + 4) = (uint32_t)h, MEM32(m + 8) = 60, MEM32(m + 12) = 22; }
static void desktop(int *w, int *h) { if (!hle_screen_desktop(w, h)) *w = 1920, *h = 1080; }
static void put_caps(uint32_t c) {                       /* D3DCAPS8: everything it can say yes to */
    static const uint8_t yes[] = { 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 19, 21, 35, 36 };
    memset(hle_ptr(c), 0, 212);
    MEM32(c) = 1;
    for (size_t i = 0; i < sizeof yes; i++) MEM32(c + 4u * yes[i]) = 0xFFFFFFFFu;
    MEM32(c + 4 * 5) = 0x80000001u;                      /* intervals: one, at once */
    MEM32(c + 4 * 15) = 0x4 | 0x4000;                    /* textures: alpha, mipmaps; any size, square or not */
    MEM32(c + 4 * 22) = MEM32(c + 4 * 23) = 8192, MEM32(c + 4 * 25) = 8192, MEM32(c + 4 * 26) = 8192, MEM32(c + 4 * 27) = 16;
    MEM32(c + 4 * 28) = bits(1e10f);
    MEM32(c + 4 * 35) = 8, MEM32(c + 4 * 37) = 2, MEM32(c + 4 * 38) = 2;
    MEM32(c + 4 * 44) = bits(1), MEM32(c + 4 * 45) = 0xFFFFF, MEM32(c + 4 * 46) = 0xFFFF, MEM32(c + 4 * 47) = 1, MEM32(c + 4 * 48) = 255;
}
static const int g_modes[][2] = { { 640, 480 }, { 800, 600 }, { 1024, 768 }, { 1152, 864 }, { 1280, 720 }, { 1280, 1024 }, { 1600, 1200 },
                                  { 1920, 1080 }, { 2560, 1440 }, { 3440, 1440 }, { 3840, 2160 } };
#define NMODES (sizeof g_modes / sizeof *g_modes)
static void d8_GetAdapterCount(void) { RET(1, 1); }
static void d8_GetAdapterIdentifier(void) {              /* (this, adapter, flags, &out) */
    memset(APTR(3), 0, 1068);
    strcpy((char *)APTR(3), "d3d8.dll"), strcpy((char *)APTR(3) + 512, "Direct3D 8 on Metal");
    RET(D3D_OK, 4);
}
static void d8_GetAdapterModeCount(void) { RET(2 * NMODES, 2); }
static void d8_EnumAdapterModes(void) {                  /* (this, adapter, n, &out): each in 32 and in 16 bits */
    uint32_t n = A32(2);
    if (n >= 2 * NMODES) RET(INVALIDCALL, 4);
    put_mode(A32(3), g_modes[n / 2][0], g_modes[n / 2][1]);
    if (n & 1) MEM32(A32(3) + 12) = 23;
    RET(D3D_OK, 4);
}
static void d8_GetAdapterDisplayMode(void) { int w, h; desktop(&w, &h); put_mode(A32(2), w, h); RET(D3D_OK, 3); }
static void d8_CheckDeviceType(void) { RET(D3D_OK, 6); }
static void d8_CheckDeviceFormat(void) {                 /* (this, adapter, type, display, usage, kind, format) */
    uint32_t usage = A32(4), kind = A32(5), f = A32(6);
    int ok = usage & 2 ? depth_bits(f) != 0 : (kind == 1 || kind == 3) && fmt_of(f) && (!(usage & 1) || f == 21 || f == 22 || f == 23);
    if (trace()) fprintf(stderr, "[d3d8] CheckDeviceFormat usage %X kind %u format %u: %s\n", usage, kind, f, ok ? "yes" : "no");
    RET(ok ? D3D_OK : NOTAVAILABLE, 7);
}
static void d8_CheckDeviceMultiSampleType(void) { RET(A32(5) ? NOTAVAILABLE : D3D_OK, 6); }
static void d8_CheckDepthStencilMatch(void) { RET(depth_bits(A32(5)) ? D3D_OK : NOTAVAILABLE, 6); }
static void d8_GetDeviceCaps(void) { put_caps(A32(3)); RET(D3D_OK, 4); }
static void d8_GetAdapterMonitor(void) { RET(1, 2); }
static void dv_GetDeviceCaps(void) { put_caps(A32(1)); RET(D3D_OK, 2); }
static void dv_GetDisplayMode(void) { int w, h; desktop(&w, &h); put_mode(A32(1), w, h); RET(D3D_OK, 2); }
static void dv_GetDirect3D(void) { give(A32(1), g_d3d); RET(D3D_OK, 2); }
static void dv_GetCreationParameters(void) { uint32_t p = A32(1); MEM32(p) = 0, MEM32(p + 4) = 1, MEM32(p + 8) = D.window, MEM32(p + 12) = 0x24; RET(D3D_OK, 2); }
static void dv_GetAvailableTextureMem(void) { RET(512u << 20, 1); }
static void dv_ValidateDevice(void) { MEM32(A32(1)) = 1; RET(D3D_OK, 2); }
static void dv_GetRasterStatus(void) { MEM32(A32(1)) = 0, MEM32(A32(1) + 4) = 0; RET(D3D_OK, 2); }
static void dv_GetShaderConstant(void) { memset(APTR(2), 0, 16 * (A32(3) < 96 ? A32(3) : 96)); RET(D3D_OK, 4); }
static void dv_Release(void) {
    obj_t *o = OBJ(A32(0));
    uint32_t n = o->refs ? --o->refs : 0;
    if (!n && D.self) {
        let_go();
        for (int i = 0; i < 1024; i++) if (D.block[i]) {
            for (int k = 0; k < D.block[i]->n; k++) if (holds(D.block[i]->p[k].at)) drop(D.block[i]->p[k].v);
            free(D.block[i]->p), free(D.block[i]);
        }
        uint32_t self = D.self;
        memset(&D, 0, sizeof D);
        hle_free(OBJ(self));
        fprintf(stderr, "[d3d8] the device is gone after %u pictures\n", g_presents);
    }
    RET(n, 1);
}

/* Nothing to do, or nothing here: by the number of arguments. */
#define OK(n) static void ok##n(void) { RET(D3D_OK, n); }
OK(1) OK(2) OK(3) OK(4) OK(5)
#define NO(name, argc) static void no_##name(void) { once(#name, 0, 0); RET(INVALIDCALL, argc); }
NO(CreateAdditionalSwapChain, 3) NO(CreateVolumeTexture, 9) NO(CreateCubeTexture, 7) NO(ProcessVertices, 6) NO(CreateVertexShader, 5)
NO(GetVertexShaderDeclaration, 4) NO(GetVertexShaderFunction, 4) NO(CreatePixelShader, 3) NO(GetPixelShaderFunction, 4) NO(DrawRectPatch, 4)
NO(DrawTriPatch, 4) NO(GetPrivateData, 4) NO(GetInfo, 4) NO(GetMaterial, 2) NO(GetLight, 3) NO(GetLightEnable, 3) NO(GetClipPlane, 3)
NO(GetClipStatus, 2) NO(GetGammaRamp, 2) NO(GetPaletteEntries, 3) NO(GetCurrentTexturePalette, 2)
static void dv_SetGammaRamp(void) { once("a gamma ramp", 0, 0); RETV(3); }
static void rs_GetDevice(void) { give(A32(1), D.self); RET(D3D_OK, 2); }
static void rs_GetType(void) { static const uint8_t t[] = { 0, 0, 3, 1, 6, 7 }; RET(t[OBJ(A32(0))->kind], 1); }

#define D8(n) { "IDirect3D8::" #n, d8_##n }
static const win32hle_shim t_d3d[] = {
    { "IDirect3D8::QueryInterface", ob_QueryInterface }, { "IDirect3D8::AddRef", ob_AddRef }, { "IDirect3D8::Release", ob_Release },
    { "IDirect3D8::RegisterSoftwareDevice", ok2 }, D8(GetAdapterCount), D8(GetAdapterIdentifier), D8(GetAdapterModeCount), D8(EnumAdapterModes),
    D8(GetAdapterDisplayMode), D8(CheckDeviceType), D8(CheckDeviceFormat), D8(CheckDeviceMultiSampleType), D8(CheckDepthStencilMatch),
    D8(GetDeviceCaps), D8(GetAdapterMonitor), { "IDirect3D8::CreateDevice", NULL }, { 0, 0 } };
#define DV(n) { "IDirect3DDevice8::" #n, dv_##n }
#define DN(n) { "IDirect3DDevice8::" #n, no_##n }
#define DO(n, k) { "IDirect3DDevice8::" #n, ok##k }
static const win32hle_shim t_dev[] = {
    { "IDirect3DDevice8::QueryInterface", ob_QueryInterface }, { "IDirect3DDevice8::AddRef", ob_AddRef }, DV(Release), DO(TestCooperativeLevel, 1),
    DV(GetAvailableTextureMem), DO(ResourceManagerDiscardBytes, 2), DV(GetDirect3D), DV(GetDeviceCaps), DV(GetDisplayMode), DV(GetCreationParameters),
    DO(SetCursorProperties, 4), DO(SetCursorPosition, 4), DO(ShowCursor, 2), DN(CreateAdditionalSwapChain), DV(Reset), DV(Present), DV(GetBackBuffer),
    DV(GetRasterStatus), DV(SetGammaRamp), DN(GetGammaRamp), DV(CreateTexture), DN(CreateVolumeTexture), DN(CreateCubeTexture), DV(CreateVertexBuffer),
    DV(CreateIndexBuffer), DV(CreateRenderTarget), DV(CreateDepthStencilSurface), DV(CreateImageSurface), DV(CopyRects), DV(UpdateTexture),
    DV(GetFrontBuffer), DV(SetRenderTarget), DV(GetRenderTarget), DV(GetDepthStencilSurface), DO(BeginScene, 1), DO(EndScene, 1), DV(Clear),
    DV(SetTransform), DV(GetTransform), DV(MultiplyTransform), DV(SetViewport), DV(GetViewport), DO(SetMaterial, 2), DN(GetMaterial), DO(SetLight, 3),
    DN(GetLight), DO(LightEnable, 3), DN(GetLightEnable), DO(SetClipPlane, 3), DN(GetClipPlane), DV(SetRenderState), DV(GetRenderState),
    DV(BeginStateBlock), DV(EndStateBlock), DV(ApplyStateBlock), DV(CaptureStateBlock), DV(DeleteStateBlock), DV(CreateStateBlock), DO(SetClipStatus, 2),
    DN(GetClipStatus), DV(GetTexture), DV(SetTexture), DV(GetTextureStageState), DV(SetTextureStageState), DV(ValidateDevice), DN(GetInfo),
    DO(SetPaletteEntries, 3), DN(GetPaletteEntries), DO(SetCurrentTexturePalette, 2), DN(GetCurrentTexturePalette), DV(DrawPrimitive),
    DV(DrawIndexedPrimitive), DV(DrawPrimitiveUP), DV(DrawIndexedPrimitiveUP), DN(ProcessVertices), DN(CreateVertexShader), DV(SetVertexShader),
    DV(GetVertexShader), DO(DeleteVertexShader, 2), DO(SetVertexShaderConstant, 4), { "IDirect3DDevice8::GetVertexShaderConstant", dv_GetShaderConstant },
    DN(GetVertexShaderDeclaration), DN(GetVertexShaderFunction), DV(SetStreamSource), DV(GetStreamSource), DV(SetIndices), DV(GetIndices),
    DN(CreatePixelShader), DV(SetPixelShader), DV(GetPixelShader), DO(DeletePixelShader, 2), DO(SetPixelShaderConstant, 4),
    { "IDirect3DDevice8::GetPixelShaderConstant", dv_GetShaderConstant }, DN(GetPixelShaderFunction), DN(DrawRectPatch), DN(DrawTriPatch), DO(DeletePatch, 2),
    { 0, 0 } };
/* What textures and buffers have in common (IDirect3DResource8). */
#define RESOURCE(i) { i "::QueryInterface", ob_QueryInterface }, { i "::AddRef", ob_AddRef }, { i "::Release", ob_Release }, { i "::GetDevice", rs_GetDevice }, \
    { i "::SetPrivateData", ok5 }, { i "::GetPrivateData", no_GetPrivateData }, { i "::FreePrivateData", ok2 }
#define MANAGED(i) { i "::SetPriority", ok2 }, { i "::GetPriority", ok1 }, { i "::PreLoad", ok1 }, { i "::GetType", rs_GetType }
static const win32hle_shim t_tex[] = {
    RESOURCE("IDirect3DTexture8"), MANAGED("IDirect3DTexture8"), { "IDirect3DTexture8::SetLOD", ok2 }, { "IDirect3DTexture8::GetLOD", ok1 },
    { "IDirect3DTexture8::GetLevelCount", tx_GetLevelCount }, { "IDirect3DTexture8::GetLevelDesc", tx_GetLevelDesc },
    { "IDirect3DTexture8::GetSurfaceLevel", tx_GetSurfaceLevel }, { "IDirect3DTexture8::LockRect", tx_LockRect },
    { "IDirect3DTexture8::UnlockRect", tx_UnlockRect }, { "IDirect3DTexture8::AddDirtyRect", tx_AddDirtyRect }, { 0, 0 } };
static const win32hle_shim t_srf[] = {
    RESOURCE("IDirect3DSurface8"), { "IDirect3DSurface8::GetContainer", sf_GetContainer }, { "IDirect3DSurface8::GetDesc", sf_GetDesc },
    { "IDirect3DSurface8::LockRect", sf_LockRect }, { "IDirect3DSurface8::UnlockRect", sf_UnlockRect }, { 0, 0 } };
static const win32hle_shim t_vb[] = {
    RESOURCE("IDirect3DVertexBuffer8"), MANAGED("IDirect3DVertexBuffer8"), { "IDirect3DVertexBuffer8::Lock", bf_Lock },
    { "IDirect3DVertexBuffer8::Unlock", bf_Unlock }, { "IDirect3DVertexBuffer8::GetDesc", bf_GetDesc }, { 0, 0 } };
static const win32hle_shim t_ib[] = {
    RESOURCE("IDirect3DIndexBuffer8"), MANAGED("IDirect3DIndexBuffer8"), { "IDirect3DIndexBuffer8::Lock", bf_Lock },
    { "IDirect3DIndexBuffer8::Unlock", bf_Unlock }, { "IDirect3DIndexBuffer8::GetDesc", bf_GetDesc }, { 0, 0 } };

static void d8_CreateDevice(void) {                      /* (this, adapter, type, window, behaviour, parameters, &out) */
    if (D.self) { once("a second device", 0, 0); RET(INVALIDCALL, 7); }
    D.self = new_obj(K_DEVICE, sizeof(obj_t));
    made_for(A32(5), A32(3), "CreateDevice");
    MEM32(A32(6)) = D.self;
    RET(D3D_OK, 7);
}
static void Direct3DCreate8(void) {
    if (!g_d3d) {
#ifdef __APPLE__
        if (!getenv("HLE_D3DSOFT") && !hle_d3d_gpu) hle_d3d_metal_enable();
#endif
        static win32hle_shim d3d[sizeof t_d3d / sizeof *t_d3d];
        memcpy(d3d, t_d3d, sizeof d3d);
        for (int i = 0; d3d[i].name; i++) if (!d3d[i].fn) d3d[i].fn = d8_CreateDevice;
        g_vt[K_D3D] = hle_com_vtable(d3d), g_vt[K_DEVICE] = hle_com_vtable(t_dev), g_vt[K_TEXTURE] = hle_com_vtable(t_tex);
        g_vt[K_SURFACE] = hle_com_vtable(t_srf), g_vt[K_VB] = hle_com_vtable(t_vb), g_vt[K_IB] = hle_com_vtable(t_ib);
        g_d3d = new_obj(K_D3D, sizeof(obj_t));
        OBJ(g_d3d)->held = 1;                            /* one for the whole run */
    } else OBJ(g_d3d)->refs++;
    RET(g_d3d, 1);
}
const win32hle_shim win32hle_d3d8[] = { { "Direct3DCreate8", Direct3DCreate8 }, { 0, 0 } };
