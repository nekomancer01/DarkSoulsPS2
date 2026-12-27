/* The player's move against the world: the ground, walls and slopes (constrain, with the navmesh fallback),
 * landing and respawn. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "player.h"
#include "shadow.h"
#include "mem.h"
#include "chrstat.h"
#include "testscript.h"
#include "progress.h"
#include "items.h"
#include "combat_data.h"
#include "enemy.h"
#include "esd.h"
#include "pack.h"
#include "player_data.h"
#include "model.h"
#include "map.h"
#include "collision.h"
#include "combat.h"
#include "save.h"
#include "bonfire.h"
#include "loading.h"
#include "sound.h"
#include "world.h"
#include "player_i.h"

/* Fallback without collision.bin: keep the player on the navmesh: follow its height; a move that leaves it slides
 * along the edge (x or z part alone), or is refused */
static void constrain_navmesh(Player *p, V3 old)
{
    float h;
    if (map_floor(p->pos.x, p->pos.z, old.y, &h)) {
        p->pos.y = h;
        return;
    }
    float dx = p->pos.x - old.x, dz = p->pos.z - old.z;
    int x_first = fabsf(dx) >= fabsf(dz);
    for (int k = 0; k < 2; k++) {
        int use_x = k == 0 ? x_first : !x_first;
        float nx = old.x + (use_x ? dx : 0), nz = old.z + (use_x ? 0 : dz);
        if (map_floor(nx, nz, old.y, &h)) {
            p->pos = v3(nx, h, nz);
            return;
        }
    }
    p->pos = old;
}

/* Airborne character proxy, FUN_1402bbe40: the velocity is clamped to |x|, |z| <= 6 (0x141A2AE54) and
 * -50 <= y <= 1 (0x141A2AE5C / 0x141A2AE58) m/s, then v += gravity * dt; gravity is the hkpWorldCinfo vector
 * (0, -9.8, 0) at 0x14130B1D0 (FUN_1402a36b0), its y scaled by the TAE gravity multiplier (proxy+0x1E4 <- ctx+0x448:
 * ChrActionFlag 27 Ignore Gravity, ChrActionGradient output 27, FUN_1403410f0) */
#define GRAVITY 9.8f
#define AIR_XZ_MAX 6.0f
#define AIR_UP_MAX 1.0f
#define AIR_DOWN_MAX 50.0f

/* Landing tiers come from the ESD (f224 fall height, f263 equip load); lethal from 20 m through the damage rate */
/* HitFilterID 14 lethal fall, 15 kill plane, 20/23 level exit (the planes under the cliffs: falling out of the map) */
#define COL_LETHAL ((1u << 14) | (1u << 15) | (1u << 20) | (1u << 23))
#define FALL_OUT_Y -250.0f /* below Firelink's lowest collision (-200): fell out of the map */
/* PROVISIONAL step easing (the proxy's step handling is not decoded): time constant and largest lag behind the floor */
#define STEP_EASE 0.04f
#define STEP_LAG 0.12f

int respawn_src;  /* this death's respawn point is a streaming source (world_source) */
void respawn(Player *p)
{
    int died = p->hp < 0;
    respawn_src = 0;
    world_source_off(WSRC_RESPAWN);  /* (the player stands there now: the player's source) */
    if (died) {
        loading_hold();    /* DSR reloads the map behind its loading screen (src/loading.c); a far respawn point's
                            * blocks load under it this frame (world.c settle) */
        save_request();    /* DSR autosaves on death; the next save_tick writes the respawn spot, full HP, deaths + 1 */
        bonfire_death(p);  /* bloodstain with the souls / humanity held */
    }
    p->deaths += died;  /* HUD: deaths so far (kill-plane respawns keep HP and do not count) */
    V3 at = p->pos;
    if (!died || !bonfire_spawn(&p->pos, &p->yaw))  /* a death: the respawn point (last bonfire) */
        map_spawn(&p->pos, &p->yaw);
    /* EE log (play-test reports): deaths and falls out of the world, where, and where the player comes back */
    printf("player: %s at %.1f %.1f %.1f block %d, back at %.1f %.1f %.1f; deaths %d\n",
           died ? "died" : "fell out of the world (kill plane)", at.x, at.y, at.z, world_current(), p->pos.x, p->pos.y,
           p->pos.z, (int)p->deaths);
    p->hp = p->hp_max;
    p->state = ST_IDLE;
    p->airborne = 0;
    p->vel = v3(0, 0, 0);
    p->slide = v3(0, 0, 0);
    p->floor_n[0] = p->floor_n[1] = p->floor_n[2] = 0;
    player_esd_reset(p);  /* both ESD groups back to their start states, no pending requests */
    if (died)
        bonfire_revive(p);  /* Estus, enemies, events as a rest */
}

