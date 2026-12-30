/* The bonfire's menus (restmenu.h). Behaviour measured on live DSR, 2026-12-29 (notes/MENUS.md section 8). */
#include <libpad.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "restmenu.h"
#include "restmenu_i.h"
#include "menu.h"
#include "menu_i.h"
#include "menuhelp.h"
#include "hud.h"
#include "items.h"
#include "itempage.h"
#include "chrstat.h"
#include "progress.h"
#include "save.h"
#include "flags.h"
#include "talk.h"

enum { R_CLOSED, R_LIST, R_LINE, R_NOTE, R_LEVEL, R_FORGE, R_REPAIR, R_BOX, R_WARP, R_BACK, R_SHOP, R_IDLE };
#define ROWS 4          /* a list of items shows */
#define LIST_ROWS 11    /* F04's button0_0 .. button10_0 */
#define LIST_BACK 0.43f  /* from its button to the list (live DSR: 26 frames of 60; NO ASSUMED the same) */
#define BOX_FADE 0.25f  /* an answered one-line box fades out */

static int mode;
static int people;            /* restmenu_people */
static int screen_no;         /* restmenu_screen */
static const char *const *list;
static int list_n, list_sel;
static const char *line;      /* R_LINE, R_NOTE: the text */
static int line_sel;          /* its cursor, -1: OK alone */
static float back_t;          /* R_BACK: since the button */
static float line_out;        /* > 0: answered, going */
static int out_warp;          /* what goes is Warp's question */
static const char *const *warps;  /* R_WARP: the bonfires' names, or the covenants' */
static int vow_at;            /* the player's covenant among those; -1: they are bonfires */
static int warp_n;

/* The box over a screen: what it asks, the cursor (1 CANCEL, where they all start); BOX_SAY: OK alone */
enum { BOX_NONE, BOX_SAY, BOX_ACCEPT, BOX_UNDO, BOX_LEAVE, BOX_FORGE, BOX_REPAIR, BOX_WARP, BOX_JOIN, BOX_SHOP };
static int box, box_sel, box_n, box_max;  /* box_n: how many, 0 not asked */
static char box_text[160];

static int sel, top, page;     /* the item lists' cursor, first row and page (Square) */
static u16 inv[INV_MAX + BOX_MAX];  /* menu_entry's; prog.inv indices but in the Bottomless Box */
static int inv_n;
static int kind_way;           /* R_FORGE, Modify: the tab */
static int kind;               /* R_FORGE: 0 weapons, 1 armour; R_REPAIR, R_BOX: the tab */
static int tab_top[ASC_N];
static u8 ways[ASC_N];        /* R_FORGE, Modify Equipment: its tabs (items.h item_ascend), none: Reinforce */
static int nways;
static int edit;               /* R_BOX: the cursor is on the counts */
static unsigned opened;        /* progress_changes when the box was opened */

static u8 up[ST_COUNT];        /* Level Up: the stats as raised, */
static int lv, left, stat;     /* the level and souls they would leave, the cursor (ST_COUNT: ACCEPT) */
static ChrStats with;          /* what they would give */
static int with_ok;

static int node_of(const char *path) { return drb_find(-1, path); }

void rest_screen(const char *name)
{
    if (strcmp(drb_screen(), name))
        drb_open(name);
}

/* ---- the list and its lines ---- */

static void to_list(void)
{
    box = BOX_NONE, menu_with = NULL, warps = NULL, screen_no = 0;
    if (people) {
        mode = R_IDLE;
        return;
    }
    mode = R_LIST, list_sel = 0;  /* (always back on its first row, Leave) */
    rest_screen("F04");
}
void rest_done(void) { to_list(); }
void restmenu_blank(void) { to_list(); }

void restmenu_list(const char *const *rows, int n)
{
    list = rows, list_n = n < LIST_ROWS ? n : LIST_ROWS;
    to_list();
    mode = R_LIST, list_sel = 0;
    rest_screen("F04");
}

/* people's lists and questions come without a bonfire's list before them: the boxes are F04's too */
static void ask_line(int m, const char *text, int s)
{
    if (people)
        rest_screen("F04");
    mode = m, line = text, line_sel = s, line_out = 0;
}
void rest_note(const char *text) { ask_line(R_NOTE, text, LINE_OK); }
void restmenu_note(const char *text) { rest_note(text), screen_no = 0; }

