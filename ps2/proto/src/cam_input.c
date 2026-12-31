/* cam_input.c: the pads' dead zones and DSR's follow camera, free and locked (out of frame.c's input and simulate
 * phases so the Lab's script runner steers and places the camera the same way; enemy updates read where it looks:
 * player.h) */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include "player.h"
#include "testscript.h"
#include "collision.h"
#include "render.h"
#include "combat.h"

#define CAM_WALL (R_NEAR > 0.25f ? R_NEAR + 0.05f : 0.3f)  /* camera margin in front of walls (m) */

float input_axis(float v)
{
    return fabsf(v) < 0.18f ? 0 : v;  /* dead zone */
}

/* DSR's left stick (FUN_1401AD530): a radial dead zone of 0.37 and the magnitude rescaled to reach 1 at 0.95,
 * (r - 0.37) x 1.72414 clamped to 0..1, along the stick's own direction. Live DSR agrees: no move at 0.35, a walk from
 * 0.40 (scripted stick magnitudes and ramps, 2026-12-04) */
#define STICK_DEAD 0.37f
#define STICK_SCALE 1.72414f
void input_move(float x, float y, float *mx, float *my)
{
    float r = sqrtf(x * x + y * y), m = (r - STICK_DEAD) * STICK_SCALE;
    if (m <= 0) {
        *mx = *my = 0;
        return;
    }
    if (m > 1)
        m = 1;
    *mx = x / r * m, *my = y / r * m;
}

/* DSR's follow camera, free and locked (notes/CAMERA.md has the evidence): ChrExFollowCam's update FUN_140236C60 (one
 * function runs both; constants from its constructor FUN_140236590). Every DSR factor is a fraction a 60 Hz frame,
 * applied here as 1 - (1 - k)^(60 dt); the stick and the timers are in rad/s and seconds as in DSR. The state:
 *  - S, the player's position smoothed by 0.1 a frame (+0x190); the pivot D = S + 1.42 m (LockCamParam row 0
 *    chrOrgOffset_Y); the camera always looks at D, never at a target;
 *  - the orbit point E (+0xE0) and its angles P / Y (the direction from E to D; P > 0 looks down). E follows only
 *    0.3 + 0.7 w of the pivot's motion (+0x19C; w, +0x154, is 0 while the stick is held, 1 when it lets go, falling to
 *    0 over 1 s), so a player walking across the view drags the camera round behind them: there is no other
 *    "turn behind" logic. E sits at R = max(0.5, (1 - clamp(|sideways step| / 0.3 m, 0.1, 0.99)) x the shown
 *    distance) (+0x170..+0x178): 0.9 x at rest, shorter while the pivot crosses the view or a wall is close;
 *  - free: the right stick (below) turns P / Y from the shown camera's angles, sets the pitch memory and u = 1 (held
 *    2 s, then falling over 1 s); every frame P is pulled back toward the memory, 70 % a frame (+0x1A0), so walking
 *    never drifts the pitch; P is clamped to -40 deg (rotRangeMinX) .. 70 deg;
 *  - locked (the lock flag read a frame late: the lock-on manager FUN_14040B0F0 writes ChrCam+0xA0 / +0x90, the next
 *    camera update copies them): w = 1, the stick is not read (+0x276 is never set), and P / Y step 0.3 a frame
 *    (+0x23C) toward the lock point L seen from D, the pitch target putting L lockRotXShiftRatio x fovY / 2
 *    (0.6 x 43 / 2 = 12.9 deg) above the screen's centre (pT + s + asin(sin s |E - D| / |L - D|)) clamped by L's
 *    height above D (40 deg up to 70 deg, -40 deg); within 3 deg (+0x240, pitch and yaw together) it holds, and a
 *    step shorter than that closes on a point 3 deg short. Released, the free branch's memory pull brings the pitch
 *    from before the lock back (the memory is frozen while locked);
 *  - R3 with nothing to lock (ChrCam+0xA2 -> +0x262, a frame late as the lock): P / Y step 0.3 a frame toward the pitch
 *    memory and the player's facing until both are within 1 deg, or the stick moves after 0.3 s (+0x268);
 *  - the ideal camera F = D + 4 m (camDistTarget) along D -> E; the shown camera C eases toward it by 0.1 across and
 *    0.03 up (+0x1A4 / +0x1B0; with an angular dead band of 0.01-0.02 deg across, +0x1B4 / +0x1B8), 0.4 / 0.3 and no
 *    band while locked or turning (+0x1C0 / +0x1C4), each factor blended toward 1 by u; its distance by 0.4 (+0x1BC);
 *  - collision (the options byte [0x141A29320] = 0 mode of the reference saves): sphere casts of radius 0.05 (+0x18C,
 *    FUN_1402B0AF0) from D pull E and F in to the hit, and a last one from D to C clamps the shown position Cd only (C
 *    and the view direction keep their values); Cd's distance feeds the next frame's R. The PS2's near plane is 0.5 m
 *    (DSR's camera stops 0.05 m from a wall): the eye drawn is pulled CAM_WALL in front of the wall on top of that,
 *    which changes no state;
 *  - a load or warp snaps it: S = the player, P = 0, Y = the facing, C = F.
 * Not modelled: the push-out spheres around characters (+0x2C4), the wall-avoid rotation of the other options value,
 * moving platforms (+0x110), EMEVD's ChangeCamera override (2008[01]). The lock point L is the target's lock point
 * (player_lock_target: its dummy poly on the posed model).
 * LockCamParam: the row of the collision part the player stands on (player_lockcam; FUN_14024F6B0 hands the camera
 * the same id as the lock-on, +0x31C), each field blended toward it 0.05 a frame (+0x320): camDistTarget (the camera's
 * distance), chrOrgOffset_Y (the pivot's height), rotRangeMinX (the pitch's upper limit), lockRotXShiftRatio and
 * camFovY (the lock's pitch shift). Row 0 (4 m, 1.42 m, -40 deg, 0.6, 43 deg) everywhere but the parts that name
 * another: Firelink's lift house and shaft (102: 3.2 m, 1.32 m), much of the Burg and the Depths */
