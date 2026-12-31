/* The player's move against the world: DSR's character proxy (pxproxy.c) per 60 Hz step, the navmesh fallback,
 * landing and respawn (notes/MOVEMENT.md, "The character proxy"). */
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
#include "bullet.h"
#include "speffect.h"
/* The frame's move goes through DSR's character proxy (pxproxy.c: the lift and its headroom cast, Havok's integrate
 * with its manifold, contact planes and simplex solver, the anti-tunnel cast, the ground sweep), one proxy update per
 * DSR frame (60 Hz: two per 30 Hz frame, the move split evenly). Fed DSR's own recorded proxy inputs, it gives a
 * reference model's feet to under 0.4 mm per update in 25 of 26 recordings on the port's collision grid (the model
 * follows DSR's recorded proxy, LIVE; off the grid, where DSR's float vertices decide an edge, a walk-off can come a
 * frame earlier or later: TECH_DEBT collision-16).
 * notes/MOVEMENT.md has the whole system and its evidence. */
#include "pxproxy.h"
#include "menu.h"
#include "player_i.h"

/* Landing tiers come from the ESD (f224 fall height, f263 equip load); lethal from 20 m through the damage rate */
/* HitFilterID 14 lethal fall, 15 kill plane, 20/23 level exit (the planes under the cliffs: falling out of the map) */
#define COL_LETHAL ((1u << 14) | (1u << 15) | (1u << 20) | (1u << 23))
#define FALL_OUT_Y -250.0f /* below Firelink's lowest collision (-200): fell out of the map */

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

int respawn_src;  /* this death's respawn point is a streaming source (world_source) */

void player_stand(Player *p)
{
    cam_snap();  /* (a spawn, a respawn: the camera starts behind the player, as DSR's after a load) */
    p->state = ST_IDLE;
    p->airborne = 0;
    p->vel = v3(0, 0, 0);
    p->slide = v3(0, 0, 0);
    p->floor_n[0] = p->floor_n[1] = p->floor_n[2] = 0;
    /* the locomotion standing afresh: no clips fading, no turn or its lag, no request pending */
    p->nlb = 0, p->lb_act = -1, p->yaw_lag = 0, p->lag_fast = 0, p->quick_turn = 0, p->turning = 0;
    p->loco_pending = 0, p->loco_cut = 0, p->cam_prev_ok = 0, p->dash_t = 0, p->gait = p->gait_prev = -1;
    /* no guard raised, hit stop, lock-on, throw or knockback carried to the new spot */
    p->switch_want[HAND_R] = p->switch_want[HAND_L] = 0;
    p->ovl_anim = p->motion_mode = -1, p->guarding = 0, p->hitstop = 0, p->speed = 0, p->throw_cc = 0;
    p->lock = p->lock_keep = 0, p->lock_rel = 0;
    p->strafe_cls = -1, p->strafe_a = 0, p->twist = p->twist_to = 0, p->twist_on = 0, p->lock_ref_on = 0;
    combat_player()->knock_v = 0;
    p->roll_yaw_set = 0, p->stamina_due = 0, p->sync_b = -1, p->sync_w = 0, p->sync_rate = 1;
    /* a Circle press from before the stand does nothing here: no armed backstep, roll or jump (a held Circle still
     * dashes) */
    p->step_armed = 0, p->step_fired = 1, p->jump_window = 0;
    p->stand_stop = 0, p->stand_serial++;  /* the standing pose is the idle (not a stop's a00 804), drawn afresh */
    player_esd_reset(p);  /* both ESD groups back to their start states, no pending requests */
}

void respawn(Player *p)
{
    int died = p->hp < 0;
    respawn_src = 0;
    world_source_off(WSRC_RESPAWN);  /* (the player stands there now: the player's source) */
    if (died) {
        loading_hold();    /* DSR reloads the map behind its loading screen (src/loading.c); a far respawn point's
                            * blocks load under it this frame (world.c settle) */
        save_request();    /* DSR autosaves on death; the next save_tick writes the respawn spot, full HP, deaths + 1 */
        combat_player_death();
        if (!combat_death_kept())
            bonfire_death(p);  /* bloodstain with the souls / humanity held */
        bullet_clear();    /* the map reloads: no bullet flies on */
        menu_loaded();     /* nor does anything lie on the ground any more */
    }
    p->deaths += died;  /* HUD: deaths so far (kill-plane respawns keep HP and do not count) */
    V3 at = p->pos;
    if (!died || !bonfire_spawn(&p->pos, &p->yaw))  /* a death: the respawn point (last bonfire) */
        map_spawn(&p->pos, &p->yaw);
    /* EE log (play-test reports): deaths and falls out of the world, where, and where the player comes back */
    printf("player: %s at %.1f %.1f %.1f block %d, back at %.1f %.1f %.1f; deaths %d\n",
           died ? "died" : "fell out of the world (kill plane)", at.x, at.y, at.z, world_current(), p->pos.x, p->pos.y,
           p->pos.z, (int)p->deaths);
    if (died)
        combat_player_respawn(p);
    player_stand(p);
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
     * 20 m); ASSUMED (TECH_DEBT combat-1): the rate scales max HP (the vtable+0x2A8 caller sits in the obfuscated
     * .text) */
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

static PxProxy pxp;

/* the proxy's ChrActionFlag 27 and gravity ramp of the last frame (constrain_px: DSR's character update reads them a
 * frame late); a fresh proxy starts with neither */
static unsigned a0_last;
static float gm_last = 1;

static int pxp_live;  /* pxp follows the player (0: re-seat it at the player's feet first) */

