/* SpEffects: everything that acts on a character for a while, or once, is a SpEffectParam row on its list, as in DSR
 * (ChrIns +0x278). Rings, resins, poison, Estus, a rest and an area's enemy scaling differ in the row, not in code.
 * The rest of the game does two things: put a row on a character (or take it off), and ask what the rows on it come to.
 *
 * The rules (what a second effect of a kind does, the clock, the gauges, the order within a frame) were recorded from
 * the running game (2026-12-30, DSR 1.03.1): ps2/proto/tests/speffect_test.c replays them. */
#ifndef SPEFFECT_H
#define SPEFFECT_H

#include "speffect_data.h"

struct CombatChr;

enum { SPG_POISON, SPG_TOXIC, SPG_BLEED, SPG_CURSE, SPG_COUNT };
#define SP_CURSED 179  /* stateInfo of what a curse leaves behind, + 3 for the second, third and fourth without a cure */

/* What a character keeps of the system (CombatChr.fx); all zero: nothing on it, no resistance */
typedef struct {
    short head;                /* its effects, in the order they came: pool index + 1, 0 none */
    short beat;                /* steps since the gauges last came back a point */
    unsigned changes;          /* +1 each time what works on it changes: totals kept elsewhere are worked out again */
    float behind;              /* s of the frames so far not stepped yet */
    unsigned max_at;           /* `changes` and hp_base when max_hp was worked out */
    int max_base, max_hp;
    int hp_base;               /* owner-set: the maximum HP before its effects (0: hp_max is the owner's alone) */
    int resist[SPG_COUNT];     /* owner-set: the resistances, a gauge's full value */
    int spent[SPG_COUNT];      /* what hits took off each gauge since it was full (the gauge: resist - spent) */
    int souls, humanity;       /* given by its ticks (soul, heroPointDamage), for the owner to take (the player) */
    int clears, home;          /* the same: a row with clearSoul (the Darksign); one of state 16, the way back to the bonfire */
    int acid, powder, miracle; /* the same: insideDurability by state (chrstat_durability) */
} SpList;

/* Row `id` on c, applied by src (c itself, another character, NULL nobody). 1: it is on; 0: refused (no such row, its
 * targets, its category, c immune) or it only took from a gauge */
int sp_put(struct CombatChr *c, int id, struct CombatChr *src);
/* An animation holds row id on c this frame (TAE 66, 67): it goes on once and does not run out meanwhile */
void sp_keep(struct CombatChr *c, int id);
/* As c appears: what it was born with works at once, its HP full */
void sp_born(struct CombatChr *c);
/* Row `id` of a hit src landed on c. It goes on c, or on src itself (effectTargetAttacker: the blows that heal or hurt who
 * strikes). A guarded hit takes less from a gauge, by the guard_res of whom the row goes on (live DSR, 2026-12-30).
 * part: the rate of the part it landed on, NULL for none: more from a gauge (live DSR, 2026-12-31: 66 for 33 at 2) */
int sp_put_hit(struct CombatChr *c, int id, struct CombatChr *src, int guarded, const float *part);
int sp_off(struct CombatChr *c, int id);     /* the first one of that row; 1 when there was one */
void sp_off_wep(struct CombatChr *c, int wep);  /* those bound to a hand (wepParamChange 1 right, 2 left): it changed
                                                * (FUN_140402cd0, FUN_140402d30: whatever put them on) */
void sp_off_unsaved(struct CombatChr *c);    /* a respawn: all but those a save keeps (saveCategory), gauges full */
/* A save keeps one row of each saveCategory (0-7) and the time it has left (-1: does not run out) */
enum { SP_SAVED = 8 };
typedef struct { int id; float left; } SpSaved;
void sp_save(const struct CombatChr *c, SpSaved out[SP_SAVED]);
void sp_resume(struct CombatChr *c, const SpSaved in[SP_SAVED]);
void sp_clear(struct CombatChr *c);          /* every effect off c, its gauges full (NULL: off everybody) */
void sp_forget(struct CombatChr *c);         /* c goes: nothing names it as the source of an effect any more */
/* c's effects dt on, in the game's own steps of 1/60 s: ticks (HP), ends, cures, gauges */
void sp_update(struct CombatChr *c, float dt);

/* What the working rows on c come to for a field (SPF_*) */
float sp_mul(const struct CombatChr *c, int field);  /* the product (1: none) */
float sp_sum(const struct CombatChr *c, int field);  /* the sum (0: none) */
int sp_first(const struct CombatChr *c, int field);  /* the first row's that sets it, else the neutral value */
int sp_state(const struct CombatChr *c, int state);  /* a working row has this stateInfo */
int sp_curses(const struct CombatChr *c);            /* how many curses it carries, 0 .. 4 */
int sp_bit(const struct CombatChr *c, int bit);      /* a working row has this SPB_* flag */
int sp_on(const struct CombatChr *c, int id);        /* row id is on c, working or not */
void sp_ground(struct CombatChr *c, int material);   /* c stands on it, each frame: the ground's effects */
int sp_group(const struct CombatChr *c, int cat);    /* a row of this spCategory is on c */
int sp_has(const struct CombatChr *c, int field, int v);  /* a working row's field is v */
float sp_shown(const struct CombatChr *c, int field);  /* how far c is seen or heard (SPF_*SearchEnemyCut): x 0..1 */
int sp_dmg_level(const struct CombatChr *c, int level, int held);  /* the damage level c reacts with (dmgLv_*); held:
                                              * its poise holds, the rows for that count (the armours' own) */
/* What c's rows make of an attack of its own (FUN_140404fb0): each element of the attack rating is x pow + add, the
 * damage it does x rate. category: the behaviour's (BehaviorParam.category), which rows count for it (sp_counts) */
enum { SPC_RIGHT = 1, SPC_LEFT = 2, SPC_SORCERY = 3, SPC_MIRACLE = 4, SPC_BODY = 6, SPC_ANY = 9 };
typedef struct { float add[4], pow[4], rate[4]; } SpAttack;
void sp_attack(const struct CombatChr *c, int category, SpAttack *a);
int sp_counts(const SpRow *r, int category);
float sp_counter_rate(const struct CombatChr *c);  /* c's own on a counter-hit (the Leo Ring) */
int sp_on_hit(const struct CombatChr *c, int category, int nth);  /* the nth effect its rows add to each hit
                                              * (atkOccurrenceSpEffectId: the rotten pine resin's poison); 0 no more */
/* c's defences: element e is its own x rate[e] + add[e] (FUN_140405520) */
void sp_defence(const struct CombatChr *c, float rate[4], float add[4]);
/* the share of element e's damage that reaches c (FUN_1404056f0), its physical part by atkAttribute; *counter: the
 * part of it that is the counter-hit's (state 110) */
float sp_cut(const struct CombatChr *c, int e, int attribute, int guarding, float *counter);

/* a x b and a + b as DSR's processor rounds them: the EE's FPU cuts instead, which leaves 19 enemies' HP a point short */
float sp_product(float a, float b);
float sp_plus(float a, float b);

const SpRow *sp_row(int id);                 /* NULL: no such row */
float sp_value(const SpRow *r, int field);   /* a row's value of a field */

/* Tests: c's effects in order, one call each: row id, s left, s to its next tick, SP_* below */
enum { SP_NEW = 1, SP_COND = 2, SP_HELD = 4, SP_TICK = 8, SP_ENDED = 16, SP_KEPT = 32 };
void sp_each(const struct CombatChr *c, void (*f)(void *user, int id, float left, float tick, int flags), void *user);

#endif
