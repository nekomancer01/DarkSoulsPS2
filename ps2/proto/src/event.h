/* DSR event scripts (EMEVD) at runtime: the bytecode of tools/export_emevd.py (events.bin per map / block, evcommon.bin
 * once) run as DSR runs them: event instances started by InitializeEvent with their own args (slot + arg bytes,
 * substituted into instructions as they run), condition groups (MAIN = 0, AND 1..7, OR -1..-7) evaluated every frame
 * while MAIN waits, compiled / uncompiled group tests, skip / end / restart, waits, rest behaviour, the event's own
 * flag (event id + slot) set when it ends. Wired to: flags.c (event flags, event values), MSB regions / entities of
 * the map, enemy.c (enable / kill / dead / HP), collision.c (hit parts on / off), object colliders (fog walls,
 * gates: their hkx box while the object is on), ObjActs (chests, levers: action button -> flag), treasures (item
 * lots -> getItemFlagId + inventory), player warps. Everything else is a logged stub (TECH_DEBT event-*). */
#ifndef EVENT_H
#define EVENT_H

#include "player.h"
#include "pickup.h"

#define EV_VERSION 6    /* events.bin: export_emevd.py VERSION */
#define EV_SETS 6       /* set 0 = common.emevd, 1.. = loaded maps (one per world block) */
#define EV_MAX_INST 768 /* event instances alive at once, all sets (common + 2 maps start ~610 at most) */

/* Once at boot, before the first map: common events (evcommon.bin, kept by the caller); starts common event 0 / 50 */
int event_init(const void *common_blob);
/* A map's events.bin (kept by the caller until event_block_off) for world block `block` (0 = the boot area from
 * main.c, others from world.c turn_on; its collision block for "Activate Hit"). Starts its events 50 and 0 (the
 * temporary flags are cleared at boot and on a rest, as in DSR, not here). NULL (a pack without events.bin) = no
 * events. event_block_off of a block that was never turned on does nothing. */
void event_block_on(int block, const void *blob);
/* World blocks of one map share its events (world.c): blob = the map's events.bin as one block read it (events, instrs,
 * substs, treasures, objacts, lots come from there), hdr = this block's own 96-byte header (kept by the caller), mid =
 * this block's entities .. colliders, read from its events.bin at file offset mid_off (its hit ranges differ) */
void event_block_on_split(int block, const void *blob, const void *hdr, const void *mid, unsigned mid_off);
void event_block_off(int block);
/* After a warp's synchronous load (world.c settle): run every instance that can run until it waits (event-14) */
void event_flush(void);
/* DSR's area load without the disc (bonfire.c map_reload): event_reload forgets everything events did, in every area,
 * but the flags that last; event_reload_end, after that frame's world_update, runs the constructors of the maps that are
 * on (nothing when a settle's event_flush did) */
void event_reload(void);
void event_reload_end(void);
/* Once a frame after the player / enemies / objects moved: action-button uses (ObjAct, treasure), then every running
 * instance until it waits. */
void event_update(Player *pl, float dt);
/* The action button went down this frame (pad Cross / test "ev action") */
void event_action(void);
/* ... and a menu took the press */
void event_action_cancel(void);
/* Push a vertical capsule (feet pos, radius r, height h) out of the enabled object colliders; 1 if it touched one */
int event_push_player(float pos[3], float r, float h);
/* Bonfire rest (src/ev_misc.c bonfires, A4 later): the temporary flags of every area are cleared, Restart-on-rest
 * events start over, End-on-rest ones stop */
void event_rest(void);
/* Position and yaw of an MSB entity of a loaded map (part, region, spawn point); 0 if none has that id */
int event_entity(s32 id, float pos[3], float *yaw);
int event_in_region(s32 id, V3 pos);  /* is somebody who stands there in the MSB region */
/* Test scripts ("ev <cmd>", testscript.c): flag ID 0|1, obj destroy|restore|enable|disable ID (breakables),
 * expect flag|obj|hit|treasure|objbroken ID V, expect x|y|z <|> V,
 * expect inv ITEM N | bonfires N | respawn SPAWNPOINT | value FIRST BITS V | region ENTITY X Y Z 0|1 (region-local point),
 * lot ID (award an item lot), rest, action, warp ENTITY, trace 0|1|2, summary. Prints "TEST ev ..." lines. */
void event_test_cmd(const char *cmd);
/* ItemLotParam lot `id` drawn as FUN_1403f5d90 (and the rows after it): up to max items into out, nothing given;
 * -1 when no loaded map exported the lot. event_lot_give: those to the inventory and the item get dialog, then their
 * get flags (AwardItemLot, treasures and drops all award this way). event_npc_lot: NpcParam npc's itemLotId_1 from a
 * loaded map's npc lot table, -1 none */
int event_lot_roll(s32 id, PickItem *out, int max);
int event_lot_give(PickItem *g, int n);
s32 event_npc_lot(s32 npc);
/* A treasure the action button would take from pp: 1 a corpse's, 2 a chest's, 0 none */
int event_treasure_near(const float pp[3]);
/* The prompt (Event_text id) of the object Cross would use: "Open", "Pull lever"; -1 none */
int event_objact_prompt(void);
/* HUD line: instances running / waiting, conditions fired, last fired event, stubs, action prompt, update time */
void event_status(char *buf, int n);

typedef struct {
    int running, waiting, fired, stubs, unsupported, ended, peak;
    int deferred;  /* frames that hit EV_BUDGET_US and left instances for the next frame */
    unsigned last_id, us, bytes;
    int prompt;  /* help message id of the action in reach (-1 none) */
} EventStats;
extern EventStats event_stats;

#endif
