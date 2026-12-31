/* HP and damage core: hurtboxes of characters (player, enemies, the debug dummy), attack capsule sweeps during TAE
 * attack windows, the physical damage formula, poise / super armour and hit reactions. Values from the exe and the
 * params where decoded (notes/PORTING.md "HP and damage"); PROVISIONAL ones are marked in combat.c. */
#ifndef COMBAT_H
#define COMBAT_H

#include "speffect.h"

#define COMBAT_MAX_CHRS 32

enum { TEAM_PLAYER, TEAM_ENEMY, TEAM_DUMMY };

/* One damageable character. The owner fills it, keeps it alive while registered and updates pos/yaw every frame. */
typedef struct CombatChr {
    /* owner-set */
    float pos[3];          /* feet, map space */
    float yaw;             /* facing; forward = (sin yaw, 0, cos yaw) */
    float radius, height;  /* hurtbox: vertical capsule (NpcParam hitRadius / hitHeight) */
    /* optional finer hurtbox (enemies: the hkx ragdoll capsules, src/ragdoll.c): an attack capsule hits only when it
     * touches the vertical capsule widened to `reach` / raised to `top` AND hit_test says so */
    int (*hit_test)(struct CombatChr *c, const float a[3], const float b[3], float r);
    unsigned hit_parts;    /* set by hit_test: the hit capsules (ragdoll bodies) the last accepted attack touched */
    /* the first hit capsule a shape moving from (pa, pb) to (a, b) reaches (-1 none); hit_first: the last hit's */
    int (*first_part)(struct CombatChr *c, const float pa[3], const float pb[3], const float a[3], const float b[3],
                      float r);
    int hit_first;
    /* the rate of the part a hit landed on (>= 0: NpcParam partsDamageType, or any hit of an arrow's) or -1 (none;
     * FUN_1402d9660's x1.125 in an attack's core); part_factor: the last hit's factor, for the log */
    float (*part_rate)(struct CombatChr *c, int body, int arrow);
    float part_factor;
    void *owner;
    float reach, top;      /* bounds of the finer hurtbox around pos (0: the vertical capsule's) */
    int team;              /* attacks never hit their own team */
    SpList fx;             /* the effects on it (speffect.h) */
    int hp, hp_max;
    /* defences, poise and guard before its effects (sp_defence, combat_poise_max) */
    float def_phys;        /* physical defence (flat, the character's total) */
    float absorb_phys;     /* physical absorption 0..1 (armour cut), applied after defence */
    float poise_max;       /* 0 = always staggered */
    int invincible;        /* i-frames (TAE ChrActionFlag 8) this frame */
    int super_armor;       /* TAE flag 24 this frame: damage taken, no hit reaction */
    float def_el[3];       /* magic / fire / lightning defence (NpcParam def_mag / def_fire / def_thunder) */
    float def_typed[3];    /* physical defence against slash / blow / thrust attacks (has_typed; else def_phys) */
    int has_typed;
    /* guard (owner-set each frame): its animation guards (ChrActionFlag 3), the guard cut % per element (with the guard's
     * own row's guardRate), staminaGuardDef, guardLevel, guardAngle (deg to either side, 0: 90), what it repels */
    int guarding;
    float guard_cut[4], guard_stab;
    float guard_res[4];    /* what a guard keeps of a hit's poison / toxic / bleed / curse, % (*GuardResist) */
    int guard_level;
    float guard_angle, guard_repel;
    int staggered;         /* owner-set: its animation is off balance (ChrActionFlag 41): hits do x1.4 */
    float knock_resist;    /* owner-set: NpcParam knockbackRate / 100: 1 is never pushed */
    float flick_power, flick_cut;  /* a hard body (NpcParam defFlickPower, flickDamageCutRate %): repels as a guard does */
    /* combat-set by the latest hit: a guard met it, and that broke the guard */
    int guard_hit, guard_broken;
    int blows, guarded;    /* combat-set: hits it took in the open and on its guard, for the owner to take off what wears */
    int guard_stamina_dmg;
    int *stamina;          /* owner's stamina: a guarded hit takes its cost here */
    int parry_open;        /* owner-set: its attack can be parried now (ChrActionFlag 5) */
    int bounced;           /* combat-set on an attacker: its blow was repelled (its owner reacts and clears it) */
    int knock_row;         /* owner-set: KnockBackParam row (0 NPCs, 1 the player) */
    /* combat-set knockback of the latest hit: direction (unit x / z), speed, time at speed, time since the hit
     * (knock_dec), slow-down time (knock_dec0), distance made (knock_done), and whether it runs (knock_state: 0 its first
     * step is still to come, 1 it waits for its start, 2 it moves) */
    float knock_dir[2], knock_v, knock_cont, knock_dec, knock_dec0, knock_done;
    int knock_state;
    int parried;           /* combat-set on an attacker a parry met (its owner reacts and clears it) */
    /* combat-set (read by the owner / ESD env functions) */
    float poise;           /* current poise; regenerates in combat_update */
    int hit_count;         /* +1 per hit taken (owners compare with their last seen value) */
    int last_damage;       /* damage of the latest hit */
    int damage_level;      /* latest hit reaction level (ESD f236): 0 none (poise held), 1 small, 2 medium, ... */
    float hit_dir;         /* direction the latest hit came from, radians relative to the character's facing */
    int dead;              /* hp reached 0 (hp itself goes below 0 for the ESD's f1000() < 0 tests) */
    int new_hit;           /* a hit landed since the owner last cleared it (the player's: cleared in
                            * combat_player_frame, after its ESD saw it as f236) */
    /* owner-set (optional): the lock-on points now, the model's dummy polys 220-227 on its posed skeleton (DSR's
     * candidates, one per point); returns how many (at most COMBAT_LOCK_PTS). NULL: one, the feet + COMBAT_LOCK_Y */
    int (*lock_points)(const struct CombatChr *c, float out[][3]);
    float lock_dist;       /* owner-set: NpcParam lockDist (m), the lock-on's extra radius */
    float fall;            /* owner-set: metres fallen since it last stood on the ground (0 grounded; lock-on) */
    /* combat-set by the lock-on manager, per lock point: in range last frame, its line of sight blocked, the time to
     * the next cast */
    unsigned char lock_in[8], lock_blocked[8];
    float lock_los_t[8];
} CombatChr;
#define COMBAT_LOCK_PTS 8

