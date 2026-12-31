/* HP and damage core (combat.h). Formulas from DarkSoulsRemastered.exe, constants at the addresses given:
 * - CalcCorrectGraph lookup FUN_1402dfb70 (max HP = row 100 at VIT, FUN_1402df9a0; weapon stat scaling)
 * - weapon stat correction FUN_1402dacd0, combined for STR + DEX in FUN_1402d9cb0
 * - physical defence FUN_1402d9890 (0x141A2B5F0..60C)
 * - player fall damage rate PlayerIns vtable+0x2A8 FUN_14035f750 -> FUN_1402df3a0 / FUN_1402df580 (0x141A2B61C..668) */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "combat.h"
#include "combat_data.h"
#include "trail.h"
#include "player.h"
#include "model.h"
#include "vmath.h"
#include "testscript.h"
#include "chrstat.h"
#include "collision.h"
#include "weapres.h"
#include "player_anims.h"
#include "player_i.h"
#include "bullet.h"
#include "bonfire.h"
#include "progress.h"
#include "speffect.h"
#include "ragdoll.h"

CombatChr combat_dummy;
CombatLast combat_last;

static CombatChr *chrs[COMBAT_MAX_CHRS];
/* the attack windows that hit each slot lately: a window hits a character once, two windows open together once each */
#define HIT_KEEP 4
#define HIT_NONE (-0x7FFFFFFF - 1)
static int hit_wins[COMBAT_MAX_CHRS][HIT_KEEP];
static unsigned char hit_next[COMBAT_MAX_CHRS];

static int hit_seen(int i, int w)
{
    for (int k = 0; k < HIT_KEEP; k++)
        if (hit_wins[i][k] == w)
            return 1;
    return 0;
}

static void hit_mark(int i, int w)
{
    hit_wins[i][hit_next[i]] = w;
    hit_next[i] = (unsigned char)((hit_next[i] + 1) % HIT_KEEP);
}
static float since_hit[COMBAT_MAX_CHRS];

/* PROVISIONAL: poise returns to full after this long without a hit (the exe's poise recovery is not decoded) */
#define POISE_RESET 4.0f

/* ---- formulas ---- */

/* FUN_1402dfb70: CalcCorrectGraph row (stageMaxVal[5], stageMaxGrowVal[5], adjPt_maxGrowVal[5]) at x. Within a
 * stage the growth is t^e for e >= 0, 1 - (1 - t)^-e for e < 0 (0x141615C88 = -1), clamped to the stage. */
float combat_graph(const float *g, float x)
{
    const float *X = g, *Y = g + 5, *E = g + 10;
    if (x > X[4])
        x = X[4];
    if (x <= 0)
        return Y[0];
    int i = 0;
    while (i < 3 && x > X[i + 1])
        i++;
    float dx = X[i + 1] - X[i], t = dx != 0 ? (x - X[i]) / dx : 1, f;
    f = E[i] >= 0 ? powf(t, E[i]) : 1 - powf(1 - t, -E[i]);
    float y = Y[i] + (Y[i + 1] - Y[i]) * f, lo = Y[i] < Y[i + 1] ? Y[i] : Y[i + 1], hi = Y[i] < Y[i + 1] ? Y[i + 1] : Y[i];
    return y < lo ? lo : y > hi ? hi : y;
}

static const BehaviorRow *find_behavior(const BehaviorRow *rows, int n, int id)
{
    int lo = 0, hi = n - 1;
    while (lo <= hi) {
        const int m = (lo + hi) / 2;
        if (rows[m].id == id)
            return &rows[m];
        if (rows[m].id < id)
            lo = m + 1;
        else
            hi = m - 1;
    }
    return 0;
}

/* A BehaviorParam_PC row: a variation's (its weapons.pak entry, resident while a slot holds such a weapon, weapres.c)
 * or, for variation < 0, the common row of the judge (combat.gd) */
static const BehaviorRow *behavior(int variation, int judge)
{
    if (variation < 0)
        return find_behavior(behaviors, NBEHAVIORS, judge);
    const VariationRows *vr = weapres_variation(variation);
    return vr ? find_behavior(vr->rows, vr->nrows, 100000000 + variation * 1000 + judge) : 0;
}

int combat_behavior_stamina(int variation, int judge)
{
    const BehaviorRow *b = behavior(variation, judge);
    return b ? b->stamina : 0;
}

/* A BehaviorParam_PC row's category (SPC_*): which of the character's effects count for the attack; the right hand's
 * without a row */
int combat_behavior_category(int variation, int judge)
{
    const BehaviorRow *b = behavior(variation, judge);
    return b ? b->cat : SPC_RIGHT;
}

/* its mp: a weapon special's durability cost (its refType-1 row: the Drake Sword's 30) */
int combat_behavior_mp(int variation, int judge)
{
    const BehaviorRow *b = behavior(variation, judge);
    return b ? b->mp : 0;
}

int combat_behavior_ref(int variation, int judge, int *ref_type)
{
    const BehaviorRow *b = behavior(variation, judge);
    if (ref_type)
        *ref_type = b ? b->ref_type : -1;
    return b ? b->ref_id : -1;
}

/* From the saved stats and equipment (chrstat.c) once known; the class start values before that */
int combat_player_hp_max(void)
{
    return chr_stats.valid ? chr_stats.hp_max : (int)combat_graph(graph_100, PL_VIT);  /* Warrior VIT 11 -> 594 */
}

/* FUN_1402dacd0: stat at or above the requirement -> 1 + graph(stat) / 100 * correct / 100 (the under-requirement
 * penalty branch is not needed for the Warrior) */
static float stat_factor(int stat, int req, float correct)
{
    if (stat < req || correct <= 0)
        return 1;
    return combat_graph(graph_weapon, stat) / 100.0f * (correct / 100.0f) + 1;
}

/* FUN_1402d9cb0: STR and DEX factors combine as (a - 1) + (b - 1) + 1 */
float combat_player_ar(void)
{
    if (chr_stats.valid)
        return chr_stats.ar[HAND_R][EL_PHYS];
    float a = stat_factor(PL_STR, WEP_REQ_STR, WEP_CORRECT_STR), b = stat_factor(PL_DEX, WEP_REQ_DEX, WEP_CORRECT_DEX);
    return WEP_ATK_PHYS * ((a - 1) + (b - 1) + 1);
}

/* FUN_1402d9890: cut % by atk / def (def 0 -> ratio 8), piecewise quadratic through (0.12, 90) (1, 60) (2.5, 30)
 * (8, 10); damage = atk * (1 - cut / 100) (the second term's weight DAT_141C74E28 is 0) */
float combat_damage_f(float atk, float def)
{
    const float X0 = 0.12f, X1 = 1, X2 = 2.5f, X3 = 8, Y0 = 90, Y1 = 60, Y2 = 30, Y3 = 10;
    float r = def > 0 ? atk / def : X3, cut;
    if (r < X1)
        cut = r <= X0 ? Y0 : (Y1 - Y0) / ((X1 - X0) * (X1 - X0)) * (r - X0) * (r - X0) + Y0;
    else if (r <= X2)
        cut = (Y1 - Y2) / ((X1 - X2) * (X1 - X2)) * (r - X2) * (r - X2) + Y2;
    else
        cut = r < X3 ? (Y2 - Y3) / ((X2 - X3) * (X2 - X3)) * (r - X3) * (r - X3) + Y3 : Y3;
    return (1 - cut / 100) * atk;
}

int combat_damage(float atk, float def, float absorb)
{
    return (int)(combat_damage_f(atk, def) * (1 - absorb));
}

/* Player fall damage as a fraction of max HP (FUN_1402df3a0): 0 under 5 m (0x141A2B630), 1 (lethal) from 20 m
 * (0x141A2B61C), else (h / 20)^2 (0x141A2B620 / 0x141A2B628) x the equip-weight factor FUN_1402df580: v = (1 - w /
 * 100) * 100 clamped to [1, 100], linear through (1, 1) (10, 1) (30, 0.95) (50, 0.9) (100, 0.7) */
float combat_fall_rate(float h)
{
    if (h < 5)
        return 0;
    if (h >= 20)
        return 1;
    static const float X[5] = {1, 10, 30, 50, 100}, Y[5] = {1, 1, 0.95f, 0.9f, 0.7f};
    float w = chr_stats.valid ? chr_stats.equip_weight : PL_EQUIP_WEIGHT, v = 1;
    if (w <= 100) {
        v = (1 - w / 100) * 100;
        v = v < 1 ? 1 : v > 100 ? 100 : v;
    }
    float k = Y[4];
    for (int i = 0; i < 4; i++)
        if (X[i] <= v && v <= X[i + 1]) {
            k = Y[i] + (Y[i + 1] - Y[i]) * (v - X[i]) / (X[i + 1] - X[i]);
            break;
        }
    return (h / 20) * (h / 20) * k;
}

/* ---- registry, sweeps, hits ---- */

int combat_register(CombatChr *c)
{
    for (int i = 0; i < COMBAT_MAX_CHRS; i++)
        if (chrs[i] == c)
            return i;
    for (int i = 0; i < COMBAT_MAX_CHRS; i++)
        if (!chrs[i]) {
            chrs[i] = c, since_hit[i] = 99, hit_next[i] = 0;
            for (int k = 0; k < HIT_KEEP; k++)
                hit_wins[i][k] = HIT_NONE;
            memset(c->lock_in, 0, sizeof c->lock_in), memset(c->lock_blocked, 0, sizeof c->lock_blocked);
            if (c->poise_max > 0 && c->poise <= 0)
                c->poise = c->poise_max;
            return i;
        }
    return -1;
}

void combat_unregister(CombatChr *c)
{
    for (int i = 0; i < COMBAT_MAX_CHRS; i++)
        if (chrs[i] == c)
            chrs[i] = 0;
    bullet_forget(c);
}

void combat_remove(CombatChr *c)
{
    combat_unregister(c);
    sp_clear(c), sp_forget(c);
}

float combat_poise_max(const CombatChr *c) { return c->poise_max + sp_sum(c, SPF_changeSuperArmorPoint); }

void combat_attack_fx(const CombatChr *c, int category, CombatAttack *atk)
{
    SpAttack a;
    sp_attack(c, category, &a);
    atk->phys = atk->phys * a.pow[0] + a.add[0];
    for (int e = 0; e < 3; e++)
        atk->el[e] = atk->el[e] * a.pow[1 + e] + a.add[1 + e];
    memcpy(atk->dmg_rate, a.rate, sizeof a.rate);
    atk->counter_rate = sp_counter_rate(c);
    atk->stam_dmg *= sp_mul(c, SPF_staminaAttackRate);
    for (int k = 0, n = 0, id; k < ATK_FX; k++)
        if (atk->fx[k] <= 0) {
            if (!(id = sp_on_hit(c, category, n++)))
                break;
            atk->fx[k] = id;
        }
}