static struct { float dist, org_y, rot_min, shift, fov; int ok; } row;
#define CAM_PIVOT_Y row.org_y
#define CAM_DIST row.dist

/* the row's values, blended 0.05 a 60 Hz frame (snap: set at once) */
static void row_step(float dt, int snap)
{
    float v[6];
    if (player_lockcam(v) < 0)  /* (no game data: row 0's values) */
        v[1] = 4.0f, v[2] = 1.42f, v[3] = -40.0f, v[4] = 0.6f, v[5] = 43.0f;
    const float k = snap || !row.ok ? 1 : 1 - powf(0.95f, dt * 60);
    row.dist += (v[1] - row.dist) * k, row.org_y += (v[2] - row.org_y) * k;
    row.rot_min += (v[3] * 0.017453292f - row.rot_min) * k, row.shift += (v[4] - row.shift) * k;
    row.fov += (v[5] * 0.017453292f - row.fov) * k;
    row.ok = 1;
}
#define CAM_CAST_R 0.05f  /* +0x18C: the casts' sphere radius */
#define DEG 0.017453292f
static struct {
    int ok, held;          /* the state is valid / the last frame's camera was a test script's */
    int locked;            /* this frame runs the lock law */
    int want, r3_want;     /* the lock-on manager's last frame: locked, R3 with nothing to lock */
    float lp[3];           /* last frame's lock point */
    float cx, cy;          /* this frame's right stick as read (-1..1, cy > 0 = down) */
    int r3;                /* R3 pressed this frame */
    int zoom_in;           /* the d-pad's up / down held: the aim camera's zoom -1 in, +1 out, 0 neither */
    V3 s, e, c, cd;        /* S, E, the camera C and its shown position Cd */
    float por, yor;        /* the orbit's pitch / yaw */
    float yaw, pitch;      /* the view (D - C), handed to the next frame's cam_input */
    float pmem;            /* pitch memory (+0x150) */
    float w, u, ut, ramp;  /* trail weight (+0x154), stick rigidity (+0x130) and its hold timer (+0x134), stick ramp */
    int latch;             /* the stick was active last frame (+0x15C) */
    int turn;              /* the R3 turn (+0x263), its timer and targets */
    float turn_t, turn_p, turn_y;
    float eye_d;           /* the drawn eye's distance from D */
    V3 ppos;               /* the player's position last frame */
    int snap_req;          /* cam_snap: the next free frame snaps (DSR: ChrCam's reset request on loads and warps) */
} cs;

