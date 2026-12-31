/* Map collision from the game's Havok collision meshes (tools/export_collision.py -> collision.bin): floor height,
 * capsule push-out with wall sliding, ray test for the camera. Standalone: no gsKit / render.h dependency.
 * Points are float[3] in map space (x, y up, z); a V3 can be passed as &v.x. */
#ifndef COLLISION_H
#define COLLISION_H

/* Triangle masks: bit n = MSB1 collision HitFilterID n (soulstruct CollisionHitFilter) */
#define COL_SOLID 0x1FFu              /* 0-8: solid to the player (8 = Normal) */
#define COL_WATER ((1u << 9) | (1u << 16))
#define COL_DEATH ((1u << 13) | (1u << 14) | (1u << 15)) /* death camera, lethal fall, kill plane */
/* DSR's map collision layers (FUN_1403E1FB0: an l* body's layer by HitFilterID; FrpgCollisionFilter's table, filled
 * by FUN_14029F2B0, run in an emulator): HitFilterIDs 0-8, 10 and 24-31 put l* on layers 27 / 28, which the camera's
 * casts (filter 0x24, layer 36) and the lock-on's sight ray (0x65, layer 37) both hit; 9 is layer 29, hit by the camera
 * only; 11-23 by neither. The camera stops at 9 too (soulstruct's "Water_A"; at Firelink h7000B2, 264 near-level
 * triangles over the whole map that only the camera meets: live DSR fc_wall300_up, the camera looking up stops on it
 * 0.5 m above the upper level's floor) */
#define COL_SIGHT (COL_SOLID | (1u << 10) | 0xFF000000u)
#define COL_CAMERA (COL_SIGHT | (1u << 9))
/* What blocks a character's proxy (px_update): FrpgCollisionFilter's rows for the player (layer 1) and the enemies (2,
 * and the big ones' 5; read live 2026-12-24) against the map layers of FUN_1403E1FB0: l* of 0-8, 10, 24-31 (27 / 28)
 * and of 22 (31) block every character; 11 and 19 (30: soulstruct's NPC-only walls, the h7500 models of most areas)
 * block the enemies, not the player; 9, 12-18, 20, 21, 23 (29, 32, 34, 39) and every h* copy (26) block none */
#define COL_CHAR_PLAYER (COL_SOLID | (1u << 10) | (1u << 22) | 0xFF000000u)
#define COL_CHAR_ENEMY (COL_CHAR_PLAYER | (1u << 11) | (1u << 19))

#define COL_WALKABLE_NY 0.7f /* normal.y at or above this is floor (about 45 degrees); below it is wall */

typedef struct {
    float y;               /* col_floor: surface height; col_ray: unused */
    float t;               /* col_ray: hit fraction along from -> to */
    float n[3];            /* unit triangle normal (facing up for floors, towards the ray origin for rays) */
    int tri;               /* triangle index (in its block's collision.bin) */
    int block;             /* world block (src/world.c) whose collision.bin holds tri; 0 = the boot area */
    unsigned char hit_filter, material; /* MSB HitFilterID; hkx subpart material (footstep sound / hit effect) */
} ColHit;

/* Load collision from collision.bin in memory (main.c loads it from the area pack; kept while the area is loaded);
 * NULL fails. Returns 1 on success. Allocates a 2-byte stamp per
 * triangle (~100 KB for Firelink). */
int col_init(const void *blob);
int col_tris(void);
/* World blocks (src/world.c): up to COL_BLOCKS collision.bin blobs in one world frame, all queried together.
 * col_init(blob) = col_load(0, blob); col_tris() = block 0's triangles */
#define COL_BLOCKS 32  /* = WORLD_MAX (world.h): block index = collision block */
int col_load(int block, const void *blob);
void col_unload(int block);
int col_block_tris(int block);
/* EMEVD "Activate Hit" (src/event.c): switch triangles [first, first + count) of a block off (0) or on again; queries
 * skip switched-off triangles (a bitmap of ntris / 8 bytes, allocated on the first switch-off). 0 = bad range. */
int col_tris_enable(int block, unsigned first, unsigned count, int on);
void col_tris_reset(void);  /* every triangle on again (an area load: event_reload) */
/* Collision tiles (src/coltile.c, tools/export_collision.py COL_TILE): a paged collision.bin keeps its index resident
 * and its pages (one tile's fragment data each) come and go. col_load_index loads the index alone (every page
 * absent); col_load still takes a whole file. col_pages: pages of a loaded block (0 none), tile = the tile size;
 * col_page_set: a page's data in memory (NULL: absent; the buffer stays the caller's). Queries skip the triangles of
 * absent pages. */
