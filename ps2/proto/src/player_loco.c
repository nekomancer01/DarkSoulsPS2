/* The player's locomotion, DSR's WalkAnim / TurnAnim side: root motion and loop lengths, the turn rate and facing
 * snap, the movement set, and the anim blender the loops move by (notes/MOVEMENT.md, "Locomotion"). */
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

#define LB_WMIN 0.025f

/* Turn rate: PlayerCtrl vtable+0xC8 FUN_140381fe0 sets TurnAnim+0x3C to 180 deg/s in the walk gait, else 720 (from the
 * previous frame's gait). Without lock-on the facing itself snaps to the stick and the rate limits the drawn body
 * (TurnAnim+0x74 -> SpinJoints on Upper_Root / Lower_Root: player_body_yaw); locked on, FUN_14039fcc0 limits the facing
 * (turn_toward). Player TAEs have no SetTurnSpeed (224) override. */
#define TURN_WALK (180.0f * PI / 180.0f)

#define TURN_OTHER (720.0f * PI / 180.0f)

/* Root-motion forward/side offset at time t (30 fps samples, linear between them); anim forward is -z */
void root_at(int anim, float t, float *fwd, float *side)
{
    const AnimData *a = &anims[anim];
    float f = t * 30.0f;
    int i = (int)f;
    if (i >= a->nroot - 1) {
        *fwd = -a->root[a->nroot - 1].z;
        *side = -a->root[a->nroot - 1].x;
        return;
    }
    float k = f - i;
    *fwd = -(a->root[i].z + (a->root[i + 1].z - a->root[i].z) * k);
    /* the model is drawn turned by pi (it faces -Z): both root axes flip; side was not, so a00 202 walk left (root
     * x +2.0 m) moved right and the lock-on strafes / side rolls went the wrong way */
    *side = -(a->root[i].x + (a->root[i + 1].x - a->root[i].x) * k);
}

/* Duration of a looping animation (its 30 fps root-motion samples; the TAE length is not the loop length) */
float loop_len(int anim) { return (anims[anim].nroot - 1) / 30.0f; }

void turn_toward(Player *p, float target, float dt)
{
    /* (locked on, TurnAnim turns at TURN_OTHER walking too: live DSR lk_lockmove_walk90, R3 mid-walk swings the facing
     * to the target at 12 deg a frame) */
    float d = wrap(target - p->yaw),
          step = (p->gait == 0 && !p->lock && !p->lock_keep && !p->aim ? TURN_WALK : TURN_OTHER) * dt;
    p->yaw = wrap(p->yaw + (d > step ? step : d < -step ? -step : d));
}

/* The facing snaps to `yaw`; the drawn body stays where it was and follows at the turn rate (body_turn) */
void face_snap(Player *p, float yaw)
{
    /* (the difference taken in DSR's yaw, the heading + pi: a 180 deg reversal is a tie, which DSR's drawn body
     * breaks clockwise, live DSR's skeleton walking a 180 deg reversal; any other turn is the same either way) */
    p->yaw_lag = wrap(p->yaw_lag + wrap(wrap(p->yaw + PI) - wrap(yaw + PI)));
    p->yaw = wrap(yaw);
}

/* One frame of the drawn body closing on the facing: at most the turn rate of the previous frame's gait (TurnAnim+0x74,
 * FUN_1403A0DC0) */
void body_turn(Player *p, float dt)
{
    /* (after a swing's restart the standing rate holds until the body has caught up, walking or not: live DSR's drawn
     * hips close a walking 180 deg reversal at about 720 deg/s over 14 frames, where the walk's 180 deg/s took the port
     * 45 frames with the feet sweeping round) */
    const float step = (p->gait_prev == 0 && !p->lag_fast ? TURN_WALK : TURN_OTHER) * dt;
    if (p->yaw_lag == 0)
        return;  /* (the swing's own frame: the facing snaps on the next, its lag closes from there) */
    p->yaw_lag = fabsf(p->yaw_lag) <= step ? 0 : p->yaw_lag - copysignf(step, p->yaw_lag);
    if (p->yaw_lag == 0)
        p->lag_fast = 0;
}

