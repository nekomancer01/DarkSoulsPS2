/* Player progression state that survives a reboot (saved by save.c): souls, humanity, level and stats, equipment,
 * inventory, Estus, last bonfire, play time. Bosses killed, NPC states, item pickups, doors, shortcuts and kindling
 * live in the event flags (flags.h), as in DSR.
 * New game = CharaInitParam of the starting class (tools/export_progress.py -> progress_data.h). */
#ifndef PROGRESS_H
#define PROGRESS_H

#include <tamtypes.h>

/* Item id category in the top nibble, as DSR passes item ids (FUN_1402d93f0 switches on 0 / 0x10000000 / 0x20000000 /
 * 0x40000000): weapon (EquipParamWeapon), protector, accessory (ring), goods */
#define ITEM_WEAPON 0x00000000u
#define ITEM_PROTECTOR 0x10000000u
#define ITEM_ACCESSORY 0x20000000u
#define ITEM_GOODS 0x40000000u
#define ITEM_CAT(id) ((id) & 0xF0000000u)
#define ITEM_ROW(id) ((id) & 0x0FFFFFFFu)

/* Progress.equip[] (param row ids, -1 = empty): CharaInitParam order */
enum { EQ_WEP_L1, EQ_WEP_R1, EQ_WEP_L2, EQ_WEP_R2, EQ_ARROW, EQ_BOLT, EQ_ARROW2, EQ_BOLT2, EQ_HELM, EQ_ARMOR, EQ_GAUNT,
       EQ_LEG, EQ_RING1, EQ_RING2, EQ_QUICK1, EQ_QUICK2, EQ_QUICK3, EQ_QUICK4, EQ_QUICK5, EQ_SLOTS };
enum { ST_VIT, ST_ATT, ST_END, ST_STR, ST_DEX, ST_RES, ST_INT, ST_FAI, ST_COUNT };

#define GESTURE_N 15
#define GESTURE_SLOTS 7
#define KINDLE_SAVE_MAX 48  /* bonfires with kindle state: the EMEVDs of every map register 45 bonfire objects */
#define CHR_NAME 16  /* characters of a name, as DSR's */
/* the lists of character creation (progress_data.h look_lists: a face's and a hair's differ by sex: look_list) */
enum { LK_SEX, LK_CLASS, LK_GIFT, LK_PHYSIQUE, LK_FACE, LK_HAIR, LK_COLOR, LK_N };
#define FACE_N 100
#define CHR_HUMAN 0
#define CHR_HOLLOW 8
#define INV_MAX 256  /* ASSUMED (TECH_DEBT save-4): DSR's inventory holds far more entries */
#define BOX_MAX 256  /* the Bottomless Box's, the same */

typedef struct {
    u32 id;      /* ITEM_* | param row */
    u16 num;     /* stack count */
    u16 wear;    /* durability spent (weapons / armour): durabilityMax - wear is DSR's entry +0x14; 0 = as new */
} InvItem;

/* Saved as is (save.c, SAVE_VERSION): append fields at the end only, and bump the version for any other change */
typedef struct {
    s32 souls, humanity, level;
    u8 stats[ST_COUNT];
    s32 hp;                  /* HP at save time; <= 0 = full on load */
    s32 estus, estus_max;    /* Estus charges (A4 sets the max from the bonfire's kindle level) */
    u32 bonfire;             /* last bonfire rested at: its MSB object entity id (notes/MENUS.md section 8), 0 = none */
    u32 map_id;              /* area of the saved position: 0xAABBCCDD for mAA_BB_CC_DD */
    float pos[3], yaw;
    u32 play_time;           /* seconds */
    s32 deaths;
    s32 equip[EQ_SLOTS];
    s32 inv_count;
    InvItem inv[INV_MAX];
    /* A4 (src/bonfire.c); an older save leaves them at their new-game values */
    u32 respawn;             /* where a death puts the player: MSB SpawnPoint entity (Set Player Respawn Point, the
                              * rested bonfire's), 0 = the map's spawn */
    u32 stain_map;           /* bloodstain: area it lies in (map_id form), 0 = none */
    float stain_pos[3];
    s32 stain_souls, stain_humanity;
    /* Bonfire state (src/ev_misc.c), as DSR's save keeps a list of (bonfire object entity, kindle points) (exe list at
     * DAT_141c8a9a0+0xb68, read back by FUN_1407a37a0); points 0 unlit, 10 lit, +10 per kindling, cap 40 */
    struct { u32 entity; s16 points, pad; } kindle[KINDLE_SAVE_MAX];
    s32 chr_type;            /* talk ESD GetPlayerChrType: 0 human, 8 Hollow */
    /* The place of inv[i] in the menus' lists, lowest first (notes/MENUS.md section 4): the item's sortId rank << 12 |
     * a number of its own, the lowest free one; Change Order hands these numbers round. An older save has none: made
     * on load */
    u32 inv_order[INV_MAX];
    /* The entry of inv[] each slot holds + 1 (of several alike, which one: DSR's slots hold entries); 0 or an entry of
     * another item: the first of equip[]'s item that no other slot holds (equip_entry) */
    s16 equip_inv[EQ_SLOTS];
    /* The Bottomless Box (notes/MENUS.md section 8): entries as inv[]'s, each with the place it had in the lists */
    s32 box_count;
    InvItem box[BOX_MAX];
    u32 box_order[BOX_MAX];
    /* Gestures by number (gesture.c): the known ones as bits (n - 1), and what the bar's seven places hold (0 nothing) */
    u32 gestures;
    u8 gesture_slot[8];
    /* What character creation chose (front.c): the name, the row taken in each of its lists (LK_*), 1 + it; 0 nothing yet */
    char name[CHR_NAME + 4];
    u8 look[LK_N];
    u8 pad;
    s32 place;               /* where the game was saved: Place_name_ id, AABBn (place_name) */
    u8 face[FACE_N];         /* Customize's sliders: like the type, age, femininity, features, then each page's (face_pages) */
} Progress;

