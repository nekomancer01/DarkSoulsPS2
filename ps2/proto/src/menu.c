/* Start menu: DSR's in-game menus on its own layouts (drb.c screens from menu.drb), driven by the inventory and
 * equipment in progress.c and the item database in items.c.
 *
 * Screens (menu.drb dialog names): R00 the icon bar Start opens (Inventory, Equipment, Status, System), I02
 * Equipment (slot grid I02-00, item pick list + detail I02-02, character columns R02-0x), I01 Inventory (eight tabs,
 * four-row list, detail, option list I01-01), R02 Status, I06 System; the boxes R03-02 (a question, OK / CANCEL) and
 * R03-03 (how many) over them. The game keeps
 * running behind them, as in DSR. Text fills three ways: <?tags?> inside FMG strings (menu_tag_text), text elements with
 * no string by their element name (text_param_vitality ...), and anonymous values (text_param3) by the label text on
 * their row (label_value: "HP", "Equip Load", "Poise" ...). */
#include <libpad.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "menu.h"
#include "menu_i.h"
#include "menuhelp.h"
#include "portrait.h"
#include "gesture.h"
#include "hud.h"
#include "items.h"
#include "itempage.h"
#include "progress.h"
#include "combat.h"
#include "combat_data.h"
#include "chrstat.h"
#include "save.h"
#include "itemuse.h"
#include "pickup.h"

enum { M_CLOSED, M_BAR, M_EQUIP, M_PICK, M_INV, M_POPUP, M_QTY, M_CONFIRM, M_MOVE, M_PLACE, M_STATUS, M_SYSTEM,
       M_SYS_CONFIRM, M_BREAK };
#define IS_INV(m) ((m) >= M_INV && (m) <= M_PLACE)
/* the option list's entries (I01-01 button0_0 .. 3_0) */
enum { OPT_USE, OPT_DROP, OPT_MOVE, OPT_RESET, OPT_N };
/* R00 icon order (icon_inventory, icon_equip, icon_status, icon_qwc) */
enum { BAR_INV, BAR_EQUIP, BAR_STATUS, BAR_SYSTEM, BAR_N };
/* the bar's help line (R04-02 text_help0) and lineHelp on the bar: Single_line_help_ 10001 .. 10004 */
static const char *const bar_help[BAR_N] = {"Browse and use items", "Change equipment", "View status",
                                            "Configure options or quit the game"};
#define LIST_MAX INV_MAX
#define INV_ROWS 4   /* rows a list shows */
#define PICK_ROWS 5

static int mode, bar_sel;
static int eq_sel;                 /* I02 slot cursor: index into EQ_CELLS */
static int pick_sel, pick_top, pick_n;
static u16 pick_inv[LIST_MAX];      /* prog.inv indices, DSR order */
static int inv_tab, inv_n, popup_sel, confirm_sel, sys_sel, status_page;
static int looks;                  /* M_STATUS: its second page, Triangle */
static int qty;                    /* M_QTY: how many, of popup_sel's use or drop */
static int move_from;              /* M_PLACE: the row being moved */
static int page;                   /* the lists' pages, Square: 0 the rows, then the item under the cursor (menu_pages) */
static int break_from, break_new;  /* M_BREAK: the mode it asked from, the entry to put in the slot (-1 none) */
const ChrStats *menu_with;         /* menu_i.h */
static ChrStats with;              /* the values with the pick list's item worn */
/* Each tab keeps the row its list starts at while the inventory is open; the cursor's place on the screen is shared by
 * them all, and a tab with fewer rows moves it up for good (live DSR 2026-12-29) */
static int inv_sel, tab_top[TAB_COUNT];
#define inv_top tab_top[inv_tab]
static u16 inv_list[LIST_MAX];      /* prog.inv indices of the tab, DSR order */
static int scroll_dir = 1, scroll_still;  /* where the list last went, frames since: the rows to have ready (prefetch) */
static const Player *player;
static float pos_keep[3];
/* open fade: menu.drb scene R00_open_menutab runs ANIM FadeIn60 (alpha 0 -> 255) over a 10-frame scene key; DSR's bar
 * is fully open <= 0.67 s after the key press (reference capture 2026-11-03), so the anim is fitted to the key
 * (1/6 s), not played at its own 59 frames. The other screens' open scenes (I01, I02, R02, I06) have no keys: drawn
 * at once. ASSUMED linear, TECH_DEBT menu-6 */
static int open_frames, fade_a = 0x80;

/* I02 slot grid: DRB cursor element -> progress.h slot (cursor0_*: right hand, quick items; cursor1_*: left hand,
 * arrows, bolts; cursor2_*: armour, rings) */
static const struct { const char *cell, *button; int slot; int row, col; } EQ_CELLS[] = {  /* col: its place across */
    {"cursor0_0", "button0_0", EQ_WEP_R1, 0, 0}, {"cursor0_1", "button0_1", EQ_WEP_R2, 0, 1},
    {"cursor0_2", "button0_2", EQ_QUICK1, 0, 2}, {"cursor0_3", "button0_3", EQ_QUICK2, 0, 3},
    {"cursor0_4", "button0_4", EQ_QUICK3, 0, 4}, {"cursor0_5", "button0_5", EQ_QUICK4, 0, 5},
    {"cursor0_6", "button0_6", EQ_QUICK5, 0, 6},
    {"cursor1_0", "button1_0", EQ_WEP_L1, 1, 0}, {"cursor1_1", "button1_1", EQ_WEP_L2, 1, 1},
    {"cursor1_2", "button1_2", EQ_ARROW, 1, 2}, {"cursor1_3", "button1_3", EQ_ARROW2, 1, 3},
    {"cursor1_4", "button1_4", EQ_BOLT, 1, 5}, {"cursor1_5", "button1_5", EQ_BOLT2, 1, 6},
    {"cursor2_0", "button2_0", EQ_HELM, 2, 0}, {"cursor2_1", "button2_1", EQ_ARMOR, 2, 1},
    {"cursor2_2", "button2_2", EQ_GAUNT, 2, 2}, {"cursor2_3", "button2_3", EQ_LEG, 2, 3},
    {"cursor2_4", "button2_4", EQ_RING1, 2, 5}, {"cursor2_5", "button2_5", EQ_RING2, 2, 6},
};
#define EQ_N (int)(sizeof EQ_CELLS / sizeof EQ_CELLS[0])
/* slot names, Ingame_menu FMG 112011 ... */
static const char *slot_name(int slot)
{
    switch (slot) {
    case EQ_WEP_R1: case EQ_WEP_R2: return "Right Hand";
    case EQ_WEP_L1: case EQ_WEP_L2: return "Left Hand";
    case EQ_ARROW: case EQ_ARROW2: return "Arrow";
    case EQ_BOLT: case EQ_BOLT2: return "Bolt";
    case EQ_HELM: return "Head";
    case EQ_ARMOR: return "Chest";
    case EQ_GAUNT: return "Hands";
    case EQ_LEG: return "Legs";
    case EQ_RING1: case EQ_RING2: return "Ring";
    default: return "Usable Item";
    }
}

static int node_of(const char *path) { return drb_find(-1, path); }

static const char *screen_of(int m)
{
    switch (m) {
    case M_BAR: return "R00";
    case M_EQUIP: case M_PICK: case M_BREAK: return "I02";
    case M_INV: case M_POPUP: case M_QTY: case M_CONFIRM: case M_MOVE: case M_PLACE: return "I01";
    case M_STATUS: return "R02";
    case M_SYSTEM: case M_SYS_CONFIRM: return "I06";
    default: return "";
    }
}

static void labels_build(void);
static void set_mode(int m)
{
    const char *want = screen_of(m);
    mode = m;
    help_close();
    if (m == M_CLOSED) {
        drb_close();
    } else if (strcmp(drb_screen(), want)) {
        drb_open(want);
        open_frames = 0;
        labels_build();
    }
}

/* ---- inventory lists ---- */

/* the item a slot or row shows: the filled flask while it holds Estus (its own name and icon) */
u32 menu_shown(u32 id) { return id == (ITEM_GOODS | ESTUS_ID) && prog.estus > 0 ? id + 1 : id; }

const InvItem *menu_entry(int i) { return i < INV_MAX ? &prog.inv[i] : &prog.box[i - INV_MAX]; }
static u32 order_of(int i) { return i < INV_MAX ? prog.inv_order[i] : prog.box_order[i - INV_MAX]; }

int menu_by_order(const void *a, const void *b)
{
    const int i = *(const u16 *)a, j = *(const u16 *)b;
    const u32 x = order_of(i), y = order_of(j);
    return x != y ? (x < y ? -1 : 1) : i - j;
}

/* the tab's entries in DSR order (progress.h inv_order) */
static void inv_build(void)
{
    static u32 key;  /* the tab and what it was made from: made again only when one of them changed */
    u32 k = 0x811C9DC5u ^ (u32)inv_tab;
    for (int i = 0; i < prog.inv_count; i++)
        k = (k ^ prog.inv[i].id ^ prog.inv_order[i] << 3) * 0x01000193u;
    if (k == key && inv_n)
        goto clamp;
    key = k;
    inv_n = 0;
    for (int i = 0; i < prog.inv_count; i++)
        if (item_tab(prog.inv[i].id) == inv_tab)
            inv_list[inv_n++] = i;
    qsort(inv_list, inv_n, sizeof inv_list[0], menu_by_order);
clamp:
    if (inv_sel >= inv_n)
        inv_sel = inv_n ? inv_n - 1 : 0;
    if (inv_top > inv_n - INV_ROWS)
        inv_top = inv_n > INV_ROWS ? inv_n - INV_ROWS : 0;
}

