/* The equipped weapons as data: each hand's weapon (items.bin WEPN rows) and DSR's anim resolver FUN_140325f70, which
 * picks the TAE set an ESD anim request plays from the weapon in the requested hand. No weapon is special here: the
 * Warrior's Longsword resolves like any other weapon. */
#include <stdlib.h>
#include <string.h>
#include "player.h"
#include "chrstat.h"
#include "progress.h"
#include "items.h"
#include "player_data.h"
#include "player_i.h"
#include "combat.h"

/* The hand a weaponSel names: 1 right, 0 left, -1 the weapon held two-handed (hold style 2 the left one, else the
 * right) */
int sel_hand(const Player *p, int sel) { return sel == 0 || (sel == -1 && p->hold_style == 2) ? HAND_L : HAND_R; }

/* That hand's active weapon (chr_hand_slot: slot 1 or 2): its items.bin WEPN row. An empty hand holds Fists, as in
 * DSR. NULL only without a WEPN chunk (an older items.bin): the resolver then plays the a23 / a48 / a00 fallbacks */
const ItemWeapon *hand_weapon(int h)
{
    const int two = chr_hand_slot[h] & 1;
    const u32 id = equip_item(h == HAND_R ? (two ? EQ_WEP_R2 : EQ_WEP_R1) : (two ? EQ_WEP_L2 : EQ_WEP_L1));
    const ItemWeapon *w = id ? item_weapon(id) : 0;
    return w ? w : item_weapon(ITEM_WEAPON | ITEM_FISTS);
}

/* ---- durability (DSR: the hand weapon's inventory entry +0x14, FUN_140749fb0; ESD f311) ---- */

/* The weapon a weaponSel names (f311 / f312's argument: 1 right, 0 left, -1 the two-handed one) and its inventory
 * entry. NULL: not held (an empty hand's Fists) */
static InvItem *sel_entry(const Player *p, int sel, const ItemWeapon **w)
{
    if (sel != 1 && sel != 0 && sel != -1)
        return *w = 0, (InvItem *)0;
    const int h = sel_hand(p, sel), two = chr_hand_slot[h] & 1;
    const int s = h == HAND_R ? (two ? EQ_WEP_R2 : EQ_WEP_R1) : (two ? EQ_WEP_L2 : EQ_WEP_L1), i = equip_entry(s);
    *w = equip_item(s) ? item_weapon(equip_item(s)) : 0;
    return i >= 0 ? &prog.inv[i] : 0;
}

/* f311: the weapon's durability, -1 when it is 0 (live DSR: the Drake Sword at 0 swings the plain twin a58 4305, at 1
 * its 4300; the value DSR returns at 0 was not read: INFERRED from that); a weapon not held answers its maximum */
int weapon_f311(const Player *p, int sel)
{
    const ItemWeapon *w;
    const InvItem *e = sel_entry(p, sel, &w);
    if (!w)
        return 0;
    const int d = w->dur_max - (e ? e->wear : 0);
    return d > 0 ? d : -1;
}

/* f312 (FUN_140358f90): the weapon's isDurabilityDivergence allows that weaponSel's special to spend durability */
int weapon_f312(const Player *p, int sel)
{
    const ItemWeapon *w;
    sel_entry(p, sel, &w);
    switch (w ? w->dur_div : 0) {
    case 1: return sel == 1;
    case 2: return sel == 0;
    case 3: return sel == -1;
    case 4: return sel == 1 || sel == -1;
    case 5: return sel == 1 || sel == 0;
    case 6: return sel == 0 || sel == -1;
    case 7: return sel == 1 || sel == 0 || sel == -1;
    }
    return 0;
}

/* A special's durability: the hand weapon's (h: HAND_R / HAND_L) now, and spending n of it (floored at 0: live DSR,
 * the Drake Sword's 30 from 1 leaves 0). A weapon not in the inventory has its maximum and spends nothing */
int weapon_durability(const Player *p, int h)
{
    const ItemWeapon *w;
    const InvItem *e = sel_entry(p, h == HAND_L ? 0 : 1, &w);
    return w ? w->dur_max - (e ? e->wear : 0) : 0;
}

/* The attack's durability factor. Live DSR, a Longsword (max 200) on a hollow: 40 damage at durability 200 and 61, 16 at
 * 60 and 1, 7 at 0 (2026-12-13) */
float weapon_dur_factor(const Player *p, int h)
{
    const ItemWeapon *w;
    sel_entry(p, h == HAND_L ? 0 : 1, &w);
    if (!w || w->dur_max <= 0)
        return 1;
    return chrstat_dur_factor(weapon_durability(p, h), w->dur_max);
}