float player_body_yaw(const Player *p) { return wrap(p->yaw + p->yaw_lag); }

/* Root yaw of an anim at time t (rad from its start; 30 fps samples, linear between them, as root_at) */
float root_yaw_at(int anim, float t)
{
    const AnimData *a = &anims[anim];
    float f = t * 30.0f;
    int i = (int)f;
    if (i >= a->nroot - 1)
        return a->root[a->nroot - 1].yaw;
    return a->root[i].yaw + (a->root[i + 1].yaw - a->root[i].yaw) * (f - i);
}

/* Movement set: the place of its MoveParam row in DSR's table (ChrCtrl+0x390, +0x1C0; the index at +0x210, which
 * GetRollAnimId reads, FUN_14037AAE0): four groups (as ever, disguised, in deep water or tar, iron body: a working
 * effect's moveType 3, 4, 5, FUN_1404040a0) of five load classes (the Dark Wood Grain Ring's, light <= 25 %, medium
 * <= 50 %, heavy <= 100 % of the maximum load, overloaded above; FUN_1402e1a10), a boundary itself in the lighter class.
 * Live DSR: saves at 24.5 / 25.0 / 25.5 %, 49.1 / 50.0 / 51.0 %, 97.9 / 100.0 / 102.2 % and 121 % give the indices
 * 1 1 2, 2 2 3, 3 3 4, 4. An effect of state 102 overloads whoever carries it */
enum { ST_NIMBLE = 115, ST_OVERLOAD = 102 };
int move_set(void)
{
    const CombatChr *c = combat_player();
    if (!chr_stats.valid || chr_stats.equip_max <= 0)
        return 1;
    const float r = chr_stats.equip_weight / chr_stats.equip_max;
    int group = 0;
    for (int t = 3; t <= 5 && !group; t++)
        group = sp_has(c, SPF_moveType, t) ? t - 2 : 0;
    return group * MOVE_CLASSES + (r > 1 || sp_state(c, ST_OVERLOAD) ? 4 : r > 0.5f ? 3 : r > 0.25f ? 2 :
                                   sp_state(c, ST_NIMBLE) ? 0 : 1);
}

/* The position inside the load class (PlayerIns vt+0x580 FUN_1403608a0 -> FUN_1402e1a70(equip weight, max load)):
 * r = weight / max; r / 0.25 light, (r - 0.25) / 0.25 medium, (r - 0.5) / 0.5 heavy, 0 overloaded (constants read
 * from the exe: 0x141A2B580 0.25, 0x141A2B444 0.5). The input of the rolls' and steps' TAE 300 cancel ramps: the
 * lighter inside its class, the earlier the roll can be left */
float load_class_pos(void)
{
    float r = !chr_stats.valid || chr_stats.equip_max <= 0 ? PL_EQUIP_WEIGHT / (40.0f + PL_END)
                                                             : chr_stats.equip_weight / chr_stats.equip_max;
    float v = r > 1 ? 0 : r > 0.5f ? (r - 0.5f) / 0.5f : r > 0.25f ? (r - 0.25f) / 0.25f : r / 0.25f;
    return v < 0 ? 0 : v > 1 ? 1 : v;
}

/* The locomotion loops of the light, medium and heavy sets, forward / back / left / right (MoveParam walkF .., dashF ..,
 * superDash of rows 0, 5, 10), as a00's anims: DSR plays the ids from the weapon's locomotion set (FUN_140325f70
 * weaponSel 2: two-handing the Longsword, a10; live DSR, the two-handed run is key 100500 and lk_2h_walk_90 /
 * lk_2h_run_90 play 100203 / 100503), LOCO_ANIM / STRAFE_ANIM / loco_clip; where that set has no such id, a00's (a10 has
 * no heavy dash 770 in the port) */
