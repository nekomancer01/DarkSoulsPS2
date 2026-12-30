/* Player derived values (chrstat.h). Sources in DarkSoulsRemastered.exe:
 * - max HP: CalcCorrectGraph row 100 at VIT (FUN_1402df9a0 -> lookup FUN_1402dfb70)
 * - max stamina: FUN_1402dfcd0 at END (player.c had it first)
 * - base defence: FUN_1402dc850 sums the stats with the weights at 0x141A2B6A0..0x141A2B73C, one sum per element;
 *   FUN_1402dbda0 maps each through CalcCorrectGraph row 102 (+0.5, truncated) and adds the armour: per piece
 *   EquipParamProtector defense<element>, and for physical defence against a typed attack (param 1 / 2 / 3)
 *   x (defenseSlash / Blow / Thrust + 100) x 0.01 (0x1412B2334, 0x1412DC48C)
 *   The armour's part (defence, poise, resists) is x its durability factor, FUN_1402d9ab0: durability / durabilityMax
 *   <= 0.3 (0x141A2B5C0) -> 0.7 (0x141A2B5C8), <= 0 -> 0.5 (0x141A2B5CC), else 1 (live DSR 2026-12-29: Havel's Helm at
 *   0 gives poise 9 of its 18)
 * - weapon attack rating: FUN_1402d9cb0: per element base x stat factor; physical scales with STR / DEX, magic, fire
 *   and lightning with INT / FTH (correctMagic / correctFaith); the two factors combine as (a - 1) + (b - 1) + 1, or
 *   the smaller one when either is under 1 (a requirement not met). Factor FUN_1402dacd0: stat >= requirement ->
 *   1 + graph(stat) / 100 x correct / 100 (graph = the weapon's correctType row); stat < requirement -> a penalty
 *   curve of t = (1 - stat / requirement) x 100 capped at 20 (0x141A2B5D4 / 0x141A2B5D8): ((t - 20)^2 k + 100 -
 *   400 k) / 100 with k = (20 - 100) / (1 - 20^2).
 *   A weapon with isLuckCorrect (the chaos infusions, Quelaag's Furysword, the Chaos Blade ...) multiplies every
 *   element by its humanity factor FUN_1402dae50: h = min(humanity, 99); 1 at 0, 1.05 + (h - 1) x 0.025 from 1,
 *   1.1 + (h - 3) x 0.015714 from 3, 1.21 from 10 (0x1412C80AC 3, 0x1412B2328 10, 0x1412F1BDC 0.025, 0x1412E78A4 0.05,
 *   0x141315978 0.015714, 0x141615C5C 0.1, 0x141315994 1.21).
 * PlayerGameData stat offsets used by those functions: +0x40 VIT, +0x48 ATT, +0x50 END (PORTING.md stamina recalc),
 * +0x58 STR, +0x60 DEX (FUN_1402d9cb0 physical pair), +0x68 INT, +0x70 FTH (its magic pair, correctMagic /
 * correctFaith), +0x84 humanity (FUN_1402dddd0 curse resist: min(x, 99) into graph 113), +0x88 RES (ASSUMED: the
 * stat after humanity in CharaInitParam's base* order, baseDurability). */
#include <malloc.h>
#include <stdio.h>
#include <string.h>
#include <math.h>
#include "chrstat.h"
#include "combat.h"
#include "combat_data.h"
#include "items.h"
#include "progress.h"
#include "vmath.h"

/* a x1000 rate of a Reinforce row as the exe's single; products with it are near_mul (vmath.h) */
#define RATE(k) near_div(k, 1000)

ChrStats chr_stats;
int chr_hand_slot[2], chr_quick, chr_two_hand;
static ChrQuick use_item;  /* chrstat_use_item: its id 0 for the quick slot's */
static int use_n = 1;

