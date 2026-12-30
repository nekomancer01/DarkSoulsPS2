/* The bonfire's menus (restmenu.h). Behaviour measured on live DSR, 2026-12-29 (notes/MENUS.md section 8). */
#include <libpad.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "restmenu.h"
#include "menu.h"
#include "menu_i.h"
#include "menuhelp.h"
#include "hud.h"
#include "items.h"
#include "itempage.h"
#include "chrstat.h"
#include "progress.h"
#include "save.h"

enum { R_CLOSED, R_LIST, R_LINE, R_NOTE, R_LEVEL, R_FORGE, R_REPAIR, R_BOX, R_WARP, R_BACK };
#define ROWS 4          /* a list of items shows */
#define LIST_ROWS 11    /* F04's button0_0 .. button10_0 */
#define LIST_BACK 0.43f  /* from its button to the list (live DSR: 26 frames of 60; NO ASSUMED the same) */
#define BOX_FADE 0.25f  /* an answered one-line box fades out */

static int mode;
static const char *const *list;
static int list_n, list_sel;
static const char *line;      /* R_LINE, R_NOTE: the text */
static int line_sel;          /* its cursor, -1: OK alone */
static float back_t;          /* R_BACK: since the button */
static float line_out;        /* > 0: answered, going */
static int out_warp;          /* what goes is Warp's question */
static const char *const *warps;  /* R_WARP: the bonfires' names */
static int warp_n;

/* The box over a screen: what it asks, the cursor (1 CANCEL, where they all start); BOX_SAY: OK alone */
enum { BOX_NONE, BOX_SAY, BOX_ACCEPT, BOX_UNDO, BOX_LEAVE, BOX_FORGE, BOX_REPAIR, BOX_WARP };
static int box, box_sel;
static char box_text[160];

static int sel, top, page;     /* the item lists' cursor, first row and page (Square) */
static u16 inv[INV_MAX + BOX_MAX];  /* menu_entry's; prog.inv indices but in the Bottomless Box */
static int inv_n;
static int kind;               /* R_FORGE: 0 weapons, 1 armour; R_REPAIR, R_BOX: the tab */
static int tab_top[TAB_COUNT];
static int edit;               /* R_BOX: the cursor is on the counts */
static unsigned opened;        /* progress_changes when the box was opened */

static u8 up[ST_COUNT];        /* Level Up: the stats as raised, */
static int lv, left, stat;     /* the level and souls they would leave, the cursor (ST_COUNT: ACCEPT) */
static ChrStats with;          /* what they would give */
static int with_ok;

static int node_of(const char *path) { return drb_find(-1, path); }

static void screen(const char *name)
{
    if (strcmp(drb_screen(), name))
        drb_open(name);
}

/* ---- the list and its lines ---- */

static void to_list(void)
{
    mode = R_LIST, list_sel = 0, box = BOX_NONE, menu_with = NULL, warps = NULL;  /* (always back on its first row, Leave) */
    screen("F04");
}

void restmenu_list(const char *const *rows, int n)
{
    list = rows, list_n = n < LIST_ROWS ? n : LIST_ROWS;
    to_list();
}

static void note(const char *text) { mode = R_NOTE, line = text, line_sel = -1, line_out = 0; }

void restmenu_warps(const char *const *names, int n)
{
    warps = names, warp_n = n, sel = top = 0, mode = R_WARP;
    if (!n)
        note("No bonfires available for warping");  /* Dialogue_ 18001 */
}

void restmenu_say(const char *text) { mode = R_LINE, line = text, line_sel = -1, line_out = 0; }
void restmenu_ask(const char *text) { mode = R_LINE, line = text, line_sel = 1, line_out = 0; }
int restmenu_row(void) { return warps ? sel : list_sel; }
void restmenu_row_set(int row) { list_sel = row; }
int restmenu_open(void) { return mode != R_CLOSED || line_out > 0; }

void restmenu_close(void)
{
    if (restmenu_open())
        drb_close();
    mode = R_CLOSED, line_out = 0, box = BOX_NONE, menu_with = NULL;
    help_close();
}

/* ---- Level Up ---- */

/* Fitted to live DSR's prices at levels 7 to 10, 26 and 81, which it meets to the soul: with x = level + 81,
 * (0.1 + 0.02 x max(x - 92, 0)) x^2 + 1.5, cut */
int restmenu_level_price(int level)
{
    const int x = level + 81, d = x > 92 ? x - 92 : 0;
    return (int)(((long long)(5 + d) * x * x + 75) / 50);
}

static int raised(void) { return memcmp(up, prog.stats, sizeof up) != 0; }
static int can_raise(int s) { return up[s] < 99 && left >= restmenu_level_price(lv); }

static void level_reset(void)
{
    memcpy(up, prog.stats, sizeof up);
    lv = prog.level, left = prog.souls;
}

static void level_input(u16 hit)
{
    if (hit & PAD_UP) stat = menu_move(stat, ST_COUNT + 1, -1);
    if (hit & PAD_DOWN) stat = menu_move(stat, ST_COUNT + 1, 1);
    if (stat < ST_COUNT) {
        if ((hit & PAD_RIGHT) && can_raise(stat))
            left -= restmenu_level_price(lv), lv++, up[stat]++;
        else if ((hit & PAD_LEFT) && up[stat] > prog.stats[stat])
            up[stat]--, lv--, left += restmenu_level_price(lv);
    }
    if (hit & PAD_SQUARE)
        page = (page + 1) % 5;
    const int ask = hit & PAD_CROSS ? BOX_ACCEPT : hit & PAD_CIRCLE ? BOX_LEAVE : hit & PAD_TRIANGLE ? BOX_UNDO : BOX_NONE;
    if (ask && raised()) {
        static const char *const q[] = {"Confirm reinforcement", "Reset reinforcement.\nIs this OK?",
                                        "This will cancel reinforcement.\nIs this OK?"};  /* Dialogue_ 20020 .. 20022 */
        box = ask, box_sel = 1;
        snprintf(box_text, sizeof box_text, "%s", q[ask - BOX_ACCEPT]);
    } else if (ask == BOX_LEAVE)
        to_list();
}

/* ---- the lists of items ---- */

static u32 cur_id(void) { return sel < inv_n ? menu_entry(inv[sel])->id : 0; }

static void list_sort(void)
{
    qsort(inv, inv_n, sizeof inv[0], menu_by_order);
    /* an entry gone, the next one is in its row and the window stays while it is full (live DSR) */
    if (sel >= inv_n)
        sel = inv_n ? inv_n - 1 : 0;
    if (top > inv_n - ROWS)
        top = inv_n > ROWS ? inv_n - ROWS : 0;
}