/* how far the player may have been moved since the proxy's last update (an object's box pushing the capsule out,
 * objects.c objects_push_capsule) and the proxy only follow, keeping its contacts, carry and slide; farther is a spawn,
 * a warp or a respawn, which starts it afresh */
#define PX_FOLLOW 0.5f

static void constrain_px(Player *p, V3 old)
{
    const float ex = old.x - pxp.feet[0], ey = old.y - pxp.feet[1], ez = old.z - pxp.feet[2];
    if (pxp_live && (fabsf(ex) > 1e-3f || fabsf(ey) > 1e-3f || fabsf(ez) > 1e-3f) && fabsf(ex) < PX_FOLLOW &&
        fabsf(ey) < PX_FOLLOW && fabsf(ez) < PX_FOLLOW)
        pxp.feet[0] = old.x, pxp.feet[1] = old.y, pxp.feet[2] = old.z;
    if (!pxp_live || fabsf(pxp.feet[0] - old.x) > 1e-3f || fabsf(pxp.feet[1] - old.y) > 1e-3f ||
        fabsf(pxp.feet[2] - old.z) > 1e-3f) {  /* a spawn, a respawn, a warp: start afresh there */
        const float at[3] = {old.x, old.y, old.z};
        px_init(&pxp, at);
        a0_last = 0, gm_last = 1;
        pxp.grounded = !p->airborne;
        if (p->airborne)
            pxp.hvel[0] = p->vel.x, pxp.hvel[1] = p->vel.y, pxp.hvel[2] = p->vel.z;
        pxp_live = 1;
    }
    const float dt = p->frame_dt;
    float dx = p->pos.x - old.x, dy = p->pos.y - old.y, dz = p->pos.z - old.z;
    int n = (int)(dt * 60.0f + 0.5f);
    n = n < 1 ? 1 : n > 4 ? 4 : n;
    /* +0x1E4 is the TAE's type-27 ramp alone (FUN_14031FCA0: ctx+0x448). ChrActionFlag 27 (Ignore Gravity) is not a
     * multiplier of 0 here: it is +0x1F2 below, which the proxy turns into no gravity and no grounding itself (live
     * DSR, a jump off a ledge: +0x1E4 1.0 through the flag's 6 frames, 0 after them, then the ramp; a 0 during the
     * flag kept the sweep from grounding on the ledge's slanted edge the frame before it) */
    const float gm_now = playing_anim(p) ? grad_at(p->anim, 27, p->t, 1) : 1;
    const PxProxy before = pxp;
    const int was_air = p->airborne;
    /* ChrActionFlag 27 -> +0x1F2 (FUN_14032FC90), as the character's update reads ctx+0xA0 before this frame's TAE
     * flags are applied: the last frame's (live DSR, two jumps: the bit on frames 85-90, the proxy's +0x1F2 on 86-91);
     * +0x1E4 is copied from ctx+0x448 in the same place, so it lags the same frame (the jump's air ramp and its end).
     * At 30 Hz the frame's first update takes the last frame's, the second this frame's */
    static PxChar chars[MAX_ENEMIES];  /* the enemies' capsules: in the proxy's casts, as DSR's (enemy_px_chars) */
    px_chars(chars, enemy_px_chars(chars, MAX_ENEMIES), -1, PX_LAYER_PLAYER);
    const PxBody *bodies;
    const int nb = enemy_px_bodies(&bodies);
    px_bodies(bodies, nb);
    pxp.bones_gate = nb > 0;  /* (the player: the still test every update while a big creature is near) */
    for (int k = 0; k < n; k++) {
        const float w[3] = {dx / n, dy / n, dz / n};
        const unsigned a0 = k == 0 ? a0_last : p->ctx_a0;
        const float gm = k == 0 ? gm_last : gm_now;
        px_update(&pxp, w, 0, dt / n, 0, gm, (a0 & 0x1000u) ? PX_ST_1F2 : 0, COL_CHAR_PLAYER);
    }
    px_chars(NULL, 0, -1, 0);
    px_bodies(NULL, 0);
    a0_last = p->ctx_a0, gm_last = gm_now;
    if (!pxp.grounded && world_hold(pxp.feet)) {  /* over a world block still loading (src/world.c): wait there */
        pxp = before;
        p->pos = old;
        return;
    }
    if (pxp.feet[1] < old.y && (col_floor(pxp.feet[0], pxp.feet[2], old.y, pxp.feet[1], COL_LETHAL, 0) ||
                                pxp.feet[1] < FALL_OUT_Y)) {
        respawn(p);
        pxp_live = 0;
        return;
    }
    p->pos = v3(pxp.feet[0], pxp.feet[1], pxp.feet[2]);
    p->vel = v3(pxp.hvel[0], pxp.hvel[1], pxp.hvel[2]);
    p->slide = v3(pxp.slide[0], pxp.slide[1], pxp.slide[2]);
    if (pxp.grounded) {
        sp_ground(combat_player(), pxp.gmat);
        if (was_air)
            land(p, p->pos.y);  /* (the fall height, damage, f224; airborne cleared) */
        p->airborne = 0;
        memcpy(p->floor_n, pxp.gn, sizeof p->floor_n);
    } else {
        if (!was_air)
            p->airborne = 1, p->fall_y0 = old.y;
        p->floor_n[0] = p->floor_n[1] = p->floor_n[2] = 0;
    }
}

void constrain(Player *p, V3 old)
{
    if (!col_tris())
        constrain_navmesh(p, old);
    else
        constrain_px(p, old);
}