const int walk_anim[3][4] = {{ANIM_WALK, ANIM_WALK_B, ANIM_WALK_L, ANIM_WALK_R},
                             {ANIM_WALK_M, ANIM_WALK_M_B, ANIM_WALK_M_L, ANIM_WALK_M_R},
                             {ANIM_WALK_H, ANIM_WALK_H_B, ANIM_WALK_H_L, ANIM_WALK_H_R}};
const int run_anim[3][4] = {{ANIM_RUN, ANIM_RUN_B, ANIM_RUN_L, ANIM_RUN_R},
                            {ANIM_RUN_M, ANIM_RUN_M_B, ANIM_RUN_M_L, ANIM_RUN_M_R},
                            {ANIM_RUN_H, ANIM_RUN_H_B, ANIM_RUN_H_L, ANIM_RUN_H_R}};

/* Which of them each movement set has: a set without a run walks (ASSUMED: MoveParam has -1), and what it dashes with */
enum { LIGHT, MEDIUM, HEAVY, NONE = -1 };
static const struct { signed char walk, run; short dash; } move_loops[4][MOVE_CLASSES] = {
    {{LIGHT, LIGHT, ANIM_DASH}, {LIGHT, LIGHT, ANIM_DASH}, {MEDIUM, MEDIUM, ANIM_DASH_M}, {HEAVY, HEAVY, ANIM_DASH_H},
     {HEAVY, NONE, NONE}},
    {{LIGHT, NONE, NONE}, {LIGHT, NONE, NONE}, {MEDIUM, NONE, NONE}, {HEAVY, NONE, NONE}, {HEAVY, NONE, NONE}},
    {{MEDIUM, NONE, ANIM_RUN_M}, {MEDIUM, NONE, ANIM_RUN_M}, {HEAVY, NONE, ANIM_RUN_H}, {HEAVY, NONE, ANIM_RUN_H},
     {HEAVY, NONE, NONE}},
    {{HEAVY, NONE, NONE}, {HEAVY, NONE, NONE}, {HEAVY, NONE, NONE}, {HEAVY, NONE, NONE}, {HEAVY, NONE, NONE}}};

int strafe_anim(int set, int run, int dir)
{
    const int g = set / MOVE_CLASSES, c = set % MOVE_CLASSES;
    return run && move_loops[g][c].run >= 0 ? run_anim[(int)move_loops[g][c].run][dir]
                                            : walk_anim[(int)move_loops[g][c].walk][dir];
}

int loco_anim(int set, int gait)
{
    const int dash = move_loops[set / MOVE_CLASSES][set % MOVE_CLASSES].dash;
    return gait == 2 && dash >= 0 ? dash : strafe_anim(set, gait > 0, 0);
}

int is_side_strafe(int a)
{
    a = anim_base(a);
    for (int s = 0; s < 3; s++)
        if (a == walk_anim[s][2] || a == walk_anim[s][3] || a == run_anim[s][2] || a == run_anim[s][3])
            return 1;
    return 0;
}

int loco_gait(int a)
{
    a = anim_base(a);
    if (a == ANIM_DASH || a == ANIM_DASH_M || a == ANIM_DASH_H ||
        a == move_loops[move_set() / MOVE_CLASSES][move_set() % MOVE_CLASSES].dash)
        return 3;
    return a == ANIM_RUN || a == ANIM_RUN_M || a == ANIM_RUN_H ? 2 : 1;  /* (f219 counts the strafes as walking) */
}

/* The dash stop by movement set: the light set's a00 511, the medium and heavy sets' 761 (live DSR's anim pool: the
 * dashes 760 and 770 both fade into it, there is no 771; it holds regen to 1.333 s against 511's 1.0, its move cancel
 * from 0.8 s), from the locomotion set. The overloaded set does not dash */
int dash_stop_anim(const Player *p) { return loco_clip(p, move_set() % MOVE_CLASSES >= 2 ? ANIM_DASH_STOP_M : ANIM_DASH_STOP); }

