/* SpEffects on characters: see speffect.h. DSR's own update and put-on code is in the obfuscated .text; what is said to
 * be recorded here was measured frame by frame, the rest is cited. */
#include <stdio.h>
#include <string.h>
#include "speffect.h"
#include "combat.h"

int test_active(void);        /* testscript.h (which the host test of this file cannot include) */

#define SP_POOL 1024         /* effects on at once, every character together: enemy.c MAX_ENEMIES x the 8 a row can have */
#define SP_DT (1 / 60.0f)    /* the game's step: the clock's rounding decides whether a tick comes a frame later */
#define DMG_LV_COMMON 190    /* categoryPriority of the 1001 rows an enemy's kind is born with (190, 200) */
#define GAUGE_BEAT 12        /* updates per point a gauge comes back (recorded: 5 a second at any resistance) */

enum { CAT_ALONE = 1, CAT_STACK = 10, CAT_RESTART = 20, CAT_SWAP_A = 100, CAT_SWAP_B = 110, CAT_PRIO_A = 1000,
       CAT_DMG_LV = 1001, CAT_PRIO_B = 1002, CAT_ONE = 10000, CAT_UNDER_ALONE = 10002 };
enum { ST_POISON = 2, ST_TOXIC = 5, ST_BLEED = 6, ST_CURSE = 116, ST_CURSE_CURE = 118,
       ST_COUNTER_HIT = 110, ST_HELD = 120, ST_GUARD_A = 158, ST_GUARD_B = 204, ST_COUNTER_ATTACK = 197,
       ST_ACID = 4, ST_HOMEWARD = 16, ST_MEND = 26, ST_MEND_SPELL = 146,
       ST_WEAPON_A = 152, ST_WEAPON_B = 153 };

typedef struct {
    const SpRow *r;          /* NULL: free */
    CombatChr *src;
    float left, tick;        /* s left (rows that run out), s to the next tick */
    short next;              /* pool index + 1 */
    unsigned char flags;     /* SP_* */
} SpOn;

static SpOn pool[SP_POOL];

/* Whole-number arithmetic on a float's bits, since the EE has no unit that rounds (nor one for doubles) */
typedef unsigned long long U64;
typedef union { float f; unsigned u; } Bits;
#define MANT(b) (((b).u & 0x7FFFFF) | 0x800000)
#define EXPO(b) ((int)((b).u >> 23 & 255))

/* the float nearest to m x 2^(e - 150), a tie to the even one; m below 2^63; too small for a float: 0 */
static float nearest(unsigned sign, U64 m, int e)
{
    Bits r = {.u = sign};
    if (!m)
        return r.f;
    int up = 0;  /* m's length past a float's 24 bits */
    while (m >> up >= 1u << 24)
        up++;
    for (; m < 1u << 23; m <<= 1)
        e--;
    if (up) {
        const U64 half = 1ull << (up - 1), rest = m & (half * 2 - 1);
        m >>= up, e += up;
        if (rest > half || (rest == half && (m & 1)))
            m++;
        if (m >> 24)
            m >>= 1, e++;
    }
    if (e > 0)
        r.u |= (unsigned)e << 23 | ((unsigned)m & 0x7FFFFF);
    return r.f;
}

float sp_product(float a, float b)
{
    const Bits x = {.f = a}, y = {.f = b};
    const unsigned sign = (x.u ^ y.u) & 0x80000000u;
    return !EXPO(x) || !EXPO(y) ? nearest(sign, 0, 0) : nearest(sign, (U64)MANT(x) * MANT(y), EXPO(x) + EXPO(y) - 150);
}

float sp_plus(float a, float b)
{
    Bits x = {.f = a}, y = {.f = b};
    if ((x.u & 0x7FFFFFFF) < (y.u & 0x7FFFFFFF)) {
        const Bits z = x;
        x = y, y = z;
    }
    if (!EXPO(y))
        return x.f;
    const int apart = EXPO(x) - EXPO(y);
    const U64 big = (U64)MANT(x) << 30, small = (U64)MANT(y) << 30;
    U64 s = apart < 60 ? small >> apart : 0;
    if (apart >= 60 || s << apart != small)
        s |= 1;  /* (what was shifted out still counts against a tie) */
    const U64 m = (x.u ^ y.u) >> 31 ? big - s : big + s;
    return nearest(m ? x.u & 0x80000000u : 0, m, EXPO(x) - 30);
}

