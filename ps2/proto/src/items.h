/* DSR's item database (tools/export_items.py, menu.pak): the inventory's stack sizes, kinds and list order at all times
 * (items.bin, 40 KB), and a card per item on the disc (cards.bin: stats, name, help line, icon), of which the few dozen
 * worn, shown or about to be shown are kept in memory; the long descriptions (desc.bin) a few at a time.
 * Item ids as progress.h: category nibble | param row; the last two digits of a weapon's or an armour piece's are its reinforcement level. */
#ifndef ITEMS_H
#define ITEMS_H

#include <tamtypes.h>
#include "pack.h"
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
/* items.bin goods rules (export_items.py goods_rules): when Use Item is allowed, src/itemuse.c */
#define GR_USE 1      /* it does something when used */
#define GR_ONLINE 2   /* not offline */
#define GR_LIVE 4     /* for a human, */
#define GR_GRAY 8     /* a Hollow, */
#define GR_WHITE 16   /* a white phantom, */
#define GR_BLACK 32   /* a dark phantom */
#define GR_HAND 64    /* not with the right hand bare */
#define GR_VOW 128    /* for members of some covenants */
#define GR_WORLD 256  /* only in another world (the Black Separation Crystal) */
#define GR_MANY 512   /* the menu asks how many */
#define GR_GROUP(r) ((r) >> 10 & 3)  /* useLimitCategory: not while an effect of the group runs, 0 none */
/* weapon slot bits (item_slots) */
#define WS_RIGHT 1
#define WS_LEFT 2
#define WS_BOTH 4
#define WS_ARROW 8
#define WS_BOLT 16

#define ITEM_LEVEL(id) (ITEM_CAT(id) <= ITEM_PROTECTOR ? (int)(ITEM_ROW(id) % 100) : 0)
#define ITEM_BASE(id) ((id) - ITEM_LEVEL(id))

/* weaponCategory, where a rule asks for it */
enum { WC_BOW = 10, WC_CROSSBOW = 11, WC_ARROW = 13, WC_BOLT = 14 };

/* places in ItemRow.st, by kind of item (export_items.py's cards.bin) */
/* weapon: attack per element; scaling and need by STR / DEX / INT / FTH; guard cut per element */
enum { WST_ATK = 0, WST_COR = 4, WST_REQ = 8, WST_CUT = 12 };
/* armour: physical, strike / slash / thrust, the elements, resistances, poise */
/* and the effects it puts on its wearer (SpEffectParam rows, <= 0 none) */
enum { AST_DEF = 0, AST_TYPED = 1, AST_MAG = 4, AST_FIRE, AST_THUN, AST_RES = 7, AST_POISE = 11, AST_FX = 12 };
/* ring: the effect it puts on */
enum { RST_FX = 0 };
/* goods. A spell: slots, need by INT / FTH, uses, school. Others: the effects a use puts on, one after the other */
enum { GST_USE_ANIM = 1, GST_SLOTS = 5, GST_REQ = 6, GST_USES = 8, GST_SCHOOL = 9, GST_FX = 10 };
#define ITEM_FX_N 5
#define ITEM_CHAIN_T 0.05f  /* s between them: the 0.03 s life of the bullets that carry them, as live (3 frames) */

/* cards.bin: an item's row (export_items.py, whose x0 .. x3 are the four after dur) */
typedef struct ItemRow {
    u32 id, sort, text;
    u16 help_at;       /* the help line's place in the card's text */
    u16 price, fix;    /* souls: to reinforce it once, to repair it from durability 0 (item_fix_price) */
    u16 desc_len, icon;
    u8 tab, sub;
    u16 weight, dur;
    union { u16 stab, breaks; };  /* weapon: stability; ring: gone when taken off */
    u16 slots, reinforce, graph;  /* graph: a weapon's scaling curve */
    s16 st[16];  /* WST_*, AST_*, RST_*, GST_* */
    u32 x4;   /* weapon: saWeaponDamage | attack type bits << 16 (WT_*) | guardLevel << 24 | isLuckCorrect << 28 */
} ItemRow;
#define ROW_POISE_DMG(r) ((r)->x4 & 0xFFFF)
#define ROW_ATK_TYPES(r) ((r)->x4 >> 16 & 0xFF)
#define ROW_GUARD_LEVEL(r) ((r)->x4 >> 24 & 0xF)
#define ROW_LUCK(r) ((r)->x4 >> 28 & 1)  /* its attack scales with humanity */
#define ITEM_ICON 32  /* icon size */
typedef struct ItemCard {
    ItemRow r;
    char text[80];                          /* name, NUL, help line, NUL */
    u16 aux[4];                             /* weapons: bleed, poison, rate against demons, saints; 0 none */
    u16 clut[16];                           /* RGB5A1; draw with g2d_prim_icon (its three alpha levels) */
    u8 pix[ITEM_ICON * ITEM_ICON / 2];      /* PSMT4 */
} ItemCard;
#define ITEM_CELLS 64  /* cards in memory: 44 KB */
/* weapon attack type bits (x4 >> 16): isNormal / Slash / Blow / ThrustAttackType */
#define WT_NORMAL 1
#define WT_SLASH 2
#define WT_BLOW 4
#define WT_THRUST 8
/* ReinforceParamWeapon row: atk rates phys / mag / fire / thunder, correct rates str / dex / int / fai, guard cut rates
 * phys / mag / fire / thunder, stability rate, all x1000 */
typedef struct {
    u32 id;
    u16 atk[4], cor[4], cut[4], stab, pad;
} ItemReinforce;