#define ATK_FX 9
/* An attack: what the attacker's TAE AttackBehavior window + BehaviorParam/AtkParam rows resolve to */
typedef struct CombatAttack {
    int team;              /* attacker's team */
    int atk_param;         /* AtkParam row (for the HUD / debugging) */
    float phys;            /* attack rating, physical (weapon base + stat scaling) */
    float atk_phys_rate;   /* AtkParam atkPhysCorrection / 100 (motion value) */
    float poise_dmg;       /* AtkParam atkStam / poise damage */
    int damage_level;      /* AtkParam damageLevel */
    float src_pos[3];      /* attacker position, for the hit direction */
    int window;            /* attack window id: one target is hit at most once per window */
    /* appended (zero = none): elemental attack ratings and AtkParam atkMag / Fire / ThunCorrection / 100, and
     * atkAttribute (chrstat.h ATK_*: slash / blow / thrust pick the target's typed physical defence) */
    float el[3], el_rate[3];
    int attr;
    float stam_dmg;        /* what a guard pays for it (AtkParam atkStam; the weapon's attackBaseStamina) */
    float repel;           /* how hard it is to repel (AtkParam guardAtkRate; the weapon's attackBaseRepel) */
    int ranged;            /* a bullet's: the one who shot it is not repelled with it */
    int parry;             /* a parry (AttackType 64): no damage, it parries whom it touches */
    int unblockable;       /* AtkParam disableGuard */
    struct CombatChr *src; /* the attacker's hurtbox (optional): told when it is parried or repelled */
    int is_throw;          /* backstab / riposte damage: hits through i-frames, no guard / parry / poise */
    int fx[ATK_FX];        /* the effects a hit puts on: AtkParam spEffectId0-4, the weapon's spEffectBehaviorId0-1,
                            * and those the attacker's own effects add (combat_attack_fx) */
    float dmg_rate[4];     /* the attacker's effects' rates on each element's damage (SpAttack.rate; 0: 1) */
    float counter_rate;    /* its rate on a counter-hit (state 197, the Leo Ring; 0: 1) */
    float knock;           /* AtkParam knockbackDist (m) */
    float prev_a[3], prev_b[3];  /* the hit shape's ends last frame (has_prev): DSR casts it from there to now */
    int has_prev;
    int hit_type;          /* the shape's AtkParam hit<n>_hitType (0 blade, 2 hilt / handle) */
    int wframe, cast;      /* the window's 60 Hz frame of the hit test, and whether the shape was cast (not its first) */
    int core;              /* the attack's ChrActionFlag 42 window was open at the hit test (FUN_1402d9660 p10) */
    float core_rate;       /* on_part's factor: the core's x1.125, or the hit part's NpcParam rate (rated) */
    int rated;             /* core_rate is a part's: it counts for what the hit's effects add to a gauge too */
    int arrow;             /* AtkParam isArrowAtk */
} CombatAttack;