void cam_snap(void) { cs.snap_req = 1; }

static float k60(float k, float dt) { return 1 - powf(1 - k, dt * 60); }
static float wrapa(float a) { return a - 6.2831853f * floorf((a + 3.14159265f) / 6.2831853f); }
static float pitch_of(V3 v) { return -atan2f(v.y, sqrtf(v.x * v.x + v.z * v.z)); }  /* positive looking down */
static float yaw_of(V3 v, float fb) { return v.x == 0 && v.z == 0 ? fb : atan2f(v.x, v.z); }
static V3 dir_of(float p, float y) { return v3(cosf(p) * sinf(y), -sinf(p), cosf(p) * cosf(y)); }

/* The right stick as DSR's camera reads it (the pad manipulator's vector, EMPIRICAL: live DSR fc_stick_ramp fits a
 * radial dead zone of 0.37 and full deflection at 0.95 within 0.003 a step; the manipulator's code is encrypted in the
 * exe): in[0] the pitch input (> 0 looks down), in[1] the yaw input (> 0 turns right) */
static void cam_stick(float x, float y_down, float in[2])
{
    float m = sqrtf(x * x + y_down * y_down), g = (m - 0.37f) / 0.58f;
    if (m <= 0.37f) {
        in[0] = in[1] = 0;
        return;
    }
    g = (g > 1 ? 1 : g) / m;
    in[0] = y_down * g, in[1] = x * g;
}

void cam_input(const Player *pl, const Input *in, float *cam_yaw, float *cam_pitch, float dt)
{
    (void)pl, (void)dt;
    cs.cx = in->cx, cs.cy = in->cy, cs.r3 = in->r3;
    cs.zoom_in = (in->dpad_held & 1 ? -1 : 0) + (in->dpad_held & 2 ? 1 : 0);    if (test_cam_held() || test_build_cam())
        cs.held = 1, cs.ok = 0;
    else if (cs.ok && !cam_aim_angles(cam_yaw, cam_pitch))  /* (the camera's last view, the aim camera's while it is
                                                             * on: the player moves against it this frame) */
        *cam_yaw = cs.yaw, *cam_pitch = cs.pitch;
}

/* The camera's free stick (FUN_140236C60 0x14023841F..0x1402389E5): 120 deg/s (the speed options at 5 of 10:
 * lerp(80, 240, 0.5^2)) times the input; a full push mostly sideways ramps the yaw to 260 deg/s over 0.6 s (+0x1E0)
 * and eases the pitch 3 % a frame toward the push's vertical part (70 deg down / 40 deg up at 60 deg off sideways) */
static void stick_step(const float in[2], int active, float dt)
{
    const float base = 120 * DEG, top = 260 * DEG, lo = row.rot_min, hi = 70 * DEG;
    const float mag = sqrtf(in[0] * in[0] + in[1] * in[1]);
    if (mag <= 0.998f || fabsf(in[1]) <= 0.5f)
        cs.ramp = 0;
    else if (in[1] > 0)
        cs.ramp = (cs.ramp <= 0 ? 0 : cs.ramp) + dt / 0.6f, cs.ramp = cs.ramp > 1 ? 1 : cs.ramp;
    else
        cs.ramp = (cs.ramp >= 0 ? 0 : cs.ramp) - dt / 0.6f, cs.ramp = cs.ramp < -1 ? -1 : cs.ramp;
    if (cs.ramp == 0) {
        cs.por = clampf(wrapa(cs.por + base * in[0] * dt), lo, hi);
        cs.yor = wrapa(cs.yor + base * in[1] * dt);
    } else {
        const float spd = base + (top - base) * fabsf(cs.ramp), s60 = 0.8660254f;
        cs.yor = wrapa(cs.yor + (in[1] > 0 ? spd : -spd) * dt);
        const float t = in[0] <= 0 ? clampf(in[0] / -s60 * lo, lo, 0) : clampf(in[0] / s60 * hi, 0, hi);
        cs.por = clampf(cs.por + (t - cs.por) * k60(0.03f, dt), lo, hi);
    }
    if (active)
        cs.pmem = cs.por, cs.u = 1, cs.ut = 2;
}