#define STAGGER_RATE 1.4f  /* FUN_1402d9660's p9: on a target whose ChrActionFlag 41 is open (live DSR: the hollow's 9930 and
                            * 3500, 95 -> 133 inside the window, 95 after it) */

/* FUN_1402d9660: per element the defence curve FUN_1402d9890 of (attack, defence) times the element's rates, floored
 * at 0, summed. Physical defence is the typed one for a slash / blow / thrust attack (FUN_1402dbda0 param 1-3). The
 * function's extra factors (x1.4 by a flag, x1.125 / x0.8 by a sign test at 0x141A2B5B4..BC) come from callers in
 * the obfuscated .text and are not applied (TECH_DEBT combat-2). Absorption stays the port's physical cut. */
static void damage_inputs(const CombatChr *t, const CombatAttack *atk, float a[4], float d[4])
{
    d[0] = t->def_phys;
    if (t->has_typed && atk->attr >= ATK_SLASH && atk->attr <= ATK_THRUST)
        d[0] = t->def_typed[atk->attr - 1];
    a[0] = atk->phys * atk->atk_phys_rate;
    for (int e = 0; e < 3; e++)
        a[1 + e] = atk->el[e] * atk->el_rate[e], d[1 + e] = t->def_el[e];
    float rate[4], add[4];
    sp_defence(t, rate, add);
    for (int e = 0; e < 4; e++)
        d[e] = d[e] * rate[e] + add[e];
}

/* What both sides' effects make of an element's damage: the attacker's rate (0 in a row counts for nothing), the
 * target's cut, and on a counter-hit (the target's own attack animation puts its state 110 row on) the attacker's rate for those */
static float damage_rate(const CombatChr *t, const CombatAttack *atk, int e)
{
    float counter, k = sp_cut(t, e, atk->attr, t->guard_hit, &counter);
    if (atk->dmg_rate[e] != 0)
        k *= atk->dmg_rate[e];
    return counter != 1 && atk->counter_rate != 0 ? k * atk->counter_rate : k;
}

/* (keep: what a guard lets through of each element's damage) */
static float damage_sum(const CombatChr *t, const CombatAttack *atk, const float keep[4])
{
    float a[4], d[4];
    damage_inputs(t, atk, a, d);
    float sum = combat_damage_f(a[0], d[0]) * (1 - t->absorb_phys) * damage_rate(t, atk, 0) * keep[0];
    for (int e = 1; e < 4; e++)
        if (a[e] > 0)
            sum += combat_damage_f(a[e], d[e]) * damage_rate(t, atk, e) * keep[e];
    if (atk->core)  /* a hit in the attack's core (combat_cast): x1.125 or the part's rate */
        sum *= atk->core_rate;
    if (t->staggered)
        sum *= STAGGER_RATE;
    return sum > 0 ? sum : 0;
}

float combat_damage_on(const CombatChr *t, const CombatAttack *atk) { return damage_sum(t, atk, (const float[]){1, 1, 1, 1}); }

/* Lock-on: DSR's lock target manager LockTgtManImp ([0x141C7A138]; FUN_14040B0F0 once a frame, the score
 * FUN_14040BE00, the stick's switch FUN_14040C150 / FUN_14040C2C0; the constants from its constructor FUN_14040AD70,
 * all read again from the running game; notes/CAMERA.md). Each candidate is one lock point of a character (its dummy
 * polys 220-227 on the posed model, FUN_140810180), measured from the player's chest (the feet + 0.8 x the 1.5 m
 * capsule) and facing and from the camera's eye and look, all in 3-D:
 *  - in range: within R (LockCamParam chrLockRangeMaxRadius: 15 m, 7 in the dark rows) + x, and within 4 m + x, or 30
 *    deg of the facing and 15 m + x, or 60 deg of the camera's look and 15 m + x of its eye; x = NpcParam lockDist,
 *    full on the camera's axis, nothing from 40 deg off it (+0x1524 / +0x1528). The camera's cone is why a target
 *    beside the player locks;
 *  - visible: a ray from the camera's eye to the point, cast when it comes into range and every 0.5 s after; DSR's
 *    filter 0x65 meets the map's l* collision of HitFilterIDs 0-8, 10, 24-31 (COL_SIGHT), not the camera-only 9;
 *  - the score (R - d) + 10 x clamp((cos + 1) / (cos 30 deg + 1), 0, 1), d and cos to the facing: the nearest within 30
 *    deg of the facing; a target 90 deg off pays 4.64 m, one behind 10 m. The current target (the lock, or on R3's
 *    frame the last frame's best) wins while it stays in range, visible or not.
 * Live DSR (two to four hollows warped round the player, 2026-12-10): every one of 56 picks as this, ties to 0.02 */
#define LOCK_NEAR 4.0f        /* +0x1530 */
#define LOCK_CONE_R 15.0f     /* +0x1538 / +0x1550: the facing's and the camera's cone radius */
#define LOCK_PCOS 0.8660254f  /* +0x1534 / +0x1540: cos 30 deg */
#define LOCK_CCOS 0.5f        /* +0x154C: cos 60 deg */
#define LOCK_TAPER 0.7660444f /* +0x1528: cos 40 deg, where lockDist has tapered to nothing */
#define LOCK_ANG_W 10.0f      /* +0x153C */
#define LOCK_LOS_T 0.5f       /* +0x1518 */
/* A target is lockable while it lives and has not fallen more than 0.5 m (FUN_140810180, each character each frame:
 * its fall FUN_14037AC30 = ChrProxy +0x114 - +0x14 against [0x141C77E88]+0xAC, when that is above 0). +0x110 is the
 * position where it last stood on the ground: live DSR (2026-12-10) read 0.5 in the game and, through a 3 m drop of
 * the player, a fall growing 0 .. 3.0 m that went back to 0 on landing. One that stops being lockable keeps a held
 * lock for the 0.8 s grace, as a dead one (player.c), and is no candidate for a new one */
#define LOCK_FALL_MAX 0.5f

int combat_lock_point(const CombatChr *c, int pt, float out[3])
{
    if (!c->lock_points) {
        out[0] = c->pos[0], out[1] = c->pos[1] + COMBAT_LOCK_Y, out[2] = c->pos[2];
        return 1;
    }
    float p[COMBAT_LOCK_PTS][3];
    const int n = c->lock_points(c, p);
    if (n <= 0)
        return 0;
    pt = pt < n ? pt : n - 1;
    out[0] = p[pt][0], out[1] = p[pt][1], out[2] = p[pt][2];
    return 1;
}

/* one point: the distance from the chest; whether in range (*in) and inside the pick sphere (return), the score */
static int lock_measure(const LockView *v, const CombatChr *c, const float p[3], int no_extra, int *in, float *score)
{
    float vp[3], vc[3];
    for (int k = 0; k < 3; k++)
        vp[k] = p[k] - v->chest[k], vc[k] = p[k] - v->eye[k];
    const float dp = sqrtf(vp[0] * vp[0] + vp[1] * vp[1] + vp[2] * vp[2]);
    const float dc = sqrtf(vc[0] * vc[0] + vc[1] * vc[1] + vc[2] * vc[2]);
    const float cp = dp > 1e-6f ? (vp[0] * v->facing[0] + vp[1] * v->facing[1] + vp[2] * v->facing[2]) / dp : 1;
    const float cc = dc > 1e-6f ? (vc[0] * v->fwd[0] + vc[1] * v->fwd[1] + vc[2] * v->fwd[2]) / dc : 1;
    const float x = no_extra || cc <= LOCK_TAPER ? 0 : c->lock_dist * (cc - LOCK_TAPER) / (1 - LOCK_TAPER);
    *in = dp <= v->range + x && (dp <= LOCK_NEAR + x || (cp >= LOCK_PCOS && dp <= LOCK_CONE_R + x) ||
                                 (cc >= LOCK_CCOS && dc <= LOCK_CONE_R + x));
    float t = (cp + 1) / (LOCK_PCOS + 1);
    t = t < 0 ? 0 : t > 1 ? 1 : t;
    *score = v->range - dp + LOCK_ANG_W * t;
    return dp < v->range + c->lock_dist;
}

CombatChr *combat_lock_frame(const LockView *v, const CombatChr *cur, int cur_pt, int hold, int no_extra, float dt,
                             int *cur_state, int *pt)
{
    CombatChr *best = 0;
    float bs = -1e30f;
    *cur_state = 0, *pt = 0;
    for (int i = 0; i < COMBAT_MAX_CHRS; i++) {
        CombatChr *c = chrs[i];
        if (!c || c->team != TEAM_ENEMY)
            continue;
        if (!combat_lockable(c) && c != cur) {  /* (out of range while it cannot be locked: the sight ray goes again
                                                 * at once when it can, as on coming into range) */
            memset(c->lock_in, 0, sizeof c->lock_in);
            continue;
        }
        /* (the posed points cost a skeleton: none for a character well out of reach) */
        const float fx = c->pos[0] - v->chest[0], fz = c->pos[2] - v->chest[2], far = v->range + c->lock_dist + 4;
        if (c != cur && fx * fx + fz * fz > far * far) {
            memset(c->lock_in, 0, sizeof c->lock_in);
            continue;
        }
        float p[COMBAT_LOCK_PTS][3];
        int n = 1;
        if (c->lock_points)
            n = c->lock_points(c, p);
        else
            p[0][0] = c->pos[0], p[0][1] = c->pos[1] + COMBAT_LOCK_Y, p[0][2] = c->pos[2];
        const int cpt = c != cur ? -1 : cur_pt < n ? cur_pt : n - 1;
        for (int k = 0; k < n; k++) {
            int in;
            float s;
            const int gather = lock_measure(v, c, p[k], no_extra, &in, &s);
            const int is_cur = k == cpt;
            if (is_cur)
                *cur_state = in ? 2 : gather;
            if (!in) {
                c->lock_in[k] = 0;
                continue;
            }
            /* the line of sight: at once on coming into range, then every 0.5 s */
            c->lock_los_t[k] -= dt;
            if (!c->lock_in[k] || c->lock_los_t[k] <= 0) {
                ColHit h;
                c->lock_blocked[k] = (unsigned char)col_ray(v->eye, p[k], COL_SIGHT, &h);
                c->lock_los_t[k] = LOCK_LOS_T;
            }
            c->lock_in[k] = 1;
            if (is_cur && hold)
                s = 1e30f;
            else if (c->lock_blocked[k])
                continue;
            if (s > bs)
                bs = s, best = c, *pt = k;
        }
    }
    return best;
}

/* The switch (FUN_14040C2C0): each candidate's offset from the target on the screen (ChrCam's view and projection,
 * the x and y divided by the clip z rather than w) scores cos(its angle to the stick) / |offset|; the best above 0
 * wins: the nearest on the screen within 90 deg of the stick. The projection: a 43 deg vertical field of view at 16:9
 * and DSR's 0.05 m near plane (ChrCam +0x50..+0x58, live: 43 deg, the window's aspect, 0.05 m; TECH_DEBT esd-7) */