/* how many pages a tab's items have: rows, stats, text; rows and one page (text, a spell's with both) */
int menu_pages(int tab) { return tab == TAB_WEAPON || tab == TAB_AMMO || tab == TAB_ARMOR ? 3 : 2; }

static void tab_go(int d)
{
    const int row = inv_sel - inv_top;
    inv_tab = menu_move(inv_tab, TAB_COUNT, d), scroll_dir = 1;
    if (page >= menu_pages(inv_tab))
        page = menu_pages(inv_tab) - 1;
    inv_sel = inv_top + row;
    inv_build();
}

static void pick_build(int slot)
{
    const int worn = equip_entry(slot);
    pick_n = 0;
    for (int i = 0; i < prog.inv_count; i++)
        if (equip_fits(slot, prog.inv[i].id))
            pick_inv[pick_n++] = i;
    qsort(pick_inv, pick_n, sizeof pick_inv[0], menu_by_order);
    pick_sel = 0;
    for (int k = 0; k < pick_n; k++)
        if (pick_inv[k] == worn)
            pick_sel = k;
    pick_top = pick_n <= PICK_ROWS ? 0 : pick_sel < pick_n - PICK_ROWS ? pick_sel : pick_n - PICK_ROWS;
}

int menu_page_of(int tab, int n)
{
    return !n ? PAGE_LIST : menu_pages(tab) == 3 ? n :
           tab == TAB_SPELL ? PAGE_STATS : PAGE_TEXT;
}

static u32 cursor_item(void)
{
    switch (mode) {
    case M_EQUIP: return equip_item(EQ_CELLS[eq_sel].slot);
    case M_PICK: return pick_n ? prog.inv[pick_inv[pick_sel]].id : 0;
    default: return IS_INV(mode) && inv_n ? prog.inv[inv_list[inv_sel]].id : 0;
    }
}

/* ---- derived character values (DS1 rules; formulas marked where assumed) ---- */

/* attunement slots by ATT (DS1: 1 slot at 10, then 12, 14, 16, 19, 23, 28, 34, 41, 50) */
int menu_attune_slots(int att)
{
    static const u8 at[] = {10, 12, 14, 16, 19, 23, 28, 34, 41, 50};
    int n = 0;
    for (unsigned i = 0; i < sizeof at; i++)
        n += att >= at[i];
    return n;
}

static int attunement(void)  /* as shown: with the pick list's item */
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

/* value of an anonymous text element by the FMG label on its row */
static const char *label_value(const char *label)
{
    static char cur[24];
    const Player *p = player;
    if (!strcmp(label, "HP"))
        return p ? (snprintf(cur, sizeof cur, "%d/%s", p->hp > 0 ? p->hp : 0, menu_tag_text(-1, "pcMaxHp", 0)), cur) : "";
    if (!strcmp(label, "Stamina"))
        return menu_tag_text(-1, "pcMaxStamina", 0);
    if (!strcmp(label, "Poise")) return VALUE(poise);
    if (!strcmp(label, "Item Discovery"))  /* ASSUMED (TECH_DEBT menu-4): 100 + 1 per humanity up to 10, no rings */
        return num(100 + (prog.humanity < 10 ? prog.humanity : 10));
    if (!strcmp(label, "Attunement Slots")) return menu_tag_text(-1, "magicSlotNum", 0);
    if (!strcmp(label, "Bleed Resist")) return VALUE(resist[2]);
    if (!strcmp(label, "Poison Resist")) return VALUE(resist[0]);
    if (!strcmp(label, "Venom Resist") || !strcmp(label, "Toxic Resist")) return VALUE(resist[1]);
    if (!strcmp(label, "Curse Resist")) return VALUE(resist[3]);
    if (!strcmp(label, "Physical Def.") || !strcmp(label, "PhysDef") || !strcmp(label, "Physical")) return VALUE(def[EL_PHYS]);
    if (!strcmp(label, "VS strike") || !strcmp(label, "Strike")) return VALUE(def_typed[ATK_BLOW]);
    if (!strcmp(label, "VS slash") || !strcmp(label, "Slash")) return VALUE(def_typed[ATK_SLASH]);
    if (!strcmp(label, "VS thrust") || !strcmp(label, "Thrust")) return VALUE(def_typed[ATK_THRUST]);
    if (!strcmp(label, "Magic DEF") || !strcmp(label, "MagDEF") || !strcmp(label, "Magic")) return VALUE(def[EL_MAG]);
    if (!strcmp(label, "Flame DEF") || !strcmp(label, "FireDEF") || !strcmp(label, "Fire")) return VALUE(def[EL_FIRE]);
    if (!strcmp(label, "Lightning DEF") || !strcmp(label, "LitngDEF") || !strcmp(label, "Lightning")) return VALUE(def[EL_THUN]);
    if (!strcmp(label, "R Weapon 1")) return VALUE(wep[HAND_R][0].shown);
    if (!strcmp(label, "R Weapon 2")) return VALUE(wep[HAND_R][1].shown);
    if (!strcmp(label, "L Weapon 1")) return VALUE(wep[HAND_L][0].shown);
    if (!strcmp(label, "L Weapon 2")) return VALUE(wep[HAND_L][1].shown);
    if (!strcmp(label, "Level")) return num(prog.level);
    if (!strcmp(label, "Souls")) return num(prog.souls);
    if (!strcmp(label, "Humanity")) return num(prog.humanity);
    if (!strcmp(label, "Vitality")) return num(prog.stats[ST_VIT]);
    if (!strcmp(label, "Attunement")) return num(prog.stats[ST_ATT]);
    if (!strcmp(label, "Endurance")) return num(prog.stats[ST_END]);
    if (!strcmp(label, "Strength")) return num(prog.stats[ST_STR]);
    if (!strcmp(label, "Dexterity")) return num(prog.stats[ST_DEX]);
    if (!strcmp(label, "Resistance")) return num(prog.stats[ST_RES]);
    if (!strcmp(label, "Intelligence")) return num(prog.stats[ST_INT]);
    if (!strcmp(label, "Faith")) return num(prog.stats[ST_FAI]);
    return NULL;
}

/* label of each anonymous text element: the FMG text element left of it on its row, in the same dialog. Built when a
 * screen opens. */
static s16 *label_of;
static int label_nodes;
static void labels_build(void)
{
    free(label_of);
    label_of = 0;
    label_nodes = 0;
    if (!drb_ready())  /* (once it is: menu_update) */
        return;
    int root = node_of(drb_screen());
    const DrbNode *rn = drb_node(root);
    if (!rn)
        return;
    label_nodes = rn->end;
    label_of = malloc(label_nodes * sizeof *label_of);
    if (!label_of)
        return;
    for (int i = 0; i < label_nodes; i++)
        label_of[i] = -1;
    for (int d = 0; d < label_nodes; d++) {  /* every dialog: pair its direct text children */
        const DrbNode *dn = drb_node(d);
        if (!dn || dn->type != DRB_DIALOG)
            continue;
        for (int v = d + 1; v < dn->end; v = drb_node(v)->end) {
            const DrbNode *vn = drb_node(v);
            if (vn->type != DRB_TEXT || vn->spr >= 0)
                continue;
            int best = -1, bx = -10000;
            float vy = (vn->y0 + vn->y1) / 2.0f;
            for (int l = d + 1; l < dn->end; l = drb_node(l)->end) {
                const DrbNode *ln = drb_node(l);
                if (ln->type != DRB_TEXT || ln->spr < 0 || strstr(drb_string(ln->spr), "<?"))
                    continue;
                float ly = (ln->y0 + ln->y1) / 2.0f;
                if (ly - vy > 6 || vy - ly > 6 || ln->x0 > vn->x0 || ln->x0 <= bx)
                    continue;
                best = l, bx = ln->x0;
            }
            label_of[v] = best;
        }
    }
}

unsigned menu_hash(const char *s)
{
    unsigned h = 0x811C9DC5u;
    while (*s)
        h = (h ^ (unsigned char)*s++) * 0x01000193u;
    return h;
}

static const char *const opt_help[OPT_N] = {"Use selected item", "Drop selected item", "Rearrange item order",
                                            "Reset item order"};  /* Single_line_help_ 11007, 11004 .. 11006 */