/* The lock law (the lock branch 0x140237AB6..0x140237EB0): the orbit's angles step toward L seen from D */
static void lock_step(V3 d, V3 l, float dt)
{
    const float s = row.shift * row.fov * 0.5f, r = 0.05235988f, k = k60(0.3f, dt);
    const V3 vt = v3sub(l, d);
    const float lt = v3len(vt), sa = sinf(s) * v3dist(cs.e, d);
    float pt = pitch_of(vt) + s + (lt > sa ? asinf(sa / lt) : 1.5707963f);
    const float t = clampf((fabsf(vt.y) - 0.5f) / 1.5f, 0, 1);
    pt = clampf(pt, -0.6981317f + t * (row.rot_min + 0.6981317f), 0.6981317f + t * (1.2217305f - 0.6981317f));
    float dp = wrapa(pt - cs.por), dy = wrapa(yaw_of(vt, cs.yor) - cs.yor);
    const float dd = sqrtf(dp * dp + dy * dy);
    if (dd >= r) {
        if (k * dd < r)
            dp *= 1 - r / dd, dy *= 1 - r / dd;
        cs.por = wrapa(cs.por + k * dp), cs.yor = wrapa(cs.yor + k * dy);
    }
}

/* The distance from d along v (unit) to the first wall within len + margin, where a sphere of radius `margin` moving
 * along the ray touches the wall's plane (sphere: margin / cos of the angle to its normal, the 0.05 m sphere of DSR's
 * casts stops well short of a wall it grazes; else margin along the ray); at least `floor`; len if nothing is in the way */
static float cast_len(V3 d, V3 v, float len, float margin, float floor, int col_ok, int sphere)
{
    ColHit ch;
    const V3 to = v3add(d, v3scale(v, len + margin));
    float a[3] = {d.x, d.y, d.z}, b[3] = {to.x, to.y, to.z};
    if (!col_ok || len < 1e-5f || !col_ray(a, b, COL_CAMERA, &ch))
        return len;
    const float c = fabsf(ch.n[0] * v.x + ch.n[1] * v.y + ch.n[2] * v.z);
    float h = ch.t * (len + margin) - (sphere ? margin / (c > 0.05f ? c : 0.05f) : margin);
    h = h < len ? h : len;
    return h > floor ? h : floor;
}