/* Touchdown after a fall of fall_y0 - y metres */
static void land(Player *p, float y)
{
    float h = p->fall_y0 - y;
    p->airborne = 0;
    p->vel = v3(0, 0, 0);
    p->land_h = h;  /* ESD f224 after the landing */
    if (p->state == ST_DEAD)
        return;  /* ESD group 0 state 58 sees f201 (on ground) and plays the impact 6067 (state 59) */
    /* fall damage = max HP x the exe's rate (combat_fall_rate: 0 under 5 m, (h / 20)^2 x equip-weight factor, 1 from
     * 20 m); ASSUMED: the rate scales max HP (the vtable+0x2A8 caller sits in the obfuscated .text) */
    int dmg = (int)(p->hp_max * combat_fall_rate(h));
    p->last_fall_damage = dmg;
    if (dmg > 0) {
        p->hp -= dmg;
        if (p->hp <= 0)
            p->hp = -1;  /* HP below 0 */
    }
    /* the landing animation is the ESD's (group 0 states 14 / 15 on f201): 31 / 32 / 33 = 1750 / 1755 / 1760 by f224
     * (fall height) and f263 (equip load), 97 = 6070 when f224 >= 20 or HP < 0, 99 = 6073 when HP < 0 under 10 m */
    if (p->state == ST_FALL || p->state == ST_LAND)
        p->state = ST_IDLE;
}

/* PLAYER_RIM (2026-11-16; before it the centre point alone): the player's floor is what the
 * proxy's capsule rests on, not only the triangle under its axis. A wall triangle is no floor (the Burg stairs walkway
 * below the second bonfire: the walkway's side face, normal y 0.02, read as a floor 0.4 m below the stone and the
 * walkway 0.2 m above it, with a 0.25-0.35 m strip of nothing between them; the player stepped down the face, went
 * airborne and fell to the kill plane in about half the iso_burg_taurus runs, TECH_DEBT collision-11). When the
 * centre has no walkable floor, points around it carry the capsule: the highest walkable floor at RIM_R. */