const char *menu_tag_text(int node, const char *tag, void *ctx)
{
    (void)ctx;
    const DrbNode *n = drb_node(node);
    if (!tag) {  /* a text element with no FMG string */
        const char *s = itempage_text(n->hash);
        if (s)
            return s;
        if (label_of && node < label_nodes && label_of[node] >= 0)
            return label_value(drb_string(drb_node(label_of[node])->spr));
        return NULL;
    }
    if (!strcmp(tag, "lineHelp")) {  /* DSR's Single_line_help_ FMG lines (reference capture 2026-11-03) */
        switch (mode) {
        case M_BAR: return bar_help[bar_sel];
        case M_INV: return "Select an item to examine";                                     /* 11001 */
        case M_POPUP: case M_QTY: case M_CONFIRM: return opt_help[popup_sel];
        case M_MOVE: return "Select an item to move";                                       /* 11002 */
        case M_PLACE: return "Select a new spot for selected item";                         /* 11003 */
        case M_EQUIP: case M_PICK: case M_BREAK: return "Select item to equip";                           /* 12000 */
        case M_STATUS: return "Check status";                                               /* 14000 */
        case M_SYSTEM: case M_SYS_CONFIRM: if (sys_sel == 1) return "Save the game and return to Title Menu";
            /* fall through */
        default: return "Change options";                                                   /* 16500 */
        }
    }
    if (!strcmp(tag, "keyGuide")) {
        if (help_on())
            return HELP_KEYS;
        switch (mode) {
        case M_EQUIP:
            return "D-pad:Select " HUD_S_CROSS ":Enter " HUD_S_CIRCLE ":Close " HUD_S_SQUARE ":Unequip Item "
                   HUD_S_TRIANGLE ":Toggle Status";
        case M_PICK:
            return "D-pad:Select " HUD_S_CROSS ":Equip " HUD_S_CIRCLE ":Back " HUD_S_SQUARE ":Toggle Display "
                   HUD_S_TRIANGLE ":Toggle Status";
        case M_INV:
            return "D-pad:Select " HUD_S_CROSS ":Item Menu " HUD_S_CIRCLE ":Close " HUD_S_SQUARE ":Toggle Display "
                   HUD_S_TRIANGLE ":Toggle Status";
        case M_MOVE: case M_PLACE:
            return "D-pad:Select " HUD_S_CROSS ":Enter " HUD_S_CIRCLE ":Cancel " HUD_S_TRIANGLE ":Toggle Status";
        case M_BAR: case M_POPUP: case M_SYSTEM: return "D-pad:Select " HUD_S_CROSS ":Enter " HUD_S_CIRCLE ":Close";
        case M_QTY: case M_CONFIRM: case M_SYS_CONFIRM: case M_BREAK: return "";  /* (none under a box: live DSR) */
        default: return HUD_S_TRIANGLE ":Toggle Display " HUD_S_CIRCLE ":Close SELECT:Explanation";  /* M_STATUS */
        }
    }
    /* what character creation chose: none here yet, so what DSR's Warrior starts with (TECH_DEBT menu-5) */
    static const struct { const char *tag, *text; } made[] = {
        {"pcName", ""}, {"pcOath", "None"}, {"pcGender", "Male"}, {"pcFeature", "Warrior"}, {"pcGift", "None"}, {"pcAppearance", "Average"},
        {"pcFaceType", "Commoner"}, {"pcHairType", "Receding"}, {"pcHairEyeColor", "Light Brown"}};
    for (unsigned k = 0; k < sizeof made / sizeof made[0]; k++)
        if (!strcmp(tag, made[k].tag))
            return made[k].text;
    if (!strcmp(tag, "pcLevel")) return num(prog.level);
    if (!strcmp(tag, "souls")) return num(prog.souls);
    if (!strcmp(tag, "pcVitality")) return num(prog.stats[ST_VIT]);
    if (!strcmp(tag, "pcWill")) return num(prog.stats[ST_ATT]);
    if (!strcmp(tag, "pcEndur")) return num(prog.stats[ST_END]);
    if (!strcmp(tag, "pcStrength")) return num(prog.stats[ST_STR]);
    if (!strcmp(tag, "pcDexter")) return num(prog.stats[ST_DEX]);
    if (!strcmp(tag, "pcDurability")) return num(prog.stats[ST_RES]);
    if (!strcmp(tag, "pcIntellect")) return num(prog.stats[ST_INT]);
    if (!strcmp(tag, "pcForce")) return num(prog.stats[ST_FAI]);
    if (!strcmp(tag, "pcHeroic")) return num(prog.humanity);
    if (!strcmp(tag, "pcHP")) return player ? num(player->hp > 0 ? player->hp : 0) : "";
    if (!strcmp(tag, "pcMaxHp")) return VALUE(hp_max);
    if (!strcmp(tag, "pcMaxStamina")) return VALUE(stamina_max);
    if (!strcmp(tag, "equipWeight")) return load_value(chr_stats.equip_weight, WITH->equip_weight, 1);
    if (!strcmp(tag, "maxEquipWeight")) return load_value(chr_stats.equip_max, WITH->equip_max, 0);
    if (!strcmp(tag, "wpAtkType")) return itempage_attack_type();
    if (!strcmp(tag, "magicSlotNum")) {
        const int n = menu_attune_slots(prog.stats[ST_ATT]) + chr_stats.ring_slots;
        return value(n, attunement(), 0);
    }
    if (!strcmp(tag, "pcItemOccur")) return label_value("Item Discovery");
    if (!strcmp(tag, "defSAToughnessTotal")) return label_value("Poise");
    if (!strcmp(tag, "defPhysicalTotal")) return label_value("Physical Def.");
    if (!strcmp(tag, "defBluntTotal")) return label_value("VS strike");
    if (!strcmp(tag, "defCutTotal")) return label_value("VS slash");
    if (!strcmp(tag, "defStabTotal")) return label_value("VS thrust");
    if (!strcmp(tag, "defPhysicalPC")) return num((int)chr_stats.def_own[EL_PHYS]);
    if (!strcmp(tag, "defMagicPC")) return num((int)chr_stats.def_own[EL_MAG]);
    if (!strcmp(tag, "defFirePC")) return num((int)chr_stats.def_own[EL_FIRE]);
    if (!strcmp(tag, "defThunderboltPC")) return num((int)chr_stats.def_own[EL_THUN]);
    if (!strcmp(tag, "defMagicTotal")) return label_value("Magic DEF");
    if (!strcmp(tag, "defFireTotal")) return label_value("Flame DEF");
    if (!strcmp(tag, "defThunderboltTotal")) return label_value("Lightning DEF");
    if (!strcmp(tag, "resistBleedingTotal")) return label_value("Bleed Resist");
    if (!strcmp(tag, "resistPoisonTotal")) return label_value("Poison Resist");
    if (!strcmp(tag, "resistPlagueTotal")) return label_value("Venom Resist");
    if (!strcmp(tag, "resistCurseTotal")) return label_value("Curse Resist");
    if (!strcmp(tag, "atckR1")) return label_value("R Weapon 1");
    if (!strcmp(tag, "atckR2")) return label_value("R Weapon 2");
    if (!strcmp(tag, "atckL1")) return label_value("L Weapon 1");
    if (!strcmp(tag, "atckL2")) return label_value("L Weapon 2");
    return NULL;  /* other tags (equipMagicInfo*, lvUp*, ...) come with attunement / level up */
}

/* ---- input ---- */

/* Held buttons, live DSR 2026-12-28 / 29 (notes/MENUS.md section 6): the d-pad repeats after 0.3 s, then every 1/6 s,
 * from 2 s on every frame of the port's (DSR's list then goes about 30 rows a second); L2 / R2 after 0.15 s, then every
 * 1/6 s. A second button pressed meanwhile acts at once and goes on in the first one's beat. Of Up and Down held together
 * Up counts; let go of, Down is a new press. A press wraps round the end of a bar, tab row, list or grid; a repeat stops
 * there. */
#define REPEATS (PAD_UP | PAD_DOWN | PAD_LEFT | PAD_RIGHT | PAD_L2 | PAD_R2)
static int again;  /* this frame's moves are repeats */
u16 menu_repeat(u16 pressed, u16 held, u16 also, float dt)
{
    also |= REPEATS;
    static u16 btn, was;
    static float t, next;
    again = 0;
    if (held & PAD_UP)
        pressed &= ~PAD_DOWN;
    else if ((was & held & PAD_DOWN) && (was & PAD_UP))
        pressed |= PAD_DOWN, btn = 0;
    was = held;
    if (pressed & also) {
        if (!(held & btn))
            t = 0, next = pressed & (PAD_L2 | PAD_R2) ? 0.15f : 0.3f;
        btn = pressed & also;
        return pressed;
    }
    if (!btn || !(held & btn)) {
        btn = 0;
        return pressed;
    }
    t += dt;
    if (t < next)
        return pressed;
    again = 1;
    next = t >= 2 && !(btn & (PAD_L2 | PAD_R2)) ? t : next + 1 / 6.0f;
    return pressed | btn;
}

int menu_again(void) { return again; }
int menu_move(int sel, int n, int d)
{
    if (n <= 0)
        return 0;
    sel += d;
    return sel < 0 ? (again ? 0 : n - 1) : sel >= n ? (again ? n - 1 : 0) : sel;
}

/* a list's cursor and first row by this frame's buttons */
void menu_list_move(int *sel, int *top, int n, int rows, u16 hit)
{
    const int was = *sel;
    if (hit & PAD_UP) *sel = menu_move(*sel, n, -1);
    if (hit & PAD_DOWN) *sel = menu_move(*sel, n, 1);
    const int pg = (hit & PAD_R2 ? 4 : 0) - (hit & PAD_L2 ? 4 : 0);  /* L2 / R2: the window goes four rows, no further than the ends */
    if (pg && n) {
        const int last = n > rows ? n - rows : 0;
        *sel += pg, *top += pg;
        *sel = *sel < 0 ? 0 : *sel >= n ? n - 1 : *sel;
        *top = *top < 0 ? 0 : *top > last ? last : *top;
    }
    if (*sel < *top) *top = *sel;
    if (*sel > *top + rows - 1) *top = *sel - rows + 1;
    scroll_still++;
    if (*sel != was)
        scroll_dir = *sel > was ? 1 : -1, scroll_still = 0;
}

/* I02 grid: the next cell in direction (dr, dc). DSR goes to the cell nearest across, of two the right one, and wraps
 * both ways (live, every column of the top row) */
