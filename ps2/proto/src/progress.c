/* Player progression state (progress.h) */
#include <stdlib.h>
#include <string.h>
#include "progress.h"
#include "progress_data.h"
#include "items.h"
#include "flags.h"

#define START_ESTUS 5  /* ASSUMED (TECH_DEBT save-5): Estus charges before kindling; DSR hands the flask out in the Asylum */

Progress prog;
static unsigned changes;

#if START_ALL_WEAPONS
/* A test build's loadout, on a new game and on every loaded save (save_boot): every base weapon of the game at +0
 * (weapons, shields, bows, crossbows, catalysts; not Fists, the empty hand's) the inventory lacks, 99 of each arrow
 * and bolt; 2: STR / DEX / INT / FTH 99 too, so none is too heavy to wield (no level up yet). About 250 of the
 * INV_MAX 256 entries */
void progress_test_loadout(void)
{
    for (int i = 0; i < item_weapon_count(); i++) {
        const ItemWeapon *w = item_weapon_at(i);
        if (w->row != ITEM_FISTS && !inv_count(ITEM_WEAPON | w->row))  /* (what is held already stays as it is) */
            inv_add(ITEM_WEAPON | w->row, w->category == WC_ARROW || w->category == WC_BOLT ? 99 : 1);
    }
#if START_ALL_WEAPONS >= 2
    prog.stats[ST_STR] = prog.stats[ST_DEX] = prog.stats[ST_INT] = prog.stats[ST_FAI] = 99;
#endif
    changes++;
}
#endif

/* look_lists: sex, class, gift, physique, face m / f, hair m / f, colour */
int look_list(const u8 *look, int k)
{
    const int f = look[LK_SEX] == 2;
    return k < LK_FACE ? k : k == LK_FACE ? LK_FACE + f : k == LK_HAIR ? LK_FACE + 2 + f : LK_FACE + 4;
}

const char *look_name(const u8 *look, int k)
{
    const LookList *l = &look_lists[look_list(look, k)];
    return look[k] && look[k] <= l->n ? l->rows[look[k] - 1].name : "";
}

const char *place_name(int id)
{
    for (int i = 0; i < PLACES; i++)
        if (places[i].id == id)
            return places[i].name;
    return "";
}

void progress_new_game(int cls, int gift)
{
    const StartClass *c = &start_classes[cls < START_CLASSES ? cls : 0];
    const StartGift *g = &start_gifts[gift < START_GIFTS ? gift : 0];
    memset(&prog, 0, sizeof prog);
    prog.souls = c->souls;
    prog.humanity = c->humanity;
    prog.level = c->level;
    memcpy(prog.stats, c->stats, sizeof prog.stats);
    prog.estus = prog.estus_max = START_ESTUS;
    /* what a new character knows, all of it on the bar (live DSR 2026-12-29): Point forward, up and down, Beckon, Wave,
     * Bow, Joy */
    memcpy(prog.gesture_slot, (const u8[8]){1, 2, 3, 4, 5, 6, 9}, sizeof prog.gesture_slot);
    for (int k = 0; k < GESTURE_SLOTS; k++)
        prog.gestures |= 1u << (prog.gesture_slot[k] - 1);
    prog.chr_type = CHR_HOLLOW;  /* ASSUMED (TECH_DEBT a4-6): a new DS1 character is Hollow until it reverses it */
    for (int i = 0; i < EQ_SLOTS; i++)
        prog.equip[i] = -1;
    for (int i = 0; i < (int)(sizeof c->equip / sizeof c->equip[0]); i++)
        prog.equip[i] = c->equip[i];
    for (int i = 0; i < EQ_QUICK1; i++)  /* equipped items are in the inventory too */
        if (prog.equip[i] >= 0)
            inv_add((i < EQ_HELM ? ITEM_WEAPON : i < EQ_RING1 ? ITEM_PROTECTOR : ITEM_ACCESSORY) | prog.equip[i],
                    i >= EQ_ARROW && i <= EQ_BOLT2 ? c->ammo[i - EQ_ARROW] : 1);
    inv_add(ITEM_GOODS | ESTUS_ID, 1);
    prog.equip[EQ_QUICK1] = ESTUS_ID;
    for (int i = 0; i < c->nitems; i++)
        inv_add(ITEM_GOODS | c->items[i].id, c->items[i].count);
    if (g->id)
        inv_add(g->id, g->count);
    /* a game begun without character creation (tests): what it stands on when DSR shows a Warrior (live DSR) */
    memcpy(prog.look, (const u8[LK_N]){1, 1, 1, 1, 1, 2, 3}, sizeof prog.look);
    prog.look[LK_CLASS] = 1 + cls, prog.look[LK_GIFT] = 1 + gift;
#if START_ALL_WEAPONS
    progress_test_loadout();
#endif
    changes++;
}