#define NOT_WORKING (SP_NEW | SP_COND | SP_HELD)
#define EACH(c, s) for (SpOn *s = (c)->fx.head ? &pool[(c)->fx.head - 1] : 0; s; s = s->next ? &pool[s->next - 1] : 0)
#define EACH_WORKING(c, s) EACH(c, s) if (!(s->flags & NOT_WORKING))

const SpRow *sp_row(int id)
{
    int lo = 0, hi = speffect_data ? speffect_data->nrows - 1 : -1;
    while (lo <= hi) {
        const int m = (lo + hi) / 2;
        const SpRow *r = &speffect_data->rows[m];
        if (r->id == id)
            return r;
        if (r->id < id)
            lo = m + 1;
        else
            hi = m - 1;
    }
    return 0;
}

/* Where row r keeps field f, or NULL: it is neutral there */
static const float *stored(const SpRow *r, int f)
{
    const unsigned char *k = speffect_data->fields + r->first;
    for (int i = 0; i < r->nval; i++)
        if (k[i] == f)
            return speffect_data->vals + r->first + i;
    return 0;
}

float sp_value(const SpRow *r, int f)
{
    static const float neutral[SPF_COUNT] = SPF_NEUTRAL;
    const float *v = stored(r, f);
    return v ? *v : neutral[f];
}

float sp_mul(const CombatChr *c, int f)
{
    float m = 1;
    EACH_WORKING(c, s) {
        const float *v = stored(s->r, f);
        if (v)
            m *= *v;
    }
    return m;
}

float sp_sum(const CombatChr *c, int f)
{
    float t = 0;
    EACH_WORKING(c, s) {
        const float *v = stored(s->r, f);
        if (v)
            t += *v;
    }
    return t;
}

int sp_first(const CombatChr *c, int f)
{
    static const float neutral[SPF_COUNT] = SPF_NEUTRAL;
    EACH_WORKING(c, s) {
        const float *v = stored(s->r, f);
        if (v)
            return (int)*v;
    }
    return (int)neutral[f];
}

int sp_state(const CombatChr *c, int state)
{
    EACH_WORKING(c, s)
        if (s->r->state == state)
            return 1;
    return 0;
}

int sp_bit(const CombatChr *c, int bit)
{
    EACH_WORKING(c, s)
        if (s->r->bits & bit)
            return 1;
    return 0;
}

int sp_on(const CombatChr *c, int id)
{
    EACH(c, s)
        if (s->r->id == id)
            return 1;
    return 0;
}

int sp_curses(const CombatChr *c)
{
    for (int n = 4; n > 0; n--)
        if (sp_state(c, SP_CURSED - 1 + n))
            return n;
    return 0;
}

/* FUN_14032d410, for every character: the material under its feet, its last two digits */
void sp_ground(CombatChr *c, int material)
{
    const SpeffectData *d = speffect_data;
    for (int i = 0; d && i < d->nground; i++)
        if (material < 253 && d->ground[i].material == material % 100)  /* (253 and up: only a slide class is left) */
            for (int k = 0; k < 2; k++)
                if (d->ground[i].effect[k] > 0)
                    sp_put(c, d->ground[i].effect[k], c);
}

int sp_group(const CombatChr *c, int cat)
{
    EACH(c, s)
        if (s->r->cat == cat)
            return 1;
    return 0;
}

int sp_has(const CombatChr *c, int f, int v)
{
    EACH_WORKING(c, s)
        if ((int)sp_value(s->r, f) == v)
            return 1;
    return 0;
}

/* FUN_140403880: the largest cut alone counts. ASSUMED: against every enemy (states 7 and 53, the Ring of Fog's, only
 * against those with a flag that was not found), and hearing the same way */
float sp_shown(const CombatChr *c, int f)
{
    float cut = 0;
    EACH_WORKING(c, s) {
        const float v = sp_value(s->r, f) / 100;
        cut = v > cut ? v : cut;
    }
    return cut > 1 ? 0 : 1 - cut;
}

/* A row's dmgLv_* names a reaction, 1 none .. 10 the push (its order read off the rows that change nothing: S 3, M 4,
 * L 5, BlowM 7, Strike 8, BlowS 6, Min 2, Uppercut 9), 0 leaves it; back to AtkParam's dmgLevel. The lowest
 * categoryPriority of category 1001 decides alone (FUN_140403ad0). ASSUMED: that function skips the state 120 rows, which
 * most armour carries, unless a flag of its caller's is set; taken for "the poise holds": a big blow still staggers */
