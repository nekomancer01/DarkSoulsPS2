/* The player's ESD side: the ESD program and its context, the request model (the pad's request slots latched
 * through the TAE windows), the character's env functions and commands, the event anims, and the ESD step that ends
 * each frame (notes/MOVEMENT.md, "The frame"). */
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

EsdProgram esd_prog;
EsdCtx esd;
int esd_ok;
int esd_moving;       /* this frame's stick state, for actions the ESD starts */
float esd_stick_yaw;

/* ---- ESD request model (exe: ESD ctx update FUN_140388020 -> FUN_140388790, TAE flags FUN_140340580) ---- */

/* Anim an event forced on the player (EMEVD 2003[18], player_event_anim), -1 none */
int event_anim = -1;

float player_event_anim(Player *p, int id)
{
    for (int i = 0; i < ANIM_COUNT; i++)
        if (anims[i].key == id) {
            /* plays as an action outside both ESD groups: their c1_3 anims and stops are ignored until it ends
             * (ASSUMED: DSR's event anim slot outranks the ESD's, TECH_DEBT event-18) */
            start_anim(p, ST_ROLL, i, 0);
            p->esd_group = -1, p->esd_layer = 99;
            event_anim = i;
            return anims[i].length;
        }
    return 0;
}

int player_event_anim_playing(const Player *p) { return event_anim >= 0 && esd_action(p) && p->anim == event_anim; }

int player_event_anim_id(const Player *p) { return player_event_anim_playing(p) ? anims[p->anim].key : -1; }

float player_anim_message(int id, int msg)
{
    for (int i = 0; i < ANIM_COUNT; i++)
        if (anims[i].key == id)
            for (int w = 0; w < anims[i].nwin; w++)
                if (anims[i].win[w].type == EZ_MESSAGE - msg)
                    return anims[i].win[w].start;
    return -1;
}

/* The anim whose TAE drives the flags this frame: the playing one-shot, else the locomotion loop (idle a00_0000 is
 * not exported and has no ChrActionFlags) */
static int flag_anim(const Player *p)
{
    if (playing_anim(p))
        return p->anim;
    return p->state == ST_MOVE ? p->loco : -1;
}

static void set_slots(unsigned char *a, const unsigned char *slots, int n)
{
    for (int i = 0; i < n; i++)
        a[slots[i]] = 1;
}

/* One ChrActionFlag (TAE event 0) active this frame -> ctx fields, as FUN_140340580. "Key Input" flags open the input
 * buffer of their request slots (ctx+0x1A0), "Anim Cancel" flags enable them (ctx+0xF2); the rest are bits of
 * ctx+0xA0 / +0xA4. Some also open hold windows: ctx+0x127 (hold_en) / +0x15C (hold_acc), FUN_140340580 cases 1, 4,
 * 21, 22, 87. */
static void apply_flag(Player *p, int f)
{
    static const unsigned char lh[] = {1, 19, 20, 51, 52}, magic[] = {2, 3},
        steps[] = {9, 10, 11, 12, 15, 16, 17, 18, 42},
        /* live DSR (a request-layer trace of a backstep): Common Key Input opens slot 14 (item) with the rest, on the
         * same frame (ctx+0x1A0); flag 97 still hides 2 / 3 / 14 where an anim sets it (no_magic) */
        common[] = {0, 1, 2, 3, 9, 10, 11, 12, 14, 15, 16, 17, 18, 19, 20, 42, 51, 52},
        guard[] = {1, 21, 51, 52}, common_hold[] = {0, 1, 5, 21, 51, 52};
    static const struct { unsigned char flag; unsigned bit; } a0[] = {
        {7, 1}, {3, 2}, {5, 4}, {6, 8}, {8, 0x10}, {11, 0x20}, {78, 0x20}, {17, 0x40}, {18, 0x80}, {56, 0x100},
        {57, 0x200}, {19, 0x800}, {27, 0x1000}, {51, 0x2000}, {39, 0x4000}, {50, 0x8000}, {44, 0x10000},
        {28, 0x20000}, {43, 0x40000}, {20, 0x80000}, {32, 0x100000}, {49, 0x200000}, {55, 0x400000},
        {52, 0x800000}, {53, 0x1000000}, {54, 0x2000000}, {24, 0x4000000}, {45, 0x8000000}, {37, 0x10000000},
        {38, 0x20000000}, {40, 0x40000000}, {41, 0x80000000u}}, a4[] = {
        {42, 1}, {59, 2}, {60, 4}, {61, 0x20}, {63, 0x40}, {64, 0x80}, {83, 0x100}, {65, 0x200}, {66, 0x400},
        {84, 0x800}, {69, 0x1000}, {70, 0x2000}, {67, 0x4000}, {68, 0x8000}, {71, 0x10000}, {73, 0x20000},
        {74, 0x40000}, {75, 0x100000}, {80, 0x200000}, {81, 0x400000}, {76, 0x800000}, {72, 0x1000000},
        {82, 0x2000000}, {85, 0x4000000}, {88, 0x8000000}, {92, 0x10000000}, {94, 0x80000000u}};
    switch (f) {
    case 1: p->req_buffer[REQ_R1] = 1;                                    /* Right Hand Attack Key Input */
        p->hold_en[REQ_R1] = p->hold_en[REQ_R2] = 1; return;
    case 4: p->req_enable[REQ_R1] = 1;                                    /* Right Hand Attack Anim Cancel */
        p->hold_acc[REQ_R1] = p->hold_acc[REQ_R2] = 1; return;
    case 21: set_slots(p->hold_en, guard, 4); return;                     /* Guard Key Input (hold) */
    case 22: set_slots(p->hold_acc, guard, 4); return;                    /* Guard Anim Cancel (hold) */
    case 9: set_slots(p->req_buffer, lh, 5); return;                      /* Left Hand Attack Key Input */
    case 10: set_slots(p->req_buffer, magic, 2); return;                  /* Magic Key Input */
    case 16: set_slots(p->req_enable, lh, 5); return;                     /* Left Hand Attack Anim Cancel */
    case 25: set_slots(p->req_buffer, steps, 9); return;                  /* Step Movement Key Input */
    case 26: set_slots(p->req_enable, steps, 9); return;                  /* Step Movement Anim Cancel */
    case 29: set_slots(p->req_enable, magic, 2); return;                  /* Magic Anim Cancel */
    case 30: p->req_buffer[14] = 1; return;                               /* Item Key Input */
    case 31: p->req_enable[14] = 1; return;                               /* Item Anim Cancel */
    case 35: p->req_buffer[7] = 1; return;                                /* First Step RH Attack Key Input */
    case 36: p->req_enable[7] = 1; return;                                /* First Step RH Attack Anim Cancel */
    case 87: set_slots(p->req_buffer, common, sizeof common);             /* Common Key Input */
        set_slots(p->hold_en, common_hold, sizeof common_hold); return;
    case 97: p->no_magic = 1; return;                                     /* Disable Magic / Item Use Cancel */
    }
    for (unsigned i = 0; i < sizeof a0 / sizeof a0[0]; i++)
        if (a0[i].flag == f)
            p->ctx_a0 |= a0[i].bit;
    for (unsigned i = 0; i < sizeof a4 / sizeof a4[0]; i++)
        if (a4[i].flag == f)
            p->ctx_a4 |= a4[i].bit;
}