/* ReinforceParamProtector row: defence rates phys / mag / fire / thunder, strike / slash / thrust, resistances poison /
 * toxic / bleed / curse, all x1000 */
typedef struct {
    u32 id;
    u16 def[4], typed[3], res[4], pad;
} ItemReinforceArmour;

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
    u8 guard_res[4];                         /* poison / disease / blood / curseGuardResist, % */
    u8 atk_repel, guard_repel;               /* attackBaseRepel, guardBaseRepel: an attack no harder than the guard it
                                              * meets is repelled (combat.c) */
    u8 atk_stam;                             /* attackBaseStamina: what a guard pays for its hit */
    u8 pad[2];
    s16 fx, hit_fx[2];                       /* residentSpEffectId: on the one who holds it; spEffectBehaviorId0 / 1: on
                                              * whom it hits (the third, and residentSpEffectId1 / 2, no weapon has) */
} ItemWeapon;
#define ITEM_FISTS 900000  /* EquipParamWeapon "Fists": the weapon DSR gives an empty hand */
#define ITEM_BARE 900000   /* EquipParamProtector: what an empty head slot holds, + 1000 chest, + 2000 hands, + 3000 legs */
#define WF_DRAGONSLAYER 1  /* isDragonSlayer: greatbows / great arrows (an ammo fits a bow when the two match) */
#define WF_ARROW_SLOTS 2   /* arrowSlotEquipable: the weapon shoots from the arrow slots */
#define WF_BOLT_SLOTS 4    /* boltSlotEquipable: from the bolt slots */
#define WF_GUARD 8         /* enableGuard: L1 guards with it in the left hand (else L1 attacks with it) */
#define WF_PARRY 16        /* enableParry: L2 parries with it in the left hand (else L2 attacks with it) */
#define WF_CAST 32         /* enableMagic / Sorcery / Miracle / VowMagic: a catalyst / talisman / flame */
const ItemWeapon *item_weapon(u32 id);  /* a weapon id's base row (NULL: not a weapon / no WEPN in items.bin) */
int item_dur_max(u32 id);                /* durabilityMax; 0 none, or armour whose card is not here (the worn ones' are) */
int item_weapon_count(void);            /* the WEPN rows (every base weapon of the game, ammunition too) */
const ItemWeapon *item_weapon_at(int i);  /* the i-th of them, by row id (NULL out of range) */

int items_init(void);              /* boot: items.bin from menu.pak; 0 when missing (every item then stacks to 99) */
/* menu.pak, open since items_init, for the entries read in place (names.bin: placename.c), and the first n bytes of the raw
 * entry name into dst (64-byte aligned, n a multiple of 64), waited for; its file offset and size. 1 when read */
Pack *menu_pack(void);
int menu_pack_head(const char *name, void *dst, unsigned n, unsigned *off, unsigned *size);
int item_max(u32 id);              /* stack size: goods maxNum, ammunition 999, else 1 (each weapon / armour / ring
                                    * is its own entry, as in DSR's inventory) */
int item_goods_type(u32 id);       /* goodsType of a goods id, -1 other */
int item_goods_flags(u32 id);      /* IF_* of a goods id, 0 other */
int item_goods_rules(u32 id);      /* GR_* of a goods id, 0 other */
int item_goods_ask(u32 id);        /* the question asked before it is used (hud_help id), 0 none */
int item_place(u32 id, const float pos[3]);  /* a goods id with places it works in: 1 pos is in one, 0 not; -1 no such */
int item_tab(u32 id);              /* TAB_* from the id alone (goodsType / ammo row / category) */

int item_order(u32 id);            /* place in the menus' lists: tab, then DSR's sortId, then id */
int item_slots(u32 id);            /* a weapon's WS_* bits, an armour piece's slot 0-3 (head .. legs); -1 unknown */
const ItemReinforce *item_reinforce(int type, int level);
const ItemReinforceArmour *item_reinforce_armour(int type, int level);
/* 1: a bonfire can raise the item one level (id + 1), for *n of the goods *mat (ItemRow.price the souls). Not where a
 * blacksmith has to ascend it, nor what cannot be reinforced */
int item_forge(u32 id, u32 *mat, int *n);
int item_fixable(u32 id);           /* can be repaired: not the crystal weapons */
int item_fix_price(const ItemRow *r, int wear);  /* souls to repair the item with that much durability spent */

/* Once a frame, before the menus: cards that arrived, reads for the ones asked for since */
void items_step(void);
/* The item's card, or NULL while it is not in memory: it is then read for the next frames, so ask again each frame */
const ItemRow *item_row(u32 id);
/* Ask for a card that will be shown soon (after everything shown now); call each frame while that holds */
int item_want(u32 id);  /* 1: here already */
int items_equipped(void);          /* every worn item's card is here (they stay) */
int items_wait(u32 id);            /* boot and loading screens: wait for one card (0: the worn ones'); 1 when here */
/* "Dagger+3", "Stone Helm +3"; "" while the card is not here */
const char *item_name(u32 id, char *buf, int n);
const char *item_help(u32 id);     /* the one-line help */
const u16 *item_aux(u32 id);       /* ItemCard.aux; NULL while the card is not here */
/* The long description, lines apart with \n: "" none, NULL not here yet (it is then read: ask again each frame). A few
 * neighbours in list order come with it */
const char *item_text(u32 id);
/* Icons as textures: the cell 0..ITEM_CELLS-1 that holds id's card (-1 not here yet), a cell's card and a number that
 * changes when it takes another one (src/drb.c, hud.c upload what changed) */
int item_cell(u32 id);
const ItemCard *item_cell_card(int cell, unsigned *gen);

#endif