int sp_dmg_level(const CombatChr *c, int level, int held)
{
    static const signed char to[11] = {-1, 0, 8, 1, 2, 3, 7, 4, 6, 9, 5};
    const SpRow *r = 0;
    EACH(c, s)
        if (s->r->cat == CAT_DMG_LV && (held || s->r->state != ST_HELD) && (!r || s->r->prio < r->prio))
            r = s->r;
    if (held && r && r->prio >= DMG_LV_COMMON)  /* (a body's own row: only how it takes a blow that gets through) */
        r = 0;
    const int v = r && level >= 0 && level < 12 ? (int)sp_value(r, SPF_dmgLv_None + level) : 0;
    if (v > 0 && v < 11)
        return to[v];
    return held ? 0 : level;
}

/* FUN_1404090d0: a row bound to a hand counts for that hand's attacks alone, one bound to neither for all but spells */
int sp_counts(const SpRow *r, int category)
{
    switch (category) {
    case SPC_RIGHT: return r->wep == 0 || r->wep == 1;
    case SPC_LEFT: return r->wep == 0 || r->wep == 2;
    case SPC_SORCERY: return (r->bits & SPB_magParamChange) != 0;
    case SPC_MIRACLE: return (r->bits & SPB_miracleParamChange) != 0;
    case SPC_ANY: return r->wep == 0 || r->wep == 4;
    }
    return r->wep == 0;
}

void sp_attack(const CombatChr *c, int category, SpAttack *a)
{
    for (int e = 0; e < 4; e++)
        a->add[e] = 0, a->pow[e] = a->rate[e] = 1;
    EACH_WORKING(c, s) {
        /* (states 123-126 and 186 count for the thorn armour's body attacks and for kicks only, FUN_1404091f0:
         * TECH_DEBT effects-2) */
        const int st = s->r->state;
        if (!sp_counts(s->r, category) || st == ST_COUNTER_ATTACK || (st >= 123 && st <= 126) || st == 186)
            continue;
        for (int e = 0; e < 4; e++) {
            const float rate = sp_value(s->r, SPF_physicsAttackRate + e);
            a->add[e] += sp_value(s->r, SPF_physicsAttackPower + e);
            a->pow[e] *= sp_value(s->r, SPF_physicsAttackPowerRate + e);
            if (rate != 0)
                a->rate[e] *= rate;
        }
    }
}

float sp_counter_rate(const CombatChr *c)
{
    float m = 1;
    EACH_WORKING(c, s)
        if (s->r->state == ST_COUNTER_ATTACK)
            m *= sp_value(s->r, SPF_physicsAttackRate);
    return m;
}

int sp_on_hit(const CombatChr *c, int category, int nth)
{
    EACH_WORKING(c, s) {
        if (s->r->state != ST_WEAPON_A && s->r->state != ST_WEAPON_B)  /* (FUN_1404043b0: these states' rows alone) */
            continue;
        const int id = sp_counts(s->r, category) ? (int)sp_value(s->r, SPF_atkOccurrenceSpEffectId) : 0;
        if (id > 0 && nth-- == 0)
            return id;
    }
    return 0;
}

void sp_defence(const CombatChr *c, float rate[4], float add[4])
{
    for (int e = 0; e < 4; e++)
        rate[e] = sp_mul(c, SPF_physicsDiffenceRate + e), add[e] = sp_sum(c, SPF_physicsDiffence + e);
}

float sp_cut(const CombatChr *c, int e, int attribute, int guarding, float *counter)
{
    float cut = 1, more = 1;
    *counter = 1;
    if (e == 0 && (attribute < 1 || attribute > 4))
        return 1;  /* a physical attack of no type (atkAttribute 0): no rate, so the Ring of Calamity leaves it alone
                    * (live: 77 -> 77, the four types 154) */
    const int f = e > 0 ? SPF_magicDamageCutRate + e - 1 :
                  attribute <= 3 ? SPF_slashDamageCutRate + attribute - 1 : SPF_neutralDamageCutRate;
    EACH_WORKING(c, s) {
        const int st = s->r->state;
        if ((st == ST_GUARD_A || st == ST_GUARD_B) && !guarding)
            continue;
        const float v = sp_value(s->r, f);
        if (st == ST_COUNTER_HIT)
            more *= v;
        else
            cut *= v;
    }
    *counter = more;
    return cut * more;
}