/* the Bottomless Box: what is held and what is stored in one list, a stack of both in one row */
static void box_build(void)
{
    for (int i = 0; i < prog.inv_count; i++) {
        const u32 id = prog.inv[i].id;
        if (item_tab(id) == kind && (ITEM_CAT(id) != ITEM_GOODS || item_goods_flags(id) & IF_DEPOSIT))
            inv[inv_n++] = i;
    }
    for (int b = 0; b < prog.box_count; b++) {
        const u32 id = prog.box[b].id;
        if (item_tab(id) == kind && (item_max(id) <= 1 || !inv_count(id)))
            inv[inv_n++] = INV_MAX + b;
    }
    list_sort();
}

static void list_build(void)
{
    inv_n = 0;
    if (mode == R_BOX) {
        box_build();
        return;
    }
    for (int i = 0; i < prog.inv_count; i++) {
        const u32 id = prog.inv[i].id;
        u32 mat;
        int n;
        if (ITEM_CAT(id) == (kind ? ITEM_PROTECTOR : ITEM_WEAPON) &&
            (mode == R_FORGE ? item_forge(id, &mat, &n) : prog.inv[i].wear > 0 && item_dur_max(id) != 0))
            inv[inv_n++] = i;
    }
    list_sort();
}

/* What the item in row k costs: souls, *mat x *n; what is short of it: 1 souls, 2 materials */
static int price(int k, int *souls, u32 *mat, int *n)
{
    const InvItem *e = &prog.inv[inv[k]];
    const ItemRow *r = item_row(e->id);
    *mat = 0, *n = 0, *souls = 0;
    if (!r)
        return 1;
    if (mode == R_REPAIR) {
        *souls = item_fix_price(r, e->wear);
        return prog.souls < *souls;
    }
    item_forge(e->id, mat, n);
    *souls = r->price;
    return prog.souls < *souls ? 1 : inv_count(*mat) < *n ? 2 : 0;
}

static void say(const char *text)
{
    box = BOX_SAY, box_sel = -1;
    snprintf(box_text, sizeof box_text, "%s", text);
}

static void choose(void)
{
    int souls, n;
    u32 mat;
    char a[64], b[64];
    const u32 id = cur_id();
    const int no = price(sel, &souls, &mat, &n);
    if (!item_row(id))
        return;  /* (its price is not here yet) */
    if (mode == R_REPAIR && !item_fixable(id))
        say("Cannot repair crystal weapon");  /* Dialogue_ 31003 */
    else if (no)
        say(no == 1 ? "Insufficient souls" : "Insufficient materials");  /* 31001, 32001, 32002 */
    else if (mode == R_REPAIR) {
        box = BOX_REPAIR, box_sel = 1;
        snprintf(box_text, sizeof box_text, "Repair for %d souls?", souls);  /* 31000 */
    } else {
        box = BOX_FORGE, box_sel = 1;
        snprintf(box_text, sizeof box_text, "Reinforce %s\ninto %s?", item_name(id, a, sizeof a),
                 item_name(id + 1, b, sizeof b));  /* 32000, 32012 */
    }
}

static void tab_go(int n, int d)
{
    const int row = sel - top;
    tab_top[kind] = top;
    kind = menu_move(kind, n, d);
    top = tab_top[kind], sel = top + row;
    list_build();
}

static void items_input(u16 hit)
{
    if (mode == R_REPAIR && (hit & (PAD_LEFT | PAD_RIGHT)))
        tab_go(2, hit & PAD_RIGHT ? 1 : -1);
    if (hit & PAD_SQUARE)
        page = (page + 1) % (mode == R_FORGE ? 2 : 3);
    menu_list_move(&sel, &top, inv_n, ROWS, hit);
    if (hit & PAD_CIRCLE)
        to_list();
    else if ((hit & PAD_CROSS) && inv_n)
        choose();
}

/* ---- the Bottomless Box ---- */

/* a row's entry in the box, -1 none; how many are held and stored */
static int stored_at(int k) { return inv[k] >= INV_MAX ? inv[k] - INV_MAX : box_find(prog.inv[inv[k]].id); }
static int held(int k) { return inv[k] < INV_MAX ? prog.inv[inv[k]].num : 0; }
static int stored(int k) { return stored_at(k) >= 0 ? prog.box[stored_at(k)].num : 0; }

static void box_input_row(u16 hit)
{
    const int put = hit & PAD_R3 ? 999 : hit & (edit ? PAD_R1 | PAD_RIGHT : PAD_R1) ? 1 : 0;
    const int take = hit & PAD_L3 ? 999 : hit & (edit ? PAD_L1 | PAD_LEFT : PAD_L1) ? 1 : 0;
    if (!inv_n)
        return;
    if (put && held(sel) && box_put(inv[sel], put))
        list_build();
    else if (!put && take && stored(sel) && box_take(stored_at(sel), take))
        list_build();
}

static void store_input(u16 hit)
{
    if (!edit && (hit & (PAD_LEFT | PAD_RIGHT))) {
        tab_go(TAB_COUNT, hit & PAD_RIGHT ? 1 : -1);
        if (page >= menu_pages(kind))
            page = menu_pages(kind) - 1;
    }
    if (hit & PAD_SQUARE)
        page = (page + 1) % menu_pages(kind);
    menu_list_move(&sel, &top, inv_n, ROWS, hit);
    box_input_row(hit);
    if ((hit & PAD_CROSS) && inv_n)
        edit = 1;
    else if ((hit & PAD_CIRCLE) && edit)
        edit = 0;
    else if (hit & PAD_CIRCLE) {
        if (opened != progress_changes())
            save_request();
        to_list();
    }
}

/* ---- Warp: the bonfires ---- */

static void warp_input(u16 hit)
{
    if (hit & PAD_UP) sel = menu_move(sel, warp_n, -1);
    if (hit & PAD_DOWN) sel = menu_move(sel, warp_n, 1);
    if ((hit & PAD_L2) && sel) sel--;  /* (one row, no further than the ends: live DSR) */
    if ((hit & PAD_R2) && sel < warp_n - 1) sel++;
    if (sel < top) top = sel;
    if (sel > top + LIST_ROWS - 1) top = sel - LIST_ROWS + 1;
    if (hit & PAD_CIRCLE)
        to_list();
    else if (hit & PAD_CROSS) {
        box = BOX_WARP, box_sel = menu_warp_sel;
        snprintf(box_text, sizeof box_text, "Warp to selected bonfire");  /* Dialogue_ 18000 */
    }
}

/* ---- the boxes over a screen ---- */