static int eq_move(int sel, int dr, int dc)
{
    int r = EQ_CELLS[sel].row, first = sel, n = 1;
    if (dc) {
        while (first > 0 && EQ_CELLS[first - 1].row == r)
            first--;
        while (first + n < EQ_N && EQ_CELLS[first + n].row == r)
            n++;
        return first + menu_move(sel - first, n, dc);
    }
    int nr = menu_move(r, 3, dr), best = sel, bd = 99;
    for (int i = 0; i < EQ_N && nr != r; i++)
        if (EQ_CELLS[i].row == nr) {
            int d = abs(EQ_CELLS[i].col - EQ_CELLS[sel].col);
            if (d <= bd)
                bd = d, best = i;
        }
    return best;
}

/* One of the bar's four screens, from its start: DSR keeps nothing of a screen once it is left */
static void enter(int bar)
{
    static const int to[BAR_N] = {M_INV, M_EQUIP, M_STATUS, M_SYSTEM};
    bar_sel = bar;
    memset(tab_top, 0, sizeof tab_top);
    inv_sel = inv_tab = eq_sel = sys_sel = status_page = looks = popup_sel = page = 0, scroll_dir = 1;
    if (bar == BAR_INV)
        inv_build();
    set_mode(to[bar]);
}

/* The items the next few presses can bring up, so that their cards are here by then (items.h item_want): what is worn
 * stays in memory anyway; behind the bar the inventory's first rows, in a list the rows ahead and the first rows of the
 * tabs beside it, on the Equipment grid the slot's pick list */
#define NEAR 8    /* rows: 1/4 s of a list held at full speed, a read's time */
#define AHEAD 32
static u32 row_id(int k)
{
    if (mode == M_EQUIP || mode == M_PICK)
        return k >= 0 && k < pick_n ? prog.inv[pick_inv[k]].id : 0;
    return k >= 0 && k < inv_n ? prog.inv[inv_list[k]].id : 0;
}

static int want_rows(int k, int n)
{
    int here = 1;
    for (; n > 0; k++, n--)
        if (row_id(k))
            here &= item_want(menu_shown(row_id(k)));
    return here;
}

/* The rows a held button reaches next. The farther ones only once a near one is missing, so that they come in one read
 * of many rows: every read takes the disc away from the map and back (a list held at full speed in the Burg, 2026-12-28:
 * the map loaded a quarter less with a read every 7 frames) */
static void want_ahead(int top, int rows)
{
    want_rows(top, rows);
    if (!want_rows(scroll_dir > 0 ? top + rows : top - NEAR, NEAR))
        want_rows(scroll_dir > 0 ? top + rows + NEAR : top - AHEAD, AHEAD - NEAR);
    want_rows(scroll_dir > 0 ? top - rows : top + rows, rows);
}

static void prefetch(void)
{
    static int eq_was = -1;
    switch (mode) {
    case M_BAR:
        inv_sel = inv_tab = 0;
        inv_build();
        want_rows(0, 2 * INV_ROWS);
        break;
    case M_INV: case M_MOVE: case M_PLACE:
        want_ahead(inv_top, INV_ROWS);
        for (int d = -1; d <= 1 && scroll_still > 5 && mode == M_INV; d += 2) {  /* the first few of a tab in list order: its lowest item_order, unsorted */
            const int t = (inv_tab + d + TAB_COUNT) % TAB_COUNT;
            int low[INV_ROWS], n = 0;
            for (int i = 0; i < prog.inv_count && !tab_top[t]; i++) {
                if (item_tab(prog.inv[i].id) != t)
                    continue;
                int j = n < INV_ROWS ? n++ : INV_ROWS;
                for (; j > 0 && menu_by_order(&(u16){i}, &(u16){low[j - 1]}) < 0; j--)
                    if (j < INV_ROWS)
                        low[j] = low[j - 1];
                if (j < INV_ROWS)
                    low[j] = i;
            }
            for (int j = 0; j < n; j++)
                item_want(menu_shown(prog.inv[low[j]].id));
        }
        break;
    case M_EQUIP:
        if (eq_sel != eq_was && !again)
            pick_build(EQ_CELLS[eq_was = eq_sel].slot);
        /* fall through */
    case M_PICK:
        if (mode == M_PICK || eq_sel == eq_was)
            want_ahead(pick_top, PICK_ROWS);
        break;
    }
    if (mode != M_EQUIP)
        eq_was = -1;
    if (scroll_still > 5 && (mode == M_PICK || mode == M_INV) && cursor_item())
        item_text(menu_shown(cursor_item()));  /* its long text, before Square asks for it */
}

/* Live DSR 2026-12-28 (notes/MENUS.md section 1): with the Start menu open the character runs and the camera turns, no
 * button does anything to it (a held guard drops, a dash falls back to a run). A button held through the close counts
 * as pressed then: L1 guards, R1 attacks, Circle dashes; but the Circle that closed the menu never rolls or steps back,
 * however long it was held. */
void menu_filter_input(Input *in, int seated, int menu)
{
    static int was, circle_used;
    if (seated || menu) {
        const Input k = *in;
        circle_used = k.circle;
        *in = (Input){0};
        if (!seated)
            in->mx = k.mx, in->my = k.my, in->raw_x = k.raw_x, in->raw_y = k.raw_y, in->cx = k.cx, in->cy = k.cy;
        was = 1;
        return;
    }
    if (was && in->r1_held)
        in->r1 = 1;
    was = 0;
    circle_used = circle_used && in->circle;
    in->circle_used = circle_used;
}

/* The option list on the item under the cursor: what can be chosen (the others are struck out, live DSR) */
static int opt_open(int o)
{
    return o > OPT_DROP || (!item_busy() && (o == OPT_USE ? item_usable(cursor_item()) : item_droppable(inv_list[inv_sel])));
}

static void use(int n)
{
    const u32 id = cursor_item();
    set_mode(M_CLOSED);  /* the whole menu goes, then the item asks or is used (live DSR) */
    itemuse_menu(id, n);
}

static void drop(int n)
{
    const int i = inv_list[inv_sel];
    const u32 id = prog.inv[i].id;
    pickup_player_drop(id, n, inv_take(i, n));
    equip_check();
    mode = M_INV;  /* on the same row; the last of a kind gone, the next one is in it */
    inv_build();
}

int menu_warp_sel;

void menu_loaded(void)
{
    pickup_clear();
    menu_warp_sel = 0;
}

static void choose(int o)
{
    const u32 id = cursor_item();
    if (!opt_open(o))
        return;
    qty = 1, confirm_sel = 1;  /* on CANCEL, but for a use */
    switch (o) {
    case OPT_USE:
        if (item_goods_rules(id) & GR_MANY)
            mode = M_QTY, confirm_sel = 0;
        else
            use(1);
        break;
    case OPT_DROP: mode = item_max(id) > 1 ? M_QTY : M_CONFIRM, menu_warp_sel = 1; break;
    case OPT_MOVE: mode = M_MOVE, page = 0; break;  /* (it leaves a page for good: live DSR) */
    case OPT_RESET: mode = M_CONFIRM; break;
    }
}

/* entry i into the grid's slot (-1: empty it), asking first where the ring there breaks when it comes off (live DSR: the
 * Ring of Favor and Protection; the question starts on CANCEL) */
static void equip(int i)
{
    const int slot = EQ_CELLS[eq_sel].slot;
    const ItemRow *r = item_row(equip_item(slot));
    if (r && ITEM_CAT(r->id) == ITEM_ACCESSORY && r->x0) {
        break_from = mode, break_new = i;
        mode = M_BREAK, confirm_sel = 1;
        return;
    }
    equip_set(slot, i);
    mode = M_EQUIP;
}

/* Select: what the numbers of the status screen or of the item's page mean (menuhelp.h); nothing on a list or a text */
static void explain(void)
{
    const u32 id = menu_shown(cursor_item());
    if (mode == M_STATUS)
        help_open(looks ? "R02-05" : "R02-06");
    else if ((mode == M_INV || mode == M_PICK) && id && menu_page_of(item_tab(id), page) == PAGE_STATS)
        help_open(help_layout(mode == M_INV ? HELP_INV : HELP_PICK, id));
}

