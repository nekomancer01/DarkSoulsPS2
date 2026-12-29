/* The player's drawn pose: the blended clips, the standing clip, and DSR's foot placement (notes/MOVEMENT.md, "The
 * drawn pose"). */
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
#include "weapres.h"

/* The drawn pose is DSR's pose blend: Havok's weight-normalised mix of the anim pool's controls, with the same
 * weights the root motion uses. While the locomotion's clips are in play (p->lb: the standing
 * clip, loops, an action fading out under them) the pose is their mix at their weights, so the feet go with the
 * motion: a pose crossfade of its own (it was a flat 0.15 s) drew the run's stride over a speed still ramping up
 * from standing and the standing pose over a stop still sliding out. An action replacing them fades in by smoothstep
 * over its own blend time (p->pose_blend) from the pose last drawn. */
/* STOP_STAND: the standing clip a run's stop (or a run's swing) brings in is a00 804, not the idle: DSR's control pool
 * (live, a long stop 2026-12-04) shows 804 from time 0 at the release, holding its last frame at 1.33 s, then the
 * idle a00 0 coming in from time 0 over its 0.30 s blend. 804 settles the arms (the shield hand moves 0.36 m); it has
 * no root motion (the stops match DSR to 1 mm without it). Both from the locomotion set (two-handed: a10 804 / a10 0) */
#define STOP_STAND(p) model_anim(anims[loco_clip(p, ANIM_STOP_STAND)].id)
#define IDLE_ANIM(p) model_anim(anims[loco_clip(p, ANIM_IDLE)].id)

static void stand_pose(const Player *p, BoneLocal *out)
{
    static BoneLocal idle[MAX_BONES];
    /* (a walk's stop brings in the idle, not 804: live DSR's pool, cv_walkturn_90 and lk_walk_90) */
    const int a = !p->stand_stop || p->stop_anim == STOP_IDLE ? -1
                  : p->stop_anim >= 0                        ? model_anim(anims[p->stop_anim].id)
                                                             : STOP_STAND(p);
    if (a < 0) {
        model_sample(IDLE_ANIM(p), p->idle_t, 1, out);
        return;
    }
    const float len = model_anim_length(a);
    model_sample(a, p->stand_t < len ? p->stand_t : len, 0, out);
    if (p->stand_t > len) {
        model_sample(IDLE_ANIM(p), p->stand_t - len, 1, idle);
        model_blend(out, idle, smooth01((p->stand_t - len) / IDLE_BLEND), out);
    }
}

static void lb_pose(const Player *p, BoneLocal *out)
{
    static BoneLocal one[MAX_BONES];
    float wsum = 0;
    for (int i = 0; i < p->nlb; i++) {
        const struct LocoClip *c = &p->lb[i];
        if (c->w <= 1e-4f || c->kind == 3)  /* (the guard's lowering weighs in the motion only: the overlay draws it) */
            continue;
        if (c->kind == 0)
            stand_pose(p, one);
        else
            model_sample(model_anim(anims[c->anim].id), c->t, c->kind == 1 || anims[c->anim].loop, one);
        wsum += c->w;
        model_blend(out, one, wsum > 0 ? c->w / wsum : 1, out);  /* (the first one: k = 1, a copy) */
    }
    if (wsum <= 0)
        stand_pose(p, out);
}

/* the moving clips alone (no standing clip) -> their total weight */
static float lb_loops(const Player *p, BoneLocal *out)
{
    static BoneLocal one[MAX_BONES];
    float wsum = 0;
    for (int i = 0; i < p->nlb; i++) {
        const struct LocoClip *c = &p->lb[i];
        if (c->w <= 1e-4f || c->kind == 0 || c->kind == 3)
            continue;
        model_sample(model_anim(anims[c->anim].id), c->t, c->kind == 1 || anims[c->anim].loop, one);
        wsum += c->w, model_blend(out, one, c->w / wsum, out);
    }
    return wsum;
}

/* ---- foot placement (DSR: hkaFootPlacementIkSolver per leg, FUN_1402A0200, set up from SkeletonParam row 0 by
 * FUN_140380170, its rays through FrpgFootIkRaycastInterface into the collision). The port's own solve of the same
 * setup: per leg a ray under the animated ankle (raycastDistanceUp / Down about the character's ground) finds the
 * ground's offset from the character's (the ankle height kept in min..max). The body follows the lowest ground of the
 * feet not raised (the ankle's lift over its rest height past the raised height), up or down; each leg reaches its
 * ground from the body with a hip / knee bend (knee angle within cosineMin / MaxKneeAngle), at once when planted
 * (footPlantedGain), slower lifting (footRaisedGain), held while raised. Measured against DSR's drawn model and
 * solvers (a dash up the stairs from the shrine: TECH_DEBT char-23). onOffGain fades it in and out (off in the air).
 * Gains are per 60 Hz step (DSR's frame). No foot locking (useFootLocking 0) */
enum { FIK_MIN, FIK_MAX, FIK_COS_MAX, FIK_COS_MIN, FIK_PLANTED, FIK_RAISED, FIK_UP, FIK_DOWN, FIK_ONOFF, FIK_ASC,
       FIK_DESC, FIK_RAISED_GAIN, FIK_PLANTED_GAIN, FIK_ON };

/* pelvis: the body's offset; off: each leg's from the body */
static struct { float on, pelvis, off[2], planted[2], pitch[2]; } fik;
#define FIK_BODY_GAIN 0.2f  /* per 60 Hz step: EMPIRICAL, fitted to live DSR (foot_ik) */
#define FIK_PITCH_MAX 0.4363f  /* 25 deg: ASSUMED (the pitch-only feet, a divergence: see foot_ik) */
#define FIK_PITCH_GAIN 0.2f    /* per 60 Hz step: ASSUMED (the same) */

static float fik_gain(float g, float dt) { return g >= 1 ? 1 : g <= 0 ? 0 : 1 - powf(1 - g, dt * 60); }

static void v3_of(const float *w, float *o) { o[0] = w[9], o[1] = w[10], o[2] = w[11]; }

static void to_local(const float *w, const float *v, float *o)  /* R^T v for the rotation rows of w */
{
    o[0] = w[0] * v[0] + w[3] * v[1] + w[6] * v[2];
    o[1] = w[1] * v[0] + w[4] * v[1] + w[7] * v[2];
    o[2] = w[2] * v[0] + w[5] * v[1] + w[8] * v[2];
}

static void q_axis(const float *axis, float ang, float *q)
{
    const float s = sinf(ang * 0.5f);
    q[0] = axis[0] * s, q[1] = axis[1] * s, q[2] = axis[2] * s, q[3] = cosf(ang * 0.5f);
}

static void rot_axis(const float *axis, float ang, const float *v, float *o)  /* Rodrigues */
{
    float c = cosf(ang), s = sinf(ang), kv[3], kd = dot3(axis, v);
    cross3(axis, v, kv);
    for (int i = 0; i < 3; i++)
        o[i] = v[i] * c + kv[i] * s + axis[i] * kd * (1 - c);
}

