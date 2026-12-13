/* SpEffects of the weapon specials: see speffect.h */
#include <stdio.h>
#include <string.h>
#include "speffect.h"
#include "combat_data.h"
#include "testscript.h"

const SpRow *combat_sp_row(int variation, int id);  /* combat.c */

#define SP_ON 32  /* effects on at once, every character together */
#define SP_TGT_SELF 1
#define SP_TGT_FRIEND 2
#define SP_TGT_ENEMY 4

typedef struct {
    CombatChr *c;
    SpRow row;     /* a copy: the variation's entry may go while it runs */
    float left;    /* s; < 0 for good (effectEndurance -1) */
} SpOn;

static SpOn on[SP_ON];

int sp_apply(CombatChr *c, int variation, int id, int rel)
{
    const SpRow *r = c && id > 0 ? combat_sp_row(variation, id) : 0;
    static const int bit[3] = {SP_TGT_SELF, SP_TGT_FRIEND, SP_TGT_ENEMY};
    if (!r || !(r->targets & bit[rel]))
        return 0;
    SpOn *s = 0;
    for (int i = 0; i < SP_ON && !s; i++)
        if (on[i].c == c && on[i].row.id == id)
            s = &on[i];  /* on already: its time starts again */
    for (int i = 0; i < SP_ON && !s; i++)
        if (!on[i].c)
            s = &on[i];
    if (!s)
        return 0;
    if (test_active() && s->c != c)
        printf("speffect: %d on %p (%s)\n", id, (void *)c, rel == SP_SELF ? "self" : rel == SP_FRIEND ? "friend" : "enemy");
    s->c = c, s->row = *r, s->left = r->time;
    return 1;
}

void sp_update(float dt)
{
    for (int i = 0; i < SP_ON; i++)
        if (on[i].c && on[i].left >= 0 && (on[i].left -= dt) <= 0) {
            if (test_active())
                printf("speffect: %d off %p\n", on[i].row.id, (void *)on[i].c);
            on[i].c = 0;
        }
}

void sp_clear(CombatChr *c)
{
    for (int i = 0; i < SP_ON; i++)
        if (!c || on[i].c == c)
            on[i].c = 0;
}

float sp_atk_rate(const CombatChr *c, int el)
{
    float r = 1;
    for (int i = 0; i < SP_ON; i++)
        if (on[i].c == c && el >= 0 && el < 4)
            r *= on[i].row.atk_rate[el];
    return r;
}

/* dmgLv_S .. dmgLv_Breath (paramdef SP_EFFECT_PARAM_ST: the type damage level n is replaced by; 0 keeps it) */
int sp_dmg_level(const CombatChr *c, int level)
{
    for (int i = 0; i < SP_ON; i++)
        if (on[i].c == c && level > 0 && level < 12 && on[i].row.dmg_lv[level] > 0)
            return on[i].row.dmg_lv[level];
    return level;
}

int sp_state(const CombatChr *c, int state)
{
    for (int i = 0; i < SP_ON; i++)
        if (on[i].c == c && on[i].row.state == state)
            return 1;
    return 0;
}

int sp_flick(const CombatChr *c)
{
    for (int i = 0; i < SP_ON; i++)
        if (on[i].c == c && on[i].row.flick > 0)
            return on[i].row.flick;
    return 0;
}

int sp_active(const CombatChr *c, int id)
{
    for (int i = 0; i < SP_ON; i++)
        if (on[i].c == c && on[i].row.id == id)
            return 1;
    return 0;
}