static void menu_input(u16 hit)
{
    const u16 back = hit & PAD_CIRCLE, ok = hit & PAD_CROSS;
    const int turn = (hit & (PAD_LEFT | PAD_RIGHT)) && !again;  /* OK / CANCEL: held, one step only (live DSR) */
    if (help_on()) {
        help_input(hit);
        return;
    }
    if (hit & PAD_SELECT) {
        explain();
        return;
    }
    if ((mode == M_EQUIP || mode == M_INV || mode == M_STATUS || mode == M_SYSTEM) && (hit & (PAD_L1 | PAD_R1))) {
        enter(menu_move(bar_sel, BAR_N, hit & PAD_R1 ? 1 : -1));
        return;
    }
    if ((mode == M_EQUIP || mode == M_PICK || mode == M_INV || mode == M_MOVE || mode == M_PLACE) && (hit & PAD_TRIANGLE))
        status_page = (status_page + 1) % 3;
    switch (mode) {
    case M_BAR:
        if (hit & (PAD_LEFT | PAD_L1)) bar_sel = menu_move(bar_sel, BAR_N, -1);
        if (hit & (PAD_RIGHT | PAD_R1)) bar_sel = menu_move(bar_sel, BAR_N, 1);
        if (back)
            set_mode(M_CLOSED);
        else if (ok)
            enter(bar_sel);
        break;
    case M_EQUIP:
        if (hit & PAD_UP) eq_sel = eq_move(eq_sel, -1, 0);
        if (hit & PAD_DOWN) eq_sel = eq_move(eq_sel, 1, 0);
        if (hit & PAD_LEFT) eq_sel = eq_move(eq_sel, 0, -1);
        if (hit & PAD_RIGHT) eq_sel = eq_move(eq_sel, 0, 1);
        if (ok) { pick_build(EQ_CELLS[eq_sel].slot); mode = M_PICK, page = 0; }
        else if (back) set_mode(M_BAR);
        else if ((hit & PAD_SQUARE) && equip_item(EQ_CELLS[eq_sel].slot)) equip(-1);
        break;
    case M_PICK:
        menu_list_move(&pick_sel, &pick_top, pick_n, PICK_ROWS, hit);
        if (hit & PAD_SQUARE) page = (page + 1) % menu_pages(item_tab(cursor_item()));
        if (ok && pick_n && pick_inv[pick_sel] != equip_entry(EQ_CELLS[eq_sel].slot))  /* (what it holds already: nothing) */
            equip(pick_inv[pick_sel]);
        else if (back) mode = M_EQUIP;
        break;
    case M_BREAK:
        if (turn) confirm_sel ^= 1;
        if (back || (ok && confirm_sel)) mode = break_from;
        else if (ok) {
            const int slot = EQ_CELLS[eq_sel].slot, gone = equip_entry(slot);
            equip_set(slot, break_new);
            inv_take(gone, 1);
            mode = M_EQUIP;
        }
        break;
    case M_INV:
        if (hit & PAD_LEFT) tab_go(-1);
        if (hit & PAD_RIGHT) tab_go(1);
        if (hit & PAD_SQUARE) page = (page + 1) % menu_pages(inv_tab);
        inv_build();
        menu_list_move(&inv_sel, &inv_top, inv_n, INV_ROWS, hit);
        if (ok && inv_n) mode = M_POPUP;  /* on the entry last chosen, whatever the item (live DSR) */
        if (back) set_mode(M_BAR);
        break;
    case M_POPUP:
        if (hit & PAD_UP) popup_sel = menu_move(popup_sel, OPT_N, -1);
        if (hit & PAD_DOWN) popup_sel = menu_move(popup_sel, OPT_N, 1);
        if (back) mode = M_INV;
        if (ok) choose(popup_sel);
        break;
    case M_QTY:
        if (hit & PAD_UP) qty = 1 + menu_move(qty - 1, prog.inv[inv_list[inv_sel]].num, 1);
        if (hit & PAD_DOWN) qty = 1 + menu_move(qty - 1, prog.inv[inv_list[inv_sel]].num, -1);
        if (turn) confirm_sel ^= 1;
        if (back || (ok && confirm_sel)) mode = M_INV;  /* (past the option list: live DSR) */
        else if (ok && popup_sel == OPT_USE) use(qty);
        else if (ok) drop(qty);
        break;
    case M_CONFIRM:
        if (turn) confirm_sel ^= 1;
        if (back || (ok && confirm_sel)) mode = M_INV;
        else if (ok && popup_sel == OPT_DROP) drop(1);
        else if (ok) { inv_order_reset(); mode = M_INV; inv_build(); }
        break;
    case M_MOVE: case M_PLACE:
        menu_list_move(&inv_sel, &inv_top, inv_n, INV_ROWS, hit);
        if (back) mode = mode == M_PLACE ? M_MOVE : M_INV;
        else if (ok && mode == M_MOVE) move_from = inv_sel, mode = M_PLACE;
        else if (ok) {
            inv_reorder(inv_list, move_from, inv_sel);
            inv_build();
            mode = M_MOVE;  /* another one can follow (live DSR) */
        }
        break;
    case M_STATUS:
        if (hit & PAD_TRIANGLE) looks ^= 1;
        if (back) set_mode(M_BAR);
        break;
    case M_SYSTEM:
        if (hit & PAD_UP) sys_sel = menu_move(sys_sel, 2, -1);
        if (hit & PAD_DOWN) sys_sel = menu_move(sys_sel, 2, 1);
        if (back) set_mode(M_BAR);
        if (ok && sys_sel == 1) { confirm_sel = 1; mode = M_SYS_CONFIRM; }
        break;
    case M_SYS_CONFIRM:
        if (turn) confirm_sel ^= 1;
        if (back) mode = M_SYSTEM;
        if (ok) {
            mode = M_SYSTEM;
            if (!confirm_sel) {  /* Quit Game: DSR saves and returns to the title (no title screen yet: menu-5) */
                save_write(player);
                menu_loaded();
                set_mode(M_CLOSED);
            }
        }
        break;
    }
}

/* What is pressed so soon after the bar comes up is lost (live DSR 2026-12-29: about 10 frames of 60) */
#define BAR_DEAF (10 / 60.0f)

int menu_update(unsigned short pressed, unsigned short held, float dt)
{
    if (player && player->hp <= 0) {  /* dying closes it, nothing else the world does (a hit, a fall): live DSR */
        if (mode != M_CLOSED)
            set_mode(M_CLOSED);
        return 0;
    }
    ui_set_pos(pos_keep);
    static float bar_t;  /* since Start opened the bar */
    bar_t += dt;
    u16 hit = menu_repeat(pressed, held, 0, dt);
    if (mode == M_CLOSED) {
        if (pressed & PAD_START) {
            bar_sel = 0, bar_t = 0;
            set_mode(M_BAR);
        } else if (!drb_screen()[0])  /* (the item get dialog steps its own) */
            drb_step();
        return mode != M_CLOSED;
    }
    const int st = drb_step();
    if (st < 0) {  /* screen failed (logged): give up rather than trap input */
        set_mode(M_CLOSED);
        return 0;
    }
    if (st > 0 && !label_of)
        labels_build();
    chrstat_recalc();  /* level-ups and equipment changes reach combat / the HUD at once */
    if (mode == M_BAR && bar_t < BAR_DEAF)
        pressed = hit = 0;
    static int entries;
    /* The last of an item used up while the inventory is open closes the whole menu, no other screen (live DSR 2026-12-29;
     * ASSUMED: ammunition shot does so too) */
    if (prog.inv_count < entries && (mode == M_PICK || mode == M_BREAK)) {
        const int at = pick_sel, from = pick_top;
        pick_build(EQ_CELLS[eq_sel].slot);
        mode = mode == M_BREAK ? break_from : M_PICK;
        pick_sel = at < pick_n ? at : pick_n ? pick_n - 1 : 0, pick_top = from < pick_sel ? from : pick_sel;
    }
    if (prog.inv_count < entries && IS_INV(mode))
        set_mode(M_CLOSED);
    else if (pressed & PAD_START)  /* Start closes every menu, as in DSR */
        set_mode(M_CLOSED);
    else
        menu_input(hit);
    entries = prog.inv_count;
    prefetch();
    menu_with = mode == M_PICK && pick_n && chrstat_preview(EQ_CELLS[eq_sel].slot, pick_inv[pick_sel], &with) ? &with : NULL;
    return 1;
}

/* ---- drawing ---- */

void menu_show(int root, const char *path, int on)
{
    drb_show(root >= 0 ? drb_find(root, path) : node_of(path), on);
}

/* the thumb: reference capture 2026-11-03, I01 a short one at the top, F04 none. At least 4 px (ASSUMED) */
int menu_scroll_hide(int parent)
{
    int sb = drb_child(parent, "scrollbar");
    drb_show(sb, 0);
    return sb;
}

void menu_scroll_draw(int sb, int top, int shown, int n, int alpha)
{
    const DrbNode *t = drb_node(sb);
    if (!t || n <= shown)
        return;
    float h = t->y1 - t->y0, th = h * shown / n < 4 ? 4 : h * shown / n;
    drb_draw_at(sb, t->x0, t->y0 + (h - th) * top / (n - shown), t->x1 - t->x0, th, alpha);
}

/* R03-02 a question, R03-03 how many, both OK / CANCEL, R03-01 a message. DSR has the 1280 x 720 layout's box centred in
 * its window */
void menu_box(const char *text, int n, int sel) { menu_box_alpha(text, n, sel, 0x80); }
void menu_box_alpha(const char *text, int n, int sel, int alpha)
{
    const int f = node_of(n ? "R03-03" : sel < 0 ? "R03-01" : "R03-02");
    const DrbNode *bg = drb_node(drb_child(f, "R03_bg"));
    if (!bg)
        return;
    const float dx = 320 - (bg->x0 + bg->x1) / 2.0f, dy = 224 - (bg->y0 + bg->y1) / 2.0f;
    drb_place(drb_child(f, "cursor"), drb_child(f, sel > 0 ? "cursor_button0_1" : "cursor_button0_0"));
    drb_draw(f, dx, dy, alpha, NULL, 0);
    drb_text(drb_child(f, "text_message"), dx, dy, text, alpha);
    drb_text(drb_child(f, "text_button0_0"), dx, dy, "OK", alpha);      /* Menu_general_text 3000 / 3001 */
    drb_text(drb_child(f, "text_button0_1"), dx, dy, "CANCEL", alpha);
    if (n) {
        snprintf(vbuf, sizeof vbuf, "%02d", n);
        drb_text(drb_child(f, "text_number"), dx, dy, vbuf, alpha);
    }
}

/* ---- the one-line box: menu.drb R03-22 (YES / NO) or R03-21 (OK) over the bottom of the screen, as wide as its text
 * needs (live DSR) ---- */