void sp_each(const CombatChr *c, void (*f)(void *user, int id, float left, float tick, int flags), void *user)
{
    EACH(c, s)
        f(user, s->r->id, s->left, s->tick, s->flags);
}

static int has_cat(const CombatChr *c, int cat)
{
    EACH(c, s)
        if (s->r->cat == cat)
            return 1;
    return 0;
}

/* Take s off c's list; returns the one after it (FUN_140405ee0) */
static SpOn *take(CombatChr *c, SpOn *s)
{
    short *link = &c->fx.head;
    while (*link && &pool[*link - 1] != s)
        link = &pool[*link - 1].next;
    const int cat = s->r->cat, next = s->next;
    if (test_active())
        printf("speffect: %d off %p\n", s->r->id, (void *)c);
    *link = next;
    s->r = 0, c->fx.changes++;
    if (cat == CAT_ALONE && !has_cat(c, CAT_ALONE))  /* the last one holding a 10002 back has gone */
        EACH(c, o)
            if (o->r->cat == CAT_UNDER_ALONE)
                o->flags &= ~SP_HELD;
    return next ? &pool[next - 1] : 0;
}

static float life(const CombatChr *c, const SpRow *r)
{
    float t = r->time;
    if (t > 0 && r->state)  /* FUN_1404074b0: rows that shorten this state, held back or not */
        EACH(c, s)
            if (s->r->life_type == r->state)
                t *= sp_value(s->r, SPF_lifeReductionRate);
    return t;
}

/* effectTarget* (FUN_140406750): who it may come from, and whether c is a player or not */
static int allowed(const CombatChr *c, const SpRow *r, const CombatChr *src)
{
    const int from = !src ? SPT_Friend | SPT_Enemy : src == c ? SPT_Self : src->team == c->team ? SPT_Friend : SPT_Enemy;
    return (r->target & from) && (r->target & (c->team == TEAM_PLAYER ? SPT_Player : SPT_AI));
}

/* The gauge a row's state goes through, and what one hit of it takes; -1: none */
static int gauge_of(const SpRow *r, int *power)
{
    static const struct { unsigned char state, gauge, field; } k[] = {
        {ST_POISON, SPG_POISON, SPF_poizonAttackPower}, {ST_TOXIC, SPG_TOXIC, SPF_registIllness},
        {ST_BLEED, SPG_BLEED, SPF_registBlood}, {ST_CURSE, SPG_CURSE, SPF_registCurse},
        {ST_CURSE_CURE, SPG_CURSE, SPF_registCurse}};
    for (unsigned i = 0; i < sizeof k / sizeof *k; i++)
        if (r->state == k[i].state) {
            *power = (int)sp_value(r, k[i].field);
            return k[i].gauge;
        }
    return -1;
}

/* r on c's list, the last of it; NULL: the pool is full */
static SpOn *add(CombatChr *c, const SpRow *r, CombatChr *src)
{
    int k = 0;
    while (k < SP_POOL && pool[k].r)
        k++;
    if (k == SP_POOL) {
        printf("speffect: pool full, %d refused\n", r->id);
        return 0;
    }
    short *link = &c->fx.head;
    while (*link)
        link = &pool[*link - 1].next;
    pool[k] = (SpOn){.r = r, .src = src, .left = life(c, r), .flags = SP_NEW};
    *link = k + 1;
    c->fx.changes++;
    return &pool[k];
}