/* One frame of the camera after the player's move (frame.c's simulate phase): DSR's order */
static void cam_step(V3 pos, float facing, float dt, int col_ok, int snap)
{
    row_step(dt, snap);
    float in[2];
    cam_stick(cs.cx, cs.cy, in);
    const int active = !snap && (in[0] != 0 || in[1] != 0);
    /* w: 0 while the stick is held, 1 when it lets go, then 1 -> 0 over 1 s; 1 while locked or snapping */
    if (cs.locked || snap)
        cs.w = 1;
    else if (active)
        cs.w = 0;
    else if (!cs.latch)
        cs.w = cs.w - dt > 0 ? cs.w - dt : 0;
    else
        cs.w = 1;
    cs.latch = active;
    /* S, D and the trail */
    const V3 s_old = cs.s;
    cs.s = snap ? pos : v3add(cs.s, v3scale(v3sub(pos, cs.s), k60(0.1f, dt)));
    const V3 ds = v3sub(cs.s, s_old), d = v3add(cs.s, v3(0, CAM_PIVOT_Y, 0));
    cs.e = v3add(cs.e, v3scale(ds, 0.3f + 0.7f * cs.w));
    if (snap) {  /* behind the facing, level (+0x13C) */
        cs.por = cs.pmem = 0, cs.yor = facing, cs.turn = 0, cs.ramp = 0;
    } else if (cs.r3_want && !cs.locked) {  /* R3 with nothing to lock: the turn behind the player */
        cs.turn = 1, cs.turn_t = 0.3f, cs.turn_p = cs.pmem, cs.turn_y = facing;
    } else {
        const V3 v = v3sub(d, cs.e);
        cs.por = pitch_of(v), cs.yor = yaw_of(v, cs.yor);
    }
    if (cs.locked)
        cs.turn = 0;
    if (cs.turn) {  /* 0.3 a frame toward (memory, facing); ends within 1 deg, or on the stick after 0.3 s */
        const float k = k60(0.3f, dt);
        cs.turn_t = cs.turn_t - dt > 0 ? cs.turn_t - dt : 0;
        cs.por = wrapa(cs.por + k * wrapa(cs.turn_p - cs.por)), cs.yor = wrapa(cs.yor + k * wrapa(cs.turn_y - cs.yor));
        if ((fabsf(wrapa(cs.por - cs.turn_p)) < DEG && fabsf(wrapa(cs.yor - cs.turn_y)) < DEG) ||
            (active && cs.turn_t <= 0))
            cs.turn = 0, cs.turn_t = 0;
    }
    /* u: held 2 s after the stick, then 1 -> 0 over 1 s */
    cs.ut = cs.ut - dt > 0 ? cs.ut - dt : 0;
    if (cs.ut <= 0)
        cs.u = cs.u - dt > 0 ? cs.u - dt : 0;
    const int rigid = cs.locked || cs.turn;  /* (turning: the frame's turn already ran) */
    if (cs.locked) {
        lock_step(d, v3(cs.lp[0], cs.lp[1], cs.lp[2]), dt);
    } else if (!cs.turn && !snap) {
        if (active) {  /* the stick turns from the shown camera's angles */
            const V3 v = v3sub(d, cs.c);
            cs.por = pitch_of(v), cs.yor = yaw_of(v, cs.yor);
        }
        stick_step(in, active, dt);
        cs.por = wrapa(cs.pmem + powf(0.3f, dt * 60) * wrapa(cs.por - cs.pmem));  /* the pitch memory's pull */
    }
    /* E back on the orbit at R */
    const float side = fabsf(cosf(cs.yaw) * ds.x - sinf(cs.yaw) * ds.z) / (dt * 60);
    const float q = clampf(side / 0.3f, 0.1f, 0.99f), cdl = v3dist(cs.cd, d);
    const float r = (1 - q) * cdl > 0.5f ? (1 - q) * cdl : 0.5f;
    const V3 back = v3scale(dir_of(cs.por, cs.yor), -1);
    cs.e = v3add(d, v3scale(back, snap ? 0.9f * CAM_DIST : r));
    /* the casts pull E and F in to the wall; F at camDist */
    cs.e = v3add(d, v3scale(back, cast_len(d, back, v3dist(cs.e, d), CAM_CAST_R, 1e-5f, col_ok, 1)));
    const V3 f = v3add(d, v3scale(back, cast_len(d, back, CAM_DIST, CAM_CAST_R, 1e-5f, col_ok, 1)));
    /* the shown camera C eases toward F */
    if (snap || !cs.ok) {
        cs.c = f;
    } else {
        const V3 vf = v3sub(f, d), vc = v3sub(cs.c, d);
        const float lf = v3len(vf), lc = v3len(vc);
        float h = rigid ? 0.4f : 0.1f;
        const float v = rigid ? 0.3f : 0.03f;
        if (!rigid && lf > 1e-5f && lc > 1e-5f) {  /* the 0.01-0.02 deg dead band across */
            /* cos 0.01 / 0.02 deg as DSR's Cosf gives them in single precision: 1.0f and 0.99999994f, so the band
             * is the last ulp below 1 (DSR's own float behaviour, kept) */
            const float c = v3dot(vf, vc) / (lf * lc), clo = 0.99999998f, chi = 0.99999994f;
            h = c > clo ? 0 : c > chi ? h * (c - clo) / (chi - clo) : h;
        }
        const float fx = k60(h + (1 - h) * cs.u, dt), fy = k60(v + (1 - v) * cs.u, dt);
        const V3 n = v3(cs.c.x + (f.x - cs.c.x) * fx, cs.c.y + (f.y - cs.c.y) * fy, cs.c.z + (f.z - cs.c.z) * fx);
        const float len = lc + k60(0.4f, dt) * (lf - lc), nl = v3dist(n, d);
        cs.c = nl > 1e-5f ? v3add(d, v3scale(v3sub(n, d), len / nl)) : n;
    }
    const V3 fw = v3sub(d, cs.c);
    cs.yaw = yaw_of(fw, cs.yaw), cs.pitch = pitch_of(fw);
    /* the last cast clamps the shown position only; the eye drawn stays CAM_WALL in front of the wall */
    const float cl = v3len(fw);
    const V3 u = cl > 1e-5f ? v3scale(fw, -1 / cl) : back;
    cs.cd = v3add(d, v3scale(u, cast_len(d, u, cl, CAM_CAST_R, 1e-5f, col_ok, 1)));
    cs.eye_d = cast_len(d, u, cl, CAM_WALL, 0.2f, col_ok, 0);
    if (cs.eye_d > cl)
        cs.eye_d = cl;
}

