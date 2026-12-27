/* The player's weapons as loaded data (weapon residency): every weapon of the game lives in weapons.pak
 * (tools/export_weapons.py), and what the equipment holds is read from it on demand into a region reserved at boot,
 * the rest dropped. Three kinds of entry:
 *   a weapon model: its mesh (drawn on the hand's weapon bone, player_draw.c) and dummy polys (its hit capsules,
 *     combat.c);
 *   a TAE set (a02-a16 locomotion, a20-a48 the weapon categories, a50+ special attacks): its anims installed in the
 *     player's anim table (player_anims.h) and its clips (VR) in the player model, while an equipped weapon needs it;
 *   a behaviorVariationId: its BehaviorParam_PC / AtkParam_Pc rows (stamina, hits: combat.c). */
#ifndef WEAPRES_H
#define WEAPRES_H

#include "model.h"
#include "combat_data.h"

struct Player;

/* The region reserved at boot: any loadout's held weapons fit it (tools/export_weapons.py budget fails the build
 * otherwise: each weapon loads its hand's part of its sets; the heaviest, 1000 KB); the rest is the d-pad swap's
 * prefetch and an old weapon's anims still playing. 1280: the Lab's residency scenarios (the heaviest pairings, equips
 * during attacks and while walking, the d-pad swap) wait no longer than with 1536 (a read's 6-11 frames); 1024 waits
 * up to 8 s for an old swing to end */
#ifndef WR_REGION_KB
#define WR_REGION_KB 1280
#endif

/* Boot, after items.bin and gamedata (before player_init: it builds the anim table): opens weapons.pak, reserves the
 * region and loads what the equipment holds before returning (0: no pack: no weapon drawn, no weapon sets) */
int weapres_init(GSGLOBAL *gs);
/* Every frame (player_update): the equipment's weapons wanted (both slots of both hands; Fists for an empty one: the
 * held ones first), loads started and finished (one read at a time), unwanted ones dropped once nothing plays from
 * them; the held weapons' textures in VRAM */
void weapres_update(const struct Player *p);
/* A resident weapon model's mesh (NULL: none, not loaded yet, or a model without a mesh: Fists) */
Model *weapres_mesh(int model);
/* A resident weapon model's dummy poly in the weapon's space (flipped as the mesh): NULL when the model is not
 * resident or has no such dummy */
const float *weapres_dummy(int model, int id);
/* The frame a weapon held in the left hand is drawn and hit from: DS1 / DSR turn a right-hand weapon 180 deg about X
 * and Y on its bone, a left-hand one only about X (DSAnimStudio NewChrAsm.cs, isOldGame: rback / rside, lback / lside).
 * The models and dummies are exported turned for the right hand (180 deg about Z, export_weapons.py), so the left
 * hand's bone frame turns 180 deg about its own Y on top: its X and Z columns negated. Without it the shield faced the
 * body, its grip outward (user report 2026-12-27) */
static inline void weapres_left_frame(const M34 *bone, M34 *out)
{
    *out = *bone;
    for (int r = 0; r < 3; r++)
        out->m[3 * r] = -out->m[3 * r], out->m[3 * r + 2] = -out->m[3 * r + 2];
}
/* A resident variation's rows, NULL while not loaded */
const VariationRows *weapres_variation(int variation);
/* Are the held weapons' entries all resident (their anims, rows and dummies)? While one loads (the first frames after
 * an equip; on the console a disc read), player.c takes no attack input: the attack would play the fallback set's
 * version (DSR reads nothing then: its weapon data is resident). 1 without weapons.pak */
int weapres_held_ready(void);
/* One log line: the region's peak use, heap fallbacks, frames a held weapon was not ready (the Lab: at the end) */
void weapres_report(void);
/* the weapon model a hand holds now (EquipParamWeapon equipModelId; -1 none) */
int weapres_hand_model(int hand);

#endif