#define LOCK_SW_COT 2.5466f     /* 1 / tan(43 deg / 2) */
#define LOCK_SW_ASPECT 1.7778f
#define LOCK_SW_NEAR 0.05f
static int lock_screen(const LockView *v, const float p[3], float out[2])
{
    float d[3];
    for (int k = 0; k < 3; k++)
        d[k] = p[k] - v->eye[k];
    /* right = up x look, then up = look x right */
    float r[3] = {v->fwd[2], 0, -v->fwd[0]};
    const float rl = sqrtf(r[0] * r[0] + r[2] * r[2]);
    if (rl < 1e-6f)
        return 0;
    r[0] /= rl, r[2] /= rl;
    const float u[3] = {v->fwd[1] * r[2] - v->fwd[2] * r[1], v->fwd[2] * r[0] - v->fwd[0] * r[2],
                        v->fwd[0] * r[1] - v->fwd[1] * r[0]};
    const float x = d[0] * r[0] + d[2] * r[2], y = d[0] * u[0] + d[1] * u[1] + d[2] * u[2];
    const float z = d[0] * v->fwd[0] + d[1] * v->fwd[1] + d[2] * v->fwd[2];
    if (z <= LOCK_SW_NEAR)
        return 0;
    out[0] = x * LOCK_SW_COT / LOCK_SW_ASPECT / (z - LOCK_SW_NEAR), out[1] = y * LOCK_SW_COT / (z - LOCK_SW_NEAR);
    return 1;
}

CombatChr *combat_lock_switch(const LockView *v, const CombatChr *cur, int cur_pt, float sx, float sy, int *pt)
{
    float s0[2], p0[3];
    const float m = sqrtf(sx * sx + sy * sy);
    if (!cur || m < 1e-6f || !combat_lock_point(cur, cur_pt, p0) || !lock_screen(v, p0, s0))
        return 0;
    CombatChr *best = 0;
    float bs = 0;
    for (int i = 0; i < COMBAT_MAX_CHRS; i++) {
        CombatChr *c = chrs[i];
        int any = 0;
        for (int k = 0; c && k < COMBAT_LOCK_PTS; k++)
            any |= c->lock_in[k];
        if (!c || c->team != TEAM_ENEMY || !combat_lockable(c) || !any)
            continue;
        float p[COMBAT_LOCK_PTS][3];
        int n = 1;
        if (c->lock_points)
            n = c->lock_points(c, p);
        else
            p[0][0] = c->pos[0], p[0][1] = c->pos[1] + COMBAT_LOCK_Y, p[0][2] = c->pos[2];
        const int cpt = c != cur ? -1 : cur_pt < n ? cur_pt : n - 1;
        for (int k = 0; k < n; k++) {
            float s1[2];
            if (k == cpt || !c->lock_in[k] || c->lock_blocked[k] || !lock_screen(v, p[k], s1))
                continue;
            const float dx = s1[0] - s0[0], dy = s1[1] - s0[1], d2 = dx * dx + dy * dy;
            if (d2 <= 1e-7f)
                continue;
            const float s = (dx * sx + dy * sy) / m / d2;
            if (s > bs)
                bs = s, best = c, *pt = k;
        }
    }
    return best;
}

int combat_lock_alive(const CombatChr *c)
{
    for (int i = 0; i < COMBAT_MAX_CHRS; i++)
        if (chrs[i] == c)
            return !c->dead;
    return 0;
}

int combat_lockable(const CombatChr *c)
{
    return !c->dead && c->fall <= LOCK_FALL_MAX;
}

/* A knockback moves its target from the third 60 Hz frame after the contact (live DSR, shelf enematk: the player hit by
 * hollow A, its HP on the contact's frame, the damage anim's action the next, its pool control the one after, the first
 * move 8.6 cm the third; hollow A hit by the player's R1 the same, 14.1 cm on the third): the profile from 2/60 s on */
#define KNOCK_DELAY (2 / 60.0f)

/* distance covered t s into a knockback: v0 for cont s, then slowing linearly to 0 over dec s, in 60 Hz frames that each
 * go at the speed of their start (live DSR, to 0.2 % a frame) */
static float knock_dist(const CombatChr *c, float t)
{
    float d = 0;
    for (float s = 0; s < t - 1e-4f && s < c->knock_cont + c->knock_dec0; s += TAE_DT) {  /* (t < 0: the delay, KNOCK_DELAY) */
        const float u = s - c->knock_cont, left = t - s;
        d += c->knock_v * (u > 1e-4f ? 1 - u / c->knock_dec0 : 1) * (left < TAE_DT ? left : TAE_DT);
    }
    return d;
}

/* Live DSR (shelf enematk replay.py hits; the player turned by enemyrec.py --pyaw so hollow A's attacks came from every
 * side; the angle on the contact's frame): hits at -42..+18 deg played a00 2002, +45.3..+82 2001, -132..-117 2000,
 * +138..+153 2003, the player ESD's c1_3(2, 2000 + f222): front |a| < 45 deg, behind |a| > 135, 1 for a > 0 */
int combat_damage_dir(float a)
{
    return a > -0.785398f && a < 0.785398f ? 2 : a >= 2.356194f || a <= -2.356194f ? 3 : a > 0 ? 1 : 0;
}

/* share: what the animation playing now lets through of a push (TAE 226 SetKnockbackPercent, 1 without). DSR reads it
 * once, as the push starts: the reaction's own, a guard's 40 / 30 / 20 % or a throw's 0 (live: its value rewritten in
 * memory moved the push with it, its end moved to 0.05 s changed nothing) */
float combat_last_push;

void combat_knock_step(CombatChr *c, float dt, float share, float out[2])
{
    out[0] = out[1] = 0;
    if (c->knock_v <= 0)
        return;
    c->knock_dec += dt;  /* the time since the hit */
    if (c->knock_state == 0) {  /* (the reaction starts after this first step, however long: a slow frame's push catches up) */
        c->knock_state = 1;
        return;
    }
    if (c->knock_dec < 1e-4f)
        return;
    const float end = c->knock_cont + c->knock_dec0;
    if (c->knock_state == 1) {
        c->knock_state = 2, c->knock_v *= share;
        combat_last_push = knock_dist(c, end);
        printf("combat: %s pushed %.3f m, its animation lets %.0f %% through\n", c->team == TEAM_PLAYER ? "player" : "enemy",
               combat_last_push, share * 100);
    }
    const float d = knock_dist(c, c->knock_dec) - c->knock_done;
    c->knock_done += d;
    out[0] = c->knock_dir[0] * d, out[1] = c->knock_dir[1] * d;
    if (c->knock_dec > end)
        c->knock_v = 0;
}

int (*combat_throw_hook)(const float pos[3], float yaw, ThrowStart *out);

int combat_guard_class(int guard, int level)
{
    static const unsigned char cls[5][12] = {{0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},  /* (0x141A2B780) */
                                             {0, 1, 3, 3, 4, 1, 3, 3, 1, 3, 4, 3},
                                             {0, 1, 1, 3, 3, 1, 3, 3, 1, 3, 4, 3},
                                             {0, 1, 1, 3, 3, 1, 3, 3, 1, 3, 4, 3},
                                             {0, 1, 1, 1, 3, 1, 3, 3, 1, 3, 4, 3}};
    return guard >= 0 && guard < 5 && level >= 0 && level < 12 ? cls[guard][level] : 0;
}

/* KnockRow columns (export_combat.py KNOCK_KINDS): a guard's from KNOCK_GUARD_S on, and the hits' by dmgLevel, as the SpEffectParam's dmgLv_ fields name them (S, M, L, BlowM, Push, Strike, BlowS, Min,
 * Uppercut, BlowLL, Breath). ASSUMED for the ones without a column of their own; an arrow's 8 measured (TECH_DEBT combat-12) */
static const signed char knock_col[12] = {-1, 1, 2, 3, 4, 5, 7, 4, 0, 6, 4, -1};
enum { KNOCK_GUARD_S = 8, KNOCK_GUARD_L, KNOCK_GUARD_LL, KNOCK_BREAK };
#define REPELLED_RATE 0.25f  /* what a repelled blow, or one that breaks the guard, still deals of its damage (live) */
/* A blow pushes less the further its target is off the attacker's facing: by cos^2 of that angle, never under this (live
 * DSR, 29 blows at 0 to 180 deg, the player's and a hollow's, to 0.001) */
#define KNOCK_SIDE_MIN 0.4f

static float knock_side(const CombatAttack *atk, const float to[2])
{
    if (!atk->src || atk->ranged)  /* (ASSUMED for an arrow: it flies at its target) */
        return 1;
    const float c = to[0] * sinf(atk->src->yaw) + to[1] * cosf(atk->src->yaw);
    return c > 0 && c * c > KNOCK_SIDE_MIN ? c * c : KNOCK_SIDE_MIN;
}

/* A guard meets the attack: what it costs, whether that breaks it or repels the attacker. Every rule measured in live DSR
 * (2026-12-31: a hollow's guard against the player's sword and the reverse, 14 stamina costs and 9 damages to the point):
 * - it holds for an attacker within guardAngle of the facing, 90 deg when that is 0
 * - it pays trunc(the attack's stamina x (99 - staminaGuardDef) / 100), and breaks when nothing is left
 * - the attacker is repelled when its attack is no harder than the guard (attackBaseRepel, guardAtkRate against
 *   guardBaseRepel, guardBreakRate), but not by a guard it breaks */
static void guard_meets(CombatChr *t, const CombatAttack *atk, float a)
{
    t->guard_hit = t->guard_broken = 0;
    const float lim = (t->guard_angle > 0 ? t->guard_angle : 90) * 0.01745329f;
    if (atk->is_throw || !t->guarding || atk->unblockable || a <= -lim || a >= lim)
        return;
    t->guard_hit = 1;
    const float st = atk->stam_dmg * (99 - t->guard_stab) / 100;
    t->guard_stamina_dmg = st > 0 ? (int)(st + 1e-3f) : 0;
    if (t->stamina) {
        *t->stamina -= t->guard_stamina_dmg;
        t->guard_broken = *t->stamina <= 0;
        if (*t->stamina < -50)  /* (FUN_140322cf0) */
            *t->stamina = -50;
    }
}

