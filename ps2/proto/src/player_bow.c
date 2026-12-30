/* Bows and crossbows, the player's side: the ammo rules, the shot's ammo, the ammo swap and the aim mode. Sources: the
 * DSR exe (1.03.1) functions named below, c0000.esd, EquipParamWeapon / BehaviorParam_PC / Bullet rows.
 *
 * Ammo (FUN_14035B190 / FUN_14035B260, FUN_140747860 / FUN_140747920): a bow (weaponCategory 10) shoots from the arrow
 * slots, a crossbow (11) from the bolt slots; equip slot = active index * 2 + 4 (arrows) or + 5 (bolts), the active
 * index kept per hand and kind. The ammo is usable while the slot holds some and its isDragonSlayer equals the
 * weapon's (greatbows take only great arrows). c0000.esd tests it as f245 before every draw / raise.
 *
 * The shot: the TAE BulletBehavior (combat.c's shared launch, bullet.c) flies by the ammo's rows - FUN_140341670 takes
 * the BehaviorParam_PC row from the ammo's behaviorVariationId (FUN_1403597C0) - and takes one from the active slot of
 * the event's hand (thunk_FUN_1424E7EC1 after the spawn, the player only). The ammo swap: TAE 33 SwitchWeapon slot 3 / 2
 * (a00 95 / 96, FUN_140341980) moves the right / left hand's active index to the other slot, if that one holds ammo. */
#include <math.h>
#include <stdio.h>
#include "player.h"
#include "chrstat.h"
#include "progress.h"
#include "items.h"
#include "combat.h"
#include "testscript.h"
#include "player_i.h"

enum { KIND_NONE, KIND_BOW, KIND_XBOW };

static int bow_kind(const ItemWeapon *w)
{
    return !w ? KIND_NONE : w->category == WC_BOW ? KIND_BOW : w->category == WC_CROSSBOW ? KIND_XBOW : KIND_NONE;
}

int bow_hand(int h) { return bow_kind(hand_weapon(h)) != KIND_NONE; }

/* the equip slot a hand shoots from now, -1 not a bow / crossbow */
int bow_ammo_slot(const Player *p, int h)
{
    int k = bow_kind(hand_weapon(h));
    if (k == KIND_NONE)
        return -1;
    return (k == KIND_BOW ? EQ_ARROW : EQ_BOLT) + p->ammo_idx[h][k == KIND_XBOW] * 2;
}

/* the ammo's param row in a hand's active slot (0 none) and whether it is usable */
static u32 hand_ammo(const Player *p, int h, int *usable)
{
    int s = bow_ammo_slot(p, h);
    s32 row = s >= 0 ? prog.equip[s] : -1;
    *usable = 0;
    if (row < 0)
        return 0;
    const ItemWeapon *w = hand_weapon(h), *a = item_weapon(ITEM_WEAPON | (u32)row);
    *usable = inv_count(ITEM_WEAPON | (u32)row) > 0 &&
              (!a || !w || ((a->flags ^ w->flags) & WF_DRAGONSLAYER) == 0);
    return (u32)row;
}

int bow_no_ammo(const Player *p, int sel)
{
    int ok;
    hand_ammo(p, sel_hand(p, sel), &ok);
    return !ok;
}

/* The shot of hand h's bow / crossbow: the usable ammo's behaviorVariationId (its rows fly the bullet), -1 none */
int bow_shot_variation(const Player *p, int h)
{
    int ok;
    const u32 row = hand_ammo(p, h, &ok);
    const ItemWeapon *a = ok ? item_weapon(ITEM_WEAPON | row) : 0;
    return a ? a->variation : -1;
}

/* ... and once it has left, one of that ammo taken (one per BulletBehavior event: Avelyn's three a shot, GUESS) */
void bow_shot_taken(const Player *p, int h)
{
    int ok;
    const u32 row = hand_ammo(p, h, &ok);
    if (!ok)
        return;
    const int left = inv_add(ITEM_WEAPON | row, -1);
    progress_touch();
    if (test_active())
        printf("player: shot %s ammo %lu, %d left\n", h == HAND_L ? "left" : "right", (unsigned long)row, left);
}

/* f260 (PlayerCtrl vt+0xA8) / f259 (ctx+0x1D8 bit 1, set by the TurnAnim turns): an in-place turn clip playing, the
 * large turn a00 620 or a locked turn 602-605 */
int bow_turning(const Player *p) { return p->turning || (p->state == ST_LAND && IS_LOCK_TURN(p->anim)); }

