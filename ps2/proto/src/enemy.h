/* Enemies: MSB enemy parts of the area (enemies.bin) with their character packs (data/c####.pak: model.bin +
 * chr.bin from tools/export_chr.py), the shared enemy ESD (enemyCommon.esd, data/common.pak), DSR's Lua AI on the
 * lua0 VM (ai.c), locomotion + root motion over the map collision, and attack hit tests against the player. */
#ifndef ENEMY_H
#define ENEMY_H

#include <gsKit.h>
#include "player.h"

#define MAX_ENEMIES 128  /* slots of the blocks on (64 ran full with the Burg, Parish and Depths blocks on, 2026-11-15) */
#define ENEMY_REC 40  /* enemies.bin placement record (tools/export_enemies.py) */

/* Spawn every placement whose character pack exists (enemies.bin from the area pack, kept by the caller); loads the
 * character packs, enemyCommon's ESD and the AI scripts (aiCommon from common.pak + the area's map_lua, both lua0
 * packs; map_lua may be freed afterwards), uploads textures. Returns the number spawned. */
int enemy_init(GSGLOBAL *gs, const void *placements, unsigned placements_size, const void *map_lua, int map_lua_size);
/* World blocks (src/world.c): at boot, block b's enemies.bin + map Lua (character packs from PACK_ROOT dir/) (types loaded and stripped, placements kept,
 * Lua run into the shared VM); enemy_block_add places them when the block turns on (before event_block_on), _remove
 * takes them out when it turns off (slots reused; an index is valid while its block is on) */
#define ENEMY_BLOCKS 32  /* = WORLD_MAX (world.h) */
int enemy_block_types(GSGLOBAL *gs, int block, const char *dir, const void *placements, unsigned placements_size,
                      const void *map_lua, int map_lua_size);
void enemy_block_add(int block);
/* WORLD_NAV_LITE (world_i.h): block `block`'s navmesh comes with its lite set: enemy_block_types (at boot) skips its
 * copy, and enemy_block_nav binds the NAV chunk of the block's enemies.bin in place when the block turns on (the blob
 * stays the lite set's; nav_unbind when it turns off). Returns the navmesh's triangles (0: none). */
void enemy_nav_with_block(int block);
int enemy_block_nav(int block, const void *enm, unsigned enm_size);
/* WORLD_CHR_LITE (world_i.h): block `block`'s placements and enemy types from its enemies.bin as its lite set holds it,
 * at turn-on before enemy_block_add (no reads now: a new type's chr.bin head is read in the background and its
 * placements wait for it); enemy_block_untypes, after enemy_block_remove, lets them go (a type no on block places any
 * more is freed once its model is out). Its c0000 NPCs are kept the first time only (npc.c). */
int enemy_block_types_lite(int block, const char *dir, const void *enm, unsigned enm_size);
/* a block's map logic (ai.lua0) into the one VM, as enemy_block_types does (a no-op without enemies) */
void enemy_block_lua(const void *map_lua, int map_lua_size);
/* world-46 (WORLD_AI_UNLOAD): a block's map AI (its lite set's ai.lua0) counted into the VM at its turn-on (on 1; the
 * blob may go afterwards: its chunks are listed) and out at its turn-off (0; map_lua unused); returns 1 while it holds
 * chunks */
int enemy_block_ai(int block, const void *map_lua, int map_lua_size, int on);
void enemy_block_untypes(int block);
void enemy_block_remove(int block);
/* Bonfire rest / death: every placed enemy back at its placement, alive, AI from the start (event state kept) */
void enemy_respawn(void);
/* Type streaming: model.bin reads, VRAM texture uploads (PATH3) and near-cell arena allocations. main.c calls it
 * before the map chain is kicked: mapstream_alloc may drop cells, and a PATH3 upload must not interleave with the
 * map chain's PATH2 CLUT loads (shared BITBLTBUF / TRXDIR) */
void enemy_stream(const Player *pl);
/* 1 when no type load is in flight and no type near enough to load waits for one (with room for it): the Lab steps
 * enemy_stream until this holds, so a type never arrives late there (read only) */
int enemy_stream_settled(void);
int enemy_near_loaded(V3 p, float r);  /* every character placed within r m of p that can be there is loaded */
/* Trace rows (frame.c option record's NAME.enemies, the Lab's replay): a line per placed enemy whose type is loaded,
 * "FRAME ENTITY X Y Z YAW ESD0/ESD1 AI ACT HP OMIT DG HX HZ" (ESD: current state per group; AI: perception state; ACT:
 * action anim, -1 none; OMIT: omission level; DG: 1 when its draw group is shown; HX HZ: its placement, which keys
 * characters without an entity id). Returns the bytes written to buf. */