/* guard: NULL, or the % of each gauge's loss it keeps off; part: NULL, or the rate on that loss */
static int put(CombatChr *c, int id, CombatChr *src, const float *guard, const float *part)
{
    static const int immune[SPG_COUNT] = {SPB_disablePoison, SPB_disableDisease, SPB_disableBlood, SPB_disableCurse};
    const SpRow *r = c && id > 0 ? sp_row(id) : 0;
    if (!r || !allowed(c, r, src))
        return 0;
    if ((r->cat >= CAT_ONE && has_cat(c, r->cat)) || (r->cat == CAT_UNDER_ALONE && has_cat(c, CAT_ALONE)))
        return 0;
    const int swaps = r->cat == CAT_SWAP_A || r->cat == CAT_SWAP_B;
    EACH(c, s) {  /* one of its kind on already (FUN_1404073b0; FUN_1404095e0: which of them start again) */
        if (s->flags & SP_ENDED)
            continue;
        if ((s->r == r && (r->cat == CAT_RESTART || swaps)) || (swaps && s->r->cat == r->cat)) {
            s->r = r, s->src = src, s->left = life(c, r);  /* its ticks keep their beat (recorded) */
            c->fx.changes++;
            return 1;
        }
        if ((s->r == r && r->cat != CAT_STACK) ||
            (s->r->state == r->state && (r->state == ST_POISON || r->state == ST_TOXIC || r->state == ST_BLEED)))
            return 0;
    }
    int power = 0;
    const int g = gauge_of(r, &power);
    if (g >= 0 && power >= 0) {
        if (sp_bit(c, immune[g]) || power == 0)
            return 0;
        if (part)
            power = (int)sp_product(power, *part);
        if (guard)
            power = (int)(power * (100 - guard[g]) / 100);
        c->fx.spent[g] += power;
        if (c->fx.spent[g] < c->fx.resist[g])
            return 0;
        c->fx.spent[g] = 0;
    } else if (g >= 0) {  /* -99999: the gauge full again. The row itself goes on only as a cure (Purging Stone) */
        c->fx.spent[g] = 0;
        if (r->state != ST_CURSE_CURE)
            return 0;
    }
    if (!add(c, r, src))
        return 0;
    if (r->cat == CAT_ALONE)
        EACH(c, s)
            if (s->r->cat == CAT_UNDER_ALONE)
                s->flags |= SP_HELD;
    if (test_active())
        printf("speffect: %d on %p (%s)\n", id, (void *)c, !src ? "nobody" : src == c ? "self" : src->team == c->team ? "friend" : "enemy");
    return 1;
}

int sp_put(CombatChr *c, int id, CombatChr *src) { return put(c, id, src, 0, 0); }

int sp_put_hit(CombatChr *c, int id, CombatChr *src, int guarded, const float *part)
{
    const SpRow *r = id > 0 ? sp_row(id) : 0;
    CombatChr *on = r && (r->bits & SPB_effectTargetAttacker) ? src : c;
    return on ? put(on, id, src, guarded ? on->guard_res : 0, on == c ? part : 0) : 0;
}

void sp_keep(CombatChr *c, int id)
{
    EACH(c, s)
        if (s->r->id == id && !(s->flags & SP_ENDED)) {
            s->flags |= SP_KEPT;
            return;
        }
    sp_put(c, id, c);
}

int sp_off(CombatChr *c, int id)
{
    EACH(c, s)
        if (s->r->id == id) {
            take(c, s);
            return 1;
        }
    return 0;
}

static void off_if(CombatChr *c, int (*gone)(const SpOn *s, int arg), int arg)
{
    for (SpOn *s = c->fx.head ? &pool[c->fx.head - 1] : 0; s;)
        s = gone(s, arg) ? take(c, s) : s->next ? &pool[s->next - 1] : 0;
}

static int of_wep(const SpOn *s, int wep) { return s->r->wep == wep && !(s->flags & NOT_WORKING); }
static int any(const SpOn *s, int arg) { return (void)s, (void)arg, 1; }

void sp_off_wep(CombatChr *c, int wep) { off_if(c, of_wep, wep); }

static int unsaved(const SpOn *s, int arg) { return (void)arg, s->r->save < 0; }

void sp_off_unsaved(CombatChr *c)
{
    off_if(c, unsaved, 0);
    memset(c->fx.spent, 0, sizeof c->fx.spent);
}

void sp_save(const CombatChr *c, SpSaved out[SP_SAVED])
{
    memset(out, 0, SP_SAVED * sizeof *out);
    EACH(c, s) {
        const int k = s->r->save;
        if (k >= 0 && k < SP_SAVED && !(s->flags & SP_ENDED) && (s->r->time < 0 || s->left > 0))
            out[k] = (SpSaved){.id = s->r->id, .left = s->r->time < 0 ? -1 : s->left};
    }
}

void sp_resume(CombatChr *c, const SpSaved in[SP_SAVED])
{
    for (int k = 0; k < SP_SAVED; k++) {
        const SpRow *r = in[k].id > 0 ? sp_row(in[k].id) : 0;
        if (!r || r->save != k || sp_on(c, r->id))
            continue;
        SpOn *s = add(c, r, 0);
        if (s && r->time >= 0)
            s->left = in[k].left;
    }
}