extern Progress prog;

void progress_new_game(int cls, int gift);  /* a class's CharaInitParam start values (0 the Warrior) and a gift (0 none);
                                             * empty flags are flags.c's */
int look_list(const u8 *look, int k);   /* the look_lists[] entry of list LK_k for what look has chosen (its sex) */
const char *place_name(int id);         /* "Undead Burg", "" none */
const char *look_name(const u8 *look, int k);  /* what is chosen in it, "" nothing */
#if START_ALL_WEAPONS
void progress_test_loadout(void);  /* switches.h START_ALL_WEAPONS: every weapon in the inventory */
#endif
void progress_add_souls(int n);         /* clamps at 0 and 999999999 */
void progress_add_humanity(int n);      /* clamps at 0 and 99 */
/* An enemy died (enemy.c, FUN_14032f900): its placement's souls (NpcParam getSoul), humanity points and zone
 * (enemies.bin; zone = progress.gd zone key + 1, 0 none). Points go into the zone's counter; at a drop threshold the
 * player gains 1 humanity (FUN_14032fb30). Returns the humanity gained. */
int progress_enemy_killed(int souls, int points, int zone);
int inv_count(u32 id);                  /* how many of an item are held (all its entries) */
int inv_add(u32 id, int n);             /* n < 0 removes; returns the new count, -1 if the inventory is full */
/* Equipment (prog.equip[EQ_*] holds param rows): the item in a slot (0 empty), its entry in prog.inv (-1: empty, or not
 * held), whether id fits it (slot type, EquipParamWeapon hand / ammo flags, protector part, quick items isEquip) */
u32 equip_item(int slot);
int equip_entry(int slot);
int equip_fits(int slot, u32 id);
void equip_set(int slot, int i);        /* entry i into the slot, out of the one it is in; -1: empty the slot */
void equip_put(int slot, int i);        /* the same, not counted as a change (chrstat_preview puts it back) */
void equip_check(void);                 /* empty the slots whose item is no longer held */
int inv_give(u32 id, int n, int wear);  /* a picked up item with its durability spent; returns how many fit */
/* n of entry prog.inv[i] into the Bottomless Box, n of prog.box[b] out of it: as many as fit there (the held and the
 * stored each up to item_max), a worn entry down to its last one. Returns how many moved */
int box_put(int i, int n);
int box_take(int b, int n);
int box_find(u32 id);                   /* the box's stack of id, -1 none */
int inv_worn(int i);                    /* is entry prog.inv[i] equipped */
int inv_take(int i, int n);             /* n of that entry leave the inventory; returns its wear */
void inv_reinforce(int i);              /* that weapon or armour piece gets its next level, as new; worn or not */
void inv_repair(int i);
void inv_order_reset(void);             /* Reset Order: every list back to sortId order */
void inv_reorder(const u16 *list, int from, int to);  /* Change Order: list = entries as shown; from goes to to */
#define ESTUS_ID 200                    /* EquipParamGoods 200 Estus Flask (empty; 201 filled) */
/* Where MSB SpawnPoint `entity` puts the player, its map loaded or not; 0 if no map has it */
int progress_spawn(s32 entity, u32 *map, float pos[3], float *yaw);
u32 progress_map_id(const char *area);  /* "m10_02_00_00" -> 0x0A020000 */
unsigned progress_changes(void);        /* bumped by every change above (autosave dirty check) */
void progress_gesture_learn(int g);     /* gesture 1 .. GESTURE_N is known from now on */
void progress_touch(void);              /* direct writes to prog: mark changed */

#endif