int enemy_trace_lines(char *buf, int cap, unsigned frame);
/* "FRAME T NAME@DIR..." : the types loaded this frame (the same file; a replay loads only these: enemy_load_gate) */
int enemy_trace_types(char *buf, int cap, unsigned frame);
/* NULL on the console. The Lab's replay sets it: a type is resident exactly on the frames the recording had it loaded
 * (it loads then and unloads when the recording's did), in place of the distance and RAM room rules (the console's
 * loads also wait for RAM, STREAM_RAM_FLOOR, which the host's heap never runs short of, and arrive over frames) */
extern int (*enemy_load_gate)(const char *key);  /* key: "c2540@m10_01_00_00_w/" */
/* Perception, AI, ESD, animation, movement and hits for every enemy near the player (runs while VU1 draws the map) */
void enemy_update(Player *pl, float dt);
/* Skin + draw the visible enemies into the current VU1 chain (after vu1_begin, like player_draw) */
void enemy_draw(void);
/* HUD line: nearest enemy's state, HP and what the hit tests did */
void enemy_status(char *buf, int n);

/* Position, capsule height and facing of placement `index` (test camera, ENEMY_VIEW); 0 if no such placement */
int enemy_view(int index, V3 *pos, float *height, float *yaw);
/* EE RAM free (sbrk headroom + malloc free list), for the HUD / load messages */
unsigned enemy_ram_free(void);
/* EMEVD (src/event.c), by MSB entity id: placement index (-1 = not in the roster) with position, dead, HP ratio and
 * whether it is updated (enabled and near); enable / disable (not updated, drawn or hit) per cause bit (1 enable
 * state, 2 backread removed: off while either is set), kill (HP 0, death anim) */
int enemy_entity(int entity, V3 *pos, int *dead, float *hp_ratio, int *active);  /* c0000 stand-ins (npc.c) too */
/* a living (or still dying), enabled hostile stands on a floor part that names this bonfire (MSB DisableBonfireEntityID; the part it last
 * stood on counts in the air: ASSUMED) */
int enemy_at_bonfire(int bonfire);
int enemy_entity_enable(int entity, int on, int bit);
float enemy_entity_anim_length(int entity, int anim);
int enemy_entity_msg(int entity, int msg);  /* EMEVD 4[08] */
int enemy_entity_warp(int entity, const float pos[3], float yaw);  /* EMEVD 2004[41] on a character */  /* s, 0 = not placed / the anim is not in its chr.bin */
int enemy_entity_kill(int entity, int award);
int enemy_kill_near(V3 p, float r);  /* test hook: enemies within r die (ragdoll tests) */
int enemy_set_hp_near(V3 p, float r, int hp);  /* test hook: enemies within r get hp (damage tests) */
int enemy_req_near(V3 p, float r, int anim, int ask);  /* test hook (chrreq, chris) */
int enemy_think_near(V3 p, float r, unsigned sa, unsigned sb, int away);  /* test hook (chrai) */
int enemy_act_near(V3 p, float r, int anim);   /* test hook (chract): the nearest within r starts action anim now */
int enemy_warp_near(const float at[3], const float to[3], int set_yaw, float yaw, int fall);  /* chrwarp / chrdrop */
/* A hit of hp from the player (test scripts: "ev chr ID damage HP"); 1 if it has such a character */
int enemy_entity_damage(int entity, int hp);
struct CombatChr *enemy_entity_chr(int entity);  /* the first placed one (c0000 stand-ins too), NULL none */
/* ev_chr.c: its record for that entity was created (placed characters read it from then on) */
struct EvChr;
void enemy_entity_bind(int entity, struct EvChr *c);
/* Totals for the HUD: enemies updated / drawn this frame */
extern int enemy_active, enemy_drawn;
/* test scripts' "ai 0": every character's logic off, as DSR's debug flag ChrDbg AllNoUpdateAI (they stand where they
 * are, their ESD still runs): a still lock-on target for the comparison takes */
extern int enemy_ai_all_off;
void enemy_ai_all(int on);  /* every logic on or off, chrai's one too */
/* the enemies' capsules for the player's proxy (px_chars): the ones alive in combat range, where they stand (DSR
 * updates them before the player, which sees this frame's places: the port's player runs first and sees the last
 * frame's, enemy-29) */
#include "pxproxy.h"
int enemy_px_chars(PxChar *out, int max);
int enemy_px_bodies(const PxBody **out);  /* the big creatures' ragdoll bodies the proxies see (px_bodies) */

/* combat_throw_hook: start the enemy side of a player backstab / riposte (ThrowParam), see enemy.c */
#include "combat.h"
int enemy_nearest_live(const float pos[3], V3 *at, float *yaw);  /* test scripts */
int enemy_throw_try(const float pos[3], float yaw, ThrowStart *out);

#endif
