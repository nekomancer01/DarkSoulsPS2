/* DSR draw groups (TECH_DEBT area-5): a map chunk is drawn only while the collision part under the player shares a
 * draw group with the chunk's MSB piece, so low-detail stand-ins never draw on top of the detailed pieces
 * (data: dg.bin from tools/drawgroups.py, written by the map.bin export). World blocks (src/world.c): one dg.bin per
 * map instance k (= block k), each following its own collision part under the player. */
#ifndef DRAWGRP_H
#define DRAWGRP_H

#include "collision.h"
#include "vmath.h"

#define DG_INST 32  /* >= MAP_INST */

/* blob: dg.bin of instance k (kept loaded); chunks: bump.bin's global chunk count it must cover, col_tris: that block's
 * collision.bin triangles. Returns 1 when the filter is on; without a matching blob every chunk stays shown.
 * dg_init(...) = dg_block_init(0, ...): the boot area (main.c). */
int dg_init(const void *blob, unsigned size, unsigned chunks, unsigned col_tris);
int dg_block_init(int k, const void *blob, unsigned size, unsigned chunks, unsigned col_tris);
/* Block k turned off: its set is forgotten (all shown when it comes back, until the player's floor in it is known) */
void dg_block_drop(int k);
/* Triangle of instance k's collision under the player (col_floor hit): its part's draw groups become k's shown set,
 * and with an area group (DG_SHARED) the shown set of every block of that group */
void dg_floor(int k, int tri);
/* DG_SEAM: block j's floor triangle tri (another map of the area group, just ahead) adds its groups to the next
 * dg_floor's shared mask (ORed with the floors added since the last clear); j < 0 clears it */
void dg_seam(int j, int tri);
/* the area group of instance k (dg.bin; 0 = none: k follows only its own floor) */
int dg_area(int k);
/* Streaming: dg_tick(frame) every frame; dg_stream_shown 1 when a floor of the last ~20 s (the union of their shared
 * masks) shows instance k's chunk (always 1 outside the shared area group); dg_stream_gen changes with that union */
void dg_tick(unsigned now);
void dg_step(void);  /* dg_tick with this frame's number (frame.c, once a frame) */
int dg_stream_shown(int k, unsigned chunk);
unsigned dg_stream_gen(void);
/* Chunk number in bump.bin's order (resident index, near chunks: flags >> 8): 1 = draw */
int dg_shown(int k, unsigned chunk);
/* changes whenever a dg_shown answer of any instance may change (map.c MAP_TWO_PASS: cached per-cell chunk lists) */
unsigned dg_gen(void);
/* Event-switched pieces / objects (TECH_DEBT event-5; dg.bin DGM3 keys their chunks by MSB entity id): (De)activate
 * Object and Activate Map Part (src/event.c) hide / show every chunk of entity id in every instance, also in blocks
 * that load later. Returns 1 if a loaded instance has chunks of that id. dg_entity_drawn: 1 drawn, 0 hidden, -1 no
 * chunk of that id loaded; dg_entity_hidden: id is on the hidden list (map SFX use the same list, src/fx.c). */
int dg_entity(int id, int on);
int dg_entity_drawn(int id);
int dg_entity_hidden(int id);
void dg_entities_reset(void);  /* none hidden (an area load: event_reload) */
/* Characters (src/enemy.c): the piece-mask index of instance k's enemy part at MSB position pos (enemies.bin's
 * floats), -1 = not found (always shown); dg_mask_shown: 1 while that set shares a group with k's current part */
int dg_char(int k, const float pos[3]);
int dg_mask_shown(int k, int mask);
/* DSR's rule for a piece of any map of the shared area group (DG_SHARED) by its draw groups themselves: 1 while they
 * share a group with the collision part under the player, or no part's groups are known yet (the far panorama,
 * mapblock.c mp_draw_far: pieces of blocks that are not loaded) */
int dg_groups_shown(const unsigned m[4]);
/* FNV-1a of what decides drawing and characters' activity (every instance's part in effect and shown pieces, the
 * shared and streaming masks): frame.c's trace records it, so a recording shows the draw-group state frame by frame */
unsigned dg_state_hash(void);
/* Once a frame (frame.c, after dg_step and the streamer's update): the collision part under the player's
 * feet sets the shown draw groups (dg_floor; DG_SEAM: another map of the area group ahead or in view adds its part's;
 * the blocks outside the floor's group follow their own floor). Returns the map instance of the floor (-1: no floor,
 * or one in no instance) and its hit in *hit (map_set_floor: the fog follows the same part). */
int dg_player(V3 feet, ColHit *hit);
/* The LockCamParamID 1 / 2 of the collision part dg_player last found under the player (MSB; -1 none, and without
 * dg.bin's CLCM): the follow camera's and the lock-on's row (cam_input.c, player.c) */
void dg_floor_lockcam(int ids[2]);
/* the place that part belongs to (a Place_name_ id, 1011 = Undead Parish), 0 on one at a place's edge (placename.c) */
int dg_floor_name(void);
/* the bonfire that is out while a hostile stands on this floor triangle of a collision block (0 none) */
int dg_tri_bonfire(int block, int tri);
/* instances k and j are blocks of one map (world.c world_map; no world: the one map) */
int dg_same_map(int j, int k);

#endif