void progress_gesture_learn(int g)
{
    if (g < 1 || g > GESTURE_N || prog.gestures >> (g - 1) & 1)
        return;
    prog.gestures |= 1u << (g - 1);
    changes++;
}

void progress_add_souls(int n)
{
    long long s = (long long)prog.souls + n;
    prog.souls = s < 0 ? 0 : s > 999999999 ? 999999999 : (int)s;
    changes++;
}

void progress_add_humanity(int n)
{
    int h = prog.humanity + n;
    prog.humanity = h < 0 ? 0 : h > 99 ? 99 : h;  /* 99: the HUD's cap (FUN_140675760), EquipParamGoods maxNum */
    changes++;
}

/* FUN_14032fb30 with the zone (progress.gd): no counting once either end flag is set (the zone's boss is dead,
 * FUN_14048e3a0); points add to the 16-bit counter at flag_top (capped at 65000, FUN_14052b9e0); when drop[n] (n = the
 * 4-bit drop count at flag_top + 16, < 10) is set and reached, the counter restarts at 0, the count goes up (cap 10,
 * FUN_14052bb20) and the player gets 1 humanity. ASSUMED (TECH_DEBT hum-1): the award (an Arxan-obfuscated call,
 * thunk 0x1428c7f67 -> 0x140359210, passed 1) adds 1 humanity directly; flag_value bit order as flags.h. */
int progress_enemy_killed(int souls, int points, int zone)
{
    if (souls > 0)
        progress_add_souls(souls);  /* soul rate multipliers (rings, FUN_140359300) not applied: TECH_DEBT hum-2 */
    if (points <= 0 || zone <= 0 || !progress_data)
        return 0;
    const HumanityZone *z = NULL;
    for (int i = 0; i < HUM_ZONES && !z; i++)
        if (hum_zones[i].key == zone - 1)
            z = &hum_zones[i];
    if (!z)
        return 0;
    for (int k = 0; k < 2; k++)
        if (z->end_flag[k] > 0 && flag_get(z->end_flag[k]))
            return 0;
    u32 pts = flag_value_get(z->flag_top, 16) + points, n = flag_value_get(z->flag_top + 16, 4);
    flag_value_set(z->flag_top, 16, pts < 65000 ? pts : 65000);
    unsigned short need = n < 10 ? (unsigned short)z->drop[n] : 0xFFFF;
    if (need == 0xFFFF || need > pts)
        return 0;
    flag_value_set(z->flag_top, 16, 0);
    flag_value_set(z->flag_top + 16, 4, n + 1 < 10 ? n + 1 : 10);
    progress_add_humanity(1);
    return 1;
}

int inv_count(u32 id)
{
    int n = 0;
    for (int i = 0; i < prog.inv_count; i++)
        if (prog.inv[i].id == id)
            n += prog.inv[i].num;
    return n;
}

/* A new entry's place in the lists: after the ones of its sortId that came before it (live DSR 2026-12-29: sortId x 4096
 * + the record's number, a new record taking the lowest free one) */
static u32 order_new(u32 id)
{
    static u8 used[INV_MAX];
    memset(used, 0, sizeof used);
    for (int i = 0; i < prog.inv_count; i++)
        if ((prog.inv_order[i] & 0xFFF) < INV_MAX)
            used[prog.inv_order[i] & 0xFFF] = 1;
    u32 k = 0;
    while (k < INV_MAX - 1 && used[k])
        k++;
    return (u32)item_order(id) << 12 | k;
}

static InvItem *inv_new(u32 id, int num)
{
    if (prog.inv_count == INV_MAX)
        return NULL;
    prog.inv_order[prog.inv_count] = order_new(id);
    prog.inv[prog.inv_count] = (InvItem){id, num, 0};  /* wear 0: at its param's durabilityMax */
    return &prog.inv[prog.inv_count++];
}

void inv_order_reset(void)
{
    for (int i = 0; i < prog.inv_count; i++)
        prog.inv_order[i] = (u32)item_order(prog.inv[i].id) << 12 | i;
    changes++;
}

void inv_reorder(const u16 *list, int from, int to)
{
    const int d = to > from ? 1 : -1;
    const u32 at = prog.inv_order[list[to]];
    for (int k = to; k != from; k -= d)  /* the ones between move up by one (live DSR) */
        prog.inv_order[list[k]] = prog.inv_order[list[k - d]];
    prog.inv_order[list[from]] = at;
    changes++;
}

