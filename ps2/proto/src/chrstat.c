/* Player derived values (chrstat.h). Sources in DarkSoulsRemastered.exe:
 * - max HP: CalcCorrectGraph row 100 at VIT (FUN_1402df9a0 -> lookup FUN_1402dfb70)
 * - max stamina: FUN_1402dfcd0 at END (player.c had it first)
 * - base defence: FUN_1402dc850 sums the stats with the weights at 0x141A2B6A0..0x141A2B73C, one sum per element;
 *   FUN_1402dbda0 maps each through CalcCorrectGraph row 102 (+0.5, truncated) and adds the armour: per piece
 *   EquipParamProtector defense<element>, and for physical defence against a typed attack (param 1 / 2 / 3)
 *   x (defenseSlash / Blow / Thrust + 100) x 0.01 (0x1412B2334, 0x1412DC48C)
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
    q->anim = r->st[1] == 254 || r->st[1] == 255 ? -1 : r->st[1];
    q->heal = r->st[12], q->hum = r->st[11] < 0 ? -r->st[11] : 0;
    q->souls = (u16)r->st[9] | (int)(u16)r->st[10] << 16;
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

int chrstat_weapon_ar(unsigned id, float ar[EL_COUNT])
{
    memset(ar, 0, EL_COUNT * sizeof *ar);
    const ItemRow *r = id ? item_row(id) : 0;
    if (!r || ITEM_CAT(id) != ITEM_WEAPON)
        return 0;
    const ItemReinforce *rf = item_reinforce(r->x2, ITEM_LEVEL(id));
    const float *g = chrstat_graph(r->x3);
    const u8 *s = prog.stats;
    float c[4];
    for (int k = 0; k < 4; k++)  /* correctStrength / Agility / Magic / Faith x the level's correct rate */
        c[k] = r->st[4 + k] * (rf ? rf->cor[k] / 1000.0f : 1);
    float phys = combine(stat_factor(s[ST_STR], r->st[8], c[0], g), stat_factor(s[ST_DEX], r->st[9], c[1], g));
    float mag = combine(stat_factor(s[ST_INT], r->st[10], c[2], g), stat_factor(s[ST_FAI], r->st[11], c[3], g));
    const float hum = r->x4 >> 28 & 1 ? humanity_factor(prog.humanity) : 1;
    for (int k = 0; k < EL_COUNT; k++)
        ar[k] = r->st[k] * (rf ? rf->atk[k] / 1000.0f : 1) * (k == EL_PHYS ? phys : mag) * hum;
    return 1;
}

/* FUN_1402dc850 weights (0x141A2B6A0..73C) over VIT ATT END STR DEX INT FTH, min(humanity, 99), RES per element */
static const float DEF_W[EL_COUNT][9] = {
    {0.9f, 0.9f, 0.9f, 0.9f, 0.9f, 0.9f, 0.9f, 0.9f, 1.8f},
    {0.85f, 0.85f, 0.85f, 0.85f, 0.85f, 0.85f, 2.2f, 0.85f, 0.85f},
    {0.85f, 0.85f, 0.85f, 0.85f, 0.85f, 0.85f, 0.85f, 0.85f, 2.2f},
    {1, 1, 1, 1, 1, 1, 1, 1, 1},
};

int chrstat_recalc(void)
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
     * of 40 + END, player_loco.c move_set; rings that change the load are not checked, TECH_DEBT menu-4) */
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
    /* armour: card protector st = physics, blow, slash, thrust, magic, fire, thunder, resists, saDurability */
    static const int typed_st[4] = {-1, 2, 1, 3};  /* ATK_SLASH -> defenseSlash, ATK_BLOW -> defenseBlow, ... */
    for (int k = EQ_HELM; k <= EQ_LEG; k++) {
        const ItemRow *r = item_row(equip_item(k));
        if (!r)
            continue;
        c.def[EL_PHYS] += r->st[0], c.def[EL_MAG] += r->st[4], c.def[EL_FIRE] += r->st[5], c.def[EL_THUN] += r->st[6];
        for (int t = 0; t < 4; t++)
            c.def_typed[t] += t ? r->st[0] * (r->st[typed_st[t]] + 100) * 0.01f : r->st[0];
        c.poise += r->st[11];
    }
    /* both weapon slots of each hand (the active one is picked by chrstat_select) */
    for (int h = 0; h < 2; h++)
        for (int k = 0; k < 2; k++) {
            const u32 eq = equip_item(h == HAND_R ? (k ? EQ_WEP_R2 : EQ_WEP_R1) : (k ? EQ_WEP_L2 : EQ_WEP_L1));
            const u32 id = eq ? eq : ITEM_WEAPON | ITEM_FISTS;  /* (an empty hand fights with Fists, as in DSR) */
            ChrWep *w = &c.wep[h][k];
            w->id = eq;
            chrstat_weapon_ar(id, w->ar);
            /* two-handed: STR x 1.5 (FUN_1402db170: STR x 0x141A2B5D0 = 1.5; ASSUMED the cap at 99) */
            int str = prog.stats[ST_STR];
            prog.stats[ST_STR] = str * 3 / 2 > 99 ? 99 : str * 3 / 2;
            chrstat_weapon_ar(id, w->ar2h);
            prog.stats[ST_STR] = str;
            const ItemRow *r = id ? item_row(id) : 0;
            if (r) {
                w->poise_dmg = r->x4 & 0xFFFF, w->types = (r->x4 >> 16) & 0xFF, w->guard_level = (r->x4 >> 24) & 0xF;
                w->str_req = r->st[8];  /* properStrength (the heavy-weapon anims: player_weapon.c weapon_too_heavy) */
                w->luck = r->x4 >> 28 & 1;
                for (int e = 0; e < EL_COUNT; e++)
                    w->guard_cut[e] = r->st[12 + e];
                w->guard_stab = r->x0;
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
     * (+0x50), curse 113 at min(humanity, 99) (+0x84), each + the armour's resist (ASSUMED: plain sum) */
    c.resist[0] = (int)combat_graph(graph_110, s[ST_RES]), c.resist[1] = (int)combat_graph(graph_111, s[ST_RES]);
    c.resist[2] = (int)combat_graph(graph_112, s[ST_END]), c.resist[3] = (int)combat_graph(graph_113, hum);
    for (int k = EQ_HELM; k <= EQ_LEG; k++) {
        const ItemRow *r = item_row(equip_item(k));
        for (int i = 0; r && i < 4; i++)
            c.resist[i] += r->st[7 + i];
    }
    for (int q = 0; q < 5; q++)  /* the five quick slots */
        quick_fill(&c.quick[q], equip_item(EQ_QUICK1 + q));
    c.valid = 1;
    c.hum_at = prog.humanity;
    chr_stats = c;
    chrstat_select();
    return 1;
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