/* A ChrActionFlag window active over the frame's anim time range (t0, t1], as DSR's TAE event query has it
 * (FUN_140444780(tae, t_prev, t_now): an event is reported when start <= t_now and t_prev < end): a window opens on
 * the frame whose time reaches its start and holds through the frame its end falls in. Live DSR: a00 700's R1 Anim
 * Cancel (flag 4) from 0.800 and 680's from 0.600, the rolling / backstep attacks start on the frames the roll and the
 * backstep reach those times (48 and 36 DSR frames in); a 1/60 s slack on the start here began them a frame early at
 * 60 Hz, every bone a frame ahead through the attack (the hands 25-48 cm at the swing). (Anim Cancel flags also open
 * early through TAE 300 ramps: cancel_ramps.) By tae.h's rule, but on the time the frame will reach: the flags are read
 * before the clocks move, so the trackers are a frame behind here */
static int flag_on(const Window *w, float t0, float t1)
{
    if (t1 < t0)  /* (a loop wrapped this frame: (t0, length] and [0, t1]) */
        return t0 + TAE_EPS < tae_due(w->end) || tae_due(w->start) <= t1 + TAE_EPS;
    return tae_over(w->start, w->end, t0, t1);
}

/* TAE 300 ChrActionGradient on an Anim Cancel flag (FUN_1403410f0): over its window (flag_on's rule) the ramp's value
 * at the frame's time is from + (to - from) x (t - start) / (end - start), not clamped; while the input is below it
 * the flag is set. Every such ramp in c0000 runs 0 -> 1 and ends where its flag's TAE window starts, so it opens the
 * cancel early: input 1 (the load class position, load_class_pos) on the rolls and steps (live DSR: a00 710 at 38 %
 * load, position 0.52, left for the rolling attack at 1.067 s against its flag 4 at 1.100; 720 at 76 % at 1.567
 * against 1.600; 700 at 24 %, 0.96, at 0.800), input 2 (the attacking hand's weaponWeightRate: 0 for most weapons,
 * then the frame after the ramp starts) on the weapons' attacks (live a23 3000 flag 4 at 0.683, its ramp from 0.667) */
static void cancel_ramps(Player *p, int anim, float t0, float t1)
{
    static const unsigned char flags[] = RAMP_FLAGS;
    const AnimData *a = &anims[anim];
    for (int i = 0; i < a->nwin; i++) {
        const Window *w = &a->win[i];
        if (w->type < CANCEL_RAMP || w->end <= w->start || !flag_on(w, t0, t1))
            continue;
        const int input = (w->type >> 8) & 0x3F;
        const ItemWeapon *wp = input == 2 ? hand_weapon(p->anim_hand) : 0;
        const float in = input == 1 ? load_class_pos() : wp ? wp->weight_rate / 100.0f : 0,
                    v = (t1 - w->start) / (w->end - w->start);  /* (the ramp 0 -> 1, export_player.py) */
        /* (a tie does not set it: live DSR, the medium save at exactly 37.5 %, position 0.500, left its roll as the
         * ramp passed 0.667, not on the frame it reached 0.500) */
        if (in >= v - 1e-4f)
            continue;
        for (unsigned b = 0; b < sizeof flags; b++)
            if (w->type & 1 << b)
                apply_flag(p, flags[b]);
    }
}