void weapon_wear(const Player *p, int h, int n)
{
    const ItemWeapon *w;
    InvItem *e = sel_entry(p, h == HAND_L ? 0 : 1, &w);
    if (!w || !e || !n)
        return;
    const int wear = e->wear + n;  /* (n < 0: given back) */
    e->wear = wear > w->dur_max ? w->dur_max : wear < 0 ? 0 : wear;
    progress_touch();  /* (the autosave's change count) */
}

/* ---- the anim table (player_anims.h) ---- */

#define ANIM_SETS_MAX 1536  /* entries for the loaded sets' anims (weapres.c loads at most a loadout's sets) */
AnimData *anim_tab;
int anim_count;
static int anim_cap;

int anim_table_init(void)
{
    if (anim_tab)
        return 1;
    anim_cap = ANIM_BASE + ANIM_SETS_MAX;
    if (!(anim_tab = calloc(anim_cap, sizeof *anim_tab)))
        return 0;
#undef anims  /* (player_data's own field) */
    memcpy(anim_tab, player_data->anims, ANIM_BASE * sizeof *anim_tab);
#define anims anim_tab
    anim_count = ANIM_BASE;
    return 1;
}

int anim_install(const AnimData *a, int n)
{
    int at = -1;
    for (int i = ANIM_BASE, run = 0; i < anim_count && at < 0; i++) {
        run = anim_tab[i].move == -1 ? run + 1 : 0;
        if (run == n)
            at = i - n + 1;
    }
    if (at < 0) {
        if (anim_count + n > anim_cap)
            return -1;
        at = anim_count, anim_count += n;
    }
    memcpy(&anim_tab[at], a, n * sizeof *a);
    return at;
}

void anim_uninstall(int first, int n)
{
    for (int i = first; i >= ANIM_BASE && i < first + n && i < anim_count; i++) {
        memset(&anim_tab[i], 0, sizeof anim_tab[i]);
        anim_tab[i].key = anim_tab[i].id = anim_tab[i].move = -1;
    }
    while (anim_count > ANIM_BASE && anim_tab[anim_count - 1].move == -1)
        anim_count--;
}

/* Does the player use an anim in [first, first + n) (an action while it plays, the locomotion's clips, the upper-body
 * layer, a standing stop, a synced landing, a throw in progress)? weapres.c keeps such a set resident. (p->anim keeps
 * the last action's index after it ended, throw_anim the last throw's, p->loco the last walk's after a stop (standing
 * draws through loco_clip, the clips fading out are p->lb[]): only a playing one counts; a stale one held a new
 * weapon's sets out for as long as the player stood) */
int player_anim_used(const Player *p, int first, int n)
{
    const int in[] = {p->state != ST_IDLE && p->state != ST_MOVE ? p->anim : -1, p->state == ST_MOVE ? p->loco : -1,
                      p->ovl_anim,
                      p->stand_stop ? p->stop_anim : -1, p->lb_act, p->sync_b, p->throw_cc ? p->throw_anim : -1,
                      p->chain_next - 1,
                      event_anim};
    for (unsigned i = 0; i < sizeof in / sizeof *in; i++)
        if (in[i] >= first && in[i] < first + n)
            return 1;
    for (int i = 0; i < p->nlb; i++)
        if (p->lb[i].anim >= first && p->lb[i].anim < first + n)
            return 1;
    return 0;
}

int player_anim_weapon(const Player *p, int *variation, int *model)
{
    if (p->state == ST_IDLE || p->state == ST_MOVE)
        return 0;
    *variation = p->anim_var, *model = p->anim_model;
    return 1;
}

/* Is the weapon the action is checked against too heavy: STR (x 1.5 two-handed or for a bow: FUN_1402db170) below
 * its properStrength (FUN_140532e40 < 0, PlayerIns vt+0x550 FUN_1403606a0). The weapon (vt+0x398 FUN_14035b8a0): the
 * left one in the left-hand attacks (motion mode 4), one-handed guards (11), with ctx+0x1DC bit 8 and not 9 in mode -1,
 * or two-handing it; else the right one. 0 before the first stat recalc */
int weapon_too_heavy(const Player *p)
{
    if (!chr_stats.valid)
        return 0;
    const int mm = p->motion_mode, left = p->hold_style == 2 || mm == 4 || (mm == 11 && p->hold_style == 1) ||
                                         (mm == -1 && (p->ctx_1dc >> 8 & 1) && !(p->ctx_1dc >> 9 & 1));
    const int h = left ? HAND_L : HAND_R;
    const ItemWeapon *w = hand_weapon(h);
    int str = prog.stats[ST_STR];
    if (p->hold_style == 2 || p->hold_style == 3 || (w && w->category == WC_BOW))
        str = (int)(str * 1.5f);
    return str < chr_stats.wep[h][chr_hand_slot[h] & 1].str_req;
}