int combat_apply(CombatChr *t, const CombatAttack *atk)
{
    if (atk->parry) {  /* (live DSR: whichever way its target faces; no damage) */
        t->parried = 1;
        printf("combat: %s parried\n", t->team == TEAM_PLAYER ? "player" : "enemy");
        return 0;
    }
    if (t->invincible && !atk->is_throw)
        return 0;
    float dx = atk->src_pos[0] - t->pos[0], dz = atk->src_pos[2] - t->pos[2], a = atan2f(dx, dz) - t->yaw;
    while (a > 3.14159265f) a -= 6.2831853f;
    while (a < -3.14159265f) a += 6.2831853f;
    guard_meets(t, atk, a);
    /* repelled by the guard, or by a body as hard (NpcParam defFlickPower, 0 for most: an attack without force bounces off
     * any body; its flickDamageCutRate comes off the damage) */
    const int flick = !t->guard_hit && !atk->is_throw && atk->repel <= t->flick_power;
    const int repelled = flick || (t->guard_hit && !t->guard_broken && atk->repel <= t->guard_repel);
    if (repelled && atk->src && !atk->ranged)
        atk->src->bounced = 1;
    float keep[4];
    for (int e = 0; e < 4; e++)
        keep[e] = flick ? 1 - t->flick_cut / 100 : !t->guard_hit ? 1 :
                  (1 - t->guard_cut[e] / 100) * (repelled || t->guard_broken ? REPELLED_RATE : 1);
    *(t->guard_hit ? &t->guarded : &t->blows) += 1;
    int dmg = (int)damage_sum(t, atk, keep);
    t->hp -= dmg;
    t->hit_count++;
    t->new_hit = 1;
    t->last_damage = dmg;
    /* poise: AtkParam damage level unless the hit is absorbed by poise / super armour; a guarded hit reacts through
     * the guard row of the reaction table instead (f237, esd_env_move.c) */
    const float poise_max = combat_poise_max(t);
    int held = 0;
    if (t->guard_hit) {
        /* level kept for the guard reaction class */
    } else if (t->super_armor) {
        held = 1;
    } else if (poise_max > 0) {
        t->poise -= atk->poise_dmg;
        if (t->poise > 0)
            held = 1;
        else
            t->poise = poise_max;
    }
    const int level = sp_dmg_level(t, atk->damage_level, held);
    t->damage_level = level;
    t->hit_dir = a;
    /* knockback: AtkParam knockbackDist along the hit (attacker -> target), at constant speed for the reaction's
     * KnockBackParam ContTime then slowing to 0 over DecTime: v0 = d / (cont + dec / 2); none when poise or super armour
     * takes the blow (live DSR) or with i-frames. A guard's has columns of its own, by the guard's reaction. The reaction's
     * animation has its say as the push starts (combat_knock_step) */
    if (atk->knock > 0 && !atk->is_throw && !held && !t->super_armor) {
        const KnockRow *kr = &knock_rows[t->knock_row == 1];
        const int dl = sp_dmg_level(t, atk->damage_level, 0), gc = t->guard_hit ? combat_guard_class(t->guard_level, dl) : 0;
        const int k = t->guard_broken ? KNOCK_BREAK : gc == 1 ? KNOCK_GUARD_S : gc == 3 ? KNOCK_GUARD_L : gc ? KNOCK_GUARD_LL :
                      dl > 0 && dl < 12 ? knock_col[dl] : -1;
        const float cont = k < 0 ? 0 : kr->cont[k], dec = k < 0 ? 0 : kr->dec[k];
        const float d = atk->knock * (1 - t->knock_resist);
        float len = sqrtf(dx * dx + dz * dz);
        if (cont + dec * 0.5f > 0 && len > 1e-3f) {
            t->knock_dir[0] = -dx / len, t->knock_dir[1] = -dz / len;
            /* it starts KNOCK_DELAY after the contact; a target updated later in this frame (the enemies: the
             * player's hits land before enemy_update) waits that step too */
            const float side = knock_side(atk, t->knock_dir);
            t->knock_v = d * side / (cont + dec * 0.5f), t->knock_cont = cont, t->knock_dec0 = dec;
            printf("combat: a push of %.2f m, %.1f %% of it from that side\n", d, side * 100);
            t->knock_state = 0, t->knock_done = 0;
            t->knock_dec = -(KNOCK_DELAY + (atk->team == TEAM_PLAYER ? 1 / 30.0f : 0));
        }
    }
    for (int k = 0; k < ATK_FX; k++)
        if (atk->fx[k] > 0)
            sp_put_hit(t, atk->fx[k], atk->src, t->guard_hit, atk->rated ? &atk->core_rate : 0);
    if (t->hp <= 0) {
        t->hp = -1;  /* the ESD death branches test f1000() < 0 */
        t->dead = 1;
    }
    for (int i = 0; i < COMBAT_MAX_CHRS; i++)
        if (chrs[i] == t)
            since_hit[i] = 0;
    float ea[4], ed[4];
    damage_inputs(t, atk, ea, ed);
    printf("combat: %s hit by %s, atk %.3f %.3f %.3f %.3f def %.1f %.1f %.1f %.1f dmg %d hp %d level %d dir %.0f ap %d parts %x first %d ht %d pf %.3f wk %d cast %d%s%s\n",
           t->team == TEAM_PLAYER ? "player" : t->team == TEAM_ENEMY ? "enemy" : "dummy",
           atk->team == TEAM_PLAYER ? "player" : "enemy", ea[0], ea[1], ea[2], ea[3], ed[0], ed[1], ed[2], ed[3], dmg,
           t->hp, level, a * 57.29578f, atk->atk_param, t->hit_parts, t->hit_first, atk->hit_type, t->part_factor, atk->wframe, atk->cast,
           t->guarding && !t->guard_hit ? " guard up" : "", t->guard_hit ? (t->guard_broken ? " guarded BROKEN" : " guarded") : "");
    if (t->guard_hit || repelled)
        printf("combat: guard stamina %d left %d repel %.0f / %.0f%s\n", t->guard_hit ? t->guard_stamina_dmg : 0,
               t->stamina ? *t->stamina : 0, atk->repel, t->guard_hit ? t->guard_repel : t->flick_power,
               repelled ? " REPELLED" : "");
    combat_last = (CombatLast){dmg, atk->atk_param, atk->phys * atk->atk_phys_rate, t->def_phys, t->hp, level};
    return dmg;
}

int (*combat_sweep_hook)(const float a[3], const float b[3], float r, const CombatAttack *atk);

int combat_sweep(const float a[3], const float b[3], float r, const CombatAttack *atk)
{
    int hits = 0;
    if (combat_sweep_hook)
        combat_sweep_hook(a, b, r, atk);
    for (int i = 0; i < COMBAT_MAX_CHRS; i++) {
        CombatChr *c = chrs[i];
        if (!c || c->team == atk->team || c->dead || hit_seen(i, atk->window))
            continue;
        float rr = c->radius, h = c->height;
        if (c->hit_test)  /* broad phase: the bounds of its own capsules */
            rr = c->reach > rr ? c->reach : rr, h = c->top > h ? c->top : h;
        float lo = c->pos[1] + rr, hi = c->pos[1] + h - rr;
        if (hi < lo)
            lo = hi = c->pos[1] + h * 0.5f;
        float p[3] = {c->pos[0], lo, c->pos[2]}, q[3] = {c->pos[0], hi, c->pos[2]};
        float reach = r + rr;
        if (seg_seg_d2(a, b, p, q) > reach * reach || (c->hit_test && !c->hit_test(c, a, b, r)))
            continue;
        hit_mark(i, atk->window);
        c->hit_first = -1, c->part_factor = 1;
        combat_apply(c, atk);
        hits++;
    }
    return hits;
}

/* What the part a hit landed on (body: its hit capsule) makes of the attack. FUN_1402d9660 p10 = the hit object's byte
 * +0x1B4, which FUN_1403c7520 copies into the hit's record: set while the attack's ChrActionFlag 42 window is open (the
 * player loop: core_on). p12 = the part's NpcParam rate (FUN_14034b250: with partsDamageType, or for an arrow's hit),
 * else -1: x1.125 in the core. The rate counts whether the core is open or not (live DSR, 2026-12-31: the Club's R2,
 * out of its core, 172 -> 344 at a rate of 2), and on the hit's gauges with it (33 -> 66) */
static void on_part(CombatChr *c, int body, CombatAttack *a)
{
    const float pr = c->part_rate ? c->part_rate(c, body, a->arrow) : -1;
    if (pr >= 0)
        a->core = a->rated = 1, a->core_rate = pr;
    else
        a->core_rate = 1.125f;
    c->hit_first = body, c->part_factor = a->core ? a->core_rate : 1;
}

int combat_cast(const float pa[3], const float pb[3], int has_prev, const float a[3], const float b[3], float r,
                const CombatAttack *atk)
{
    /* the shape at this frame's orientation, moved from last frame's place to this one's by its origin, the first dummy
     * poly a (live DSR, the Crescent Axe R1 on the Burg: FUN_1403c6850's record +0x160 is a every frame and its cast
     * runs from last frame's a to this one's; by the capsule's centre that R1's second cast began 0.15 m further from
     * the target. TECH_DEBT combat-15) */
    float sh[3] = {0, 0, 0};
    if (has_prev)
        for (int k = 0; k < 3; k++)
            sh[k] = pa[k] - a[k];
    const float spa[3] = {a[0] + sh[0], a[1] + sh[1], a[2] + sh[2]}, spb[3] = {b[0] + sh[0], b[1] + sh[1], b[2] + sh[2]};
    int hits = 0;
    if (combat_sweep_hook)
        combat_sweep_hook(a, b, r, atk);
    /* The window's first test (no last place: a cast of no length) finds nothing; it only takes the shape's place for
     * the next frame's cast. Live DSR (shelf enematk, 2026-12-24): the trap of FUN_1403C6850 shows hollow A's 3002 first
     * test with +0x160 = +0x180 and no contact although DSR's own shape there reached 1.5 cm into the port's thigh, and
     * 8 of 8 enemy hits the port took on a first test (overlaps of 1.4-30 cm) came a 60 Hz frame later in DSR, on its
     * cast; the player's attacks the same (the damage batches: each of the 60 first hits that the port took a 60 Hz
     * frame early against DSR's drop frame was on a first test, none on a cast) */
    if (!has_prev)
        return 0;
    for (int i = 0; i < COMBAT_MAX_CHRS; i++) {
        CombatChr *c = chrs[i];
        if (!c || c->team == atk->team || c->dead || hit_seen(i, atk->window))
            continue;
        /* broad phase: the vertical capsule (widened to its hit capsules' bounds) along the cast, 9 steps */
        float rr = c->radius, h = c->height;
        if (c->hit_test || c->first_part)
            rr = c->reach > rr ? c->reach : rr, h = c->top > h ? c->top : h;
        float lo = c->pos[1] + rr, hi = c->pos[1] + h - rr;
        if (hi < lo)
            lo = hi = c->pos[1] + h * 0.5f;
        const float p[3] = {c->pos[0], lo, c->pos[2]}, q[3] = {c->pos[0], hi, c->pos[2]};
        const float reach = r + rr;
        int near = 0;
        for (int k = 0; k <= 8 && !near; k++) {
            const float s = k / 8.0f;
            float A[3], B[3];
            for (int j = 0; j < 3; j++)
                A[j] = a[j] + sh[j] * (1 - s), B[j] = b[j] + sh[j] * (1 - s);
            near = seg_seg_d2(A, B, p, q) <= reach * reach;
        }
        if (!near)
            continue;
        int body = -1;
        if (c->first_part) {  /* the hit capsules: the first one the cast reaches */
            body = c->first_part(c, spa, spb, a, b, r);
#ifdef LAB
            if (getenv("LAB_BODIES"))
                printf("cast ht %d r %.2f from %.3f %.3f %.3f / %.3f %.3f %.3f to %.3f %.3f %.3f / %.3f %.3f %.3f body %d\n",
                       atk->hit_type, r, spa[0], spa[1], spa[2], spb[0], spb[1], spb[2], a[0], a[1], a[2], b[0], b[1],
                       b[2], body);
#endif
            if (body < 0)
                continue;
        }
        if (atk->parry && !c->parry_open)
            continue;  /* (it may open while the parry is still out) */
        hit_mark(i, atk->window);
        CombatAttack ca = *atk;
        on_part(c, body, &ca);
        combat_apply(c, &ca);
        hits++;
    }
    return hits;
}