static int answer(void)  /* OK */
{
    int souls, n;
    u32 mat;
    switch (box) {
    case BOX_ACCEPT:
        memcpy(prog.stats, up, sizeof up);
        prog.level = lv, prog.souls = left;
        progress_touch();
        save_request();
        break;
    case BOX_UNDO: level_reset(); break;
    case BOX_LEAVE: to_list(); break;
    case BOX_REPAIR:
        price(sel, &souls, &mat, &n);
        prog.souls -= souls;
        inv_repair(inv[sel]);
        list_build();
        break;
    case BOX_FORGE: {
        char a[64], b[64];
        const u32 id = cur_id();
        price(sel, &souls, &mat, &n);
        prog.souls -= souls;
        inv_reinforce(inv[sel]);
        inv_add(mat, -n);
        list_build();
        item_name(id, a, sizeof a), item_name(id + 1, b, sizeof b);
        say("");
        snprintf(box_text, sizeof box_text, "%s\nreinforced into %s.", a, b);  /* 32020, 32023 */
        break;
    }
    case BOX_WARP:
        mode = R_CLOSED, line_out = BOX_FADE, out_warp = 1;
        return REST_WARP;
    }
    return REST_NONE;
}

static int box_input(u16 hit)
{
    if (box_sel >= 0 && !menu_again() && (hit & (PAD_LEFT | PAD_RIGHT)))
        box_sel ^= 1;
    if (!(hit & (PAD_CROSS | PAD_CIRCLE)))
        return REST_NONE;
    const int was = box;
    const int ev = (hit & PAD_CROSS) && !box_sel ? answer() : REST_NONE;
    if (box == was)
        box = BOX_NONE;
    return ev;
}

/* ---- once a frame ---- */

void restmenu_go(int what)
{
    page = sel = top = box = edit = kind = 0;
    memset(tab_top, 0, sizeof tab_top);
    if (what == REST_LEVEL) {
        mode = R_LEVEL, stat = 0;
        level_reset();
        screen("C01");
        return;
    }
    if (what == REST_BOX) {
        mode = R_BOX, opened = progress_changes();
        list_build();
        screen("C07");
        return;
    }
    mode = what == REST_REPAIR ? R_REPAIR : R_FORGE, kind = what == REST_ARMOR;
    list_build();
    if (!inv_n && what == REST_REPAIR)
        kind = 1, list_build();  /* (on the first tab that holds something) */
    if (!inv_n) {
        note(what == REST_REPAIR ? "No equipment requires repair" : what == REST_WEAPON ? "No weapons for reinforcement" :
             "No armor for reinforcing");  /* Dialogue_ 31002, 32003, 32010 */
        return;
    }
    screen(what == REST_REPAIR ? "S01" : "S02");
}

static const int LV_SLOT[4] = {EQ_WEP_R1, EQ_WEP_R2, EQ_WEP_L1, EQ_WEP_L2};  /* Level Up's pages 1 .. 4 */

/* Select: what the numbers of Level Up or of an item's page mean (menuhelp.h). Reinforce's key guide does not name it, but it
 * works there too (live DSR 2026-12-29) */
static void explain(void)
{
    if (mode == R_LEVEL && !page)
        help_open("C01-05");
    else if (mode == R_LEVEL) {
        const u32 id = equip_item(LV_SLOT[page - 1]);
        help_open(help_layout(HELP_LEVEL, id ? id : ITEM_WEAPON | ITEM_FISTS));
    } else if (mode == R_FORGE && page && inv_n)
        help_open(help_layout(HELP_FORGE, cur_id()));
}

static int line_input(u16 hit)
{
    if (line_sel >= 0 && !menu_again() && (hit & (PAD_LEFT | PAD_RIGHT)))
        line_sel ^= 1;
    if (!(hit & (PAD_CROSS | PAD_CIRCLE)))
        return REST_NONE;
    if (mode == R_LINE)
        line_out = BOX_FADE, out_warp = 0;
    if (line_sel == 0 && (hit & PAD_CROSS)) {
        mode = R_CLOSED;
        return REST_YES;
    }
    mode = R_BACK, back_t = 0;
    return REST_NONE;
}

/* the cards of the rows shown and of the next ones either way */
static void prefetch(void)
{
    if (mode != R_FORGE && mode != R_REPAIR && mode != R_BOX)
        return;
    for (int d = 0; d < 2 * ROWS; d++)
        if (top + d < inv_n)
            item_want(menu_entry(inv[top + d])->id);
    for (int d = 1; d <= ROWS && top - d >= 0; d++)
        item_want(menu_entry(inv[top - d])->id);
    if (page && cur_id())
        item_text(cur_id());
}

int restmenu_update(u16 pressed, u16 held, float dt)
{
    const u16 hit = menu_repeat(pressed, held, mode == R_BOX ? PAD_L1 | PAD_R1 : 0, dt);
    int ev = REST_NONE;
    if (line_out > 0 && (line_out -= dt) <= 0 && mode == R_CLOSED)
        drb_close();
    if (drb_step() < 0) {  /* a screen failed (logged): not to trap the player */
        restmenu_close();
        return REST_BACK;
    }
    if (mode == R_CLOSED)
        return REST_NONE;
    chrstat_recalc();  /* what was raised, reinforced or repaired counts at once */
    if (box)
        ev = box_input(hit);
    else if (help_on())
        help_input(hit);
    else if (hit & PAD_SELECT)
        explain();
    else
        switch (mode) {
        case R_BACK:
            if ((back_t += dt) >= LIST_BACK)
                to_list();
            break;
        case R_LIST:
            if (hit & PAD_UP) list_sel = menu_move(list_sel, list_n, -1);
            if (hit & PAD_DOWN) list_sel = menu_move(list_sel, list_n, 1);
            if (hit & PAD_CIRCLE) {
                restmenu_close();
                ev = REST_BACK;
            } else if (hit & PAD_CROSS)
                ev = REST_PICK;
            break;
        case R_LINE: case R_NOTE: ev = line_input(hit); break;
        case R_LEVEL: level_input(hit); break;
        case R_FORGE: case R_REPAIR: items_input(hit); break;
        case R_BOX: store_input(hit); break;
        case R_WARP: warp_input(hit); break;
        }
    if (mode == R_LEVEL)
        with_ok = chrstat_preview_stats(up, &with);
    prefetch();
    return ev;
}

/* ---- drawing ---- */

static char tbuf[64];
static const char *num(const char *colour, int v)
{
    snprintf(tbuf, sizeof tbuf, "%s%d", colour, v);
    return tbuf;
}