/* PLAYER_PROXY (replaced the estimates used until 2026-11-16: step up 0.6, down 1.2, walls below 45 deg, rim 0.2 m,
 * no slide): the ground handling of DSR's character proxy (ChrProxy, exe):
 * - ChrProxy ctor (thunk 0x1402BA730 -> 0x142276EBB) sets +0xE0 0.8, +0xE4 0.31, +0xE8 0.8. FUN_1402BC650 lifts the
 *   capsule by +0xE4 (+0xE8 while +0x6C is set: not seen for the player, not modelled) before hkpCharacterProxy::
 *   integrate. The lifted capsule's rounded bottom rides over an edge while the contact normal stays within maxSlope
 *   (below): an edge up to lift + r (1 - cos 60) = 0.31 + 0.2 = 0.51 m above the feet is climbed (DERIVED from the
 *   lift, the capsule radius and maxSlope; Havok's proxy solver itself is not re-implemented), a taller one is a wall.
 *   The Burg's Taurus-tower stairs have 0.35 m risers: a plain 0.31 m limit stops the walker there.
 * - FUN_1402BCB00 (after integrate) sweeps a sphere of radius 0.8 x the capsule radius (+0x228 x DAT_1412B1A24) down
 *   from the lifted feet; the proxy is on the ground when the hit lies within lift + capsule radius below the lifted
 *   feet: a step down of up to the capsule radius (0.4 m) is followed, a deeper one is a fall. The sphere is what
 *   carries the capsule over small gaps (RIM_R).
 * - hkpCharacterProxyCinfo maxSlope = 1.0472 rad (60 deg; DAT_14130D8C4 stored at cinfo +0x78 before the
 *   hkpCharacterProxy ctor FUN_140A78890 at 0x1402BAC87): steeper surfaces are walls to the proxy.
 * - FUN_1402BCB00 / FUN_1402BD040: ground steeper than 35 deg (DAT_141A2AE50, cosine compare; cinfo byte +0x34 = 1)
 *   sets +0x33, and FUN_1402BBE40 then slides the character: +0x120 += g - (g.n) n with g = (0, -0.5, 0)
 *   (DAT_141A2AE48), clamped to |x|, |z| <= 35, |y| <= 60 m/s; on other frames +0x120 *= 0.65 (DAT_141A2AE4C) and is
 *   zeroed below 0.005 squared (DAT_14130AD10). +0x120 adds to the move's velocity. These are per proxy update:
 *   ASSUMED 60 updates a second (DSR's frame rate), scaled by dt here. Flags +0xEC / +0xED (no slide) are not decoded. */
#define PROXY_LIFT 0.31f
#define PROXY_STEP_UP (PROXY_LIFT + COL_PLAYER_R * (1 - PROXY_WALL_NY))
#define PROXY_STEP_DOWN COL_PLAYER_R
#define RIM_R (COL_PLAYER_R * 0.8f)
#define PROXY_WALL_NY 0.5f      /* cos(maxSlope 60 deg) */
#define FLOOR_NY 0.5f
#define SLIDE_NY 0.81915204f    /* cos 35 deg */
#define SLIDE_G 0.5f
#define SLIDE_DECAY 0.65f
#define SLIDE_STOP2 0.005f
#define SLIDE_XZ_MAX 35.0f
#define SLIDE_Y_MAX 60.0f
#define PROXY_HZ 60.0f

static int player_floor(float x, float z, float y_top, float y_bottom, ColHit *hit)
{
    ColHit h;
    int ok = col_floor(x, z, y_top, y_bottom, COL_SOLID, &h);
    if (ok && h.n[1] >= FLOOR_NY) {
        if (ok && hit)
            *hit = h;
        return ok;
    }
    static const float dir[8][2] = {{1, 0}, {0.7071f, 0.7071f}, {0, 1}, {-0.7071f, 0.7071f},
                                    {-1, 0}, {-0.7071f, -0.7071f}, {0, -1}, {0.7071f, -0.7071f}};
    ColHit r, best;
    int found = 0;
    for (int k = 0; k < 16; k++) {
        float rr = k < 8 ? RIM_R * 0.5f : RIM_R;  /* the sphere meets nearer edges first */
        if (col_floor(x + dir[k & 7][0] * rr, z + dir[k & 7][1] * rr, y_top, y_bottom, COL_SOLID, &r) &&
            r.n[1] >= FLOOR_NY && (!found || r.y > best.y))
            best = r, found = 1;
    }
    if (found) {
        if (hit)
            *hit = best;
        return 1;
    }
    if (ok && hit)  /* only steep faces around: as before */
        *hit = h;
    return ok;
}

/* Resolve this frame's move against the map collision (collision.c), like the character proxy: on the ground the
 * capsule slides along walls and the feet follow the floor within the step limits; without a floor the player is
 * airborne: x/z keep the take-off velocity (a jump's root motion while it plays), y follows gravity, and the first
 * floor crossed is the landing. Crossing a lethal-fall / kill plane, or dropping out of the map, respawns. */