/* Before the ESD steps: this frame's flags from the playing anim's TAE windows, then the request latches */
void update_requests(Player *p)
{
    memset(p->req_enable, 0, sizeof p->req_enable);
    memset(p->req_buffer, 0, sizeof p->req_buffer);
    memset(p->hold_en, 0, sizeof p->hold_en);
    memset(p->hold_acc, 0, sizeof p->hold_acc);
    memset(p->held, 0, sizeof p->held);
    p->ctx_a0 = p->ctx_a4 = 0;
    p->no_magic = 0;
    int anim = flag_anim(p);
    if (anim >= 0) {
        const AnimData *a = &anims[anim];
        /* the anim time this frame reaches (the ESD steps after the anim advances): live DSR buffers an R1 pressed on
         * the frame its Key Input window opens (a second R1 0.50 s into the first chains, 0.45 s does not); the time
         * before the advance was a 30 Hz frame stale and missed it */
        const float adv = p->hitstop > 0 ? 0 : p->frame_dt;
        const int act = playing_anim(p);
        const float t0 = act ? p->t : fmodf(p->loco_t, loop_len(anim)),
                    t1 = act ? p->t + adv : fmodf(p->loco_t + p->frame_dt, loop_len(anim));
        for (int i = 0; i < a->nwin; i++)
            if (a->win[i].type > 0 && a->win[i].type < CANCEL_RAMP && flag_on(&a->win[i], t0, t1))
                apply_flag(p, a->win[i].type);
        if (act)
            cancel_ramps(p, anim, t0, t1);
    }
    /* an upper-body anim the archives lack (the two-hand changes a00 30 / 42 / 90): its state waits for flags that
     * never come, so it gets the idle anim's (a00 0: 4 16 26 29 31 32; ASSUMED) */
    if (p->ovl_missing) {
        static const unsigned char idle_flags[] = {4, 16, 26, 29, 31, 32};
        for (unsigned i = 0; i < sizeof idle_flags; i++)
            apply_flag(p, idle_flags[i]);
    }
    /* the upper-body layer's anim carries ChrActionFlags too (the weapon switch end a00 86: flag 32 lets group 1
     * state 221 take the next switch; guard poses: flags 21 / 22 hold windows); its clock moves on after this */
    if (p->ovl_anim >= 0) {
        const AnimData *a = &anims[p->ovl_anim];
        const float len = anims[p->ovl_anim].length,
                    t1 = p->ovl_loop && len > 0 ? fmodf(p->ovl_t + p->frame_dt, len) : p->ovl_t + p->frame_dt;
        for (int i = 0; i < a->nwin; i++)
            if (a->win[i].type > 0 && a->win[i].type < CANCEL_RAMP && flag_on(&a->win[i], p->ovl_t, t1))
                apply_flag(p, a->win[i].type);
    }
    /* FUN_140388020: no stamina, no buffered requests */
    if (p->stamina < 1)
        memset(p->latch, 0, sizeof p->latch), memset(p->hold_latch, 0, sizeof p->hold_latch);
    /* c1_146 (ctx+0x1DC bit 19) accepts every input while the state that set it lasts (FUN_140388790) */
    int all = (p->ctx_1dc >> 19) & 1;
    if (all && esd_state(&esd, 1) != p->accept_all_state) {
        memset(p->latch, 0, sizeof p->latch);
        p->ctx_1dc &= ~0x80000u;
        all = 0;
    }
    /* a press is buffered only inside its slot's Key Input window (FUN_140388790); requests cannot be made in the
     * air or while dead anyway */
    for (int i = 0; i < REQ_SLOTS; i++)
        if (all || p->req_buffer[i])
            p->latch[i] |= p->trig[i];
    /* hold requests (FUN_140388790), behind the stamina gate of FUN_140388020. Slot 21 (guard) latches once its
     * button has been down longer than one frame inside a hold window; the others on a press inside one. The held
     * result (f220 / f243) needs the slot's accept window too. ASSUMED (TECH_DEBT esd-8): the latch of slots other
     * than 21 lasts until the next ESD anim starts, as the request latches (FUN_140388670); dropping it on release
     * lost every tapped R2 combo (the second R2 never reached its accept window) */
    if (p->stamina < 1)
        return;
    for (int i = 0; i < REQ_SLOTS; i++) {
        if (i == REQ_GUARD) {
            if (!p->hold_en[i])
                p->hold_timer21 = 0;
            else if (p->hold_time[i] <= 0)
                p->hold_timer21 = 0, p->hold_latch[i] = 0;
            else if ((p->hold_timer21 += p->frame_dt) > p->frame_dt)
                p->hold_latch[i] = 1;
        }
        if (p->hold_en[i] && p->trig[i])
            p->hold_latch[i] = 1;
        if (p->hold_acc[i] && p->hold_latch[i])
            p->held[i] = 1;
    }

}

static void c1_12_sync(Player *p, int anim, int sel, int anim_b, float w)
{
    const int b = anim_b >= 0 ? anim_for(p, sel, anim_b) : -1;
    if (b < 0 || model_anim(anims[b].id) < 0 || w <= 0)
        return;
    w = w > 1 ? 1 : w;
    const float la = anims[anim].length, lb = anims[b].length, len = (1 - w) * la + w * lb;
    if (la <= 0 || len <= 0)
        return;
    p->sync_b = b, p->sync_w = w, p->sync_rate = la / len;
}

/* One ESD step, the last thing in the frame: it may start or end an action (player_esd_cmd) for the next frame to
 * play. DSR's frame is input -> the character's update and the proxy -> the ESD (live DSR: the ESD enters a fall /
 * landing state on the frame its proxy goes airborne / grounds, all 13 such transitions recorded; an action out of the
 * loop moves by the loop on its first frame, and nothing of an action the ESD ends moves twice), so the anims step,
 * the locomotion moves and constrain() runs before it (notes/MOVEMENT.md, "The frame"). */
static unsigned esd_steps;  /* ESD steps so far (the upper-body layer's same-step stop and replay, player_esd_cmd) */

