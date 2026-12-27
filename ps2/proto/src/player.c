/* The player: its frame (player_update), the pad's requests, its anims and actions, lock-on.
 *
 * Timing, cancel windows, hit windows, root motion, loop speeds and attack stamina come from the game's own files via
 * player_data.h (tools/export_player.py). Which action runs when (R1 chain, roll, backstep, jump, rolling / running
 * attacks) is decided by c0000.esd through the ESD runtime (esd.c): player_update maps the pad to the request slots the
 * ESD reads (f100 / f102 / f108), player_esd.c latches them through the TAE windows (the request model) and implements
 * the character's env functions and commands (player_esd_env / _cmd), and this file plays what the ESD asks for.
 * Locomotion (walk / run / dash) is the engine's WalkAnim in DSR, so it runs here, in player_update, while the ESD
 * enables it (c1_101). The rest of the player is split by subject: player_loco.c (root motion, loop lengths, turning,
 * the movement set), player_move.c (the move against the world: ground, walls, slopes, landing, respawn),
 * player_esd.c, player_stamina.c, player_draw.c; player_i.h is what they share. Stamina, turn and dash rules are the
 * exe's (addresses in each module; notes/EXE_FINDINGS.md). Values marked PROVISIONAL are not decoded yet; see
 * notes/PORTING.md. */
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

/* Walk/run: run above 0.97 + 0.01, back to walk below 0.97 - 0.01 (WalkAnim_Twist +0x21C / +0x220). ASSUMED pad
 * mapping: main.c gives a per-axis 0.18 dead zone with full tilt = 1; worn DualShock sticks often stop short of the
 * rim, so a radial tilt of STICK_FULL counts as 1.0 (PC magnitudes are already normalized by the input layer). */
#define RUN_ON 0.98f
#define RUN_OFF 0.96f
#define STICK_FULL 0.92f

static int in_window(int anim, int type, float t)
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
    p->gait = -1;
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

void start_anim(Player *p, PlayerState st, int anim, int stamina_cost)
{
    p->state = st;
    p->anim = anim;
    p->t = 0;
    p->speed = 0;
    set_stamina(p, p->stamina - stamina_cost);
}

/* Running jump: Circle released while dashing opens a 0.2 s window (FUN_140398920 +0x340 = 0x3E4CCCCD); pressing it
 * again requests slot 42 -> ESD group 1 state 36: f1001() > 10, c1_1001(-30), anim f110(5) = MoveParam dashEscapeF */
#define JUMP_WINDOW 0.2f
#define JUMP_COST 30
/* Root-motion reduction (TAE 236, FUN_140343660 / FUN_14037c250): delta *= 1 - clamp(v * (1 - mobility), 0, 1);
 * mobility = PlayerIns vtable+0x5A0 FUN_140360bf0 = FUN_1402e1c20(equip weight / max load): < 0.5 -> 0.9,
 * 0.5 -> 0.75, <= 1 -> 0.85, > 1 -> 0.6. Warrior: 21.4 / 52 (max load 40 + END: FUN_140362340 not decoded) */
#define MOBILITY 0.9f

/* Value of a TAE ramp (Grad) of this type at t, or `none` outside every window */
static float grad_at(int anim, int type, float t, float none)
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

float gravity_scale(const Player *p)
{
    if (!playing_anim(p))
        return 1;
    if (in_window(p->anim, FLAG_IGNORE_GRAVITY, p->t))
        return 0;
    return grad_at(p->anim, 27, p->t, 1);
}

/* For combat.c: the TAE id of the attack animation playing, or -1 */
int player_attack_anim(const Player *p)
{
    return p->state == ST_ATTACK ? anims[p->anim].id : -1;
}

int esd_action(const Player *p) { return p->state == ST_ATTACK || p->state == ST_ROLL || p->state == ST_JUMP; }

