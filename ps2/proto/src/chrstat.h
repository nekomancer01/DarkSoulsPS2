/* The player's derived character values from the saved stats (prog.stats, prog.humanity) and equipment (prog.equip):
 * max HP / stamina, equip load, defence per damage type, poise and the attack rating of each hand's weapon. Formulas
 * from DarkSoulsRemastered.exe (chrstat.c). Item numbers come from the worn items' cards (items.h); the values are
 * computed into a snapshot at boot (chrstat_boot) and while a menu is open (menu.c calls chrstat_recalc every frame
 * then: a level-up or an equipment change shows at once). Combat (combat.c), the player (player.c) and the Status screen (menu.c) read the snapshot. */
#ifndef CHRSTAT_H
#define CHRSTAT_H

enum { EL_PHYS, EL_MAG, EL_FIRE, EL_THUN, EL_COUNT };    /* damage elements, AtkParam / EquipParam order */
enum { ATK_NONE = 0, ATK_SLASH = 1, ATK_BLOW = 2, ATK_THRUST = 3, ATK_STANDARD = 4 };  /* AtkParam.atkAttribute */
enum { HAND_R, HAND_L };

typedef struct { unsigned id; float ar[EL_COUNT], ar2h[EL_COUNT], poise_dmg, guard_cut[EL_COUNT]; int types, guard_stab, guard_level, str_req, luck, shown;
    char unfit[2]; }  /* its requirements are not met: in one hand, in both (STR x1.5) */
    ChrWep;
typedef struct { unsigned id; int anim, consume; short fx[5]; } ChrQuick;  /* fx: ITEM_FX_N */

/* What the stats and the worn items' own numbers give, before any SpEffect (combat.c adds what is on the player) */
typedef struct {
    int hp, stamina;
    float load, poise, def[EL_COUNT], def_typed[4];
    int resist[4];              /* the stats' part of the resistances: effects scale it alone */
    float resist_armour[4];
} ChrOwn;

typedef struct ChrStats {
    int valid;                  /* 0 until the first recalc: users fall back to the class start values */
    int hp_max, stamina_max;
    ChrOwn own;
    int ring_slots;             /* the attunement slots effects add */
    float ring_luck;            /* the item discovery effects add (the Covetous Gold Serpent Ring) */
    float equip_weight, equip_max;
    float def[EL_COUNT];        /* total defence: base from stats (graph 102) + armour (x its durability factor) */
    float def_own[EL_COUNT];    /* the part of it without armour (the Status screen's brackets) */
    float def_typed[4];         /* physical defence against ATK_* (index 0 = untyped = def[EL_PHYS]) */
    float poise;                /* armour saDurability sum (x its durability factor) */
    float ar[2][EL_COUNT];      /* attack rating of the active weapon per hand (chr_hand_slot: EQ_WEP_*1 or *2) */
    float poise_dmg[2];         /* EquipParamWeapon.saWeaponDamage per hand */
    int wep_types[2];           /* WT_* bits of each hand's weapon */
    float guard_cut[2][EL_COUNT]; /* EquipParamWeapon phys / mag / fire / thunGuardCutRate (%) */
    int guard_stab[2];          /* staminaGuardDef (stability) */
    int guard_level[2];         /* guardLevel (0-4): the guard row of the reaction table (ESD f237) */
    float resist[4];            /* poison, toxic, bleed, curse: stat graph (FUN_1402dddd0) + armour's x its durability factor */
    /* the selected quick item (chr_quick; Estus = goods 201's row): id, goodsUseAnim (ESD f231), the SpEffect it puts on,
     * consumed on use */
    unsigned item_id;
    short item_fx[5];
    int item_anim, item_consume, item_n;  /* n: how many this use takes */
    /* both slots of each hand and all five quick slots, so the d-pad can switch without a recalc */
    ChrWep wep[2][2];
    int hum_at;                   /* the humanity the isLuckCorrect weapons' ratings were computed at (chrstat_humanity) */
    float ammo_poise[4];          /* the ammo slots' (EQ_ARROW, EQ_BOLT, EQ_ARROW2, EQ_BOLT2) saWeaponDamage */
    ChrQuick quick[5];
} ChrStats;