static int is(int node, const char *name) { return drb_node(node) && drb_node(node)->hash == menu_hash(name); }

static void draw_list(const char *const *text, int n, int at, int first)
{
    const int root = node_of("F04-01");
    char nm[24];
    snprintf(nm, sizeof nm, "cursor%d_0", at - first);
    drb_place(drb_child(root, "cursor"), drb_child(root, nm));
    const int sb = menu_scroll_hide(root);
    itempage_item(0, 0, 0);
    drb_draw(root, 0, 0, 0x80, menu_tag_text, 0);
    menu_scroll_draw(sb, first, LIST_ROWS, n, 0x80);
    for (int k = 0; k < LIST_ROWS && first + k < n; k++) {
        snprintf(nm, sizeof nm, "button%d_0", k);
        drb_text(drb_child(root, nm), 0, 0, text[first + k], 0x80);
    }
}

/* the texts all of these screens have */
static const char *common_text(int node, const char *tag, const char *help, const char *keys)
{
    if (tag && !strcmp(tag, "lineHelp"))
        return help;
    if (tag && !strcmp(tag, "keyGuide"))
        return box ? "" : help_on() ? HELP_KEYS : keys;  /* (none under a box: live DSR) */
    return menu_tag_text(node, tag, 0);
}

/* Level Up's texts: its own tags, then the characters' values as they are and (lvUp...) as they would be */
static const struct { const char *tag; u8 st; } LV_STAT[] = {
    {"lvUpPcVitality", ST_VIT}, {"lvUpPcWill", ST_ATT}, {"lvUpPcEndur", ST_END}, {"lvUpPcStrength", ST_STR},
    {"lvUpPcDexter", ST_DEX}, {"lvUpPcDurability", ST_RES}, {"lvUpPcIntellect", ST_INT}, {"lvUpPcForce", ST_FAI}};
static const struct { const char *tag, *now; } LV_VALUE[] = {
    {"lvUpPcMaxHp", "pcMaxHp"}, {"lvUpPcMaxStamina", "pcMaxStamina"}, {"lvUpMaxEquipWeight", "maxEquipWeight"},
    {"lvUpAtkR1", "atckR1"}, {"lvUpAtkR2", "atckR2"}, {"lvUpAtkL1", "atckL1"}, {"lvUpAtkL2", "atckL2"},
    {"lvUpDefPhysicalTotal", "defPhysicalTotal"}, {"lvUpDefBlunt", "defBluntTotal"}, {"lvUpDefCut", "defCutTotal"},
    {"lvUpDefStab", "defStabTotal"}, {"lvUpDefMagicTotal", "defMagicTotal"}, {"lvUpDefFireTotal", "defFireTotal"},
    {"lvUpDefThunderboltTotal", "defThunderboltTotal"}, {"lvUpResistBleedingTotal", "resistBleedingTotal"},
    {"lvUpResistPoisonTotal", "resistPoisonTotal"}, {"lvUpResistPlagueTotal", "resistPlagueTotal"},
    {"lvUpResistCurseTotal", "resistCurseTotal"}, {"lvUpPcItemOccur", "pcItemOccur"},
    {"lvUpDefSAToughnessTotal", "defSAToughnessTotal"}, {"lvUpPcHeroic", "pcHeroic"}};

/* the weapon pages: the weapon in slot page - 1; its panel's rows, below the row of its own that a bow or catalyst has */
static const char *level_weapon_text(int node, const char *tag)
{
    static const char *const row[6] = {"text_param_attack_p", "text_param_attack_m", "text_param_attack_f",
                                       "text_param_attack_t", "text_param_attack_d", "text_param_attack_m_d"};
    const int slot = LV_SLOT[page - 1], i = equip_entry(slot);
    const u32 id = i >= 0 ? prog.inv[i].id : ITEM_WEAPON | ITEM_FISTS;
    const int wear = i >= 0 ? prog.inv[i].wear : 0, first = itempage_set(id) != SET_NORMAL;
    char nm[40];
    itempage_item(id, wear, PAGE_STATS);
    if (is(node, "text_arms_attribute"))
        return itempage_attack_type();
    if (is(node, "text_param_durable_0"))
        return num("", item_dur_max(id) - wear);
    if (is(node, "text_param_durable_1"))
        return num("", item_dur_max(id));
    if (is(node, "text_param_durable_2"))
        return "/";
    if (is(node, "text_param_attack_c_add") || is(node, "text_param_attack_r_add"))
        return itempage_text(menu_hash("text_param_attack_p_add"));
    for (int k = 0; k < 6; k++) {
        const int own = k < 5 && is(node, row[k]);
        snprintf(nm, sizeof nm, "%s_add", k < 5 ? row[k] : "text_param_attack_c");
        const int add = is(node, nm);
        snprintf(nm, sizeof nm, "%s_add_after", k < 5 ? row[k] : "text_param_attack_c");
        const int then = is(node, nm);
        if (!own && !add && !then)
            continue;
        const int r = k < 5 ? k + first : 0;
        snprintf(nm, sizeof nm, "%s%s", row[r], own ? "" : "_add");
        const char *s = itempage_text(menu_hash(nm));
        if (!then || !s)
            return s;
        const int now = atoi(s);
        u8 was[ST_COUNT];
        memcpy(was, prog.stats, sizeof was);
        memcpy(prog.stats, up, sizeof was);
        s = itempage_text(menu_hash(nm));
        memcpy(prog.stats, was, sizeof was);
        const int v = s ? atoi(s) : 0;
        char t[16];
        snprintf(t, sizeof t, "%s", s ? s : "");
        snprintf(tbuf, sizeof tbuf, "%s%s", better(v, now, 0), t);
        return tbuf;
    }
    const char *s = itempage_text(drb_node(node)->hash);
    return s ? s : menu_tag_text(node, tag, 0);
}