void chrstat_select(void)
{
    ChrStats *c = &chr_stats;
    for (int h = 0; h < 2; h++) {
        const ChrWep *w = &c->wep[h][chr_hand_slot[h] & 1];
        if (chr_two_hand && h == HAND_L)  /* both hands on the right weapon: it guards (the left one is on the back) */
            w = &c->wep[HAND_R][chr_hand_slot[HAND_R] & 1];
        memcpy(c->ar[h], chr_two_hand && h == HAND_R ? w->ar2h : w->ar, sizeof c->ar[h]);
        c->poise_dmg[h] = w->poise_dmg, c->wep_types[h] = w->types, c->guard_level[h] = w->guard_level;
        memcpy(c->guard_cut[h], w->guard_cut, sizeof c->guard_cut[h]);
        c->guard_stab[h] = w->guard_stab;
    }
    const ChrQuick *q = use_item.id ? &use_item : &c->quick[chr_quick >= 0 && chr_quick < 5 ? chr_quick : 0];
    c->item_id = q->id, c->item_anim = q->anim, c->item_heal = q->heal;
    c->item_hum = q->hum, c->item_souls = q->souls, c->item_consume = q->consume;
    c->item_n = use_item.id ? use_n : 1;
}

/* a use's numbers from the item's card; 0 without it */
static int quick_fill(ChrQuick *q, u32 id)
{
    const ItemRow *r = id ? item_row(id == (ITEM_GOODS | ESTUS_ID) ? ITEM_GOODS | (ESTUS_ID + 1) : id) : 0;
    *q = (ChrQuick){.id = id, .anim = -1};
    if (!r || ITEM_CAT(id) != ITEM_GOODS)
        return 0;
    q->anim = r->st[GST_USE_ANIM] == 254 || r->st[GST_USE_ANIM] == 255 ? -1 : r->st[GST_USE_ANIM];
    q->heal = r->st[GST_HEAL], q->hum = r->st[GST_HUMANITY] < 0 ? -r->st[GST_HUMANITY] : 0;
    q->souls = (u16)r->st[GST_SOULS] | (int)(u16)r->st[GST_SOULS + 1] << 16;
    q->consume = (item_goods_flags(id) & IF_CONSUME) != 0;
    return 1;
}

int chrstat_use_item(unsigned id, int n)
{
    if (id == use_item.id && n == use_n)
        return 1;
    const int here = quick_fill(&use_item, id);
    if (!here)
        use_item.id = 0;
    use_n = n;
    chrstat_select();
    return here;
}

/* DS1: a hand's weapon button switches to its other slot; an empty slot is the bare hand (ASSUMED) */
int chrstat_switch_hand(int h)
{
    if (!chr_stats.valid || (!chr_stats.wep[h][0].id && !chr_stats.wep[h][1].id))
        return 0;
    chr_hand_slot[h] ^= 1;
    chrstat_select();
    printf("chrstat: %s hand slot %d (%08x), AR %.0f\n", h == HAND_R ? "right" : "left", chr_hand_slot[h] + 1,
           chr_stats.wep[h][chr_hand_slot[h]].id, chr_stats.ar[h][EL_PHYS]);
    return 1;
}

int chrstat_cycle_quick(void)
{
    for (int i = 1; i <= 5; i++) {
        int q = (chr_quick + i) % 5;
        if (chr_stats.quick[q].id) {
            int changed = q != chr_quick;
            chr_quick = q;
            chrstat_select();
            printf("chrstat: quick slot %d (%08x)\n", q + 1, chr_stats.item_id);
            return changed;
        }
    }
    return 0;
}

const float *chrstat_graph(int id)
{
    switch (id) {
    case 100: return graph_100;
    case 102: return graph_102;
    case 113: return graph_113;
    case 110: return graph_110;
    case 111: return graph_111;
    case 112: return graph_112;
    case 150: return graph_150;
    }
    for (int i = 0; i < NGRAPHS; i++)
        if (graphs[i].id == id)
            return graphs[i].g;
    return 0;
}

/* FUN_1402dacd0 (see the top) */
static float stat_factor(int stat, int req, float correct, const float *graph)
{
    if (req > stat && req > 0) {
        const float cap = 20, k = (20.0f - 100.0f) / (1 - cap * cap);
        float t = (1 - (float)stat / req) * 100;
        if (t > cap)
            t = cap;
        return ((t - cap) * k * (t - cap) + (100 - cap * k * cap)) / 100;
    }
    if (correct <= 0 || !graph)
        return 1;
    return combat_graph(graph, stat) / 100 * (correct / 100) + 1;
}