#define ASK_Y (562 * 448 / 720.0f)
#define SAY_Y (442 * 448 / 720.0f)
#define SAY_LOW_Y (497 * 448 / 720.0f)  /* a locked door's (live DSR: the text at 536 of 720, a line's place without OK) */
static float box_x, box_y, box_k;
static int box_a;

static void piece(int node, int at)
{
    const DrbNode *n = drb_node(at);
    if (n && node >= 0)
        drb_draw_at(node, box_x + n->x0 * box_k, box_y + n->y0, (n->x1 - n->x0) * box_k, n->y1 - n->y0, box_a);
}

static void centred(int at, const char *s)
{
    const DrbNode *n = drb_node(at);
    if (n)
        hud_text_ex(box_x + (n->x0 + n->x1) * box_k / 2 - hud_text_width(s) / 2,
                    box_y + (n->y0 + n->y1 - hud_line_height()) / 2.0f, s, 0x80, 0x80, 0x80, box_a, 0, 1, 1);
}

void menu_line_box(const char *text, int sel, int alpha)
{
    const int f = node_of(sel < 0 ? "R03-21" : "R03-22");
    const int bg = drb_child(f, "R03_BG_0"), msg = drb_child(f, "text_message"), lines = drb_child(f, "R03_note_line");
    const DrbNode *b = drb_node(bg), *m = drb_node(msg);
    if (f < 0 || !b || !m) {
        static int told;
        if (!told++)
            printf("TEST error menu_line_box: no %s in screen %s\n", sel < 0 ? "R03-21" : "R03-22", drb_screen());
        return;
    }
    const float need = hud_text_width(text) / (m->x1 - m->x0);
    box_k = need > 1 ? need : 1, box_a = alpha;
    box_x = 320 - (b->x0 + b->x1) * box_k / 2, box_y = sel == -1 ? SAY_Y : sel < 0 ? SAY_LOW_Y : ASK_Y;
    piece(bg, bg);
    if (drb_node(lines) && drb_node(lines)->type == DRB_SPRITE)
        piece(lines, lines);
    for (int k = lines + 1; lines >= 0 && k < drb_node(lines)->end; k++)
        piece(k, k);
    piece(drb_child(f, "cursor_ink_0_0"), drb_child(f, sel > 0 ? "cursor_button0_1" : "cursor_button0_0"));
    centred(msg, text);
    centred(drb_child(f, "text_button0_0"), sel < 0 ? "OK" : "YES");  /* Menu_general_text 3000, 3002, 3003 */
    if (sel >= 0)
        centred(drb_child(f, "text_button0_1"), "NO");
}

void menu_icon_at(u32 id, int node)
{
    const DrbNode *n = drb_node(node);
    if (n)
        drb_icon(menu_shown(id), n->x0, n->y0, n->x1 - n->x0, n->y1 - n->y0, 0x80);
}

static void draw_bar(void)
{
    int root = node_of("R00");
    static const char *const ch[BAR_N] = {"changeover_0", "changeover_1", "changeover_2", "changeover_3"};
    int r00 = drb_find(root, "R00-00");
    for (int k = 0; k < BAR_N; k++)
        menu_show(r00, ch[k], k == bar_sel);
    menu_show(r00, "plate_black", 0);
    drb_draw(root, 0, 0, fade_a, menu_tag_text, 0);
    int help = drb_child(drb_find(root, "R04-02"), "text_help0");
    if (help >= 0)
        drb_text(help, 0, 0, bar_help[bar_sel], fade_a);
}

/* The header's four screens: Start_icon_0-3 hold them with the open one in gold; 4-7, the other way round, do not show
 * (live DSR). The attunement slots column: a ring for each slot */
static void shared_parts(void)
{
    const int root = node_of(drb_screen());
    char nm[20];
    for (int k = BAR_N; k < 2 * BAR_N; k++) {
        snprintf(nm, sizeof nm, "Start_icon_%d", k);
        drb_show(drb_child(root, nm), 0);
    }
    menu_slot_rings(drb_child(root, "R02-00"), attunement());
}

void menu_slot_rings(int col, int n)
{
    char nm[20];
    for (int k = 0; k < 12; k++) {
        snprintf(nm, sizeof nm, "icon_frame0_%d", k);
        drb_show(drb_child(col, nm), k < n);
        snprintf(nm, sizeof nm, "icon_plate_0_%d", k);
        drb_show(drb_child(col, nm), 0);  /* (a plate comes with a spell: none can be attuned yet) */
    }
}

/* the R02 character columns: one page at a time (L1 / R1), in the order of DSR's status screen columns: R02-03
 * (level, souls, attributes: the page DSR's inventory and equipment open on, reference capture 2026-11-03), R02-04
 * (HP, stamina, attack, defence), R02-00 (poise, resists) */
static void status_pages(int root)
{
    static const char *const pg[3] = {"R02-03", "R02-04", "R02-00"};
    for (int k = 0; k < 3; k++)
        menu_show(root, pg[k], k == status_page);
}

/* A slot's or row's picture: plate, icon, count and its line, the red seal of what is worn */
void menu_item_button(int b, int i, int with)
{
    const u32 id = i >= 0 ? menu_entry(i)->id : 0;
    if (!id)
        return;
    itempage_item(id, menu_entry(i)->wear, PAGE_LIST);
    drb_draw(drb_child(b, "icon_plate_0"), 0, 0, 0x80, NULL, 0);
    menu_icon_at(id, drb_child(b, "icon"));
    const int tn = drb_child(b, "text_number");
    const char *c = with & BTN_COUNT && drb_node(tn) ? itempage_text(drb_node(tn)->hash) : NULL;
    if (c) {
        drb_draw(drb_child(b, "number_BG"), 0, 0, 0x80, NULL, 0);
        drb_text(tn, 0, 0, c, 0x80);
    }
    if (with & BTN_SEAL && i < INV_MAX && inv_worn(i))
        drb_draw(drb_child(b, "icon_owner0"), 0, 0, 0x80, NULL, 0);
}

/* what the pick list's items are compared with: the slot's, bare hands' Fists, nothing for bare skin; an empty
 * ammunition slot compares nothing (live DSR) */
static void compare(void)
{
    const int slot = EQ_CELLS[eq_sel].slot, i = equip_entry(slot);
    if (i >= 0)
        itempage_compare(prog.inv[i].id, prog.inv[i].wear);
    else if (slot <= EQ_WEP_R2)
        itempage_compare(ITEM_WEAPON | ITEM_FISTS, 0);
    else if (slot >= EQ_HELM && slot <= EQ_LEG)
        itempage_compare(0, 0);
}

/* The page of entry i that takes the list's place */
static const char *const panels[] = {"data_simple_item", "data_simple_arms", "data_simple_armor", "data_simple_arrow",
                                     "data_simple_magic", "data_add_effect"};
static void page_item(int i, int pg)
{
    itempage_item(menu_shown(menu_entry(i)->id), menu_entry(i)->wear, pg);
    if (mode == M_PICK)
        compare();
}

void menu_pages_hide(int lst)
{
    for (unsigned k = 0; k < sizeof panels / sizeof panels[0]; k++)
        menu_show(lst, panels[k], 0);
}

void menu_item_page(int lst, int i, int pg)
{
    const u32 id = menu_shown(menu_entry(i)->id);
    const int tab = item_tab(id), set = itempage_set(id);
    const int pn = drb_child(lst, panels[pg == PAGE_TEXT ? 0 : tab == TAB_WEAPON ? 1 : tab == TAB_ARMOR ? 2 : tab == TAB_AMMO ? 3 : 4]);
    page_item(i, pg);
    if (pg == PAGE_STATS && tab == TAB_WEAPON) {
        static const char *const ic[5] = {"icon_attack_p", "icon_attack_m", "icon_attack_f", "icon_attack_t", "icon_attack_fatal"};
        for (int k = 0; k < 5; k++)
            menu_show(pn, ic[k], set == SET_NORMAL);
        menu_show(pn, "iconset_Bow", set == SET_BOW), menu_show(pn, "iconset_catalyst", set == SET_CAST);
    }
    drb_draw(pn, 0, 0, 0x80, menu_tag_text, 0);
    if (pg != PAGE_TEXT && tab != TAB_SPELL)
        return;
    const char *s = item_text(id);
    const int cap = drb_child(pn, "text_param_caption");
    char line[96];
    for (float y = 0; s && *s && drb_node(cap) && y < drb_node(cap)->y1 - drb_node(cap)->y0; y += 30.6f * 448 / 720) {
        const int n = strcspn(s, "\n");  /* (DSR's line distance, on the panel's rules) */
        snprintf(line, sizeof line, "%.*s", n, s);
        drb_text(cap, 0, y, line, 0x80);
        s += n + (s[n] != 0);
    }
}

/* one list row (list<r> of a data_list): the variant that fits the item kind */
void menu_list_row(int list, int i, int out)  /* out: greyed out */
{
    const u32 id = menu_entry(i)->id;
    static const char *const kinds[] = {"list_item", "list_arms", "list_armor", "list_arrow", "list_magic"};
    int want = 0;
    int tab = item_tab(id);
    if (tab == TAB_WEAPON) want = 1;
    else if (tab == TAB_ARMOR) want = 2;
    else if (tab == TAB_AMMO) want = 3;
    else if (tab == TAB_SPELL) want = 4;
    for (int k = 0; k < 5; k++)
        drb_show(drb_child(list, kinds[k]), k == want);
    drb_show(drb_child(list, "grayout"), out);
    itempage_item(menu_shown(id), menu_entry(i)->wear, PAGE_LIST);
    drb_draw(list, 0, 0, 0x80, menu_tag_text, 0);
}

