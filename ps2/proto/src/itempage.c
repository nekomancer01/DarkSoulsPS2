/* An item's numbers as DSR's menus show them (itempage.h). From DarkSoulsRemastered.exe: the weapon page FUN_1406493a0 with
 * its attack rows (FUN_14064ab10, bows FUN_14064b6e0, catalysts FUN_14064bfc0), the armour page FUN_140648300, the aux
 * effects FUN_1402de860 (tools/export_items.py); checked on live DSR 2026-12-29 */
#include <stdio.h>
#include <string.h>
#include <math.h>
#include "drb.h"
#include "itempage.h"
#include "items.h"
#include "hud.h"
#include "combat.h"
#include "chrstat.h"
#include "vmath.h"

typedef struct { u32 id; int wear; } Piece;
static Piece it, worn;
static int page, comparing;

enum { V_NAME, V_CAPTION, V_NUM, V_WEIGHT, V_DUR, V_ATK, V_ADD, V_LABEL, V_REQ, V_BONUS, V_AUX, V_CUT, V_STAB, V_DEF, V_RES,
       V_SLOTS, V_USES, V_MAGIC };
/* Element name -> what it holds and which one. V_ATK / V_ADD / V_LABEL: the attack rows from the top; V_DEF, V_RES: the
 * armour card's st (items.h) */
static struct { const char *name; u8 what, k; u32 h; } el[] = {
    {"text_param_name", V_NAME}, {"text_param_caption", V_CAPTION}, {"text_number", V_NUM}, {"text_param_num", V_NUM},
    {"text_param_weight", V_WEIGHT}, {"text_param_durable", V_DUR},
    {"text_param_attack", V_ATK, 9},  /* (the ammunition page's first row; its others are one name behind) */
    {"text_param_attack_p", V_ATK, 0}, {"text_param_attack_m", V_ATK, 1}, {"text_param_attack_f", V_ATK, 2},
    {"text_param_attack_t", V_ATK, 3}, {"text_param_attack_d", V_ATK, 4}, {"text_param_attack_m_d", V_ATK, 5},
    {"text_param_attack_p_add", V_ADD, 0}, {"text_param_attack_m_add", V_ADD, 1}, {"text_param_attack_f_add", V_ADD, 2},
    {"text_param_attack_t_add", V_ADD, 3}, {"text_param_attack_d_add", V_ADD, 4},
    {"text_attack_p", V_LABEL, 0}, {"text_attack_m", V_LABEL, 1}, {"text_attack_f", V_LABEL, 2},
    {"text_attack_t", V_LABEL, 3}, {"text_attack_d", V_LABEL, 4}, {"text_attack_m_d", V_LABEL, 5},
    {"text_param_proper_strength", V_REQ, 0}, {"text_param_proper_agility", V_REQ, 1},
    {"text_param_proper_magic", V_REQ, 2}, {"text_param_proper_faith", V_REQ, 3},
    {"text_param_Bonus_strength", V_BONUS, 0}, {"text_param_Bonus_agility", V_BONUS, 1},
    {"text_param_Bonus_magic", V_BONUS, 2}, {"text_param_Bonus_faith", V_BONUS, 3},
    {"text_param_proper_strength1", V_AUX, 0}, {"text_param_proper_agility1", V_AUX, 1},
    {"text_param_proper_magic1", V_AUX, 2}, {"text_param_proper_faith1", V_AUX, 3},
    {"text_param_p_cut", V_CUT, 0}, {"text_param_m_cut", V_CUT, 1}, {"text_param_f_cut", V_CUT, 2},
    {"text_param_t_cut", V_CUT, 3}, {"text_param_receive", V_STAB},
    {"text_param_defense_p", V_DEF, 0}, {"text_param_defense_d", V_DEF, 1}, {"text_param_defense_z", V_DEF, 2},
    {"text_param_defense_s", V_DEF, 3}, {"text_param_defense_m", V_DEF, 4}, {"text_param_defense_f", V_DEF, 5},
    {"text_param_defense_t", V_DEF, 6},
    {"text_param_tolerance_sa", V_RES, 11}, {"text_param_tolerance_Hemor", V_RES, 9},
    {"text_param_tolerance_pois", V_RES, 7}, {"text_param_tolerance_Epid", V_RES, 8},
    {"text_param_tolerance_Curse", V_RES, 10},
    {"text_param_slot", V_SLOTS}, {"text_param_magic_times", V_USES}, {"text_param_magic_attribute", V_MAGIC},
};
#define EL_N (int)(sizeof el / sizeof el[0])