/* One frame of a locomotion loop's root motion from loop time t (wrapping at the loop's end): forward / side metres */
static void loop_step(int anim, float t, float dt, float *df, float *ds)
{
    float loop = loop_len(anim), t0 = fmodf(t, loop), t1 = t0 + dt, f0, s0, f1, s1;
    root_at(anim, t0, &f0, &s0);
    if (t1 <= loop) {
        root_at(anim, t1, &f1, &s1);
    } else {  /* wrapped: rest of this cycle + start of the next */
        float fe, se, fw, sw;
        root_at(anim, loop, &fe, &se);
        root_at(anim, t1 - loop, &fw, &sw);
        f1 = fe + fw, s1 = se + sw;
    }
    *df = f1 - f0, *ds = s1 - s0;
}

float smooth01(float x)
{
    x = clampf(x, 0, 1);
    return x * x * (3 - 2 * x);
}

/* ---- the locomotion's blend (LB_MAX clips, DSR's anim blender: see LB_WMIN) ---- */

float lb_blend_of(int kind, int anim)
{
    float b = kind == 0 ? IDLE_BLEND : anims[anim].blend;
    return b > 0 ? b : IDLE_BLEND;
}

/* The current clip: the last one not fading out, NULL when standing at full weight with nothing else */
struct LocoClip *lb_main(Player *p)
{
    for (int i = p->nlb - 1; i >= 0; i--)
        if (!p->lb[i].out)
            return &p->lb[i];
    return 0;
}

/* A new clip (kind, anim, from clip time t): what was current fades out from full weight over its fade, older fading
 * clips go on. From standing (no clips) the standing clip is the one fading out. now: the fades count from this frame
 * (live DSR: a stop's is a frame in on the release frame; a start's and a gait change's count from the next frame) */
void lb_push(Player *p, int kind, int anim, float t, int now)
{
    const float blend = lb_blend_of(kind, anim);
    struct LocoClip *m = lb_main(p);
    if (kind == 0)  /* a stop's standing clip: a00 804 for the pose (player_draw STOP_STAND), or a run strafe's own */
        p->stand_stop = 1, p->stand_t = 0, p->stop_anim = anim;
    if (!m && p->nlb == 0) {  /* standing at full weight: it becomes a clip, fading out */
        p->lb[0] = (struct LocoClip){.kind = 0, .anim = -1, .w = 1};
        p->nlb = 1;
        m = &p->lb[0];
    }
    /* (a loop fades out from full weight, as a short run's release shows; the standing clip from the weight it has:
     * live anim pool: after a 90 deg swing a00 804 at 0.034 went on 0.032, 0.031 ... under the new run) */
    for (int i = 0; i < p->nlb; i++)
        if (!p->lb[i].out)
            p->lb[i].out = 1, p->lb[i].fresh = !now, p->lb[i].e = 0, p->lb[i].blend = blend,
            p->lb[i].w0 = p->lb[i].kind == 1 ? 1 : p->lb[i].w;
    if (p->nlb == LB_MAX) {  /* (the pool is full: the oldest goes at once, as FROM's recycling does) */
        memmove(&p->lb[0], &p->lb[1], (LB_MAX - 1) * sizeof p->lb[0]);
        p->nlb--;
    }
    p->lb[p->nlb++] = (struct LocoClip){.kind = (short)kind, .anim = (short)anim, .fresh = (unsigned char)!now,
                                        .born = 1, .t = t, .blend = blend,
                                        .ya = p->yaw - (kind == 2 ? root_yaw_at(anim, t) : 0)};
}

/* One frame of the clips: their fades and times, and the blended root motion in world metres (*dx, *dz): a loop's along
 * the facing (sideways only for the lock-on strafes), an action's in its own start frame (c->ya: the facing its anim
 * began at) */
