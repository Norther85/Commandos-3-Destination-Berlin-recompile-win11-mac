/* x87math.c -- fsin, fcos, fptan, fpatan, fyl2x and f2xm1, computed the same way everywhere (x87math.h says why).
 *
 * Only + - * / of doubles, which IEEE 754 fixes to the last bit, so every compiler and processor gets the same: numbers
 * are pairs of doubles (some 106 bits), with the first terms of each series in pairs and the small rest in doubles. The
 * result is good to some 70 bits, and is rounded as the processor's reaches a double: to its own 64 bits, then to 53.
 * Angles are reduced with the processor's pi of 66 bits: fsin(3.14159265358979312) is 1.2246063538223773e-16 there, not
 * 1.2246467991473532e-16. A real processor's last of 64 bits is sometimes another, so some doubles in 10,000 may still
 * differ from the original program's; between two builds of a port none does.
 *
 * The tables: mathematical constants, worked out with 420 bits. Each is written with more digits than a double has, and
 * not in the hexadecimal form, which Microsoft's description of C does not know. x87math_selftest.c tests it. */
#include "x87math.h"
#include <math.h>
#include <stdint.h>
#include <string.h>

/* a * b + c in one step has one rounding instead of two: never here. */
#if defined(__clang__)
#pragma STDC FP_CONTRACT OFF
#elif defined(__GNUC__)
#pragma GCC optimize ("fp-contract=off")
#elif defined(_MSC_VER)
#pragma fp_contract (off)
#endif
#if defined(_M_IX86_FP) && _M_IX86_FP < 2
#error "x87math.c: /arch:SSE2 (MSVC's default) is needed, sums in the x87 are not the same as elsewhere"
#endif
#if defined(__FAST_MATH__) || defined(_M_FP_FAST)
#error "x87math.c: not with fast maths"
#endif

typedef struct { double h, l; } dd;

static const dd PI = { 3.14159265358979311600, 1.22464679914735320717e-16 }, PI_2 = { 1.57079632679489655800, 6.12323399573676603587e-17 }, LN2 = { 6.93147180559945286227e-1, 2.31904681384629955842e-17 };
static const dd S3 = { -1.66666666666666657415e-1, -9.25185853854297065662e-18 }, S5 = { 8.33333333333333321769e-3, 1.15648231731787138023e-19 }, S7 = { -1.98412698412698412526e-4, -1.72095582934207052868e-22 };
static const dd C4 = { 4.16666666666666643537e-2, 2.31296463463574266415e-18 }, C6 = { -1.38888888888888894189e-3, 5.30054395437357705906e-20 }, C8 = { 2.48015873015873015658e-5, 2.15119478667758816085e-23 };
static const dd THIRD = { 3.33333333333333314830e-1, 1.85037170770859413132e-17 },
                SIXTH = { 1.66666666666666657415e-1, 9.25185853854297065662e-18 }, HALF = { 0.5, 0.0 }, ONE = { 1.0, 0.0 };