void restmenu_warps(const char *const *names, int n)
{
    warps = names, warp_n = n, sel = top = 0, mode = R_WARP, vow_at = -1;
    if (!n)
        rest_note("No bonfires available for warping");  /* Dialogue_ 18001 */
}

void restmenu_covenants(const char *const *names, int n, int at)
{
    restmenu_warps(names, n);
    vow_at = at;
}

void restmenu_say(const char *text) { ask_line(R_LINE, text, LINE_OK); }
void restmenu_ask(const char *text) { ask_line(R_LINE, text, 1); }
int restmenu_row(void) { return warps ? sel : list_sel; }
void restmenu_row_set(int row) { list_sel = row; }
void restmenu_people(void) { people = 1; }
int restmenu_peoples(void) { return people && mode != R_CLOSED; }
int restmenu_idle(void) { return people && mode == R_IDLE && !(line_out > 0); }
int restmenu_screen(void) { return people && mode != R_IDLE && mode != R_CLOSED ? screen_no : 0; }
int restmenu_open(void) { return mode != R_CLOSED || line_out > 0; }

void restmenu_close(void)
{
    if (restmenu_open())
        drb_close();
    mode = R_CLOSED, line_out = 0, box = BOX_NONE, menu_with = NULL, people = nways = screen_no = 0;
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

/* Modify Equipment's open tab: the j-th thing it makes of an item */
static int modify_into(u32 id, int j, u32 *to, u32 *mat, int *n)
{
    const int way = ways[kind_way];
    if (way != ASC_SOUL && item_ascend(id, way, to, mat, n))
        return !j;
    *n = 1;
    return way >= ASC_SOUL && talk_soul_weapon(id, j, way == ASC_UNDO, to, mat);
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
        u32 mat, to;
        int n;
        if (ITEM_CAT(id) == (kind ? ITEM_PROTECTOR : ITEM_WEAPON) &&
            (mode == R_FORGE ? nways ? modify_into(id, 0, &to, &mat, &n) : item_forge(id, &mat, &n) : prog.inv[i].wear > 0 && item_dur_max(id) != 0))
            for (int j = 0; inv_n < INV_MAX && (!j || (mode == R_FORGE && nways && modify_into(id, j, &to, &mat, &n))); j++)
                inv[inv_n++] = i;  /* (a row for each weapon a boss's soul can make of it) */
    }
    list_sort();
}

/* What the smith makes of row k's item: Reinforce the next level, Modify what the tab says */
static u32 becomes(int k, u32 *mat, int *n)
{
    const u32 id = prog.inv[inv[k]].id;
    u32 to = id + 1;
    int j = 0;
    *mat = 0, *n = 0;
    if (!nways)
        item_forge(id, mat, n);
    else {
        while (k > j && inv[k - j - 1] == inv[k])
            j++;
        modify_into(id, j, &to, mat, n);
    }
    return to;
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
    becomes(k, mat, n);
    *souls = r->price;
    return prog.souls < *souls ? 1 : *mat && inv_count(*mat) < *n ? 2 : 0;
}

void rest_ask_text(const char *text) { snprintf(box_text, sizeof box_text, "%s", text); }
void rest_ask(const char *text, int max)
{
    box = BOX_SHOP, box_sel = 1, box_n = max > 0, box_max = max;
    rest_ask_text(text);
}

void rest_say(const char *text)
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
        rest_say("Cannot repair crystal weapon");  /* Dialogue_ 31003 */
    else if (no)
        rest_say(no == 1 ? "Insufficient souls" : "Insufficient materials");  /* 31001, 32001, 32002 */
    else if (mode == R_REPAIR) {
        box = BOX_REPAIR, box_sel = 1;
        snprintf(box_text, sizeof box_text, "Repair for %d souls?", souls);  /* 31000 */
    } else {
        const u32 to = becomes(sel, &mat, &n);
        if (!item_row(to))
            return;
        box = BOX_FORGE, box_sel = 1;
        snprintf(box_text, sizeof box_text, nways ? "Ascend %s\nto %s?" : "Reinforce %s\ninto %s?", item_name(id, a, sizeof a),
                 item_name(to, b, sizeof b));  /* 32000, 32012, 32013 */
        if (nways && ways[kind_way] == ASC_UNDO)
            rest_ask_text("Undo ascension?\nMaterials used for ascension will be lost.");  /* 32006 */
    }
}

