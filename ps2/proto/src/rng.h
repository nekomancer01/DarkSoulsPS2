/* DSR's shared random generator: one stream of numbers for the whole game (FUN_1402C8CB0 gives its state; the step is
 * inlined at each of its users). The enemies' decisions are its biggest user: with the same state, the same asks in
 * the same order give DSR's own fights (notes/PORTING.md "Enemy AI: the order of a frame"). */
#ifndef RNG_H
#define RNG_H

void rng_seed(unsigned a, unsigned b);
void rng_state(unsigned *a, unsigned *b);
/* The next number; who: the asker, for the log of a test run (cvar RNG_LOG) */
unsigned rng_u32(const char *who);
float rng_unit(const char *who);                       /* x 2^-32: 0 .. 1 */
int rng_int(const char *who, int lo, int hi);          /* ai:GetRandam_Int */
float rng_float(const char *who, float lo, float hi);  /* ai:GetRandam_Float */
int rng_mod(const char *who, int lo, int hi);          /* the ESD's RandInt */

#endif