int inv_take(int i, int n)
{
    if (i < 0 || i >= prog.inv_count)
        return 0;
    const int wear = prog.inv[i].wear, rest = prog.inv_count - 1 - i;
    changes++;
    if (n < prog.inv[i].num) {
        prog.inv[i].num -= n;
        return wear;
    }
    memmove(&prog.inv[i], &prog.inv[i + 1], rest * sizeof prog.inv[0]);
    memmove(&prog.inv_order[i], &prog.inv_order[i + 1], rest * sizeof prog.inv_order[0]);
    prog.inv_count--;
    for (int k = 0; k < EQ_SLOTS; k++)
        prog.equip_inv[k] = prog.equip_inv[k] == i + 1 ? 0 : prog.equip_inv[k] - (prog.equip_inv[k] > i + 1);
    return wear;
}

/* DSR's inventory: goods and ammunition stack in one entry up to their maxNum (items.c item_max), every weapon /
 * armour / ring is an entry of its own (durability per piece). More than a stack holds stays out (inv_give says how
 * many fit). The list stays in pickup order; the menus sort it (inv_order) for display. */
int inv_add(u32 id, int n)
{
    int max = item_max(id);
    changes++;
    if (n < 0) {  /* take from the newest entries first */
        for (int i = prog.inv_count - 1; i >= 0 && n < 0; i--) {
            if (prog.inv[i].id != id)
                continue;
            int take = -n < prog.inv[i].num ? -n : prog.inv[i].num;
            inv_take(i, take), n += take;
        }
        return inv_count(id);
    }
    if (max > 1) {
        int i;
        for (i = 0; i < prog.inv_count && prog.inv[i].id != id; i++)
            ;
        if (i == prog.inv_count && !inv_new(id, 0))
            return -1;
        int c = prog.inv[i].num + n;
        prog.inv[i].num = c > max ? max : c;
        return prog.inv[i].num;
    }
    for (; n > 0; n--)
        if (!inv_new(id, 1))
            return -1;
    return inv_count(id);
}

int inv_give(u32 id, int n, int wear)
{
    const int was = inv_count(id);
    inv_add(id, n);
    if (wear && item_max(id) <= 1 && inv_count(id) > was)
        prog.inv[prog.inv_count - 1].wear = wear;
    return inv_count(id) - was;
}

static int stack_of(const InvItem *e, int n, u32 id)
{
    for (int i = 0; i < n && item_max(id) > 1; i++)
        if (e[i].id == id)
            return i;
    return -1;
}

int box_find(u32 id) { return stack_of(prog.box, prog.box_count, id); }

/* n of *e into the list to[*count], order[]: its stack there, else an entry of its own with e's place and wear */
static int moved(const InvItem *e, u32 at, int n, InvItem *to, u32 *order, s32 *count, int cap)
{
    int k = stack_of(to, *count, e->id);
    const int room = item_max(e->id) - (k >= 0 ? to[k].num : 0);
    n = n < room ? n : room;
    if (n <= 0 || (k < 0 && *count == cap))
        return 0;
    if (k < 0) {
        k = (*count)++;
        to[k] = (InvItem){e->id, 0, e->wear}, order[k] = at;
    }
    to[k].num += n;
    changes++;
    return n;
}

int box_put(int i, int n)
{
    const int have = prog.inv[i].num - inv_worn(i);  /* (live DSR: of worn arrows all but one go) */
    n = moved(&prog.inv[i], prog.inv_order[i], n < have ? n : have, prog.box, prog.box_order, &prog.box_count, BOX_MAX);
    if (n)
        inv_take(i, n);
    return n;
}

int box_take(int b, int n)
{
    InvItem *e = &prog.box[b];
    n = moved(e, prog.box_order[b], n < e->num ? n : e->num, prog.inv, prog.inv_order, &prog.inv_count, INV_MAX);
    if ((e->num -= n) == 0) {
        const int rest = --prog.box_count - b;
        memmove(e, e + 1, rest * sizeof *e);
        memmove(&prog.box_order[b], &prog.box_order[b + 1], rest * sizeof prog.box_order[0]);
    }
    return n;
}

/* equipment slot -> what fits (EquipParamWeapon slot flags, protector slot, rings, quick items) */
static u32 slot_cat(int slot)
{
    return slot < EQ_HELM ? ITEM_WEAPON : slot < EQ_RING1 ? ITEM_PROTECTOR : slot < EQ_QUICK1 ? ITEM_ACCESSORY
                                                                                            : ITEM_GOODS;
}

u32 equip_item(int slot)
{
    if (slot < 0 || slot >= EQ_SLOTS || prog.equip[slot] < 0)
        return 0;
    return slot_cat(slot) | (u32)prog.equip[slot];
}