static void tab_go(int *tab, int n, int d)
{
    tab_top[*tab] = top;
    menu_tab_move(tab, n, d, &sel, tab_top);
    top = tab_top[*tab];
    list_build();
}

static void items_input(u16 hit)
{
    if (mode == R_REPAIR && (hit & (PAD_LEFT | PAD_RIGHT)))
        tab_go(&kind, 2, hit & PAD_RIGHT ? 1 : -1);
    if (nways && (hit & (PAD_LEFT | PAD_RIGHT)))
        tab_go(&kind_way, nways, hit & PAD_RIGHT ? 1 : -1);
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
        tab_go(&kind, TAB_COUNT, hit & PAD_RIGHT ? 1 : -1);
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
    menu_row_move(&sel, &top, warp_n, LIST_ROWS, hit);
    if (hit & PAD_CIRCLE)
        to_list();
    else if ((hit & PAD_CROSS) && vow_at == sel)
        rest_say("Already belong to this Covenant");  /* Event_text 10010726 */
    else if ((hit & PAD_CROSS) && vow_at >= 0) {
        box = BOX_JOIN, box_sel = 1;
        snprintf(box_text, sizeof box_text, "Abandon and join the %s Covenant?", warps[sel]);  /* Dialogue_ 18051 */
    } else if (hit & PAD_CROSS) {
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
        const u32 id = cur_id(), to = becomes(sel, &mat, &n);
        price(sel, &souls, &mat, &n);
        prog.souls -= souls;
        inv_become(inv[sel], to);
        if (mat)
            inv_add(mat, -n);
        item_name(id, a, sizeof a), item_name(to, b, sizeof b);
        rest_say("");
        snprintf(box_text, sizeof box_text, !nways ? "%s\nreinforced into %s." : ways[kind_way] == ASC_UNDO ?
                 "Restored %s\nto %s." : "%s\nascended to %s.", a, b);  /* 32020 .. 32023 */
        list_build();
        break;
    }
    case BOX_SHOP: shop_answer(box_n); break;
    case BOX_JOIN:
        vow_at = sel;
        rest_say("");
        snprintf(box_text, sizeof box_text, "You are bound by the %s Covenant", warps[sel]);  /* 18050 */
        return REST_JOIN;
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
    if (box_n && (hit & (PAD_UP | PAD_DOWN))) {
        box_n = 1 + menu_move(box_n - 1, box_max, hit & PAD_UP ? 1 : -1);
        shop_count(box_n);
    }
    if (!(hit & (PAD_CROSS | PAD_CIRCLE)))
        return REST_NONE;
    const int was = box;
    const int asked = box_sel;
    box = BOX_NONE;
    if (was == BOX_SAY || !(hit & PAD_CROSS) || asked)
        return box_n = 0, REST_NONE;
    box = was;
    const int ev = answer();
    if (box == was)  /* (no message after it) */
        box = BOX_NONE;
    if (box != BOX_SHOP)
        box_n = 0;
    return ev;
}

/* ---- once a frame ---- */

void restmenu_way(s32 ember, s32 way)
{
    const int k = way == 346 ? ASC_UNDO : way - 331;
    if (k < 0 || k >= ASC_N || nways == ASC_N || !flag_get(ember))
        return;
    int i = nways++;
    for (; i && ways[i - 1] > k; i--)  /* in the order of their flags (live DSR) */
        ways[i] = ways[i - 1];
    ways[i] = k;
}

/* Modify Equipment: on its first tab, empty or not. ASSUMED: undoing alone, which every smith can do, does not count as
 * having an ember */
static void modify_go(void)
{
    int any = 0;
    if (!nways || ways[0] == ASC_UNDO) {
        nways = 0;
        rest_note("Special ember required for blacksmiths to ascend weapons");  /* Event_text */
        return;
    }
    for (kind_way = nways - 1; ; kind_way--) {
        list_build();
        any += inv_n;
        if (!kind_way)
            break;
    }
    if (!any)
        rest_note("No weapons for ascension");  /* Dialogue_ 32011 */
    else
        rest_screen("S02");
}