/* An attack row's two columns: the weapon's own, what stats, ammunition and durability change of it */
typedef struct { float own[6], add[6]; } Rows;

void itempage_item(u32 id, int wear, int pg) { it = (Piece){id, wear}, page = pg, comparing = 0; }
void itempage_compare(u32 id, int wear) { worn = (Piece){id, wear}, comparing = 1; }

const char *better(float v, float w, int less)
{
    return v == w ? "" : (v > w) != less ? HUD_S_BLUE : HUD_S_RED;
}

int itempage_set(u32 id)
{
    const ItemWeapon *w = item_weapon(id);
    if (!w)
        return SET_NORMAL;
    if (w->category == WC_BOW || w->category == WC_CROSSBOW)
        return SET_BOW;
    return w->flags & WF_CAST ? SET_CAST : SET_NORMAL;
}

static float factor(Piece p)
{
    const int mx = item_dur_max(p.id);
    return mx ? chrstat_dur_factor(mx - p.wear, mx) : 1;
}

static const ItemReinforce *level(u32 id, const ItemRow *r) { return item_reinforce(r->reinforce, ITEM_LEVEL(id)); }

/* p's attack rows in the order of an icon set */
static void rows(Rows *o, Piece p, int set)
{
    memset(o, 0, sizeof *o);
    const ItemRow *r = item_row(p.id);
    const ItemWeapon *w = item_weapon(p.id);
    if (!r || !w)
        return;
    const ItemReinforce *rf = level(p.id, r);
    const int first = set != SET_NORMAL;  /* these two have a row of their own on top */
    const float f = factor(p);
    float ar[EL_COUNT], *add = o->add + first;
    chrstat_shown_ar(p.id, ar);
    for (int k = 0; k < EL_COUNT; k++) {
        o->own[first + k] = near_mul(r->st[WST_ATK + k], near_div(rf ? rf->atk[k] : 1000, 1000));  /* (as chrstat.c) */
        add[k] = ar[k] * f - o->own[first + k];
    }
    o->own[first + 4] = 100 + w->throw_rate;
    if (set == SET_BOW)
        o->add[0] = (w->bow_dist + 100) / 2.0f;
    if (set == SET_CAST)
        o->add[0] = chrstat_mag_adjust(p.id);
    if (set == SET_NORMAL) {  /* the fractions make whole points, given to the first of their sign */
        float s = 0;
        for (int k = 0; k < 4; k++)
            s += add[k] - (int)add[k];
        s = s < 0 ? -ceilf(-s) : floorf(s);
        for (int k = 0; k < 4; k++)
            if (add[k] != 0 && (s < 0 ? add[k] < 0 : add[k] > 0)) {
                add[k] += s;  /* (each row then shows its whole points) */
                break;
            }
    } else
        for (int k = 0; k < 3; k++)
            if (o->add[k] <= 0)
                o->add[k] = -ceilf(-o->add[k]);
}

static char out[64];

/* DSR's %.0f and %.1f (halves away from zero: 40.25 reads 40.3) without the C library's double precision */
static int whole(float v) { return (int)(v < 0 ? v - 0.5f : v + 0.5f); }

static const char *say(const char *c, const char *fmt, int v)
{
    const int n = snprintf(out, sizeof out, "%s", c);
    snprintf(out + n, sizeof out - n, fmt, v);
    return out;
}

static const char *tenths(const char *c, float v)
{
    const int t = (int)(v * 10 + 0.5f);
    snprintf(out, sizeof out, "%s%d.%d", c, t / 10, t % 10);
    return out;
}

static const char *bonus_letter(int v)
{
    return v > 140 ? "S" : v > 100 ? "A" : v > 80 ? "B" : v > 50 ? "C" : v > 20 ? "D" : v > 0 ? "E" : "-";
}