int equip_fits(int slot, u32 id)
{
    if (slot < 0 || slot >= EQ_SLOTS || ITEM_CAT(id) != slot_cat(slot))
        return 0;
    const int x1 = item_slots(id);
    if (x1 >= 0) {
        switch (slot) {
        case EQ_WEP_L1: case EQ_WEP_L2: if (!(x1 & WS_LEFT)) return 0; break;
        case EQ_WEP_R1: case EQ_WEP_R2: if (!(x1 & WS_RIGHT)) return 0; break;
        case EQ_ARROW: case EQ_ARROW2: if (!(x1 & WS_ARROW)) return 0; break;
        case EQ_BOLT: case EQ_BOLT2: if (!(x1 & WS_BOLT)) return 0; break;
        case EQ_HELM: case EQ_ARMOR: case EQ_GAUNT: case EQ_LEG: if (x1 != slot - EQ_HELM) return 0; break;
        default: break;
        }
    }
    if (slot >= EQ_QUICK1 && !(item_goods_flags(id) & IF_EQUIP))
        return 0;
    return 1;
}

/* the entry a slot names itself, -1: none, or no longer its item */
static int entry_named(int slot)
{
    const int i = prog.equip_inv[slot] - 1;
    return i >= 0 && i < prog.inv_count && prog.inv[i].id == equip_item(slot) ? i : -1;
}

int equip_entry(int slot)
{
    const u32 id = equip_item(slot);
    if (!id)
        return -1;
    int i = entry_named(slot), nth = 0;
    if (i >= 0)
        return i;
    for (int k = 0; k < slot; k++)  /* the slots before it that name none either take the first ones */
        nth += equip_item(k) == id && entry_named(k) < 0;
    for (i = 0; i < prog.inv_count; i++) {
        if (prog.inv[i].id != id)
            continue;
        int taken = 0;
        for (int k = 0; k < EQ_SLOTS; k++)
            taken |= entry_named(k) == i;
        if (!taken && !nth--)
            return i;
    }
    return -1;
}

void equip_put(int slot, int i)
{
    if (i >= 0) {
        for (int k = 0; k < EQ_SLOTS; k++)  /* (live DSR 2026-12-29: choosing what another slot holds moves it) */
            if (k != slot && equip_entry(k) == i) {
                prog.equip[k] = -1, prog.equip_inv[k] = 0;
                break;
            }
        prog.equip[slot] = (s32)ITEM_ROW(prog.inv[i].id);
    } else
        prog.equip[slot] = -1;
    prog.equip_inv[slot] = i + 1;
}

void equip_set(int slot, int i)
{
    equip_put(slot, i);
    changes++;
}

/* After items leave the inventory (use, discard, event removal): free the slots that point at what is gone */
void equip_check(void)
{
    for (int k = 0; k < EQ_SLOTS; k++) {
        u32 id = equip_item(k);
        if (!id || (id == (ITEM_GOODS | ESTUS_ID)))
            continue;
        int need = 0;
        for (int j = 0; j <= k; j++)
            need += equip_item(j) == id;
        if (inv_count(id) < need)
            prog.equip[k] = -1, changes++;
    }
}

void inv_repair(int i) { prog.inv[i].wear = 0, changes++; }

void inv_reinforce(int i)
{
    int e[EQ_SLOTS];
    for (int k = 0; k < EQ_SLOTS; k++)
        e[k] = equip_entry(k);
    prog.inv[i].id++;  /* (it keeps its place in the lists: live DSR) */
    inv_repair(i);
    for (int k = 0; k < EQ_SLOTS; k++) {  /* the others of its kind stay where they were */
        prog.equip_inv[k] = e[k] + 1;
        if (e[k] == i)
            prog.equip[k]++;
    }
}

int inv_worn(int i)
{
    for (int k = 0; k < EQ_SLOTS; k++)
        if (equip_item(k) == prog.inv[i].id && equip_entry(k) == i)
            return 1;
    return 0;
}

int progress_spawn(s32 entity, u32 *map, float pos[3], float *yaw)
{
    for (int i = 0; i < SPAWN_POINTS; i++)
        if (spawn_points[i].entity == entity) {
            *map = spawn_points[i].map, *yaw = spawn_points[i].yaw;
            memcpy(pos, spawn_points[i].pos, 12);
            return 1;
        }
    return 0;
}

u32 progress_map_id(const char *a)
{
    /* "mAA_BB_CC_DD" */
    if (!a || a[0] != 'm' || strlen(a) < 12)
        return 0;
    u32 id = 0;
    for (int k = 0; k < 4; k++)
        id = id << 8 | (u32)strtoul(a + 1 + 3 * k, 0, 10);
    return id;
}

unsigned progress_changes(void) { return changes; }
void progress_touch(void) { changes++; }
