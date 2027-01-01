/* Enemy pathfinding on DSR's navmesh: the MSB navmesh parts near a block's enemies, exported after the placements in
 * enemies.bin (tools/export_enemies.py "NAV1": welded vertices, triangle neighbours, an x/z grid). A* over the
 * triangles, then from centroid to centroid, passing over those a straight walk over the mesh can skip (as DSR's). */
#ifndef NAV_H
#define NAV_H

#define NAV_BLOCKS 32  /* = ENEMY_BLOCKS (enemy.h) */

/* the NAV chunk of world block `block`'s enemies.bin (0 = the boot area; nav NULL: none): copies the navmesh into an
 * own block (the caller may free the blob). Returns the number of triangles (0: none, enemies walk straight). */
int nav_load(int block, const void *nav, unsigned size);
void nav_free(int block);
/* WORLD_NAV_LITE (world_i.h): the NAV chunk inside world block `block`'s enemies.bin as its lite set holds it, used in
 * place (no copy; the caller keeps the blob until nav_unbind). Returns the number of triangles (0: none). */
int nav_bind(int block, const void *nav, unsigned size);
void nav_unbind(int block);
/* Navmesh bytes held on the heap (RAM report; bound meshes are their lite set's) */
unsigned nav_bytes(void);

/* Triangle under p (x/z inside, surface within [-1.0, +2.0] m of p's height, the closest), -1 if none */
int nav_tri_at(int block, const float p[3]);
/* The block whose mesh p stands on (`hint` tried first), -1: none. A character keeps to the walkable space of every block there is */
int nav_here(int hint, const float p[3]);
/* A way over the navmesh: the triangles ahead, the next one last, and where it ends */
#define NAV_WAY 48
typedef struct {
    unsigned short tri[NAV_WAY];
    unsigned char blk[NAV_WAY];  /* each one's block: a way goes on in the next block's mesh */
    short n;            /* triangles left; 0: straight to `end` */
    unsigned char more; /* the way was longer: plan again when these are used up */
    float end[3];
} NavWay;
/* Plan the way from `from` to `to`. When `to` cannot be reached it leads to the reachable triangle closest to it. Returns 0 when
 * `from` is not on `block`'s navmesh (nav_here; then: walk straight), 1 when `to` was not reached (out of search nodes or not
 * connected), 2 when it was. */
int nav_plan(int block, const float from[3], const float to[3], NavWay *w);
/* out = where a character at p walks now: the next triangle's centroid, or the way's end (returns 0). One it has reached is taken
 * off for the next frame, with those after it that it can walk straight past. */
int nav_follow(const float p[3], float radius, float height, NavWay *w, float out[3]);
/* Is `at` near enough to p for a character of that size to have reached it? */
int nav_reached(const float p[3], const float at[3], float radius, float height);
/* nav_plan searches run this frame / in total (HUD, budget) */
extern int nav_searches, nav_searches_total;

#endif
