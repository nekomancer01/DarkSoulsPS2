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

int in_window(int anim, int type, float t)
{
    const AnimData *a = &anims[anim];
    for (int i = 0; i < a->nwin; i++)
        if (a->win[i].type == type && t >= a->win[i].start && t < a->win[i].end)
            return 1;
    return 0;
}

#define LOCK_RANGE 15.0f  /* LockCamParam row 0 chrLockRangeMaxRadius */

int player_lock_target(const Player *p, float out[3])
{
    if (!p->lock)
        return 0;
    const CombatChr *c = p->lock;
    out[0] = c->pos[0], out[1] = c->pos[1], out[2] = c->pos[2];
    return 1;
}

void player_init(Player *p)
{
    *p = (Player){0};
    p->stamina = p->stamina_max = chr_stats.valid ? chr_stats.stamina_max : stamina_max_for(START_END);
    p->hp = p->hp_max = combat_player_hp_max();  /* CalcCorrectGraph row 100 at VIT (FUN_1402df9a0): 594 */
    p->state = ST_IDLE;
    p->ovl_anim = p->motion_mode = -1;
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

/* The action's stamina leaves when its first AttackBehavior / PCBehavior event fires (the exporter's STAMINA_AT
 * window), as in DSR (live trace: a23 3000's 20 at 0.534 s, its event at 0.533 s; TECH_DEBT esd-3); an action cut
 * before that event never pays. Anims with a cost but no such window pay at the start. */

void start_anim(Player *p, PlayerState st, int anim, int stamina_cost)
{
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
    if (!IS_QTURN(anim))  /* the action replaces the locomotion's clips */
        p->nlb = 0;
    p->loco_pending = 0;
    p->loco_cut = 0;
    p->turning = 0; /* (an action cuts a large turn short; the turn sets it again after starting its anim) */
    p->anim_src = 2;  /* the engine, unless the ESD's command marks it (player_esd_cmd) */
    p->stamina_due = 0;
    if (stamina_cost > 0 && win_start(anim, STAMINA_AT) > 0)
        p->stamina_due = stamina_cost;
    else
        set_stamina(p, p->stamina - stamina_cost);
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
 * 0.5 -> 0.75, <= 1 -> 0.85, > 1 -> 0.6. Warrior: 21.4 / 52 (max load 40 + END: FUN_140362340 not decoded) */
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

/* For combat.c: the TAE id of the attack animation playing, or -1 */
int player_attack_anim(const Player *p)
{
    return p->state == ST_ATTACK ? anims[p->anim].id : -1;
}

int esd_action(const Player *p) { return p->state == ST_ATTACK || p->state == ST_ROLL || p->state == ST_JUMP; }

/* The guard raised (the ESD's upper-body guard anims on layer 4, not yet the lowering 101 / 116): DSR's anim pool
 * excludes the fading-out clips from the root motion then (pool byte +0x7C 0 from the guard's first frame to its
 * release, live DSR running under the guard), so a start under the guard is at the loop's full speed from its second
 * frame (the standing clip fading out no longer counts), as an ESD action's first frames are */
static int guard_up(const Player *p)
{
    /* (and the lowering's first frame: the pool's byte goes back to 1 a frame after the release, live) */
    return p->ovl_anim >= 0 && ((p->ovl_anim != ANIM_GUARD_END && p->ovl_anim != ANIM_GUARD_MOVE_END) ||
                                p->ovl_t < HALF_DSR_FRAME);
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

void player_update(Player *p, const Input *in, float cam_yaw, float dt)
{
    V3 old = p->pos;
    p->frame_dt = dt;
    p->dash_t = p->state == ST_MOVE && IS_DASH(p->loco) ? p->dash_t + dt : 0;  /* (WalkAnim's dash timer) */
    p->stand_t += dt;
    /* stats / equipment changed in a menu (level up, armour): new maxima at once (chrstat.c) */
    if (chr_stats.valid && (p->hp_max != chr_stats.hp_max || p->stamina_max != chr_stats.stamina_max)) {
        if (p->hp > 0)
            p->hp = p->hp + (chr_stats.hp_max - p->hp_max) > 0 ? p->hp + (chr_stats.hp_max - p->hp_max) : 1;
        p->hp_max = chr_stats.hp_max, p->stamina_max = chr_stats.stamina_max;
        if (p->hp > p->hp_max)
            p->hp = p->hp_max;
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
        p->stick_mem_age[i] = p->stick_mem_age[i - 1] + dt;
    p->stick_mem_tilt[0] = tilt, p->stick_mem_yaw[0] = stick_yaw, p->stick_mem_age[0] = 0;
    /* the jump (FUN_140398920): Circle down with its hold time (+0x260) above 0 and under the dash threshold while the
     * window (+0x340) is open. The hold time is added at the end of the manipulator's update, so the press frame reads
     * 0 and the jump comes on the next frame (live DSR: pressed on one frame, a00 900 on the next); the window is set
     * on the release frame and counted down at the end of that same frame */
    if (p->jump_window > 0)
        p->jump_window -= dt;
    int roll_pressed = 0, step_back = 0,
        jump_pressed = in->circle && p->circle_held > 0 && p->circle_held < ROLL_TAP && p->jump_window > 0;
    float roll_yaw = stick_yaw;
    if (in->circle) {
        if (p->circle_held == 0)
            p->step_armed = fmaxf(fabsf(in->mx), fabsf(in->my)) <= STEP_BOX, p->step_fired = 0;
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
    /* lock-on (R3): LockCamParam row 0 chrLockRangeMaxRadius 15 m to pick; lost when the target dies or goes past
     * that range x 1.3 (ASSUMED; DSR's release distance was not decoded) */
    if (in->r3)
        p->lock = p->lock ? 0 : (void *)combat_lock_pick((const float *)&p->pos, cam_yaw, LOCK_RANGE);
    if (p->lock) {
        const CombatChr *c = p->lock;
        float dx = c->pos[0] - p->pos.x, dz = c->pos[2] - p->pos.z;
        if (!combat_lock_alive(c) || dx * dx + dz * dz > LOCK_RANGE * LOCK_RANGE * 1.69f || p->hp < 0)
            p->lock = 0;
    }
    memset(p->trig, 0, sizeof p->trig);
    /* R1 also counts in the air: group 0's fall loop (state 15) turns it into the plunging attack (19 / 20) */
    if (p->state != ST_DEAD && in->r1)
        p->trig[REQ_R1] = 1;
    /* held buttons (FUN_140396860: R1 -> 0 / 7, R2 -> 5, L1 -> 1 / 21, L2 -> 19) and their hold time (manipulator
     * +0xF0[slot]); a press is held now and not last frame. R1's press stays the r1 edge above. */
    memcpy(p->pad_prev, p->pad_held, sizeof p->pad_held);
    memset(p->pad_held, 0, sizeof p->pad_held);
    if (in->r1_held || in->r1)
        p->pad_held[REQ_R1] = 1;
    if (in->r2_held)
        p->pad_held[REQ_R2] = 1;
    if (in->l1_held)
        p->pad_held[REQ_L1] = p->pad_held[REQ_GUARD] = 1;
    if (in->l2_held)
        p->pad_held[REQ_L2] = 1;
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
    if (in->dpad & 2)
        chrstat_cycle_quick();
    if (in->dpad & 12) {
        int h = in->dpad & 8 ? HAND_R : HAND_L;
        if (chrstat_switch_hand(h))
            p->switch_req = h == HAND_R ? 1 : 2;
    }
    /* Square: item use, request slot 14 (group 1 state 0 tests f100(14) && f233() and branches on f231; TAE flag 30
     * "Item Key Input" opens slot 14). Slots 2 / 3 are the spell slots (flag 10 "Magic Key Input", f227 / f232). */
    if (in->square && p->state != ST_FALL && p->state != ST_DEAD && !p->airborne)
        p->trig[14] = 1;
    if (p->state != ST_FALL && p->state != ST_DEAD && !p->airborne) {
        static const unsigned char slots[] = {REQ_R2, REQ_L1, REQ_GUARD, REQ_L2};
        for (unsigned i = 0; i < sizeof slots; i++)
            if (p->pad_held[slots[i]] && !p->pad_prev[slots[i]])
                p->trig[slots[i]] = 1;
    }
    if (p->state != ST_FALL && p->state != ST_DEAD && !p->airborne) {
        if (jump_pressed && moving)
            p->trig[REQ_JUMP] = 1, p->jump_window = 0;
        else if (roll_pressed) {
            /* locked on, the PadManipulator picks the roll by the stick against the facing: 15 forward, 16 back,
             * 17 left, 18 right (group 1 states 32 / 33 / 35 / 34 play f110(0 / 1 / 2 / 3)) */
            int slot = REQ_ROLL_F;
            if (p->lock) {
                float d = roll_yaw - p->yaw;
                while (d > 3.14159265f) d -= 6.2831853f;
                while (d < -3.14159265f) d += 6.2831853f;
                slot = fabsf(d) < 0.785f ? 15 : fabsf(d) > 2.356f ? 16 : d > 0 ? 18 : 17;
            }
            p->trig[slot] = 1;
            p->roll_yaw = roll_yaw, p->roll_yaw_set = 1;  /* the roll turns this way (not the release frame's stick) */
        } else if (step_back)
            p->trig[REQ_BACKSTEP] = 1;
    }
    /* R1 next to an enemy's back (or a parried enemy's front) throws instead of attacking: the engine starts the
     * ThrowParam pair, outside the ESD (c0000.esd has no state for a23 3400 / 3201) */
    if (p->trig[REQ_R1] && combat_throw_hook && !esd_action(p) && p->state != ST_FALL && p->state != ST_DEAD &&
        !p->airborne) {
        ThrowStart ts;
        float pos[3] = {p->pos.x, p->pos.y, p->pos.z};
        int a = combat_throw_hook(pos, p->yaw, &ts) ? anim_for(1, ts.atk_anim) : -1;
        if (a >= 0) {
            p->yaw = ts.yaw;
            start_anim(p, ST_ATTACK, a, 0);
            p->throw_cc = ts.cc, p->throw_hit_t = ts.hit_t, p->throw_corr = ts.corr, p->throw_anim = a;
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
    p->guarding = p->ovl_anim >= 0 && p->motion_mode == 11 && !esd_action(p);
    /* throw in progress: the thrower is invincible (ASSUMED, TAE flags 67 / 68 of the anim are not read) and the
     * damage lands at its ThrowAttackBehavior time: AR x atkPhysCorrection / 100, through i-frames and guards */
    if (p->throw_cc && (p->state != ST_ATTACK || p->anim != p->throw_anim))
        p->throw_cc = 0;
    if (p->throw_cc && !p->throw_done && p->t >= p->throw_hit_t) {
        static int win = 0x7E000000;
        CombatAttack atk = {.team = TEAM_PLAYER, .phys = combat_player_ar(), .atk_phys_rate = p->throw_corr / 100,
                            .window = win++, .is_throw = 1};
        atk.src_pos[0] = p->pos.x, atk.src_pos[1] = p->pos.y, atk.src_pos[2] = p->pos.z;
        combat_apply((CombatChr *)p->throw_cc, &atk);
        p->throw_done = 1;
    }
    /* item use: the item anim's TAE 65 ConsumeCurrentGoods window applies the quick item once per play of the anim
     * (Estus: a charge for goods 201's heal; drinking again restarts 7586, so a restart re-arms it). Not while an
     * event anim plays: the pickup crouch a00 7503 (also goodsUseAnim 8) carries TAE 65 too, and in DSR a pickup
     * uses no item; the item anims come from the ESD, never through player_event_anim */
    if (!esd_action(p) || p->t < p->item_t)
        p->item_used = 0;
    if (esd_action(p) && !player_event_anim_playing(p) && in_window(p->anim, ITEM_USE, p->t) &&
        p->item_used != p->anim + 1 && chr_stats.valid) {
        p->item_used = p->anim + 1, p->item_t = p->t;
        int estus = chr_stats.item_id == (ITEM_GOODS | ESTUS_ID);
        if (estus ? prog.estus > 0 : inv_count(chr_stats.item_id) > 0) {
            if (estus)
                prog.estus--;
            else if (chr_stats.item_consume)
                inv_add(chr_stats.item_id, -1);
            if (chr_stats.item_heal && p->hp > 0)
                p->hp = p->hp + chr_stats.item_heal > p->hp_max ? p->hp_max : p->hp + chr_stats.item_heal;
            if (chr_stats.item_hum)
                progress_add_humanity(chr_stats.item_hum);
            if (chr_stats.item_souls)
                progress_add_souls(chr_stats.item_souls);
            progress_touch();
            printf("player: used item %08x (heal %d), HP %d, Estus %d\n", chr_stats.item_id, chr_stats.item_heal, p->hp,
                   prog.estus);
        }
    }
    /* parry: the Parry AttackBehavior window of the parry anim (export_player.py records AttackBehaviors as type -1) */
    p->parrying = esd_action(p) && p->anim == ANIM_PARRY && in_window(p->anim, -1, p->t);

    int ticked = 0, land_ended = 0;
    if (respawn_src && p->hp >= 0) {  /* hp restored without a respawn (test god, regen) */
        respawn_src = 0;
        world_source_off(WSRC_RESPAWN);
    }
    if (p->state == ST_FALL || p->state == ST_DEAD) {
        /* airborne loop / fall death: no control; constrain() moves the body and detects the landing */
        p->t += dt;
        p->invincible = p->hitting = 0;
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
            /* the ESD switches the death anims; the engine side respawns once the last one has played: 6067 (state 59,
             * death in the air), 6170 (98, lethal landing), 6173 (100, died on a short landing) */
            /* a death on the ground (enemy hit, hurt): the ESD's death anim, once it ends with the player on the floor
             * (ASSUMED: DSR fades to the load after YOU DIED, TECH_DEBT a4-4) */
            int ended = p->t >= anims[p->anim].length;
            if (ended && (p->anim == ANIM_FALL_DEATH_LAND || p->anim == ANIM_ESD_FALL_IMPACT_END ||
                          p->anim == ANIM_ESD_LAND_DEATH_END || (p->hp < 0 && !p->airborne && !anims[p->anim].loop))) {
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
        stamina_due_tick(p);
        root_at(p->anim, p->t, &f1, &s1);
        /* the root's rotation turns the facing (the large / quick turns 620 / 640); its translation is in the anim's
         * own start frame, so it goes along the facing the anim started from (live DSR: 620 moves straight back from
         * where it began while it turns) */
        const float ry0 = root_yaw_at(p->anim, t_prev), ry1 = root_yaw_at(p->anim, p->t), ya = p->yaw - ry0;
        float df = (f1 - f0) * keep, ds = (s1 - s0) * keep, sy = sinf(ya), cy = cosf(ya);
        p->yaw = wrap(p->yaw + ry1 - ry0);
        if (p->nlb && (p->anim == ANIM_DASH_STOP || p->anim == ANIM_DASH_STOP_M || IS_QTURN(p->anim))) {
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
            const float cut = win_start(ANIM_TURN, FLAG_MOVE_CANCEL);
            if (moving && cut >= 0 && p->t > cut + HALF_DSR_FRAME) {
                /* the rest snaps (the drawn body follows at the turn rate); the run at full speed, a dead stop when
                 * the stick is let go (loco_cut) */
                face_snap(p, stick_yaw);
                const int run = loco_set(p)[move_set()][1];
                /* (its time from the next frame: this frame moves by 620's root motion alone, live DSR 1.07 m/s) */
                p->lb[0] = (struct LocoClip){.kind = 1, .anim = (short)run, .born = 1, .t = 0, .e = 1, .blend = 1,
                                             .w = 1};
                p->nlb = 1, p->loco = run, p->loco_t = 0, p->loco_cut = 1;
                p->turning = 0, p->state = ST_IDLE, p->lb_act = -1;
            } else if (p->t >= anims[p->anim].length)
                p->turning = 0;  /* (it ends as the landings do, below) */
        } else if (moving && !in_window(p->anim, FLAG_DISABLE_TURNING, p->t) && p->anim != event_anim &&
                   !(p->ctx_1dc & 3u)) {
            /* locked on, actions turn to the target and rolls / steps keep their facing (the side roll went with
             * the stick before) */
            float tp[3];
            if (!player_lock_target(p, tp))
                turn_toward(p, stick_yaw, dt);
            else if (!(p->anim >= ANIM_ROLL_B && p->anim <= ANIM_STEP_O) && p->anim != ANIM_ROLL &&
                     p->anim != ANIM_BACKSTEP)
                turn_toward(p, atan2f(tp[0] - p->pos.x, tp[2] - p->pos.z), dt);
        }
        if (p->state != ST_IDLE)  /* (not after the large turn's cut: the run is full) */
            p->lb_act = p->anim, p->lb_act_t = p->t;  /* (it fades out under what follows it) */
        p->invincible = in_window(p->anim, FLAG_INVINCIBLE, p->t);
        p->hitting = in_window(p->anim, -1, p->t);
        stamina_tick(p, p->anim, p->t, dt);  /* (the TAE 225 register: regen_step) */
        ticked = 1;
        /* landing is engine-driven (not an ESD state): it ends by itself or by a move cancel. Its last frame has
         * moved by its clip: the locomotion takes it over next frame (lb_act, fading out), as after an action the ESD
         * ends, not on this frame as well (two moves in one frame) */
        if (p->state == ST_LAND && !p->turning &&
            (p->t >= anims[p->anim].length || (moving && in_window(p->anim, FLAG_MOVE_CANCEL, p->t))))
            p->state = ST_IDLE, land_ended = 1;
    }

    /* an event anim has no ESD state to end it: it ends with its TAE (a loop plays until another one replaces it) */
    if (player_event_anim_playing(p) && p->t >= anims[p->anim].length && !anims[p->anim].loop)
        p->state = ST_IDLE;
    if (!player_event_anim_playing(p))
        event_anim = -1;
    int quick_set = 0;  /* a quick turn asked for this frame: the next ESD step's f211 / f253 */
    if (!playing_anim(p) && p->state != ST_FALL && p->state != ST_DEAD && !land_ended) {
        p->invincible = p->hitting = 0;
        const int after_act = p->lb_act >= 0;  /* locomotion enabled again after an action the ESD ended last frame */
        if (p->lb_act >= 0) {  /* the action the ESD ended last frame fades out under whatever comes next, moving on */
            if (!p->nlb)
                p->lb[0] = (struct LocoClip){.kind = 2, .anim = (short)p->lb_act, .t = p->lb_act_t, .e = 1, .blend = 1,
                                             .w = 1, .ya = p->yaw - root_yaw_at(p->lb_act, p->lb_act_t)},
                p->nlb = 1;
            p->lb_act = -1;
        }
        float turn_d = stick_yaw - p->yaw;
        while (turn_d > 3.14159265f) turn_d -= 6.2831853f;
        while (turn_d < -3.14159265f) turn_d += 6.2831853f;
        if (moving && p->esd_loco && p->state == ST_IDLE && !p->lock && still_before > TURN_STILL &&
            fabsf(turn_d) > TURN_LARGE + 1e-3f) {
            /* from standing, the stick more than 135 deg away: the large turn a00 620 (TURN_LARGE), its first frame's
             * root motion now (DSR turns and moves from the frame the stick is pushed): the turn from the facing it
             * starts at, always the same way (620's root yaw) whichever side the stick is on */
            start_anim(p, ST_LAND, ANIM_TURN, 0);
            p->turning = 1;
            float f1, s1;
            root_at(ANIM_TURN, dt, &f1, &s1);
            p->pos.x += sinf(p->yaw) * f1 + cosf(p->yaw) * s1, p->pos.z += cosf(p->yaw) * f1 - sinf(p->yaw) * s1;
            p->yaw = wrap(p->yaw + root_yaw_at(ANIM_TURN, dt)), p->t = dt;
            p->loco = loco_set(p)[move_set()][1], p->loco_t = 0;
            if (!ticked)
                stamina_tick(p, -1, 0, dt);
        } else if (moving && p->esd_loco) {
            int loco = loco_set(p)[move_set()][dashing ? 2 : p->gait == 1 ? 1 : 0];
            /* locked on (not sprinting): face the target and strafe with MoveParam row 0 walk / run B / L / R */
            float tp[3], face = stick_yaw;
            p->strafe = 0;
            if (!dashing && player_lock_target(p, tp)) {
                face = atan2f(tp[0] - p->pos.x, tp[2] - p->pos.z);
                float d = stick_yaw - face;
                while (d > 3.14159265f) d -= 6.2831853f;
                while (d < -3.14159265f) d += 6.2831853f;
                p->strafe = fabsf(d) < 0.785f ? 0 : fabsf(d) > 2.356f ? 1 : d > 0 ? 3 : 2;
                static const int walk[4] = {ANIM_WALK, ANIM_WALK_B, ANIM_WALK_L, ANIM_WALK_R},
                                 run[4] = {ANIM_RUN, ANIM_RUN_B, ANIM_RUN_L, ANIM_RUN_R};
                loco = p->gait == 1 ? run[p->strafe] : walk[p->strafe];
            }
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
                if (cur >= 0 && !(IS_DASH(cur) && !IS_DASH(loco))) {
                    const float ph = m->t / loop_len(cur);
                    t0 = (ph - floorf(ph)) * loop_len(loco);
                }
                if (cur < 0)
                    p->loco_cut = 0;
                lb_push(p, 1, loco, t0, cur < 0);
                p->lb[p->nlb - 1].born = 0;  /* (its time runs from this frame: the old loop's stride goes on) */
                p->loco_pending = 0;
            }
            p->loco = loco;
            /* the run / dash quick turn: the heading jumping more than QUICK_TURN since last frame keeps the facing and
             * asks the ESD for a00 640 (ctx+0x1DC bit 1 running, bit 0 dashing; group 0 state 38) */
            int quick = 0;
            const int was_moving = p->state == ST_MOVE;
            if (p->state == ST_MOVE && !p->strafe && fabsf(wrap(stick_yaw - p->want_yaw_prev)) > QUICK_TURN &&
                ((IS_DASH(loco) && p->dash_t >= QUICK_DASH_T) || (p->gait == 1 && p->run_t > QUICK_RUN_T)))
                quick = 1, quick_set = IS_DASH(loco) ? 1 : 2;
            /* a swing of more than RUN_SWING in one frame (quick turns too): the frame counts as a stop, the standing
             * clip (a00 804, standing's 0.30 s) comes in, and the loop starts again as from standing (live DSR, a 90
             * deg swing while running: the locomotion field -1 for 2 frames, the run clip new; 45 deg runs on, 46
             * restarts: the forward clip's +-45 deg sector, FUN_1403A6170) */
            int swing = 0;
            if (was_moving && !p->strafe && fabsf(wrap(stick_yaw - p->want_yaw_prev)) > RUN_SWING) {
                lb_push(p, 0, -1, 0, 1);
                p->loco_pending = 0, swing = 1, p->lag_fast = 1;
            }
            p->state = ST_MOVE;
            /* (the facing snaps to the stick on its frame: live DSR at 60 Hz, turns of 45 / 90 / 135 deg and stick
             * flicks; up to TURN_LARGE from standing, beyond it the large turn. A swing's frame is a stop: the facing
             * waits for the next) */
            if (player_lock_target(p, tp) && !dashing)
                turn_toward(p, face, dt);  /* locked on: FUN_14039fcc0 turns the facing at the rate */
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
        } else if (p->state == ST_MOVE && IS_DASH(p->loco) && model_anim(anims[dash_stop_anim()].id) >= 0) {
            /* the stick centred mid-dash: DSR's dash stop a00 511 (regen held by its TAE 225 window, its own root
             * motion, a move cancel from 0.267 s), played as the landings are (engine-driven, ESD actions replace it).
             * Letting go of Circle while still moving just runs on (live DSR trace; TECH_DEBT gameplay-14). 511 is a
             * new clip of the blend: the dash fades out under it (live DSR at 60 Hz: 511's time 1/60 on the release
             * frame) */
            struct LocoClip keep[LB_MAX];
            const int nkeep = p->nlb, stop = dash_stop_anim();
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
            else if (m && m->kind != 0)  /* the stick let go: the standing clip comes in (the blend's stop) */
                lb_push(p, 0, -1, 0, 1);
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
            float tp[3];  /* locked on: standing turns to the target */
            if (player_lock_target(p, tp))
                turn_toward(p, atan2f(tp[0] - p->pos.x, tp[2] - p->pos.z), dt);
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