/* combat_sweep with a hit list of its own (a bullet chain's, bullet.c): bit i set = slot i was hit, skipped; the
 * characters it hits get their bit. *slots (may be NULL) gets the bits of this sweep's hits */
int combat_sweep_list(const float a[3], const float b[3], float r, const CombatAttack *atk, unsigned *list,
                      unsigned *slots)
{
    int hits = 0;
    if (slots)
        *slots = 0;
    for (int i = 0; i < COMBAT_MAX_CHRS; i++) {
        CombatChr *c = chrs[i];
        /* atk->team < 0: no damage, every character but the attacker's src touched (a bullet that only carries an
         * effect; -2 - team: its own team left out) */
        if (!c || c == atk->src || c->dead || (*list >> i & 1) || c->team == atk->team ||
            (atk->team <= -2 && c->team == -2 - atk->team))
            continue;
        float rr = c->radius, h = c->height;
        if (c->hit_test)
            rr = c->reach > rr ? c->reach : rr, h = c->top > h ? c->top : h;
        float lo = c->pos[1] + rr, hi = c->pos[1] + h - rr;
        if (hi < lo)
            lo = hi = c->pos[1] + h * 0.5f;
        float p[3] = {c->pos[0], lo, c->pos[2]}, q[3] = {c->pos[0], hi, c->pos[2]};
        float reach = r + rr;
        if (seg_seg_d2(a, b, p, q) > reach * reach || (c->hit_test && !c->hit_test(c, a, b, r)))
            continue;
        *list |= 1u << i;
        if (slots)
            *slots |= 1u << i;
        if (atk->team >= 0) {
            CombatAttack ca = *atk;
            on_part(c, c->part_rate && c->first_part ? c->first_part(c, a, a, b, b, r) : -1, &ca);
            combat_apply(c, &ca);
        }
        hits++;
    }
    return hits;
}

void combat_update(float dt)
{
    for (int i = 0; i < COMBAT_MAX_CHRS; i++) {
        if (!chrs[i])
            continue;
        since_hit[i] += dt;
        const float poise_max = combat_poise_max(chrs[i]);
        if (poise_max > 0 && since_hit[i] > POISE_RESET)
            chrs[i]->poise = poise_max;
        sp_update(chrs[i], dt);
    }
}

/* ---- the player: hurtbox + the hand weapon's hit capsules from the current pose ---- */

/* an AtkParam_Pc row of a variation's entry (the rows its BehaviorParam_PC rows name) */
static const AtkRow *atk_row(int variation, int id)
{
    const VariationRows *vr = weapres_variation(variation);
    int lo = 0, hi = vr ? vr->natk - 1 : -1;
    while (lo <= hi) {
        const int m = (lo + hi) / 2;
        if (vr->atk[m].id == id)
            return &vr->atk[m];
        if (vr->atk[m].id < id)
            lo = m + 1;
        else
            hi = m - 1;
    }
    return 0;
}

const AtkRow *combat_atk_row(int variation, int id) { return atk_row(variation, id); }

/* A Bullet row of a variation's entry (its refType-1 rows' bullets and the ones those launch) */
const BulletRow *combat_bullet_row(int variation, int id)
{
    const VariationRows *vr = weapres_variation(variation);
    int lo = 0, hi = vr ? vr->nbullets - 1 : -1;
    while (lo <= hi) {
        const int m = (lo + hi) / 2;
        if (vr->bullets[m].id == id)
            return &vr->bullets[m];
        if (vr->bullets[m].id < id)
            lo = m + 1;
        else
            hi = m - 1;
    }
    return 0;
}

CombatChr *combat_chr(int slot) { return slot >= 0 && slot < COMBAT_MAX_CHRS ? chrs[slot] : 0; }

/* The AtkParam_Pc row a judge names for a variation (its BehaviorParam_PC row, refType 0) */
static const AtkRow *variation_atk(int v, int judge)
{
    int type, ref = combat_behavior_ref(v, judge, &type);
    return type == 0 ? atk_row(v, ref) : 0;
}

/* ... for the weapon in a hand */
static const AtkRow *combat_hand_atk(int hand, int judge) { return variation_atk(player_weapon_variation(hand), judge); }

/* A dummy poly of the player's body (combat.gd, sorted by id) */
static const BodyDummy *body_dummy(int id)
{
    int lo = 0, hi = NBODY_DUMMIES - 1;
    while (lo <= hi) {
        const int m = (lo + hi) / 2;
        if (body_dummies[m].id == id)
            return &body_dummies[m];
        if (body_dummies[m].id < id)
            lo = m + 1;
        else
            hi = m - 1;
    }
    return 0;
}

int combat_hand_phys_corr(int hand, int judge)
{
    const AtkRow *ar = combat_hand_atk(hand, judge);
    return ar ? ar->phys_corr : -1;
}

static CombatChr player_chr;

/* The player's hit capsules: c0000.hkx's ragdoll bodies (combat.gd rag, export_combat.py) on the drawn pose, as an
 * enemy's (enemy.c first_part). Live DSR (shelf enematk, a hardware trap on FUN_1403c7520 / FUN_1403c6850): hollow
 * A's 3000 cast its 0.2 m sphere 0.36 m from the player's axis at 1.0 m without a contact and met the body the next
 * frame, 16 cm in front of the axis; the port's 0.4 m capsule took that hit a frame early */
_Static_assert(sizeof(PlayerRag) == sizeof(RagBody), "combat.gd rag: RagBody's layout");
static int player_first_part(CombatChr *c, const float pa[3], const float pb[3], const float a[3], const float b[3],
                             float r)
{
    (void)c;
    static float w[MAX_BONES][12];
    const int n = NPLAYER_RAG > 0 ? player_drawn_world(w) : 0;
    for (int k = 0; k < NPLAYER_RAG && n; k++)
        if (combat_data->rag[k].bone >= n)
            return -1;  /* (a body on a bone the drawn skeleton lacks: none on c0000) */
    if (!n)
        return -1;
    return rag_first_hit((const RagBody *)combat_data->rag, NPLAYER_RAG, (const float (*)[12])w, pa, pb, a, b, r);
}

int combat_throw_attack(int hand, int judge, float rate, CombatAttack *atk)
{
    const AtkRow *ar = combat_hand_atk(hand, judge);
    if (!ar)
        return 0;
    atk->phys = chr_stats.valid ? chr_stats.ar[hand][0] : combat_player_ar();
    for (int e = 0; e < 3; e++)
        atk->el[e] = chr_stats.valid ? chr_stats.ar[hand][1 + e] : 0;
    combat_attack_fx(&player_chr, hand == HAND_L ? SPC_LEFT : SPC_RIGHT, atk);
    atk->phys *= rate;
    for (int e = 0; e < 3; e++)
        atk->el[e] *= rate;
    atk->atk_phys_rate = ar->phys_corr / 100.0f;
    atk->el_rate[0] = ar->mag_corr / 100.0f, atk->el_rate[1] = ar->fire_corr / 100.0f;
    atk->el_rate[2] = ar->thun_corr / 100.0f;
    return 1;
}

/* the action's clip at t with the torso aim (TAE 232, player_torso_pose), not the whole drawn pose (no pose blend:
 * attack windows start after the action's fade-in), the bones up to `last` to world as model_draw places the model:
 * rotate by yaw + pi (model faces -Z), translate to the drawn body's feet: the capsule's, sunk by the foot placement
 * offset (DSR's hit shapes, bullets and trail all ride the drawn body, TECH_DEBT combat-15); world[last] after the call */
static M34 world[SK_BONES_MAX];  /* gamedata_init refuses more bones */
static int fade_in;  /* bones_world blends the player's fading-out action anim in (set by the bullet launch) */
static M34 place;  /* the model's placement (bones_world): the body dummies that follow no bone */
static void bones_world(const Player *p, int anim_id, float t, int last);

/* the attacking weapon's bones in the posed world (bones_world first), as they are drawn: at its attach point, its own
 * skeleton in the action's clip at t (a whip's hit shapes ride its bones) */
static M34 weapon_bone[WEAPON_BONES];
static void weapon_world(int model, const WeaponAttach *at, int key, float t)
{
    const M34 f = m34_mul(&world[at->bone], (const M34 *)at->f);
    weapres_bones(model, &f, &f, key, t, weapon_bone);
}

/* the weapon's dummy poly in the world (weapon_world first), 0 when it has none of this id */
static int weapon_point(int model, int id, float o[3])
{
    int bone;
    const float *d = weapres_dummy(model, id, &bone);
    if (d)
        m34_apply(&weapon_bone[bone], d, o);
    return d != 0;
}

/* hit shape h of an AtkParam row in the posed world (bones_world, weapon_world first): hitSourceType 0 the weapon
 * model's dummy polys, 1 the body's (the kick's foot, the fists' parry dummy 131) on the bones they follow */
static int hit_ends(const AtkRow *ar, int h, int model, float a[3], float b[3])
{
    if (ar->src == 1) {
        const BodyDummy *b1 = body_dummy(ar->hit[h].dp1), *b2 = body_dummy(ar->hit[h].dp2);
        if (!b1 || !b2)
            return 0;
        m34_apply(b1->bone < 0 ? &place : &world[b1->bone], b1->p, a);
        m34_apply(b2->bone < 0 ? &place : &world[b2->bone], b2->p, b);
    } else {
        return weapon_point(model, ar->hit[h].dp1, a) && weapon_point(model, ar->hit[h].dp2, b);
    }
    return 1;
}

