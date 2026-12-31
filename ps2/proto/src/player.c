/* The player: its frame (player_update), the pad's requests, and the actions the ESD plays.
 *
 * Timing, cancel windows, hit windows, root motion, loop speeds and attack stamina come from the game's own files via
 * player_data.h (tools/export_player.py). Which action runs when (R1 chain, roll, backstep, jump, rolling / running
 * attacks) is decided by c0000.esd through the ESD runtime (esd.c): this file turns the pad into the request slots the
 * ESD reads (f100 / f102 / f108) and plays what the ESD asks for. The rest of the player is split by subject:
 * player_loco.c (walk / run / dash and turning: DSR's WalkAnim / TurnAnim, which run while the ESD enables them,
 * c1_101), player_move.c and pxproxy.c (the move through DSR's character proxy), player_esd.c (the request model, the
 * env functions and commands), player_stamina.c, player_draw.c; player_i.h is what they share.
 *
 * notes/MOVEMENT.md describes the whole and gives the evidence for each rule. Comments here use its labels: an exe
 * address is READ (code) or CONST (a stored value), "live DSR" is LIVE (measured on the running game), EMPIRICAL a rule
 * fitted to live measurements whose mechanism was not found, DERIVED computed from those, ASSUMED a guess (with its
 * notes/TECH_DEBT.md row), OPEN not known. */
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
#include "itemuse.h"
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
#include "drawgrp.h"

/* Action costs come from the ESD itself: c1_1001(n) = AddStamina (FUN_14038dae0 case 0x3E9), rolls -30, backstep
 * -20, jump -30; its roll/backstep transitions require f1001() > 10 */
#define STEP_RELEASE_MIN 9     /* FUN_140398920 registers the roll on release only with stamina > 9 */

#define DASH_RUN_TIME 0.3f     /* WalkAnim_Twist FUN_1403a5030: run gait for > 0.3 s (0x1412E9AAC) before dashing */

#define ROLL_TAP 0.40f         /* FUN_140398920: Circle held > 0.4 s (0x141A2C0A0) = dash request, shorter = roll */

/* Measured in DSR (scripted recordings, three identical frame-locked runs each): an armed backstep (stick centred at
 * the press) fires 8 DSR frames after the press if Circle is still held; the roll direction is the stick over the
 * release frame and the 4 frames before it, as a max decayed 0.9 per 60 Hz frame */
/* the backstep's box: FUN_140398920 arms it at the press, and takes it over a roll at the release, with both stick axes
 * (the rescaled stick, its smaller axis zeroed) within 0.45 (DAT_141A2C09C); the roll memory's decayed stick counts
 * only beyond it (0.9^k > 0.45 up to 7 frames: the live 7 / 8-frame boundary). Live DSR backsteps with the stick at
 * 0.40-0.48 (walking), where a centred-stick test rolls */
#define STEP_BOX 0.45f

#define STEP_HOLD (8.0f / 60)  /* = FUN_140398920's 0.12 s timer (DAT_141A2C0B4) run down at 60 Hz: the 8th frame */

#define ROLL_MEM_AGE (4.0f / 60)

#define ROLL_MEM_DECAY 0.9f

#define DEATH_T 5.4f           /* live DSR: s from the moment of death to the souls' loss and the fade to the load */
#define DEATH_KEPT_T 4.7f      /* the same when a ring or an effect keeps them */
#define HALF_DSR_FRAME (0.5f / 60)

/* Turning on the spot without lock-on (TurnAnim's free path FUN_1403A0440): standing (no move input) for more than
 * TURN_STILL and the stick more than TURN_LARGE (strictly) from the facing plays a00 620, which ignores the stick until
 * it ends or its move cancel (flag 11, 0.233 s) meets a held stick: then the rest of the angle snaps and the run starts
 * at full speed (loco_cut). Its rotation and backward motion are its own root motion, the same to the 60 Hz frame as
 * live DSR (138-180 deg right, 160 left, held or flicked 2 / 5 frames) */
#define TURN_LARGE 2.3562f

#define TURN_STILL 0.2f

/* Walk / run (WalkAnim_Twist +0x21C / +0x220) on the move vector's length (input_move): run above RUN_ON, kept down to
 * RUN_OFF, and under it the run holds RUN_HOLD before the walk (+0x270). Live DSR: the stick's run threshold between
 * 0.93 and 0.94 raw (0.938 here), the walk loop 7 frames after the stick drops to 0.5; centring the stick ends the run
 * at once */
#define RUN_ON 0.98f

#define RUN_OFF 0.96f

#define RUN_HOLD 0.1f

/* The run / dash quick turn (TurnAnim, 0x141A2C154 / 158): the stick heading jumping more than QUICK_TURN between two
 * frames while running (run time > QUICK_RUN_T) or dashing sets ctx+0x1DC bit 1 / 0 for the ESD (f253 / f211: group 0
 * state 38 plays a00 640, state 37 a00 610) and keeps last frame's facing; the dash side wants the dash timer at
 * QUICK_DASH_T */
#define QUICK_TURN (105.0f * PI / 180.0f)

/* a swing out of the forward clip's sector: WalkAnim picks its directional clip by the stick against the facing, cos
 * of PI / 4 (DAT_14132BD00, FUN_1403A3480 / FUN_1403A3A10; live DSR: a 45 deg swing runs on, 46 restarts) */
#define RUN_SWING (45.0f * PI / 180.0f)

#define QUICK_RUN_T 0.2f

/* Locked on, the directional clips (WalkAnim FUN_1403A5030, +0x20C / +0x210): forward under STRAFE_EDGE + STRAFE_MARGIN
 * from the facing when last frame's class was forward, else under STRAFE_EDGE - STRAFE_MARGIN; back past 180 deg less
 * the same (+0x214 / +0x218) */
#define STRAFE_EDGE (60.0f * PI / 180.0f)
#define STRAFE_MARGIN (5.0f * PI / 180.0f)

/* Locked on and standing (TurnAnim FUN_14039FCC0): the facing stays while the target is within LOCK_TURN_MIN of the
 * facing the standing began with (pi / 2, 0x141615C70; the head turns to it, player_draw); from there a turn clip, its
 * root turning the character: turnL / R under LOCK_TURN_LARGE (150 deg, 0x141330FC8), largeTurnL / R from it */
#define LOCK_TURN_MIN (PI / 2)
#define LOCK_TURN_LARGE 2.6179939f

/* The Master SpinJoint (WalkAnim_Twist FUN_1403A6170 / FUN_1403A5BE0): its angle closes on its target (the locked
 * move's A, else 0: WalkAnim off or idle) by TWIST_RATE (+0x208, 0.35) per 60 Hz frame, and the root motion turns with
 * it (live DSR: the back-left roll out of a back strafe leaves along the stick for its first frames, then straight
 * back; a side strafe's stop drifts from the stick's 95 deg back to the clip's 90) */
#define TWIST_RATE 0.35f

void twist_step(Player *p, float target, int at_once, float dt)
{
    if (p->twist_done)
        return;
    p->twist_done = 1;
    /* the joint closes on the target of the frame before (live DSR lk_runcircle_cw: the motion swings onto a new
     * class's clip a frame after it starts and trails the circling stick by a frame; lk_switch_lr: no swing on a
     * straight reversal; lk_roll_135: a roll out of a strafe keeps its A a frame), at_once on this frame's: the first
     * A from standing, and 0 when the walk stops (WalkAnim_Twist zeroes the joints when the strafe ends, lk_run_135) */
    const float to = at_once ? target : p->twist_to;
    p->twist_to = target;
    p->twist += wrap(to - p->twist) * (1 - powf(1 - TWIST_RATE, dt * 60));
}

/* locked on, the back and side rolls want stamina over this (FUN_140398920 step 6: PlayerIns+0x3F8 > 9) */
#define LOCK_ROLL_STAMINA 9

int in_window(int anim, int type, float t)
{
    const AnimData *a = &anims[anim];
    for (int i = 0; i < a->nwin; i++)
        if (a->win[i].type == type && t >= a->win[i].start && t < a->win[i].end)
            return 1;
    return 0;
}

/* a TAE window over the frame's anim time range (t0, t1], DSR's event test (FUN_140444780: start <= t_now and
 * t_prev < end), as the request layer's flag_on: on through the frame its end falls in, where in_window's point test
 * at t1 was a frame short (TECH_DEBT esd-18). A 30 Hz frame is on when either of DSR's two 60 Hz frames in it is.
 * The windows lie on the frame grid: 1e-4 s on both sides takes a float sum of the anim clock that lands a hair off a
 * start or an end as on it (the rolls' flag 8 ends at 11 / 30 s: on through the frame at 0.367 s, 11 frames at
 * 30 Hz from the anim's first update, live DSR's 22 at 60; the point test gave 10). t0 > t1 (a new anim this frame):
 * the point test at t1 */
static int in_window_range(int anim, int type, float t0, float t1)
{
    if (t0 > t1)
        return in_window(anim, type, t1);
    const AnimData *a = &anims[anim];
    for (int i = 0; i < a->nwin; i++)
        if (a->win[i].type == type && a->win[i].start <= t1 + 1e-4f && t0 + 1e-4f < a->win[i].end)
            return 1;
    return 0;
}

/* a TAE flag window as an action's turning reads it: on the anim time the frame began at, the end inclusive (live DSR
 * lk_roll_90 / lk_dash_90: a00 703, flag 7 over 0.133 - 0.6, turns through its 9th frame and again from its 39th) */
static int in_window_turn(int anim, int type, float t_prev)
{
    const AnimData *a = &anims[anim];
    for (int i = 0; i < a->nwin; i++)
        if (a->win[i].type == type && t_prev >= a->win[i].start - 1e-4f && t_prev <= a->win[i].end + 1e-4f)
            return 1;
    return 0;
}

