/*
 * msvcrt.c - the few functions of MSVCRT.DLL that a game's own lifted DLL
 * asks for (Commandos 3's vorbis.dll). All cdecl. A game that is itself built
 * on MSVCRT needs far more: The Longest Journey's port has such a one.
 */
#include <ctype.h>
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "win32hle.h"

/* The guest's x87 stack, in either of recomp_types.h's two forms. */
#ifdef RECOMP_X87_RING
#define ST0      g_stp[0]
#define ST0_I64  g_sti64p[0]
#define POP()    fp_pop_ring()
#else
#define ST0      g_st[0]
#define ST0_I64  g_st_i64[0]
#define POP()    fp_pop_impl(g_st, &g_fp_top)
#endif

static double arg_d(int i) { double d; memcpy(&d, hle_ptr(g_esp + 4u + 4u * (uint32_t)i), 8); return d; }

static void c_malloc(void)  { void *p = hle_heap_alloc(A32(0), 0); RET(p ? hle_va(p) : 0, 0); }
static void c_calloc(void)  {
    uint64_t n = (uint64_t)A32(0) * A32(1);
    void *p = n >> 31 ? NULL : hle_heap_alloc((uint32_t)n, 1);
    RET(p ? hle_va(p) : 0, 0);
}
static void c_realloc(void) {
    void *p;
    if (!A32(0)) p = hle_heap_alloc(A32(1), 0);
    else if (!A32(1)) hle_heap_free(APTR(0)), p = NULL;
    else p = hle_heap_realloc(APTR(0), A32(1), 0);
    RET(p ? hle_va(p) : 0, 0);
}
static void c_free(void)    { if (A32(0)) hle_heap_free(APTR(0)); RETV(0); }
static void c_memmove(void) { memmove(APTR(0), APTR(1), A32(2)); RET(A32(0), 0); }
static void c_toupper(void) { RET(toupper((int)(A32(0) & 0xFF)), 0); }
static void c_floor(void)   { RETF(floor(arg_d(0)), 0); }
static void c_ceil(void)    { RETF(ceil(arg_d(0)), 0); }
static void c_ldexp(void)   { RETF(ldexp(arg_d(0), (int)A32(2)), 0); }
static void c_frexp(void)   { int e = 0; double m = frexp(arg_d(0), &e); MEM32(A32(2)) = (uint32_t)e; RETF(m, 0); }
/* pow, its arguments on the x87 stack: st1 to the power of st0. */
static void c_CIpow(void)   { double y = POP(), x = POP(); RETF(pow(x, y), 0); }
/* st0 cut to an integer in edx:eax. */
static void c_ftol(void) {
    int64_t q = fp_st0_to_i64(ST0, ST0_I64, 0x0C7F);     /* 0x0C7F: towards 0 */
    POP();
    g_edx = (uint32_t)((uint64_t)q >> 32);
    RET((uint32_t)q, 0);
}
static void c_initterm(void) {                           /* the DLL's own initialisers: (first, end) */
    uint32_t end = A32(1);
    for (uint32_t p = A32(0); p < end; p += 4) if (MEM32(p)) hle_call_guest(MEM32(p), 0, NULL);
    RETV(0);
}
/* Sorting with the guest's own comparison. Pointers to its elements are
 * guest addresses, so they stay where they are and a sorted list of them
 * decides the order: a plain merge, stable, never more than n log n calls. */
static uint32_t g_cmp;
static void merge(uint32_t *a, uint32_t *t, size_t n) {
    if (n < 2) return;
    size_t h = n / 2, i = 0, j = h, k = 0;
    merge(a, t, h), merge(a + h, t, n - h);
    while (i < h && j < n) {
        uint32_t two[2] = { a[i], a[j] };
        t[k++] = (int32_t)hle_call_guest(g_cmp, 2, two) <= 0 ? a[i++] : a[j++];
    }
    while (i < h) t[k++] = a[i++];
    while (j < n) t[k++] = a[j++];
    memcpy(a, t, n * sizeof *a);
}
static void c_qsort(void) {                              /* (base, count, size, compare) */
    uint32_t base = A32(0), n = A32(1), size = A32(2), was = g_cmp;
    if (n > 1 && size) {
        uint32_t *a = (uint32_t *)malloc(sizeof *a * 2 * n);
        uint8_t *copy = (uint8_t *)malloc((size_t)n * size);
        for (uint32_t i = 0; i < n; i++) a[i] = base + i * size;
        g_cmp = A32(3);
        merge(a, a + n, n);
        g_cmp = was;
        memcpy(copy, hle_ptr(base), (size_t)n * size);
        for (uint32_t i = 0; i < n; i++) memcpy(hle_ptr(base + i * size), copy + (a[i] - base), size);
        free(copy), free(a);
    }
    RETV(0);
}

const win32hle_shim win32hle_msvcrt[] = {
    { "malloc", c_malloc }, { "calloc", c_calloc }, { "realloc", c_realloc }, { "free", c_free }, { "memmove", c_memmove },
    { "toupper", c_toupper }, { "floor", c_floor }, { "ceil", c_ceil }, { "ldexp", c_ldexp }, { "frexp", c_frexp },
    { "_CIpow", c_CIpow }, { "_ftol", c_ftol }, { "_initterm", c_initterm }, { "qsort", c_qsort }, { 0, 0 } };

/* What it exports as data: the import is the variable's address. 0: none. */
uint32_t hle_msvcrt_data(const char *name) {
    static uint32_t fdiv;                                /* _adjust_fdiv: 1 on a Pentium that divides wrongly */
    if (strcmp(name, "_adjust_fdiv")) return 0;
    if (!fdiv) fdiv = hle_va(hle_alloc(4));
    return fdiv;
}
