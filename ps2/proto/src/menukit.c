/* What the menus are made of (menu_i.h): held buttons, cursors, item lists and their pages, the boxes */
#include <libpad.h>
#include <stdio.h>
#include <string.h>
#include "menu_i.h"
#include "menu.h"
#include "hud.h"
#include "itempage.h"
#include "items.h"
#include "player.h"
#include "progress.h"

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

MenuScroll menu_scroll = {1, 0};

void menu_list_fit(int *sel, int *top, int n, int rows)
{
    if (*sel >= n)
        *sel = n ? n - 1 : 0;
    if (*top > n - rows)
        *top = n > rows ? n - rows : 0;
}

void menu_list_want(const u16 *list, int n, int top, int rows)
{
    for (int d = 0; d < 2 * rows; d++)
        if (top + d < n)
            item_want(menu_entry(list[top + d])->id);
    for (int d = 1; d <= rows && top - d >= 0; d++)
        item_want(menu_entry(list[top - d])->id);
}

void menu_list_move(int *sel, int *top, int n, int rows, u16 hit)
{
    const int was = *sel;
    if (hit & PAD_UP) *sel = menu_move(*sel, n, -1);
    if (hit & PAD_DOWN) *sel = menu_move(*sel, n, 1);
    /* L2 / R2: the window goes four rows, no further than the ends */
    const int pg = (hit & PAD_R2 ? 4 : 0) - (hit & PAD_L2 ? 4 : 0);
    if (pg && n) {
        const int last = n > rows ? n - rows : 0;
        *sel += pg, *top += pg;
        *sel = *sel < 0 ? 0 : *sel >= n ? n - 1 : *sel;
        *top = *top < 0 ? 0 : *top > last ? last : *top;
    }
    if (*sel < *top) *top = *sel;
    if (*sel > *top + rows - 1) *top = *sel - rows + 1;
    menu_scroll.still++;
    if (*sel != was)
        menu_scroll.dir = *sel > was ? 1 : -1, menu_scroll.still = 0;
}

void menu_row_move(int *sel, int *top, int n, int rows, u16 hit)
{
    if (hit & PAD_UP) *sel = menu_move(*sel, n, -1);
    if (hit & PAD_DOWN) *sel = menu_move(*sel, n, 1);
    if ((hit & PAD_L2) && *sel) --*sel;
    if ((hit & PAD_R2) && *sel < n - 1) ++*sel;
    if (*sel < *top) *top = *sel;
    if (*sel > *top + rows - 1) *top = *sel - rows + 1;
}

