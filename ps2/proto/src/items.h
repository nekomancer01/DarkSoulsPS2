/* DSR's item database (tools/export_items.py, menu.pak): the inventory's stack sizes and kinds at all times
 * (items.bin, ~3 KB), names / stats / icons / descriptions while a menu is open (itemx.bin, desc.bin, icons.bin).
 * Item ids as progress.h: category nibble | param row; a weapon's last two digits are its reinforcement level. */
#ifndef ITEMS_H
#define ITEMS_H

#include <tamtypes.h>
#include "progress.h"

/* Inventory tabs, the order of DSR's eight (menu.drb I01_tab_select) */
enum { TAB_CONSUME, TAB_MATERIAL, TAB_KEY, TAB_SPELL, TAB_WEAPON, TAB_AMMO, TAB_ARMOR, TAB_RING, TAB_COUNT };
/* EquipParamGoods.goodsType */
enum { GOODS_NORMAL = 0, GOODS_KEY = 1, GOODS_MATERIAL = 2, GOODS_HUMANITY = 4, GOODS_SPELL = 5 };
/* items.bin goods flags */
#define IF_CONSUME 1  /* isConsume: using it takes one */
#define IF_DROP 2     /* isDrop: can be dropped / discarded */
#define IF_DEPOSIT 4  /* isDeposit: fits the Bottomless Box */
#define IF_ONLY_ONE 8 /* isOnlyOne */
#define IF_EQUIP 16   /* isEquip: goes in a quick item slot */
/* itemx.bin weapon slot bits (row x1) */
#define WS_RIGHT 1
#define WS_LEFT 2
#define WS_BOTH 4
#define WS_ARROW 8
#define WS_BOLT 16

#define ITEM_LEVEL(id) (ITEM_CAT(id) == ITEM_WEAPON ? (int)((id) % 100) : 0)
#define ITEM_BASE(id) (ITEM_CAT(id) == ITEM_WEAPON ? (id) - (id) % 100 : (id))

/* itemx.bin row (72 B, export_items.py version 2; weapon x2 reinforceTypeId, x3 correctType) */
typedef struct {
    u32 id, sort, name, text;
    u16 help_len, desc_len, icon;
    u8 tab, sub;
    u16 weight, dur, x0, x1, x2, x3;
    s16 st[16];
    u32 x4;   /* weapon: saWeaponDamage | attack type bits << 16 (WT_*) | guardLevel << 24 | isLuckCorrect << 28 */
} ItemRow;
/* itemx.bin weapon attack type bits (x4 >> 16): isNormal / Slash / Blow / ThrustAttackType */
#define WT_NORMAL 1
#define WT_SLASH 2
#define WT_BLOW 4
#define WT_THRUST 8
/* ReinforceParamWeapon row: atk rates phys / mag / fire / thunder, correct rates str / dex / int / fai, all x1000 */
typedef struct {
    u32 id;
    u16 atk[4], cor[4];
} ItemReinforce;

/* items.bin WEPN row (export_items.py): per base weapon, what the anim resolver, combat and the bow / ammo rules
 * need */
