/* The player's drawn pose: the playing anim crossfaded from the last one, the upper-body (guard) layer over it, and
 * the anim's TAE sound events (player_draw). */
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

/* Crossfade length when the playing animation changes; the ESD's c1_3 blend argument is 0.1-0.2 s */
#define BLEND_TIME 0.15f

void player_draw(const Player *p)
{
    static BoneLocal cur[MAX_BONES], from[MAX_BONES], target[MAX_BONES];
    static int last_anim = -2;
    static float blend = 1;
    int anim, loop;
    float t;
    switch (p->state) {
    case ST_MOVE: anim = model_anim(anims[p->loco].id), t = p->loco_t, loop = 1; break;
    case ST_ATTACK:
    case ST_ROLL:
    case ST_JUMP:
    case ST_LAND:
    case ST_FALL:
    case ST_DEAD: anim = model_anim(anims[p->anim].id), t = p->t, loop = anims[p->anim].loop; break;
    default: anim = model_anim(0), t = p->idle_t, loop = 1;
    }
    {  /* the playing anim's TAE sound events (footsteps, swings, armor, voice: src/sound.c) */
        int key = p->state == ST_MOVE ? anims[p->loco].key : p->state == ST_IDLE ? 0 : anims[p->anim].key;
        float len = anim >= 0 ? model_anim_length(anim) : 0, st = loop && len > 0 ? fmodf(t, len) : t;
        snd_anim(SND_OWNER_PLAYER, 0, key, st, (const float *)&p->pos);  /* V3 as float[3] */
    }
    if (anim != last_anim) {
        if (last_anim != -2)
            memcpy(from, cur, sizeof cur);
        blend = last_anim == -2 ? 1 : 0;
        last_anim = anim;
    }
    model_sample(anim, t, loop, target);
    blend += p->frame_dt / BLEND_TIME;
    if (blend < 1)
        model_blend(from, target, blend, cur);
    else
        memcpy(cur, target, sizeof cur);
    /* upper-body layer (guard poses, ESD layer 4): its pose replaces the Spine bone and every bone below it,
     * faded in / out over the c1_4 blend time of the guard states (0.1 s) */
    static BoneLocal ovl[MAX_BONES], mixed[MAX_BONES];
    static unsigned char upper[MAX_BONES], upper_ok;
    static float ovl_w;
    static int ovl_last = -1;
    if (!upper_ok) {
        for (int i = 0; i < SK_BONES && i < MAX_BONES; i++)
            upper[i] = i == SK_SPINE || (sk_parent[i] >= 0 && upper[(int)sk_parent[i]]);
        upper_ok = 1;
    }
    if (p->ovl_anim >= 0)
        ovl_last = p->ovl_anim;
    ovl_w += (p->ovl_anim >= 0 ? 1 : -1) * p->frame_dt / 0.1f;
    ovl_w = ovl_w < 0 ? 0 : ovl_w > 1 ? 1 : ovl_w;
    if (ovl_w > 0 && ovl_last >= 0 && SK_SPINE >= 0) {
        model_sample(model_anim(anims[ovl_last].id), p->ovl_anim >= 0 ? p->ovl_t : anims[ovl_last].length,
                     anims[ovl_last].loop || p->ovl_loop, ovl);
        model_blend(cur, ovl, ovl_w, mixed);
        for (int i = 0; i < SK_BONES && i < MAX_BONES; i++)
            if (upper[i])
                cur[i] = mixed[i];
    }
    /* the body at its drawn yaw: the facing plus the turn lag (player_loco.c body_turn) */
    const float yaw = player_body_yaw(p);
    /* the player's shadow (shadow.c): the silhouette, drawn from the sun into its target first; else a blob */
    if (shadow_sil_begin(p->pos)) {
        model_draw(cur, p->pos, yaw, 0);
        shadow_sil_end();
    } else
        shadow_add(p->pos, COL_PLAYER_R, 1);
    model_draw(cur, p->pos, yaw, p->invincible);
}
