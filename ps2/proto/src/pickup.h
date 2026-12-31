/* World items: the treasure shine on MSB corpse treasures and enemy drops (exe FUN_1403f89b0: SFX 99000 +
 * ItemLotParam.lotItem_Rarity on the object / corpse, all of which draw 99001), the action-button pickup (the player's
 * pickup anim, then DSR's item get dialog: menu.drb F25, FrpgMenuDlgItemGet FUN_140727f00), and enemy drops (exe
 * FUN_1403fc600: NpcParam.itemLotId_1 rolled on the death, one record per item at the corpse; MapItemMan keeps 30,
 * FUN_1403f9050 drops the oldest past that). Treasures themselves live in src/event.c (their state, get flags, the
 * lot draw); this file owns the shines' placement, the drops and the dialog. */
#ifndef PICKUP_H
#define PICKUP_H

#include <tamtypes.h>
#include <gsKit.h>
#include "player.h"


/* One item of a lot draw (src/event.c event_lot_roll): the item id (progress.h category | row), count, the get flag
 * its pickup sets (<= 0 none) */
typedef struct { u32 item; s32 flag; u16 num, wear; u8 rarity, pad[3]; } PickItem;  /* wear: InvItem's */
#define PICK_ITEMS 8  /* items per drop: one per row of a lot run (DSR's corpse lots have up to 4 rows) */

/* Boot: the shine set from menu.pak (shine.bin, freed here once its textures are up) */
void pickup_init(GSGLOBAL *gs, void *shine_blob, unsigned size);
/* Shine handles (src/fx.c fx_shine_*): -1 when the shine is off or every instance is in use */
int pickup_shine_add(const float pos[3]);
void pickup_shine_del(int h);
/* An item given by a pickup or an event (AwardItemLot): shown in the item get dialog */
void pickup_got(u32 item, int num);
/* The player picks something up (a treasure, a drop): the pickup anim, chest 1 the kneeling reach into one */
void pickup_anim(Player *p, int chest);
/* Enemy death (src/enemy.c, once per death): NpcParam npc's drop lot rolled, a drop at pos when it gave something */
void pickup_enemy_drop(s32 npc, const float pos[3]);
/* The player drops n of an item from the menu: it lies where they are half a second later */
void pickup_player_drop(u32 item, int n, int wear);
/* n items at the player's feet at once: what a full stack had no room for (event_lot_give) */
void pickup_leave(const PickItem *it, int n);
void pickup_rest(const PickItem *it, int n);  /* what did not fit: there once the pickup motion is over */
void pickup_clear(void);                      /* the map reloads: everything dropped is gone */
/* How far an item on the ground is picked up from, any direction (live DSR 2026-12-29, 0.025 m steps: from 1.400 m, not
 * from 1.425 m; the prompt shows from there too); its height ASSUMED within 2 m */
#define PICKUP_REACH 1.4f
/* Action button (src/event.c use_action): the oldest drop in reach taken; 1 if one was */
int pickup_action(Player *p);
/* What Cross does, as the prompt says (0 nothing) */
enum { ACT_STAIN = 1, ACT_OBJECT, ACT_TREASURE, ACT_EVENT, ACT_BONFIRE, ACT_DROP, ACT_OK };
int pickup_choice(void);
int pickup_can_act(const Player *p);  /* alive and free, or picking something up: when a prompt may show and be answered */
void pickup_ok(void);  /* the item get dialog's OK: it closes */
/* Triangle with more than one of these to choose from: the next one; 1 if it was that */
int pickup_toggle(void);
/* No prompt for t seconds (a box was just answered) */
void pickup_prompt_after(float t);
/* Once a frame: the pending drop, the dialog's screen (it stays until its OK) */
void pickup_update(float dt);
/* After the HUD: the item get dialog while it shows */
void pickup_draw(void);
/* The player the Pick up item prompt is checked for (main.c, once) */
void pickup_prompt_player(Player *p);
/* Tests ("pickup <cmd>"): drop NPC X Y Z (an enemy drop at a spot), droplot LOT X Y Z (a drop of any exported lot),
 * item ID N (a player's drop at their feet), expect drops N, expect shines N, expect dialog N (rows shown),
 * summary */
void pickup_test_cmd(const char *cmd);

typedef struct { int drops, shines, dialog_rows, taken, rolled; } PickupStats;
extern PickupStats pickup_stats;

#endif