void restmenu_go(int what)
{
    static const u8 number[] = {10, 13, 13, 12, 26, 13, 11, 64, 25};  /* by REST_* (10: not one a script waits for) */
    page = sel = top = box = box_n = edit = kind = kind_way = 0;
    memset(tab_top, 0, sizeof tab_top);
    if (what != REST_MODIFY)
        nways = 0;
    screen_no = number[what];
    if (what == REST_SHOP || what == REST_FEED || what == REST_ATTUNE) {
        if (shop_open(what))
            mode = R_SHOP;
        return;
    }
    if (what == REST_LEVEL) {
        mode = R_LEVEL, stat = 0;
        level_reset();
        rest_screen("C01");
        return;
    }
    if (what == REST_BOX) {
        mode = R_BOX, opened = progress_changes();
        list_build();
        rest_screen("C07");
        return;
    }
    mode = what == REST_REPAIR ? R_REPAIR : R_FORGE, kind = what == REST_ARMOR;
    if (what == REST_MODIFY) {
        modify_go();
        return;
    }
    list_build();
    if (!inv_n && what == REST_REPAIR)
        kind = 1, list_build();  /* (on the first tab that holds something) */
    if (!inv_n) {
        rest_note(what == REST_REPAIR ? "No equipment requires repair" : what == REST_WEAPON ? "No weapons for reinforcement" :
             "No armor for reinforcing");  /* Dialogue_ 31002, 32003, 32010 */
        return;
    }
    rest_screen(what == REST_REPAIR ? "S01" : "S02");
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
    const int yes = line_sel == 0 && (hit & PAD_CROSS);
    if (people) {
        const int note = screen_no;  /* (a screen's own message: it closes as the screen would) */
        to_list();
        return note ? REST_NONE : yes ? REST_YES : line_sel < 0 ? REST_OK : REST_NO;
    }
    if (yes) {
        mode = R_CLOSED;
        return REST_YES;
    }
    mode = R_BACK, back_t = 0;
    return REST_NONE;
}

/* the cards of the rows shown and of the next ones either way */
static void prefetch(void)
{
    if (mode == R_SHOP)
        shop_want();
    if (mode != R_FORGE && mode != R_REPAIR && mode != R_BOX)
        return;
    if (nways && inv_n) {
        u32 mat;
        int n;
        for (int r = 0; r < ROWS && top + r < inv_n; r++)
            item_want(becomes(top + r, &mat, &n));  /* (a boss's weapon has a card of its own) */
    }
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
                if (people)
                    to_list();
                else
                    restmenu_close();
                ev = REST_BACK;
            } else if (hit & PAD_CROSS) {
                ev = REST_PICK;
                if (people)
                    to_list();
            }
            break;
        case R_LINE: case R_NOTE: ev = line_input(hit); break;
        case R_LEVEL: level_input(hit); break;
        case R_FORGE: case R_REPAIR: items_input(hit); break;
        case R_BOX: store_input(hit); break;
        case R_WARP: warp_input(hit); break;
        case R_SHOP: shop_input(hit); break;
        }
    if (mode == R_LEVEL)
        with_ok = chrstat_preview_stats(up, &with);
    prefetch();
    return ev;
}

/* ---- drawing ---- */

static char tbuf[64];
const char *rest_num(const char *colour, int v)
{
    snprintf(tbuf, sizeof tbuf, "%s%d", colour, v);
    return tbuf;
}