static float combine(float a, float b)
{
    if (a < 1 || b < 1)
        return a < b ? a : b;
    return (a - 1) + (b - 1) + 1;
}

/* FUN_1402dae50 (see the top) */
static float humanity_factor(int hum)
{
    const float h = hum < 99 ? hum : 99;
    if (h <= 0)
        return 1;
    if (h < 3)
        return (h - 1) * 0.025f + 0.05f + 1;
    if (h < 10)
        return (h - 3) * 0.015714f + 0.1f + 1;
    return 1.21f;
}

float chrstat_dur_factor(int dur, int max)
{
    const float r = max > 0 ? (float)dur / max : 1;
    return r > 0.3f ? 1 : r > 0 ? 0.7f : 0.5f;
}

unsigned chrstat_ammo_of(unsigned bow)
{
    const ItemWeapon *w = item_weapon(bow);
    const int s = !w ? 0 : w->category == WC_BOW ? EQ_ARROW : w->category == WC_CROSSBOW ? EQ_BOLT : 0;
    return s ? equip_item(s) : 0;
}

float chrstat_mag_adjust(unsigned id)
{
    const ItemRow *r = item_row(id);
    const ItemWeapon *w = item_weapon(id);
    if (!r || !w)
        return 0;
    const ItemReinforce *rf = item_reinforce(r->reinforce, ITEM_LEVEL(id));
    const float *g = chrstat_graph(r->graph);
    const s16 *need = r->st + WST_REQ, *cor = r->st + WST_COR;
    const float a = stat_factor(prog.stats[ST_INT], need[2], cor[2] * (rf ? rf->cor[2] / 1000.0f : 1), g);
    const float b = stat_factor(prog.stats[ST_FAI], need[3], cor[3] * (rf ? rf->cor[3] / 1000.0f : 1), g);
    return (a - 1 + b - 1 + 1) * 100;
}

int chrstat_weapon_ar(unsigned id, float ar[EL_COUNT]) { return chrstat_shot_ar(id, 0, ar); }

/* two-handed: STR x 1.5 (0x141A2B5D0), cut to a whole number */
static int two_handed_ar(unsigned id, unsigned ammo, float ar[EL_COUNT])
{
    const int str = prog.stats[ST_STR];
    prog.stats[ST_STR] = str * 3 / 2;
    const int ok = chrstat_shot_ar(id, ammo, ar);
    prog.stats[ST_STR] = str;
    return ok;
}

int chrstat_shown_ar(unsigned id, float ar[EL_COUNT])
{
    const ItemWeapon *w = item_weapon(id);
    const unsigned ammo = chrstat_ammo_of(id);
    return chr_two_hand || (w && w->category == WC_BOW) ? two_handed_ar(id, ammo, ar) : chrstat_shot_ar(id, ammo, ar);
}

int chrstat_shot_ar(unsigned id, unsigned ammo, float ar[EL_COUNT])
{
    memset(ar, 0, EL_COUNT * sizeof *ar);
    const ItemRow *r = id ? item_row(id) : 0, *a = ammo ? item_row(ammo) : 0;
    if (!r || ITEM_CAT(id) != ITEM_WEAPON)
        return 0;
    const ItemReinforce *rf = item_reinforce(r->reinforce, ITEM_LEVEL(id));
    const float *g = chrstat_graph(r->graph);
    const u8 *s = prog.stats;
    float c[4];
    for (int k = 0; k < 4; k++)  /* correctStrength / Agility / Magic / Faith x the level's correct rate */
        c[k] = r->st[WST_COR + k] * (rf ? rf->cor[k] / 1000.0f : 1);
    const s16 *need = r->st + WST_REQ;
    float phys = combine(stat_factor(s[ST_STR], need[0], c[0], g), stat_factor(s[ST_DEX], need[1], c[1], g));
    float mag = combine(stat_factor(s[ST_INT], need[2], c[2], g), stat_factor(s[ST_FAI], need[3], c[3], g));
    const float hum = ROW_LUCK(r) ? humanity_factor(prog.humanity) : 1;
    for (int k = 0; k < EL_COUNT; k++)
        ar[k] = (near_mul(r->st[WST_ATK + k], RATE(rf ? rf->atk[k] : 1000)) + (a ? a->st[WST_ATK + k] : 0)) *
                (k == EL_PHYS ? phys : mag) * hum;
    return 1;
}