/* DSR's lock-on manager (LockTgtManImp, constructor FUN_14040AD70; combat.c has the pick) */
#define LOCK_CHEST_Y 1.2f    /* the chest: 0.8 x the 1.5 m capsule (+0x1514, ChrProxy+0x224) */
#define LOCK_DEATH_T 0.8f    /* 0x141A2D7E0: a dead or unlockable target stays locked this long */
#define LOCK_SW_PUSH 0.95f   /* 0x141340A58: the stick's switch */
#define LOCK_SW_REARM 0.5f   /* 0x141615C68: under it the switch re-arms at once */
#define LOCK_SW_COOL 0.5f    /* FUN_14040C2C0: +0x1440 after a switch */
#define LOCK_RANGE0 15.0f    /* +0x152C before any row (the constructor) */
/* TAE ChrActionFlag 55 (FUN_140340580 case 0x37: ctx+0xA0 bit 22), on the player's throws and critical hits, given
 * (each weapon's ripostes and backstabs, a2x 3201-3203 / 3400-3402 / 4400-4402) and taken (a00 6000-6221, 6960,
 * 9000-9463): while it is on, the camera step FUN_14024F6B0 zeroes the lock request (+0x1431, 0x14024FD5C) that the
 * pass copies into the lock (+0x1430): no lock starts and a held one drops, with no auto lock-on re-pick (that needs
 * the lock on). No fall, jump or other c0000 anim carries it: DSR locks on in the air. */
#define LOCK_OFF_FLAG 0x400000u
/* which of the floor part's two LockCamParamIDs: the map block's slot (FUN_14024F6B0; 0 from the load, EMEVD 2008[03]
 * sets 1 in Anor Londo after Gwynevere and around Izalith's boss: not wired, no ported map uses it, TECH_DEBT esd-7);
 * an id the param lacks (-1) is row 0 */
#define LOCKCAM_SLOT 0
#define LOCKCAM_ID(ids) ((ids)[LOCKCAM_SLOT])
/* DSR's auto lock-on option (LockTgtManImp +0x1571, copied each frame from the options byte +0x15): when the target
 * is lost, 1 moves the lock to the best other target, 0 drops it (live DSR: both). It is the game option "Auto
 * Lock-On", ON by default; 0 here, as in the reference save (TECH_DEBT esd-17). Test scripts: "option autolock 1" */
int player_lock_auto = 0;

/* (aiming a bow there is no lock, and the locked locomotion's strafes and turns keep to the aim: a point far along the
 * aim camera's yaw stands in for the target, ASSUMED: DSR's WalkAnim under the aim was not decoded) */
#define AIM_POINT 100.0f
int player_lock_target(const Player *p, float out[3])
{
    if (p->aim) {
        out[0] = p->pos.x + sinf(p->aim_yaw) * AIM_POINT, out[1] = p->pos.y + COMBAT_LOCK_Y;
        out[2] = p->pos.z + cosf(p->aim_yaw) * AIM_POINT;
        return 1;
    }
    const CombatChr *c = p->lock ? p->lock : p->lock_keep;
    if (!c)
        return 0;
    if (!combat_lock_point(c, p->lock ? p->lock_pt : p->lock_keep_pt, out))
        out[0] = c->pos[0], out[1] = c->pos[1] + COMBAT_LOCK_Y, out[2] = c->pos[2];
    return 1;
}

/* The LockCamParam row of the collision part under the player (drawgrp.c dg_floor_lockcam; FUN_14040B0F0: an
 * override if set, else the floor part's id, else row 0): the lock-on's range and the follow camera's values */
static const LockCamRow *lockcam_row(void)
{
    int ids[2];
    dg_floor_lockcam(ids);
    const int id = LOCKCAM_ID(ids);
    const LockCamRow *r0 = NULL;
    for (int i = 0; player_data && i < player_data->nlockcam; i++) {
        if (player_data->lockcam[i].id == id)
            return &player_data->lockcam[i];
        if (player_data->lockcam[i].id == 0)
            r0 = &player_data->lockcam[i];
    }
    return r0;
}

int player_lockcam(float v[6])
{
    const LockCamRow *r = lockcam_row();
    if (!r)
        return -1;
    v[0] = r->lock_range, v[1] = r->cam_dist, v[2] = r->org_y, v[3] = r->rot_min_x, v[4] = r->shift_ratio;
    v[5] = r->fov_y;
    return r->id;
}

void player_init(Player *p)
{
    *p = (Player){0};
    p->stamina = p->stamina_max = chr_stats.valid ? chr_stats.stamina_max : stamina_max_for(START_END);
    p->hp_own = chr_stats.valid ? chr_stats.own.hp : combat_player_hp_max();
    p->hp = p->hp_max = combat_player_hp_max();  /* CalcCorrectGraph row 100 at VIT (FUN_1402df9a0): 594 */
    p->state = ST_IDLE;
    p->ovl_anim = p->motion_mode = -1;
    p->strafe_cls = -1;
    p->hold_style = 1;
    p->fwd_flick = 1;
    for (int i = 0; i < REQ_SLOTS; i++)
        p->hold_time[i] = -1;
    p->loco = ANIM_WALK;
    p->gait = p->gait_prev = -1;
    p->lb_act = -1;
    p->sync_b = -1, p->sync_rate = 1;
    p->esd_loco = 1;
    /* c0000.esd, packed by tools/export_esd.py; the blob stays allocated for the ESD tables */
    static void *blob;
    if (!blob) {
        Pack pk;
        if (pack_open(&pk, PACK_ROOT "c0000.pak")) {
            blob = pack_load_static(&pk, "esd.bin", 0);  /* boot lifetime (src/mem.h) */
            pack_close(&pk);
        }
        esd_ok = esd_load(&esd_prog, blob);
    }
    esd_ctx_init(&esd, &esd_prog, ESD_PLAYER, p, player_esd_env, player_esd_cmd);
    esd_start(&esd);
}

float win_start(int anim, int type)
{
    const AnimData *a = &anims[anim];
    for (int i = 0; i < a->nwin; i++)
        if (a->win[i].type == type)
            return a->win[i].start;
    return -1;
}

/* the drawn pose's fade-in for anims with no TAE event 16 and no ESD blend argument (damage, riposte, events):
 * ASSUMED (the old crossfade's) */
#define POSE_BLEND_NONE 0.15f

/* The action's stamina leaves at each AttackBehavior / PCBehavior event as it fires, that event's row (live trace: a23
 * 3000's 20 at 0.534 s, its event at 0.533 s; a two-event attack pays twice: Ghost Blade R2 a120 3300 15 + 15, live
 * DSR 2026-12-11; TECH_DEBT esd-3); an action cut before an event never pays it (stamina_due_tick) */

void start_anim(Player *p, PlayerState st, int anim, int stamina_cost)
{
    /* the pose it fades from (combat.c's launch pose): the playing action, or the one an ESD stop ended this frame
     * (a state's exit c1_3(-1) before the next state's entry c1_3: the bow's hold 5510 -> the shot 4000) */
    const int acting = p->state == ST_ATTACK || p->state == ST_ROLL || p->state == ST_JUMP || p->state == ST_LAND;
    if (acting && p->anim >= 0)
        p->fade_anim = p->anim, p->fade_t = p->t;
    else if (!p->fade_stop)
        p->fade_anim = -1;
    p->fade_stop = 0;
    if (!IS_QTURN(anim) && p->nlb) {  /* the action replaces the locomotion's clips (drawn fading out under it) */
        memcpy(p->lb_left.lb, p->lb, sizeof p->lb_left.lb);
        p->lb_left.n = p->nlb, p->lb_left.serial = p->anim_serial + 1;
        p->lb_left.stand_stop = p->stand_stop, p->lb_left.stop_anim = p->stop_anim;
        p->lb_left.stand_t = p->stand_t, p->lb_left.idle_t = p->idle_t;
        p->nlb = 0;
    }
    p->state = st;
    p->anim = anim;
    p->t = 0;
    p->speed = 0;
    p->anim_serial++;
    p->stand_stop = 0;  /* (standing after an action is the idle) */
    p->idle_t = 0;  /* (the idle clip starts again when the action ends: live anim pool, a00 0 enters at its time 1/60
                     * the frame after a landing; it had run on from boot, its head turned anywhere) */
    p->pose_blend = anims[anim].blend >= 0 ? anims[anim].blend : POSE_BLEND_NONE;
    p->sync_b = -1, p->sync_w = 0, p->sync_rate = 1;
    p->chain_next = 0;  /* (a new action ends a run-up's pending attack) */
    p->loco_pending = 0;
    p->loco_cut = 0;
    p->turning = 0; /* (an action cuts a large turn short; the turn sets it again after starting its anim) */
    p->anim_src = 2;  /* the engine, unless the ESD's command marks it (player_esd_cmd) */
    anim_set_hand(p, HAND_R);  /* (the ESD's c1_3 sets the requested hand after this) */
    p->stamina_due = stamina_cost > 0, p->stamina_paid = 0;
}

/* Locked on, standing (TurnAnim FUN_14039FCC0's standing path): the reference facing is taken on the first standing
 * frame; the target's heading LOCK_TURN_MIN or more from it plays the turn clip of its side and size (played as the
 * large turn and the landings are: engine-driven, its root turning the character, ended by its end or a move cancel);
 * under it nothing turns */
void lock_turn(Player *p, float want)
{
    if (!p->lock_ref_on)
        p->lock_ref = p->yaw, p->lock_ref_on = 1;
    const float d = wrap(want - p->lock_ref), ad = fabsf(d);
    if (ad < LOCK_TURN_MIN)
        return;
    /* (the side by the clips' own rotation: the one that turns the way the target is) */
    const int small[2] = {loco_clip(p, ANIM_LOCK_TURN_L), loco_clip(p, ANIM_LOCK_TURN_R)},
              large[2] = {loco_clip(p, ANIM_LOCK_TURN_LL), loco_clip(p, ANIM_LOCK_TURN_LR)};
    const int *set = ad < LOCK_TURN_LARGE ? small : large;
    int a = set[0];
    if (model_anim(anims[set[0]].id) < 0 || model_anim(anims[set[1]].id) < 0)
        return;
    if ((root_yaw_at(set[0], anims[set[0]].length) > 0) != (d > 0))
        a = set[1];
    start_anim(p, ST_LAND, a, 0);
    p->lock_ref_on = 0;
}

/* Running jump: Circle released while dashing opens a 0.2 s window (FUN_140398920 +0x340 = 0x3E4CCCCD); pressing it
 * again requests slot 42 -> ESD group 1 state 36: f1001() > 10, c1_1001(-30), anim f110(5) = MoveParam dashEscapeF */
#define JUMP_WINDOW 0.2f

