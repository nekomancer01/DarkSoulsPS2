/* The player's locomotion helpers: root motion of any anim and the movement loops' lengths, the turn rate, and the
 * movement set by equipment load (the walk / run / dash itself runs in player_update). */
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

/* Turn rate: PlayerCtrl vtable+0xC8 FUN_140381fe0 sets TurnAnim+0x3C to 180 deg/s in the walk gait, else 720; the
 * TurnAnim step FUN_14039fcc0 limits the yaw change to rate * dt. Player TAEs have no SetTurnSpeed (224) override. */
#define TURN_WALK (180.0f * PI / 180.0f)
#define TURN_OTHER (720.0f * PI / 180.0f)

/* Root-motion forward/side offset at time t (30 fps samples, linear between them); anim forward is -z */
void root_at(int anim, float t, float *fwd, float *side)
{
    const AnimData *a = &anims[anim];
    float f = t * 30.0f;
    int i = (int)f;
    if (i >= a->nroot - 1) {
        *fwd = -a->root[a->nroot - 1].z;
        *side = -a->root[a->nroot - 1].x;
        return;
    }
    float k = f - i;
    *fwd = -(a->root[i].z + (a->root[i + 1].z - a->root[i].z) * k);
    /* the model is drawn turned by pi (it faces -Z): both root axes flip; side was not, so a00 202 walk left (root
     * x +2.0 m) moved right and the lock-on strafes / side rolls went the wrong way */
    *side = -(a->root[i].x + (a->root[i + 1].x - a->root[i].x) * k);
}

/* Duration of a looping animation (its 30 fps root-motion samples; the TAE length is not the loop length) */
float loop_len(int anim) { return (anims[anim].nroot - 1) / 30.0f; }

void turn_toward(Player *p, float target, float dt)
{
    float d = wrap(target - p->yaw), step = (p->gait == 0 ? TURN_WALK : TURN_OTHER) * dt;
    p->yaw = wrap(p->yaw + (d > step ? step : d < -step ? -step : d));
}

/* Movement set (MoveParam row of f110, TECH_DEBT gameplay-13): by equip load, light <= 25 %, medium <= 50 %, heavy
 * <= 100 %, overloaded above (ASSUMED: DS1's roll thresholds; the exe's ChrCtrl+0x210 selection was not decoded;
 * rows 1 / 6 / 16 are ring variants) */
int move_set(void)
{
    if (!chr_stats.valid || chr_stats.equip_max <= 0)
        return 0;
    float r = chr_stats.equip_weight / chr_stats.equip_max;
    return r <= 0.25f ? 0 : r <= 0.5f ? 1 : r <= 1.0f ? 2 : 3;
}
