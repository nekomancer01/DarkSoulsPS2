/* The character's values as the menus' columns show them (menu_i.h), DS1 rules; formulas marked where assumed */
#include <stdio.h>
#include <string.h>
#include "menu_i.h"
#include "chrstat.h"
#include "combat.h"
#include "combat_data.h"
#include "hud.h"
#include "itempage.h"
#include "player.h"
#include "progress.h"

const ChrStats *menu_with;

/* attunement slots by ATT (DS1: 1 slot at 10, then 12, 14, 16, 19, 23, 28, 34, 41, 50) */
int menu_attune_slots(int att)
{
    static const u8 at[] = {10, 12, 14, 16, 19, 23, 28, 34, 41, 50};
    int n = 0;
    for (unsigned i = 0; i < sizeof at; i++)
        n += att >= at[i];
    return n;
}

int menu_attunement(void)  /* as shown: with the pick list's item */
{
    return menu_attune_slots(prog.stats[ST_ATT]) + (menu_with ? menu_with->ring_slots : chr_stats.ring_slots);
}

static char vbuf[64];
static const char *num(int v) { snprintf(vbuf, sizeof vbuf, "%d", v); return vbuf; }

/* A value of the character columns; over a pick list what it would be with that item, in blue or red (live DSR) */
static const char *value(float now, float then, int less)
{
    if (!menu_with)
        return num((int)now);
    snprintf(vbuf, sizeof vbuf, "%s%d" HUD_S_PLAIN, better((int)then, (int)now, less), (int)then);
    return vbuf;
}
#define WITH (menu_with ? menu_with : &chr_stats)
#define VALUE(f) value(chr_stats.f, WITH->f, 0)

static const char *load_value(float now, float then, int less)
{
    const int t = (int)((menu_with ? then : now) * 10 + 0.5f);
    snprintf(vbuf, sizeof vbuf, "%s%d.%d" HUD_S_PLAIN, menu_with ? better(then, now, less) : "", t / 10, t % 10);
    return vbuf;
}

/* What a <?tag?> of the columns stands for. An element without a tag is known by the label printed on its row, which
 * differs from screen to screen */
enum { V_LEVEL, V_SOULS, V_HUMANITY, V_STAT, V_HP_NOW, V_HP_BOTH, V_HP_MAX, V_STAMINA, V_LOAD, V_LOAD_MAX, V_SLOTS, V_DISCOVERY,
       V_POISE, V_DEF, V_DEF_TYPED, V_DEF_OWN, V_RESIST, V_NAME, V_OATH, V_LOOK, V_WEAPON };