/* ...and only from a dash, as FUN_14037BB60 tells it: WalkAnim dashing with its dash timer over 0.3 s (DAT_1412E9AAC);
 * a shorter dash's re-press is a roll (live DSR: 0.17 s of dash, Circle again -> a00 700) */
#define DASH_STATE_T 0.3f

/* the dash's quick turn wants the dash timer at 0.4 s or more (TurnAnim FUN_140381FE0 / FUN_14039F980) */
#define QUICK_DASH_T 0.4f

#define JUMP_COST 30

/* Root-motion reduction (TAE 236, FUN_140343660 / FUN_14037c250): delta *= 1 - clamp(v * (1 - mobility), 0, 1);
 * mobility = PlayerIns vtable+0x5A0 FUN_140360bf0 = FUN_1402e1c20(equip weight / max load): < 0.5 -> 0.9,
 * 0.5 -> 0.75, <= 1 -> 0.85, > 1 -> 0.6. Warrior: 21.4 / 52 (max load FUN_140362340 = FUN_1402e19b0, 1.0 x END + 40
 * (0x141A2B354 / 0x141A2B264, read live), x the rings' factor FUN_140403d80, not modelled) */
#define MOBILITY 0.9f

/* Value of a TAE ramp (Grad) of this type at t, or `none` outside every window */
float grad_at(int anim, int type, float t, float none)
{
    const AnimData *a = &anims[anim];
    for (int i = 0; i < a->ngrad; i++) {
        const Grad *g = &a->grad[i];
        if (g->type == type && t >= g->start && t < g->end)
            return g->v0 + (g->v1 - g->v0) * (t - g->start) / (g->end - g->start);
    }
    return none;
}

int playing_anim(const Player *p)
{
    return p->state == ST_ATTACK || p->state == ST_ROLL || p->state == ST_JUMP || p->state == ST_LAND ||
           p->state == ST_FALL || p->state == ST_DEAD;
}

/* The whiff's swap (combat.c): the playing action goes on as anim from the same time, its pose unbroken (no fade: the
 * two clips agree there), its TAE (cancels, the longer recovery) from now on */
void player_whiff(Player *p, int anim)
{
    printf("player: whiff %d -> %d at %.3f\n", anims[p->anim].key, anims[anim].key, p->t);
    snd_anim_carry(SND_OWNER_PLAYER, anims[p->anim].key, anims[anim].key);  /* (the same swing goes on: no cue again) */
    p->anim = anim;
    p->pose_blend = 0;
    /* its behaviour events before now were the attack's, paid once (live DSR: one stamina drop per whiffed swing,
     * weapons/live matrix: the Hand Axe's R2 50, not 50 + 50) */
    p->stamina_paid = 0;
    for (int w = 0; w < anims[anim].nwin && w < 64; w++)
        if (anims[anim].win[w].start <= p->t)
            p->stamina_paid |= 1ull << w;
}

/* For combat.c: the TAE id of the attack animation playing, or -1 */
int player_attack_anim(const Player *p)
{
    return p->state == ST_ATTACK ? p->anim : -1;
}

int esd_action(const Player *p) { return p->state == ST_ATTACK || p->state == ST_ROLL || p->state == ST_JUMP; }
int player_free(const Player *p) { return (p->state == ST_IDLE || p->state == ST_MOVE) && !p->airborne && p->ovl_anim < 0; }

/* The guard raised (the ESD's upper-body guard anims on layer 4, not yet the lowering 101 / 116): DSR's anim pool
 * excludes the fading-out clips from the root motion then (pool byte +0x7C 0 from the guard's first frame to its
 * release, live DSR running under the guard), so a start under the guard is at the loop's full speed from its second
 * frame (the standing clip fading out no longer counts), as an ESD action's first frames are */
static int guard_up(const Player *p)
{
    /* (and the lowering's first frame: the pool's byte goes back to 1 a frame after the release, live) */
    const int o = anim_base(p->ovl_anim);
    return p->ovl_anim >= 0 && ((o != ANIM_GUARD_END && o != ANIM_GUARD_MOVE_END) || p->ovl_t < HALF_DSR_FRAME);
}

/* c1_12's second clip (the landings: 1755 with 1760 by the equip load). DSR's f272 (FUN_1403607B0) is the load
 * percentage of FUN_1402DF510 (inventory weight / max load x 100 x a ring factor, not modelled) truncated to an
 * integer, / 100, clamped to 0..1; the pair is time-synced (Havok's sync blend): length (1 - w) LA + w LB, each clip
 * at its own length's share of it, so the first clip's time runs at LA / that */
float esd_f272(void)
{
    if (!chr_stats.valid || chr_stats.equip_max <= 0)
        return 0;
    const float pct = (float)(int)(chr_stats.equip_weight / chr_stats.equip_max * 100.0f) / 100.0f;
    return pct < 0 ? 0 : pct > 1 ? 1 : pct;
}

/* The roll direction from the stick memory: the strongest stick of the frames within ROLL_MEM_AGE (this frame
 * included), its tilt decayed ROLL_MEM_DECAY per 60 Hz frame of age; 0 when none of them left the dead zone */
static int roll_memory(const Player *p, float *yaw)
{
    float best = 0;
    int k = -1;
    for (int i = 0; i < 6 && p->stick_mem_age[i] < ROLL_MEM_AGE + HALF_DSR_FRAME; i++) {
        float v = p->stick_mem_tilt[i] * powf(ROLL_MEM_DECAY, p->stick_mem_age[i] * 60);
        if (p->stick_mem_tilt[i] > 0 && v > STEP_BOX && v > best)
            best = v, k = i;
    }
    if (k < 0)
        return 0;
    *yaw = p->stick_mem_yaw[k];
    return 1;
}

/* Locked on, the roll's request slot (FUN_140398920 steps 1, 3, 6): the stick memory per axis in the camera's frame (no
 * turn into the character's while locked): each frame keeps its larger axis only, each axis its strongest decayed
 * sample (F forward, L lateral); then the lateral wins only if |F| + 0.1 < |L| (live DSR: a 45 deg stick rolls forward,
 * lk_roll_45 a00 700, and a 135 deg one back, lk_roll_135 a00 701), and F > thr -> 15, L > thr -> 18 (right),
 * L < -thr -> 17, F < -thr -> 16, F tested first. thr (0x141C78AD8) was not read: ASSUMED the stick box STEP_BOX, as
 * the roll's own trigger here (TECH_DEBT esd-7). Returns 0 when no axis passes it */
static int roll_slot_locked(const Player *p)
{
    float F = 0, L = 0;
    for (int i = 0; i < 6 && p->stick_mem_age[i] < ROLL_MEM_AGE + HALF_DSR_FRAME; i++) {
        /* (the stick's own axes: a tie, the 45 deg diagonals, keeps the forward one) */
        const float w = powf(ROLL_MEM_DECAY, p->stick_mem_age[i] * 60), f = w * p->stick_mem_y[i],
                    l = w * p->stick_mem_x[i];
        if (fabsf(f) >= fabsf(l)) {
            if (fabsf(f) > fabsf(F))
                F = f;
        } else if (fabsf(l) > fabsf(L))
            L = l;
    }
    if (fabsf(F) + 0.1f < fabsf(L))
        F = 0;
    else
        L = 0;
    return F > STEP_BOX ? REQ_ROLL_F : L > STEP_BOX ? 18 : L < -STEP_BOX ? 17 : F < -STEP_BOX ? 16 : 0;
}