static const char *level_text(int node, const char *tag, void *ctx)
{
    (void)ctx;
    if (tag) {
        for (unsigned k = 0; k < sizeof LV_STAT / sizeof LV_STAT[0]; k++)
            if (!strcmp(tag, LV_STAT[k].tag))
                return num(up[LV_STAT[k].st] > prog.stats[LV_STAT[k].st] ? HUD_S_BLUE : "", up[LV_STAT[k].st]);
        if (!strcmp(tag, "lvUpPcLevel"))
            return num(lv > prog.level ? HUD_S_BLUE : "", lv);
        if (!strcmp(tag, "lvUpAfterSouls"))
            return num("", left);
        if (!strcmp(tag, "lvUpCostSouls"))
            return num(left < restmenu_level_price(lv) ? HUD_S_RED : "", restmenu_level_price(lv));
        if (!strcmp(tag, "lvUpMagicSlotNum")) {
            const int now = menu_attune_slots(prog.stats[ST_ATT]), then = menu_attune_slots(up[ST_ATT]);
            return num(then > now ? HUD_S_BLUE : "", then + chr_stats.ring_slots);
        }
        for (unsigned k = 0; k < sizeof LV_VALUE / sizeof LV_VALUE[0]; k++)
            if (!strcmp(tag, LV_VALUE[k].tag)) {
                menu_with = with_ok ? &with : NULL;
                const char *s = menu_tag_text(node, LV_VALUE[k].now, 0);
                menu_with = NULL;
                return s;
            }
    }
    if (page && strcmp(tag ? tag : "", "lineHelp") && strcmp(tag ? tag : "", "keyGuide") && drb_node(node)) {
        const int panel = drb_find(node_of("C01"), "C01-04");
        if (node > panel && node < drb_node(panel)->end)
            return level_weapon_text(node, tag);
    }
    return common_text(node, tag, "Select a parameter to boost",  /* Single_line_help_ 20000 */
                       "D-pad:Select/Change " HUD_S_CROSS ":Enter " HUD_S_CIRCLE ":Exit " HUD_S_SQUARE ":Toggle Display "
                       HUD_S_TRIANGLE ":Initialize SELECT:Explanation");
}

static void draw_level(void)
{
    static const char *const panel[] = {"data_simple_status", "data_simple_arms", "data_simple_bow", "data_simple_catalyst"};
    const int root = node_of("C01"), col = drb_find(root, "C01-03"), right = drb_find(root, "C01-04");
    int show = 0;
    if (page) {
        const u32 id = equip_item(LV_SLOT[page - 1]);
        const int set = itempage_set(id);
        show = set == SET_BOW ? 2 : set == SET_CAST ? 3 : 1;
    }
    for (int k = 0; k < 4; k++)
        drb_show(drb_child(right, panel[k]), k == show);
    drb_show(drb_child(root, "C01_category_human"), 0);
    char nm[24];
    for (int k = 0; k < 10; k++) {
        snprintf(nm, sizeof nm, "arrow%d_0", k);
        const int a = drb_child(col, nm);
        drb_show(a, k == stat && stat < ST_COUNT);
        if (k == stat && stat < ST_COUNT)
            drb_show(drb_child(a, "arrow_left"), up[k] > prog.stats[k]), drb_show(drb_child(a, "arrow_right"), can_raise(k));
    }
    snprintf(nm, sizeof nm, "cursor0_%d", stat);
    drb_place(drb_child(col, "cursor0"), stat < ST_COUNT ? drb_child(col, nm) : -1);
    drb_place(drb_child(col, "cursor1"), stat < ST_COUNT ? -1 : drb_child(col, "cursor1_0"));
    menu_slot_rings(drb_child(right, panel[0]), menu_attune_slots(prog.stats[ST_ATT]) + chr_stats.ring_slots);
    itempage_item(0, 0, 0);
    drb_draw(root, 0, 0, 0x80, level_text, 0);
}

/* Reinforce: the box with the souls and the material of the item under the cursor */
static const char *forge_text(int node, const char *tag, void *ctx)
{
    (void)ctx;
    int souls = 0, n = 0;
    u32 mat = 0;
    if (tag && !strcmp(tag, "title"))
        return kind ? "Forge Armor" : "Forge Weapons";
    if (is(node, "text_soul"))
        return num("", prog.souls);
    if (is(node, "text_cost") || is(node, "text_param_item0") || is(node, "text_item0") || is(node, "text_has_item0") ||
        is(node, "text")) {
        if (!inv_n || !item_row(cur_id()))
            return NULL;
        price(sel, &souls, &mat, &n);
        return is(node, "text_cost") ? num(prog.souls < souls ? HUD_S_RED : "", souls) :
               is(node, "text_param_item0") ? item_name(mat, tbuf, sizeof tbuf) :
               is(node, "text_item0") ? num("", n) :
               is(node, "text") ? "/" : num(inv_count(mat) < n ? HUD_S_RED : "", inv_count(mat));
    }
    return common_text(node, tag, kind ? "Select armor to reinforce" : "Select weapon to reinforce",
                       "D-pad:Select " HUD_S_CROSS ":Enter " HUD_S_CIRCLE ":Back " HUD_S_SQUARE ":Toggle Display");
}

/* The before / after page: S02_param_<a>_<b> by the text of an item's page */
static const struct { u8 armour, a, b; const char *text; } CELL[] = {
    {0, 0, 0, "text_param_attack_p"}, {0, 0, 1, "text_param_attack_m"}, {0, 0, 2, "text_param_attack_f"},
    {0, 0, 3, "text_param_attack_t"}, {0, 0, 4, "text_param_attack_d"}, {0, 0, 5, "text_param_attack_m_d"},
    {0, 1, 0, "text_param_attack_p_add"}, {0, 1, 1, "text_param_attack_m_add"}, {0, 1, 2, "text_param_attack_f_add"},
    {0, 1, 3, "text_param_attack_t_add"}, {0, 1, 4, "text_param_attack_d_add"}, {0, 1, 5, ""},
    {0, 2, 0, "text_param_Bonus_strength"}, {0, 2, 1, "text_param_Bonus_agility"}, {0, 2, 2, "text_param_Bonus_magic"},
    {0, 2, 3, "text_param_Bonus_faith"}, {0, 3, 0, "text_param_proper_strength1"}, {0, 3, 1, "text_param_proper_agility1"},
    {0, 3, 2, "text_param_proper_magic1"}, {0, 3, 3, "text_param_proper_faith1"}, {0, 4, 0, "text_param_p_cut"},
    {0, 4, 1, "text_param_m_cut"}, {0, 4, 2, "text_param_f_cut"}, {0, 4, 3, "text_param_t_cut"},
    {0, 4, 4, "text_param_receive"}, {0, 5, 0, "text_param_proper_strength"}, {0, 5, 1, "text_param_proper_agility"},
    {0, 5, 2, "text_param_proper_magic"}, {0, 5, 3, "text_param_proper_faith"}, {0, 6, 0, "text_param_durable"},
    {0, 7, 0, "text_param_weight"},
    {1, 0, 0, "text_param_defense_p"}, {1, 0, 1, "text_param_defense_d"}, {1, 0, 2, "text_param_defense_z"},
    {1, 0, 3, "text_param_defense_s"}, {1, 0, 4, "text_param_defense_m"}, {1, 0, 5, "text_param_defense_f"},
    {1, 0, 6, "text_param_defense_t"}, {1, 1, 0, "text_param_tolerance_sa"}, {1, 1, 1, "text_param_tolerance_Hemor"},
    {1, 1, 2, "text_param_tolerance_pois"}, {1, 1, 3, "text_param_tolerance_Curse"}, {1, 2, 0, "text_param_durable"},
    {1, 3, 0, "text_param_weight"}};