V3 cam_shown(void) { return cs.cd; }

/* The bow's aim camera (DSR's ChrAimCam: update FUN_140231620, constructor FUN_140231400; ChrCam FUN_1402348E0 picks
 * it while PlayerIns+0x2A6 bit 4 is set, the player's aim mode, player_bow.c). Entering, it takes the follow camera's
 * yaw and pitch; leaving, the follow camera takes its own (followcam +0x148 / +0x14C). Each change blends the two
 * cameras over 0.2 s (ChrCam +0x8C), here the eye, the look direction and the field of view. Its eye: the player's
 * feet + 0.26 m along the camera's right + 1.53 m up - 0.6 m along its forward (FUN_140232180); the field of view
 * 10 + 15 x zoom deg (+0x134 / +0x138; the zoom starts at 1, the d-pad up / down move it: aim_step); the right stick turns
 * it at lerp(20, 100, s^2) deg/s per axis (s = the camera speed option / 10, 0.5 by default: 40), times the field of
 * view / 25 deg; the pitch is clamped to +35 / -40 deg (+0xF0 / +0xF4; which is up is OPEN: here 35 down, 40 up, as
 * the follow camera's -40 up). Not modelled: the eye's smoothing (+0xD0 / +0xE0), collision, the mouse branch. */
#define AIM_BLEND 0.2f
#define AIM_ZOOM_RATE 6.0f  /* per s: 0.1 per 60 Hz frame */
#define AIM_ZOOM_MIN 0.3f
#define ST_HAWK 168  /* the Hawk Ring: all the way in, to 0 (FUN_140231620) */
#define AIM_RATE (40 * DEG)
#define AIM_DOWN (35 * DEG)
#define AIM_UP (-40 * DEG)
#define FOLLOW_FOV (43 * DEG)
static struct {
    int on;
    float w;            /* the blend: 0 the follow camera, 1 the aim camera (ChrCam state 2) */
    float yaw, pitch;   /* pitch > 0 looks down */
    float zoom;
    V3 fwd;
} aim;

int cam_aim_angles(float *yaw, float *pitch)
{
    if (!aim.on)
        return 0;
    *yaw = aim.yaw, *pitch = aim.pitch;
    return 1;
}

int cam_aim_view(float fwd[3])
{
    if (!aim.on || aim.w < 1)
        return 0;
    fwd[0] = aim.fwd.x, fwd[1] = aim.fwd.y, fwd[2] = aim.fwd.z;
    return 1;
}

/* the aim mode switching and the aim camera's stick, before the follow camera's step (which then reads no stick) */
static void aim_step(const Player *pl, float dt)
{
    if (pl->aim && !aim.on) {
        aim.on = 1, aim.yaw = cs.yaw, aim.pitch = clampf(cs.pitch, AIM_UP, AIM_DOWN), aim.zoom = 1;
    } else if (!pl->aim && aim.on) {
        aim.on = 0;
        const V3 d = v3add(cs.s, v3(0, CAM_PIVOT_Y, 0));
        cs.yaw = cs.yor = aim.yaw, cs.pitch = cs.por = cs.pmem = aim.pitch;
        cs.c = cs.cd = v3sub(d, v3scale(dir_of(aim.pitch, aim.yaw), CAM_DIST));
        cs.e = v3sub(d, v3scale(dir_of(0, aim.yaw), 0.9f * CAM_DIST));
    }
    aim.w = clampf(aim.w + (aim.on ? dt : -dt) / AIM_BLEND, 0, 1);
    if (!aim.on)
        return;
    float in[2];
    cam_stick(cs.cx, cs.cy, in);
    const float rate = AIM_RATE * (10 * DEG + 15 * DEG * aim.zoom) / (25 * DEG);
    aim.yaw = wrapa(aim.yaw + rate * in[1] * dt);
    aim.pitch = clampf(aim.pitch + rate * in[0] * dt, AIM_UP, AIM_DOWN);
    cs.cx = cs.cy = 0;
    /* the zoom (+0x13C): 0.1 per 60 Hz frame while the d-pad's up (in) / down (out) is held, within [0.3 (+0x140), 1]
     * (live DSR, the Longbow: up held takes 1 -> 0.3 in 7 frames, down back; the field of view 10 + 15 x zoom deg) */
    const float z0 = aim.zoom;
    aim.zoom = clampf(aim.zoom + AIM_ZOOM_RATE * cs.zoom_in * dt, sp_state(combat_player(), ST_HAWK) ? 0 : AIM_ZOOM_MIN, 1);
    if (aim.zoom != z0 && test_active())
        printf("camera: aim zoom %.2f (fov %.1f deg)\n", aim.zoom, 10 + 15 * aim.zoom);
}

