/* Bullets (DSR's Bullet param): what a TAE BulletBehavior (type 2) launches through its BehaviorParam_PC row (refType
 * 1): a weapon special's shockwave, wave or burst (the Drake Sword, the Moonlight Greatsword, Grant ...). Each flies
 * by its row (speed, acceleration and gravity in / past its range, a hit radius that spreads), hits the characters of
 * the other team it touches (its AtkParam_Pc row on the shooter's attack rating), stops on the map unless it passes
 * through, and at its end may launch the bullet its row names (HitBulletID: the Drake Sword's shockwave is such a
 * chain of short hops along the ground). The rows are the shooter's weapon variation's (weapons.pak, combat.gd's
 * VariationRows): weapres keeps the variation while its bullets fly. */
#ifndef BULLET_H
#define BULLET_H

#include "combat.h"

#define BULLET_MAX 48

/* Who shot it: team, attack rating per element (the hand's, chr_stats.ar) and poise damage, the weapon variation whose
 * rows it flies by, the shooter's hurtbox (parries, hit direction) and position (FollowType: rides along) */
typedef struct BulletOwner {
    int team;
    float ar[4], poise_dmg;
    float stam, repel; /* attackBaseStamina and attackBaseRepel: the weapon's, an arrow's or a bolt's own */
    int variation;
    CombatChr *src;
    const float *pos;  /* the shooter's feet (followed while the bullet follows) */
    int dist_rate;     /* a bow's bowDistRate: the range (dist) + that percent (ASSUMED a percentage) */
    float dmg_rate[4]; /* the shooter's effects' rates on the damage (combat_attack_fx) */
    int fx[2];         /* what its hit puts on besides the row's: the ammo's spEffectBehaviorId0 / 1 */
    int ammo;          /* an arrow / bolt: drawn as a shaft, stays stuck where it meets the map until its life ends */
} BulletOwner;

/* Launch Bullet row `id` of the owner's variation at pos, along yaw (radians, forward = (sin, 0, cos)) and pitch
 * (radians up), its row's numShoot / shootAngle / shootAngleXZ applied; aim (optional): the lock target's point, turned
 * toward within the row's lockShootLimitAng. Returns how many bullets left (0: no row, pool full) */
int bullet_launch(const BulletOwner *o, int id, const float pos[3], float yaw, float pitch, const float *aim);
void bullet_draw(void);        /* the arrows and bolts as shafts (EE path) */
void bullet_update(float dt);  /* flight, hits, ends and the bullets they launch; once a frame */
int bullet_live(void);         /* bullets in flight (tests) */
int bullet_uses_variation(int variation);  /* a live bullet flies by this variation's rows (weapres keeps it) */
void bullet_clear(void);       /* all gone (area change, respawn) */
void bullet_forget(const CombatChr *c);  /* c is going (combat_unregister): its bullets go with it */

/* Tests / HUD: the latest launch and end */
typedef struct { int launched, ended, hits, last_id; float last_pos[3]; int last_reason; } BulletStats;
extern BulletStats bullet_stats;

#endif