static int bonus(Piece p, int k)
{
    const ItemRow *r = item_row(p.id);
    const ItemReinforce *rf = r ? level(p.id, r) : 0;
    return !r || ITEM_CAT(p.id) != ITEM_WEAPON ? 0 : (int)(r->st[WST_COR + k] * (rf ? rf->cor[k] / 1000.0f : 1));
}

static float cut(Piece p, int k)
{
    const ItemRow *r = item_row(p.id);
    const ItemReinforce *rf = r ? level(p.id, r) : 0;
    return r ? r->st[WST_CUT + k] * (rf ? rf->cut[k] / 1000.0f : 1) : 0;
}

static int stability(Piece p)
{
    const ItemRow *r = item_row(p.id);
    const ItemReinforce *rf = r ? level(p.id, r) : 0;
    return r ? (int)(r->stab * (rf ? rf->stab / 1000.0f : 1)) : 0;
}

static float armour_own(Piece p, int k)  /* the armour card's st[k] at its level */
{
    const ItemRow *r = item_row(p.id);
    float def[EL_COUNT], typed[3], res[4];
    if (!r || ITEM_CAT(p.id) != ITEM_PROTECTOR)
        return 0;
    chrstat_armour(p.id, r, def, typed, res);
    return k == 0 ? def[0] : k <= 3 ? typed[k - 1] : k <= 6 ? def[k - 3] : k <= 10 ? res[k - 7] : r->st[k];
}

static const char *weapon(int what, int k, const ItemRow *r)
{
    static const char *const label[3][6] = {{"Physical", "Magic", "Fire", "Lightning", "Critical"},
                                            {"ShotRange", "Physical", "Magic", "Fire", "Lightning", "Critical"},
                                            {"MagAdjust", "Physical", "Magic", "Fire", "Lightning", "Critical"}};
    const int set = itempage_set(it.id);
    const char *c = "";
    Rows a, b;
    switch (what) {
    case V_LABEL:
        return item_tab(it.id) == TAB_AMMO ? NULL : label[set][k];
    case V_ATK: case V_ADD:
        rows(&a, it, set);
        if (comparing)
            rows(&b, worn, set);
        if (page == PAGE_LIST) {  /* the weapon alone */
            return k < 4 ? say("", "%d", (int)a.own[k + (set != SET_NORMAL)]) : NULL;
        } else if (item_tab(it.id) == TAB_AMMO) {
            k = k == 9 ? 0 : k < 2 ? k + 1 : k;
            return say(comparing ? better((int)a.own[k], (int)b.own[k], 0) : "", "%d", whole(a.own[k]));
        } else if (what == V_ATK ? (set ? k == 0 : k == 5) : k == (set ? 5 : 4)) {
            return NULL;
        } else {
            const float v = what == V_ATK ? a.own[k] : a.add[k], w = what == V_ATK ? b.own[k] : b.add[k];
            if (comparing)
                c = set ? better(v, w, 0) : better((int)v, (int)w, 0);
            return say(c, what == V_ATK || (set && !k) ? "%d" : "%+d", what == V_ATK ? whole(v) : (int)v);
        }
    case V_REQ: {
        const ItemWeapon *w = item_weapon(it.id);
        static const u8 stat[4] = {ST_STR, ST_DEX, ST_INT, ST_FAI};
        const int bow = !k && w && w->category == WC_BOW;  /* (both hands) */
        const int need = bow ? (int)ceilf(r->st[WST_REQ] * 0.666f) : r->st[WST_REQ + k];
        return say(comparing && prog.stats[stat[k]] < need ? HUD_S_RED : "", "%d", need);
    }
    case V_BONUS:
        return say(comparing ? better(bonus(it, k), bonus(worn, k), 0) : "", bonus_letter(bonus(it, k)), 0);
    case V_AUX: {
        const u16 *x = item_aux(it.id), *y = comparing && worn.id ? item_aux(worn.id) : 0;
        const int none = k < 2 ? 0 : 100, v = x && x[k] ? x[k] : none, w = y && y[k] ? y[k] : none;
        return say(comparing ? better(v, w, 0) : "", k >= 2 && v == 100 ? "-" : "%d", v);
    }
    case V_CUT: {
        const float f = factor(it);  /* (DSR weakens the worn one by this one's durability too) */
        return tenths(comparing ? better(cut(it, k) * f, cut(worn, k) * f, 0) : "", cut(it, k) * f);
    }
    case V_STAB:
        return say(comparing ? better(stability(it), stability(worn), 0) : "", "%d", stability(it));
    }
    return NULL;
}