void esd_step(Player *p, const Input *in, float dt)
{
    esd_steps++;
    esd.p = esd.chr = p, esd.in = in, esd.dt = dt;
    if (p->quick_turn)  /* last frame's quick turn, for this ESD step (f211 / f253; live DSR: ctx+0x1DC bit 1 on the
                         * frame after the swing, together with 640) */
        p->ctx_1dc |= p->quick_turn == 1 ? 1u : 2u;
    esd_update(&esd);
    if (!(esd_action(p) && IS_QTURN(p->anim)))  /* (the request holds while the quick turn plays) */
        p->ctx_1dc &= ~3u, p->quick_turn = 0;
    if (test_active()) {  /* test runs: both groups' state changes, for scripts that check a move */
        static int last0 = -1, last1 = -1;
        const int s0 = esd_state(&esd, 0), s1 = esd_state(&esd, 1);
        if (s0 != last0)
            printf("player: esd 0 state %d (anim %s t %.2f)\n", s0, esd_action(p) ? anims[p->anim].name : "-", p->t);
        last0 = s0;
        if (s1 != last1)
            printf("player: esd 1 state %d (anim %s t %.2f) at %.2f %.2f yaw %.2f\n", s1,
                   esd_action(p) ? anims[p->anim].name : "-", p->t, p->pos.x, p->pos.z, p->yaw);
        last1 = s1;
    }
}

/* The run-up: DSR's halberds (a38, a67: the only sets with x3501 / x3502) play their running attack's run-up first,
 * reported as the attack all along (ChrCtrl+0x400 383500), the attack itself from its start once the run-up's clip has
 * played, cut in (no TAE 16, a c1_3 blend of 0). Live DSR's anim pool (skel/skelrec.py's pool, m38_dash / m38_bstep):
 * a38 3502 out of a dash, 3501 out of a backstep (4502 / 4501 two-handed), each faded in over its 0.167 s and played
 * to 0.53 s, then 3500 at 1/60 at full weight */
int run_up_for(const Player *p, int anim)
{
    const int x = anims[anim].key % 10000;
    if (x != 3500 && x != 4500)
        return -1;
    /* out of a backstep: still playing it, or the ESD stopped it this frame (fade_stop, the stopped one in fade_anim);
     * not an action that ended before (p->anim keeps naming it); a dash is locomotion */
    const int src = p->state == ST_ROLL ? p->anim : p->fade_stop ? p->fade_anim : -1;
    const int b = src >= 0 ? anim_base(src) : -1;
    const int bstep = b == ANIM_BACKSTEP || (b >= ANIM_STEP_M && b <= ANIM_STEP_U);
    const int r = anim_key(anims[anim].key + (bstep ? 1 : 2));
    return r >= 0 && anims[r].id >= 0 && model_anim(anims[r].id) >= 0 ? r : -1;
}

void run_up_end(Player *p)
{
    const int a = p->chain_next - 1, h = p->chain_hand;
    start_anim(p, p->state, a, anim_stamina(a, h));
    anim_set_hand(p, h);
    stamina_due_tick(p);
    p->anim_src = 1;
    p->pose_blend = anims[a].blend >= 0 ? anims[a].blend : 0;
}

int player_esd_state(int group) { return esd_ok ? esd_state(&esd, group) : -1; }

/* Back to the ESD's start states with no pending requests (respawn) */
void player_esd_reset(Player *p)
{
    memset(p->trig, 0, sizeof p->trig);
    memset(p->latch, 0, sizeof p->latch);
    p->ctx_1dc = 0;
    p->ctx_1e0 = p->ctx_454 = 0;
    p->esd_loco = 1;
    esd.p = esd.chr = p;
    esd_start(&esd);
}

/* ---- ESD env functions and commands of the character (EzStateActionEnv FUN_14038b540 / EzStateActionEvent
 * FUN_14038dae0; names in data/esd_names.json). Ids not handled here return 0 / do nothing (TECH_DEBT esd-1). ---- */

/* Steps (backstep, rolls, jump): the slots f108 accepts, mask 0x40000079e00 in FUN_140386af0 */
static int is_step(int slot) { return slot >= 0 && slot < 43 && ((0x40000079e00ULL >> slot) & 1); }

/* ctx+0xF2[slot] with ctx+0xF1 (flag 97) hiding the magic / item slots 2, 3, 14 */
static int enabled(const Player *p, int s)
{
    if (p->no_magic && (s == 14 || s == 2 || s == 3))
        return 0;
    return p->req_enable[s];
}

/* FUN_140323c60(chr, enabled): stamina >= 1, and the slot enabled or !FUN_14032c4f0(chr). FUN_14032c4f0 is 1 while
 * the chr has a partner link (handles chr+0x16C..+0x178 differ from the invalid handle 0x20FFFFFFFF at 0x141A2BC90:
 * throws); the port has none, so only stamina gates. (c0000 group 0 state 15 -> 19 tests f100(0) during a00_1500,
 * which opens no Anim Cancel window: the plunge needs this gate open.) */
static int gate(const Player *p, int s) { (void)s; return p->stamina >= 1; }

/* f102: FUN_140386910 (the per-slot timer ctx+0x320 belongs to hold-type inputs this build does not make) */
static int requested(const Player *p, int s) { return gate(p, s) && enabled(p, s) && p->latch[s]; }

