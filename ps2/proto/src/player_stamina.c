/* The player's stamina: its maximum by END, the setter, and the per-frame drain and regen (the TAE 225 regen
 * windows, the dash drain and its lockout). */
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

/* SetSPRegenRatePercent (TAE 225, written to ctx+0x9C by FUN_14033fd90) windows are exported as type -2 - percent;
 * 100% when none is active (assumed: the per-frame reset was not located) or for anim -1 (idle, not exported) */
static float regen_rate(int anim, float t)
{
    if (anim < 0)
        return 1.0f;
    const AnimData *a = &anims[anim];
    for (int i = 0; i < a->nwin; i++)
        if (a->win[i].type <= -2 && a->win[i].type > EZ_MESSAGE && t >= a->win[i].start && t < a->win[i].end)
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

/* Per-frame stamina, after FUN_14031fca0: dash ticks and the lockout timer, else regen scaled by the playing
 * animation's TAE 225 percent, integer part applied and the fraction carried */
void stamina_tick(Player *p, int anim, float t, float dt)
{
    int dashing = p->state == ST_MOVE && p->loco == ANIM_DASH;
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
    float acc = STAMINA_REGEN * regen_rate(anim, t) * dt + p->regen_acc;
    int n = (int)acc;
    p->regen_acc = acc - n;
    set_stamina(p, p->stamina + n);
}
