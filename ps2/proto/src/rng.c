/* The shared random generator (rng.h) */
#include <stdio.h>
#include "cvar.h"
#include "rng.h"

static unsigned sa = 0x12345678, sb = 0x9abcdef0;

void rng_seed(unsigned a, unsigned b) { sa = a, sb = b; }
void rng_state(unsigned *a, unsigned *b) { *a = sa, *b = sb; }

unsigned rng_u32(const char *who)
{
    sa = sa * 133 + sb;
    sb = sb * 7 + sa * 5;
    if (cv_RNG_LOG)
        printf("rng: %s %08x %08x\n", who, sa, sb);
    return sa ^ sb;
}

float rng_unit(const char *who) { return (float)rng_u32(who) * (1.0f / 4294967296.0f); }

/* FUN_1405B45D0. lo == hi draws too */
int rng_int(const char *who, int lo, int hi) { return (int)(((float)(hi - lo) + 1.0f) * rng_unit(who) + (float)lo); }

/* FUN_1405B4550 */
float rng_float(const char *who, float lo, float hi) { return rng_unit(who) * (hi - lo) + lo; }

/* FUN_140339F50 */
int rng_mod(const char *who, int lo, int hi) { return hi >= lo ? lo + (int)(rng_u32(who) % (unsigned)(hi - lo + 1)) : lo; }