#define CELL_N (int)(sizeof CELL / sizeof CELL[0])

static const char *cell_text(int k, int after)
{
    const u32 id = cur_id();
    const int need = !CELL[k].armour && CELL[k].a == 5, dur = !strcmp(CELL[k].text, "text_param_durable");
    itempage_item(id + after, 0, PAGE_STATS);
    if (after && !need)
        itempage_compare(id, 0);
    if (dur)
        return snprintf(tbuf, sizeof tbuf, kind ? "%d.0" : "%d", item_dur_max(id)), tbuf;  /* (live DSR) */
    const char *s = itempage_text(menu_hash(CELL[k].text));
    if (s && !strcmp(CELL[k].text, "text_param_tolerance_sa")) {  /* (poise alone without its tenth) */
        snprintf(tbuf, sizeof tbuf, "%s", s);
        tbuf[strcspn(tbuf, ".")] = 0;
        return tbuf;
    }
    return s;
}

static void forge_page(int pg)
{
    const int pn = drb_child(pg, kind ? "data_simple_armor" : "data_simple_arms"), set = itempage_set(cur_id());
    char nm[24];
    drb_show(drb_child(pg, "data_simple_arms"), !kind), drb_show(drb_child(pg, "data_simple_armor"), kind);
    menu_show(pg, "list_cost0", 0), menu_show(pg, "BG1", 0);  /* (left off the screen in menu.drb) */
    if (!kind) {
        static const char *const ic[5] = {"icon_attack_p", "icon_attack_m", "icon_attack_f", "icon_attack_d", "icon_attack_fatal"};
        for (int k = 0; k < 5; k++)
            menu_show(pn, ic[k], set == SET_NORMAL);
        menu_show(pn, "iconset_Bow", set == SET_BOW), menu_show(pn, "iconset_catalyst", set == SET_CAST);
    }
    for (int k = 0; k < CELL_N; k++)
        if (CELL[k].armour == kind) {
            snprintf(nm, sizeof nm, "S02_param_%d_%d", CELL[k].a, CELL[k].b);
            drb_show(drb_child(pn, nm), cell_text(k, 0) != NULL);
        }
    itempage_item(cur_id() + 1, 0, PAGE_STATS);  /* (titled as what it becomes) */
    drb_draw(pg, 0, 0, 0x80, forge_text, 0);
    for (int k = 0; k < CELL_N; k++)
        if (CELL[k].armour == kind) {
            snprintf(nm, sizeof nm, "S02_param_%d_%d", CELL[k].a, CELL[k].b);
            const int c = drb_child(pn, nm);
            for (int after = 0; after < 2; after++) {
                const char *s = cell_text(k, after);
                if (s)
                    drb_text(drb_child(c, after ? "text_param_after" : "text_param_before"), 0, 0, s, 0x80);
            }
        }
}

static void forge_row(int rows, int r, int i, int out)
{
    static const char *const kinds[3] = {"S02_list_arms", "S02_list_armor", "S02_list_arrow"};
    char nm[28];
    for (int after = 0; after < 2; after++) {
        snprintf(nm, sizeof nm, "S02_%s_list_set%d", after ? "after" : "before", r);
        const int n = drb_child(rows, nm);
        for (int k = 0; k < 3; k++)
            drb_show(drb_child(n, kinds[k]), k == kind);
        drb_show(drb_child(n, "grayout"), out);
        itempage_item(prog.inv[i].id + after, 0, PAGE_LIST);
        drb_draw(n, 0, 0, 0x80, forge_text, 0);
    }
}

static void draw_forge(void)
{
    const int root = node_of("S02"), lst = drb_find(root, "S02-06"), pg = drb_find(root, "S02-07");
    const int tabs = drb_find(root, "S02-05"), rows = drb_child(lst, "data_list");
    const int on_page = page && inv_n;
    char nm[28];
    drb_show(lst, 0), drb_show(pg, 0), menu_show(root, "S02-09", 0);
    /* one tab, in the first place whichever it is */
    for (int k = 0; k < 2; k++) {
        snprintf(nm, sizeof nm, "ItemIcon0_%d", k);
        menu_show(tabs, nm, 0);
        snprintf(nm, sizeof nm, "tab_changeover_%d", k);  /* (the grey ones: here the names are the other way round) */
        menu_show(tabs, nm, 0);
    }
    drb_place(drb_child(tabs, "tab_cursor"), drb_child(tabs, "tab_cursor0_0"));
    itempage_item(0, 0, 0);
    drb_draw(root, 0, 0, 0x80, forge_text, 0);
    snprintf(nm, sizeof nm, "ItemIcon0_%d", kind);
    const DrbNode *t = drb_node(drb_child(tabs, nm)), *t0 = drb_node(drb_child(tabs, "ItemIcon0_0"));
    if (t && t0)
        drb_draw_at(drb_child(tabs, nm), t0->x0, t0->y0, t->x1 - t->x0, t->y1 - t->y0, 0x80);
    if (on_page) {
        forge_page(pg);
        return;
    }
    for (int r = 0; r < ROWS; r++) {
        for (int after = 0; after < 2; after++) {
            snprintf(nm, sizeof nm, "S02_%s_list_set%d", after ? "after" : "before", r);
            menu_show(rows, nm, 0);
        }
        snprintf(nm, sizeof nm, "S02_list_cost%d", r);
        menu_show(rows, nm, 0);
        snprintf(nm, sizeof nm, "button%d_0", r);
        menu_show(lst, nm, 0);
        snprintf(nm, sizeof nm, "S02_arrow%d", r);  /* an empty row has none */
        menu_show(rows, r ? nm : "S02_arrow", top + r < inv_n);
    }
    menu_show(rows, "S02_list_cost_bg", 0);
    snprintf(nm, sizeof nm, "list_cursor%d_0", sel - top);
    drb_place(drb_child(lst, "list_cursor"), inv_n ? drb_child(lst, nm) : -1);
    const int sb = menu_scroll_hide(lst);
    drb_draw(lst, 0, 0, 0x80, forge_text, 0);
    menu_scroll_draw(sb, top, ROWS, inv_n, 0x80);
    for (int r = 0; r < ROWS && top + r < inv_n; r++) {
        int souls, n;
        u32 mat;
        const int i = inv[top + r], out = price(top + r, &souls, &mat, &n) != 0;
        snprintf(nm, sizeof nm, "button%d_0", r);
        const int b = drb_child(lst, nm);
        menu_item_button(b, i, BTN_COUNT | BTN_SEAL);
        if (out)
            drb_draw(drb_child(b, "grayout"), 0, 0, 0x80, NULL, 0);
        forge_row(rows, r, i, out);
    }
}