void sp_clear(CombatChr *c)
{
    if (!c) {
        for (int i = 0; i < COMBAT_MAX_CHRS; i++)
            if (combat_chr(i))
                sp_clear(combat_chr(i));
        return;
    }
    off_if(c, any, 0);
    memset(c->fx.spent, 0, sizeof c->fx.spent);
}

void sp_forget(CombatChr *c)
{
    for (int i = 0; i < SP_POOL; i++)
        if (pool[i].r && pool[i].src == c)
            pool[i].src = 0;
}

/* What the ticks of the last step do to HP (FUN_140407110, FUN_140403250): % of the maximum and points summed over the
 * rows, healing x every hpRecoverRate, a bleed x every bloodDamageRate; cut to whole points once */
static void ticks_hp(CombatChr *c)
{
    float rate = 0, points = 0, heal = 1, blood = 1;
    int any_tick = 0;
    EACH_WORKING(c, s) {
        const float *h = stored(s->r, SPF_hpRecoverRate), *b = stored(s->r, SPF_bloodDamageRate);
        heal = h ? sp_product(heal, *h) : heal, blood = b ? sp_product(blood, sp_product(*b, 0.01f)) : blood;
    }
    EACH_WORKING(c, s) {
        if (!(s->flags & SP_TICK))
            continue;
        float a = sp_value(s->r, SPF_changeHpRate), b = sp_value(s->r, SPF_changeHpPoint);
        if (a == 0 && b == 0)
            continue;
        a = a < 0 ? sp_product(a, heal) : a, b = b < 0 ? sp_product(b, heal) : b;
        if (s->r->state == ST_BLEED)
            a = sp_product(a, blood), b = sp_product(b, blood);
        rate = sp_plus(rate, a), points += (int)b, any_tick = 1;
    }
    if (!any_tick || c->dead || c->hp <= 0)
        return;
    c->hp += (int)-sp_plus(sp_product(sp_product(c->hp_max, rate), 0.01f), points);
    if (c->hp > c->hp_max)
        c->hp = c->hp_max;
    if (c->hp <= 0)
        c->hp = -1, c->dead = 1;
}

/* maxHpRate: a higher maximum brings the difference with it, a lower one only cuts what is above it; cut to whole points
 * (recorded: 400 / 659 at x1.5 is 729 / 988, then 659 / 659). ASSUMED: one bCurrHPIndependeMaxHP row on the character
 * keeps the HP as it is (recorded with that row alone on) */
static void max_hp(CombatChr *c)
{
    if (c->fx.hp_base <= 0)
        return;
    if (c->fx.max_at != c->fx.changes || c->fx.max_base != c->fx.hp_base) {
        float rate = 1;
        EACH_WORKING(c, s) {
            const float *v = stored(s->r, SPF_maxHpRate);
            if (v)
                rate = sp_product(rate, *v);
        }
        c->fx.max_at = c->fx.changes, c->fx.max_base = c->fx.hp_base;
        c->fx.max_hp = (int)sp_product(c->fx.hp_base, rate);
    }
    const int m = c->fx.max_hp;
    if (m > c->hp_max && !c->dead && !sp_bit(c, SPB_bCurrHPIndependeMaxHP))
        c->hp += m - c->hp_max;
    c->hp_max = m;
    if (c->hp > m)
        c->hp = m;
}

void sp_born(CombatChr *c)
{
    EACH(c, s)
        s->flags &= ~SP_NEW;
    c->fx.changes++;
    max_hp(c);
    c->hp = c->hp_max;
}

/* Of a category 1000 or 1002, the lowest categoryPriority works, the first of a tie; the others wait (recorded) */
static void hold_back(CombatChr *c)
{
    EACH(c, s) {
        if (s->r->cat != CAT_PRIO_A && s->r->cat != CAT_PRIO_B)
            continue;
        int held = 0, before = 1;
        EACH(c, o) {
            if (o == s)
                before = 0;
            else if (o->r->cat == s->r->cat && (o->r->prio < s->r->prio || (before && o->r->prio == s->r->prio)))
                held = SP_HELD;
        }
        c->fx.changes += (s->flags & SP_HELD) != held;
        s->flags = (s->flags & ~SP_HELD) | held;
    }
}