static const dd k_atan[17] = {                           /* atan(k / 16) */
    { 0.0, 0.0 }, { 6.24188099959573500231e-2, -1.54907563082950457798e-18 },
    { 1.24354994546761438157e-1, -3.12532414245393831072e-18 }, { 1.85347949995694760705e-1, 4.18069226884307897718e-18 },
    { 2.44978663126864143473e-1, 1.06987556187344513930e-17 }, { 3.02884868374971416571e-1, -1.10108279030013689992e-17 },
    { 3.58770670270572245020e-1, -2.46238155826386348549e-17 }, { 4.12410441597387322776e-1, -1.58765222777068909339e-17 },
    { 4.63647609000806093515e-1, 2.26987774529616870924e-17 }, { 5.12389460310737732129e-1, -2.54627814728558035325e-17 },
    { 5.58599315343562441427e-1, -5.45563054859162639417e-18 }, { 6.02287346134964152178e-1, 2.95043073722840230674e-17 },
    { 6.43501108793284370968e-1, 1.58347850514442861739e-17 }, { 6.82316554874748071313e-1, 6.94322367156000774049e-18 },
    { 7.18829999621624526895e-1, -2.14783884444569830186e-17 }, { 7.53151280962194413782e-1, -2.42569346591820681222e-17 },
    { 7.85398163397448278999e-1, 3.06161699786838301793e-17 }
};
static const dd k_log[25] = {                            /* log(k / 32), k from 22 */
    { -3.74693449441410697531e-1, 3.92431122886323960868e-18 }, { -3.30241686870576867108e-1, 1.08283216374838579034e-17 },
    { -2.87682072451780901368e-1, -2.60716061644256397605e-17 }, { -2.46860077931525784267e-1, -1.36174337174836801710e-17 },
    { -2.07639364778244489562e-1, -1.20532432166861289490e-17 }, { -1.69899036795397473387e-1, 4.86800876443907079414e-19 },
    { -1.33531392624522626811e-1, 3.66445766366008474431e-18 }, { -9.84400728132525243419e-2, 4.43900963367513587656e-18 },
    { -6.45385211375711781434e-2, 6.47048666169293299742e-18 }, { -3.17486983145802981188e-2, -3.03822630846808578765e-18 },
    { 0.0, 0.0 }, { 3.07716586667536873279e-2, 1.04317320290059678051e-18 },
    { 6.06246218164348399382e-2, 2.64240259387269341816e-18 }, { 8.96121586896871380468e-2, -5.42681293366471353403e-18 },
    { 1.17783035656383455736e-1, -1.19716857475936772994e-18 }, { 1.45182009844497889040e-1, 8.24241878302247538962e-18 },
    { 1.71850256926659228363e-1, -6.02245382101137047603e-18 }, { 1.97825743329919867541e-1, 1.28211943729801419260e-17 },
    { 2.23143551314209764858e-1, -9.09127059732479904871e-18 }, { 2.47836163904581269213e-1, -1.24322095787025231818e-17 },
    { 2.71933715483641758048e-1, 7.83319637697442012432e-19 }, { 2.95464212893835898033e-1, -2.16461086040598996638e-17 },
    { 3.18453731118534588695e-1, 2.71147793673262359632e-17 }, { 3.40926586970593192838e-1, 1.74671364435447471171e-17 },
    { 3.62905493689368474630e-1, -2.14923614553109719928e-17 }
};
static const dd k_exp2[17] = {                           /* 2^(k / 16), k from -8 */
    { 7.07106781186547572737e-1, -4.83364665672645672553e-17 }, { 7.38413072969749673113e-1, -1.74199727844639789790e-17 },
    { 7.71105412703970372057e-1, 3.97491740484881042808e-17 }, { 8.05245165974627141736e-1, 1.23535962848989439261e-17 },
    { 8.40896415253714502036e-1, 4.09950501029074826006e-17 }, { 8.78126080186649726755e-1, 1.48007034772443665352e-17 },
    { 9.17004043204671215328e-1, 1.64155361212281360176e-17 }, { 9.57603280698573700036e-1, -5.30997302809798131881e-17 },
    { 1.0, 0.0 }, { 1.04427378242741375480, 8.55188970553796489217e-17 },
    { 1.09050773266525768967, -3.04678207981247114697e-17 }, { 1.13878863475669156458, 8.91281267602540777782e-17 },
    { 1.18920711500272102690, 3.98201523146564611098e-17 }, { 1.24185781207348400201, 4.65802759183693679123e-17 },
    { 1.29683955465100964055, 2.53825027948883149593e-17 }, { 1.35425554693689265129, 7.70094837980298946162e-17 },
    { 1.41421356237309514547, -9.66729331345291345105e-17 }
};

static uint64_t bits(double x) { uint64_t b; memcpy(&b, &x, 8); return b; }
static double from_bits(uint64_t b) { double x; memcpy(&x, &b, 8); return x; }
static double power2(int e) { return from_bits((uint64_t)(e + 1023) << 52); }      /* -1022 to 1023 */
static double scale(double x, int e) {
    while (e > 1023) x *= power2(1023), e -= 1023;
    while (e < -1022) x *= power2(-1022), e += 1022;
    return x * power2(e);
}
static double not_a_number(void) { return from_bits(0xFFF8000000000000u); }        /* x86's: the sign is set */