/* lift leg (hip, knee, ankle) so its ankle reaches its position + rise (world, after the body's drop) */
static void fik_leg(BoneLocal *pose, float (*w)[12], int hip, int knee, int ankle, float rise)
{
    const float *f = player_data->foot_ik;
    float H[3], K[3], A[3], T[3], a[3], b[3], n[3];
    v3_of(w[hip], H), v3_of(w[knee], K), v3_of(w[ankle], A);
    T[0] = A[0], T[1] = A[1] + rise, T[2] = A[2];
    sub3(H, K, a), sub3(A, K, b);
    const float l1 = sqrtf(dot3(a, a)), l2 = sqrtf(dot3(b, b));
    if (l1 < 1e-4f || l2 < 1e-4f)
        return;
    cross3(a, b, n);
    if (norm3(n) < 1e-6f)
        return;  /* (a straight leg: no bend plane) */
    float c0 = dot3(a, b) / (l1 * l2), ht[3];
    sub3(T, H, ht);
    float dT = sqrtf(dot3(ht, ht));
    dT = clampf(dT, fabsf(l1 - l2) * 1.001f, (l1 + l2) * 0.999f);
    float c1 = (l1 * l1 + l2 * l2 - dT * dT) / (2 * l1 * l2);
    c1 = clampf(c1, fminf(f[FIK_COS_MAX], c0), fmaxf(f[FIK_COS_MIN], c0));  /* (the limits only where it moves past) */
    const float d_knee = acosf(clampf(c1, -1, 1)) - acosf(clampf(c0, -1, 1));
    float ax[3], q[4], b2[3], A2[3];
    /* the knee: its bend about n, in the thigh's frame. The thigh's other children at the knee turn with it: the calf's
     * twist bone (R/LCalfTwist, at the knee but parented to the thigh, carries the lower calf's skin; left behind, the
     * shin broke at the ankle, a play report 2026-12-04). A child elsewhere on the thigh keeps its pose */
    to_local(w[hip], n, ax), norm3(ax), q_axis(ax, d_knee, q);
    for (int c = 0; c < SK_BONES; c++) {
        float C[3], kc[3];
        v3_of(w[c], C), sub3(C, K, kc);
        if (sk_parent[c] == hip && dot3(kc, kc) < 0.02f * 0.02f)
            q_mul(q, pose[c].q, pose[c].q);
    }
    rot_axis(n, d_knee, b, b2);
    A2[0] = K[0] + b2[0], A2[1] = K[1] + b2[1], A2[2] = K[2] + b2[2];
    /* the hip: the leg's line onto the target, in the pelvis's frame */
    float u1[3], u2[3], m[3];
    sub3(A2, H, u1), sub3(T, H, u2);
    if (norm3(u1) < 1e-6f || norm3(u2) < 1e-6f)
        return;
    cross3(u1, u2, m);
    float psi = 0;
    if (norm3(m) > 1e-6f) {
        psi = acosf(clampf(dot3(u1, u2), -1, 1));
        to_local(w[sk_parent[hip]], m, ax), norm3(ax), q_axis(ax, psi, q), q_mul(q, pose[hip].q, pose[hip].q);
    }
    /* the foot keeps its world orientation: the two turns undone in its parent's (the calf's) frame */
    float qa[4], qb[4];
    const float *wp = w[sk_parent[ankle]];
    to_local(wp, n, ax), norm3(ax), q_axis(ax, -d_knee, qa);
    if (psi != 0) {
        to_local(wp, m, ax), norm3(ax), q_axis(ax, -psi, qb), q_mul(qa, qb, qa);
    }
    q_mul(qa, pose[ankle].q, pose[ankle].q);
}

/* ---- the SpinJoints DSR turns after the animation (PlayerCtrl vt+0xD8 FUN_140382500), each a rotation about the
 * model's up axis multiplied into the bone's own (FUN_1404425D0):
 * - WalkAnim_Twist (FUN_1403A6170 / FUN_1403A5BE0): Master by the move's twist (p->twist: drawn as the body's yaw plus
 *   it), Upper_Root back by half of it (Turn Gain +0x288 0.5) and Neck back by the rest (0.5 - 1): the legs on the
 *   move, the chest half way, the head on the facing
 * - TurnAnim's head / spine distributor (FUN_1404400A0 / FUN_140440220): the look angle T (p->look_t, locked on) handed
 *   out greedily, Head up to 65 deg, then Spine1 15, Spine 5 (the player's limits 0x1413301FC / 0x1412C80B0 /
 *   0x1412DDCCC), each closing on its share at 0.2 / 0.1 / 0.1 per 60 Hz frame */
#define LOOK_HEAD (65.0f * PI / 180.0f)
#define LOOK_SPINE1 (15.0f * PI / 180.0f)
#define LOOK_SPINE (5.0f * PI / 180.0f)

static void twist_pose(const Player *p, BoneLocal *pose, float yaw)
{
    static int bones_ok = -1;
    if (bones_ok < 0 && player_data) {
        bones_ok = SK_BONES <= MAX_BONES;
        for (int i = 0; i < 6; i++) {
            const int b = player_data->twist_bones[i];
            bones_ok &= b >= 0 && b < SK_BONES && (i == 0 || sk_parent[b] >= 0);
        }
    }
    if (bones_ok != 1)
        return;
    static float look[3];  /* Head, Spine1, Spine: their angles now */
    static const float lim[3] = {LOOK_HEAD, LOOK_SPINE1, LOOK_SPINE}, gain[3] = {0.2f, 0.1f, 0.1f};
    float rest = fabsf(p->look_t);
    for (int i = 0; i < 3; i++) {
        const float share = copysignf(fminf(rest, lim[i]), p->look_t);
        rest -= fabsf(share);
        look[i] += (share - look[i]) * fik_gain(gain[i], p->frame_dt);
    }
    const float ang[5] = {-0.5f * p->twist, -0.5f * p->twist, look[0], look[1], look[2]};
    int any = 0;
    for (int i = 0; i < 5; i++)
        any |= fabsf(ang[i]) >= 1e-5f;
    if (!any)
        return;
    static float w[MAX_BONES][12];
    model_world(pose, v3(0, 0, 0), yaw, w);
    const float up[3] = {0, 1, 0};
    for (int i = 0; i < 5; i++) {
        if (fabsf(ang[i]) < 1e-5f)
            continue;
        /* (the up axis in the parent's frame: turns about the vertical leave it the same for the bones below) */
        const int b = player_data->twist_bones[i + 1];
        float ax[3], q[4];
        to_local(w[(int)sk_parent[b]], up, ax);
        norm3(ax);
        q_axis(ax, ang[i], q);
        q_mul(q, pose[b].q, pose[b].q);
    }
}

/* ---- TAE 232 AllowVerticalTorsoAim (DSR's ArrowTurnAnim, PlayerCtrl+0x310): over the event's window the torso tilts
 * toward the aim's pitch x (> 0 up; FUN_14039BD40): x <= byte 0 (the up limit) and >= -byte 1 (the down limit), each
 * when >= 0, then 0 inside (-byte 3, byte 2); outside a window the target is 0. FUN_140440260 hands the total out
 * greedily, Spine up to 20 deg, then Spine1 up to 70 (0x1412C1F8C / 0x141330200), each closing on its share at 0.1 a
 * 60 Hz frame, a turn about the model's lateral axis multiplied into the bone's own (FUN_1404425D0). The pitch
 * (PadManipulator+0x20) was not read: live DSR, the Longbow held drawn (TAE 232 bytes 60 60 0 0), stores the camera's
 * pitch to 0.03 deg (+33.2 / -35.1 / -1.0 deg); locked on, the arrow flies the line to the lock point and the torso
 * leans to the same pitch (+16.4 for a line of +16.3). The bows allow +-60, the crossbows +-50; most melee attacks
 * 30 up / 35 down with a dead zone of (-35, 18): they tilt up only, for a target 18-30 deg above */