void player_update(Player *p, const Input *in, float cam_yaw, float dt)
{
    p->twist_done = 0, p->look_t = 0, p->twist_was = p->twist_on, p->twist_on = 0;
    p->fade_stop = 0;
    V3 old = p->pos;
    p->frame_dt = dt;
    p->dash_t = p->state == ST_MOVE && IS_DASH(p->loco) ? p->dash_t + dt : 0;  /* (WalkAnim's dash timer) */
    p->stand_t += dt;
    /* stats / equipment changed in a menu (level up, armour): new maxima at once (chrstat.c) */
    if (chr_stats.valid && (p->hp_own != chr_stats.own.hp || p->stamina_max != chr_stats.stamina_max)) {
        const int more = chr_stats.own.hp - p->hp_own;
        if (p->hp > 0 && more)
            p->hp = p->hp + more > 0 ? p->hp + more : 1;
        p->hp_own = chr_stats.own.hp, p->hp_max += more;  /* (what its effects make of it: speffect.c max_hp) */
        p->stamina_max = chr_stats.stamina_max;
        set_stamina(p, p->stamina);
    }
    /* the move vector (input_move: DSR's dead zone already applied) and its camera-relative heading */
    float tilt = sqrtf(in->mx * in->mx + in->my * in->my);
    if (tilt > 1)
        tilt = 1;
    /* (with the camera of the frame before: DSR moves the character before its camera, so the stick turns by the
     * camera's last heading; live: the camera's drift reaches the facing a frame late through every run) */
    const float cam_used = p->cam_prev_ok ? p->cam_prev : cam_yaw;
    p->cam_prev = cam_yaw, p->cam_prev_ok = 1;
    float stick_yaw = cam_used + atan2f(in->mx, in->my);
    int moving = tilt > 0;
    {   /* f212 forward flick: the stick leaves the dead zone pointing within 45 deg of the facing */
        float d = stick_yaw - p->yaw;
        while (d > 3.14159265f) d -= 6.2831853f;
        while (d < -3.14159265f) d += 6.2831853f;
        if (p->prev_tilt <= 0 && moving && d > -0.785f && d < 0.785f)
            p->fwd_flick = 0;
        else
            p->fwd_flick += dt;
        if (!moving)
            p->fwd_flick = 1;
        p->prev_tilt = tilt;
    }

    /* gait with the exe's walk/run hysteresis and the run's hold (RUN_HOLD: the walk loop shows 7 DSR frames after the
     * stick drops, the 0.1 s and a frame); dashing needs the run gait for > DASH_RUN_TIME */
    p->gait_prev = p->gait;
    if (!moving)
        p->gait = -1, p->run_hold = 0;
    else if (p->gait == 1) {
        if (tilt >= RUN_OFF)
            p->run_hold = 0;
        else if ((p->run_hold += dt) > RUN_HOLD + DSR_FRAME + HALF_DSR_FRAME)
            p->gait = 0, p->run_hold = 0;
    } else
        p->gait = tilt > RUN_ON;
    if (p->aim && p->gait > 0)  /* aiming a bow: walk only (WalkAnim FUN_1403A5030) */
        p->gait = 0, p->run_hold = 0;
    p->run_t = p->gait == 1 ? p->run_t + dt : 0;
    const float still_before = p->still_t;  /* (WalkAnim +0x1C0, as the large turn reads it on the push frame) */
    p->still_t = moving ? 0 : p->still_t + dt;

    /* Circle: tap (release before ROLL_TAP) = roll / backstep, hold = dash, as in DS1; released while dashing and
     * pressed again within JUMP_WINDOW = running jump (FUN_140398920; the DSR L3-jump option is not modelled).
     * Which step, measured in DSR (scripted recordings, frame-locked): a roll goes the way of the stick over the
     * release frame and the 4 DSR frames before it (roll_memory); without one, a backstep only if the stick was centred
     * on the press frame (armed), else nothing. An armed backstep also fires STEP_HOLD after the press while Circle is
     * still held. */
    for (int i = 5; i > 0; i--)
        p->stick_mem_tilt[i] = p->stick_mem_tilt[i - 1], p->stick_mem_yaw[i] = p->stick_mem_yaw[i - 1],
        p->stick_mem_age[i] = p->stick_mem_age[i - 1] + dt, p->stick_mem_x[i] = p->stick_mem_x[i - 1],
        p->stick_mem_y[i] = p->stick_mem_y[i - 1];
    p->stick_mem_tilt[0] = tilt, p->stick_mem_yaw[0] = stick_yaw, p->stick_mem_age[0] = 0;
    p->stick_mem_x[0] = in->mx, p->stick_mem_y[0] = in->my;
    /* the jump (FUN_140398920): Circle down with its hold time (+0x260) above 0 and under the dash threshold while the
     * window (+0x340) is open. The hold time is added at the end of the manipulator's update, so the press frame reads
     * 0 and the jump comes on the next frame (live DSR: pressed on one frame, a00 900 on the next); the window is set
     * on the release frame and counted down at the end of that same frame */
    if (p->jump_window > 0)
        p->jump_window -= dt;
    int roll_pressed = 0, step_back = 0,
        jump_pressed = in->circle && p->circle_held > 0 && p->circle_held < ROLL_TAP && p->jump_window > 0;
    float roll_yaw = stick_yaw;
    int press_roll = 0;
    if (in->circle) {
        if (p->circle_held == 0) {
            p->step_armed = fmaxf(fabsf(in->mx), fabsf(in->my)) <= STEP_BOX, p->step_fired = in->circle_used;
            /* locked on: the roll decision (FUN_140398920 step 6) runs on the press frame and takes the back and
             * side rolls there, with stamina over 9 (live DSR: a00 701 / 703 on the press frame; the forward roll
             * waits for the release, the step 4 path, as unlocked) */
            const int s = p->lock && !in->circle_used && p->stamina > LOCK_ROLL_STAMINA ? roll_slot_locked(p) : 0;
            if (s && s != REQ_ROLL_F)
                press_roll = s, p->step_fired = 1, p->step_armed = 0;
        }
        p->circle_held += dt;
        if (p->step_armed && !p->step_fired && p->circle_held - dt > STEP_HOLD - HALF_DSR_FRAME &&
            p->stamina > STEP_RELEASE_MIN && !roll_memory(p, &roll_yaw))
            step_back = 1, p->step_fired = 1;
    } else {
        if (p->circle_held > 0 && p->circle_held < ROLL_TAP && !p->step_fired && p->stamina > STEP_RELEASE_MIN) {
            if (roll_memory(p, &roll_yaw))
                roll_pressed = 1;
            else if (p->step_armed)
                step_back = 1;
        }
        if (p->circle_held >= ROLL_TAP && p->state == ST_MOVE && IS_DASH(p->loco) && p->dash_t > DASH_STATE_T && moving)
            p->jump_window = JUMP_WINDOW;  /* (the next frame counts it down before the check, as DSR's release frame
                                            * does at its end) */
        p->circle_held = 0, p->step_armed = 0;
    }
    int dashing = in->circle && p->circle_held >= ROLL_TAP && p->gait == 1 && p->run_t > DASH_RUN_TIME &&
                  p->stamina >= 1 && p->dash_lock <= 0;

    /* Pad -> ESD request slots (PadManipulator FUN_140398920 / FUN_140396860: byte +0x84 + slot): R1 = 0, Circle tap
     * with the stick = roll 15 (forward; 16-18 are the lock-on directions), without = backstep 10, the running jump 42.
     * Nothing is requested in the air or while dead. */
    /* lock-on: DSR's lock-on manager, each frame (combat.c combat_lock_frame). R3 locks the best target in range (the
     * last frame's best while it stays in range); with none it turns the camera behind the player (cam_input.c).
     * Locked, the target holds while it stays in range, seen or not. Out of the cones but within 15 m, the lock moves
     * to the best other target, or drops with none. Past 15 m, or 0.8 s after it died or fell more than 0.5 m
     * (0x141A2D7E0, combat_lockable), it is lost: dropped, or moved to the best other target with DSR's auto lock-on
     * option (player_lock_auto). R3 while locked: the lock byte reads 1 on the press frame and 0 from the next, where
     * the locomotion still strafes (live DSR lk_release: the free walk two frames after R3). The right stick, as the
     * camera reads it (the radial 0.37 / 0.95 scale), switches past 0.95 (FUN_14040C150: combat_lock_switch), the lock
     * moving the next frame; then a switch waits 0.5 s unless the stick comes back under 0.5. Live DSR 2026-12-10
     * (hollows warped round the player): the picks, the drop or the jump at 15 m and 0.8 s after a death by the option,
     * the switch's raw edges (0.92 no, 0.93 yes; re-armed at 0.64, not 0.68), the 30-frame repeat of a held stick, up
     * and down on the screen. (DSR runs the pass after the characters move: here before, with the facing and camera of
     * the frame before.) */
    void *keep = 0;
    if (p->lock_rel)
        keep = p->lock, p->lock_keep_pt = p->lock_pt, p->lock = 0, p->lock_rel = 0;
    /* (ctx_a0 is the last frame's here: whether DSR's camera step reads this frame's flags is the open frame order) */
    const int lock_off = (p->ctx_a0 & LOCK_OFF_FLAG) != 0;
    if (lock_off)
        p->lock = 0, p->lock_next = 0;
    const LockCamRow *row = lockcam_row();
    const float range = row ? row->lock_range : LOCK_RANGE0;
    p->lock_range = p->lock_range > 0 ? p->lock_range + (range - p->lock_range) * (1 - powf(0.9f, dt * 60)) : range;
    LockView lv;
    lv.range = p->lock_range;
    lv.facing[0] = sinf(p->yaw), lv.facing[1] = 0, lv.facing[2] = cosf(p->yaw);
    lv.chest[0] = p->pos.x, lv.chest[1] = p->pos.y + LOCK_CHEST_Y, lv.chest[2] = p->pos.z;
    if (!cam_view(lv.eye, lv.fwd))
        for (int k = 0; k < 3; k++)
            lv.fwd[k] = lv.facing[k], lv.eye[k] = lv.chest[k] - 4 * lv.facing[k];
    if (p->lock && p->lock_next)
        p->lock = p->lock_next, p->lock_pt = p->lock_next_pt;  /* last frame's switch */
    p->lock_next = 0;
    CombatChr *cur = p->lock;
    const int r3_lock = in->r3 && !p->lock && !keep && !lock_off;
    int cst, bpt;
    p->lock_dead_t = cur && !combat_lockable(cur) ? p->lock_dead_t + dt : 0;
    const CombatChr *soft =
        p->lock_soft && combat_lock_alive(p->lock_soft) && combat_lockable(p->lock_soft) ? p->lock_soft : 0;
    CombatChr *best = combat_lock_frame(&lv, cur ? cur : soft, cur ? p->lock_pt : p->lock_soft_pt, cur || r3_lock, 0,
                                        dt, &cst, &bpt);
    if (cur) {
        if (cur->dead)  /* (enemy.c lets a dead character's combat slot go at once) */
            cst = p->lock_dead_t < LOCK_DEATH_T ? 2 : 0, best = cst ? cur : best, bpt = cst ? p->lock_pt : bpt;
        else if (!combat_lock_alive(cur))
            cst = 0;  /* gone (its block let it go) */
        else if (p->lock_dead_t >= LOCK_DEATH_T)
            cst = 0;  /* fallen more than 0.5 m, 0.8 s ago */
        if (cst == 0)  /* lost: lockDist counts for nothing in the re-pick (+0x1572) */
            best = player_lock_auto ? combat_lock_frame(&lv, 0, 0, 0, 1, 0, &cst, &bpt) : 0;
        if (best != cur || bpt != p->lock_pt)
            p->lock_dead_t = 0;
        p->lock = best, p->lock_pt = bpt;
    } else {
        if (r3_lock)
            p->lock = best, p->lock_pt = bpt;
        p->lock_soft = best, p->lock_soft_pt = bpt;
    }
    if (p->hp < 0)
        p->lock = 0;
    if (in->r3 && cur)
        p->lock_rel = 1;
    p->lock_keep = keep;
    if (!p->lock) {
        p->lock_cool = 0;
    } else {
        float sx, sy;
        input_move(in->cx, in->cy, &sx, &sy);
        const float sm = sqrtf(sx * sx + sy * sy);
        p->lock_cool = sm < LOCK_SW_REARM ? 0 : p->lock_cool - dt > 0 ? p->lock_cool - dt : 0;
        if (p->lock_cool <= 0 && sm > LOCK_SW_PUSH && !p->lock_rel) {
            int npt;
            CombatChr *n = combat_lock_switch(&lv, p->lock, p->lock_pt, in->cx, -in->cy, &npt);
            if (n)
                p->lock_next = n, p->lock_next_pt = npt, p->lock_cool = LOCK_SW_COOL;
        }
    }
    memset(p->trig, 0, sizeof p->trig);
    /* R1 with a catalyst / talisman / flame in the right hand (two-handing the left one: that one) casts: slot 2, not
     * 0 / 7 (FUN_140396860: byte +0x86 from the right weapon's cast flags, not a bow / crossbow); no spells yet, so
     * group 1 state 132 plays the failed cast c1_3(3, 6299 + f249 x 100) (live DSR: a right catalyst's R1 is a00
     * 6399, no stamina). INFERRED: the cast button is R1 (FUN_1401a4140, encrypted) */
    const ItemWeapon *rw = hand_weapon(p->hold_style == 2 ? HAND_L : HAND_R);
    const int cast_r = rw && (rw->flags & WF_CAST) && rw->category != 10 && rw->category != 11;
    /* R1 also counts in the air: group 0's fall loop (state 15) turns it into the plunging attack (19 / 20) */
    if (p->state != ST_DEAD && in->r1 && !cast_r)
        p->trig[REQ_R1] = 1;
    /* held buttons (FUN_140396860: R1 -> 0 / 7, R2 -> 5, L1 / L2 below) and their hold time (manipulator
     * +0xF0[slot]); a press is held now and not last frame. R1's press stays the r1 edge above. */
    memcpy(p->pad_prev, p->pad_held, sizeof p->pad_held);
    memset(p->pad_held, 0, sizeof p->pad_held);
    if ((in->r1_held || in->r1) && !cast_r)
        p->pad_held[REQ_R1] = 1;
    if ((in->r1_held || in->r1) && cast_r)
        p->pad_held[REQ_CAST_R] = 1;
    if (in->r2_held)
        p->pad_held[REQ_R2] = 1;
    {
        /* L1 / L2 by the left weapon W (two-handing: the held one; an empty hand: Fists), FUN_140396860: with a cast
         * flag (not two-handing the right weapon) L1 casts (slot 3, no spells yet) and sets nothing else; L1 guards
         * (1 + 21) when W can guard or the player two-hands, and is the left attack's 51 unless W can guard (two-handing
         * a weapon without enableGuard sets both: 51 is cleared only by W's guard flag, the two-handed guard comes
         * from FUN_140326300, hold style 2 / 3); L2 parries (20) when W can parry, else 52; 19 (state 55: the left-hand attack) = 51 || 52. INFERRED: the cast button is L1 (the
         * manipulator's cast test FUN_1401A42A0 is in the encrypted pad range) */
        const ItemWeapon *w = hand_weapon(p->hold_style == 3 ? HAND_R : HAND_L);
        const int f = w ? w->flags : 0, two = p->hold_style == 2 || p->hold_style == 3;
        const int cast = (f & WF_CAST) && p->hold_style != 3 && in->l1_held;
        if (cast) {
            p->pad_held[REQ_CAST_L] = 1;
        } else {
            const int guard_w = (f & WF_GUARD) && in->l1_held, parry = (f & WF_PARRY) && in->l2_held;
            p->pad_held[REQ_L1] = p->pad_held[REQ_GUARD] = (unsigned char)(two && in->l1_held) || guard_w;
            p->pad_held[REQ_L1_ATK] = !guard_w && in->l1_held;
            p->pad_held[REQ_L2] = parry;
            p->pad_held[REQ_L2_ATK] = !parry && in->l2_held;
            p->pad_held[REQ_L_ATK] = p->pad_held[REQ_L1_ATK] || p->pad_held[REQ_L2_ATK];
        }
    }
    /* the casting hand, ctx+0x1DC bit 9 (f249; the failed cast 6299 + 100 x it): while no cast plays (bit 8 clear, or
     * bit 19), a right cast request sets it, a left one clears it (FUN_140378d00, each frame; its +0x1A3 / +0xBB /
     * +0xBC request-buffer conditions are not modelled) */
    if (!(p->ctx_1dc >> 8 & 1) || (p->ctx_1dc & 0x80000)) {
        if (p->pad_held[REQ_CAST_R])
            p->ctx_1dc |= 1u << 9;
        else if (p->pad_held[REQ_CAST_L])
            p->ctx_1dc &= ~(1u << 9);
    }
    if (!weapres_held_ready()) {  /* a held weapon's anims / rows still load (weapres.c): no weapon input yet */
        static const unsigned char wslots[] = {REQ_R1, REQ_R1_STEP, REQ_R2, REQ_L1, REQ_GUARD, REQ_L2, REQ_L_ATK,
                                               REQ_L1_ATK, REQ_L2_ATK, REQ_CAST_L, REQ_CAST_R};
        for (unsigned i = 0; i < sizeof wslots; i++)
            p->pad_held[wslots[i]] = 0;
        p->trig[REQ_R1] = 0;
    }
    for (int i = 0; i < REQ_SLOTS; i++)
        p->hold_time[i] = p->pad_held[i] ? (p->pad_prev[i] ? p->hold_time[i] + dt : 0) : -1;
    /* d-pad (DSR): down cycles the quick items (the HUD slot keeps its fixed icon, hud-3), up the attuned spells
     * (none here: no magic yet), left / right switch the hand's weapon slot: the switch motion (f109 1 right /
     * 2 left -> group 1 states 217 / 218, a00 81 / 80 on the upper-body layer) and the stats of the other slot */
    p->switch_req = 0;
    /* Triangle: two-hand toggle (manipulator +0x1C8 hold style; f104 answers it while it differs from f207) */
    if (in->triangle)
        p->hold_req = p->hold_style == 3 ? 1 : 3;
    if (p->hold_req == p->hold_style)
        p->hold_req = 0;
    /* fists (motion 42) are not two-handed: c0000 group 1's hold change branch answers f104 3 with f225(1) == 42 (2 with
     * f225(0) == 42) by state 0, the hold style unchanged; a request left standing would take that branch every frame,
     * ahead of the attacks below it */
    if ((p->hold_req == 3 && hand_motion(HAND_R) == 42) || (p->hold_req == 2 && hand_motion(HAND_L) == 42))
        p->hold_req = 0;
    if ((in->dpad & 2) && !p->aim)  /* (aiming, up / down zoom the bow's camera: cam_input.c. ASSUMED: no item cycle) */
        chrstat_cycle_quick();
    if (in->dpad & 12) {
        int h = in->dpad & 8 ? HAND_R : HAND_L;
        if (chrstat_switch_hand(h))
            p->switch_req = h == HAND_R ? 1 : 2;
    }
    /* Square: item use, request slot 14 (group 1 state 0 tests f100(14) && f233() and branches on f231; TAE flag 30
     * "Item Key Input" opens slot 14). Slots 2 / 3 are the spell slots (flag 10 "Magic Key Input", f227 / f232). */
    if (itemuse_request(p, in->square && !p->aim, dt) && p->state != ST_FALL && p->state != ST_DEAD && !p->airborne)
        p->trig[REQ_ITEM] = 1;  /* (src/itemuse.c: also what the menu's Use Item asked for) */
    if (in->gesture && p->state != ST_FALL && p->state != ST_DEAD && !p->airborne)
        p->trig[in->gesture] = 1;
    if (p->state != ST_FALL && p->state != ST_DEAD && !p->airborne) {
        static const unsigned char slots[] = {REQ_R2,    REQ_L1,     REQ_GUARD,  REQ_L2,    REQ_L_ATK,
                                              REQ_L1_ATK, REQ_L2_ATK, REQ_CAST_R, REQ_CAST_L};
        for (unsigned i = 0; i < sizeof slots; i++)
            if (p->pad_held[slots[i]] && !p->pad_prev[slots[i]])
                p->trig[slots[i]] = 1;
    }
    if (p->state != ST_FALL && p->state != ST_DEAD && !p->airborne) {
        if (jump_pressed && moving)
            p->trig[REQ_JUMP] = 1, p->jump_window = 0;
        else if (press_roll) {
            p->trig[press_roll] = 1;
            p->roll_yaw = roll_yaw, p->roll_yaw_set = 1;
        } else if (roll_pressed) {
            /* locked on, the PadManipulator picks the roll by the stick's axes in the camera's frame
             * (roll_slot_locked): 15 forward, 16 back, 17 left, 18 right (group 1 states 32 / 33 / 35 / 34 play
             * f110(0 / 1 / 2 / 3)) */
            int slot = p->lock ? roll_slot_locked(p) : REQ_ROLL_F;
            if (!slot)  /* (a diagonal under thr on both axes: forward, as the release path's F test) */
                slot = REQ_ROLL_F;
            p->trig[slot] = 1;
            p->roll_yaw = roll_yaw, p->roll_yaw_set = 1;  /* the roll turns this way (not the release frame's stick) */
        } else if (step_back)
            p->trig[REQ_BACKSTEP] = 1;
    }
    bow_aim_frame(p, p->pad_held[REQ_L1] && !p->pad_prev[REQ_L1]);  /* the bow's aim mode (player_bow.c) */
    /* R1 next to an enemy's back (or a parried enemy's front) throws instead of attacking: the engine starts the
     * ThrowParam pair, outside the ESD (c0000.esd has no state for a23 3400 / 3201) */
    if (p->trig[REQ_R1] && combat_throw_hook && !esd_action(p) && p->state != ST_FALL && p->state != ST_DEAD &&
        !p->airborne) {
        ThrowStart ts;
        float pos[3] = {p->pos.x, p->pos.y, p->pos.z};
        int a = throw_able(p) && combat_throw_hook(pos, p->yaw, &ts) ? anim_for(p, 1, ts.atk_anim) : -1;
        if (a >= 0) {
            p->yaw = ts.yaw;
            start_anim(p, ST_ATTACK, a, 0);
            p->throw_cc = ts.cc, p->throw_anim = a;
            p->throw_done = 0;
            p->trig[REQ_R1] = 0, p->latch[REQ_R1] = 0;
        }
    }
    esd_moving = moving, esd_stick_yaw = stick_yaw;
    update_requests(p);
    /* upper-body layer clock; guard up while a group-1 guard state (motion mode 11) shows a guard pose. Dead,
     * airborne or a full-body action drop it (their anims own the whole body) */
    if (p->ovl_anim >= 0) {
        p->ovl_t += dt;
        if (p->ovl_loop && anims[p->ovl_anim].length > 0)
            p->ovl_t = fmodf(p->ovl_t, anims[p->ovl_anim].length);
        if (p->state == ST_DEAD || p->state == ST_FALL || p->hp < 0)
            p->ovl_anim = -1;
    }
    /* standing, the layer had the base slot too (player_draw.c layer_pose): the idle comes back from its start (live
     * pool: a00 0 at 1/60 with the first step of its fade) */
    if (p->ovl_was && p->ovl_anim < 0 && p->state == ST_IDLE && !p->nlb)
        p->idle_t = 0, p->stand_stop = 0;
    p->ovl_was = p->ovl_anim >= 0;
    p->guarding = p->ovl_anim >= 0 && p->motion_mode == 11 && !esd_action(p);
    /* throw in progress: the thrower is invincible (ASSUMED, TAE flags 67 / 68 of the anim are not read) and each
     * of its ThrowAttackBehavior windows deals its damage at its start: each element of the AR x that judge's correction x
     * (100 + the weapon's throwAtkRate) / 100, through i-frames and guards (the axes' and greatswords' backstabs have
     * two: judges 500 and 501). Live DSR (2026-12-13, a hollow's HP drops): the Dagger's backstab 147 (rate 31), the
     * Rapier's 147 (20), 13 other weapons' (rate 0) as the plain AR x correction */
    if (p->throw_cc && (p->state != ST_ATTACK || p->anim != p->throw_anim))
        p->throw_cc = 0, p->throw_anim = -1;
    for (int w = 0; p->throw_cc && w < anims[p->throw_anim].nwin && w < 64; w++) {
        const Window *tw = &anims[p->throw_anim].win[w];
        if (tw->type > THROW_J || tw->type <= THROW_J - JUDGE_MAX || p->t < tw->start || (p->throw_done >> w & 1))
            continue;
        p->throw_done |= 1ull << w;
        static int win = 0x7E000000;
        const ItemWeapon *tw_w = hand_weapon(HAND_R);
        CombatAttack atk = {.team = TEAM_PLAYER, .window = win++, .is_throw = 1};
        if (!combat_throw_attack(HAND_R, THROW_J - tw->type, (100 + (tw_w ? tw_w->throw_rate : 0)) / 100.0f *
                                 weapon_dur_factor(p, HAND_R), &atk))
            continue;
        atk.src_pos[0] = p->pos.x, atk.src_pos[1] = p->pos.y, atk.src_pos[2] = p->pos.z;
        combat_apply((CombatChr *)p->throw_cc, &atk);
    }
    /* item use: the item anim's TAE 65 ConsumeCurrentGoods window applies the quick item once per play of the anim
     * (Estus: a charge for goods 201's heal; drinking again restarts 7586, so a restart re-arms it). Not while an
     * event anim plays: a00 7503 (goodsUseAnim 8, the pickup anim until 2026-11-30) carries TAE 65 too, and in DSR a
     * pickup uses no item; the item anims come from the ESD, never through player_event_anim. Over the time since the last
     * frame, as DSR tests its events: the window is short, and a slow frame would step over it */
    static short fx_next[ITEM_FX_N - 1];  /* a use's effects still to come (items.h GST_FX) */
    static float fx_t;
    static int fx_k;
    if (!esd_action(p) || p->t < p->item_t)
        p->item_used = 0;
    if (p->hp < 0 || !chr_stats.valid)
        fx_k = ITEM_FX_N;  /* (a death takes what an item had still to give) */
    if (esd_action(p) && !player_event_anim_playing(p) && in_window_range(p->anim, ITEM_USE, p->item_prev, p->t) &&
        p->item_used != p->anim + 1 && chr_stats.valid) {
        p->item_used = p->anim + 1, p->item_t = p->t;
        int estus = chr_stats.item_id == (ITEM_GOODS | ESTUS_ID);
        const int n = chr_stats.item_n;
        if (estus ? prog.estus > 0 : inv_count(chr_stats.item_id) >= n) {
            if (estus)
                prog.estus--;
            else if (chr_stats.item_consume)
                inv_add(chr_stats.item_id, -n), equip_check();
            const int fx = chr_stats.item_fx[0], on = sp_put(combat_player(), fx, combat_player());
            memcpy(fx_next, chr_stats.item_fx + 1, sizeof fx_next), fx_k = 0, fx_t = 0;
            if (n > 1 && on)  /* (several at once: the same as one after the other) */
                progress_add_souls((int)sp_value(sp_row(fx), SPF_soul) * (n - 1)),
                    progress_add_humanity(-(int)sp_value(sp_row(fx), SPF_heroPointDamage) * (n - 1));
            progress_touch();
            printf("player: used item %08x x%d (effect %d%s), HP %d, Estus %d\n", chr_stats.item_id, n, fx,
                   on ? "" : " refused", p->hp, prog.estus);
        }
    } else {  /* the rest of what it does */
        for (fx_t += dt; fx_k < ITEM_FX_N - 1 && fx_next[fx_k] > 0 && fx_t >= ITEM_CHAIN_T; fx_t -= ITEM_CHAIN_T)
            sp_put(combat_player(), fx_next[fx_k++], combat_player());
    }
    p->item_prev = p->t;
    /* parry: an AttackBehavior window of AttackType 64 "Parry" (export_player.py PARRY_AT; the shields' a48 5100) */
    bow_events(p);  /* the ammo swap and the hold style (player_bow.c; the shot: combat.c's BulletBehavior) */
    p->parrying = esd_action(p) && in_window(p->anim, PARRY_AT, p->t);

    int ticked = 0, land_ended = 0;
    if (respawn_src && p->hp >= 0) {  /* hp restored without a respawn (test god, regen) */
        respawn_src = 0;
        world_source_off(WSRC_RESPAWN);
    }
    if (p->state == ST_FALL || p->state == ST_DEAD) {
        /* airborne loop / fall death: no control; constrain() moves the body and detects the landing */
        p->t += dt;
        p->invincible = p->hitting = 0;
        twist_step(p, 0, 1, dt);  /* no walk: the Master twist closes on 0 (WalkAnim_Twist off), as a walk's stop */
        if (p->state == ST_DEAD) {
            /* a death: the respawn point streams in while the death plays (Polaris 4.3 streaming source, world.h), so
             * the respawn's loading screen waits for less */
            if (p->hp < 0 && !respawn_src) {
                V3 at;
                float yaw;
                respawn_src = 1;
                if (!bonfire_spawn(&at, &yaw))  /* (as respawn(): the respawn point, else the map's spawn) */
                    map_spawn(&at, &yaw);
                world_source(WSRC_RESPAWN, (float *)&at);  /* (V3 as float[3]) */
            }
            /* the ESD switches the death anims; ChrActionFlag 12 in them is the moment of death (combat.c). An anim
             * that ends without one is that moment too (ASSUMED) */
            int ended = p->t >= anims[p->anim].length, base = anim_base(p->anim);
            if (ended && (base == ANIM_FALL_DEATH_LAND || base == ANIM_ESD_FALL_IMPACT_END ||
                          base == ANIM_ESD_LAND_DEATH_END || (p->hp < 0 && !p->airborne && !anims[p->anim].loop))) {
                combat_player_death();
            }
            if (combat_death_time() >= (combat_death_kept() ? DEATH_KEPT_T : DEATH_T)) {
                respawn(p);
                old = p->pos;  /* constrain() below resolves from the spawn, not the death site */
            }
        } else {
            stamina_tick(p, p->anim, p->t, dt);
        }
        ticked = 1;
    } else if (playing_anim(p)) {
        float f0, s0, f1, s1;
        root_at(p->anim, p->t, &f0, &s0);
        float keep = 1 - clampf(grad_at(p->anim, 236, p->t, 0) * (1 - MOBILITY), 0, 1);
        float t_prev = p->t;  /* the anim time this frame started at (the large turn's backward motion) */
        if (p->hitstop > 0)  /* hit stop: the anim (and its root motion) holds for hitStopTime (TECH_DEBT combat-12) */
            p->hitstop -= dt;
        else
            p->t += dt * p->sync_rate;  /* (c1_12's synced pair: the first clip's time at its share of their length) */
        if (p->chain_next && p->t >= anims[p->anim].length) {
            run_up_end(p);  /* (the run-up played out: its attack from its start) */
            root_at(p->anim, p->t, &f0, &s0);  /* (the root motion goes on from the attack's own start) */
            t_prev = p->t;  /* (the facing and the turn window read the attack from its start, not the run-up's time) */
        }
        stamina_due_tick(p);
        root_at(p->anim, p->t, &f1, &s1);
        /* the root's rotation turns the facing (the large / quick turns 620 / 640); its translation is in the anim's
         * own start frame, so it goes along the facing the anim started from (live DSR: 620 moves straight back from
         * where it began while it turns) */
        if (!p->turning && (moving || p->lock || p->lock_keep || p->aim) &&
            !in_window_turn(p->anim, FLAG_DISABLE_TURNING, t_prev) && p->anim != event_anim && !(p->ctx_1dc & 3u) &&
            !IS_LOCK_TURN(p->anim)) {
            /* locked on, actions turn to the target outside TAE flag 7, the stick held or not (live DSR: the side
             * rolls a00 702 / 703 follow the target for their first 0.133 s, 700 / 701 for 0.067 s: their flag 7
             * windows); the locked turns' clips turn by their root alone (TurnAnim: the clip plays, the facing is
             * not steered). Before the frame's root motion, which goes along the turned facing (live DSR
             * lk_roll_hold_90: the roll's step stays 90 deg off the facing through its 12 deg a frame turn back) */
            float tp[3];
            if (!player_lock_target(p, tp))
                turn_toward(p, stick_yaw, dt);
            else  /* (the target's heading from where the frame began, as the strafes' turn: live DSR lk_roll_90's
                   * facing a frame behind the roll's sideways step) */
                turn_toward(p, atan2f(tp[0] - old.x, tp[2] - old.z), dt);
        }
        twist_step(p, 0, 0, dt);
        const float ry0 = root_yaw_at(p->anim, t_prev), ry1 = root_yaw_at(p->anim, p->t),
                    ya = p->yaw - ry0 + p->twist;
        float df = (f1 - f0) * keep, ds = (s1 - s0) * keep, sy = sinf(ya), cy = cosf(ya);
        p->yaw = wrap(p->yaw + ry1 - ry0);
        if (p->nlb && (anim_base(p->anim) == ANIM_DASH_STOP || anim_base(p->anim) == ANIM_DASH_STOP_M ||
                       IS_QTURN(p->anim))) {
            /* the loops still fading under 511 (the dash stop) or 640 (the quick turn): the clips' mean (under 640,
             * an ESD action, without the fading loops: lb_step's act, as DSR's pool excludes them) */
            float dx, dz;
            lb_step(p, dt, &dx, &dz, p->anim_src == 1);
            p->pos.x += dx, p->pos.z += dz;
        } else {
            /* (a jump's carry is the proxy's: +0x1F3 ignores the desired displacement, pxproxy.c) */
            p->pos.x += sy * df + cy * ds, p->pos.z += cy * df - sy * ds;
        }
        if (p->turning) {  /* the large turn (a00 620): the stick is not read until its move cancel or its end */
            const float cut = win_start(p->anim, FLAG_MOVE_CANCEL);
            if (moving && cut >= 0 && p->t > cut + HALF_DSR_FRAME) {
                /* the rest snaps (the drawn body follows at the turn rate); the walk or the run at full speed by the
                 * stick (live DSR fc_walk_180: the walk loop at its own speed from the cut), a dead stop when the
                 * stick is let go (loco_cut) */
                face_snap(p, stick_yaw);
                const int run = LOCO_ANIM(p, move_set(), p->gait == 1 ? 1 : 0);
                /* (its time from the next frame: this frame moves by 620's root motion alone, live DSR 1.07 m/s) */
                p->lb[0] = (struct LocoClip){.kind = 1, .anim = (short)run, .born = 1, .t = 0, .e = 1, .blend = 1,
                                             .w = 1};
                p->nlb = 1, p->loco = run, p->loco_t = 0, p->loco_cut = 1;
                p->turning = 0, p->state = ST_IDLE, p->lb_act = -1;
            } else if (p->t >= anims[p->anim].length)
                p->turning = 0;  /* (it ends as the landings do, below) */
        }
        if (p->state != ST_IDLE)  /* (not after the large turn's cut: the run is full) */
            p->lb_act = p->anim, p->lb_act_t = p->t;  /* (it fades out under what follows it) */
        p->invincible = in_window_range(p->anim, FLAG_INVINCIBLE, t_prev, p->t);
        p->hitting = in_window_range(p->anim, -1, t_prev, p->t);
        stamina_tick(p, p->anim, p->t, dt);  /* (the TAE 225 register: regen_step) */
        ticked = 1;
        /* landing is engine-driven (not an ESD state): it ends by itself or by a move cancel. Its last frame has
         * moved by its clip: the locomotion takes it over next frame (lb_act, fading out), as after an action the ESD
         * ends, not on this frame as well (two moves in one frame) */
        if (p->state == ST_LAND && !p->turning &&
            (p->t >= anims[p->anim].length || (moving && (p->ctx_a0 & CTX_A0_MOVE_CANCEL))))
            p->state = ST_IDLE, land_ended = 1;
    }

    /* an event anim has no ESD state to end it: it ends with its TAE (a loop plays until another one replaces it); nor
     * has a throw (the engine plays it: combat_throw_hook): it ends with its clip. (It ran on for ever: the next R1
     * was lost) */
    if (player_event_anim_playing(p) && ((p->t >= anims[p->anim].length && !anims[p->anim].loop) ||
        (anims[p->anim].loop && p->hp <= 0) ||  /* (dead while seated at a bonfire: the ESD's death anim takes over) */
        (anims[p->anim].id == STAND_UP_ID && moving && (p->ctx_a0 & CTX_A0_MOVE_CANCEL))))
        p->state = ST_IDLE;
    if (p->throw_cc && p->state == ST_ATTACK && p->anim == p->throw_anim && p->t >= anims[p->anim].length)
        p->state = ST_IDLE, p->throw_cc = 0, p->throw_anim = -1;
    if (!player_event_anim_playing(p))
        event_anim = -1;
    int quick_set = 0;  /* a quick turn asked for this frame: the next ESD step's f211 / f253 */
    if (!playing_anim(p) && p->state != ST_FALL && p->state != ST_DEAD && !land_ended) {
        p->invincible = p->hitting = 0;
        const int after_act = p->lb_act >= 0;  /* locomotion enabled again after an action the ESD ended last frame */
        if (p->lb_act >= 0) {  /* the action the ESD ended last frame fades out under whatever comes next, moving on */
            /* (its clip stops where it ended; into a raised guard it plays on: live DSR) */
            if (!p->nlb)
                p->lb[0] = (struct LocoClip){.kind = 2, .anim = (short)p->lb_act, .t = p->lb_act_t, .e = 1, .blend = 1,
                                             .w = 1, .held = !p->guarding, .ya = p->yaw - root_yaw_at(p->lb_act, p->lb_act_t)},
                p->nlb = 1;
            p->lb_act = -1;
        }
        float turn_d = stick_yaw - p->yaw;
        while (turn_d > 3.14159265f) turn_d -= 6.2831853f;
        while (turn_d < -3.14159265f) turn_d += 6.2831853f;
        if (moving && p->esd_loco && p->state == ST_IDLE && !p->lock && !p->lock_keep && !p->aim &&
            still_before > TURN_STILL &&
            fabsf(turn_d) > TURN_LARGE + 1e-3f) {
            /* from standing, the stick more than 135 deg away: the large turn a00 620 (TURN_LARGE), its first frame's
             * root motion now (DSR turns and moves from the frame the stick is pushed): the turn from the facing it
             * starts at, always the same way (620's root yaw) whichever side the stick is on */
            const int turn = loco_clip(p, ANIM_TURN);
            start_anim(p, ST_LAND, turn, 0);
            p->turning = 1;
            float f1, s1;
            root_at(turn, dt, &f1, &s1);
            p->pos.x += sinf(p->yaw) * f1 + cosf(p->yaw) * s1, p->pos.z += cosf(p->yaw) * f1 - sinf(p->yaw) * s1;
            p->yaw = wrap(p->yaw + root_yaw_at(turn, dt)), p->t = dt;
            p->loco = LOCO_ANIM(p, move_set(), 1), p->loco_t = 0;
            if (!ticked)
                stamina_tick(p, -1, 0, dt);
        } else if (moving && p->esd_loco) {
            int loco = LOCO_ANIM(p, move_set(), dashing ? 2 : p->gait == 1 ? 1 : 0);
            /* locked on (not dashing): face the target and strafe with the movement set's MoveParam walk / dash
             * F / B / L / R (strafe_anim) */
            float tp[3], face = stick_yaw;
            p->strafe = 0, p->strafe_a = 0, p->lock_ref_on = 0;
            int cls = -1;
            if (player_lock_target(p, tp)) {
                const float d = wrap(stick_yaw - p->yaw), ad = fabsf(d);
                const float fw = p->strafe_cls == 0 ? STRAFE_EDGE + STRAFE_MARGIN : STRAFE_EDGE - STRAFE_MARGIN,
                            bk = p->strafe_cls == 1 ? STRAFE_EDGE + STRAFE_MARGIN : STRAFE_EDGE - STRAFE_MARGIN;
                cls = ad < fw ? 0 : ad > PI - bk ? 1 : d > 0 ? 3 : 2;
                /* (WalkAnim plays the dash only in the forward class: locked on, Circle held with the stick to the
                 * side runs the strafe on, live DSR lk_dash_90: a00 503 after the roll, Circle still held) */
                if (dashing && cls != 0)
                    dashing = 0, loco = LOCO_ANIM(p, move_set(), p->gait == 1 ? 1 : 0);
            }
            if (!dashing && cls >= 0) {
                face = atan2f(tp[0] - p->pos.x, tp[2] - p->pos.z);
                /* the directional clip (WalkAnim FUN_1403A5030): the move's direction in the character's frame (last
                 * frame's facing) is forward under 60 +- 5 deg (+0x20C / +0x210: 65 when last frame's class was
                 * forward, else 55), back over 180 - (60 +- 5) (+0x214 / +0x218), else left / right by its side. The
                 * move's angle from its class's clip (WalkAnim_Twist's A, FUN_1403A6170) turns the legs and the clip's
                 * motion onto the stick: live DSR (lk_walk_45) walks the forward clip 44 deg off the facing, along the
                 * stick, and the right strafe (lk_walk_90) along the camera's right, 6 deg past the facing's */
                p->strafe = cls;
                static const float class_dir[4] = {0, PI, -PI / 2, PI / 2};
                p->strafe_a = wrap(wrap(stick_yaw - p->yaw) - class_dir[p->strafe]);
                /* (two-handed: a10's, the forward class its loops: live DSR lk_2h_walk_0 / _90 walk a10 200 / 203) */
                loco = STRAFE_ANIM(p, move_set(), p->gait == 1, p->strafe);
            }
            const int cls_last = p->strafe_cls;
            p->strafe_cls = !dashing && (p->lock || p->lock_keep || p->aim) ? p->strafe : -1;
            p->twist_on = cls >= 0 && !dashing;
            twist_step(p, p->strafe_a, !p->twist_was, dt);
            const struct LocoClip *m = lb_main(p);
            const int cur = m && m->kind == 1 ? m->anim : -1;
            if (loco != cur && cur < 0 && !p->loco_pending && !after_act)
                /* WalkAnim spends one frame stopped with the stick before the loop clip starts (live DSR: from standing
                 * a frame after the stick; after a swing's stop frame one more); locomotion enabled again after an
                 * action (c1_101) starts it at once (live: attacks and rolls into a run). EMPIRICAL: WalkAnim's states
                 * were not decoded */
                p->loco_pending = 1;
            else if (loco != cur) {
                /* a new loop clip (lb_push: the blend). A frame after the stick (above),
                 * with that frame's gait, its time and fade counting at once (live DSR: the loop shows a frame after
                 * the stick, its time 1/60 there, its weight smoothstep(k / 20) k frames after the stick; a stick
                 * ramped to full over 3 frames starts the run, not a walk), from its time 0. Between walk / run / dash
                 * in the old loop's stride phase (the loops are aligned at frame 0), except dash -> run: live DSR
                 * starts the run from its time 0 (1/60 one frame after Circle is let go) */
                float t0 = 0;
                /* a direction class changed (locked on): the new strafe fades in from this frame, a frame ahead of
                 * the old loop's time (live DSR pool, lk_runcircle_cw: 500 -> 503 on the class's frame, 503 at weight
                 * smoothstep(1 / 20) and time 0.35 with 500 at 0.333; both fades 0.333 s) */
                const int cls_sw = cur >= 0 && cls_last >= 0 && cls_last != p->strafe_cls;
                if (cur >= 0 && !(IS_DASH(cur) && !IS_DASH(loco))) {
                    const float ph = (m->t + (cls_sw ? dt : 0)) / loop_len(cur);
                    t0 = (ph - floorf(ph)) * loop_len(loco);
                }
                if (cur < 0)
                    p->loco_cut = 0;
                lb_push(p, 1, loco, t0, cur < 0 || cls_sw);
                p->lb[p->nlb - 1].born = 0;  /* (its time runs from this frame: the old loop's stride goes on) */
                p->loco_pending = 0;
            }
            p->loco = loco;
            /* the run / dash quick turn: the heading jumping more than QUICK_TURN since last frame keeps the facing and
             * asks the ESD for a00 640 (ctx+0x1DC bit 1 running, bit 0 dashing; group 0 state 38) */
            int quick = 0;
            const int was_moving = p->state == ST_MOVE;
            if (p->state == ST_MOVE && p->strafe_cls < 0 && fabsf(wrap(stick_yaw - p->want_yaw_prev)) > QUICK_TURN &&
                ((IS_DASH(loco) && p->dash_t >= QUICK_DASH_T) || (p->gait == 1 && p->run_t > QUICK_RUN_T)))
                quick = 1, quick_set = IS_DASH(loco) ? 1 : 2;
            /* a swing of more than RUN_SWING in one frame (quick turns too): the frame counts as a stop, the standing
             * clip (a00 804, standing's 0.30 s) comes in, and the loop starts again as from standing (live DSR, a 90
             * deg swing while running: the locomotion field -1 for 2 frames, the run clip new; 45 deg runs on, 46
             * restarts: the forward clip's +-45 deg sector, FUN_1403A6170). Not strafing locked on, the forward class
             * too (live DSR lk_runzigzag: back to forward runs on, the motion turning under the twist) */
            int swing = 0;
            if (was_moving && p->strafe_cls < 0 && fabsf(wrap(stick_yaw - p->want_yaw_prev)) > RUN_SWING) {
                lb_push(p, 0, -1, 0, 1);
                p->loco_pending = 0, swing = 1, p->lag_fast = 1;
            }
            p->state = ST_MOVE;
            /* (the facing snaps to the stick on its frame: live DSR at 60 Hz, turns of 45 / 90 / 135 deg and stick
             * flicks; up to TURN_LARGE from standing, beyond it the large turn. A swing's frame is a stop: the facing
             * waits for the next) */
            if (player_lock_target(p, tp) && !dashing) {
                turn_toward(p, face, dt);  /* locked on: FUN_14039fcc0 turns the facing at the rate */
                p->look_t = wrap(face - p->yaw);  /* (the head on the rest of the way) */
            }
            else if (!quick && !swing && !p->quick_turn)  /* free: the facing snaps, the drawn body follows (body_turn);
                                                          * not while last frame's quick turn waits for the ESD */
                face_snap(p, face);
            /* the clips' blended root motion moves the character, as in the game (no constant speed); strafe loops
             * move sideways too */
            float dx, dz;
            lb_step(p, dt, &dx, &dz, guard_up(p));
            lb_sync(p);
            p->speed = sqrtf(dx * dx + dz * dz) / dt;
            p->pos.x += dx, p->pos.z += dz;
            if (!ticked)
                stamina_tick(p, p->loco, fmodf(p->loco_t, loop_len(p->loco)), dt);
        } else if (p->state == ST_MOVE && IS_DASH(p->loco) && model_anim(anims[dash_stop_anim(p)].id) >= 0) {
            /* the stick centred mid-dash: DSR's dash stop a00 511 (regen held by its TAE 225 window, its own root
             * motion, a move cancel from 0.267 s), played as the landings are (engine-driven, ESD actions replace it).
             * Letting go of Circle while still moving just runs on (live DSR trace; TECH_DEBT gameplay-14). 511 is a
             * new clip of the blend: the dash fades out under it (live DSR at 60 Hz: 511's time 1/60 on the release
             * frame) */
            twist_step(p, 0, 1, dt);
            struct LocoClip keep[LB_MAX];
            const int nkeep = p->nlb, stop = dash_stop_anim(p);
            memcpy(keep, p->lb, sizeof keep);
            start_anim(p, ST_LAND, stop, 0);
            memcpy(p->lb, keep, sizeof keep), p->nlb = nkeep;
            lb_push(p, 2, stop, 0, 1);  /* (as a stop: its fade counts on the release frame) */
            p->lb[p->nlb - 1].born = 0;
            float dx, dz;
            lb_step(p, dt, &dx, &dz, guard_up(p));
            p->t = dt;
            p->pos.x += dx, p->pos.z += dz;
            p->speed = sqrtf(dx * dx + dz * dz) / dt;
            if (!ticked)
                stamina_tick(p, stop, p->t, dt);
        } else {
            if (p->loco_pending) {  /* a one-frame stick: its loop clip still starts (with that frame's gait) */
                lb_push(p, 1, p->loco, 0, 1);
                p->lb[p->nlb - 1].born = 0;
                p->loco_pending = 0;
            }
            const struct LocoClip *m = lb_main(p);
            if (p->loco_cut && m && m->kind == 1)  /* a run out of a large turn: a dead stop */
                p->nlb = 0, p->loco_cut = 0;
            else if (m && m->kind != 0) {  /* the stick let go: the standing clip comes in (the blend's stop) */
                /* (a run strafe's: its own stop clip, 804 + the class, with root motion, its time from this frame as
                 * the dash stop's: live DSR, a00 807 at 1/60 on the release frame) */
                int stop = -1, walk = 0;  /* (every movement set's run strafes: the medium set's the same way, live) */
                const int ma = m->kind == 1 ? anim_base(m->anim) : -1, mset = anims[m->anim].key / 10000;
                for (int s = 0; s < 3 && m->kind == 1; s++) {
                    for (int c = 0; c < 4; c++) {  /* (from the strafe's own set: two-handed, a10's 805-807) */
                        walk |= ma == walk_anim[s][c];
                        if (c && ma == run_anim[s][c])
                            stop = loco_clip_in(LOCO_SET(mset) ? mset : 0, ANIM_STOP_B + c - 1);
                    }
                }
                if (guard_up(p))  /* (under the guard the stop is dead: live DSR lk_guard_run_90, no 807 step) */
                    stop = -1;
                /* an action fading out (not the dash stop's): standing after it is the idle from its start, not a00
                 * 804 (live DSR's drawn skeleton after a dagger R1 / R2 and a bow shot: the hands stay within 0.8 cm of
                 * the action's last pose for 1 s; 804 swung them 12 cm) */
                const int after_action = m->kind == 2 && m->anim != dash_stop_anim(p);
                lb_push(p, 0, stop >= 0 && model_anim(anims[stop].id) >= 0 ? stop : -1, 0, 1);
                if (p->stop_anim >= 0)
                    p->lb[p->nlb - 1].born = 0;
                else if (walk || after_action)  /* a walk's stop brings in the idle from its start, not a00 804 (live
                                                 * DSR's pool) */
                    p->stop_anim = STOP_IDLE, p->idle_t = 0;
            }
            p->state = ST_IDLE;
            p->speed = 0;
            if (p->nlb) {  /* the clips fading out move on, along the facing */
                float dx, dz;
                lb_step(p, dt, &dx, &dz, guard_up(p));
                lb_sync(p);
                p->pos.x += dx, p->pos.z += dz;
                p->speed = sqrtf(dx * dx + dz * dz) / dt;
            }
            p->idle_t += dt;
            p->strafe_cls = -1, p->strafe_a = 0;
            twist_step(p, 0, 1, dt);
            float tp[3];
            if (player_lock_target(p, tp) && p->esd_loco && p->state == ST_IDLE && !p->nlb) {
                const float want = atan2f(tp[0] - p->pos.x, tp[2] - p->pos.z);
                lock_turn(p, want);
                if (p->state == ST_IDLE)  /* (standing on: the head and spine take the target's heading) */
                    p->look_t = wrap(want - p->yaw);
            }
            else
                p->lock_ref_on = 0;
            if (!ticked)
                stamina_tick(p, -1, 0, dt);
        }
    }
    {   /* knockback of the latest hit (combat_knock_step): through constrain() as any other move */
        float k[2];
        combat_knock_step(combat_player(), dt, k);
        p->pos.x += k[0], p->pos.z += k[1];
    }
    p->want_yaw_prev = moving ? stick_yaw : p->yaw;
    body_turn(p, dt);
    if (p->on_map)
        constrain(p, old);
    esd_step(p, in, dt);
    weapres_update(p);  /* the weapons the equipment holds now: loads, drops, the held ones' textures (weapres.c) */
    if (quick_set)
        p->quick_turn = quick_set;
}