/* ---- pairs of doubles ---- */
static dd neg(dd a) { a.h = -a.h; a.l = -a.l; return a; }
static dd quick(double a, double b) { dd r; r.h = a + b; r.l = b - (r.h - a); return r; }         /* exact if |a| >= |b| */
static dd sum(double a, double b) { dd r; double t; r.h = a + b; t = r.h - a; r.l = (a - (r.h - t)) + (b - t); return r; }   /* exact */
static dd product(double a, double b) {                  /* exact */
    dd r;
    r.h = a * b;
#if defined(__aarch64__)                                 /* what is left of a product is the same, however it is found */
    r.l = __builtin_fma(a, b, -r.h);
#else
    {
        double t = 134217729.0 * a, ah = t - (t - a), al = a - ah, bh, bl;
        t = 134217729.0 * b, bh = t - (t - b), bl = b - bh;
        r.l = ((ah * bh - r.h) + ah * bl + al * bh) + al * bl;
    }
#endif
    return r;
}
static dd add(dd a, dd b) {
    dd s = sum(a.h, b.h), t = sum(a.l, b.l);
    s = quick(s.h, s.l + t.h);
    return quick(s.h, s.l + t.l);
}
static dd mul(dd a, dd b) { dd p = product(a.h, b.h); return quick(p.h, p.l + (a.h * b.l + a.l * b.h)); }
static dd mul1(dd a, double b) { dd p = product(a.h, b); return quick(p.h, p.l + a.l * b); }
static dd quotient(dd a, dd b) {
    double q1 = a.h / b.h, q2, q3;
    dd r = add(a, neg(mul1(b, q1)));
    q2 = r.h / b.h;
    r = add(r, neg(mul1(b, q2)));
    q3 = r.h / b.h;
    r = quick(q1, q2);
    return quick(r.h, r.l + q3);
}

/* To 64 bits and then to a double. The nearest double is a.h already; it is another one only where the 64 bits end
 * halfway between two doubles, which goes to the even one. */
static double rounded(dd a) {
    uint64_t b = bits(a.h);
    int e = (int)(b >> 52 & 0x7FF);
    if ((b & 1) && e > 64 && e < 0x7FF) {
        double half = power2(e - 1023 - 53), l = a.l < 0 ? -a.l : a.l;
        if (l >= half * (1.0 - 1.0 / 2048.0)) b = (a.l < 0) == (int)(b >> 63) ? b + 1 : b - 1;
    }
    return from_bits(b);
}

