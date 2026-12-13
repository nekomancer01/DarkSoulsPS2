/* SpEffects of the weapon specials (SpEffectParam rows their Bullet rows name: weapons.pak's VariationRows): timed
 * effects on a character - the attack power rates, the hit reactions remapped (dmgLv_*), the guard's repel defence
 * (defFlickPower), a state (stateInfo) others query. Put on by bullet.c: a row's spEffectIDForShooter on the shooter
 * once a volley, its spEffectId0 on each character the bullet touches, each as the row's target flags allow. Not the
 * whole SpEffect system: no HUD icons, no categories / priorities, nothing else applies them yet. */
#ifndef SPEFFECT_H
#define SPEFFECT_H

#include "combat.h"

/* How the character stands to the one applying it (the SpEffect row's effectTarget flags: self, friend, enemy) */
enum { SP_SELF, SP_FRIEND, SP_ENEMY };

/* Row `id` of variation `variation` on c (refreshed when it is on already); 0: no row, or its targets exclude rel */
int sp_apply(CombatChr *c, int variation, int id, int rel);
void sp_update(float dt);          /* time runs out; once a frame */
void sp_clear(CombatChr *c);       /* every effect off c (respawn; NULL: all) */
float sp_atk_rate(const CombatChr *c, int el);   /* physicsAttackPowerRate .. thunder, product of the active rows */
int sp_dmg_level(const CombatChr *c, int level); /* the damage level c reacts with (dmgLv_* of an active row) */
int sp_state(const CombatChr *c, int state);     /* an active row has this stateInfo */
int sp_flick(const CombatChr *c);                /* defFlickPower override, 0 none */
int sp_active(const CombatChr *c, int id);       /* row id is on c (tests) */

#endif