void lb_step(Player *p, float dt, float *dx, float *dz, int act)
{
    int steps = (int)(dt / DSR_FRAME + 0.5f);
    if (steps < 1)
        steps = 1;
    const float sub = dt / steps;
    *dx = *dz = 0;
    /* (a held action moves on only under a moving loop: into standing DSR stops dead, live cv_crow_125_jump) */
    int looping = 0;
    for (int i = 0; i < p->nlb; i++)
        looping |= p->lb[i].kind == 1 && !p->lb[i].out;
    for (int s = 0; s < steps; s++) {
        float sx = 0, sz = 0, wsum = 0;
        for (int i = 0; i < p->nlb; i++) {
            struct LocoClip *c = &p->lb[i];
            float f = 0, d = 0;
            if (c->fresh)  /* (its fade's first step: no fade yet) */
                c->fresh = 0;
            else
                c->e += sub;
            if (c->born)  /* (a new clip's first step: no time either) */
                c->born = 0;
            else {
                if (c->kind == 1)
                    loop_step(c->anim, c->t, sub, &f, &d);
                else if (c->kind == 3)  /* (the guard's lowering: weight, no motion) */
                    f = d = 0;
                else if (c->kind == 0 && c->anim >= 0) {  /* a run strafe's stop clip: its root motion, facing frame */
                    float f0, s0, f1, s1;
                    root_at(c->anim, c->t, &f0, &s0), root_at(c->anim, c->t + sub, &f1, &s1);
                    f = f1 - f0, d = s1 - s0;
                }
                else if (c->kind == 2 && c->held) {  /* (DSR's pool: the action's time stays where the ESD left it
                                                      * while it fades, the motion going on at its last frame's) */
                    if (looping) {
                        float f0, s0, f1, s1;
                        root_at(c->anim, c->t - sub, &f0, &s0), root_at(c->anim, c->t, &f1, &s1);
                        f = f1 - f0, d = s1 - s0;
                    }
                }
                else if (c->kind == 2) {
                    float f0, s0, f1, s1;
                    root_at(c->anim, c->t, &f0, &s0), root_at(c->anim, c->t + sub, &f1, &s1);
                    f = f1 - f0, d = s1 - s0;
                }
                if (!(c->kind == 2 && c->held))
                    c->t += sub;
            }
            const float u = c->blend > 0 ? c->e / c->blend : 1;
            c->w = c->out ? c->w0 * (1 - smooth01(u)) : smooth01(u);
            if (c->kind == 1 && !IS_SIDE_STRAFE(c->anim))
                d = 0;
            if (act && c->out)  /* (under an ESD action the fading clips move nothing: pool byte +0x7C 0, live) */
                continue;
            /* (every clip's motion turns by the Master twist: locked on, a loop moves along the stick) */
            const float y = (c->kind == 2 ? c->ya : p->yaw) + p->twist, sy = sinf(y),
                        cy = cosf(y);
            sx += c->w * (sy * f + cy * d), sz += c->w * (cy * f - sy * d), wsum += c->w;
        }
        wsum = wsum > LB_WMIN ? wsum : LB_WMIN;
        *dx += sx / wsum, *dz += sz / wsum;
        /* faded-out clips leave; the current one alone at full weight: standing again is the empty list */
        int n = 0;
        for (int i = 0; i < p->nlb; i++)
            if (!(p->lb[i].out && !p->lb[i].fresh && p->lb[i].e >= p->lb[i].blend))
                p->lb[n++] = p->lb[i];
        p->nlb = n;
        if (n == 1 && p->lb[0].kind == 0 && !p->lb[0].out && p->lb[0].e >= p->lb[0].blend &&
            (p->lb[0].anim < 0 || p->lb[0].t >= loop_len(p->lb[0].anim)))  /* (a stop clip: its motion to its end) */
            p->nlb = 0;
    }
}

/* The current loop's clip time for the pose and the loop's own requests (p->loco_t follows it) */
void lb_sync(Player *p)
{
    struct LocoClip *m = lb_main(p);
    if (!m || m->kind != 1)
        return;
    p->loco_t = m->t;
    /* a guard loop over it (a00 210 / 520 / 515) runs at its time (live pool: 210 starts at 200's time and keeps it) */
    const int g = anim_base(p->ovl_anim);
    if (p->ovl_anim >= 0 && (g == ANIM_GUARD_WALK || g == ANIM_GUARD_RUN || g == ANIM_GUARD_DASH))
        p->ovl_t = m->t;
}