int rest_is(int node, const char *name) { return drb_node(node) && drb_node(node)->hash == drb_hash(name); }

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
const char *rest_text(int node, const char *tag, const char *help, const char *keys)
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
    if (rest_is(node, "text_arms_attribute"))
        return itempage_attack_type();
    if (rest_is(node, "text_param_durable_0"))
        return rest_num("", item_dur_max(id) - wear);
    if (rest_is(node, "text_param_durable_1"))
        return rest_num("", item_dur_max(id));
    if (rest_is(node, "text_param_durable_2"))
        return "/";
    if (rest_is(node, "text_param_attack_c_add") || rest_is(node, "text_param_attack_r_add"))
        return itempage_text(drb_hash("text_param_attack_p_add"));
    for (int k = 0; k < 6; k++) {
        const int own = k < 5 && rest_is(node, row[k]);
        snprintf(nm, sizeof nm, "%s_add", k < 5 ? row[k] : "text_param_attack_c");
        const int add = rest_is(node, nm);
        snprintf(nm, sizeof nm, "%s_add_after", k < 5 ? row[k] : "text_param_attack_c");
        const int then = rest_is(node, nm);
        if (!own && !add && !then)
            continue;
        const int r = k < 5 ? k + first : 0;
        snprintf(nm, sizeof nm, "%s%s", row[r], own ? "" : "_add");
        const char *s = itempage_text(drb_hash(nm));
        if (!then || !s)
            return s;
        const int now = atoi(s);
        u8 was[ST_COUNT];
        memcpy(was, prog.stats, sizeof was);
        memcpy(prog.stats, up, sizeof was);
        s = itempage_text(drb_hash(nm));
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
                return rest_num(up[LV_STAT[k].st] > prog.stats[LV_STAT[k].st] ? HUD_S_BLUE : "", up[LV_STAT[k].st]);
        if (!strcmp(tag, "lvUpPcLevel"))
            return rest_num(lv > prog.level ? HUD_S_BLUE : "", lv);
        if (!strcmp(tag, "lvUpAfterSouls"))
            return rest_num("", left);
        if (!strcmp(tag, "lvUpCostSouls"))
            return rest_num(left < restmenu_level_price(lv) ? HUD_S_RED : "", restmenu_level_price(lv));
        if (!strcmp(tag, "lvUpMagicSlotNum")) {
            const int now = menu_attune_slots(prog.stats[ST_ATT]), then = menu_attune_slots(up[ST_ATT]);
            return rest_num(then > now ? HUD_S_BLUE : "", then + chr_stats.ring_slots);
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
    return rest_text(node, tag, "Select a parameter to boost",  /* Single_line_help_ 20000 */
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
        return nways ? "Modify Equipment" : kind ? "Forge Armor" : "Forge Weapons";
    if (rest_is(node, "text_soul"))
        return rest_num("", prog.souls);
    if (rest_is(node, "text_cost") || rest_is(node, "text_param_item0") || rest_is(node, "text_item0") || rest_is(node, "text_has_item0") ||
        rest_is(node, "text")) {
        if (!inv_n && nways)
            return rest_is(node, "text_cost") ? "0" : NULL;
        if (!inv_n || !item_row(cur_id()))
            return NULL;
        price(sel, &souls, &mat, &n);
        if (!mat && !rest_is(node, "text_cost"))
            return NULL;
        return rest_is(node, "text_cost") ? rest_num(prog.souls < souls ? HUD_S_RED : "", souls) :
               rest_is(node, "text_param_item0") ? item_name(mat, tbuf, sizeof tbuf) :
               rest_is(node, "text_item0") ? rest_num("", n) :
               rest_is(node, "text") ? "/" : rest_num(inv_count(mat) < n ? HUD_S_RED : "", inv_count(mat));
    }
    return rest_text(node, tag, nways ? "Change equipment stats" : kind ? "Select armor to reinforce" :
                       "Select weapon to reinforce",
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
    u32 mat;
    int n;
    itempage_item(after ? becomes(sel, &mat, &n) : id, 0, PAGE_STATS);
    if (after && !need)
        itempage_compare(id, 0);
    if (dur)
        return snprintf(tbuf, sizeof tbuf, kind ? "%d.0" : "%d", item_dur_max(id)), tbuf;  /* (live DSR) */
    const char *s = itempage_text(drb_hash(CELL[k].text));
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
    if (!kind)
        menu_weapon_icons(pn, set, "icon_attack_d");
    for (int k = 0; k < CELL_N; k++)
        if (CELL[k].armour == kind) {
            snprintf(nm, sizeof nm, "S02_param_%d_%d", CELL[k].a, CELL[k].b);
            drb_show(drb_child(pn, nm), cell_text(k, 0) != NULL);
        }
    u32 mat;
    int n;
    itempage_item(becomes(sel, &mat, &n), 0, PAGE_STATS);  /* (titled as what it becomes) */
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

static void forge_row(int rows, int r, u32 from, u32 to, int out)
{
    static const char *const kinds[3] = {"S02_list_arms", "S02_list_armor", "S02_list_arrow"};
    char nm[28];
    for (int after = 0; after < 2; after++) {
        snprintf(nm, sizeof nm, "S02_%s_list_set%d", after ? "after" : "before", r);
        const int n = drb_child(rows, nm);
        for (int k = 0; k < 3; k++)
            drb_show(drb_child(n, kinds[k]), k == kind);
        drb_show(drb_child(n, "grayout"), out);
        itempage_item(after ? to : from, 0, PAGE_LIST);
        drb_draw(n, 0, 0, 0x80, forge_text, 0);
    }
}

/* Modify's tabs: a picture each from the Icon sheet, the open one's in the lists' brown */
static void way_tabs(int root)
{
    const int bar = drb_find(root, "S02-09"), icons = drb_find(-1, "Icon");
    char nm[24];
    for (int k = 0; k < nways; k++) {
        snprintf(nm, sizeof nm, "ItemIcon0_%d", k);
        const DrbNode *n = drb_node(drb_child(bar, nm));
        snprintf(nm, sizeof nm, "EquIcon_%d", (k == kind_way ? 8100 : 8000) + (ways[k] == ASC_UNDO ? 2 : 4 + ways[k]));
        if (n)
            drb_draw_at(drb_child(icons, nm), n->x0, n->y0, n->x1 - n->x0, n->y1 - n->y0, 0x80);
    }
    /* the frame rests on the first picture; its marks lie 24 to the left of theirs */
    snprintf(nm, sizeof nm, "tab_cursor0_%d", kind_way);
    const DrbNode *c = drb_node(drb_child(bar, nm)), *c0 = drb_node(drb_child(bar, "tab_cursor0_0"));
    if (c && c0)
        drb_draw(drb_child(bar, "tab_cursor"), c->x0 - c0->x0, c->y0 - c0->y0, 0x80, NULL, 0);
}

static void draw_forge(void)
{
    const int root = node_of("S02"), lst = drb_find(root, "S02-06"), pg = drb_find(root, "S02-07");
    const int tabs = drb_find(root, "S02-05"), rows = drb_child(lst, "data_list");
    const int on_page = page && inv_n;
    char nm[28];
    drb_show(lst, 0), drb_show(pg, 0), menu_show(root, "S02-09", 0);
    drb_show(tabs, !nways);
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
    if (nways)
        way_tabs(root);
    else if (t && t0)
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
        forge_row(rows, r, prog.inv[i].id, becomes(top + r, &mat, &n), out);
    }
}

static const char *repair_text(int node, const char *tag, void *ctx)
{
    (void)ctx;
    if (rest_is(node, "text_soul"))
        return rest_num("", prog.souls);
    return rest_text(node, tag, "Select weapon or armor to repair",
                       "D-pad:Select " HUD_S_CROSS ":Enter " HUD_S_CIRCLE ":Close " HUD_S_SQUARE ":Toggle Display");
}

static int repair_price(int k, int r)  /* its price, in the shop's column */
{
    int souls, n;
    u32 mat;
    char nm[12];
    const int no = price(k, &souls, &mat, &n);
    snprintf(nm, sizeof nm, "button%d_0", r);
    if (item_row(prog.inv[inv[k]].id))
        drb_text(drb_child(drb_child(drb_child(node_of("S01"), "shop_data_list"), nm), "text_param_price"), 0, 0,
                 rest_num(no ? HUD_S_RED : "", souls), 0x80);
    return 0;
}

static void draw_repair(void)
{
    const int root = node_of("S01"), lst = drb_find(root, "I02-02"), shop = drb_child(root, "shop_data_list");
    char nm[12];
    for (int r = 0; r < ROWS; r++) {
        snprintf(nm, sizeof nm, "button%d_0", r);
        const int b = drb_child(shop, nm);
        menu_show(b, "text_sell", 0), menu_show(b, "text_price", 0), menu_show(b, "text_item", 0);
    }
    menu_show(shop, "scrollbar", 0);
    menu_tabs_draw(lst, "repair_tab_select", 2, kind, 0);
    menu_list_draw(&(MenuList){.root = root, .panel = lst, .items = inv, .n = inv_n, .sel = sel, .top = top, .rows = ROWS,
                               .page = page, .with = BTN_COUNT | BTN_SEAL, .text = repair_text, .row = repair_price});
}

static const char *store_text(int node, const char *tag, void *ctx)
{
    (void)ctx;
    int r;
    if (tag && (sscanf(tag, "inventoryNum%d", &r) == 1 || sscanf(tag, "repositoryNum%d", &r) == 1))
        return top + r < inv_n ? rest_num("", tag[0] == 'i' ? held(top + r) : stored(top + r)) : NULL;
    if (tag && !strncmp(tag, "page", 4))
        return !strcmp(tag, "pageUp") ? "L1" : "R1";
    return rest_text(node, tag, "Move items in and out of box", edit ?
                       "D-pad:Select/Change " HUD_S_CIRCLE ":Back " HUD_S_SQUARE ":Toggle Display "
                       "L3:Remove all from box R3:Deposit all to box" :
                       "D-pad:Select " HUD_S_CROSS ":Enter " HUD_S_CIRCLE ":Close " HUD_S_SQUARE ":Toggle Display "
                       "L1 R1:Change L3:Remove all from box R3:Deposit all to box");
}

static void draw_store(void)
{
    const int root = node_of("C07"), lst = drb_find(root, "I02-02"), counts = drb_find(root, "C07-00");
    char nm[20];
    snprintf(nm, sizeof nm, "cursor%d_0", sel - top);  /* one cursor: on the row, or on its counts */
    drb_place(drb_child(counts, "cursor"), edit ? drb_child(counts, nm) : -1);
    menu_tabs_draw(lst, "tab_select", TAB_COUNT, kind, 0);
    menu_list_draw(&(MenuList){.root = root, .panel = lst, .items = inv, .n = inv_n, .sel = sel, .top = top, .rows = ROWS,
                               .page = menu_page_of(kind, page), .with = BTN_SEAL, .no_cursor = edit, .text = store_text});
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
    case R_SHOP: shop_draw(); break;
    case R_LINE: menu_line_box(line, line_sel, 0x80); break;
    case R_NOTE: menu_box(line, 0, -1); break;
    }
    if (line_out > 0 && out_warp)
        menu_box_alpha(box_text, 0, 0, (int)(0x80 * line_out / BOX_FADE));
    else if (line_out > 0 && mode != R_LINE)
        menu_line_box(line, line_sel, (int)(0x80 * line_out / BOX_FADE));
    if (box)
        menu_box(box_text, box_n, box_sel);
    help_draw();
    hud_end();
}

/* ---- tests ---- */

void restmenu_test_cmd(const char *cmd)
{
    static const char *const NAMES[] = {"closed", "list", "line", "note", "level", "forge", "repair", "box", "warp", "back",
                                        "shop", "idle"};
    char w[12], name[32], text[48];
    int n, ok = 0;
    if (sscanf(cmd, "at %11s %d", w, &n) == 2) {
        const int row = mode == R_SHOP ? shop_test_row() : mode == R_LIST ? list_sel : mode == R_LEVEL ? stat : sel;
        printf("TEST rest %s: %s (%s %d)\n", cmd, !strcmp(w, NAMES[mode]) && row == n ? "PASS" : "FAIL", NAMES[mode], row);
    } else if (sscanf(cmd, "at %11s", w) == 1) {
        printf("TEST rest %s: %s (%s)\n", cmd, !strcmp(w, NAMES[mode]) ? "PASS" : "FAIL", NAMES[mode]);
    } else if (sscanf(cmd, "row %d", &n) == 1) {
        if (mode == R_LIST)
            list_sel = n;
        else if (mode == R_LEVEL)
            stat = n;
        else if (mode == R_WARP)
            sel = n < warp_n ? n : sel, top = sel < LIST_ROWS ? 0 : sel - LIST_ROWS + 1;
        else if (n < inv_n)
            sel = n, top = n < ROWS ? 0 : n - ROWS + 1;
    } else if (sscanf(cmd, "find %i", &n) == 1) {  /* the box's cursor onto that item */
        ok = mode == R_SHOP && shop_test_find(n);
        for (int k = mode == R_SHOP ? -1 : inv_n - 1; k >= 0; k--)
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
            s = mode == R_SHOP ? shop_test_text(name) : mode == R_LEVEL ? level_text(nd, el ? NULL : name, 0) : mode == R_REPAIR ? repair_text(nd, el ? NULL : name, 0) :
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
