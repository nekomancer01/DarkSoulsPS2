/* Effects: DSR FFX particle systems and effect lights of the area (fx.bin, tools/export_effects.py).
 * Billboard particles, moved and drawn on VU1 (near the camera: the EE), after the opaque passes (additive or alpha blended, Z tested,
 * no Z write); effect lights (bonfires) add to the character light. The map's static share of the same lights is
 * baked into map.bin by export_map.py. */
#ifndef FX_H
#define FX_H

#define FX_VERSION 3  /* fx.bin, shine.bin: export_effects.py FX_VERSION */

#include <gsKit.h>
#include "render.h"

/* fx.bin from the area pack: textures to VRAM. 0 = no effects (blob missing, bad, or VRAM full). */
int fx_init(GSGLOBAL *gs, const void *blob);
/* simulate: emitters within FX_RANGE of the eye emit (prewarmed on activation), particles move and age */
void fx_update(float dt, V3 eye);
/* queue this frame's particles as gsKit packets (call after the map / character VU1 chains are kicked) */
void fx_draw(void);
/* FX_VU1 builds: send fx_draw's VU1 particle chain (after the character chain; main.c, right before vu1_wait) */
void fx_kick(void);
/* add the effect lights near pos (bonfire flicker) to a character's ambient light (0x80 = 1.0 units) */
void fx_char_light(V3 pos, float amb[3]);
/* Polaris 2.2 (src/chrlight.c, once a frame): the lit effect lights, at most max, each with its world position, its
 * flicker colour now (fx_char_light's units) and its cubic falloff begin..end metres. Returns the count. */
typedef struct {
    float pos[3], rgb[3], begin, end;
} FxLightOut;
int fx_lights(FxLightOut *out, int max);
/* World blocks (src/world.c): at boot, block b's fx.bin tables (kept: the blob can be freed); fx_block_on(b, 1, blob)
 * when the block turns on uploads its textures from blob (its fx.bin again, read with the block), (b, 0, NULL) when
 * it turns off gives their VRAM back (its particles go). Only the blocks on hold VRAM (TECH_DEBT world-4). */
#define FX_SETS 32  /* = WORLD_MAX (world.h): set k = world block k */
int fx_block_load(GSGLOBAL *gs, int block, const void *blob, unsigned size);
void fx_block_on(int block, int on, const void *blob);
/* WORLD_FX_LITE (world_i.h): bytes of fx.bin before its first pixel / CLUT (the tables; 0: not an fx.bin v2);
 * fx_block_tables binds block b's tables in place from that head as its lite set holds it (the caller keeps the blob
 * until fx_block_drop; fx_block_on then hashes and uploads the textures from the whole file); fx_block_drop turns the
 * set off and frees what fx_block_tables allocated (a no-op for a set not bound). */
unsigned fx_head_bytes(const void *blob, unsigned size);
int fx_block_tables(int block, const void *head, unsigned size);
void fx_block_drop(int block);
/* Event-owned map SFX (MSB SFX with an entity id: fog walls): an instance stops emitting while its entity is on
 * drawgrp.c's hidden list (Delete Map SFX, src/event.c) and starts again (prewarmed) when it comes off (Spawn Map SFX).
 * fx_entity_particles: alive particles of entity id's instances (-1: no loaded instance has it); kill = 1 removes
 * them (Delete Map SFX with "root only" 0). */
int fx_entity_particles(int id, int kill);
/* Bonfire instances (export_effects.py BF_*) follow ev_bonfire_fire(entity): the fire of its kindle index, the light
 * while lit. fx_bonfire_burst(entity, n): one-shot n of that bonfire (0 ignite 90007) at dummy 100 */
void fx_bonfire_burst(int entity, int n);
/* The smoke of a rest and of a warp (90010), over the whole picture and under the HUD: 1 starts it, 0 ends it */
void fx_smoke(int on);
void fx_smoke_draw(float dt);

/* Treasure shine (src/pickup.c): menu.pak shine.bin as its own set, textures resident; fx_shine_add places one of
 * its instances of effect (0 white 99001, 1 gold 99046; a player's drop: 2 weapon, 3 armour, 4 ring, 5 goods) at pos and returns it (-1 all in use), fx_shine_del frees it
 * and its particles. The SHINE_ACTIVE nearest placed shines emit. */
int fx_shine_init(GSGLOBAL *gs, const void *blob, unsigned size);
int fx_shine_add(int effect, const float pos[3]);
void fx_shine_del(int h);
int fx_shine_count(void);

typedef struct {
    int particles;   /* alive */
    int active;      /* instances within range */
    int drawn;       /* particles drawn this frame */
    int batches;     /* GS packets */
    int vu1;         /* of drawn: on VU1 (FX_VU1) */
    int model;       /* of drawn: quads standing for FFX models (FX_MODEL) */
    int vu1_breaks[3];  /* VU1 batch ends: texture / mode / quad frame change, full, out of curve tables */
    int culled;      /* of the alive: skipped with their instance's bound off screen */
    float ms;        /* EE time of update + draw (smoothed) */
    float ms_draw;   /* of which fx_draw */
} FxStats;
extern FxStats fx_stats;

#endif