extern ChrStats chr_stats;
/* d-pad selection (DSR: left / right switch the hand's weapon slot, down cycles the quick items): the active
 * weapon slot per hand (0 = slot 1, 1 = slot 2) and the selected quick slot (0-4); runtime only (TECH_DEBT items-1) */
extern int chr_hand_slot[2], chr_quick;
extern int chr_two_hand;         /* the right weapon held in both hands (ESD hold style 3, c1_104) */
void chrstat_select(void);       /* copy the selected slots of the snapshot into the active fields */
int chrstat_switch_hand(int h);  /* toggle hand h's weapon slot; 1 if it changed */
int chrstat_cycle_quick(void);   /* next quick slot holding an item; 1 if it changed */
/* The item the next use takes, n of it, instead of the quick slot's (the menu's Use Item; 0: the quick slot's again);
 * 0 while its card is not in memory */
int chrstat_use_item(unsigned id, int n);

/* Once a frame, c the player's: the effects of what is worn now go on it, those of what no longer is come off (a hand's
 * resin with the weapon it was on), and the totals above follow the effects on it */
struct CombatChr;
/* Durability by effects (live DSR): acid takes from both hands' weapons and the armour, Repair Powder gives to the
 * right hand's weapon, the miracle to all of them */
void chrstat_durability(int acid, int powder, int miracle);
/* What a blow wears: the hand's weapon that struck or guarded, or (hand < 0) each worn piece of armour struck */
void chrstat_hit_wear(int hand);
void chrstat_effects(struct CombatChr *c);
float chrstat_discovery(const ChrStats *c);  /* 1 .. 4.1: the weight of the lucky items in a drop */
/* From prog + the worn items' cards; returns 0 (snapshot unchanged) while one is not in memory */
int chrstat_recalc(void);
/* Boot, after the save loaded: waits for the worn items' cards, recalcs */
void chrstat_boot(void);
/* CalcCorrectGraph row by id (combat_data graphs + the fixed rows), NULL unknown */
const float *chrstat_graph(int id);
/* Attack rating of a weapon item (id with its reinforcement level) for the current stats, per element; 0 if unknown
 * or its card is not in memory */
int chrstat_weapon_ar(unsigned id, float ar[EL_COUNT]);
/* the same with an arrow or bolt on it: (bow + ammunition) x the bow's scaling (0: none) */
int chrstat_shot_ar(unsigned id, unsigned ammo, float ar[EL_COUNT]);
/* the same as the menus show it: with the ammunition it shoots, two-handed while the player holds a weapon so; a bow always */
int chrstat_shown_ar(unsigned id, float ar[EL_COUNT]);
int chrstat_fired_ar(unsigned id, unsigned ammo, float ar[EL_COUNT]);  /* a shot of `ammo` as the launcher is held */
unsigned chrstat_ammo_of(unsigned bow);  /* what the menus count with a bow / crossbow: its first slot's (live DSR) */
/* "MagAdjust": a catalyst's, talisman's or flame's spell factor for the current stats, % */
float chrstat_mag_adjust(unsigned id);
/* An armour piece's own defences (strike, slash, thrust: typed) and resistances at its level */
struct ItemRow;
void chrstat_armour(unsigned id, const struct ItemRow *r, float def[EL_COUNT], float typed[3], float res[4]);
/* how a worn item's durability weakens it: 1, 0.7 from 30 % down, 0.5 at 0 (FUN_1402d9ab0) */
float chrstat_dur_factor(int dur, int max);
/* The values with entry i of the inventory in a slot (equip_put), nothing changed; 0: a card is not here */
int chrstat_preview(int slot, int i, ChrStats *out);
int chrstat_preview_stats(const unsigned char stats[8], ChrStats *out);  /* the same with other stats (prog.stats) */
/* humanity changed since the ratings (a death, a kill, an item, kindling): the isLuckCorrect weapons' ratings follow it
 * (each frame, for far less than the full recalc) */
void chrstat_humanity(void);

#endif