static const char *armour(int what, int k)
{
    if (what == V_DEF && page == PAGE_LIST)
        return say("", "%d", (int)armour_own(it, k));
    if (what == V_DEF || what == V_RES) {
        const float f = factor(it), v = armour_own(it, k) * f;
        const float w = armour_own(worn, k) * (what == V_DEF ? factor(worn) : f);  /* (as V_CUT) */
        return tenths(comparing ? better(v, w, 0) : "", v);
    }
    return NULL;
}

const char *itempage_attack_type(void)
{
    static const struct { u8 bit; const char *name; } t[4] = {{WT_NORMAL, "Regular"}, {WT_BLOW, "Strike"}, {WT_SLASH, "Slash"},
                                                              {WT_THRUST, "Thrust"}};
    const ItemRow *r = item_row(it.id);
    int n = 0;
    out[0] = 0;
    for (int k = 0; r && k < 4; k++)
        if (ROW_ATK_TYPES(r) & t[k].bit)
            n += snprintf(out + n, sizeof out - n, "%s%s", n ? "/" : "", t[k].name);
    return n ? out : "None";
}

const char *itempage_text(u32 h)
{
    if (!el[0].h)
        for (int i = 0; i < EL_N; i++)
            el[i].h = drb_hash(el[i].name);
    int i = 0;
    while (i < EL_N && el[i].h != h)
        i++;
    const ItemRow *r = i < EL_N && it.id ? item_row(it.id) : 0;
    if (!r)
        return NULL;
    const int k = el[i].k, mx = item_dur_max(it.id);
    switch (el[i].what) {
    case V_NAME: return item_name(it.id, out, sizeof out);
    case V_CAPTION:  /* a row's help line, a weapon's kind; the long text is menukit.c's */
        return page == PAGE_LIST || (page == PAGE_STATS && ITEM_CAT(it.id) == ITEM_WEAPON) ? item_help(it.id) : NULL;
    case V_NUM: {
        const int flask = it.id == (ITEM_GOODS | ESTUS_ID) || it.id == (ITEM_GOODS | (ESTUS_ID + 1));
        return flask ? say("", "%d", prog.estus) : item_max(it.id) > 1 ? say("", "%d", inv_count(it.id)) : NULL;
    }
    case V_WEIGHT: {
        const ItemRow *w = comparing && worn.id ? item_row(worn.id) : 0;
        return tenths(comparing ? better(r->weight, w ? w->weight : 0, 1) : "", r->weight / 100.0f);
    }
    case V_DUR:
        if (!mx)
            return NULL;
        if (page == PAGE_LIST)
            return say("", "%d", mx - it.wear);
        snprintf(out, sizeof out, "%s%d/%d", comparing ? better(mx, worn.id ? item_dur_max(worn.id) : 0, 0) : "", mx - it.wear,
                 mx);
        return out;
    case V_SLOTS: return say("", "%d", r->st[GST_SLOTS]);
    case V_USES: return say("", "%d", r->st[GST_USES]);
    case V_MAGIC: {  /* Menu_general_text 103010 .. */
        static const char *const school[3] = {"Magic", "Miracle", "Pyromancy"};
        const int s = r->st[GST_SCHOOL];
        return school[s == 1 || s == 2 ? s : 0];
    }
    case V_REQ:
        if (item_tab(it.id) == TAB_SPELL)
            return k >= 2 ? say("", "%d", r->st[GST_REQ + k - 2]) : NULL;
        /* fall through */
    default:
        return ITEM_CAT(it.id) == ITEM_WEAPON ? weapon(el[i].what, k, r) :
               ITEM_CAT(it.id) == ITEM_PROTECTOR ? armour(el[i].what, k) : NULL;
    }
}