int player_breaks_objects(const Player *p)
{
    int s = player_esd_state(1);
    return (p->state == ST_MOVE && IS_DASH(p->loco)) ||
           (p->state == ST_ROLL && ((s >= 32 && s <= 35) || (s >= 37 && s <= 40)));
}

const char *player_state_name(const Player *p)
{
    static char buf[48];
    if (esd_ok && (esd_action(p) || p->state == ST_IDLE || p->state == ST_MOVE)) {
        const char *n = p->state == ST_IDLE ? "IDLE" : p->state == ST_MOVE ? (IS_DASH(p->loco) ? "DASH" :
                        IS_RUN(p->loco) ? "RUN" : "WALK") : anims[p->anim].name;
        int id = p->state == ST_MOVE ? anims[p->loco].key : esd_action(p) ? anims[p->anim].key : 0;
        snprintf(buf, sizeof buf, "ESD %d/%d %s %d", esd_state(&esd, 0), esd_state(&esd, 1), n, id);
        return buf;
    }
    switch (p->state) {
    case ST_IDLE: return "IDLE";
    case ST_MOVE:
        snprintf(buf, sizeof buf, "%s A00_%04d", IS_DASH(p->loco) ? "DASH" : IS_RUN(p->loco) ? "RUN" : "WALK",
                 anims[p->loco].key % 10000);
        return buf;
    default:
        snprintf(buf, sizeof buf, "%s %d", anims[p->anim].name, anims[p->anim].key);
        return buf;
    }
}