int player_esd_env(EsdCtx *c, int id, const float *a, int n, float *out)
{
    Player *p = c->p;
    int s = n > 0 ? (int)a[0] : 0, slot = s >= 0 && s < REQ_SLOTS;
    float v = 0;
    switch (id) {
    case 0:     /* IsAnimEnd: no ESD anim (ctx+0x80 handle) or it ended, or a move cancel cut it (FUN_14037b3e0) */
    case 1:     /* IsMoveAnimEnd: the c1_4 handle (ctx+0x78) */
        /* the upper-body layer (guard): c1_3 on layer 4 answers f0, c1_4 / c1_13 answer f1 */
        if (p->ovl_anim >= 0 && (id == 0) == (p->ovl_cmd == 3)) {
            v = !p->ovl_loop && p->ovl_t >= anims[p->ovl_anim].length;
            break;
        }
        v = !(esd_action(p) || p->state == ST_DEAD) || (p->t >= anims[p->anim].length && !p->chain_next) ||
            (esd_moving && (p->ctx_a0 & CTX_A0_MOVE_CANCEL));
        /* (the move cancel is ctx+0xA0 bit 5 as this frame's TAE set it, FUN_14037b3e0: flag 11's window or its TAE
         * 300 ramp, update_requests; reading flag 11's window alone missed the ramps, an R1 left by the stick 83 ms
         * late) */
        /* (the move cancel at the anim's time, not a frame ahead: live DSR plays a run's quick turn a00 640 for 6
         * frames, its window from 0.1 s; the rolls' and attacks' exits are the same either way in every recording) */
        break;
    case 100: v = slot && gate(p, s) && p->trig[s]; break;                      /* IsButtonTriggered */
    case 101: v = slot && !p->pad_held[s] && p->pad_prev[s]; break;            /* IsButtonReleased */
    case 102: v = slot && requested(p, s); break;                                 /* IsActionRequested */
    /* FUN_1403867b0: manipulator +0xF0[slot], the hold time. ASSUMED (TECH_DEBT esd-8): -1 while the button is up,
     * since c0000 ends its guard states on f103(1) < 0 and enters them on f103(21) >= 0 */
    case 103: v = slot ? p->hold_time[s] : -1; break;
    case 220: v = slot && p->held[s]; break;                                    /* ctx+0x2E1[slot] */
    case 243: v = gate(p, REQ_GUARD) && p->held[REQ_GUARD]; break;               /* FUN_140386a70(ctx, 21) */
    case 104: v = p->hold_req != p->hold_style ? p->hold_req : 0; break;  /* FUN_140386d50: requested hold style */
    case 105: v = 0; break;      /* ctx+0x42C[i]: event requests (none; gestures come in through f100) */
    case 108: v = slot && is_step(s) && requested(p, s); break;                 /* IsStepRequested */
    case 109: v = p->switch_req; break;  /* PlayerIns vt+0x438: weapon switch request (1 right, 2 left; ASSUMED) */
    case 110: v = s >= 0 && s < 6 ? move_escape[move_set() * 6 + s] : -1; break;  /* GetRollAnimId */
    case 111:   /* FUN_140386bb0: FUN_140323c60(chr, ctx+0x49E any slot enabled) && manipulator +0x1C4 (some request
                 * made this frame) */
        for (int i = 0; i < REQ_SLOTS; i++)
            v = v || p->trig[i];
        v = v && gate(p, 0);
        break;
    case 112:   /* ctx+0x49D, set by FUN_140388790: some request is actionable now (f102 / f108 per slot) */
        for (int i = 0; i < REQ_SLOTS; i++)
            v = v || requested(p, i) || p->held[i];  /* ... or ctx+0x2E1 (a held request: R2 combos, guard) */
        break;
    case 207: v = p->hold_style; break;  /* GetWeaponHoldStyle: chr+0x198[0] */
    case 211: v = p->ctx_1dc & 1; break;
    case 219: v = p->state != ST_MOVE ? 0 : loco_gait(p->loco); break;
    case 225:   /* GetWeaponMotionCategory(hand): FUN_1403261d0 returns the hold style for -1 when one-handed; 2 reads
                 * chr+0x198 [3], the locomotion set (player_weapon.c loco_set_id: 0 one-handed for most weapons, so
                 * the parry c1_3(0, 5100 + f225(2)) is a48 5100) */
        v = s == 1 ? hand_motion(HAND_R) : s == 0 ? hand_motion(HAND_L) : s == -1 ? (p->hold_style == 3 ?
            hand_motion(HAND_R) : p->hold_style == 2 ? hand_motion(HAND_L) : 1) : s == 2 ? loco_set_id(p) : -1;
        break;
    /* f212: manipulator +0x204 > 0 (case 0xD4), a forward-input timer of the pad manipulator whose writer was not
     * found. ASSUMED (TECH_DEBT esd-12): DS1's kick / jumping attack input, the stick pushed from neutral to forward
     * within the last 0.2 s */
    case 212:
        v = p->fwd_flick < 0.2f;
        break;
    case 226: v = (p->ctx_1dc >> 5) & 1; break;
    /* f227 / f232 (FUN_1403239f0 / FUN_140323bf0): the attuned spell's MagicParam (param table 14) refType (+0x25) /
     * castable; f231 / f233 (FUN_140323b20 / FUN_140325230): the quick item's EquipParamGoods (table 3) goodsUseAnim
     * (+0x3E, 0xFF when unusable) / usable. No spells in this build: f227 0xFF, f232 0. */
    case 227: v = 255; break;
    case 232: v = 0; break;
    case 231:   /* goodsUseAnim of the quick item; DSR swaps an empty Estus Flask for goods 200 (goodsUseAnim 254) */
        v = !chr_stats.valid || chr_stats.item_anim < 0 ? 255 :
            chr_stats.item_id == (ITEM_GOODS | ESTUS_ID) && prog.estus <= 0 ? 254 :
            item_usable(chr_stats.item_id) ? chr_stats.item_anim : 255;
        break;
    case 233:   /* HasUsableItem: a quick item that can be used now (the Estus Flask always: empty it plays 7588); not
                 * usable, the refusing a00 7510 plays (live DSR: the eye orbs offline) */
        v = chr_stats.valid && chr_stats.item_anim >= 0 &&
            (chr_stats.item_id == (ITEM_GOODS | ESTUS_ID) ||
             (inv_count(chr_stats.item_id) > 0 && item_usable(chr_stats.item_id)));
        break;
    case 238: case 239: case 240: v = gate(p, id - 219) && p->trig[id - 219]; break;  /* f100(19 / 20 / 21) */
    case 241: case 242: v = requested(p, id - 241 + 19); break;                 /* f102(19 / 20) */
    case 249: v = (p->ctx_1dc >> 9) & 1; break;
    case 253: v = (p->ctx_1dc >> 1) & 1; break;
    case 257: v = 0; break;      /* movement set (MoveParam row): row 0, as f110 */
    case 267: v = p->ctx_1e0; break;
    case 271: v = (p->ctx_a4 >> 10) & 1; break;    /* flag 66 Special Transition */
    case 272: v = esd_f272(); break;    /* the equip load 0..1 (FUN_1403607B0): c1_12's blend weight */
    case 278:  /* guardmotionCategory (FUN_140326220; -1: the two-handed weapon's, 0 unless it is a shield) */
        v = s == 0 ? hand_guard_motion(HAND_L) : s == 1 ? hand_guard_motion(HAND_R) : s == -1 ? two_hand_guard_motion(p) : 0;
        break;
    case 287: v = (p->ctx_1dc >> 15) & 1; break;
    case 245: v = bow_no_ammo(p, s); break;  /* !FUN_14035B260: the hand's bow / crossbow has no usable ammo */
    case 259: case 260: v = bow_turning(p); break;  /* a turn in place (ctx+0x1D8 bit 1 / PlayerCtrl vt+0xA8) */
    case 311: v = weapon_f311(p, s); break;  /* durability (-1 broken): the special's plain twin, states 91-93 / 118 / 57 */
    case 312: v = weapon_f312(p, s); break;  /* isDurabilityDivergence allows the hand */
    case 293: v = p->ctx_454; break;
    case 298: v = (p->ctx_a4 >> 11) & 1; break;    /* flag 84 Special Transition 2 */
    case 299: v = (p->ctx_1dc >> 18) & 1; break;
    case 300: v = (p->ctx_a0 >> 20) & 1; break;    /* flag 32 Generic Anim Cancel */
    case 305: v = sp_state(combat_player(), s); break;  /* HasSpEffectStateInfo */
    case 1000: v = p->hp; break;
    case 1001: v = p->stamina; break;
    case 1003: v = n >= 2 ? (float)((int)a[0] + rand() % ((int)a[1] - (int)a[0] + 1)) : 0; break;  /* RandInt */
    case 1004: v = n >= 2 ? a[0] + (a[1] - a[0]) * (rand() / (float)RAND_MAX) : 0; break;           /* RandFloat */
    default: return 0;
    }
    *out = v;
    return 1;
}