/* ---- sine, cosine, tangent ---- */
/* x = n * pi / 2 + r with pi of 66 bits, r exact, no more than some pi / 4; n's last two bits. */
#define HALF_PI_1 1.57079632673412561417                 /* its first 33 bits, and the other 33 */
#define HALF_PI_2 6.07710050630396597660e-11
static int reduce(double x, dd *r) {
    double a = x < 0 ? -x : x;
    if (a < 0.78539816339744828) { r->h = x, r->l = 0; return 0; }
    if (a < 1000000.0) {
        double n = floor(x * 0.63661977236758138 + 0.5);
        *r = sum(x - n * HALF_PI_1, -(n * HALF_PI_2));   /* n has 20 bits: both products are exact, and so is the difference */
        return (int)n & 3;
    }
    /* Up to 2^63, bit by bit: a * 2^65 by 0x3243F6A8885A308D3, which is pi / 2 * 2^65. */
    {
        const uint64_t KH = 3, KL = 0x243F6A8885A308D3u;
        uint64_t m = (bits(a) & 0xFFFFFFFFFFFFFu) | 0x10000000000000u, h = 0, l = 0, hh;
        int e = (int)(bits(a) >> 52) - 1023 - 52 + 65, n = 0;
        for (int i = 52 + e; i >= 0; i--) {
            h = h << 1 | l >> 63, l = l << 1 | (i >= e ? m >> (i - e) & 1 : 0);
            n <<= 1;
            if (h > KH || (h == KH && l >= KL)) h -= KH + (l < KL), l -= KL, n |= 1;
            n &= 3;
        }
        hh = h << 1 | l >> 63;                           /* more than half: from the next one down */
        if (hh > KH || (hh == KH && l << 1 > KL)) {
            uint64_t t = KL - l;
            h = KH - h - (KL < l), l = t, n++;
            *r = add(sum((double)(h << 32 | l >> 32) / 8589934592.0, 0), sum((double)(l & 0xFFFFFFFFu) / 36893488147419103232.0, 0));
            *r = neg(*r);
        } else *r = add(sum((double)(h << 32 | l >> 32) / 8589934592.0, 0), sum((double)(l & 0xFFFFFFFFu) / 36893488147419103232.0, 0));
        if (x < 0) *r = neg(*r), n = -n;
        return n & 3;
    }
}
static dd sine(dd r) {
    dd z = mul(r, r), p;
    double t = z.h, u = 1.0 / 51090942171709440000.0;
    u = u * t - 1.0 / 121645100408832000.0;
    u = u * t + 1.0 / 355687428096000.0;
    u = u * t - 1.0 / 1307674368000.0;
    u = u * t + 1.0 / 6227020800.0;
    u = u * t - 1.0 / 39916800.0;
    u = u * t + 1.0 / 362880.0;
    p = add(S7, mul1(z, u));
    p = add(S5, mul(z, p));
    p = add(S3, mul(z, p));
    return add(r, mul(r, mul(z, p)));
}
static dd cosine(dd r) {
    dd z = mul(r, r), p;
    double t = z.h, u = -1.0 / 1124000727777607680000.0;
    u = u * t + 1.0 / 2432902008176640000.0;
    u = u * t - 1.0 / 6402373705728000.0;
    u = u * t + 1.0 / 20922789888000.0;
    u = u * t - 1.0 / 87178291200.0;
    u = u * t + 1.0 / 479001600.0;
    u = u * t - 1.0 / 3628800.0;
    p = add(C8, mul1(z, u));
    p = add(C6, mul(z, p));
    p = add(C4, mul(z, p));
    p = mul(mul(z, z), p);
    z.h *= -0.5, z.l *= -0.5;
    return add(add(ONE, z), p);
}
/* Below 2^63, the most they take (the lifted code asks before). */
static int angle(double x) { return x < 9223372036854775808.0 && x > -9223372036854775808.0; }
double x87_sin(double x) {
    dd r;
    int n;
    if (x == 0 || x != x) return x;
    if (!angle(x)) return not_a_number();
    n = reduce(x, &r);
    r = n & 1 ? cosine(r) : sine(r);
    return rounded(n & 2 ? neg(r) : r);
}
double x87_cos(double x) {
    dd r;
    int n;
    if (x != x) return x;
    if (!angle(x)) return not_a_number();
    n = reduce(x, &r);
    r = n & 1 ? sine(r) : cosine(r);
    return rounded(n == 1 || n == 2 ? neg(r) : r);
}
double x87_tan(double x) {
    dd r, s, c;
    int n;
    if (x == 0 || x != x) return x;
    if (!angle(x)) return not_a_number();
    n = reduce(x, &r);
    s = sine(r), c = cosine(r);
    return rounded(n & 1 ? neg(quotient(c, s)) : quotient(s, c));
}