int combat_register(CombatChr *c);    /* returns a slot (>= 0) or -1 when full */
void combat_unregister(CombatChr *c);
void combat_remove(CombatChr *c);
struct Player;
/* A rest: Util_RequestRegene's rows (100 heals, 101 cures) on the player. A respawn: what the death ends goes first */
void combat_player_rest(void);
void combat_player_loaded(void);                    /* a save was loaded: its effects instead of those on */
int combat_player_death(void);                      /* the moment of death: 1 the first time (a ring may break) */
float combat_death_time(void);                      /* s since then, < 0 before */
int combat_death_kept(void);                        /* it costs nothing */
void combat_player_respawn(struct Player *p);     /* it goes for good (its memory is used again): its effects, its bullets too */
void combat_player_load(void);  /* a load without a death (a warp): the effects a save does not keep go */
float combat_poise_max(const CombatChr *c);  /* its poise with its effects' (changeSuperArmorPoint) */
/* What c's effects make of an attack of category (SPC_*): atk's ratings, rates */
void combat_attack_fx(const CombatChr *c, int category, CombatAttack *atk);
/* Capsule from a to b with radius r (the attack's dummy-poly segment this frame); hits every registered hurtbox
 * of another team that it touches and that was not already hit in this window. Returns the number of hits. */
/* DSR's hit test of one attack shape (FUN_1403c6850): the capsule a-b (radius r) cast with this orientation from
 * last frame's centre (has_prev: the ends pa / pb; else no cast, its window's first frame) to now; each character it
 * reaches is hit at its first contact (the hit capsule: its part's rate, on_part). Returns the hits */
int combat_cast(const float pa[3], const float pb[3], int has_prev, const float a[3], const float b[3], float r,
                const CombatAttack *atk);
int combat_sweep(const float a[3], const float b[3], float r, const CombatAttack *atk);
/* Called by every combat_sweep with the same capsule (breakable objects: main.c sets objects_sweep_hook), so any
 * attacker's weapon breaks them. NULL = none. */
extern int (*combat_sweep_hook)(const float a[3], const float b[3], float r, const CombatAttack *atk);
/* Apply one hit directly (falls, scripted damage, tests); returns the damage dealt (0 if invincible) */
int combat_apply(CombatChr *target, const CombatAttack *atk);
/* Raw damage, no hurtbox state: the physical damage formula */
int combat_damage(float atk_phys, float def_phys, float absorb);
/* Damage of an attack on a hurtbox (FUN_1402d9660: the four elements summed, each through the defence curve) */
float combat_damage_on(const CombatChr *t, const CombatAttack *atk);
/* Per frame: poise regeneration, the effects of every registered character */
void combat_update(float dt);

/* The player's throws (backstab / riposte, ThrowParam): enemy.c finds a target and starts its side; the player
 * plays atk_anim (right weapon motion) and deals AR x corr / 100 to cc at hit_t */
typedef struct { CombatChr *cc; int atk_anim; float yaw; } ThrowStart;  /* (the damage: the atk anim's, player.c) */
extern int (*combat_throw_hook)(const float pos[3], float yaw, ThrowStart *out);

/* Lock-on (player.c; combat.c has DSR's rules). The view the manager measures from: the player's chest and facing,
 * the camera's eye and look direction (unit vectors), and the lock range (LockCamParam chrLockRangeMaxRadius,
 * blended) */
typedef struct LockView { float chest[3], facing[3], eye[3], fwd[3], range; } LockView;
#define COMBAT_LOCK_Y 1.2f  /* a lock point above the feet without lock_points (the hollow's dummy 220, live 1.204 m) */
/* One frame of DSR's lock-on manager: every candidate (a character's lock point) measured, its line of sight kept,
 * the best eligible one returned (its point in *pt). cur / cur_pt: the lock target (locked) or last frame's best; hold:
 * it wins while it is in range (locked, or R3's frame). *cur_state: 2 in range, 1 only inside the pick sphere, 0
 * outside it (or gone). no_extra: lockDist counts for nothing (the re-pick after a lost target) */