/* FUN_1402dc850 weights (0x141A2B6A0..73C) over VIT ATT END STR DEX INT FTH, min(humanity, 99), RES per element */
static const float DEF_W[EL_COUNT][9] = {
    {0.9f, 0.9f, 0.9f, 0.9f, 0.9f, 0.9f, 0.9f, 0.9f, 1.8f},
    {0.85f, 0.85f, 0.85f, 0.85f, 0.85f, 0.85f, 2.2f, 0.85f, 0.85f},
    {0.85f, 0.85f, 0.85f, 0.85f, 0.85f, 0.85f, 0.85f, 0.85f, 2.2f},
    {1, 1, 1, 1, 1, 1, 1, 1, 1},
};

void chrstat_armour(unsigned id, const ItemRow *r, float def[EL_COUNT], float typed[3], float res[4])
{
    const ItemReinforceArmour *rf = item_reinforce_armour(r->reinforce, ITEM_LEVEL(id));
    static const u8 el[EL_COUNT] = {AST_DEF, AST_MAG, AST_FIRE, AST_THUN};
    for (int k = 0; k < EL_COUNT; k++)
        def[k] = near_mul(r->st[el[k]], RATE(rf ? rf->def[k] : 1000));
    for (int k = 0; k < 3; k++)  /* % on top of the physical one */
        typed[k] = near_mul(near_mul(def[EL_PHYS], near_mul(r->st[AST_TYPED + k] + 100, 0.01f)),
                            RATE(rf ? rf->typed[k] : 1000));
    for (int k = 0; k < 4; k++)
        res[k] = near_mul(r->st[AST_RES + k], RATE(rf ? rf->res[k] : 1000));
}

/* a slot's durability factor */
static float slot_factor(int slot)
{
    const int i = equip_entry(slot), mx = i >= 0 ? item_dur_max(prog.inv[i].id) : 0;
    return mx ? chrstat_dur_factor(mx - prog.inv[i].wear, mx) : 1;
}

