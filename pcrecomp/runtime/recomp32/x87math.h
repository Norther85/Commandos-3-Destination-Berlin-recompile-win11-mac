/* x87math.h -- the processor's fsin, fcos, fptan, fpatan, fyl2x and f2xm1 for lifted code, the same to the last bit on
 * every system (x87math.c).
 *
 * The lifter writes them as sin, cos, ... of the C library, and every library rounds a little differently: Apple's sin
 * is not the nearest double 4 times in 100. That does not matter until two computers have to get the same number, as in a
 * game whose players each compute the whole world (lockstep). A port that needs it compiles x87math.c in and defines
 * RECOMP_X87_MATH for everything that includes recomp_types.h, on every system it is made for; without that nothing
 * changes. sqrt, fmod, floor, ceil and nearbyint are exact in every library and stay. */
#ifndef X87MATH_H
#define X87MATH_H

double x87_sin(double x);
double x87_cos(double x);
double x87_tan(double x);
double x87_atan2(double y, double x);
double x87_log(double x);
double x87_log2(double x);
double x87_pow(double two, double x);        /* of 2, all the lifter writes */

#ifdef RECOMP_GENERATED_CODE                 /* recomp_types.h brings this in */
#define sin(x)      x87_sin(x)
#define cos(x)      x87_cos(x)
#define tan(x)      x87_tan(x)
#define atan2(y, x) x87_atan2(y, x)
#define log(x)      x87_log(x)
#define log2(x)     x87_log2(x)
#define pow(a, x)   x87_pow(a, x)
#endif

#endif