#define TORSO_SPINE (20.0f * PI / 180.0f)
#define TORSO_SPINE1 (70.0f * PI / 180.0f)
#define TORSO_EYE 1.4f  /* the height the lock line leaves from (the bow's dummy 2 at a level aim, a44 4000: 1.39 m) */

static float torso_pitch(const Player *p)
{
    float fwd[3], eye[3], at[3], yaw, pitch;
    if (p->aim && cam_aim_angles(&yaw, &pitch))  /* (pitch > 0 looks down) */
        return -pitch;
    if (p->lock && combat_lock_point((const CombatChr *)p->lock, p->lock_pt, at)) {
        const float dx = at[0] - p->pos.x, dz = at[2] - p->pos.z;
        return atan2f(at[1] - (p->pos.y + TORSO_EYE), sqrtf(dx * dx + dz * dz));
    }
    return cam_view(eye, fwd) ? asinf(clampf(fwd[1], -1, 1)) : 0;
}

void player_torso_frame(Player *p, const AnimData *an, float t, float t_prev, float dt)
{
    float x = 0;
    /* (the anim's own time at the frame before: frozen in a hit stop, sync_rate's pace; none on a new anim or a
     * restart: the point test) */
    const float tp = t_prev >= 0 && t_prev <= t ? t_prev : t;
    for (int w = 0; an && w < an->nwin; w++) {
        const Window *tw = &an->win[w];
        /* (DSR's TAE event test over the frame's time range, start <= t and t_prev < end: TECH_DEBT esd-18) */
        if (tw->type != TORSO_AIM || t + 1e-4f < tw->start || tp + 1e-4f >= tw->end)
            continue;
        const float d = PI / 180.0f;
        const int up = (signed char)(an->torso & 0xFF), down = (signed char)(an->torso >> 8 & 0xFF);
        const int dz_up = (signed char)(an->torso >> 16 & 0xFF), dz_down = (signed char)(an->torso >> 24 & 0xFF);
        x = torso_pitch(p);
        if (up >= 0 && x > up * d)
            x = up * d;
        if (down >= 0 && x < -down * d)
            x = -down * d;
        if (x < dz_up * d && x > -dz_down * d)
            x = 0;
        break;
    }
    const float s0 = copysignf(fminf(fabsf(x), TORSO_SPINE), x);
    const float s1 = copysignf(fminf(fabsf(x) - fabsf(s0), TORSO_SPINE1), x);
    const float g = fik_gain(0.1f, dt);
    p->torso[0] += (s0 - p->torso[0]) * g;
    p->torso[1] += (s1 - p->torso[1]) * g;
}

void player_torso_pose(const Player *p, BoneLocal *pose)
{
    if (!player_data || (fabsf(p->torso[0]) < 1e-5f && fabsf(p->torso[1]) < 1e-5f))
        return;
    const int bone[2] = {player_data->twist_bones[5], player_data->twist_bones[4]};  /* Spine, Spine1 */
    for (int k = 0; k < 2; k++)
        if (bone[k] < 0 || bone[k] >= SK_BONES || bone[k] >= MAX_BONES || sk_parent[bone[k]] < 0)
            return;
    static float w[MAX_BONES][12];
    model_world(pose, v3(0, 0, 0), 0, w);
    /* the model's +X at yaw 0 (placement turns it by pi): a turn about it by +a raises what is in front (-Z). Spine's
     * turn about it leaves the axis the same for the bones below */
    const float lat[3] = {-1, 0, 0};
    for (int k = 0; k < 2; k++) {
        float ax[3], q[4];
        to_local(w[(int)sk_parent[bone[k]]], lat, ax);
        norm3(ax);
        q_axis(ax, p->torso[k], q);
        q_mul(q, pose[bone[k]].q, pose[bone[k]].q);
    }
}

static float draw_drop;  /* the drawn body's foot placement offset last frame (player_draw_drop) */
float player_draw_drop(void) { return draw_drop; }
static BoneLocal draw_pose[MAX_BONES];  /* the last drawn pose (player_draw_bones) */
static float draw_at[4];                /* where and at which yaw it was placed (x, y with the drop, z, yaw) */
int player_draw_bones(float (*ms)[12], float at[4])
{
    model_world(draw_pose, v3(0, 0, 0), 0, ms);
    memcpy(at, draw_at, sizeof draw_at);
    return SK_BONES < MAX_BONES ? SK_BONES : MAX_BONES;
}
static int drawn_once;
int player_drawn_world(float (*w)[12])
{
    if (!drawn_once)
        return 0;
    model_world(draw_pose, v3(draw_at[0], draw_at[1], draw_at[2]), draw_at[3], w);
    return SK_BONES < MAX_BONES ? SK_BONES : MAX_BONES;
}
static BoneLocal draw_from[MAX_BONES], draw_target[MAX_BONES];  /* the last frame's fade: its two poses */
static float draw_w = 1;                                            /* and the target's weight */
float player_draw_fade(float (*from)[12], float (*target)[12])
{
    model_world(draw_from, v3(0, 0, 0), 0, from);
    model_world(draw_target, v3(0, 0, 0), 0, target);
    return draw_w;
}

/* The controls fading out under the action drawn: DSR's anim pool (ChrCtrl+0x18) keeps every control with its own fade.
 * A new action fades in by smoothstep over its blend, from the next 60 Hz frame; each control playing at the time
 * fades out from the weight it has over that same blend (the previous action, a loop), while a control already
 * fading out goes on with its own fade. The locomotion's loops play on as they fade; the rest hold their time (live
 * pool: the run a00 500 / a03 500 and the dash 510 moving on, the idle 0, the stop 804, a roll 700 under its rolling
 * attack and the bow's 5500 / 5510 held). The pose is the weight-normalised mix (Havok's), so a
 * control on a longer fade holds a share past the action's own blend. Live (the anim pool and the drawn skeleton,
 * halberd roll out of a run, skel/out/m38_roll): the run's controls fade over the stop's 0.3 s and the roll's 700
 * over 0.067 s, the roll's share 0.14 / 0.35 / 0.49 / 0.55 / 0.57 ... 0.99 in 0.27 s. UNDER_MAX: the oldest one
 * left goes when full */
#define UNDER_MAX 4
static struct Under {
    int anim;                        /* model anim index, -1: pose (a frozen pose) */
    float t, w0, w, e, blend;        /* clip time, weight at the fade's start, weight now, fade time (from -1/60: a
                                      * fade begun this frame counts from DSR's next frame), fade length */
    unsigned char loop, held;        /* looping; its time stays (all but the locomotion's loops) */
    BoneLocal pose[MAX_BONES];
} under[UNDER_MAX];
static int nunder;

static struct Under *under_push(float w0, float e, float blend)
{
    if (blend <= 0 || w0 <= 1e-4f)
        return 0;
    if (nunder == UNDER_MAX)
        memmove(&under[0], &under[1], (UNDER_MAX - 1) * sizeof under[0]), nunder--;
    struct Under *u = &under[nunder++];
    u->anim = -1, u->t = 0, u->w0 = w0, u->e = e, u->blend = blend, u->loop = u->held = 0;
    u->w = w0 * (1 - smooth01(e / blend));
    return u;
}