static const struct { const char *tag, *label[3]; u8 what, k; } VALUES[] = {
    {"pcLevel", {"Level"}, V_LEVEL}, {"souls", {"Souls"}, V_SOULS}, {"pcHeroic", {"Humanity"}, V_HUMANITY},
    {"pcVitality", {"Vitality"}, V_STAT, ST_VIT}, {"pcWill", {"Attunement"}, V_STAT, ST_ATT},
    {"pcEndur", {"Endurance"}, V_STAT, ST_END}, {"pcStrength", {"Strength"}, V_STAT, ST_STR},
    {"pcDexter", {"Dexterity"}, V_STAT, ST_DEX}, {"pcDurability", {"Resistance"}, V_STAT, ST_RES},
    {"pcIntellect", {"Intelligence"}, V_STAT, ST_INT}, {"pcForce", {"Faith"}, V_STAT, ST_FAI},
    {"pcHP", {NULL}, V_HP_NOW}, {NULL, {"HP"}, V_HP_BOTH}, {"pcMaxHp", {NULL}, V_HP_MAX},
    {"pcMaxStamina", {"Stamina"}, V_STAMINA}, {"equipWeight", {NULL}, V_LOAD}, {"maxEquipWeight", {NULL}, V_LOAD_MAX},
    {"magicSlotNum", {"Attunement Slots"}, V_SLOTS}, {"pcItemOccur", {"Item Discovery"}, V_DISCOVERY},
    {"defSAToughnessTotal", {"Poise"}, V_POISE},
    {"defPhysicalTotal", {"Physical Def.", "PhysDef", "Physical"}, V_DEF, EL_PHYS},
    {"defMagicTotal", {"Magic DEF", "MagDEF", "Magic"}, V_DEF, EL_MAG},
    {"defFireTotal", {"Flame DEF", "FireDEF", "Fire"}, V_DEF, EL_FIRE},
    {"defThunderboltTotal", {"Lightning DEF", "LitngDEF", "Lightning"}, V_DEF, EL_THUN},
    {"defBluntTotal", {"VS strike", "Strike"}, V_DEF_TYPED, ATK_BLOW},
    {"defCutTotal", {"VS slash", "Slash"}, V_DEF_TYPED, ATK_SLASH},
    {"defStabTotal", {"VS thrust", "Thrust"}, V_DEF_TYPED, ATK_THRUST},
    {"defPhysicalPC", {NULL}, V_DEF_OWN, EL_PHYS}, {"defMagicPC", {NULL}, V_DEF_OWN, EL_MAG},
    {"defFirePC", {NULL}, V_DEF_OWN, EL_FIRE}, {"defThunderboltPC", {NULL}, V_DEF_OWN, EL_THUN},
    {"resistPoisonTotal", {"Poison Resist"}, V_RESIST, 0}, {"resistPlagueTotal", {"Venom Resist", "Toxic Resist"}, V_RESIST, 1},
    {"resistBleedingTotal", {"Bleed Resist"}, V_RESIST, 2}, {"resistCurseTotal", {"Curse Resist"}, V_RESIST, 3},
    {"atckR1", {"R Weapon 1"}, V_WEAPON, 2 * HAND_R}, {"atckR2", {"R Weapon 2"}, V_WEAPON, 2 * HAND_R + 1},
    {"pcName", {NULL}, V_NAME}, {"pcOath", {NULL}, V_OATH}, {"pcGender", {NULL}, V_LOOK, LK_SEX},
    {"pcFeature", {NULL}, V_LOOK, LK_CLASS}, {"pcGift", {NULL}, V_LOOK, LK_GIFT},
    {"pcAppearance", {NULL}, V_LOOK, LK_PHYSIQUE}, {"pcFaceType", {NULL}, V_LOOK, LK_FACE},
    {"pcHairType", {NULL}, V_LOOK, LK_HAIR}, {"pcHairEyeColor", {NULL}, V_LOOK, LK_COLOR},
    {"atckL1", {"L Weapon 1"}, V_WEAPON, 2 * HAND_L}, {"atckL2", {"L Weapon 2"}, V_WEAPON, 2 * HAND_L + 1},
};

static const char *show(int what, int k, const Player *p)
{
    static char both[32];
    const int hp = p && p->hp > 0 ? p->hp : 0;
    switch (what) {
    case V_LEVEL: return num(prog.level);
    case V_SOULS: return num(prog.souls);
    case V_HUMANITY: return num(prog.humanity);
    case V_STAT: return num(prog.stats[k]);
    case V_HP_NOW: return p ? num(hp) : "";
    case V_HP_BOTH: return p ? (snprintf(both, sizeof both, "%d/%s", hp, VALUE(hp_max)), both) : "";
    case V_HP_MAX: return VALUE(hp_max);
    case V_STAMINA: return VALUE(stamina_max);
    case V_LOAD: return load_value(chr_stats.equip_weight, WITH->equip_weight, 1);
    case V_LOAD_MAX: return load_value(chr_stats.equip_max, WITH->equip_max, 0);
    case V_SLOTS: return value(menu_attune_slots(prog.stats[ST_ATT]) + chr_stats.ring_slots, menu_attunement(), 0);
    case V_DISCOVERY: return num(100 + (prog.humanity < 10 ? prog.humanity : 10));  /* ASSUMED (TECH_DEBT menu-4): no rings */
    case V_POISE: return VALUE(poise);
    case V_DEF: return VALUE(def[k]);
    case V_DEF_TYPED: return VALUE(def_typed[k]);
    case V_DEF_OWN: return num((int)chr_stats.def_own[k]);
    case V_RESIST: return VALUE(resist[k]);
    case V_NAME: return prog.name;
    case V_OATH: return "None";  /* (no covenants here) */
    case V_LOOK: return look_name(prog.look, k);
    default: return VALUE(wep[k >> 1][k & 1].shown);  /* V_WEAPON */
    }
}

const char *menu_value(const char *tag, const char *label, const Player *p)
{
    for (unsigned i = 0; i < sizeof VALUES / sizeof VALUES[0]; i++) {
        int is = tag && VALUES[i].tag && !strcmp(tag, VALUES[i].tag);
        for (int j = 0; label && !is && j < 3 && VALUES[i].label[j]; j++)
            is = !strcmp(label, VALUES[i].label[j]);
        if (is)
            return show(VALUES[i].what, VALUES[i].k, p);
    }
    return NULL;
}