/* the shown camera blended toward the aim camera by aim.w, and the field of view */
static void aim_blend(const Player *pl, V3 *eye, V3 *target)
{
    if (aim.w <= 0) {
        r_camera_fov(0);
        return;
    }
    const V3 f = dir_of(aim.pitch, aim.yaw), right = v3(cosf(aim.yaw), 0, -sinf(aim.yaw));
    const V3 ae = v3add(pl->pos, v3add(v3scale(right, 0.26f), v3sub(v3(0, 1.53f, 0), v3scale(f, 0.6f))));
    const V3 ff = v3norm(v3sub(*target, *eye));
    aim.fwd = f;
    *eye = v3add(*eye, v3scale(v3sub(ae, *eye), aim.w));
    *target = v3add(*eye, v3scale(v3norm(v3add(ff, v3scale(v3sub(f, ff), aim.w))), 4));
    r_camera_fov(FOLLOW_FOV + (10 * DEG + 15 * DEG * aim.zoom - FOLLOW_FOV) * aim.w);
}

static int view_ok;
static V3 view_eye, view_fwd;
int cam_view(float eye[3], float fwd[3])
{
    eye[0] = view_eye.x, eye[1] = view_eye.y, eye[2] = view_eye.z;
    fwd[0] = view_fwd.x, fwd[1] = view_fwd.y, fwd[2] = view_fwd.z;
    return view_ok;
}