static const char *repair_text(int node, const char *tag, void *ctx)
{
    (void)ctx;
    if (is(node, "text_soul"))
        return num("", prog.souls);
    return common_text(node, tag, "Select weapon or armor to repair",
                       "D-pad:Select " HUD_S_CROSS ":Enter " HUD_S_CIRCLE ":Close " HUD_S_SQUARE ":Toggle Display");
}

static void draw_repair(void)
{
    const int root = node_of("S01"), lst = drb_find(root, "I02-02"), tabs = drb_child(lst, "repair_tab_select");
    const int shop = drb_child(root, "shop_data_list"), rows = drb_child(lst, "data_list");
    char nm[24];
    menu_show(lst, "tab_select", 0), menu_show(lst, "repository_tab_select", 0), menu_show(lst, "I01_arrow_test", 0);
    for (int t = 0; t < 2; t++) {
        snprintf(nm, sizeof nm, "tab_changeover_%d", t);
        menu_show(tabs, nm, t == kind);
        snprintf(nm, sizeof nm, "blackout0_%d", t);
        menu_show(tabs, nm, 0);
    }
    snprintf(nm, sizeof nm, "tab_cursor0_%d", kind);
    drb_place(drb_child(tabs, "tab_cursor"), drb_child(tabs, nm));
    for (int r = 0; r < ROWS; r++) {
        snprintf(nm, sizeof nm, "list%d", r);
        menu_show(rows, nm, 0);
        snprintf(nm, sizeof nm, "button%d_0", r);
        menu_show(lst, nm, 0);
        const int b = drb_child(shop, nm);
        menu_show(b, "text_sell", 0), menu_show(b, "text_price", 0), menu_show(b, "text_item", 0);
    }
    menu_show(shop, "scrollbar", 0);
    menu_pages_hide(lst);
    const int pg = inv_n ? page : PAGE_LIST;
    snprintf(nm, sizeof nm, "cursor%d_0", sel - top);
    drb_place(drb_child(lst, "cursor"), inv_n ? drb_child(lst, nm) : -1);
    snprintf(nm, sizeof nm, "list_cursor%d_0", sel - top);
    drb_place(drb_child(lst, "list_cursor"), inv_n && !pg ? drb_child(lst, nm) : -1);
    itempage_item(0, 0, 0);
    const int sb = menu_scroll_hide(lst);
    drb_draw(root, 0, 0, 0x80, repair_text, 0);
    menu_scroll_draw(sb, top, ROWS, inv_n, 0x80);
    for (int r = 0; r < ROWS && top + r < inv_n; r++) {
        int souls, n;
        u32 mat;
        const int no = price(top + r, &souls, &mat, &n);
        snprintf(nm, sizeof nm, "button%d_0", r);
        menu_item_button(drb_child(lst, nm), inv[top + r], BTN_COUNT | BTN_SEAL);
        if (item_row(prog.inv[inv[top + r]].id))
            drb_text(drb_child(drb_child(shop, nm), "text_param_price"), 0, 0, num(no ? HUD_S_RED : "", souls), 0x80);
        snprintf(nm, sizeof nm, "list%d", r);
        if (!pg)
            menu_list_row(drb_child(rows, nm), inv[top + r], 0);
    }
    if (pg)
        menu_item_page(lst, inv[sel], pg);
}

static const char *store_text(int node, const char *tag, void *ctx)
{
    (void)ctx;
    int r;
    if (tag && (sscanf(tag, "inventoryNum%d", &r) == 1 || sscanf(tag, "repositoryNum%d", &r) == 1))
        return top + r < inv_n ? num("", tag[0] == 'i' ? held(top + r) : stored(top + r)) : NULL;
    if (tag && !strncmp(tag, "page", 4))
        return !strcmp(tag, "pageUp") ? "L1" : "R1";
    return common_text(node, tag, "Move items in and out of box", edit ?
                       "D-pad:Select/Change " HUD_S_CIRCLE ":Back " HUD_S_SQUARE ":Toggle Display "
                       "L3:Remove all from box R3:Deposit all to box" :
                       "D-pad:Select " HUD_S_CROSS ":Enter " HUD_S_CIRCLE ":Close " HUD_S_SQUARE ":Toggle Display "
                       "L1 R1:Change L3:Remove all from box R3:Deposit all to box");
}

static void draw_store(void)
{
    const int root = node_of("C07"), lst = drb_find(root, "I02-02"), tabs = drb_child(lst, "tab_select");
    const int counts = drb_find(root, "C07-00"), rows = drb_child(lst, "data_list");
    char nm[24];
    menu_show(lst, "repository_tab_select", 0), menu_show(lst, "repair_tab_select", 0), menu_show(lst, "I01_arrow_test", 0);
    for (int t = 0; t < TAB_COUNT; t++) {
        snprintf(nm, sizeof nm, "tab_changeover_%d", t);
        menu_show(tabs, nm, t == kind);
        snprintf(nm, sizeof nm, "blackout0_%d", t);
        menu_show(tabs, nm, 0);
    }
    snprintf(nm, sizeof nm, "tab_cursor0_%d", kind);
    drb_place(drb_child(tabs, "tab_cursor"), drb_child(tabs, nm));
    for (int r = 0; r < ROWS; r++) {
        snprintf(nm, sizeof nm, "list%d", r);
        menu_show(rows, nm, 0);
        snprintf(nm, sizeof nm, "button%d_0", r);
        menu_show(lst, nm, 0);
    }
    menu_pages_hide(lst);
    const int pg = inv_n ? menu_page_of(kind, page) : PAGE_LIST;
    snprintf(nm, sizeof nm, "cursor%d_0", sel - top);  /* one cursor: on the row, or on its counts */
    drb_place(drb_child(lst, "cursor"), inv_n && !edit ? drb_child(lst, nm) : -1);
    drb_place(drb_child(counts, "cursor"), edit ? drb_child(counts, nm) : -1);
    snprintf(nm, sizeof nm, "list_cursor%d_0", sel - top);
    drb_place(drb_child(lst, "list_cursor"), inv_n && !pg && !edit ? drb_child(lst, nm) : -1);
    itempage_item(0, 0, 0);
    const int sb = menu_scroll_hide(lst);
    drb_draw(root, 0, 0, 0x80, store_text, 0);
    menu_scroll_draw(sb, top, ROWS, inv_n, 0x80);
    for (int r = 0; r < ROWS && top + r < inv_n; r++) {
        snprintf(nm, sizeof nm, "button%d_0", r);
        menu_item_button(drb_child(lst, nm), inv[top + r], BTN_SEAL);
        snprintf(nm, sizeof nm, "list%d", r);
        if (!pg)
            menu_list_row(drb_child(rows, nm), inv[top + r], 0);
    }
    if (pg)
        menu_item_page(lst, inv[sel], pg);
}