static void bones_world(const Player *p, int anim_id, float t, int last)
{
    static BoneLocal pose[MAX_BONES];
    model_sample(model_anim(anim_id), t, 0, pose);
    if (fade_in) {
        /* the drawn pose's fade-in (player_draw.c): the replaced action anim, running on, under the new one by
         * smooth01(t / pose_blend) - a bullet at the anim's first frame leaves from mostly the old pose (live DSR: the
         * Longbow's arrow at 4000's t 0 leaves 1.15 m above the feet, the hold 5510's dummy 2) */
        static BoneLocal from[MAX_BONES];
        model_sample(model_anim(anim_tab[p->fade_anim].id), p->fade_t + t, anim_tab[p->fade_anim].loop, from);
        model_blend(from, pose, smooth01(t / p->pose_blend), pose);
    }
    player_torso_pose(p, pose);
    const float by = player_body_yaw(p);  /* the drawn body's yaw: the weapon hangs on its bones */
    float c = cosf(by + 3.14159265f), s = sinf(by + 3.14159265f);
    /* (live DSR: the Longbow's level shot leaves 1.326 m above the feet on flat floor, 1.136 by Firelink's bonfire,
     * where the floor under the feet spans 0.21 m: the arrow leaves the drawn body, sunk by its foot placement) */
    const float y = p->pos.y + player_draw_drop();
    place = (M34){{c, 0, s, 0, 1, 0, -s, 0, c, p->pos.x, y, p->pos.z}};
    for (int i = 0; i <= last; i++) {
        M34 local = m34_from_qt(pose[i].q, pose[i].t);
        world[i] = sk_parent[i] < 0 ? m34_mul(&place, &local) : m34_mul(&world[(int)sk_parent[i]], &local);
    }
}

float combat_hit_a[3], combat_hit_b[3];  /* last blade capsule (debug drawing) */
/* The attack's core: its ChrActionFlag 42 window (the whiff window, WHIFF_FLAG) open at the 60 Hz hit test at anim time
 * ts. DSR sets
 * the hit object's byte +0x1B4 over it, FUN_1403c7520 copies it into the hit's record and FUN_1402d9660 takes it as p10:
 * x1.125 (live DSR, trapc.py: the Crescent Axe R1's a30 3000 window 40-42 / 60 s set the byte on its window frames
 * 2-4 and its hit on frame 2 took x1.125; the Battle Axe R2's hit one frame before its byte rose took none; the
 * Club R1 / Battle Axe 2H R2 hits inside theirs x1.125 whatever part or hit shape (hilt) met the hollow) */
static int core_on(const Player *p, float ts) { return tae_on_at(&p->ev, WHIFF_FLAG, ts); }

int combat_hit_active;

static int synced;  /* the player's HP both sides agreed on last (combat_player_frame) */

/* The rows of a rest, in DSR's order (live) */
void combat_player_rest(void)
{
    static const unsigned char rows[] = {100, 101, 105, 106, 107, 108, 109};
    for (unsigned i = 0; i < sizeof rows; i++)
        sp_put(&player_chr, rows[i], &player_chr);
}

#define FX_CURSED 70       /* + how many: what each curse leaves on whom it killed, maximum HP x 0.5 until it is cured */
#define FLAG_DIES 12       /* the animation's moment of death: a curse's kills there, 3.167 s in */
enum { ST_CURSED = 117, ST_CURSED_2 = 136 };  /* the curse has got through (an enemy's, an attack's) */
enum { ST_KEEP = 69, ST_SACRIFICE = 159, ST_SACRIFICE_RARE = 160 };
enum { RING_SACRIFICE = 126, RING_SACRIFICE_RARE = 127 };
static struct { char over, kept, cursed; float t; } death;

static void ring_break(int ring)
{
    for (int k = EQ_RING1; k <= EQ_RING2; k++)
        if (equip_item(k) == (ITEM_ACCESSORY | (u32)ring)) {
            const int i = equip_entry(k);
            equip_set(k, -1);
            inv_take(i, 1);
            return;
        }
}

/* The death is over, just before the respawn: what keeps it from costing anything (FUN_140402760; from a curse only the
 * Rare Ring of Sacrifice does), the ring that did breaks. Once a death */
int combat_player_death(void)
{
    CombatChr *c = &player_chr;
    if (death.over)
        return 0;
    death.cursed = sp_state(c, ST_CURSED) || sp_state(c, ST_CURSED_2);
    const int own = !death.cursed && sp_state(c, ST_KEEP), ring = !own && !death.cursed && sp_state(c, ST_SACRIFICE),
              rare = !own && !ring && sp_state(c, ST_SACRIFICE_RARE);
    death.over = 1, death.kept = own || ring || rare, death.t = 0;
    if (ring || rare)
        ring_break(ring ? RING_SACRIFICE : RING_SACRIFICE_RARE);
    chrstat_effects(c);
    return 1;
}

int combat_death_kept(void) { return death.kept; }

float combat_death_time(void) { return death.over ? death.t : -1; }

void combat_player_respawn(struct Player *p)
{
    CombatChr *c = &player_chr;
    const int n = sp_curses(c);
    sp_off_unsaved(c);
    chrstat_effects(c);  /* (what is worn stays on) */
    if (death.cursed && !death.kept)
        sp_put(c, FX_CURSED + (n < 4 ? n + 1 : 4), c);
    memset(&death, 0, sizeof death);
    combat_player_rest();
    sp_born(c);
    c->dead = 0;
    p->hp = synced = c->hp, p->hp_max = c->hp_max;
}

void combat_player_load(void)
{
    CombatChr *c = &player_chr;
    const int hp = c->hp;
    sp_off_unsaved(c);
    chrstat_effects(c);  /* (what is worn stays on) */
    sp_born(c);          /* its maximum HP counts at once: HP is not cut to the one without it */
    c->hp = hp < c->hp_max ? hp : c->hp_max;
}

static int began;  /* the loaded save's effects are on */

void combat_player_loaded(void)
{
    sp_clear(&player_chr);
    memset(&death, 0, sizeof death);
    began = 0;
}

/* The effects an animation holds on the player while it plays (TAE 66, 67: FX_ON - row windows) or puts on once (TAE
 * 302, 401: FX_ONCE - row), and its killing */
static void anim_effects(const TaeTrack *k)
{
    for (int i = 0; i < k->n; i++) {
        const int type = k->live[i].type;
        if (type < FX_ONCE && type > FX_ONCE - FX_ONCE_MAX) {
            if (k->live[i].began)
                sp_put(&player_chr, FX_ONCE - type, &player_chr);
        } else if (!k->live[i].on)
            continue;
        else if (type <= FX_ON)
            sp_keep(&player_chr, FX_ON - type);
        else if (type == FLAG_DIES && !death.over) {
            if (player_chr.hp > 0)
                player_chr.hp = -1, player_chr.dead = 1;
            combat_player_death();
        }
    }
}

/* What is worn, what the save kept and what the animations hold on the player: any animation, not the attacks alone */
static void player_effects(Player *p)
{
    chrstat_effects(&player_chr);  /* on or off with what is worn; the totals once more when the list changed */
    if (!began) {
        const int hp = p->hp;
        began = 1;
        sp_resume(&player_chr, prog.fx);
        sp_born(&player_chr);
        if (hp > 0 && hp < player_chr.hp && prog.hp > 0)  /* (loaded: as saved) */
            player_chr.hp = hp;
    }
    if (playing_anim(p))  /* (p->anim stays after an action that was cut) */
        anim_effects(&p->ev);
    if (p->ovl_anim >= 0)
        anim_effects(&p->ovl_ev);
    tae_seen(&p->ev), tae_seen(&p->ovl_ev);
}

/* the guard an animation of the player holds now: its ChrActionFlag 3's BehaviorJudgeID (430 a raised shield, 600 a
 * parry's), -1 none. A reaction or another action takes the arms too: with L1 still held a blow on a broken guard is an
 * open one, x1.4 (live DSR). A quick turn is a clip under the upper body's and leaves the guard up */
static int arms_taken(const Player *p) { return esd_action(p) && !IS_QTURN(p->anim); }

static int guard_judge(const Player *p)
{
    const TaeTrack *k[2] = {playing_anim(p) ? &p->ev : 0, p->ovl_anim >= 0 && !arms_taken(p) ? &p->ovl_ev : 0};
    for (int i = 0; i < 2; i++)
        for (int n = 0; k[i] && n < k[i]->n; n++)
            if (k[i]->live[n].on && k[i]->live[n].type <= GUARD_J && k[i]->live[n].type > GUARD_J - 1000)
                return GUARD_J - k[i]->live[n].type;
    return -1;
}

/* what the player's animation lets through of a push as it starts (combat_knock_step): the guard's flinch is on the
 * upper-body layer */
float combat_player_knock_share(const Player *p)
{
    const int id[2] = {playing_anim(p) ? p->anim : -1, p->ovl_anim >= 0 && !arms_taken(p) ? p->ovl_anim : -1};
    for (int i = 0; i < 2; i++)
        for (int n = 0; id[i] >= 0 && n < anims[id[i]].nwin; n++) {
            const int type = anims[id[i]].win[n].type;
            if (type <= KNOCK_PCT && type >= KNOCK_PCT - 100)
                return (KNOCK_PCT - type) / 100.0f;
        }
    return 1;
}