/* ---- the angle of a point ---- */
double x87_atan2(double y, double x) {
    int up = !(bits(y) >> 63), right = !(bits(x) >> 63), over, k, e;
    double a = up ? y : -y, b = right ? x : -x, c;
    dd r, z;
    if (x != x) return x;
    if (y != y) return y;
    over = a > b;
    if (over) c = a, a = b, b = c;                       /* a / b is at most 1 */
    if (b == 0 || b > 1.7976931348623157e308) {          /* both nothing, or one without end */
        r = a == b && b > 0 ? k_atan[16] : k_atan[0];
    } else {
        if (b > power2(400) || b < power2(-400)) {       /* so far that products would not be exact */
            e = 1023 - (int)(bits(b) >> 52);
            a = scale(a, e), b = scale(b, e);
        }
        if (a < b * power2(-120)) {                      /* the angle is y / x, or nothing beside pi */
            if (!over && right) return y / x;
            r = k_atan[0];
        } else {
            k = (int)(16.0 * (a / b) + 0.5), c = k / 16.0;
            z.h = a, z.l = 0, r = add(z, neg(product(c, b)));
            z.h = b, z.l = 0, z = add(z, product(c, a));
            r = quotient(r, z);
            z = mul(r, r);
            c = -1.0 / 15.0;
            c = c * z.h + 1.0 / 13.0;
            c = c * z.h - 1.0 / 11.0;
            c = c * z.h + 1.0 / 9.0;
            c = c * z.h - 1.0 / 7.0;
            c = c * z.h + 1.0 / 5.0;
            r = add(r, mul(r, mul(z, add(neg(THIRD), mul1(z, c)))));
            r = add(k_atan[k], r);
        }
    }
    if (over) r = add(PI_2, neg(r));
    if (!right) r = add(PI, neg(r));
    c = rounded(r);
    return up ? c : -c;
}

/* ---- logarithms and powers of 2 ---- */
static dd logarithm(double x) {
    int e = 0, k;
    double m, u;
    dd s, z, t;
    if (x < power2(-1000)) x *= power2(200), e = -200;
    e += (int)(bits(x) >> 52) - 1023;
    m = from_bits((bits(x) & 0xFFFFFFFFFFFFFu) | 0x3FF0000000000000u);
    if (m > 1.4375) m *= 0.5, e++;
    k = (int)(m * 32.0 + 0.5);
    t.h = m - k / 32.0, t.l = 0;                         /* exact */
    s = quotient(t, sum(m, k / 32.0));                   /* log(m) = log(c) + 2 artanh((m - c) / (m + c)) */
    z = mul(s, s);
    u = 1.0 / 11.0;
    u = u * z.h + 1.0 / 9.0;
    u = u * z.h + 1.0 / 7.0;
    u = u * z.h + 1.0 / 5.0;
    t = add(s, mul(s, mul(z, add(THIRD, mul1(z, u)))));
    t.h *= 2.0, t.l *= 2.0;
    return add(add(mul1(LN2, e), k_log[k - 22]), t);
}
/* What log and log2 say of what has none; 1: x has one. */
static int has_log(double x, double *r) {
    *r = x != x ? x : x == 0 ? from_bits(0xFFF0000000000000u) : x < 0 ? not_a_number() : x;
    return x > 0 && x <= 1.7976931348623157e308;
}
double x87_log(double x) { double r; return has_log(x, &r) ? logarithm(x).h : r; }
double x87_log2(double x) { double r; return has_log(x, &r) ? quotient(logarithm(x), LN2).h : r; }
double x87_pow(double two, double x) {
    int j, e;
    double g, u;
    dd v, s, p;
    if (two != 2.0) return pow(two, x);                  /* the lifter writes no other */
    if (x != x) return x;
    if (x > 1100.0) return from_bits(0x7FF0000000000000u);
    if (x < -1200.0) return 0;
    g = floor(x * 16.0 + 0.5), j = (int)g;
    e = (int)floor((g + 8.0) / 16.0);
    p = k_exp2[j - 16 * e + 8];
    g = x - g / 16.0;                                    /* exact */
    v = mul1(LN2, g);
    u = 1.0 / 362880.0;
    u = u * v.h + 1.0 / 40320.0;
    u = u * v.h + 1.0 / 5040.0;
    u = u * v.h + 1.0 / 720.0;
    u = u * v.h + 1.0 / 120.0;
    u = u * v.h + 1.0 / 24.0;
    s = add(SIXTH, mul1(v, u));                          /* v + v^2 (1/2 + v (1/6 + v u)) */
    s = add(HALF, mul(v, s));
    s = add(v, mul(mul(v, v), s));
    p = add(p, mul(p, s));
    return scale(p.h, e);
}