void restmenu_draw(void)
{
    if (!restmenu_open() || !drb_ready())
        return;
    hud_begin();
    switch (mode) {
    case R_LIST: draw_list(list, list_n, list_sel, 0); break;
    case R_WARP: draw_list(warps, warp_n, sel, top); break;
    case R_LEVEL: draw_level(); break;
    case R_FORGE: draw_forge(); break;
    case R_REPAIR: draw_repair(); break;
    case R_BOX: draw_store(); break;
    case R_LINE: menu_line_box(line, line_sel, 0x80); break;
    case R_NOTE: menu_box(line, 0, -1); break;
    }
    if (line_out > 0 && out_warp)
        menu_box_alpha(box_text, 0, 0, (int)(0x80 * line_out / BOX_FADE));
    else if (line_out > 0 && mode != R_LINE)
        menu_line_box(line, line_sel, (int)(0x80 * line_out / BOX_FADE));
    if (box)
        menu_box(box_text, 0, box_sel);
    help_draw();
    hud_end();
}

/* ---- tests ---- */

void restmenu_test_cmd(const char *cmd)
{
    static const char *const NAMES[] = {"closed", "list", "line", "note", "level", "forge", "repair", "box", "warp", "back"};
    char w[12], name[32], text[48];
    int n, ok = 0;
    if (sscanf(cmd, "at %11s %d", w, &n) == 2) {
        const int row = mode == R_LIST ? list_sel : mode == R_LEVEL ? stat : sel;
        printf("TEST rest %s: %s (%s %d)\n", cmd, !strcmp(w, NAMES[mode]) && row == n ? "PASS" : "FAIL", NAMES[mode], row);
    } else if (sscanf(cmd, "at %11s", w) == 1) {
        printf("TEST rest %s: %s (%s)\n", cmd, !strcmp(w, NAMES[mode]) ? "PASS" : "FAIL", NAMES[mode]);
    } else if (sscanf(cmd, "row %d", &n) == 1) {
        if (mode == R_LEVEL)
            stat = n;
        else if (mode == R_WARP)
            sel = n < warp_n ? n : sel, top = sel < LIST_ROWS ? 0 : sel - LIST_ROWS + 1;
        else if (n < inv_n)
            sel = n, top = n < ROWS ? 0 : n - ROWS + 1;
    } else if (sscanf(cmd, "find %i", &n) == 1) {  /* the box's cursor onto that item */
        for (int k = inv_n - 1; k >= 0; k--)
            if (menu_entry(inv[k])->id == (u32)n)
                sel = k, top = k < ROWS ? 0 : k - ROWS + 1, ok = 1;
        printf("TEST rest %s: %s\n", cmd, ok ? "PASS" : "FAIL");
    } else if (sscanf(cmd, "counts %d %d", &n, &ok) == 2) {  /* held and stored of the row under the cursor */
        const int h = inv_n ? held(sel) : -1, s = inv_n ? stored(sel) : -1;
        printf("TEST rest %s: %s (%d %d)\n", cmd, h == n && s == ok ? "PASS" : "FAIL", h, s);
    } else if (sscanf(cmd, "ask %d", &n) == 1) {  /* the box's cursor; 2 no box, -1 OK alone */
        const int at = box ? box_sel : mode == R_LINE || mode == R_NOTE ? line_sel : 2;
        printf("TEST rest %s: %s (%d)\n", cmd, at == n ? "PASS" : "FAIL", at);
    } else if (sscanf(cmd, "box %47[^\n]", text) == 1) {  /* its text, a line break as | */
        char got[sizeof box_text];
        snprintf(got, sizeof got, "%s", box ? box_text : mode == R_LINE || mode == R_NOTE ? line : "-");
        for (char *c = got; *c; c++)
            *c = *c == '\n' ? '|' : *c;
        printf("TEST rest box %s: %s (%s)\n", text, !strncmp(got, text, strlen(text)) ? "PASS" : "FAIL", got);
    } else if (sscanf(cmd, "says %31s %47[^\n]", name, text) == 2) {
        const char *s = NULL;
        int a, b;
        if (!strncmp(name, "before_", 7) || !strncmp(name, "after_", 6)) {  /* the page's S02_param_<a>_<b> */
            const int after = name[0] == 'a';
            if (sscanf(name + (after ? 6 : 7), "%d_%d", &a, &b) == 2)
                for (int k = 0; k < CELL_N; k++)
                    if (CELL[k].armour == kind && CELL[k].a == a && CELL[k].b == b)
                        s = cell_text(k, after);
        } else {  /* an element (text_...) or a <?tag?> of the screen */
            const int el = !strncmp(name, "text_", 5);
            int nd = -1;
            if (mode == R_LEVEL && page && el) {
                const int set = itempage_set(equip_item(LV_SLOT[page - 1]));
                nd = drb_child(drb_child(node_of("C01/C01-04"), set == SET_BOW ? "data_simple_bow" : set == SET_CAST ?
                               "data_simple_catalyst" : "data_simple_arms"), name);
            } else if (el)
                nd = drb_child(node_of(drb_screen()), name);
            s = mode == R_LEVEL ? level_text(nd, el ? NULL : name, 0) : mode == R_REPAIR ? repair_text(nd, el ? NULL : name, 0) :
                mode == R_BOX ? store_text(nd, el ? NULL : name, 0) :
                forge_text(nd, el ? NULL : name, 0);
        }
        char got[64];
        snprintf(got, sizeof got, "%s%s", s && *s == HUD_S_BLUE[0] ? "b:" : s && *s == HUD_S_RED[0] ? "r:" : "",
                 s ? s + (*s == HUD_S_BLUE[0] || *s == HUD_S_RED[0]) : "-");
        got[strcspn(got, HUD_S_PLAIN)] = 0;
        ok = !strcmp(got, text);
        printf("TEST rest says %s %s: %s (%s)\n", name, text, ok ? "PASS" : "FAIL", got);
    } else
        printf("TEST rest: FAIL, unknown command '%s'\n", cmd);
}