/* A control's weight fading in (fade: its fade time over its length len, from -1/60 s): smoothstep. DSR counts the
 * fade's remaining time down by 1/60 s (float32): where the steps leave it a hair above 0, the control is still fading
 * in on the next step and weighs the smoothstep's own value past 1 for that frame before settling at 1 (live pool: a00
 * 700 over 0.0667 s 1.000 then 0.781 = s(1.25); 680 over 0.1333 s 0.949 = s(1.125); a38 3502 over 0.1667 s 0.968 =
 * s(1.1); 36 of 36 fades of 4 to 14 frames). Two frames (the bow's shot a44 4000) end at 0 and 18 (0.3 s) below it:
 * no dip, 0 of 26. It shows only beside a control still fading out (the mix is weight-normalised): a roll out of a
 * run's stop, one frame. fade_dips: the frame counts whose float32(n / 60) - n x float32(1 / 60) > 0 (IEEE, as DSR on
 * x86; a table, not the EE's own rounding) */
static int fade_dips(float len)
{
    const int frames = (int)(len * 60 + 0.5f);
    if (fabsf(len - frames / 60.0f) > 1e-3f)  /* (not whole frames: ASSUMED no dip) */
        return 0;
    return (frames >= 4 && frames <= 16) || (frames >= 44 && frames <= 256);
}

static float fade_w(float fade, float len, int dips)
{
    if (fade < 1)
        return smooth01(fade);
    if (dips && fade > 1 + 1e-6f && (fade - 1) * len <= DSR_FRAME + 1e-4f)
        return fade * fade * (3 - 2 * fade);
    return 1;
}

/* one frame of the controls fading out: their fades, their times; the faded ones leave */
static void under_step(float dt)
{
    int n = 0;
    for (int i = 0; i < nunder; i++) {
        struct Under *u = &under[i];
        u->e += dt;
        if (u->anim >= 0 && !u->held)
            u->t += dt;
        u->w = u->w0 * (1 - smooth01(u->e / u->blend));
        if (u->anim >= 0 && model_anim_length(u->anim) <= 0)  /* (its set was unloaded: what it last drew stays) */
            u->anim = -1;
        if (u->e < u->blend)
            under[n++] = *u;
    }
    nunder = n;
}

/* the controls' mix, weight-normalised (*out), and their total weight */
static float under_pose(BoneLocal *out)
{
    float wsum = 0;
    for (int i = 0; i < nunder; i++) {
        struct Under *u = &under[i];
        if (u->anim >= 0)
            model_sample(u->anim, u->t, u->loop, u->pose);
        wsum += u->w;
        model_blend(out, u->pose, wsum > 0 ? u->w / wsum : 1, out);  /* (the first one: k = 1, a copy) */
    }
    return wsum;
}

/* an action starts (drawn from the next frame): what was drawn goes on fading under it. last_key: what was drawn
 * (-3 the clips, -1 standing, else an action: last_anim at last_t, its weight last_w); cur: the pose drawn last */
static void under_start(const Player *p, long last_key, int last_anim, float last_t, int last_loop, float last_w,
                        float blend, const BoneLocal *cur)
{
    const float dt = p->frame_dt;
    if (last_key == -3 && p->lb_left.serial == p->anim_serial) {
        /* the clips the action replaced, as this frame left them (a stop pushed on its frame among them): each one a
         * control, a fade in progress going on, the others fading out over the action's blend, a loop from full weight
         * as lb_push has it (live pool, a light roll with the stick held: the run's two controls 0.981 / 0.019 of it
         * at 0.896 went out as 0.981 / 0.019 x (1 - smoothstep)). Times and fades one frame back: under_step moves
         * them on this frame */
        nunder = 0;
        for (int i = 0; i < p->lb_left.n; i++) {
            const struct LocoClip *c = &p->lb_left.lb[i];
            if (c->w <= 1e-4f || c->kind == 3 || (c->kind != 0 && anims[c->anim].id < 0))
                continue;
            struct Under *u = c->out ? under_push(c->w0, c->e - dt, c->blend)
                                     : under_push(c->kind == 1 ? 1 : c->w, -DSR_FRAME, blend);
            if (!u)
                continue;
            if (c->kind != 0) {
                u->anim = model_anim(anims[c->anim].id), u->t = c->t - (c->held ? 0 : dt),
                u->loop = (unsigned char)(c->kind == 1 || anims[c->anim].loop), u->held = (unsigned char)c->held;
                if (u->anim < 0)  /* (its set not in: the pose drawn, not what the slot held before) */
                    memcpy(u->pose, cur, sizeof u->pose);
                continue;
            }
            /* the standing clip (stand_pose's choice): a stop clip or the idle, its time held (live pool: a00 0 and
             * 804 fading out under a roll kept their times) */
            const int sa = !p->lb_left.stand_stop || p->lb_left.stop_anim == STOP_IDLE ? -1
                           : p->lb_left.stop_anim >= 0 ? model_anim(anims[p->lb_left.stop_anim].id)
                                                       : STOP_STAND(p);
            if (sa < 0)
                u->anim = IDLE_ANIM(p), u->t = p->lb_left.idle_t, u->loop = 1, u->held = 1;
            else {
                const float len = model_anim_length(sa);
                u->anim = sa, u->t = p->lb_left.stand_t < len ? p->lb_left.stand_t : len, u->loop = 0, u->held = 1;
            }
            if (u->anim < 0)
                memcpy(u->pose, cur, sizeof u->pose);
        }
        return;
    }
    if (last_key >= 0 && last_anim >= 0) {  /* the action before, its time held; the controls under it go on */
        struct Under *u = under_push(last_w, -DSR_FRAME, blend);
        if (u)
            /* (it moves on one DSR frame on the start's frame, then holds: live pool, 700 at 0.783 / 0.800 / 0.800) */
            u->anim = last_anim, u->t = last_t + DSR_FRAME, u->loop = (unsigned char)last_loop, u->held = 1;
        return;
    }
    nunder = 0;  /* standing (or an action whose set is gone): the pose drawn */
    struct Under *u = under_push(1, -DSR_FRAME, blend);
    if (u)
        memcpy(u->pose, cur, sizeof u->pose);
}