/* The aim mode ("Precision Shooting"). The pad manipulator (FUN_140396860) asks for it while a bow (weaponCategory 10,
 * not a crossbow) is held two-handed and the button is pressed (GUESS: L1, which c0000.esd swallows with a bow: group 1
 * state 0, c1_114); the ESD context's update (FUN_140388020) toggles PlayerIns+0x2A6 bit 4 by FUN_140325E80, which
 * will not set it while ctx+0xA4 bit 27 (TAE flag 88 "Disable Precision Shooting") is on. Forced off: flag 88, a
 * weapon switch, the hold style or the equipment changing (no longer two-handing a bow), death. While aiming, the
 * lock-on is released every frame (FUN_140356840), the walk does not run (FUN_1403A5030) and no item is used. The
 * facing follows the aim camera's yaw (ASSUMED: the camera writes its angles to the player manipulator +0x50 / +0x54;
 * the facing taken at once). The aim camera itself is cam_input.c's. (Only the right weapon two-handed: DSR has no
 * two-handing of the left one, TECH_DEBT combat-13.) */
#define AIM_BLOCK 0x8000000u  /* ctx_a4: flag 88 */

static int bow_two_handed(const Player *p)
{
    return p->hold_style == 3 && bow_kind(hand_weapon(HAND_R)) == KIND_BOW;
}

void bow_aim_frame(Player *p, int l1)
{
    const int can = bow_two_handed(p) && p->hp >= 0 && p->state != ST_DEAD, was = p->aim;
    if (l1 && can)
        p->aim = !p->aim && !(p->ctx_a4 & AIM_BLOCK);
    if (!can || (p->ctx_a4 & AIM_BLOCK))
        p->aim = 0;
    if (p->aim != was && test_active())
        printf("player: aim %s, yaw %.2f\n", p->aim ? "on" : "off", p->yaw);
    if (!p->aim)
        return;
    p->lock = p->lock_keep = p->lock_next = 0, p->lock_rel = 0;
    float y, pt;
    if (cam_aim_angles(&y, &pt)) {
        p->aim_yaw = y;
        if (p->state != ST_ROLL)  /* (a roll keeps its own facing) */
            p->yaw = y;
    } else {
        p->aim_yaw = p->yaw;
    }
}

static void swap_ammo(Player *p, int slot)
{
    int h = slot == 3 ? HAND_R : HAND_L;
    if (bow_kind(hand_weapon(h)) == KIND_NONE && slot == 2 && p->hold_style == 3)
        h = HAND_R;  /* (FUN_140341980: slot 2's fallback to the two-handed right weapon) */
    int k = bow_kind(hand_weapon(h));
    if (k == KIND_NONE)
        return;
    int x = k == KIND_XBOW, next = !p->ammo_idx[h][x];
    if (prog.equip[(x ? EQ_BOLT : EQ_ARROW) + next * 2] < 0)
        return;
    p->ammo_idx[h][x] = (unsigned char)next;
    if (test_active())
        printf("player: ammo swap %s to slot %d\n", h == HAND_L ? "left" : "right", next);
}

/* an anim's ammo swap (TAE 33) and hold style (TAE 32) events from its time t on, each once per play (done: the window
 * bits fired) */
static void anim_events(Player *p, int anim, float t, unsigned *done)
{
    const AnimData *a = &anims[anim];
    for (int i = 0; i < a->nwin && i < 32; i++) {
        int type = a->win[i].type;
        if ((*done >> i & 1) || t < a->win[i].start)
            continue;
        if (type <= SWITCH_WEAPON && type > SWITCH_WEAPON - 4)
            swap_ammo(p, SWITCH_WEAPON - type);
        else if (type <= HOLD_STYLE - 1 && type >= HOLD_STYLE - 3)
            player_set_hold(p, HOLD_STYLE - type);
        else
            continue;
        *done |= 1u << i;
    }
}

void bow_events(Player *p)
{
    if (esd_action(p)) {
        if (p->ev_serial != p->anim_serial)
            p->ev_serial = p->anim_serial, p->ev_done = 0;
        anim_events(p, p->anim, p->t, &p->ev_done);
    }
    /* the upper-body layer (c1_4 on layer 4: the ammo swaps a00 95 / 96, the hold changes): a new anim or a restart
     * re-arms */
    if (p->ovl_anim != p->ovl_ev_anim || p->ovl_t < p->ovl_ev_t)
        p->ovl_ev_done = 0;
    p->ovl_ev_anim = p->ovl_anim, p->ovl_ev_t = p->ovl_t;
    if (p->ovl_anim >= 0)
        anim_events(p, p->ovl_anim, p->ovl_t, &p->ovl_ev_done);
}