static int compute(ChrStats *out)
{
    if (!items_equipped())
        return 0;
    ChrStats c;
    memset(&c, 0, sizeof c);
    const u8 *s = prog.stats;
    c.hp_max = (int)combat_graph(graph_100, s[ST_VIT]);
    int m = (int)(80.0f + 80.0f * powf(s[ST_END] / 40.0f, 1.4f) + 0.5f);
    c.stamina_max = m < 80 ? 80 : m > 160 ? 160 : m;
    /* equip load: everything in a weapon / ammo / armour / ring slot (as the Status screen); max 40 + END (live DSR
     * 2026-12-04: saves of 13.0 / 26.0 / 47.0 weight at END 11-13 / 6-8 switch movement set exactly at 25 / 50 / 100 %
     * of 40 + END, player_loco.c move_set) */
    for (int k = 0; k < EQ_QUICK1; k++) {
        const ItemRow *r = item_row(equip_item(k));
        if (r)
            c.equip_weight += r->weight / 100.0f;
    }
    c.equip_max = 40 + s[ST_END];
    /* base defence from stats */
    int hum = prog.humanity < 99 ? prog.humanity : 99;
    float v[9] = {s[ST_VIT], s[ST_ATT], s[ST_END], s[ST_STR], s[ST_DEX], s[ST_INT], s[ST_FAI], hum, s[ST_RES]};
    for (int e = 0; e < EL_COUNT; e++) {
        float x = 0;
        for (int i = 0; i < 9; i++)
            x += v[i] * DEF_W[e][i];
        c.def[e] = c.def_own[e] = (int)(combat_graph(graph_102, x) + 0.5f);
    }
    for (int t = 0; t < 4; t++)
        c.def_typed[t] = c.def[EL_PHYS];
    static const int typed_of[4] = {-1, 1, 0, 2};  /* ATK_SLASH, ATK_BLOW, ATK_THRUST -> chrstat_armour's typed */
    float armour_res[4] = {0};
    for (int k = EQ_HELM; k <= EQ_LEG; k++) {
        const ItemRow *r = item_row(equip_item(k));
        if (!r)
            continue;
        const float f = slot_factor(k);
        float def[EL_COUNT], typed[3], rs[4];
        chrstat_armour(equip_item(k), r, def, typed, rs);
        for (int e = 0; e < EL_COUNT; e++)
            c.def[e] += def[e] * f, armour_res[e] += rs[e] * f;
        for (int t = 0; t < 4; t++)
            c.def_typed[t] += (t ? typed[typed_of[t]] : def[EL_PHYS]) * f;
        c.poise += r->st[AST_POISE] * f;
    }
    /* the rings (tools/export_items.py ring_stats): rates cut to whole points, flat defences, resistance rates on the
     * stats' part alone */
    c.hp_own = c.hp_max;
    int res[4] = {100, 100, 100, 100};
    for (int k = EQ_RING1; k <= EQ_RING2; k++) {
        const ItemRow *r = item_row(equip_item(k));
        if (!r)
            continue;
        c.hp_max = c.hp_max * r->st[RST_HP] / 100, c.stamina_max = c.stamina_max * r->st[RST_STAMINA] / 100;
        c.equip_max = c.equip_max * r->st[RST_LOAD] / 100;
        for (int t = 0; t < 4; t++)
            c.def_typed[t] += r->st[AST_DEF], res[t] = res[t] * r->st[AST_RES + t] / 100;
        c.def[EL_PHYS] += r->st[AST_DEF], c.def[EL_MAG] += r->st[AST_MAG];
        c.def[EL_FIRE] += r->st[AST_FIRE], c.def[EL_THUN] += r->st[AST_THUN];
        c.poise += r->st[AST_POISE], c.ring_slots += r->st[RST_SLOTS];
    }
    /* both weapon slots of each hand (the active one is picked by chrstat_select) */
    for (int h = 0; h < 2; h++)
        for (int k = 0; k < 2; k++) {
            const int slot = h == HAND_R ? (k ? EQ_WEP_R2 : EQ_WEP_R1) : (k ? EQ_WEP_L2 : EQ_WEP_L1);
            const u32 eq = equip_item(slot);
            const u32 id = eq ? eq : ITEM_WEAPON | ITEM_FISTS;  /* (an empty hand fights with Fists, as in DSR) */
            ChrWep *w = &c.wep[h][k];
            w->id = eq;
            chrstat_weapon_ar(id, w->ar);
            two_handed_ar(id, 0, w->ar2h);
            /* what the Status page shows: every element, ammunition and durability in it (FUN_1406b5db0) */
            float ar[EL_COUNT];
            chrstat_shown_ar(id, ar);
            w->shown = (int)((ar[0] + ar[1] + ar[2] + ar[3]) * slot_factor(slot));
            const ItemRow *r = id ? item_row(id) : 0;
            if (r) {
                w->poise_dmg = ROW_POISE_DMG(r), w->types = ROW_ATK_TYPES(r), w->guard_level = ROW_GUARD_LEVEL(r);
                w->str_req = r->st[WST_REQ];  /* properStrength (the heavy-weapon anims: player_weapon.c weapon_too_heavy) */
                w->luck = ROW_LUCK(r);
                const ItemReinforce *rf = item_reinforce(r->reinforce, ITEM_LEVEL(id));
                for (int e = 0; e < EL_COUNT; e++)
                    w->guard_cut[e] = r->st[WST_CUT + e] * (rf ? rf->cut[e] / 1000.0f : 1);
                w->guard_stab = (int)(r->stab * (rf ? rf->stab / 1000.0f : 1));
            }
        }
    /* the ammo slots: each one's attack (its correctType 0: the attack base) for a bow / crossbow shot (player_bow.c) */
    for (int k = 0; k < 4; k++) {
        const u32 id = equip_item(EQ_ARROW + k);
        chrstat_weapon_ar(id, c.ammo_ar[k]);
        const ItemRow *r = id ? item_row(id) : 0;
        c.ammo_poise[k] = r ? (r->x4 & 0xFFFF) : 0;
    }
    /* resistances (FUN_1402dddd0): poison graph 110 and toxic 111 at RES (PlayerGameData +0x88), bleed 112 at END
     * (+0x50), curse 113 at min(humanity, 99) (+0x84), each + the armour's resist (live DSR 2026-12-29: END 12 bleed 62,
     * + the Stone Helm's 17 = 79) */
    c.resist[0] = (int)combat_graph(graph_110, s[ST_RES]), c.resist[1] = (int)combat_graph(graph_111, s[ST_RES]);
    c.resist[2] = (int)combat_graph(graph_112, s[ST_END]), c.resist[3] = (int)combat_graph(graph_113, hum);
    for (int i = 0; i < 4; i++)
        c.resist[i] = c.resist[i] * res[i] / 100 + armour_res[i];
    for (int q = 0; q < 5; q++)  /* the five quick slots */
        quick_fill(&c.quick[q], equip_item(EQ_QUICK1 + q));
    c.valid = 1;
    c.hum_at = prog.humanity;
    *out = c;
    return 1;
}