/* PROXY_SLIDE: one frame of ChrProxy+0x120 from last frame's floor normal (0 0 0 = airborne), see PLAYER_PROXY */
static void proxy_slide(Player *p, float dt)
{
    float k = dt * PROXY_HZ, *n = p->floor_n;
    if (n[1] > 0 && n[1] < SLIDE_NY && p->state != ST_DEAD) {
        float gn = -SLIDE_G * n[1];  /* g . n */
        p->slide.x = clampf(p->slide.x + (0 - gn * n[0]) * k, -SLIDE_XZ_MAX, SLIDE_XZ_MAX);
        p->slide.y = clampf(p->slide.y + (-SLIDE_G - gn * n[1]) * k, -SLIDE_Y_MAX, SLIDE_Y_MAX);
        p->slide.z = clampf(p->slide.z + (0 - gn * n[2]) * k, -SLIDE_XZ_MAX, SLIDE_XZ_MAX);
    } else if (p->slide.x != 0 || p->slide.y != 0 || p->slide.z != 0) {
        float f = powf(SLIDE_DECAY, k);
        p->slide = v3(p->slide.x * f, p->slide.y * f, p->slide.z * f);
        if (p->slide.x * p->slide.x + p->slide.y * p->slide.y + p->slide.z * p->slide.z < SLIDE_STOP2)
            p->slide = v3(0, 0, 0);
    }
}

/* Resolve this frame's move against the map collision (collision.c), like the character proxy: on the ground the
 * capsule slides along walls and the feet follow the floor within the step limits; without a floor the player is
 * airborne: x/z keep the take-off velocity (a jump's root motion while it plays), y follows gravity, and the first
 * floor crossed is the landing. Crossing a lethal-fall / kill plane, or dropping out of the map, respawns. */
/* SLIDE_SUPPORT (default on; 0 = the one triangle under the feet): the floor normal the slide reads is the mean of
 * the walkable surface under the capsule, as Havok's proxy takes its support from every contact of its shape
 * (hkpCharacterProxy::checkSupport averages the contact normals), not the one collision triangle under its centre.
 * Bumpy ground of small facets steeper than 35 deg among flatter ones (the grass slope below Firelink's aqueduct)
 * slid the player at each facet: "this spot is very slippery" (Ame's report 2026-11-17 21:31, t 71.9). Samples: the
 * centre and 8 points at SUPPORT_R within the step window (ASSUMED) */