/* the drawn pose's feet on the ground under them: adjusts pose, returns the body's drop (added to pos.y to draw) */
static float foot_ik(const Player *p, BoneLocal *pose, float yaw)
{
    static int bones_ok = -1;  /* the exported leg bones fit the skeleton (else no foot placement) */
    if (bones_ok < 0 && player_data) {
        bones_ok = SK_BONES <= MAX_BONES;
        for (int i = 0; i < 6; i++) {
            const int b = player_data->foot_bones[i];
            bones_ok &= b >= 0 && b < SK_BONES && sk_parent[b] >= 0;
        }
    }
    if (!player_data || player_data->foot_ik[FIK_ON] == 0 || bones_ok != 1)
        return 0;
    const float *f = player_data->foot_ik, dt = p->frame_dt;
    const int *fb = player_data->foot_bones;
    /* a stand (respawn, a test script's spawn): the solve starts afresh at the new spot, at its targets at once */
    static unsigned stand_seen;
    const int snap = p->stand_serial != stand_seen;
    stand_seen = p->stand_serial;
#define FIK_GAIN(g) (snap ? 1.0f : fik_gain((g), dt))
    /* (with no collision loaded the rays find nothing: the feet ease back to the clip's) */
    const int active = !p->airborne && p->state != ST_FALL && p->state != ST_JUMP && p->state != ST_DEAD;
    fik.on += ((active ? 1.0f : 0.0f) - fik.on) * FIK_GAIN(f[FIK_ONOFF]);
    static float w[MAX_BONES][12];
    static float rest[2] = {-1, -1};  /* the ankles' height in the reference pose */
    if (rest[0] < 0) {
        static BoneLocal ref[MAX_BONES];
        model_sample(-1, 0, 0, ref);
        model_world(ref, v3(0, 0, 0), 0, w);
        for (int k = 0; k < 2; k++)
            rest[k] = w[fb[3 * k + 2]][10];
    }
    model_world(pose, p->pos, yaw, w);
    float o[2], r[2];
    for (int k = 0; k < 2; k++) {
        float A[3];
        v3_of(w[fb[3 * k + 2]], A);
        const float h = A[1] - p->pos.y;  /* the animated ankle above the character's ground */
        ColHit hit;
        o[k] = 0;
        /* (DSR's rays take its h* collision, the capsule l*: at the end of a 180 deg run turn the live solver's ground
         * heights +0.047 / -0.253 are h*'s +0.061 / -0.241 under the feet, l* has +0.065 / -0.150 there. col_floor_feet
         * reads a feet-only h* set where one is loaded (the Lab's LAB_FEET_H), l* elsewhere: TECH_DEBT char-23) */
        /* the ray spans raycastDistanceUp / Down about the character's ground, not the ankle: DSR's solver reads the
         * ground under a raised foot (+0xA4: -0.212 m under an ankle 0.56 m up, dashing up stairs), out of reach of a
         * ray 0.55 m down from the ankle */
        if (col_floor_feet(A[0], A[2], p->pos.y + f[FIK_UP], p->pos.y - f[FIK_DOWN], COL_SOLID, &hit))
            o[k] = clampf(h + (hit.y - p->pos.y), f[FIK_MIN], f[FIK_MAX]) - h;
        /* raised: the ankle's lift over its rest height, planted .. raised height (0 planted, 1 raised) */
        r[k] = clampf((h - rest[k] - f[FIK_PLANTED]) / fmaxf(f[FIK_RAISED] - f[FIK_PLANTED], 1e-3f), 0, 1);
        fik.planted[k] = 1 - r[k];
    }
    /* the body follows the lowest ground of the feet that are not raised, up as well as down; with both feet up it
     * holds (measured in DSR, dashing up stairs: the drawn model's offset from the capsule, read live, is that rule
     * smoothed at 0.20 a 60 Hz step to 0.033 m rms, the lower of both feet's 0.136; it rose to +0.15 m with the planted
     * foot on the step above) */
    float target = 1e9f;
    for (int k = 0; k < 2; k++)
        if (r[k] < 1 && o[k] < target)
            target = o[k];
    if (target < 1e8f)
        fik.pelvis += (target - fik.pelvis) * FIK_GAIN(FIK_BODY_GAIN);
    /* each leg reaches its ground from the body; a raised foot keeps its displacement (DSR's solver output +0xC0
     * holds to 1e-4 for the 10-15 frames a foot is up in the dash), a planted one follows it at once */
    for (int k = 0; k < 2; k++) {
        const float want = o[k] - fik.pelvis;
        if (r[k] < 1 || snap) {
            const float g = f[FIK_PLANTED_GAIN] + (f[FIK_RAISED_GAIN] - f[FIK_PLANTED_GAIN]) * r[k];
            fik.off[k] += (want - fik.off[k]) * FIK_GAIN(g * (want > fik.off[k] ? f[FIK_ASC] : f[FIK_DESC]));
        }
    }
    if (fik.on < 1e-3f)
        return 0;
    V3 at = v3(p->pos.x, p->pos.y + fik.pelvis * fik.on, p->pos.z);
    model_world(pose, at, yaw, w);
    for (int k = 0; k < 2; k++) {
        const float rise = fik.off[k] * fik.on;
        if (fabsf(rise) > 1e-3f)
            fik_leg(pose, w, fb[3 * k], fb[3 * k + 1], fb[3 * k + 2], rise);
    }
    /* The planted feet pitch to the ground along their length - a known divergence from DSR: its solver aligns the
     * foot with the ground's normal (pitch within 45 deg, roll within 20 deg: live setup +0x74 / +0x7C) on its fine h*
     * collision; on the port's coarse l* the normal of the one triangle under the ankle rolled the feet sideways while
     * the shins stayed upright (a turned ankle when standing on a slant, a play report 2026-12-04). Here: rays at the
     * ankle and the toe, the foot turned about its own horizontal cross axis so the toe follows the ground's rise
     * (no roll), within +-25 deg, smoothed (the coarse ground's steps), weighted by how planted the foot is */
    model_world(pose, at, yaw, w);
    for (int k = 0; k < 2; k++) {
        const int ankle = fb[3 * k + 2];
        int toe = -1;
        for (int b = 0; b < SK_BONES && toe < 0; b++)
            if (sk_parent[b] == ankle)
                toe = b;
        float A[3], T[3], target = 0;
        if (toe >= 0) {
            v3_of(w[ankle], A), v3_of(w[toe], T);
            ColHit ha, ht;
            const float dx = T[0] - A[0], dz = T[2] - A[2], dh = sqrtf(dx * dx + dz * dz);
            if (dh > 0.03f && col_floor_feet(A[0], A[2], A[1] + f[FIK_UP], A[1] - f[FIK_DOWN], COL_SOLID, &ha) &&
                col_floor_feet(T[0], T[2], T[1] + f[FIK_UP], T[1] - f[FIK_DOWN], COL_SOLID, &ht))
                target = clampf(atan2f(ht.y - ha.y, dh), -FIK_PITCH_MAX, FIK_PITCH_MAX) * fik.planted[k];
        }
        fik.pitch[k] += (target - fik.pitch[k]) * FIK_GAIN(FIK_PITCH_GAIN);
        const float ang = fik.pitch[k] * fik.on;
        if (toe < 0 || fabsf(ang) < 1e-4f)
            continue;
        /* the axis: the foot's horizontal direction crossed with up (a positive turn raises the toe) */
        float d[3] = {T[0] - A[0], 0, T[2] - A[2]}, kx[3], ax[3], q[4];
        if (norm3(d) < 1e-4f)
            continue;
        kx[0] = -d[2], kx[1] = 0, kx[2] = d[0];  /* d x up */
        to_local(w[sk_parent[ankle]], kx, ax), norm3(ax), q_axis(ax, ang, q);
        q_mul(q, pose[ankle].q, pose[ankle].q);
    }
    return fik.pelvis * fik.on;
#undef FIK_GAIN
}

/* What the player carries this frame, posed once for the silhouette and the picture. Each hand's weapon model (weapres.c:
 * the equipment's, once loaded) at its attach point on the drawn pose: in the hand, or on the back / the hip while the
 * other weapon is two-handed (weapres_attach); its scabbard always at the put-away point; the attacking hand's own bones
 * in the action's clip (weapres_bones). The quivers behind the hip. A shield on the back is not drawn in the bow's aim
 * mode, when it would stand before the camera (FUN_140206590: points 33 / 34 / 47 / 48 under PlayerIns+0x2A6 bit 4;
 * live DSR) */
static struct {
    const Model *m;
    M34 bone[WEAPON_BONES];
} carried[4];
static int ncarried;