int combat_player_frame(Player *p, int anim, float t, float dt)
{
    static int play = 0, last_anim = -1;
    static unsigned last_serial;
    static float last_t;
    chrstat_humanity();  /* (humanity moved since the ratings: the chaos weapons follow it) */
    /* hurtbox: Warrior capsule (COL_PLAYER_R / H; NpcParam row of the player not decoded) */
    player_chr.pos[0] = p->pos.x, player_chr.pos[1] = p->pos.y, player_chr.pos[2] = p->pos.z;
    player_chr.yaw = p->yaw;
    player_chr.radius = 0.4f, player_chr.height = 1.5f;
    player_chr.reach = 1.0f, player_chr.top = 2.0f;  /* (combat_cast's broad phase around the bodies, any pose) */
    player_chr.first_part = player_first_part;
    player_chr.team = TEAM_PLAYER;
    /* HP: merge both sides since the last sync - the player side (fall damage, respawn, estus) changed p->hp, combat
     * (enemy sweeps, which run after this) changed player_chr.hp */
    static int first = 1;
    if (first)
        synced = player_chr.hp = p->hp, first = 0;
    int hp = p->hp + (player_chr.hp - synced);
    if (test_god && hp < p->hp_max)
        hp = p->hp_max;  /* test script "option god": routes with enemies on that the walker cannot fight */
    if (hp <= 0 && (p->hp > 0 || player_chr.hp != synced))
        hp = -1;  /* dead: the ESD death branches test f1000() < 0 */
    p->hp = player_chr.hp = synced = hp;
    player_chr.hp_max = p->hp_max, player_chr.fx.hp_base = p->hp_own;
    if (hp > 0)
        player_chr.dead = 0, death.over = 0;  /* respawned */
    else if (hp < 0)
        player_chr.dead = 1;  /* (by a fall or an event too: no effect gives a dead one HP) */
    player_chr.invincible = p->invincible;
    const int judge = guard_judge(p);
    if (chr_stats.valid) {  /* armour + stats (chrstat.c); no absorption in DS1's armour */
        const ChrOwn *own = &chr_stats.own;
        player_chr.def_phys = own->def[EL_PHYS];
        for (int e = 0; e < 3; e++)
            player_chr.def_el[e] = own->def[1 + e], player_chr.def_typed[e] = own->def_typed[1 + e];
        player_chr.has_typed = 1;
        player_chr.poise_max = own->poise;
        for (int g = 0; g < SPG_COUNT; g++)
            player_chr.fx.resist[g] = (int)chr_stats.resist[g];
        const int gh = chr_two_hand ? HAND_R : HAND_L;
        const ItemWeapon *shield = hand_weapon(gh);
        for (int g = 0; g < SPG_COUNT; g++)
            player_chr.guard_res[g] = shield ? shield->guard_res[g] : 0;
        /* how good a guard the animation's is: its judge's row for that weapon (a parry's: half the cut, no repelling) */
        const AtkRow *gr = judge >= 0 ? variation_atk(player_weapon_variation(gh), judge) : 0;
        player_chr.guard_repel = shield && gr ? shield->guard_repel * gr->guard_break / 100.0f : 0;
        /* guard with the left-hand weapon (the guard states play the left hand's guardmotionCategory, f278(0)) */
        for (int e = 0; e < 4; e++)
            player_chr.guard_cut[e] = chr_stats.guard_cut[HAND_L][e] * (gr ? 1 + gr->guard_rate / 100.0f : 1);
        player_chr.guard_stab = chr_stats.guard_stab[HAND_L];
        player_chr.guard_level = chr_stats.guard_level[HAND_L];
    }
    player_chr.guarding = judge >= 0;
    player_chr.staggered = (playing_anim(p) && tae_on(&p->ev, FLAG_STAGGERED)) ||
                           (p->ovl_anim >= 0 && tae_on(&p->ovl_ev, FLAG_STAGGERED));
    player_chr.bounced = player_chr.parried = 0;  /* (seen by the same ESD step) */
    player_chr.knock_row = 1;
    player_chr.stamina = &p->stamina;  /* a guarded hit takes its stamina cost at once (combat_apply) */
    player_chr.new_hit = 0;  /* the ESD (in player_update, before this) has seen last frame's hit */
    combat_register(&player_chr);
    for (; player_chr.guarded > 0; player_chr.guarded--)
        chrstat_hit_wear(chr_two_hand ? HAND_R : HAND_L);
    for (; player_chr.blows > 0; player_chr.blows--)
        chrstat_hit_wear(-1);
    if (death.over)
        death.t += dt;
    player_effects(p);
    combat_update(dt);

    int hits = 0;
    combat_hit_active = 0;
    const float prev_t = anim == last_anim ? last_t : -1;
    /* a new play of an anim (start_anim's count; a whiff's swap to the +40 entry is the same play, its windows spent): its
     * windows hit again */
    if (p->anim_serial != last_serial || t < last_t)
        play++;
    last_anim = anim, last_t = t, last_serial = p->anim_serial;
    /* the weapon the attack is made with: the playing anim's hand (its weaponSel) and the weapon it held as the anim
     * started (anim_set_hand), its model's dummies at that hand's attach point, the hand's attack rating and poise
     * damage */
    const int hand = p->anim_hand;
    const WeaponAttach *at = weapres_attach(p->hold_style, hand);
    const int model = p->anim_model;
    /* the playing attack's AttackBehavior / weapon PCBehavior windows (its TAE: export_player.py ATK_J - judge), each
     * the judge's AtkParam_Pc row for that weapon's variation */
    const AnimData *an = anim >= 0 && anim < anim_count ? &anim_tab[anim] : 0;
    const int clip = an ? an->id : -1;
    player_torso_frame(p, an, dt);
    /* the hits from the drawn body (bones_world): its foot placement offset is player_draw_drop, last frame's (the drawn
     * pose runs after the simulation). Live DSR (2026-12-13, trapc.py, the Burg's upper street): the Crescent Axe R1's
     * shapes 6.4 cm under the capsule's, its drawn body on the h* ground (9.42, l* 9.484); with the feet on h* (the
     * Lab's LAB_FEET_H) the port's shapes came within 0.4-1.1 cm of DSR's. The port's feet read l* (char-23): over 240
     * standing spots of the Burg its drop is 3.0 cm from h*'s on average, the capsule's 8.1 cm */
    for (int w = 0; an && w < an->nwin; w++) {
        const Window *aw = &an->win[w];
        if (aw->type > ATK_J || aw->type <= ATK_J - JUDGE_MAX)
            continue;
        /* (live DSR's hit tests: the Longsword's, the Scimitar's, the Hand Axe's and the Club's R1, 8 frames long, at frames
         * 0 to 8; the Whip's reaches its furthest on the last) */
        /* (a 30 Hz frame's first 60 Hz frame, half way, is tested too when it falls in the window, the window ended by
         * now or not: a two-frame window 40-42 / 60 has its 41 / 60 test) */
        const float tm = prev_t >= 0 && t - prev_t > 1.5f / 60 ? (prev_t + t) * 0.5f : -1;
        const int now_in = tae_in(aw->start, aw->end, t), mid_in = tm >= 0 && tae_in(aw->start, aw->end, tm);
        if (!now_in && !mid_in)
            continue;
        const AtkRow *ar = variation_atk(p->anim_var, ATK_J - aw->type);
        if (!ar)
            continue;
        /* one id per window of this play (enemy windows: enemy.c, under 0x4000000; throws 0x7E000000 up) */
        const int window = 0x40000000 | (play & 0x3FFF) << 10 | (w & 0x3FF);
        const float dur = weapon_dur_factor(p, hand);  /* worn (<= 30 %) x0.7, broken x0.5 */
        CombatAttack atk = {TEAM_PLAYER, ar->id, (chr_stats.valid ? chr_stats.ar[hand][EL_PHYS] : combat_player_ar()) * dur,
                            ar->phys_corr / 100.0f,
                            (chr_stats.valid ? chr_stats.poise_dmg[hand] : WEP_POISE_DMG) * ar->sa_corr / 100.0f,
                            ar->dmg_level, {p->pos.x, p->pos.y, p->pos.z}, window};
        atk.attr = ar->attr;
        atk.knock = ar->knock;
        if (chr_stats.valid)
            for (int e = 0; e < 3; e++)
                atk.el[e] = chr_stats.ar[hand][1 + e] * dur;
        atk.src = &player_chr;
        for (int k = 0; k < 5; k++)
            atk.fx[k] = ar->sp[k];
        const ItemWeapon *held = hand_weapon(hand);
        for (int k = 0; held && ar->src == 0 && k < 2; k++)  /* (the kick's foot carries none of the weapon's) */
            atk.fx[5 + k] = held->hit_fx[k];
        atk.stam_dmg = held ? held->atk_stam * ar->stam_corr / 100.0f : 0;
        combat_attack_fx(&player_chr, combat_behavior_category(p->anim_var, ATK_J - aw->type), &atk);
        atk.el_rate[0] = ar->mag_corr / 100.0f, atk.el_rate[1] = ar->fire_corr / 100.0f;
        atk.el_rate[2] = ar->thun_corr / 100.0f;
        atk.repel = held && !chr_stats.wep[hand][chr_hand_slot[hand] & 1].unfit[chr_two_hand != 0] ?
                    held->atk_repel * ar->guard_atk / 100.0f : 0;
        for (int k = 0; k < an->nwin; k++)  /* (the parry's event is an attack of the shield's as well) */
            atk.parry |= an->win[k].type == PARRY_AT && an->win[k].start == aw->start;
        /* DSR's hit test (FUN_1403c8dd0 -> FUN_1403c6850, one call per hit shape per 60 Hz frame): each shape (AtkParam
         * hitSourceType 0: the weapon model's dummy polys at its attach point, 1: the body's, the kick's foot) is cast
         * with this frame's orientation from last frame's position (its window's first frame: no cast) against the
         * characters' hit capsules, and the first contact hits (once per window per character), x1.125 when it lands
         * in the attack's core (core_on, combat_cast). The shapes are tested in AtkParam order on the window's even
         * frames and reversed on its odd ones (live DSR, FUN_1403c6850's calls: blade / hilt / blade ... from the
         * window's first frame; the Scimitar R1's hilt sphere met the head first on window frame 3, the Club R1's blade
         * on frame 2). A 30 Hz frame tests its two 60 Hz frames, the first at the pose half way */
        float subs[2];
        int nsub = 0;
        if (mid_in)
            subs[nsub++] = tm;
        if (now_in)
            subs[nsub++] = t;
        float ends[2][4][2][3];  /* [last / now][shape][a / b] */
        int have[2] = {0, 0};
        float tl = nsub == 2 ? prev_t : prev_t;
        if (prev_t >= 0 && tl + 1e-4f >= aw->start && tl < t) {
            bones_world(p, clip, tl, ar->src == 1 ? SK_BONES - 1 : at->bone);
            weapon_world(model, at, an->key, tl);
            for (int h = 0; h < ar->nhit && h < 4; h++)
                have[0] |= hit_ends(ar, h, model, ends[0][h][0], ends[0][h][1]) << h;
        }
        for (int s = 0; s < nsub; s++) {
            const float ts = subs[s];
            bones_world(p, clip, ts, ar->src == 1 ? SK_BONES - 1 : at->bone);
            weapon_world(model, at, an->key, ts);
            have[1] = 0;
            for (int h = 0; h < ar->nhit && h < 4; h++)
                have[1] |= hit_ends(ar, h, model, ends[1][h][0], ends[1][h][1]) << h;
            int k = (int)floorf((ts - aw->start) * 60.0f + 1e-3f);
            k = k < 0 ? 0 : k;  /* (a time a hair under the start, inside the 1e-4 s the window opens by: its frame 0) */
#ifdef LAB
            if (getenv("LAB_BODIES"))
                printf("window %.4f-%.4f anim %d frame %d t %.4f player %.3f %.3f %.3f yaw %.4f torso %.4f %.4f drop %.4f shape %.4f %.4f %.4f\n", aw->start, aw->end, clip, k, ts, p->pos.x, p->pos.y, p->pos.z, p->yaw, p->torso[0], p->torso[1], player_draw_drop(), ends[1][0][0][0], ends[1][0][0][1], ends[1][0][0][2]);
#endif
            for (int o = 0; o < ar->nhit && o < 4; o++) {
                const int h = k & 1 ? ar->nhit - 1 - o : o;
                if (!(have[1] >> h & 1))
                    continue;
                atk.hit_type = ar->hit[h].type;
                atk.wframe = k, atk.cast = have[0] >> h & 1;
                atk.core = core_on(p, ts);
                if (h == 0)
                    memcpy(combat_hit_a, ends[1][h][0], 12), memcpy(combat_hit_b, ends[1][h][1], 12), combat_hit_active = 1;
                int n = combat_cast(ends[0][h][0], ends[0][h][1], have[0] >> h & 1, ends[1][h][0], ends[1][h][1],
                                    ar->hit[h].r, &atk);
                hits += n;
                for (int k = 0; k < n && ar->src != 1; k++)  /* (not a kick: ASSUMED) */
                    chrstat_hit_wear(hand);
                if (n && ar->hit_stop > p->hitstop)  /* AtkParam hitStopTime: the swing stops for a moment on contact */
                    p->hitstop = ar->hit_stop;
            }
            memcpy(ends[0], ends[1], sizeof ends[1]);
            have[0] = have[1];
        }
    }
    /* the BulletBehaviors (export_player.py BULLET_J - judge, BULLET_D - its dummy poly at the same start): once, at the
     * window's start, the judge's BehaviorParam_PC row (refType 1) names the Bullet row it launches from that dummy
     * of the body (c0000's), along the facing. A row with mp spends that much of the weapon's durability and launches
     * nothing at 0 (live DSR, the Drake Sword: 360 -> 330 at a58 4300's 1.233 s event, 31 -> 1, 30 -> 0, 1 -> 0 each
     * with the shockwave; the event handler FUN_140341670 skips the spawn when vt+0x3D0 < 1) */
    for (int i = 0; an && i < p->ev.n; i++) {
        const Window *bw = &an->win[p->ev.live[i].ev];
        if (!p->ev.live[i].began || bw->type > BULLET_J || bw->type <= BULLET_J - JUDGE_MAX)
            continue;
        const int judge = BULLET_J - bw->type;
        /* a bow / crossbow shoots by its usable ammo's variation (FUN_140341670 / FUN_1403597C0: the ammo's
         * behaviorVariationId + the judge, 300 right / two-handed, 400 left), none without (f245 keeps the shot from
         * starting) */
        const int bow = bow_hand(hand), var = bow ? bow_shot_variation(p, hand) : p->anim_var;
        if (var < 0)
            continue;
        int type, id = combat_behavior_ref(var, judge, &type), dummy = -1;
        for (int k = 0; k < an->nwin; k++)
            if (an->win[k].type <= BULLET_D && an->win[k].type > BULLET_D - DUMMY_MAX && an->win[k].start == bw->start)
                dummy = BULLET_D - an->win[k].type;
        const BodyDummy *bd = dummy >= 0 ? body_dummy(dummy) : 0;
        if (type != 1 || !bd)
            continue;
        const int mp = combat_behavior_mp(var, judge);
        if (mp > 0) {
            if (weapon_durability(p, hand) < 1)
                continue;
            weapon_wear(p, hand, mp);
        }
        float pos[3], aim[3];
        fade_in = p->fade_anim >= 0 && p->fade_anim < anim_count && anim_tab[p->fade_anim].id >= 0 && p->pose_blend > 0 &&
                  t < p->pose_blend;
        bones_world(p, clip, t, SK_BONES - 1);
        fade_in = 0;
        m34_apply(bd->bone < 0 ? &place : &world[bd->bone], bd->p, pos);
        BulletOwner o = {.team = TEAM_PLAYER, .poise_dmg = chr_stats.valid ? chr_stats.poise_dmg[hand] : WEP_POISE_DMG,
                         .variation = var, .src = &player_chr, .pos = player_chr.pos, .ammo = bow};
        const int as = bow ? bow_ammo_slot(p, hand) - EQ_ARROW : -1;
        for (int e = 0; e < 4; e++)
            o.ar[e] = chr_stats.valid ? chr_stats.ar[hand][e] : e ? 0 : combat_player_ar();
        /* a shot: (the bow + the ammunition) x the bow's scaling, the saWeaponDamage the ammunition's (live DSR,
         * 2026-12-31: 100 more on either did the same; five shots within a point of it; a crossbow, no scaling: the sum) */
        if (as >= 0 && as < 4 && chr_stats.valid)
            chrstat_fired_ar(chr_stats.wep[hand][chr_hand_slot[hand] & 1].id, equip_item(EQ_ARROW + as), o.ar);
        if (as >= 0 && as < 4 && chr_stats.valid)
            o.poise_dmg = chr_stats.ammo_poise[as];
        const ItemWeapon *shaft = as >= 0 && as < 4 ? item_weapon(equip_item(EQ_ARROW + as)) : 0;
        const ItemWeapon *force = shaft ? shaft : hand_weapon(hand);  /* (live DSR: the arrow's alone, not the bow's too) */
        if (force)
            o.stam = force->atk_stam, o.repel = force->atk_repel;
        for (int k = 0; shaft && k < 2; k++)  /* (the Poison Arrow) */
            o.fx[k] = shaft->hit_fx[k];
        for (int e = 0; e < 4; e++)  /* the launching weapon's durability factor (ASSUMED: on the whole shot) */
            o.ar[e] *= weapon_dur_factor(p, hand);
        CombatAttack shot = {.phys = o.ar[0], .el = {o.ar[1], o.ar[2], o.ar[3]}, .stam_dmg = o.stam};
        combat_attack_fx(&player_chr, combat_behavior_category(var, judge), &shot);
        o.stam = shot.stam_dmg;
        o.ar[0] = shot.phys, memcpy(o.ar + 1, shot.el, sizeof shot.el), memcpy(o.dmg_rate, shot.dmg_rate, sizeof o.dmg_rate);
        if (bow) {
            const ItemWeapon *bw_ = hand_weapon(hand);
            o.dist_rate = (bw_ && bw_->bow_dist > -100 ? bw_->bow_dist : 0) + (int)sp_sum(&player_chr, SPF_bowDistRate);
        }
        /* the direction: along the facing, pitched by the torso aim (live DSR, free shots: the arrow's pitch is the
         * camera's, -0.4 / +33.6 / -34.7 deg for 0 / +34.1 / -34.1, the bolts' too; DSR flies the dummy poly's matrix,
         * FUN_140324860, which the torso turns); locked on, toward the target within the row's lockShootLimitAng; in
         * the bow's aim mode with its camera fully in, along the view's centre (FUN_140324860's camera branch) */
        float yaw = p->yaw, pitch = p->torso[0] + p->torso[1], view[3];
        const int aiming = bow && p->aim && cam_aim_view(view);
        if (aiming)
            yaw = atan2f(view[0], view[2]), pitch = asinf(view[1] > 1 ? 1 : view[1] < -1 ? -1 : view[1]);
        const int locked = !aiming && p->lock && combat_lock_point((const CombatChr *)p->lock, p->lock_pt, aim);
        const int got = bullet_launch(&o, id, pos, yaw, pitch, locked ? aim : 0);
        if (!got && mp > 0)
            weapon_wear(p, hand, -mp);  /* (no bullet left, the pool full: the durability spent at the event back) */
        if (got && bow)
            bow_shot_taken(p, hand);
    }
    bullet_update(dt);
    trail_tick(dt);  /* the weapon trail (trail.c): base and tip each frame of a SpawnFFX_Blade window */
    for (int w = 0; an && w < an->nwin; w++) {  /* (TRAIL_B - base and TRAIL_T - tip: two windows, the same time) */
        const Window *tb = &an->win[w];
        if (tb->type > TRAIL_B || tb->type <= TRAIL_B - DUMMY_MAX || !tae_in(tb->start, tb->end, t))
            continue;
        const Window *tt = 0;
        for (int k = 0; k < an->nwin && !tt; k++)
            if (an->win[k].type <= TRAIL_T && an->win[k].type > TRAIL_T - DUMMY_MAX && an->win[k].start == tb->start)
                tt = &an->win[k];
        float a[3], c[3];
        bones_world(p, clip, t, at->bone);
        weapon_world(model, at, an->key, t);
        if (!tt || !weapon_point(model, TRAIL_B - tb->type, a) || !weapon_point(model, TRAIL_T - tt->type, c))
            continue;
        trail_sample(a, c);
        break;
    }
    /* the whiff: an attack whose ChrActionFlag 42 window closes with nothing hit goes on as its entry + 40 from the same
     * time, a longer recovery (live DSR, skel/hammerhit.py: the Club's R1 a33 3000 -> 3040 at 0.80 s on every swing
     * that met nothing, 3000 kept on every hit of a hollow and ended at 2.20 s against 3040's 2.70 s; the axe's R2,
     * the halberd's R1 / R2 the same). DSR swaps 0-2 frames after the window's end (7 takes): WHIFF_LAG, ASSUMED. Its
     * pose goes on unbroken (the two clips agree there: the drawn skeleton within 0.2 cm across the swap) */
    static unsigned act_serial;
    static int act_hit;
    if (p->anim_serial != act_serial)
        act_serial = p->anim_serial, act_hit = 0;
    if (hits)
        act_hit = 1;
    for (int w = 0; an && !act_hit && anim == p->anim && prev_t >= 0 && w < an->nwin; w++) {
        const float at = an->win[w].end + WHIFF_LAG;
        if (an->win[w].type != WHIFF_FLAG || prev_t >= at || t < at)
            continue;
        const int x = anim_key(an->key + WHIFF);
        if (x >= 0 && anim_tab[x].id >= 0 && model_anim(anim_tab[x].id) >= 0)
            player_whiff(p, x);
        break;
    }
    p->hp = synced = player_chr.hp, p->hp_max = player_chr.hp_max;
    SpList *fx = &player_chr.fx;  /* (what its ticks gave: soul items, Humanity) */
    if (fx->souls || fx->humanity)
        progress_add_souls(fx->souls), progress_add_humanity(fx->humanity), progress_touch();
    if (fx->clears)
        bonfire_forfeit();
    if (fx->home)
        bonfire_homeward();
    if (fx->acid || fx->powder || fx->miracle)
        chrstat_durability(fx->acid, fx->powder, fx->miracle);
    fx->souls = fx->humanity = fx->clears = fx->home = fx->acid = fx->powder = fx->miracle = 0;
    return hits;
}

CombatChr *combat_player(void) { return &player_chr; }

void combat_dummy_place(const float pos[3], float yaw)
{
    memset(&combat_dummy, 0, sizeof combat_dummy);
    memcpy(combat_dummy.pos, pos, 12);
    combat_dummy.yaw = yaw;
    combat_dummy.radius = DUMMY_RADIUS, combat_dummy.height = DUMMY_HEIGHT;
    combat_dummy.team = TEAM_DUMMY;
    combat_dummy.hp = combat_dummy.hp_max = DUMMY_HP;
    combat_dummy.def_phys = DUMMY_DEF_PHYS;
    combat_dummy.poise_max = DUMMY_POISE;
    combat_register(&combat_dummy);
}