static void draw_equip(void)
{
    int root = node_of("I02");
    int grid = drb_find(root, "I02-00"), pick = drb_find(root, "I02-02");
    status_pages(root);
    for (int k = 3; k <= 7; k++) {
        char nm[8];
        snprintf(nm, sizeof nm, "I02-0%d", k);
        menu_show(root, nm, 0);
    }
    const int on_grid = mode == M_EQUIP || (mode == M_BREAK && break_from == M_EQUIP);
    drb_show(grid, on_grid);
    for (int i = 0; i < EQ_N; i++)
        menu_show(grid, EQ_CELLS[i].button, 0);  /* (item_button) */
    drb_show(pick, 0);
    drb_place(drb_child(grid, "cursor"), drb_child(grid, EQ_CELLS[eq_sel].cell));
    itempage_item(0, 0, 0);
    drb_draw(root, 0, 0, 0x80, menu_tag_text, 0);
    if (on_grid) {
        for (int i = 0; i < EQ_N; i++)
            menu_item_button(drb_child(grid, EQ_CELLS[i].button), equip_entry(EQ_CELLS[i].slot), BTN_COUNT);
        char nb[64];
        const int slot = EQ_CELLS[eq_sel].slot;
        const u32 id = equip_item(slot) ? menu_shown(equip_item(slot)) : slot <= EQ_WEP_R2 ? ITEM_WEAPON | ITEM_FISTS :
                       slot >= EQ_HELM && slot <= EQ_LEG ? ITEM_PROTECTOR | (ITEM_BARE + 1000 * (slot - EQ_HELM)) : 0;
        drb_text(drb_child(grid, "text_category"), 0, 0, slot_name(slot), 0x80);
        drb_text(drb_child(grid, "text_item-name"), 0, 0, id ? item_name(id, nb, sizeof nb) : "", 0x80);
    } else {  /* M_PICK: the pick list in I02-02's rows */
        drb_show(pick, 1);
        int dl = drb_child(pick, "data_list");
        menu_show(pick, "sort_cursor", 0), menu_show(pick, "sort_list_cursor", 0);
        char cn[16];
        snprintf(cn, sizeof cn, "cursor%d_0", pick_sel - pick_top);
        drb_place(drb_child(pick, "cursor"), pick_n ? drb_child(pick, cn) : -1);
        const int pg = pick_n ? menu_page_of(item_tab(prog.inv[pick_inv[pick_sel]].id), page) : PAGE_LIST;
        /* the row's text cursor, on a page only the icon's. The template sits at row 0's place in DSR */
        snprintf(cn, sizeof cn, "list_cursor%d_0", pick_sel - pick_top);
        drb_place(drb_child(pick, "list_cursor"), pick_n && !pg ? drb_child(pick, cn) : -1);
        menu_pages_hide(pick);  /* they share the list's place: DSR shows one or the other */
        for (int r = 0; r < 5; r++) {  /* rows drawn one by one below (list_row), empty ones not at all */
            char nm[12];
            snprintf(nm, sizeof nm, "list%d", r);
            drb_show(drb_child(dl, nm), 0);
            snprintf(nm, sizeof nm, "button%d_0", r);
            menu_show(pick, nm, 0);
        }
        for (int t = 0; t < 5; t++) {
            char nm[12];
            snprintf(nm, sizeof nm, "data_tab_%d", t);
            menu_show(pick, nm, 0);
        }
        int sb = menu_scroll_hide(pick);
        drb_draw(pick, 0, 0, 0x80, menu_tag_text, 0);
        menu_scroll_draw(sb, pick_top, 5, pick_n, 0x80);
        for (int r = 0; r < 5; r++) {
            char nm[12];
            snprintf(nm, sizeof nm, "list%d", r);
            int ln = drb_child(dl, nm);
            snprintf(nm, sizeof nm, "button%d_0", r);
            int bn = drb_child(pick, nm);
            int k = pick_top + r;
            if (k >= pick_n || ln < 0)
                continue;
            if (!pg)
                menu_list_row(ln, pick_inv[k], 0);
            menu_item_button(bn, pick_inv[k], BTN_COUNT | BTN_SEAL);
        }
        if (pg)
            menu_item_page(pick, pick_inv[pick_sel], pg);
    }
    if (mode == M_BREAK)
        menu_box("This ring breaks when removed.\nOK to unequip this ring?", 0, confirm_sel);  /* Dialogue_ 12040, 12041 */
}

static void draw_inventory(void)
{
    int root = node_of("I01");
    int lst = drb_find(root, "I02-02");  /* -> I01_03: tabs, list, detail */
    status_pages(root);
    for (int k = 4; k <= 9; k++) {
        char nm[8];
        snprintf(nm, sizeof nm, "I01-0%d", k);
        menu_show(root, nm, 0);
    }
    menu_show(root, "I01-01", 0);
    menu_show(lst, "repository_tab_select", 0), menu_show(lst, "repair_tab_select", 0), menu_show(lst, "I01_arrow_test", 0);
    int tabs = drb_child(lst, "tab_select");
    const int moving = mode == M_MOVE || mode == M_PLACE;  /* Change Order: the tabs are out of reach, dimmed */
    for (int t = 0; t < TAB_COUNT; t++) {
        char nm[20];
        snprintf(nm, sizeof nm, "tab_changeover_%d", t);
        menu_show(tabs, nm, t == inv_tab);
        snprintf(nm, sizeof nm, "blackout0_%d", t);
        menu_show(tabs, nm, moving);
    }
    int dl = drb_child(lst, "data_list");
    for (int r = 0; r < 4; r++) {
        char nm[12];
        snprintf(nm, sizeof nm, "list%d", r);
        drb_show(drb_child(dl, nm), 0);
        snprintf(nm, sizeof nm, "button%d_0", r);
        drb_show(drb_child(lst, nm), 0);
    }
    menu_pages_hide(lst);
    const int pg = inv_n ? menu_page_of(inv_tab, page) : PAGE_LIST;
    char tc[20];
    snprintf(tc, sizeof tc, "tab_cursor0_%d", inv_tab);
    drb_place(drb_child(tabs, "tab_cursor"), drb_child(tabs, tc));
    snprintf(tc, sizeof tc, "cursor%d_0", inv_sel - inv_top);
    drb_place(drb_child(lst, "cursor"), inv_n ? drb_child(lst, tc) : -1);
    snprintf(tc, sizeof tc, "list_cursor%d_0", inv_sel - inv_top);
    drb_place(drb_child(lst, "list_cursor"), inv_n && !pg ? drb_child(lst, tc) : -1);
    itempage_item(0, 0, 0);  /* item texts only in the rows drawn below, not in stray template elements */
    int sb = menu_scroll_hide(lst);
    drb_draw(root, 0, 0, 0x80, menu_tag_text, 0);
    menu_scroll_draw(sb, inv_top, 4, inv_n, 0x80);
    const int hk = drb_find(node_of("C07"), "C07-00");  /* I01 has no help line or key guide of its own */
    drb_text(drb_child(hk, "text_help"), 0, 0, menu_tag_text(-1, "lineHelp", 0), 0x80);
    drb_text(drb_child(hk, "text_key-guide"), 0, 0, menu_tag_text(-1, "keyGuide", 0), 0x80);
    for (int r = 0; r < 4; r++) {
        int k = inv_top + r;
        if (k >= inv_n)
            break;
        char nm[12];
        snprintf(nm, sizeof nm, "button%d_0", r);
        menu_item_button(drb_child(lst, nm), inv_list[k], BTN_COUNT | BTN_SEAL);
        snprintf(nm, sizeof nm, "list%d", r);
        if (!pg)
            menu_list_row(drb_child(dl, nm), inv_list[k], mode == M_PLACE && k != move_from && k != inv_sel);  /* (live DSR) */
    }
    if (pg)
        menu_item_page(lst, inv_list[inv_sel], pg);
    if (mode == M_POPUP) {
        int pop = drb_find(root, "I01-01");
        if (pop < 0)
            pop = node_of("I01-01");
        menu_show(pop, "grayout_drop00", !opt_open(OPT_USE)), menu_show(pop, "grayout_drop01", !opt_open(OPT_DROP));
        char nm[12];
        snprintf(nm, sizeof nm, "cursor%d_0", popup_sel);
        drb_place(drb_child(pop, "cursor"), drb_child(pop, nm));
        drb_draw(pop, 0, 0, 0x80, menu_tag_text, 0);
    }
    /* Dialogue_ 11000 .. 11003 */
    if (mode == M_QTY)
        menu_box(popup_sel == OPT_USE ? "Use item.\nSpecify quantity." : "Drop item.\nSpecify quantity.", qty, confirm_sel);
    else if (mode == M_CONFIRM)
        menu_box(popup_sel == OPT_DROP ? "Drop item" : "Reset item order?", 0, confirm_sel);
}

/* Status: DSR's R02 screen (reference capture 2026-11-03: title "Status", the three R02 columns side by side in
 * R02_frame_three), not C01, which is the bonfire's Level Up / Restore Humanity screen. The columns fill through
 * tag_text and their labels as in the inventory's side column. Triangle: the second page, what the character is and
 * wears (live DSR 2026-12-29, notes/MENUS.md section 9). */