static void pose_weapons(const Player *p, float (*world)[12])
{
    const int action = p->state == ST_ATTACK || p->state == ST_ROLL || p->state == ST_JUMP || p->state == ST_LAND ||
                       p->state == ST_FALL || p->state == ST_DEAD;
    const AnimData *an = &anims[p->anim];
    const float t = action && an->loop && an->length > 0 ? fmodf(p->t, an->length) : p->t;
    ncarried = 0;
    for (int h = HAND_R; h <= HAND_L; h++) {
        const int model = weapres_hand_model(h);
        const Model *wm = weapres_mesh(model);
        if (!wm)
            continue;
        const WeaponAttach *wa = weapres_attach(p->hold_style, h), *away = weapres_attach(0, h);
        if (p->aim && (wa->id == 33 || wa->id == 34 || wa->id == 47 || wa->id == 48))
            continue;
        const M34 f = m34_mul((const M34 *)world[wa->bone], (const M34 *)wa->f),
                  fa = m34_mul((const M34 *)world[away->bone], (const M34 *)away->f);
        weapres_bones(model, &f, &fa, action && h == p->anim_hand ? an->key : -1, t, carried[ncarried].bone);
        carried[ncarried++].m = wm;
    }
    for (int b = 0; b < 2; b++) {
        const Model *qm = weapres_mesh(weapres_quiver_model(b));
        const WeaponAttach *qa = &combat_data->attach[combat_data->attach_quiver];
        if (qm)
            carried[ncarried].bone[0] = m34_mul((const M34 *)world[qa->bone], (const M34 *)qa->f), carried[ncarried++].m = qm;
    }
}

static void draw_weapons(V3 at, int tint)
{
    for (int i = 0; i < ncarried; i++)
        mdl_draw_world(carried[i].m, (const float (*)[12])carried[i].bone, at, tint);
}

/* ---- the upper-body layer (ESD c1_4 / c1_13 on layer 4: the guard, the grip changes) ----
 * DSR's anim pool, live (2026-12-27: grip changes and guards standing, walking and running, started and stopped under
 * the guard, every 60 Hz frame):
 * - each anim is a control that fades in by smoothstep over its own blend time (TAE 16: a00 90 / 30 0.2 s, 42 0.1,
 *   85 0.333, the guard's raise 0.1), its first frame at time 1/60, with fade_w's overshoot; the one it replaces fades
 *   out over the same time from full weight, its time running on to its end and holding there;
 * - standing, it plays in the base slot too, as a control of its own: the whole body. What stood there goes out under it
 *   (the idle held; a loop the stop let go of or an action that ended, over the blend of the layer's anim) and no
 *   standing clip comes in until the layer ends: then the idle does, from its start (player.c);
 * - moving, it covers the upper body only, over the loop's clips, and leaves over the loop's blend time; a loop that
 *   starts under it takes the base slot over its own blend;
 * - on the upper body the base slot's controls count (1 - W) times and the layer's W times their weights, W the largest
 *   of the layer's weights, then the weighted mean: one anim at w over a loop shows as w^2 / (w^2 + 1 - w);
 * - while the raised guard's anims (raise, hold, walk, hit: not the lowering) hold more than half of the layer, W is 1:
 *   the legs' clips do not show in the upper body at all (raises of 0.1, 0.2 and 0.233 s: from the first frame past
 *   half, to the lowering's half);
 * - a guard loop runs at the time of the loop under it (player_loco.c lb_sync).
 * Fitted to the drawn bones of 15 takes: the pose within 0.2 deg on every frame. */
#define LAYER_MAX 6
struct Layer {
    int anim;             /* ANIM_* */
    float t, e, blend, w; /* its time, its fade's time and length, its weight */
    float bt, be, bblend, bw;  /* the same of its control in the base slot */
    unsigned char loop, out, guard;  /* fading out; a raised guard's */
    unsigned char in_base;           /* the base slot's: 0 none, 1 there, 2 fading out */
};
static struct Layer layer[LAYER_MAX];
static int nlayer;
static struct {
    int snap;                            /* the standing clip held under the layer, going out (base_snap) */
    float snap_e, snap_blend, snap_w0;
    int live;                            /* the layer ended: the idle comes in */
    float live_e;
    int let_go;                          /* a stop under the layer: the loops go out over let_blend */
    float let_e, let_blend;
} base;
static BoneLocal base_snap[MAX_BONES];

/* a control's weight at e of its fade */
static float ctl_w(float e, float blend, int out)
{
    const float s = blend > 0 ? fade_w(e / blend, blend, fade_dips(blend)) : 1;
    return out ? 1 - s : s;
}

/* a clip's time a step on: a loop wraps, the rest hold their end */
static float clip_step(float t, float dt, float len, int loop)
{
    t += dt;
    return loop && len > 0 ? fmodf(t, len) : t > len ? len : t;
}

static void layer_out(float blend)
{
    for (int i = 0; i < nlayer; i++)
        if (!layer[i].out)
            layer[i].out = 1, layer[i].e = 0, layer[i].blend = blend;
}

static void base_out(float blend)
{
    for (int i = 0; i < nlayer; i++)
        if (layer[i].in_base == 1)
            layer[i].in_base = 2, layer[i].be = 0, layer[i].bblend = blend;
}

/* the anim goes into the base slot from time t: what stands there is held and goes out */
static void base_in(const Player *p, struct Layer *l, float t, const BoneLocal *cur)
{
    int there = base.live;
    for (int i = 0; i < nlayer; i++)
        there |= layer[i].in_base;
    if (!there || base.live) {
        float w = base.live ? ctl_w(base.live_e, IDLE_BLEND, 0) : 1;
        if (p->nlb) {  /* (a stop's clips: its standing clip from the weight it has, the loops on their own fades) */
            stand_pose(p, base_snap), w = 0;
            for (int i = 0; i < p->nlb; i++)
                w += p->lb[i].kind == 0 ? p->lb[i].w : 0;
        } else if (p->lb_act >= 0)
            w = 0;  /* (an action that ended: its clip is among the loops from the next frame on, player.c) */
        else
            memcpy(base_snap, cur, sizeof base_snap);
        base.snap = w > 1e-4f, base.snap_e = 0, base.snap_blend = l->blend, base.snap_w0 = w;
    }
    base.live = 0;
    l->in_base = 1, l->bt = t, l->be = 0, l->bblend = l->blend, l->bw = 0;
}

/* One frame of the layer: its controls' times and fades, then this frame's start or stop (which shows from the next
 * frame on, as DSR's); cur: the pose of the base slot, replaced by the pose with the layer */