typedef struct {
    u32 row;                                 /* EquipParamWeapon base row (id % 1000 == 0) */
    u8 motion, one_hand, both_hand, sp_atk;  /* wepmotionCategory, wepmotionOneHandId / BothHandId, spAtkcategory */
    u16 variation;                           /* behaviorVariationId */
    u8 category, flags;                      /* weaponCategory (10 bow, 11 crossbow, 13 arrow, 14 bolt); WF_* */
    s8 bow_dist;                             /* bowDistRate (-1 non-bows) */
    u8 guard_motion;                         /* guardmotionCategory (ESD f278) */
    u16 model;                               /* equipModelId: the WP_A_<model> part */
    u16 dur_max;                             /* durabilityMax */
    u8 dur_div;                              /* isDurabilityDivergence: the hands whose special R2 spends durability
                                              * (ESD f312: 1 right, 2 left, 3 two-handed, 4 right / two-handed, 5
                                              * right / left, 6 left / two-handed, 7 any; 0 none) */
    u8 weight_rate;                          /* weaponWeightRate x 100 (0 / 70 / 100): the input of an attack's TAE
                                              * 300 cancel ramps (player_esd.c cancel_ramps) */
    u8 throw_rate;                           /* throwAtkRate: a backstab / riposte deals (100 + it) % (the Dagger
                                              * 31, the Rapier 20; most weapons 0) */
    u8 pad[3];
} ItemWeapon;
#define ITEM_FISTS 900000  /* EquipParamWeapon "Fists": the weapon DSR gives an empty hand */
#define WF_DRAGONSLAYER 1  /* isDragonSlayer: greatbows / great arrows (an ammo fits a bow when the two match) */
#define WF_ARROW_SLOTS 2   /* arrowSlotEquipable: the weapon shoots from the arrow slots */
#define WF_BOLT_SLOTS 4    /* boltSlotEquipable: from the bolt slots */
#define WF_GUARD 8         /* enableGuard: L1 guards with it in the left hand (else L1 attacks with it) */
#define WF_PARRY 16        /* enableParry: L2 parries with it in the left hand (else L2 attacks with it) */
#define WF_CAST 32         /* enableMagic / Sorcery / Miracle / VowMagic: a catalyst / talisman / flame */
const ItemWeapon *item_weapon(u32 id);  /* a weapon id's base row (NULL: not a weapon / no WEPN in items.bin) */
int item_weapon_count(void);            /* the WEPN rows (every base weapon of the game, ammunition too) */
const ItemWeapon *item_weapon_at(int i);  /* the i-th of them, by row id (NULL out of range) */

int items_init(void);              /* boot: items.bin from menu.pak; 0 when missing (every item then stacks to 99) */
int item_max(u32 id);              /* stack size: goods maxNum, ammunition 99, else 1 (each weapon / armour / ring
                                    * is its own entry, as in DSR's inventory) */
int item_goods_type(u32 id);       /* goodsType of a goods id, -1 other */
int item_goods_flags(u32 id);      /* IF_* of a goods id, 0 other */
int item_tab(u32 id);              /* TAB_* from the id alone (goodsType / ammo row / category) */

/* While a menu is open: names, stats, icons. alloc gives the buffer (src/drb.c ui_alloc: the near-cell arena).
 * 1 once loaded (call each frame until then: the read runs in the background), -1 failed. */
int items_detail_step(void *(*alloc)(unsigned), void (*release)(void *, unsigned));
void items_detail_free(void);
int items_detail_ready(void);     /* itemx.bin loaded (item_row answers) */
const ItemRow *item_row(u32 id);   /* NULL while not loaded or unknown */
const ItemReinforce *item_reinforce(int type, int level);
/* "Dagger+3"; "" unknown */
const char *item_name(u32 id, char *buf, int n);
/* Help line and long description into buf (64-byte aligned): help, NUL, description, NUL, read from desc.bin in the
 * background (~0.5 KB). request: 1 started, 0 the read slot is busy (try next frame), -1 no text / too long. done: 1
 * finished (*desc = the description's offset in buf, the help line starts at 0), 0 pending, -1 failed. */
int item_text_request(u32 id, char *buf, int n);
int item_text_done(int *desc);
/* Icons (icons.bin, stored raw): index of icon id, -1 none; read cell k (CLUT 1 KB + pixels) into dst (64-byte
 * aligned, item_icon_bytes()) in the background: 1 started, 0 busy (try next frame) */
int item_icon_index(int icon);
int item_icon_of(u32 id);          /* the item's icon id (resident, any time: the HUD slots), -1 unknown */
int item_icon_bytes(void);
int item_icon_size(void);
int item_icon_read(int k, void *dst);
int item_icon_done(void);          /* 1 when the read finished (dst valid), 0 pending, -1 failed */

#endif