int chrstat_recalc(void)
{
    if (!compute(&chr_stats))
        return 0;
    chrstat_select();
    return 1;
}

int chrstat_preview(int slot, int i, ChrStats *out)
{
    s32 eq[EQ_SLOTS];
    s16 inv[EQ_SLOTS];
    memcpy(eq, prog.equip, sizeof eq), memcpy(inv, prog.equip_inv, sizeof inv);
    equip_put(slot, i);
    const int ok = compute(out);
    memcpy(prog.equip, eq, sizeof eq), memcpy(prog.equip_inv, inv, sizeof inv);
    return ok;
}

int chrstat_preview_stats(const u8 stats[ST_COUNT], ChrStats *out)
{
    u8 was[ST_COUNT];
    memcpy(was, prog.stats, sizeof was);
    memcpy(prog.stats, stats, sizeof was);
    const int ok = compute(out);
    memcpy(prog.stats, was, sizeof was);
    return ok;
}

void chrstat_humanity(void)
{
    ChrStats *c = &chr_stats;
    if (!c->valid || prog.humanity == c->hum_at)
        return;
    /* every element of their rating carries humanity_factor once (chrstat_weapon_ar): the ratio moves it exactly */
    const float k = humanity_factor(prog.humanity) / humanity_factor(c->hum_at);
    for (int h = 0; h < 2; h++)
        for (int s = 0; s < 2; s++)
            for (int e = 0; c->wep[h][s].luck && e < EL_COUNT; e++)
                c->wep[h][s].ar[e] *= k, c->wep[h][s].ar2h[e] *= k;
    c->hum_at = prog.humanity;
    chrstat_select();
}

void chrstat_boot(void)
{
    if (items_wait(0))
        chrstat_recalc();
    printf("chrstat: resist poison %.0f toxic %.0f bleed %.0f curse %.0f\n", chr_stats.resist[0], chr_stats.resist[1],
           chr_stats.resist[2], chr_stats.resist[3]);
    printf("chrstat: HP %d stamina %d load %.1f/%.0f def %.0f/%.0f/%.0f/%.0f poise %.0f AR R %.0f L %.0f%s\n",
           chr_stats.hp_max, chr_stats.stamina_max, chr_stats.equip_weight, chr_stats.equip_max, chr_stats.def[0],
           chr_stats.def[1], chr_stats.def[2], chr_stats.def[3], chr_stats.poise, chr_stats.ar[0][0],
           chr_stats.ar[1][0], chr_stats.valid ? "" : " (cards.bin missing: class start values)");
}