void menu_tab_move(int *tab, int n, int d, int *sel, const int *tops)
{
    const int row = *sel - tops[*tab];
    *tab = menu_move(*tab, n, d);
    *sel = tops[*tab] + row;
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

/* ---- items ---- */

/* the item a slot or row shows: the filled flask while it holds Estus (its own name and icon) */
u32 menu_shown(u32 id) { return id == (ITEM_GOODS | ESTUS_ID) && prog.estus > 0 ? id + 1 : id; }

InvItem menu_shelf[SHELF_MAX];
const InvItem *menu_entry(int i)
{
    return i < INV_MAX ? &prog.inv[i] : i < SHELF ? &prog.box[i - INV_MAX] : &menu_shelf[i - SHELF];
}
static u32 order_of(int i) { return i < INV_MAX ? prog.inv_order[i] : i < SHELF ? prog.box_order[i - INV_MAX] : (u32)i; }

int menu_by_order(const void *a, const void *b)
{
    const int i = *(const u16 *)a, j = *(const u16 *)b;
    const u32 x = order_of(i), y = order_of(j);
    return x != y ? (x < y ? -1 : 1) : i - j;
}

/* how many pages a tab's items have: rows, stats, text; rows and one page (text, a spell's with both) */
int menu_pages(int tab) { return tab == TAB_WEAPON || tab == TAB_AMMO || tab == TAB_ARMOR ? 3 : 2; }

int menu_page_of(int tab, int n)
{
    return !n ? PAGE_LIST : menu_pages(tab) == 3 ? n :
           tab == TAB_SPELL ? PAGE_STATS : PAGE_TEXT;
}

/* ---- drawing ---- */

void menu_show(int root, const char *path, int on)
{
    drb_show(root >= 0 ? drb_find(root, path) : drb_find(-1, path), on);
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
    const int f = drb_find(-1, n ? "R03-03" : sel < 0 ? "R03-01" : "R03-02");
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
        char many[12];
        snprintf(many, sizeof many, "%02d", n);
        drb_text(drb_child(f, "text_number"), dx, dy, many, alpha);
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
    const int f = drb_find(-1, sel < 0 ? "R03-21" : "R03-22");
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
    box_x = 320 - (b->x0 + b->x1) * box_k / 2, box_y = sel == LINE_OK ? SAY_Y : sel == LINE_OK_LOW ? SAY_LOW_Y : ASK_Y;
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

void menu_slot_rings(int col, int n)
{
    char nm[20];
    for (int k = 0; k < 12; k++) {
        snprintf(nm, sizeof nm, "icon_frame0_%d", k);
        drb_show(drb_child(col, nm), k < n);
        snprintf(nm, sizeof nm, "icon_plate_0_%d", k);
        drb_show(drb_child(col, nm), prog.attuned[k] != 0);
        if (prog.attuned[k])
            item_want(prog.attuned[k]);
    }
}

void menu_slot_spells(int col)
{
    char nm[20];
    for (int k = 0; k < 12; k++)
        if (prog.attuned[k]) {
            snprintf(nm, sizeof nm, "icon_frame0_%d", k);
            menu_icon_at(prog.attuned[k], drb_child(col, nm));
        }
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

/* The page of entry i that takes the list's place */
static const char *const panels[] = {"data_simple_item", "data_simple_arms", "data_simple_armor", "data_simple_arrow",
                                     "data_simple_magic", "data_add_effect"};
void menu_page_item(int i, int pg, void (*compare)(void))
{
    itempage_item(menu_shown(menu_entry(i)->id), menu_entry(i)->wear, pg);
    if (compare)
        compare();
}

void menu_pages_hide(int lst)
{
    for (unsigned k = 0; k < sizeof panels / sizeof panels[0]; k++)
        menu_show(lst, panels[k], 0);
}

/* the pictures beside a weapon page's attack rows. thunder: this panel's name for that one (menu.drb: icon_attack_t in the
 * inventory's, icon_attack_d in Reinforce's) */
void menu_weapon_icons(int panel, int set, const char *thunder)
{
    const char *const ic[5] = {"icon_attack_p", "icon_attack_m", "icon_attack_f", thunder, "icon_attack_fatal"};
    for (int k = 0; k < 5; k++)
        menu_show(panel, ic[k], set == SET_NORMAL);
    menu_show(panel, "iconset_Bow", set == SET_BOW), menu_show(panel, "iconset_catalyst", set == SET_CAST);
}

void menu_page_draw(int lst, int i, int pg, void (*compare)(void))
{
    const u32 id = menu_shown(menu_entry(i)->id);
    const int tab = item_tab(id), set = itempage_set(id);
    const int kind = tab == TAB_WEAPON ? 1 : tab == TAB_ARMOR ? 2 : tab == TAB_AMMO ? 3 : 4;
    const int pn = drb_child(lst, panels[pg == PAGE_TEXT ? 0 : kind]);
    menu_page_item(i, pg, compare);
    if (pg == PAGE_STATS && tab == TAB_WEAPON)
        menu_weapon_icons(pn, set, "icon_attack_t");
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
static void list_row(int list, int i, int out)  /* out: greyed out */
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

void menu_tabs_draw(int panel, const char *tabs, int n, int at, unsigned dark)
{
    static const char *const sets[] = {"tab_select", "repository_tab_select", "repair_tab_select"};
    const int bar = drb_child(panel, tabs);
    char nm[28];
    for (int k = 0; k < 3; k++)
        if (strcmp(sets[k], tabs))
            menu_show(panel, sets[k], 0);
    menu_show(panel, "I01_arrow_test", 0);
    for (int t = 0; t < n; t++) {
        snprintf(nm, sizeof nm, "tab_changeover_%d", t);
        menu_show(bar, nm, t == at);
        snprintf(nm, sizeof nm, "blackout0_%d", t);
        menu_show(bar, nm, dark >> t & 1);
    }
    snprintf(nm, sizeof nm, "tab_cursor0_%d", at);
    drb_place(drb_child(bar, "tab_cursor"), drb_child(bar, nm));
}

void menu_list_draw(const MenuList *l)
{
    const int list = drb_child(l->panel, "data_list"), at = l->sel - l->top, pg = l->n ? l->page : PAGE_LIST;
    char nm[20];
    for (int r = 0; r < l->rows; r++) {  /* drawn one by one below, empty ones not at all */
        snprintf(nm, sizeof nm, "list%d", r);
        drb_show(drb_child(list, nm), 0);
        snprintf(nm, sizeof nm, "button%d_0", r);
        drb_show(drb_child(l->panel, nm), 0);
    }
    menu_pages_hide(l->panel);  /* they share the list's place: DSR shows one or the other */
    const int cursor = l->n && !l->no_cursor;
    snprintf(nm, sizeof nm, "cursor%d_0", at);
    drb_place(drb_child(l->panel, "cursor"), cursor ? drb_child(l->panel, nm) : -1);
    snprintf(nm, sizeof nm, "list_cursor%d_0", at);  /* the row's; on a page only the icon's shows */
    drb_place(drb_child(l->panel, "list_cursor"), cursor && !pg ? drb_child(l->panel, nm) : -1);
    itempage_item(0, 0, 0);  /* item texts only in the rows below, not in stray template elements */
    const int sb = menu_scroll_hide(l->panel);
    drb_draw(l->root, 0, 0, 0x80, l->text, 0);
    menu_scroll_draw(sb, l->top, l->rows, l->n, 0x80);
    for (int r = 0; r < l->rows && l->top + r < l->n; r++) {
        const int k = l->top + r;
        snprintf(nm, sizeof nm, "button%d_0", r);
        menu_item_button(drb_child(l->panel, nm), l->items[k], l->with);
        const int grey = l->row ? l->row(k, r) : 0;
        snprintf(nm, sizeof nm, "list%d", r);
        if (!pg)
            list_row(drb_child(list, nm), l->items[k], grey);
    }
    if (pg)
        menu_page_draw(l->panel, l->items[l->sel], pg, l->compare);
}