static void layer_pose(const Player *p, int standing, int action, BoneLocal *cur)
{
    static BoneLocal one[MAX_BONES], mix[MAX_BONES];
    static unsigned char upper[MAX_BONES], upper_ok;
    static int last = -1, stood = 1, after_act, raised, fresh;
    static float last_t;
    const float dt = p->frame_dt;
    if (!upper_ok) {
        for (int i = 0; i < SK_BONES && i < MAX_BONES; i++)
            upper[i] = i == SK_SPINE || (sk_parent[i] >= 0 && upper[(int)sk_parent[i]]);
        upper_ok = 1;
    }
    int n = 0;
    for (int i = 0; i < nlayer; i++) {
        struct Layer *l = &layer[i];
        if (anims[l->anim].id < 0 || (action && l->out && l->in_base))
            continue;  /* (its set was unloaded; an action fades in over the pose drawn, this control's in it) */
        const float len = anims[l->anim].length;
        l->t = !l->out && l->anim == p->ovl_anim && (l->loop || p->ovl_t >= last_t)
                   ? clip_step(p->ovl_t, 0, len, l->loop) : clip_step(l->t, dt, len, l->loop);
        l->e += dt, l->w = l->out && l->e >= l->blend - 1e-4f ? 0 : ctl_w(l->e, l->blend, l->out);
        if (action)
            l->in_base = 0;
        if (l->in_base) {
            l->bt = clip_step(l->bt, dt, len, l->loop);
            l->be += dt, l->bw = ctl_w(l->be, l->bblend, l->in_base == 2);
            if (l->in_base == 2 && l->be >= l->bblend - 1e-4f)
                l->in_base = 0;
        }
        if (!l->out || l->w > 0 || l->in_base)
            layer[n++] = *l;
    }
    nlayer = n;
    base.snap_e += dt, base.live_e += dt, base.let_e += dt;
    if (action || base.snap_e >= base.snap_blend - 1e-4f)
        base.snap = 0;
    if (action)
        base.live = base.let_go = 0;

    /* this frame's start or stop, of the layer and of the loops under it */
    const struct LocoClip *m = p->nlb ? &p->lb[p->nlb - 1] : 0;
    const float loop_blend = m ? lb_blend_of(m->kind, m->anim) : p->loco_pending ? lb_blend_of(1, p->loco) : IDLE_BLEND;
    const int start = p->ovl_anim >= 0 && (p->ovl_anim != last || (!p->ovl_loop && p->ovl_t < last_t)),
              stop = p->ovl_anim < 0 && last >= 0;
    if (!standing || action)
        base.let_go = 0;
    else if (!stood && last >= 0)
        base.let_go = 1, base.let_e = 0, base.let_blend = anims[last].blend >= 0 ? anims[last].blend : IDLE_BLEND;
    else if (start && after_act)  /* (an action ends into it, L1 held: the action goes out over the raise's blend) */
        base.let_go = 1, base.let_e = 0, base.let_blend = p->ovl_blend;
    if (!standing && fresh)  /* (it started as an action ended, the stick already out: never in the base slot) */
        for (int i = 0; i < nlayer; i++)
            layer[i].in_base = 0;
    else if (!standing)
        base_out(loop_blend);
    fresh = start && after_act;
    if (start) {
        struct Layer l = {.anim = p->ovl_anim, .t = p->ovl_t, .blend = p->ovl_blend,
                          .loop = (unsigned char)(anims[p->ovl_anim].loop || p->ovl_loop),
                          .guard = p->motion_mode == 11 && anim_base(p->ovl_anim) != ANIM_GUARD_END &&
                                   anim_base(p->ovl_anim) != ANIM_GUARD_MOVE_END};
        if (standing && !action)
            base_in(p, &l, p->ovl_t, cur);
        layer_out(p->ovl_blend), base_out(p->ovl_blend);
        if (nlayer == LAYER_MAX)
            memmove(&layer[0], &layer[1], (LAYER_MAX - 1) * sizeof layer[0]), nlayer--;
        layer[nlayer++] = l;
    } else if (stop) {
        layer_out(action ? p->pose_blend : loop_blend);
        for (int i = 0; i < nlayer; i++)
            if (layer[i].in_base)
                base.live = 1, base.live_e = standing ? 0 : IDLE_BLEND;
        base_out(IDLE_BLEND);
    } else if (standing && !action && nlayer && !layer[nlayer - 1].out && layer[nlayer - 1].in_base != 1)
        base_in(p, &layer[nlayer - 1], 0, cur);  /* (it came to stand under it) */
    last = p->ovl_anim, last_t = p->ovl_t, stood = standing && !action, after_act = action;

    /* the base slot: the controls in it by their weights (Havok: the weighted mean) */
    int there = base.snap, on = 0;
    float wbase = 1, g = 0;
    for (int i = 0; i < nlayer; i++)
        there |= layer[i].in_base, on |= !layer[i].out, g += layer[i].guard ? layer[i].w : 0;
    raised = g > (raised ? 0.499f : 0.501f);  /* (at half exactly, DSR's rounding leaves the raise under it, the
                                               * lowering's rest over it) */
    if (there) {
        float w = 0, k;
        if (base.snap && (k = base.snap_w0 * ctl_w(base.snap_e, base.snap_blend, 1)) > 0)
            w += k, memcpy(mix, base_snap, sizeof mix);
        if (!on)
            k = base.live ? ctl_w(base.live_e, IDLE_BLEND, 0) : 1, memcpy(one, cur, sizeof one);
        else if ((k = lb_loops(p, one)) > 0 && base.let_go)
            k = base.let_e < base.let_blend ? ctl_w(base.let_e, base.let_blend, 1) : 0;
        if (k > 0)
            w += k, model_blend(mix, one, k / w, mix);
        for (int i = 0; i < nlayer; i++)
            if (layer[i].in_base && layer[i].bw > 0) {
                model_sample(model_anim(anims[layer[i].anim].id), layer[i].bt, layer[i].loop, one);
                w += layer[i].bw, model_blend(mix, one, layer[i].bw / w, mix);
            }
        if (w > 0)
            memcpy(cur, mix, sizeof mix), wbase = w;
    } else
        base.live = 0;
    /* the upper body: the base slot and the layer */
    float w = 0, W = 0;
    for (int i = 0; i < nlayer && SK_SPINE >= 0; i++)
        if (layer[i].w > 0) {
            model_sample(model_anim(anims[layer[i].anim].id), layer[i].t, layer[i].loop, one);
            w += layer[i].w, model_blend(mix, one, layer[i].w / w, mix);
            W = layer[i].w > W ? layer[i].w : W;
        }
    if (w <= 0)
        return;
    if (raised)
        W = 1;
    model_blend(cur, mix, w * W / (w * W + wbase * (1 - W)), mix);
    for (int i = 0; i < SK_BONES && i < MAX_BONES; i++)
        if (upper[i])
            cur[i] = mix[i];
}