/* ctx+0x1DC bit commands (FUN_14038dae0): c1_<id> -> bit */
static int flag_cmd_bit(int id)
{
    switch (id) {
    case 107: return 2;
    case 110: return 3;   /* DisableStaminaRegen (FUN_14031fca0 skips regen) */
    case 111: return 4;
    case 113: return 5;
    case 116: return 6;
    case 117: return 7;
    case 118: return 8;
    case 119: case 130: return 10;
    case 122: return 11;
    case 138: return 14;
    }
    return -1;
}

/* The hold style (chr+0x198[0], ESD f207): c1_104 and the hold changes' TAE 32 (FUN_1403418f0) set it; the stats and
 * the locomotion set follow it */
void player_set_hold(Player *p, int style)
{
    if (style == p->hold_style)
        return;
    p->hold_style = style;
    chr_two_hand = style == 3;
    chrstat_select();
    printf("player: hold style %d\n", style);
}

/* The upper-body layer plays anim from t, or none (-1); again: a stop and a start in one ESD step, which play on */
static void ovl_play(Player *p, int anim, float t, int again)
{
    if (anim < 0 || again)
        tae_swap(&p->ovl_ev, anim_events(anim));
    else if (anim != p->ovl_anim)
        tae_play(&p->ovl_ev, anim_events(anim), t);
    if (anim != p->ovl_anim || anim < 0)
        p->ovl_t = t;
    p->ovl_anim = anim;
}