/* FUN_140325f70 with the override: a c1_134 anim id replaces the requested one while the weapon is too heavy (the
 * attack states set 3030 / 4030 two-handed / 5030 left, the guards 130 / 136 + f278: a25 3030 is the Bastard Sword's
 * heavy swing at STR 13, live DSR); then resolved through the hand's sets as any id */
int esd_anim_for(const Player *p, int sel, int id)
{
    if (id >= 0 && p->anim_override > 0 && weapon_too_heavy(p))
        id = p->anim_override;
    return anim_for(p, sel, id);
}

int anim_key(int key)
{
    if (key < 0)  /* (a weapon move's placeholder in player.gd has key -1: never played) */
        return -1;
    for (int i = 0; i < ANIM_COUNT; i++)
        if (anims[i].key == key)
            return i;
    return -1;
}

/* The locomotion set a weaponSel 2 request plays from (chr+0x198[3] in FUN_140325f70): two-handing, the held weapon's
 * wepmotionBothHandId (the Longsword's a10); one-handed, the right weapon's wepmotionOneHandId (the big weapons'
 * a02 / a03; 0 for most: a00). INFERRED: the one-handed set from the right hand (the writer of chr+0x198[3] was not
 * read) */
int loco_set_id(const Player *p)
{
    const ItemWeapon *w = hand_weapon(p->hold_style == 2 ? HAND_L : HAND_R);
    return !w ? 0 : p->hold_style >= 2 ? w->both_hand : w->one_hand;
}

/* Anim for c1_3(weaponSel, animId), FUN_140325f70. weaponSel 1 / 0 / -1: the hand's weapon's spAtkcategory set, then
 * its wepmotionCategory set, then a23 (right / two-handed) or a48 (left); weaponSel 2: the locomotion set above; each
 * only when that set has the id (here: when the port exports it), else a00's id. weaponSel 3 (chr+0x198[4], writer
 * not found) and other values: a00's id as given */
int anim_for(const Player *p, int sel, int id)
{
    int sets[3] = {0, 0, 0};
    if (sel == 1 || sel == 0 || sel == -1) {
        const ItemWeapon *w = hand_weapon(sel_hand(p, sel));
        sets[0] = w ? w->sp_atk : 0, sets[1] = w ? w->motion : 0, sets[2] = sel == 0 ? 48 : 23;
    } else if (sel == 2) {
        sets[0] = loco_set_id(p);
    }
    for (int i = 0; i < 3; i++) {
        int a = sets[i] ? anim_key(sets[i] * 10000 + id) : -1;
        if (a >= 0)
            return a;
    }
    return anim_key(id);
}

/* The move an anim is a version of (ANIM_<move>: a10 200 -> ANIM_WALK, a23 3000 -> ANIM_R1_1, a10 104 ->
 * ANIM_GUARD), so code that asks "is this the walk / a roll / a lock-on turn / the guard's lowering" holds for every
 * weapon's and locomotion set's version (tools/weapon_moves.py) */
int anim_base(int a) { return a < 0 ? a : anims[a].move; }

/* An a00 locomotion anim (loco_anim, strafe_anim, the stops and turns) as the current locomotion set plays it */
int loco_clip(const Player *p, int a00) { return loco_clip_in(loco_set_id(p), a00); }

/* ... and as a given set plays it (a strafe's stop from the strafe's own set) */
int loco_clip_in(int set, int a00)
{
    if (a00 < 0 || !set)
        return a00;
    int a = anim_key(set * 10000 + anims[a00].key);
    return a >= 0 ? a : a00;
}

/* The behaviorVariationId a hand's attacks use (BehaviorParam_PC rows 100000000 + variation x 1000 + judge: the
 * weapon's weapons.pak entry, weapres.c) */
int player_weapon_variation(int h)
{
    const ItemWeapon *w = hand_weapon(h);
    return w ? w->variation : -1;
}

/* The hand the playing anim is for, and the variation and model of the weapon it holds as the anim starts: the anim's
 * hits stay that weapon's when the hand's equipment changes during it (its set is kept resident; the attack rating
 * is the hand's current one). UNKNOWN: what DSR does on an equipment change mid-attack */
void anim_set_hand(Player *p, int hand)
{
    p->anim_hand = hand;
    p->anim_var = player_weapon_variation(hand);
    p->anim_model = player_weapon_model(hand);
}