/* byte offset of the page table in a v2 file (head = its first 96 bytes): v 2 = CTP2 (after the patterns), 1 = CTP1 */
unsigned col_ptab_at(const void *head, int v);
int col_load_index(int block, const void *blob);
int col_pages(int block, float *tile);
void col_page_set(int block, int page, const void *data);
/* Wall contacts resolved by col_push_capsule since start (for the HUD / debugging) */
extern int col_contacts;

/* Highest triangle of `mask` under (x, z) whose surface lies in [y_bottom, y_top] (ray cast straight down from
 * y_top). Vertical triangles are ignored. Returns 1 and fills hit (may be NULL) when found. */
int col_floor(float x, float z, float y_top, float y_bottom, unsigned mask, ColHit *hit);
/* The ground under a sphere of radius r lowered straight down at (x, z), its bottom from y_top to y_bottom: hit->y is
 * where its bottom rests, hit->n the contact normal (from the touched point to the centre: a slope's own normal on a
 * face, tilted on an edge). The shape of the proxy's ground sweep (FUN_1402BCB00): a warped enemy's ground (enemy.c
 * enemy_floor) and a test spawn where the sweep would hold it (testscript.c); the characters' own is pxproxy.c's cast */
int col_sphere_floor(float x, float z, float y_top, float y_bottom, float r, unsigned mask, ColHit *hit);
/* col_floor in one world block's collision only (map.c: each block's draw groups follow its own part under the player) */
int col_floor_block(int block, float x, float z, float y_top, float y_bottom, unsigned mask, ColHit *hit);
/* The feet's own collision (TECH_DEBT char-23 / combat-15: DSR's foot placement reads h*, the capsule l*): a whole
 * collision.bin only foot placement reads (NULL: none). col_floor_feet is col_floor in that set where it covers (x, z)
 * (hit->block -1), col_floor elsewhere or without one */
int col_feet_load(const void *blob);
int col_floor_feet(float x, float z, float y_top, float y_bottom, unsigned mask, ColHit *hit);

/* Push a vertical capsule standing at feet `pos` out of non-floor triangles (normal.y < COL_WALKABLE_NY),
 * horizontally only, so the caller's move slides along walls. The capsule spans pos.y + step .. pos.y + height
 * (radius r, rounded ends): anything lower than `step` (stairs, kerbs) is left to col_floor.
 * Returns the number of contacts resolved (0 = was free). */
/* The normal.y below which col_push_capsule treats a triangle as wall (default COL_WALKABLE_NY). (The characters move
 * through their character proxies, pxproxy.c, with Havok's maxSlope.) */
extern float col_wall_ny;
int col_push_capsule(float pos[3], float r, float height, float step, unsigned mask);

/* Segment from -> to against triangles of `mask` (two-sided). Returns 1 with the nearest hit (hit->t in [0, 1]).
 * Camera: eye = from + (to - from) * max(0, t - margin / length). */
int col_ray(const float from[3], const float to[3], unsigned mask, ColHit *hit);

/* Every triangle of the loaded blocks that may touch box [lo, hi] (its cells overlap the box; a hit test must still
 * follow), with mask's hit filters and not switched off by an event: fn gets its vertices (as the block's format
 * decodes them), v1 number, block, hit filter and material; nonzero from fn stops the walk (returned). For the
 * character proxy's queries (pxproxy.c), which test every triangle themselves as Havok does. */
typedef struct {
    float a[3], b[3], c[3];
    int tri, block;
    unsigned char hit_filter, material;
} ColTri;
typedef int (*ColTriFn)(const ColTri *t, void *u);
int col_each_tri(const float lo[3], const float hi[3], unsigned mask, ColTriFn fn, void *u);
/* the proxy's candidate cache (lossless-collision): gather the triangles col_each_tri would visit for box G (kept in a
 * ring: returns a handle for col_cache_select, 0 if not cacheable); then col_cache_each(C) visits exactly
 * col_each_tri(C)'s triangles for any C inside the current gather's G (-1: not inside, walk the map) */
unsigned col_cache_gather(const float lo[3], const float hi[3], unsigned mask);
int col_cache_select(unsigned h);
extern unsigned col_cache_gathers, col_cache_lost, col_cache_bytes;  /* (diagnostics so far: gathers, kept entries found
                                                                     * expired, bytes kept) */
int col_cache_covers(const float lo[3], const float hi[3], unsigned mask);
int col_cache_each(const float lo[3], const float hi[3], unsigned mask, ColTriFn fn, void *u);
void col_cache_drop(void);
extern unsigned col_gen;  /* changes whenever the collision does (load, unload, triangle switches, pages) */

/* Player capsule (NpcParam hitRadius / hitHeight) and step limits used by the prototype */
#define COL_PLAYER_R 0.4f
#define COL_PLAYER_H 1.5f
/* The character proxy's ground sweep: a sphere of 0.8 x its lift sphere (DAT_1412B1A24; pxproxy.c PX_SWEEP_R) */
#define COL_SWEEP_K 0.8f

#endif