CombatChr *combat_lock_frame(const LockView *v, const CombatChr *cur, int cur_pt, int hold, int no_extra, float dt,
                             int *cur_state, int *pt);
/* The right stick's switch from cur's point: the in-range, visible candidate nearest on the screen along the stick
 * (sx > 0 right, sy > 0 up), NULL none */
CombatChr *combat_lock_switch(const LockView *v, const CombatChr *cur, int cur_pt, float sx, float sy, int *pt);
/* Lock point pt of c now (the last one it has if pt is past them); 0 when c has none */
int combat_lock_point(const CombatChr *c, int pt, float out[3]);
int combat_lock_alive(const CombatChr *c);
int combat_lockable(const CombatChr *c);

/* Knockback this frame (owners move the character by it through their collision): x / z metres */
extern float combat_last_push;  /* how far the latest push goes, m (the test command check push) */
void combat_knock_step(CombatChr *c, float dt, float share, float out[2]);
float combat_player_knock_share(const struct Player *p);
/* DSR's GetDamageDirection (ESD f222, ctx+0x1E8) of a hit at angle a (hit_dir: the attacker's bearing from the
 * target's facing, rad): 2 front, 3 behind, 1 / 0 the sides */
int combat_damage_dir(float a);
/* DSR's reaction to a hit of level (FUN_1402ddda0, ESD f237) on a guard of guardLevel guard (0 none): 0 the open one, 1 a
 * small push of the guard, 3 a large one, 4 a very large one */
int combat_guard_class(int guard, int level);

/* Debug dummy target (COMBAT_DUMMY builds / HUD): NpcParam 206000's hurtbox and defence */
extern CombatChr combat_dummy;
void combat_dummy_place(const float pos[3], float yaw);

/* Latest hit anywhere, for the HUD / debugging */
typedef struct { int damage, atk_param; float atk, def; int hp_after, level; } CombatLast;
extern CombatLast combat_last;

/* Formulas (exe; see combat.c): CalcCorrectGraph row lookup, player max HP (VIT), the right weapon's attack rating
 * (STR / DEX; the class start weapon's before the first chrstat recalc), defence-reduced damage, player fall damage
 * as a fraction of max HP (0 under 5 m, 1 = lethal from 20 m) */
float combat_graph(const float *row15, float x);
int combat_player_hp_max(void);
float combat_player_ar(void);
/* A BehaviorParam_PC row's stamina and refId / refType: the variation's row of the judge (its weapons.pak entry,
 * resident while an equipment slot holds such a weapon: weapres.c), or for variation < 0 the judge's common row
 * (combat.gd); 0 / -1 when there is none (not loaded yet) */
int combat_behavior_stamina(int variation, int judge);
int combat_behavior_ref(int variation, int judge, int *ref_type);
int combat_behavior_category(int variation, int judge);
int combat_behavior_mp(int variation, int judge);  /* the row's mp: a weapon special's durability cost */
/* combat_sweep against a hit list of the caller's (bit i: combat slot i, skipped once hit; set by its hits); *slots
 * gets this sweep's hits (may be NULL) */
int combat_sweep_list(const float a[3], const float b[3], float r, const CombatAttack *atk, unsigned *list,
                      unsigned *slots);
CombatChr *combat_chr(int slot);  /* the character registered in a slot (NULL none) */
/* atkPhysCorrection of the AtkParam_Pc row a judge names for the weapon in a hand, -1 none (the throws) */
int combat_hand_phys_corr(int hand, int judge);
/* a throw's attack (backstab / riposte, player.c): every element of the hand's AR x its SpEffect rates x rate, with that
 * judge's AtkParam_Pc corrections; 0 when the judge names no row */
int combat_throw_attack(int hand, int judge, float rate, CombatAttack *atk);
float combat_damage_f(float atk, float def);
float combat_fall_rate(float h);

/* Player glue, once per frame after player_update: syncs the player's hurtbox (hp both ways, i-frames) and sweeps the
 * weapon's AtkParam hit capsules (dummy polys 100-110-120 on R_Weapon) during the TAE attack windows of anim_id at
 * time t. Returns the number of hits this frame. */
struct Player;
int combat_player_frame(struct Player *p, int anim, float t, float dt);  /* anim: player_attack_anim */
CombatChr *combat_player(void);
extern float combat_hit_a[3], combat_hit_b[3];  /* the blade capsule this frame (debug drawing) */
extern int combat_hit_active;

#endif