/* The hand weapon's model (equipModelId: WP_A_<model>, its mesh and hit dummies the weapons.pak entry weapres.c loads) */
int player_weapon_model(int h)
{
    const ItemWeapon *w = hand_weapon(h);
    return w ? w->model : -1;
}

/* Can the right weapon backstab / riposte: its backstab anim (3400 on its motion) has a ThrowAttackBehavior whose judge
 * its variation has a row for. INFERRED: the whips', shields', catalysts', talismans' and flames' variations lack the
 * rows (500 / 510) and DSR does not throw with them (the exe's check, ThrowParam isSkipWepCate perhaps, was not read) */
int throw_able(const Player *p)
{
    const ItemWeapon *w = hand_weapon(HAND_R);
    if (w && (w->category == WC_BOW || w->category == WC_CROSSBOW))
        return 0;  /* (live DSR, though they have the backstab's row) */
    const int a = anim_for(p, 1, 3400);
    for (int i = 0; a >= 0 && i < anims[a].nwin; i++) {
        const int t = anims[a].win[i].type;
        if (t <= THROW_J && t > THROW_J - JUDGE_MAX)
            return combat_hand_phys_corr(HAND_R, THROW_J - t) >= 0;
    }
    return 0;
}

/* Does an anim cost stamina (start_anim; each event pays its own row at its time: stamina_due_tick): the largest of its
 * behaviour events' rows,
 * each the judge with the variation of the weapon the anim plays for (Longsword R1: 102300000 = 20), a PCBehavior of
 * type bit 4 its common row (the rolls, falls and landings: 0) */
int anim_stamina(int a, int hand)
{
    if (a < 0)
        return 0;
    const AnimData *an = &anims[a];
    const int v = player_weapon_variation(hand);
    int st = 0;
    for (int i = 0; i < an->nwin; i++) {
        const int t = an->win[i].type, common = t <= BEH_C && t > BEH_C - JUDGE_MAX;
        if (!common && !(t <= BEH_J && t > BEH_J - JUDGE_MAX))
            continue;
        const int s = combat_behavior_stamina(common ? -1 : v, (common ? BEH_C : BEH_J) - t);
        st = s > st ? s : st;
    }
    return st;
}

/* The hand an anim requested with this weaponSel plays for: the attacks' (1 / 0 / -1); the right hand for the rest
 * (a00 and the locomotion sets: the right weapon's variation answers their weapon judges, as the port always did) */
int anim_hand(const Player *p, int sel) { return sel == 1 || sel == 0 || sel == -1 ? sel_hand(p, sel) : HAND_R; }

/* GetWeaponMotionCategory's value for a hand */
int hand_motion(int h)
{
    const ItemWeapon *w = hand_weapon(h);
    return w ? w->motion : 0;
}

/* ESD f109 (PlayerIns vt+0x438, FUN_14035bab0): a hand whose wanted slot is not the one it holds, the right one first:
 * its motion + 3 for the right hand. The motion (FUN_140533180) goes by the weapon being put away, by its
 * wepmotionCategory: 3 the heavy ones and the polearms, 2 the bows, catalysts and shields, 1 the rest. Group 1 plays
 * a00 81 / 80 / 82 (83 for 36-40) and then 86 / 85 / 87 / 88, the right hand's 61 / 60 / 62 (63) and 66 / 65 / 67 / 68.
 * Live DSR: the same for eight kinds of weapon in the right hand and four in the left, bare hands included */
int switch_request(const Player *p)
{
    const int h = p->switch_want[HAND_R] ? HAND_R : HAND_L, m = hand_motion(h);
    if (!p->switch_want[h])
        return 0;
    const int heavy = m == 25 || m == 26 || m == 32 || (m >= 35 && m <= 40), light = m >= 44 && m <= 48;
    return (h == HAND_R ? 3 : 0) + (heavy ? 3 : light ? 2 : 1);
}

/* GetGuardMotionCategory (f278) of a hand */
int hand_guard_motion(int h)
{
    const ItemWeapon *w = hand_weapon(h);
    return w ? w->guard_motion : 0;
}

/* f278(-1) (FUN_140326220): the left weapon's in hold style 2, else the right one's, and 0 for any weapon but a shield
 * (wepmotionCategory 47 / 48). Live DSR, two-handed: the Longsword, Bastard Sword, Dagger and a spear (all 2) guard with
 * 100 / 1 / 101, a greatshield (1) with 102, a buckler (2) with 104 */
int two_hand_guard_motion(const Player *p)
{
    const ItemWeapon *w = hand_weapon(p->hold_style == 2 ? HAND_L : HAND_R);
    return w && (w->motion == 47 || w->motion == 48) ? w->guard_motion : 0;
}