static void draw_status(void)
{
    static const char *const values[] = {"R02-03", "R02-04", "R02-00"}, *const made[] = {"T02-00", "T02-03"},
                      *const off[] = {"T02_cover_body", "T02_cover_face", "black_plate_model"};
    const int root = node_of("R02"), list = drb_child(root, "T02_equip_list");
    char nm[20];
    for (int k = 0; k < 3; k++)
        menu_show(root, values[k], !looks), drb_show(drb_child(root, off[k]), 0);  /* (off: the creation screens') */
    for (int k = 0; k < 2; k++)
        menu_show(root, made[k], looks);
    for (int k = 0; k < 12; k++) {  /* the list's attunement slots do not show (live DSR) */
        snprintf(nm, sizeof nm, "icon_frame0_%d", k);
        drb_show(drb_child(list, nm), 0);
        snprintf(nm, sizeof nm, "icon_plate_0_%d", k);
        drb_show(drb_child(list, nm), 0);
    }
    for (int i = 0; i < EQ_N; i++)
        drb_show(drb_child(list, EQ_CELLS[i].button), 0);  /* (menu_item_button) */
    itempage_item(0, 0, 0);
    drb_draw(root, 0, 0, 0x80, menu_tag_text, 0);
    for (int i = 0; i < EQ_N && looks; i++)
        menu_item_button(drb_child(list, EQ_CELLS[i].button), equip_entry(EQ_CELLS[i].slot), 0);
    const DrbNode *plate = looks ? drb_node(drb_child(root, "model_plate")) : NULL;
    if (plate)
        portrait_show(plate->x0, plate->y0, plate->x1, plate->y1, help_on() ? HELP_LIGHT : 1);
}

/* System: DSR's I06 screen (reference capture 2026-11-03: the wide parchment titled "System" over the top of the
 * view, the list centred in it, the world not dimmed: BG_dim off). I06 has three parchments, 6r (PC: 6 rows), 5r and
 * 4r (console); two rows here take the shortest, 4r, with its key guide line _3 (ASSUMED) */
static void draw_system(void)
{
    int root = node_of("I06");
    int lst = drb_find(root, "I06-00");
    menu_show(root, "BG_dim", 0), menu_show(root, "BG", 0), menu_show(root, "BG_2", 0);
    for (int k = 2; k <= 5; k++) {
        char nm[12];
        snprintf(nm, sizeof nm, "button%d_0", k);
        menu_show(lst, nm, 0);
    }
    menu_show(lst, "grayout_loadgame2", 0), menu_show(lst, "grayout_loadgame3", 0);
    menu_show(lst, "text_key-guide", 0), menu_show(lst, "text_key-guide_2", 0);
    char nm[12];
    snprintf(nm, sizeof nm, "button%d_0", sys_sel);
    drb_place(drb_child(lst, "cursor"), drb_child(lst, nm));
    drb_draw(root, 0, 0, 0x80, menu_tag_text, 0);
    drb_text(drb_child(lst, "button0_0"), 0, 0, "Options", 0x80);   /* Ingame_menu 115000 */
    drb_text(drb_child(lst, "button1_0"), 0, 0, "Quit Game", 0x80); /* Ingame_menu 115002 */
    if (mode == M_SYS_CONFIRM)
        menu_box("Are you sure you want to save the game\nand return to Title Menu?", 0, confirm_sel);
}

void menu_draw(const Player *p)
{
    player = p;
    if (p)
        pos_keep[0] = p->pos.x, pos_keep[1] = p->pos.y, pos_keep[2] = p->pos.z;
    if (mode == M_CLOSED || !drb_ready())
        return;
    open_frames += 2;  /* 2 DRB frames (1/60 s) per 30 fps frame */
    fade_a = mode != M_BAR || open_frames >= 10 ? 0x80 : 0x80 * open_frames / 10;
    if (mode != M_BAR)
        shared_parts();
    hud_begin();
    switch (mode) {
    case M_BAR: draw_bar(); break;
    case M_EQUIP: case M_PICK: case M_BREAK: draw_equip(); break;
    case M_INV: case M_POPUP: case M_QTY: case M_CONFIRM: case M_MOVE: case M_PLACE: draw_inventory(); break;
    case M_STATUS: draw_status(); break;
    case M_SYSTEM: case M_SYS_CONFIRM: draw_system(); break;
    }
    if (!help_on())
        portrait_hole();
    help_draw();
    hud_end();
}

int menu_open(void) { return mode != M_CLOSED || gesture_open(); }

void menu_test_cmd(const char *cmd)
{
    static const char *const MODE_NAMES[] = {"closed", "bar", "equip", "pick", "inv", "popup", "qty", "confirm", "move",
                                             "place", "status", "system", "quit", "break"};
    char w[12], name[32], text[48];
    unsigned long id;
    int n, k;
    if (sscanf(cmd, "go %li", (long *)&id) == 1) {
        for (int k = 0; k < pick_n && mode == M_PICK; k++)
            if (prog.inv[pick_inv[k]].id == id) {
                pick_sel = k, pick_top = k < PICK_ROWS ? 0 : k - PICK_ROWS + 1;
                return;
            }
        for (int t = 0; t < TAB_COUNT; t++) {
            inv_tab = t, inv_sel = 0;
            inv_build();
            for (int k = 0; k < inv_n; k++)
                if (prog.inv[inv_list[k]].id == id) {
                    inv_sel = k, inv_top = k < INV_ROWS ? 0 : k - INV_ROWS + 1;
                    return;
                }
        }
        printf("TEST menu go %08lX: FAIL (not held)\n", id);
    } else if (sscanf(cmd, "at %11s %li %d", w, (long *)&id, &n) == 3) {
        const u32 at = cursor_item();
        const int row = mode == M_PICK ? pick_sel : mode == M_EQUIP ? eq_sel : inv_sel;
        printf("TEST menu %s: %s (%s %08X %d)\n", cmd, !strcmp(w, MODE_NAMES[mode]) && at == id && row == n ? "PASS" :
               "FAIL", MODE_NAMES[mode], (unsigned)at, row);
    } else if (sscanf(cmd, "at %11s", w) == 1) {
        printf("TEST menu %s: %s (%s)\n", cmd, !strcmp(w, MODE_NAMES[mode]) ? "PASS" : "FAIL", MODE_NAMES[mode]);
    } else if (sscanf(cmd, "says %31s %47[^\n]", name, text) == 2) {
        /* the item under the cursor on this page: element NAME (text_...), or the character columns' <?NAME?>; TEXT starts
         * with b: in blue, r: in red */
        const int i = mode == M_PICK && pick_n ? pick_inv[pick_sel] : IS_INV(mode) && inv_n ? inv_list[inv_sel] : -1;
        const int item = !strncmp(name, "text_", 5);
        if (item && i >= 0)
            page_item(i, menu_page_of(item_tab(prog.inv[i].id), page));
        const char *s = item ? i >= 0 ? itempage_text(menu_hash(name)) : NULL : menu_tag_text(-1, name, 0);
        char got[64];
        snprintf(got, sizeof got, "%s%s", s && *s == HUD_S_BLUE[0] ? "b:" : s && *s == HUD_S_RED[0] ? "r:" : "",
                 s ? s + (*s == HUD_S_BLUE[0] || *s == HUD_S_RED[0]) : "-");
        got[strcspn(got, HUD_S_PLAIN)] = 0;
        printf("TEST menu says %s %s: %s (%s)\n", name, text, !strcmp(got, text) ? "PASS" : "FAIL", got);
    } else if (sscanf(cmd, "cell %d", &n) == 1 && n >= 0 && n < EQ_N) {
        eq_sel = n;
    } else if (sscanf(cmd, "bar %d", &n) == 1 && mode == M_BAR) {
        bar_sel = n;
    } else if (sscanf(cmd, "qty %d", &n) == 1) {
        printf("TEST menu %s: %s (%d)\n", cmd, mode == M_QTY && qty == n ? "PASS" : "FAIL", qty);
    } else if (sscanf(cmd, "ok %d", &n) == 1) {  /* a box's cursor: 0 OK, 1 CANCEL */
        const int box = mode == M_QTY || mode == M_CONFIRM || mode == M_SYS_CONFIRM || mode == M_BREAK;
        printf("TEST menu %s: %s (%d)\n", cmd, box && confirm_sel == n ? "PASS" : "FAIL", box ? confirm_sel : -1);
    } else if (sscanf(cmd, "row %d", &n) == 1) {
        printf("TEST menu %s: %s (%d, top %d)\n", cmd, inv_sel == n ? "PASS" : "FAIL", inv_sel, inv_top);
    } else if (sscanf(cmd, "can %d %d", &k, &n) == 2) {  /* option K (0 Use Item, 1 Drop) is not struck out: 1 */
        printf("TEST menu %s: %s\n", cmd, IS_INV(mode) && inv_n && opt_open(k) == n ? "PASS" : "FAIL");
    } else if (sscanf(cmd, "help %47[^\n]", text) == 1) {  /* the explanation shown starts with that; -: none is */
        const int ok = !strcmp(text, "-") ? !help_on() : help_on() && !strncmp(help_text(), text, strlen(text));
        printf("TEST menu %s: %s (%.40s)\n", cmd, ok ? "PASS" : "FAIL", help_on() ? help_text() : "-");
    } else if (sscanf(cmd, "ask %d", &n) == 1) {
        printf("TEST menu %s: %s\n", cmd, itemuse_asking() == n ? "PASS" : "FAIL");
    } else {
        printf("TEST menu: FAIL, unknown command '%s'\n", cmd);
    }
}