void cam_follow(const Player *pl, float cam_yaw, float cam_pitch, float dt, int col_ok, float *cam_y, float *cam_dist,
                V3 *eye, V3 *target)
{
    if (test_cam_held() || test_build_cam()) {  /* a test script's camera (a recording's tape) or a check build's:
                                                * placed as given, no camera state */
        row_step(dt, 0);
        float ky = 1 - expf(-dt / 0.15f);
        *cam_y = fabsf(pl->pos.y - *cam_y) > 3 ? pl->pos.y : *cam_y + (pl->pos.y - *cam_y) * ky;
        *target = v3(pl->pos.x, *cam_y + CAM_PIVOT_Y, pl->pos.z);
        const float d = test_build_cam_dist(CAM_DIST);
        *eye = v3add(*target, v3(-sinf(cam_yaw) * cosf(cam_pitch) * d, sinf(cam_pitch) * d,
                                 -cosf(cam_yaw) * cosf(cam_pitch) * d));
        float want = d;
        ColHit ch;
        float ray0[3] = {target->x, target->y, target->z}, ray1[3] = {eye->x, eye->y, eye->z};
        if (col_ok && col_ray(ray0, ray1, COL_SOLID, &ch))
            want = ch.t * d - CAM_WALL > 0.2f ? ch.t * d - CAM_WALL : 0.2f;
        *cam_dist = want < *cam_dist ? want : *cam_dist + 4.0f * dt > want ? want : *cam_dist + 4.0f * dt;
        *eye = v3add(*target, v3scale(v3sub(*eye, *target), *cam_dist / d));
        cs.want = cs.r3_want = 0, cs.snap_req = 0;
        r_camera_fov(0);
    } else {
        aim_step(pl, dt);
        int snap = 0;
        if (!cs.ok) {
            if (cs.held) {  /* handed over from a test script's camera: a load's snap (the orbit level, the pitch
                             * memory 0), the shown camera at the given view (DSR's still settling toward level
                             * after a load: live DSR fc_wall150_*) */
                const V3 d = v3add(pl->pos, v3(0, CAM_PIVOT_Y, 0));
                cs.s = cs.ppos = pl->pos, cs.por = cs.pmem = 0, cs.yor = cam_yaw;
                cs.c = cs.cd = v3sub(d, v3scale(dir_of(cam_pitch, cam_yaw), CAM_DIST));
                cs.e = v3sub(d, v3scale(dir_of(0, cam_yaw), 0.9f * CAM_DIST));
                cs.yaw = cam_yaw, cs.pitch = cam_pitch, cs.w = cs.u = cs.ut = cs.ramp = 0, cs.latch = cs.turn = 0;
                cs.ok = 1, cs.held = 0;
            } else {
                snap = 1;
            }
        } else if (cs.snap_req || v3dist(cs.ppos, pl->pos) > 3) {
            snap = 1;  /* a spawn, respawn or warp (player_stand), or a jump of 3 m in a frame (event warps) */
        }
        if (snap)  /* (the request is used up: left set, every frame after a respawn snapped behind the player, and a
                    * sideways stick spun the player in place) */
            cs.s = pl->pos, cs.snap_req = 0;
        /* the lock and the R3 turn as the lock-on manager left them last frame (live DSR lk_walk_90: the camera
         * starts its swing the frame after the lock byte) */
        cs.locked = cs.want && !snap;  /* (with cs.lp, last frame's point: replaced after the step) */
        /* (the manager stops asserting the lock on the R3 press that lets it go: live DSR fcl_release, the camera
         * free on the frame the lock byte drops, not the strafes' frame after it) */
        float lp[3];
        const int any = player_lock_target(pl, lp), want = any && pl->lock && !pl->lock_rel;
        /* DSR's update runs once a 60 Hz frame: a longer frame runs it that many times, the player's position
         * interpolated (the factors, the stick's ramp and the trail stay DSR's own) */
        const int n = dt * 60 < 1.5f ? 1 : dt * 60 > 3.5f ? 4 : (int)(dt * 60 + 0.5f);
        const V3 p0 = snap ? pl->pos : cs.ppos;
        for (int i = 1; i <= n; i++) {
            cam_step(v3add(p0, v3scale(v3sub(pl->pos, p0), (float)i / n)), pl->yaw, dt / n, col_ok, snap && i == 1);
            cs.r3_want = 0;  /* (the turn arms once) */
        }
        cs.ppos = pl->pos;
        cs.r3_want = cs.r3 && !any;
        cs.want = want;
        if (want)
            cs.lp[0] = lp[0], cs.lp[1] = lp[1], cs.lp[2] = lp[2];
        cs.ok = 1;
#ifdef LAB  /* LAB_CAMST=1: the camera's state each frame (comparing it with a recording's cam_* columns) */
        if (getenv("LAB_CAMST"))
            printf("camst S %.3f %.3f %.3f E %.3f %.3f %.3f C %.3f %.3f %.3f Cd %.3f %.3f %.3f P %.4f Y %.4f m %.4f "
                   "w %.3f u %.3f pl %.3f %.3f %.3f\n", cs.s.x, cs.s.y, cs.s.z, cs.e.x, cs.e.y, cs.e.z, cs.c.x, cs.c.y,
                   cs.c.z, cs.cd.x,
                   cs.cd.y, cs.cd.z, cs.por, cs.yor, cs.pmem, cs.w, cs.u, pl->pos.x, pl->pos.y, pl->pos.z);
#endif
        *cam_y = cs.s.y;
        *target = v3add(cs.s, v3(0, CAM_PIVOT_Y, 0));
        *cam_dist = cs.eye_d;
        *eye = v3add(*target, v3(-sinf(cs.yaw) * cosf(cs.pitch) * cs.eye_d, sinf(cs.pitch) * cs.eye_d,
                                 -cosf(cs.yaw) * cosf(cs.pitch) * cs.eye_d));
        aim_blend(pl, eye, target);  /* the bow's aim camera, blended in or out */
    }
    {  /* the view the lock-on manager reads next frame: DSR's shown camera (a test script's: the eye as placed) */
        const V3 f = v3sub(*target, *eye);
        const float l = v3len(f);
        if (l > 1e-5f)
            view_fwd = v3scale(f, 1 / l), view_eye = cs.held ? *eye : cs.cd, view_ok = 1;
    }
    test_build_camera(eye, target);  /* ENEMY_VIEW check build */
    r_camera(*eye, *target);
}