void player_draw(const Player *p)
{
    static BoneLocal cur[MAX_BONES], from[MAX_BONES], target[MAX_BONES];
    static long last_key = -2;
    static float fade = 1, fade_len = 1;
    /* the action drawn last frame; the one fading out */
    static int last_anim = -1, last_loop, from_anim = -1, from_loop;
    static float last_t, from_t, last_w = 1;
    static int fade_dip;
    static float stop_w;  /* the clips' standing clip coming in (a stop): its weight last frame */
    int anim, loop;
    float t;
    long key;  /* what the pose shows: -3 the locomotion's clips, -1 standing, else the playing anim's start */
    const int clips = p->nlb > 0 && p->state != ST_DEAD && p->state != ST_FALL;
    switch (p->state) {
    case ST_MOVE: anim = model_anim(anims[p->loco].id), t = p->loco_t, loop = 1, key = -1; break;
    case ST_ATTACK:
    case ST_ROLL:
    case ST_JUMP:
    case ST_LAND:
    case ST_FALL:
    case ST_DEAD:
        anim = model_anim(anims[p->anim].id), t = p->t, loop = anims[p->anim].loop;
        key = (long)(p->anim_serial & 0xFFFFF) * 1024 + p->anim;
        break;
    default: anim = IDLE_ANIM(p), t = p->idle_t, loop = 1, key = -1;
    }
    {  /* the playing anim's TAE sound events (footsteps, swings, armor, voice: src/sound.c) */
        int skey = p->state == ST_MOVE ? anims[p->loco].key : p->state == ST_IDLE ? 0 : anims[p->anim].key;
        float len = anim >= 0 ? model_anim_length(anim) : 0, st = loop && len > 0 ? fmodf(t, len) : t;
        snd_anim(SND_OWNER_PLAYER, 0, skey, st, (const float *)&p->pos);  /* V3 as float[3] */
    }
    if (clips)
        key = -3;
    static unsigned stand_seen;
    if (p->stand_serial != stand_seen)  /* a stand: no fade from the pose at the old spot */
        stand_seen = p->stand_serial, last_key = -2;
    if (key != last_key) {
        /* into the clips: they carry their own weights (what was drawn is among them), the fade in progress goes on */
        int carried = last_key == -1;  /* (standing is their standing clip; an action fading out is a clip of theirs) */
        for (int i = 0; i < p->nlb && !carried; i++)
            carried = p->lb[i].kind == 2;
        /* out of the clips into standing: the stop's standing clip has come in with them, nothing is left to fade (live
         * DSR: a00 804 alone from the end of its 0.3 s; a second fade here drew it 0.08 s late) */
        if (key == -1)
            carried = last_key == -3 && stop_w > 0.5f;
        if (last_key != -2 && ((key != -3 && key != -1) || !carried)) {  /* (a large turn's cut: the run comes in over 620's pose) */
            memcpy(from, cur, sizeof cur);
            /* an action fading out goes on playing under what comes in (Havok's easing-out controls); a frozen last
             * pose under the run made the feet glide with the body for the whole fade (a run after the large turn's
             * cut: DSR's drawn feet plant at once, measured on its skeleton) */
            from_anim = last_key >= 0 && last_anim >= 0 ? last_anim : -1, from_t = last_t, from_loop = last_loop;
            fade = 0, fade_len = key == -1   ? IDLE_BLEND
                                 : key == -3 ? lb_blend_of(p->lb[p->nlb - 1].kind, p->lb[p->nlb - 1].anim)
                                             : p->pose_blend;  /* (the clip's own blend: a cut's run enters at full
                                                                * weight, .blend 1, but DSR draws it in over its
                                                                * 0.333 s) */
            /* an action's fade counts from DSR's next frame: its first frame draws the pose it comes from (live DSR's
             * drawn skeleton, 6 actions of 5 weapon categories: the weight its blend gives the action is the port's
             * smoothstep one 60 Hz frame later, 0.017 / 0.072 / 0.154 ... 0.986 against 0.020 / 0.074 / 0.156 ...
             * 0.980; skel/blendfit.py) */
            if (key >= 0 && fade_len > 0)
                fade = -(1.0f / 60) / fade_len;
            if (key >= 0)  /* (what was drawn goes on under it, each control on its own fade) */
                under_start(p, last_key, last_anim, last_t, last_loop, last_w, fade_len, cur),
                fade_dip = fade_dips(fade_len);
            else
                nunder = 0;
        } else if (last_key == -2)
            fade = 1, nunder = 0;
        last_key = key;
    }
    if (clips)
        lb_pose(p, target);
    else if (key == -1)
        stand_pose(p, target);
    else {
        model_sample(anim, t, loop, target);
        if (p->sync_b >= 0 && p->sync_w > 0 && key >= 0) {  /* c1_12's second clip at its synced time */
            static BoneLocal second[MAX_BONES];
            const float la = anims[p->anim].length, lb = anims[p->sync_b].length;
            model_sample(model_anim(anims[p->sync_b].id), la > 0 ? t * lb / la : 0, 0, second);
            model_blend(target, second, p->sync_w, target);
        }
    }
    last_anim = key >= 0 ? anim : -1, last_t = t, last_loop = loop;
    stop_w = clips && p->lb[p->nlb - 1].kind == 0 ? p->lb[p->nlb - 1].w : 0;
    fade += fade_len > 0 ? p->frame_dt / fade_len : 1;
    if (key >= 0) {  /* an action: over the controls fading out under it, weight-normalised */
        under_step(p->frame_dt);
        const float wt = fade_w(fade, fade_len, fade_dip), wu = nunder ? under_pose(from) : 0,
                    k = wu > 0 ? wt / (wt + wu) : 1;
        if (k < 1)
            model_blend(from, target, k, cur);
        else
            memcpy(cur, target, sizeof cur);
        memcpy(draw_from, k < 1 ? from : target, sizeof draw_from), memcpy(draw_target, target, sizeof draw_target);
        draw_w = k, last_w = wt;
    } else {  /* standing or the clips: a crossfade from the pose drawn (an action fading out goes on playing) */
        if (fade < 1 && from_anim >= 0 && model_anim_length(from_anim) <= 0)
            from_anim = -1;  /* (its set was unloaded: the last pose sampled stays) */
        if (fade < 1 && from_anim >= 0)
            from_t += p->frame_dt, model_sample(from_anim, from_t, from_loop, from);
        if (fade < 1)
            model_blend(from, target, smooth01(fade), cur);
        else
            memcpy(cur, target, sizeof cur);
        memcpy(draw_from, fade < 1 ? from : target, sizeof draw_from), memcpy(draw_target, target, sizeof draw_target);
        draw_w = fade < 1 ? smooth01(fade) : 1;
    }
    /* the upper-body layer over it (standing: on the whole body) */
    const struct LocoClip *lm = p->nlb ? &p->lb[p->nlb - 1] : 0;
    layer_pose(p, key < 0 && (!lm || lm->kind == 0) && !p->loco_pending, key >= 0, cur);  /* (a start's loop is a frame
                                                                                            * behind the stick) */
    /* foot placement on the drawn pose (a copy: cur is the next frame's fade base) */
    static BoneLocal drawn[MAX_BONES];
    memcpy(drawn, cur, sizeof drawn);
    const float yaw = player_body_yaw(p) + p->twist;  /* (the Master twist: the whole body about its feet) */
    twist_pose(p, drawn, yaw);
    player_torso_pose(p, drawn);
    const float drop = foot_ik(p, drawn, yaw);
    draw_drop = drop;
    const V3 at = v3(p->pos.x, p->pos.y + drop, p->pos.z);
    static float world[MAX_BONES][12];  /* the drawn pose's bones in world space: the weapons hang on two of them */
    model_world(drawn, at, yaw, world);
    pose_weapons(p, world);
    memcpy(draw_pose, drawn, sizeof draw_pose);
    draw_at[0] = at.x, draw_at[1] = at.y, draw_at[2] = at.z, draw_at[3] = yaw, drawn_once = 1;
    /* the player's shadow (shadow.c): the silhouette, drawn from the sun into its target first; else a blob */
    if (shadow_sil_begin(p->pos)) {
        model_draw(drawn, at, yaw, 0);
        draw_weapons(at, 0);
        shadow_sil_end();
    } else
        shadow_add(p->pos, COL_PLAYER_R, 1);
    /* the body at its drawn yaw: DSR turns Upper_Root and Lower_Root (the children of Master that carry the whole body)
     * by the lag, the same as turning the model about its feet while Master stays over them */
    model_draw(drawn, at, yaw, p->invincible);
    draw_weapons(at, p->invincible);
}

void player_draw_standing(const Player *p, float t)
{
    static BoneLocal pose[MAX_BONES];
    static float world[MAX_BONES][12];
    Player still = *p;
    still.state = ST_IDLE, still.aim = 0;
    const int hold = p->hold_style;  /* the right weapon's one-handed stance even while it is held in both hands, the
                                      * weapons where they are: the shield on the back (live DSR 2026-12-29) */
    still.hold_style = 1;
    model_sample(IDLE_ANIM(&still), t, 1, pose);
    still.hold_style = hold;
    const V3 at = v3(0, 0, 0);
    model_world(pose, at, 0, world);
    pose_weapons(&still, world);
    model_draw(pose, at, 0, 0);
    draw_weapons(at, 0);
}