int player_esd_cmd(EsdCtx *c, int bank, int id, const float *a, int n)
{
    Player *p = c->p;
    if (bank != 1)
        return 0;
    int b = flag_cmd_bit(id);
    if (b >= 0) {
        p->ctx_1dc = (p->ctx_1dc & ~(1u << b)) | ((n > 0 && a[0] != 0) ? 1u << b : 0);
        return 1;
    }
    switch (id) {
    case 1:     /* (animId, layer, blend, loop, ...): an a00 anim on a layer, the item reach of states 157-182 on
                 * layer 5 (drawn on the upper-body layer, as layer 4; ASSUMED) */
        if (n >= 2) {
            int oa = (int)a[0] < 0 ? -1 : esd_anim_for(p, 3, (int)a[0]);  /* (a00's id as given) */
            ovl_play(p, oa, 0, 0);
            p->ovl_cmd = 4, p->ovl_loop = n > 3 && a[3] != 0, p->ovl_missing = oa < 0 && (int)a[0] >= 0;
            if (oa >= 0)
                p->ovl_blend = anims[oa].blend >= 0 ? anims[oa].blend : n > 2 && a[2] >= 0 ? a[2] : 0;
        }
        return 1;
    case 3:     /* SetAnim(weaponSel, animId, layer, blend, loop) */
    case 12:    /* (weaponSel, animA, animB, layer, blend, loop, f272()): the landings (group 0 states 31-33). DSR plays
                 * both clips, animB at weight f272 (the equip load), time-synced to their weighted length (live anim
                 * pool, a dash off a 7.9 m drop: 1755 at 0.79 and 1760 at 0.21 run at 0.845x and 1.584x and end
                 * together at 1.58 s; c1_12_sync above) */
    case 4:     /* SetMoveSyncAnim: same here (the speed sync is not modelled) */
    case 13: {  /* (weaponSel, animId, layer, blend, loop, ...): a looping c1_4, the guard holds (group 1 states 77,
                 * 80-82) */
        /* Layer 4 is the upper-body layer: the guard raise / hold / lower / hit anims of group 1 states 75-85 play
         * over the locomotion instead of replacing it (ASSUMED: drawn on the Spine bone and its children, as
         * enemy.c's guard pose layer; the exe's per-bone layer masks were not decoded, TECH_DEBT esd-9) */
        int lay = id == 12 ? (n > 3 ? (int)a[3] : 0) : (n > 2 ? (int)a[2] : 0);
        if (lay == 4 && id != 12 && n >= 2) {
            int oa = (int)a[1] < 0 ? -1 : esd_anim_for(p, (int)a[0], (int)a[1]);
            if (oa >= 0)
                p->anim_override = 0;  /* (consumed, as by a main-layer anim: ASSUMED for layer 4) */
            /* A state that re-enters itself stops its anim in its exit and plays it again in its entry, in one step
             * (two-handed, group 1 state 122's guard raise re-enters every frame while L1 is held: the shared "L1
             * held, two-handed -> state 122" check). The layer then plays on: ASSUMED that DSR's anim request is one
             * slot a step and the last request of the step stands (TECH_DEBT esd-9) */
            static int cut_anim = -1;
            static float cut_t;
            static unsigned cut_step;
            if (oa < 0 && p->ovl_anim >= 0)
                cut_anim = p->ovl_anim, cut_t = p->ovl_t, cut_step = esd_steps;
            if (oa >= 0 && p->ovl_anim < 0 && oa == cut_anim && cut_step == esd_steps)
                ovl_play(p, oa, cut_t, 1);
            /* lowering the guard while the locomotion's clips play: DSR plays the lowering in two pool slots and the
             * one not excluded from root motion counts in the blend's total weight with no motion of its own, from
             * full weight fading over the standing clip's time - a stop under the guard slides out at about half the
             * speed (live anim pool, a run under the guard: weight sums give DSR's 1.78 / 1.74 / 1.56 m/s to 0.01) */
            if (oa != p->ovl_anim && (anim_base(oa) == ANIM_GUARD_END || anim_base(oa) == ANIM_GUARD_MOVE_END) &&
                p->nlb > 0 &&
                p->nlb < LB_MAX && !esd_moving)  /* (with the stick let go: lowered on the run, the run goes on) */
                p->lb[p->nlb++] = (struct LocoClip){.kind = 3, .anim = (short)oa, .out = 1, .fresh = 1,
                                                    .blend = IDLE_BLEND, .w0 = 1, .w = 1};
            ovl_play(p, oa, 0, 0);
            p->ovl_cmd = id == 3 ? 3 : 4, p->ovl_missing = oa < 0 && (int)a[1] >= 0;
            if (oa >= 0)  /* (TAE 16 wins over the argument, as on the main layer: live pool, 90 / 30 0.2 for 0.05) */
                p->ovl_blend = anims[oa].blend >= 0 ? anims[oa].blend : n > 3 && a[3] >= 0 ? a[3] : 0;
            p->ovl_loop = id == 13 ? (n > 4 && a[4] != 0) : (n > 4 && a[4] != 0) || (oa >= 0 && anims[oa].loop);
            return 1;
        }
        /* HP < 0: only the death reactions run (group 0 states 57-59: 6065 / 6066 / 6067 for a fall death); they
         * play as ST_DEAD, which the engine side (map-collision) ends with the respawn. Otherwise the airborne loop
         * and death states belong to the engine and ESD anims are not started there. */
        int dead = p->hp < 0;
        if (n < 2 || (!dead && (p->state == ST_FALL || p->state == ST_DEAD)))
            return 1;
        int anim = (int)a[1] < 0 ? -1 : esd_anim_for(p, (int)a[0], (int)a[1]);
        /* Layers are anim-player slots (FUN_140385550: tables 0x14132D000 / 0x14132D030, layer 6 -> slots 7 / 23,
         * 7 -> 8 / 24, 9 -> 11 / 26). ASSUMED (TECH_DEBT esd-9): the higher slot wins, so a group cannot replace or
         * stop the other group's ESD anim on a higher or equal layer (group 0's fall 1550 / 1500 on 7 and plunge
         * 3800 on 6 against group 1's R1 3000 on 6); the other group then waits in its state until f0 */
        int layer = id == 12 ? (n > 3 ? (int)a[3] : 0) : (n > 2 ? (int)a[2] : 0);
        if (esd_action(p) && p->esd_group != c->group && layer <= p->esd_layer)
            return 1;
        if (anim < 0) {  /* -1 stops the action (or an anim this build does not carry: TECH_DEBT esd-2) */
            if (esd_action(p))
                p->state = ST_IDLE, p->fade_anim = p->anim, p->fade_t = p->t, p->fade_stop = 1;
            return 1;
        }
        p->esd_layer = layer, p->esd_group = c->group;
        if (dead) {
            if (p->state != ST_DEAD || p->anim != anim)
                start_anim(p, ST_DEAD, anim, 0), p->anim_src = 1;
            return 1;
        }
        /* (as a00's anims: a locomotion set's roll or jump is still a roll or a jump; the attack sets' anims, a20 and
         * up, attack) */
        const int base = anim_base(anim);
        PlayerState st = base == ANIM_JUMP ? ST_JUMP : ATTACK_SET(anims[anim].key / 10000) ? ST_ATTACK : ST_ROLL;
        float tp[3];
        if (player_lock_target(p, tp) && !(base >= ANIM_ROLL_B && base <= ANIM_STEP_U) && base != ANIM_ROLL &&
            base != ANIM_BACKSTEP)
            p->yaw = atan2f(tp[0] - p->pos.x, tp[2] - p->pos.z);  /* attacks go at the target */
        else if ((base == ANIM_ROLL || (base >= ANIM_ROLL_B && base <= ANIM_STEP_U)) && p->roll_yaw_set && !p->lock &&
                 !p->lock_keep)
            p->yaw = p->roll_yaw;  /* the remembered stick (roll_memory): it may be centred by now */
        else if (esd_moving && base != ANIM_BACKSTEP && !p->lock && !p->lock_keep && !(p->ctx_1dc & 3u))
            /* (locked: rolls keep the facing; a quick turn's request (ctx+0x1DC bits 0 / 1) stops the turn code: a00
             * 640 turns by its own root motion, live DSR) */
            p->yaw = esd_stick_yaw;
        p->roll_yaw_set = 0;
        /* attack stamina: BehaviorParam_PC of the anim's AttackBehavior, taken at its first such event (start_anim,
         * TECH_DEBT esd-3) */
        const int hand = anim_hand(p, (int)a[0]);
        const int run_up = run_up_for(p, anim);
        start_anim(p, st, run_up >= 0 ? run_up : anim, run_up >= 0 ? 0 : anim_stamina(anim, hand));
        if (run_up >= 0)
            p->chain_next = anim + 1, p->chain_hand = hand;
        anim_set_hand(p, hand);
        stamina_due_tick(p);  /* (an event at 0: paid on the start frame, with the hand's variation) */
        p->anim_src = 1;
        if (id == 12 && n > 6)
            c1_12_sync(p, anim, (int)a[0], (int)a[2], a[6]);
        {  /* the pose's fade-in: the anim's TAE event 16 wins over the command's blend argument (live pool: a00 640
            * came in over 0.0667 s, its c1_3 argument 0.05); the argument only for anims without one (ASSUMED). The
            * anim started: a run-up's own (a38 3502 over its 0.167 s, live pool), not its attack's (a38 3500 has
            * none: the argument cut the run-up in) */
            const int bi = id == 12 ? 4 : 3;
            if (anims[p->anim].blend < 0 && n > bi && a[bi] >= 0)
                p->pose_blend = a[bi];
        }
        if (IS_QTURN(anim)) {  /* the quick turn comes in as a clip over the loops still fading (live pool) */
            lb_push(p, 2, anim, 0, 1);  /* (its fade counting at once: it moves on its first step, live) */
            p->lb[p->nlb - 1].born = 0;  /* (its time with p->t: from the next frame's step) */
        }
        /* a new ESD anim clears the buffered requests unless ctx+0x1DC bit 19 is set, and the c1_134 override always
         * (FUN_140388670: a roll after the heavy swing is a00 700, live DSR) */
        if (!(p->ctx_1dc & 0x80000))
            memset(p->latch, 0, sizeof p->latch), memset(p->hold_latch, 0, sizeof p->hold_latch);
        p->anim_override = 0;
        return 1;
    }
    case 101:   /* SetLocomotionEnabled (ChrCtrl+0x1B0) */
        p->esd_loco = n > 0 && a[0] != 0;
        return 1;
    case 109: p->motion_mode = n > 0 ? (int)a[0] : -1; return 1;  /* SetChrMotionMode (chr+0x270) */
    case 134: p->anim_override = n > 0 && a[0] > 0 ? (int)a[0] : 0; return 1;  /* SetAnimOverride: ctx+0x440 */
    case 104:   /* SetWeaponHoldStyle (chr+0x198[0]): on the exits of the hold change states (199-202 -> 3, 188-191 -> 1;
                 * their anims' TAE 32 has set it already, player_bow.c) */
        if (n > 0)
            player_set_hold(p, (int)a[0]);
        return 1;
    case 132: p->ctx_1dc |= 0x2000; return 1;
    case 133: p->ctx_1e0 = n > 0 ? (unsigned char)(int)a[0] : 0; return 1;
    case 140: p->ctx_454 = n > 0 ? (unsigned char)(int)a[0] : 0; return 1;
    case 146: p->ctx_1dc |= 0x80000, p->accept_all_state = esd_state(c, 1); return 1;  /* accept all input */
    case 147: p->ctx_1dc |= 0x100000; return 1;
    case 1001:  /* AddStamina */
        if (n > 0)
            set_stamina(p, p->stamina + (int)a[0]);
        return 1;
    case 1100: case 1101: return 1;  /* no effect in the exe's dispatcher either */
    }
    return 0;
}
