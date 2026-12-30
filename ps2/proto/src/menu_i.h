/* What the menus share. menukit.c: held buttons, list cursors, item lists and their pages, the boxes; menuval.c: the
 * character's values. For the menus: menu.c, restmenu.c, gesture.c, menuhelp.c, and itemuse.c's question. */
#ifndef MENU_I_H
#define MENU_I_H

#include <tamtypes.h>
#include "drb.h"
#include "progress.h"

/* ---- input ---- */
/* this frame's buttons with the repeats of held ones (the d-pad, L2, R2 and those of also), once a frame */
u16 menu_repeat(u16 pressed, u16 held, u16 also, float dt);
int menu_move(int sel, int n, int d);  /* one on, round the end; a repeat stops there */
int menu_again(void);  /* this frame's moves are repeats */
void menu_list_fit(int *sel, int *top, int n, int rows);  /* after rows went: the next one is in the gone one's place and the
                                                           * window stays while it is full (live DSR) */
void menu_list_want(const u16 *list, int n, int top, int rows);  /* the cards of what a few presses can bring up */
void menu_list_move(int *sel, int *top, int n, int rows, u16 hit);  /* an item list's cursor and first row: L2 / R2 move
                                                                      * the window four rows, no further than the ends */
void menu_row_move(int *sel, int *top, int n, int rows, u16 hit);   /* the other lists': L2 / R2 move the cursor one row */
void menu_tab_move(int *tab, int n, int d, int *sel, const int *tops);  /* to the next tab, the cursor's place on the screen
                                                                         * kept; tops: each tab's first row */
typedef struct { int dir, still; } MenuScroll;  /* where an item list last went (1, -1), frames since */
extern MenuScroll menu_scroll;

/* ---- items ---- */
/* A list's entries are u16: i < INV_MAX prog.inv[i], then prog.box (the Bottomless Box), then menu_shelf (a shop's wares, in
 * their own order) */
#define SHELF_MAX 64
#define SHELF (INV_MAX + BOX_MAX)
extern InvItem menu_shelf[SHELF_MAX];
const InvItem *menu_entry(int i);
u32 menu_shown(u32 id);  /* the item a row shows: the filled flask while it holds Estus */
int menu_by_order(const void *a, const void *b);  /* qsort of such entries: DSR's list order */

/* ---- the character's values (menuval.c) ---- */
struct ChrStats;
struct Player;
extern const struct ChrStats *menu_with;  /* the values are these, coloured against the real ones; NULL: not */
/* The value of a <?tag?>, or of an element without one by the label printed on its row (the other NULL); NULL: not a value.
 * p: whose HP, NULL none yet */
const char *menu_value(const char *tag, const char *label, const struct Player *p);
int menu_attune_slots(int att);
int menu_attunement(void);  /* slots with the rings, menu_with's if set */

/* ---- drawing (node paths as drb_find; root < 0: from the screen's roots) ---- */
void menu_show(int root, const char *path, int on);
/* A list's DRB "scrollbar" is the whole track; DSR draws a thumb sized and placed by the rows shown, none when every row
 * fits: hide it before the list's drb_draw, draw it after */
int menu_scroll_hide(int parent);
void menu_scroll_draw(int sb, int top, int shown, int n, int alpha);
/* A box in the middle of the screen: a question with the cursor on OK (sel 0) or CANCEL (1), n > 0: how many; sel < 0:
 * a message with OK alone */
void menu_box(const char *text, int n, int sel);
void menu_box_alpha(const char *text, int n, int sel, int alpha);
/* The one-line box low on the screen: a question with the cursor on YES (sel 0) or NO (1), or a message with OK */
enum { LINE_OK = -1, LINE_OK_LOW = -2 };  /* a bonfire's message; one in the world, lower ("It's locked") */
void menu_line_box(const char *text, int sel, int alpha);
void menu_icon_at(u32 id, int node);
/* entry i's picture: plate, icon and what of BTN_ */
enum { BTN_COUNT = 1, BTN_SEAL = 2 };  /* how many, the red seal of what is worn */
void menu_item_button(int b, int i, int with);
void menu_page_item(int i, int pg, void (*compare)(void));  /* itempage.h's item is entry i, on that page */
void menu_weapon_icons(int panel, int set, const char *thunder);
void menu_page_draw(int panel, int i, int pg, void (*compare)(void));  /* that page, of the ones in the panel */
int menu_pages(int tab);                        /* how many a tab's items have, the rows' among them */
int menu_page_of(int tab, int n);               /* the n-th: PAGE_* */
void menu_pages_hide(int lst);                  /* none of them, before the list's drb_draw */
/* The tab row of an item list's panel (I02-02): tabs its name there, the other sets hidden; dark: the
 * dimmed ones as bits */
void menu_tabs_draw(int panel, const char *tabs, int n, int at, unsigned dark);
/* An item list, or the page of the item under its cursor in its place, with the screen it stands in */
typedef struct {
    int root, panel;            /* what is drawn first; the I02-02 in it that has the rows */
    const u16 *items;           /* menu_entry's */
    int n, sel, top, rows;      /* rows: how many show */
    int page;                   /* PAGE_* */
    int with;                   /* BTN_* on the rows' pictures */
    int no_cursor;
    DrbTextFn text;             /* root's texts */
    int (*row)(int k, int r);   /* more of item k in row r, before its texts; returns 1: greyed out. NULL none */
    void (*compare)(void);      /* what the page's item is compared with (itempage_compare); NULL nothing */
} MenuList;
void menu_list_draw(const MenuList *l);
void menu_slot_rings(int col, int n);           /* the attunement slots column: a ring for each of n */
void menu_slot_spells(int col);                 /* and, once it is drawn, what is attuned */
/* DrbTextFn: a tag's text, or an item text by its element's name (itempage.h) */
const char *menu_tag_text(int node, const char *tag, void *ctx);

#endif
