/* The player's weapons as loaded data (weapon residency): every weapon of the game lives in weapons.pak
 * (tools/export_weapons.py), and what the equipment holds is read from it on demand into a region reserved at boot,
 * the rest dropped. Four kinds of entry:
 *   a weapon model: its mesh (drawn at the hand's attach point, player_draw.c) and dummy polys (its hit capsules,
 *     combat.c);
 *   a TAE set (a02-a16 locomotion, a20-a48 the weapon categories, a50+ special attacks): its anims installed in the
 *     player's anim table (player_anims.h) and its clips (VR) in the player model, while an equipped weapon needs it;
 *   a gesture's one anim, the same way, while the gesture bar's cursor is on it or it plays;
 *   a behaviorVariationId: its BehaviorParam_PC / AtkParam_Pc rows (stamina, hits: combat.c). */
#ifndef WEAPRES_H
#define WEAPRES_H

#include "model.h"
#include "combat_data.h"
#include "vmath.h"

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
/* A resident weapon model's dummy poly in the space of *bone (weapres_bones): NULL when the model is not resident or has
 * no such dummy */
const float *weapres_dummy(int model, int id, int *bone);
/* A resident weapon model's bones in the world, `hand` the frame it is held at and `away` its scabbard's; returns how
 * many, 0 not resident. A whip, a bow, a crossbow (a part with its own skeleton) plays the clip of the player's action
 * `key` (AnimData key) at the action's time t; without one, or key -1, its rest clip, else its reference pose
 * (FUN_140208a50; live DSR 2026-12-27, 2300 frames of a whip, the Short Bow and the Light Crossbow in either hand: every
 * bone within 0.6 cm of the same clip, 0.00 on most frames). DSR has no key for standing, walking and running, for the
 * put-away weapon, and for the other hand's one-handed attacks (PlayerIns+0x270: 0 / 1 right, 4 left) */
#define WEAPON_BONES 16
int weapres_bones(int model, const M34 *hand, const M34 *away, int key, float t, M34 out[WEAPON_BONES]);
/* Where DSR attaches the weapon a hand holds now, in the hold style (1 one-handed, 3 the right weapon two-handed: the
 * left one on the back or the hip, 2 the mirror, 0 both away): the bone, and the frame in its space for the mesh and
 * the dummies above (tools/export_combat.py ATTACH_ROW) */
const WeaponAttach *weapres_attach(int hold_style, int hand);
/* The quiver's model of an ammo slot (0 arrows, 1 bolts; -1 none). Live DSR (2026-12-27): the first arrow and bolt slots'
 * show at one point behind the hip, whatever the hands hold, the second slots' never */
int weapres_quiver_model(int bolts);
/* A resident variation's rows, NULL while not loaded */
const VariationRows *weapres_variation(int variation);
/* Are the held weapons' entries all resident (their anims, rows and dummies)? While one loads (the first frames after
 * an equip; on the console a disc read), player.c takes no attack input: the attack would play the fallback set's
 * version (DSR reads nothing then: its weapon data is resident). 1 without weapons.pak */
int weapres_held_ready(void);
/* A gesture's a00 animation (its own entry of weapons.pak), wanted from now on instead of the last one asked for (0 none):
 * read into the region, kept while it is wanted or plays. ready: it can be played */
void weapres_anim_want(int id);
int weapres_anim_ready(int id);
/* One log line: the region's peak use, heap fallbacks, frames a held weapon was not ready (the Lab: at the end) */
void weapres_report(void);
/* the weapon model a hand holds now (EquipParamWeapon equipModelId; -1 none) */
int weapres_hand_model(int hand);

#endif
