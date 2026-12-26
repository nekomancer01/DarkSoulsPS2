/* The player's stamina: its maximum by END, the setter, the attack's cost at its event, and the per-frame drain and
 * regen (the TAE 225 register, the dash drain and its lockout; notes/MOVEMENT.md, "Stamina"). */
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

/* Stamina is an int (chr+0x3F8); the setter FUN_140322cf0 clamps it to [-50, max] */
#define STAMINA_FLOOR (-50)
/* Player regen: PlayerIns vtable+0x1F0 FUN_14035ed00 = 45.0 (0x141A2BE40) + SpEffect staminaRecoverChangeSpeed
 * (none here), times the TAE 225 percent (ctx+0x9C), applied in FUN_14031fca0 */
#define STAMINA_REGEN 45.0f

/* Dash (FUN_14031fca0 @0x14031FD40): -1 stamina per 0.1 s (0x141A2BC28) and no regen; a tick that leaves stamina
 * <= 0 blocks dashing for 3.0 s (0x141A2BC2C, checked in FUN_140378d00 with stamina >= 1) */
#define DASH_TICK 0.1f
#define DASH_LOCKOUT 3.0f

/* heavy movement set (load > 50 %; the overloaded set too, not measured over 100 %): live DSR regenerates 3/4 as fast
 * (a backstep at 9 loads: 44.9 pt/s at 23 %,
 * 43.7-43.9 at 38-45 %, 33.7-35.2 from 52 to 88 %; where the exe takes it from is not decoded: TECH_DEBT
 * gameplay-28) */
#define REGEN_HEAVY 0.75f

/* SetSPRegenRatePercent (TAE 225, written to ctx+0x9C by FUN_14033fd90) windows are exported as type -2 - percent;
 * 100% when none is active (ASSUMED, TECH_DEBT gameplay-12: the per-frame reset was not located) or for anim -1 (idle,
 * not exported). The window's end counts as inside (live DSR: the register stays 0 for the window's 60 Hz frames + 1,
 * regen_step) */
static float regen_rate(int anim, float t)
{
    if (anim < 0)
        return 1.0f;
    const AnimData *a = &anims[anim];
    for (int i = 0; i < a->nwin; i++)
        if (a->win[i].type <= -2 && a->win[i].type > EZ_MESSAGE && t >= a->win[i].start &&
            t <= a->win[i].end + 1e-4f)
            return (-2 - a->win[i].type) / 100.0f;
    return 1.0f;
}

/* Max stamina from END: FUN_1402dfcd0 = clamp(int(80 + 80 * (END / 40)^1.4 + 0.5), 80, 160) (constants at
 * 0x141A2B58C..98); Warrior END 12 -> 95 */
int stamina_max_for(int end)
{
    int m = (int)(80.0f + 80.0f * powf(end / 40.0f, 1.4f) + 0.5f);
    return m < 80 ? 80 : m > 160 ? 160 : m;
}

/* Stamina setter FUN_140322cf0 */
void set_stamina(Player *p, int v)
{
    p->stamina = v < STAMINA_FLOOR ? STAMINA_FLOOR : v > p->stamina_max ? p->stamina_max : v;
}

void stamina_due_tick(Player *p)
{
    if (!p->stamina_due || p->anim < 0)
        return;
    const AnimData *an = &anims[p->anim];
    for (int w = 0; w < an->nwin && w < 64; w++) {
        const int t = an->win[w].type, common = t <= BEH_C && t > BEH_C - JUDGE_MAX;
        if ((!common && !(t <= BEH_J && t > BEH_J - JUDGE_MAX)) || p->t < an->win[w].start || (p->stamina_paid >> w & 1))
            continue;
        p->stamina_paid |= 1ull << w;
        set_stamina(p, p->stamina - combat_behavior_stamina(common ? -1 : p->anim_var, (common ? BEH_C : BEH_J) - t));
    }
}

/* The TAE 225 regen register (ctx+0x9C), as live DSR keeps it (2026-12-04, frame-exact 60 Hz runs: 680 / 690 / 700 /
 * 710 / a23 3000-3002, every recording): each 60 Hz frame it is written from the playing anim's TAE at the anim time
 * one frame back (an action's first frame keeps the value before it: the register goes to 0 one frame after the action
 * starts), and the stamina update reads the register as the frame before left it. Kept as the percent cut
 * (p->regen_off, 0 = full) so a zeroed Player regenerates. t: the anim's time at the end of this frame */
static float regen_step(Player *p, int anim, float t, float sub)
{
    const float rate = 1 - p->regen_off;  /* the register as the frame before left it */
    if (anim < 0)
        p->regen_off = 0;
    else if (t - DSR_FRAME > -1e-4f)
        p->regen_off = 1 - regen_rate(anim, t - DSR_FRAME);
    return rate * sub;
}

/* Per-frame stamina, after FUN_14031fca0: dash ticks and the lockout timer, else regen scaled by the TAE 225 register
 * (regen_step), integer part applied and the fraction carried. The register runs per 60 Hz step (DSR's frame), so a
 * 30 Hz frame integrates its two DSR frames. t: the anim's time at the end of this frame */
void stamina_tick(Player *p, int anim, float t, float dt)
{
    int steps = (int)(dt / DSR_FRAME + 0.5f);
    if (steps < 1)
        steps = 1;
    const float sub = dt / steps;
    float regen = 0;
    for (int i = 0; i < steps; i++)
        regen += regen_step(p, anim, t - (steps - 1 - i) * sub, sub);
    int dashing = p->state == ST_MOVE && IS_DASH(p->loco);
    if (dashing) {
        p->dash_acc += dt;
        if (p->dash_acc >= DASH_TICK) {
            set_stamina(p, p->stamina - 1);
            p->dash_acc = 0;
            if (p->stamina <= 0)
                p->dash_lock = DASH_LOCKOUT;
        }
    }
    if (p->dash_lock > 0)
        p->dash_lock -= dt;
    if (dashing || (p->ctx_1dc & 8))  /* ctx+0x1DC bit 3 (ESD c1_110) also stops regen */
        return;
    float heavy = move_set() >= 2 ? REGEN_HEAVY : 1;
    float acc = STAMINA_REGEN * heavy * regen + p->regen_acc;
    int n = (int)acc;
    p->regen_acc = acc - n;
    set_stamina(p, p->stamina + n);
}

int player_regen_pct(const Player *p)
{
    return (int)((1 - p->regen_off) * 100 + 0.5f);
}