void player_update(Player *p, const Input *in, float cam_yaw, float dt)
{
    V3 old = p->pos;
    p->frame_dt = dt;
    /* stats / equipment changed in a menu (level up, armour): new maxima at once (chrstat.c) */
    if (chr_stats.valid && (p->hp_max != chr_stats.hp_max || p->stamina_max != chr_stats.stamina_max)) {
        if (p->hp > 0)
            p->hp = p->hp + (chr_stats.hp_max - p->hp_max) > 0 ? p->hp + (chr_stats.hp_max - p->hp_max) : 1;
        p->hp_max = chr_stats.hp_max, p->stamina_max = chr_stats.stamina_max;
        if (p->hp > p->hp_max)
            p->hp = p->hp_max;
        set_stamina(p, p->stamina);
    }
    float tilt = sqrtf(in->mx * in->mx + in->my * in->my);
    if (tilt > 1)
        tilt = 1;
    /* camera-relative stick heading */
    float stick_yaw = cam_yaw + atan2f(in->mx, in->my);
    int moving = tilt > 0.2f;
    {   /* f212 forward flick: the stick leaves the dead zone pointing within 45 deg of the facing */
        float d = stick_yaw - p->yaw;
        while (d > 3.14159265f) d -= 6.2831853f;
        while (d < -3.14159265f) d += 6.2831853f;
        if (p->prev_tilt <= 0.2f && tilt > 0.2f && d > -0.785f && d < 0.785f)
            p->fwd_flick = 0;
        else
            p->fwd_flick += dt;
        if (tilt <= 0.2f)
            p->fwd_flick = 1;
        p->prev_tilt = tilt;
    }

    /* gait with the exe's walk/run hysteresis; dashing needs the run gait for > DASH_RUN_TIME */
    float mag = tilt / STICK_FULL;
    p->gait = !moving ? -1 : (p->gait == 1 ? mag >= RUN_OFF : mag > RUN_ON);
    p->run_t = p->gait == 1 ? p->run_t + dt : 0;

    /* Circle: tap (release before ROLL_TAP) = roll / backstep, hold = dash, as in DS1; released while dashing and
     * pressed again within JUMP_WINDOW = running jump (FUN_140398920; the DSR L3-jump option is not modelled) */
    int roll_pressed = 0, jump_pressed = in->circle && p->circle_held == 0 && p->jump_window > 0;
    if (p->jump_window > 0)
        p->jump_window -= dt;
    if (in->circle)
        p->circle_held += dt;
    else {
        if (p->circle_held > 0 && p->circle_held < ROLL_TAP && p->stamina > STEP_RELEASE_MIN)
            roll_pressed = 1;
        if (p->circle_held >= ROLL_TAP && p->state == ST_MOVE && p->loco == ANIM_DASH && moving)
            p->jump_window = JUMP_WINDOW;
        p->circle_held = 0;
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
            if (p->lock && moving) {
                float d = stick_yaw - p->yaw;
                while (d > 3.14159265f) d -= 6.2831853f;
                while (d < -3.14159265f) d += 6.2831853f;
                slot = fabsf(d) < 0.785f ? 15 : fabsf(d) > 2.356f ? 16 : d > 0 ? 18 : 17;
            }
            p->trig[moving ? slot : REQ_BACKSTEP] = 1;
        }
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

    int ticked = 0;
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
        if (p->hitstop > 0)  /* hit stop: the anim (and its root motion) holds for hitStopTime (TECH_DEBT combat-12) */
            p->hitstop -= dt;
        else
            p->t += dt;
        root_at(p->anim, p->t, &f1, &s1);
        float df = (f1 - f0) * keep, ds = (s1 - s0) * keep, sy = sinf(p->yaw), cy = cosf(p->yaw);
        p->pos.x += sy * df + cy * ds;
        p->pos.z += cy * df - sy * ds;
        if (moving && !in_window(p->anim, FLAG_DISABLE_TURNING, p->t) && p->anim != event_anim) {
            /* locked on, actions turn to the target and rolls / steps keep their facing (the side roll went with
             * the stick before) */
            float tp[3];
            if (!player_lock_target(p, tp))
                turn_toward(p, stick_yaw, dt);
            else if (!(p->anim >= ANIM_ROLL_B && p->anim <= ANIM_STEP_O) && p->anim != ANIM_ROLL &&
                     p->anim != ANIM_BACKSTEP)
                turn_toward(p, atan2f(tp[0] - p->pos.x, tp[2] - p->pos.z), dt);
        }
        p->invincible = in_window(p->anim, FLAG_INVINCIBLE, p->t);
        p->hitting = in_window(p->anim, -1, p->t);
        stamina_tick(p, p->anim, p->t, dt);
        ticked = 1;
        /* landing is engine-driven (not an ESD state): it ends by itself or by a move cancel */
        if (p->state == ST_LAND && (p->t >= anims[p->anim].length || (moving && in_window(p->anim, FLAG_MOVE_CANCEL, p->t))))
            p->state = ST_IDLE;
    }

    /* an event anim has no ESD state to end it: it ends with its TAE (a loop plays until another one replaces it) */
    if (player_event_anim_playing(p) && p->t >= anims[p->anim].length && !anims[p->anim].loop)
        p->state = ST_IDLE;
    if (!player_event_anim_playing(p))
        event_anim = -1;
    /* the ESD: may start or end an action (player_esd_cmd) */
    esd.p = esd.chr = p, esd.in = in, esd.dt = dt;
    esd_update(&esd);
    if (test_active()) {  /* test runs: the action group's state changes, for scripts that check a move */
        static int last1 = -1;
        int s1 = esd_state(&esd, 1);
        if (s1 != last1)
            printf("player: esd 1 state %d (anim %s t %.2f) at %.2f %.2f yaw %.2f\n", s1,
                   esd_action(p) ? anims[p->anim].name : "-", p->t, p->pos.x, p->pos.z, p->yaw);
        last1 = s1;
    }

    if (!playing_anim(p) && p->state != ST_FALL && p->state != ST_DEAD) {
        p->invincible = p->hitting = 0;
        if (moving && p->esd_loco) {
            int loco = dashing ? ANIM_DASH : p->gait == 1 ? ANIM_RUN : ANIM_WALK;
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
            if (loco != p->loco || p->state != ST_MOVE) {
                /* keep the stride phase when switching walk/run/dash, as the loops are aligned at frame 0 */
                float ph = p->loco_t / loop_len(p->loco);
                p->loco = loco;
                p->loco_t = (ph - floorf(ph)) * loop_len(loco);
            }
            p->state = ST_MOVE;
            turn_toward(p, face, dt);
            /* the loop's own root motion moves the character, as in the game (no constant speed) */
            float loop = loop_len(p->loco), t0 = fmodf(p->loco_t, loop), t1 = t0 + dt, f0, s0, f1, s1;
            root_at(p->loco, t0, &f0, &s0);
            if (t1 <= loop) {
                root_at(p->loco, t1, &f1, &s1);
            } else {  /* wrapped: rest of this cycle + start of the next */
                float fe, se, fw, sw;
                root_at(p->loco, loop, &fe, &se);
                root_at(p->loco, t1 - loop, &fw, &sw);
                f1 = fe + fw, s1 = se + sw;
            }
            p->speed = (f1 - f0) / dt;
            /* strafe loops move sideways: both root components, as the action anims */
            float df = f1 - f0, ds = p->strafe >= 2 ? s1 - s0 : 0;
            p->pos.x += sinf(p->yaw) * df + cosf(p->yaw) * ds;
            p->pos.z += cosf(p->yaw) * df - sinf(p->yaw) * ds;
            p->loco_t += dt;
            if (!ticked)
                stamina_tick(p, p->loco, t0, dt);
        } else {
            p->state = ST_IDLE;
            p->speed = 0;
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
    if (p->on_map)
        constrain(p, old);
}

int player_breaks_objects(const Player *p)
{
    int s = player_esd_state(1);
    return (p->state == ST_MOVE && p->loco == ANIM_DASH) ||
           (p->state == ST_ROLL && ((s >= 32 && s <= 35) || (s >= 37 && s <= 40)));
}

const char *player_state_name(const Player *p)
{
    static char buf[48];
    if (esd_ok && (esd_action(p) || p->state == ST_IDLE || p->state == ST_MOVE)) {
        const char *n = p->state == ST_IDLE ? "IDLE" : p->state == ST_MOVE ? (p->loco == ANIM_DASH ? "DASH" :
                        p->loco == ANIM_RUN ? "RUN" : "WALK") : anims[p->anim].name;
        int id = p->state == ST_MOVE ? anims[p->loco].key : esd_action(p) ? anims[p->anim].key : 0;
        snprintf(buf, sizeof buf, "ESD %d/%d %s %d", esd_state(&esd, 0), esd_state(&esd, 1), n, id);
        return buf;
    }
    switch (p->state) {
    case ST_IDLE: return "IDLE";
    case ST_MOVE: return p->loco == ANIM_DASH ? "DASH A00_0510" : p->loco == ANIM_RUN ? "RUN A00_0500" : "WALK A00_0200";
    default:
        snprintf(buf, sizeof buf, "%s %d", anims[p->anim].name, anims[p->anim].key);
        return buf;
    }
}
