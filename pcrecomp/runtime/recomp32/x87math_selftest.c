/* x87math_selftest.c -- does x87math.c give the same here as on every other system, and how near is it to this processor's
 * own instructions?
 *     cc -O2 x87math_selftest.c x87math.c -lm -o x87math_selftest && ./x87math_selftest
 *     cl /O2 x87math_selftest.c x87math.c && x87math_selftest                  (32-bit prompt, as for a game)
 * One line for each function: a checksum of its results for a million fixed numbers, which has to be the one below (the
 * same from clang for Apple silicon and for Intel, optimised and not), and on x86 how often the processor's own
 * instruction gives another double. (An Intel build on a Mac asks Rosetta's: 13 to 61 times in a million.) */
#include "x87math.h"
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

enum { N = 1000000 };
static const struct { const char *name; uint64_t sum; } k_test[7] = {
    { "sin", 0xF65AAE9FBBC17D21u }, { "cos", 0x6C3489EC4A0828E7u }, { "tan", 0x3FABFA20D0B23C4Eu },
    { "atan2", 0xC44CDCC01CF4246Cu }, { "log", 0x67AEBE1B538B687Fu }, { "log2", 0x987C50B4B9B6123Cu },
    { "2^x", 0x2C2D898ADE2863AFu },
};
static double ours(int f, double a, double b) {
    switch (f) {
    case 0: return x87_sin(a);
    case 1: return x87_cos(a);
    case 2: return x87_tan(a);
    case 3: return x87_atan2(a, b);
    case 4: return x87_log(a);
    case 5: return x87_log2(a);
    default: return x87_pow(2.0, a);
    }
}
#if defined(_MSC_VER) && defined(_M_IX86)
#define PROCESSOR 4                                      /* the first functions it is asked for */
static double processor(int f, double a, double b) {
    double r = 0;
    if (f == 0) __asm { fld a
                        fsin
                        fstp r }
    else if (f == 1) __asm { fld a
                             fcos
                             fstp r }
    else if (f == 2) __asm { fld a
                             fptan
                             fstp st(0)
                             fstp r }
    else __asm { fld a
                 fld b
                 fpatan
                 fstp r }
    return r;
}
#elif defined(__GNUC__) && (defined(__i386__) || defined(__x86_64__))
#define PROCESSOR 4
static double processor(int f, double a, double b) {
    long double r = a, one;
    if (f == 0) __asm__ ("fsin" : "+t" (r));
    else if (f == 1) __asm__ ("fcos" : "+t" (r));
    else if (f == 2) __asm__ ("fptan" : "=t" (one), "=u" (r) : "0" (r));
    else __asm__ ("fpatan" : "=t" (r) : "0" ((long double)b), "u" ((long double)a) : "st(1)");
    return (double)r;
}
#else
#define PROCESSOR 0
static double processor(int f, double a, double b) { (void)f, (void)a, (void)b; return 0; }
#endif

static uint64_t g_seed;
static uint64_t next(void) { g_seed ^= g_seed << 13, g_seed ^= g_seed >> 7, g_seed ^= g_seed << 17; return g_seed; }
static double part(void) { return (double)(next() >> 11) / 9007199254740992.0; }          /* 0 to 1 */
static void numbers(int f, int i, double *a, double *b) {
    double u = part(), v = part();
    if (f < 3) *a = i % 4 == 3 ? (u - 0.5) * 1e7 : (u - 0.5) * 13.0;
    else if (f == 3) *a = (u - 0.5) * 2000.0;
    else if (f < 6) *a = u * (i % 4 == 3 ? 1e9 : 10.0);
    else *a = (u - 0.5) * (i % 4 == 3 ? 200.0 : 2.0);
    *b = (v - 0.5) * 2000.0;
    if (i % 4 == 1) *a = (float)*a, *b = (float)*b;                              /* what a game mostly has */
    if (i % 4 == 2) {                                                            /* whole degrees, whole numbers */
        *a = f < 3 ? floor(u * 721.0 - 360.0) * 3.14159265358979323846 / 180.0 : floor(*a) + (f == 4 || f == 5);
        *b = floor(*b);
    }
}
static uint64_t bits(double x) { uint64_t b; memcpy(&b, &x, 8); return b; }

int main(void) {
    int bad = 0;
    for (int f = 0; f < 7; f++) {
        uint64_t sum = 0xCBF29CE484222325u;
        long other = 0;
        double a, b, worst = 0;
        g_seed = 88172645463325252u;
        for (int i = 0; i < N; i++) {
            double r;
            numbers(f, i, &a, &b);
            r = ours(f, a, b);
            sum = (sum ^ bits(r)) * 0x100000001B3u;
            if (f < PROCESSOR) {
                double p = processor(f, a, b), d = p == r ? 0 : fabs((p - r) / r) * 4503599627370496.0;
                if (bits(p) != bits(r)) other++;
                if (d > worst) worst = d;
            }
        }
        printf("%-5s %s %016llX", k_test[f].name, sum == k_test[f].sum ? "ok  " : "FAIL", (unsigned long long)sum);
        if (f < PROCESSOR) printf("   the processor's own is another one %ld times in a million, at most %.1f last places away", other, worst);
        printf("\n");
        bad += sum != k_test[f].sum;
    }
    printf(bad ? "NOT the same as on other systems\n" : "the same as on other systems\n");
    return bad != 0;
}