/* The state a cure's row takes off (FUN_140406440) */
static int cures(int cure, int st)
{
    switch (cure) {
    case 10: return st == ST_POISON;
    case 11: return st == ST_TOXIC;
    case 12: return st == ST_BLEED;
    case 13: return st == ST_POISON || st == ST_TOXIC || st == ST_BLEED;
    case 104: return st == 99 || (st >= 105 && st <= 107);
    case 106: return st == 105;
    case 107: return st == 105 || st == 106;
    case ST_CURSE_CURE: return st == ST_CURSE || (st >= 179 && st <= 182);
    case 180: return st == 179;
    case 181: return st == 179 || st == 180;
    case 182: return st >= 179 && st <= 181;
    case 198: return (st >= 111 && st <= 114) || st == 192;
    }
    return 0;
}

static int is_cured(const SpOn *s, int cure) { return !(s->flags & NOT_WORKING) && cures(cure, s->r->state); }

/* a clock one step on, rounded as DSR's (sp_product) */
static float later(float t) { return sp_plus(t, -SP_DT); }

/* One step of the game. The order is the recordings': the last step's ticks reach HP; who waits for whom; what ended
 * goes, its follow-up comes; the clocks; then the cures and the effects this step's ticks bring */
static void step(CombatChr *c)
{
    ticks_hp(c);
    max_hp(c);
    hold_back(c);
    for (SpOn *s = c->fx.head ? &pool[c->fx.head - 1] : 0; s;) {
        if (!(s->flags & SP_ENDED)) {
            s = s->next ? &pool[s->next - 1] : 0;
            continue;
        }
        const int then = (int)sp_value(s->r, SPF_replaceSpEffectId);
        CombatChr *src = s->src;
        s = take(c, s);
        if (then > 0)
            sp_put(c, then, src);
    }
    EACH(c, s) {
        const int was = s->flags & NOT_WORKING;
        s->flags &= ~(SP_NEW | SP_COND | SP_TICK);
        const int waits = s->r->cond_hp >= 0 && c->hp * 100.0f > s->r->cond_hp * c->hp_max;
        c->fx.changes += ((s->flags | (waits ? SP_COND : 0)) & NOT_WORKING) != was;
        if (waits) {
            s->flags |= SP_COND;  /* its clock stands still */
            continue;
        }
        if (s->r->time >= 0) {
            if (s->left > 0)
                s->left = later(s->left);
            else if (!(s->flags & SP_KEPT))
                s->flags |= SP_ENDED;
        }
        if (s->r->interval <= 0) {
            s->flags |= SP_TICK;
            continue;
        }
        if (s->tick <= 0)
            s->flags |= SP_TICK, s->tick = s->r->interval;
        s->tick = later(s->tick);
    }
    EACH_WORKING(c, s) {
        if (!(s->flags & SP_TICK))
            continue;
        off_if(c, is_cured, s->r->state);  /* (no cure takes itself off) */
        c->fx.souls += (int)sp_value(s->r, SPF_soul), c->fx.humanity -= (int)sp_value(s->r, SPF_heroPointDamage);
        c->fx.clears |= (s->r->bits & SPB_clearSoul) != 0, c->fx.home |= s->r->state == ST_HOMEWARD;
        const int wear = (int)sp_value(s->r, SPF_insideDurability);  /* (FUN_140403c00: summed by state) */
        if (s->r->state == ST_ACID && !(s->r->bits & SPB_corrosionIgnore))
            c->fx.acid += wear;
        else if (s->r->state == ST_MEND)
            c->fx.powder -= wear;
        else if (s->r->state == ST_MEND_SPELL)
            c->fx.miracle -= wear;
        const int brings = (int)sp_value(s->r, SPF_cycleOccurrenceSpEffectId);
        if (brings > 0)
            sp_put(c, brings, 0);
    }
    if (++c->fx.beat >= GAUGE_BEAT) {
        c->fx.beat = 0;
        for (int g = 0; g < SPG_COUNT; g++)
            c->fx.spent[g] -= c->fx.spent[g] > 0;
    }
}

void sp_update(CombatChr *c, float dt)
{
    for (c->fx.behind += dt; c->fx.behind > SP_DT * 0.5f; c->fx.behind -= SP_DT)
        step(c);
    EACH(c, s)
        s->flags &= ~SP_KEPT;
}