#ifndef SLIDE_SUPPORT
#define SLIDE_SUPPORT 1
#endif
#define SUPPORT_R (COL_PLAYER_R * 0.8f)
static void support_normal(Player *p, const float pos[3], const ColHit *hit)
{
    memcpy(p->floor_n, hit->n, sizeof p->floor_n);
    if (!SLIDE_SUPPORT || hit->n[1] >= SLIDE_NY)
        return;  /* (only a steep centre can slide: the mean is asked only then) */
    static const float dir[8][2] = {{1, 0}, {0.7071f, 0.7071f}, {0, 1}, {-0.7071f, 0.7071f},
                                    {-1, 0}, {-0.7071f, -0.7071f}, {0, -1}, {0.7071f, -0.7071f}};
    float n[3] = {hit->n[0], hit->n[1], hit->n[2]};
    for (int k = 0; k < 8; k++) {
        ColHit r;
        if (col_floor(pos[0] + dir[k][0] * SUPPORT_R, pos[2] + dir[k][1] * SUPPORT_R, hit->y + PROXY_STEP_UP,
                      hit->y - PROXY_STEP_DOWN, COL_SOLID, &r) && r.n[1] >= PROXY_WALL_NY)
            n[0] += r.n[0], n[1] += r.n[1], n[2] += r.n[2];
    }
    float l = sqrtf(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
    if (l > 1e-6f)
        p->floor_n[0] = n[0] / l, p->floor_n[1] = n[1] / l, p->floor_n[2] = n[2] / l;
}

void constrain(Player *p, V3 old)
{
    if (!col_tris()) {
        constrain_navmesh(p, old);
        return;
    }
    float pos[3] = {old.x, old.y, old.z}, dt = p->frame_dt;
    float dx = p->pos.x - old.x, dz = p->pos.z - old.z;
    ColHit hit;
    proxy_slide(p, dt);  /* every update (FUN_1402BBE40); airborne the floor normal is 0 and it decays */
    if (p->airborne && p->state != ST_JUMP)
        dx = p->vel.x * dt, dz = p->vel.z * dt;
    else if (!p->airborne)
        dx += p->slide.x * dt, dz += p->slide.z * dt;
    if (!p->airborne && p->state != ST_DEAD) {  /* heavy enemies push back (enemy.c CHR_PUSH_WEIGHT), through the walls test */
        float px = clampf(enemy_player_push[0], -0.25f, 0.25f), pz = clampf(enemy_player_push[1], -0.25f, 0.25f);
        dx += px, dz += pz;
    }
    enemy_player_push[0] = enemy_player_push[1] = 0;
    float wall = col_wall_ny;
    col_wall_ny = PROXY_WALL_NY;
    col_ride = 1;  /* edges under the capsule within maxSlope are ridden over (the spiral stairs of the
                               * Taurus tower: risers of the steps beside the walker pushed it back) */
    col_move(pos, dx, dz, COL_PLAYER_R, COL_PLAYER_H, PROXY_STEP_UP, COL_SOLID);
    col_wall_ny = wall;
    col_ride = 0;
    if (!p->airborne) {
        if (player_floor(pos[0], pos[2], pos[1] + PROXY_STEP_UP, pos[1] - PROXY_STEP_DOWN, &hit)) {
            /* ease the feet onto each step instead of snapping (the Havok proxy moves over steps over several
             * frames); the lag stays under STEP_LAG so the step window above still finds the floor */
            float y = old.y + (hit.y - old.y) * (1 - expf(-dt / STEP_EASE));
            p->pos = v3(pos[0], clampf(y, hit.y - STEP_LAG, hit.y + STEP_LAG), pos[2]);
            support_normal(p, pos, &hit);
            return;
        }
        if (world_hold(pos)) {  /* the floor ahead is a world block still loading (src/world.c): wait at its edge */
            p->pos = old;
            return;
        }
        p->airborne = 1;
        p->fall_y0 = old.y;
        p->vel = v3(clampf(dx / dt, -AIR_XZ_MAX, AIR_XZ_MAX), 0, clampf(dz / dt, -AIR_XZ_MAX, AIR_XZ_MAX));
    } else if (p->state == ST_JUMP) {
        p->vel.x = clampf(dx / dt, -AIR_XZ_MAX, AIR_XZ_MAX);
        p->vel.z = clampf(dz / dt, -AIR_XZ_MAX, AIR_XZ_MAX);
    }
    p->floor_n[0] = p->floor_n[1] = p->floor_n[2] = 0;
    float vy0 = p->vel.y;
    p->vel.y = clampf(p->vel.y - GRAVITY * gravity_scale(p) * dt, -AIR_DOWN_MAX, AIR_UP_MAX);
    float y = pos[1] + p->vel.y * dt;
    if (col_floor(pos[0], pos[2], pos[1], y, COL_LETHAL, 0) || y < FALL_OUT_Y) {
        respawn(p);
        return;
    }
    /* landed: the highest floor between the last height (plus a step, for slopes) and the new one. The fall itself
     * (1550 / 1500) is the ESD's: group 0 enters state 14 on f200 (airborne without Disable Fall Motion); a fall of
     * 20 m or more lands as state 97 (lethal) through f224, and the damage applied here */
    if (player_floor(pos[0], pos[2], pos[1] + PROXY_STEP_UP, y, &hit)) {
        y = hit.y;
        land(p, y);
        memcpy(p->floor_n, hit.n, sizeof p->floor_n);
    } else {
        float feet[3] = {pos[0], y, pos[2]};
        if (world_hold(feet)) {  /* falling into a world block still loading: hang until its collision is on */
            p->pos = old;
            p->vel.y = vy0;
            return;
        }
    }
    p->pos = v3(pos[0], y, pos[2]);
}
