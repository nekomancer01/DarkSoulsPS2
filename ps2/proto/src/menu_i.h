/* What the Start menu (menu.c) and the bonfire's menus (restmenu.c) share: held buttons, list cursors, the boxes, an
 * item's row and page, texts by <?tag?>. For those two files only. */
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
void menu_list_move(int *sel, int *top, int n, int rows, u16 hit);  /* a list's cursor and first row */

/* ---- items ---- */
/* A list's entries are u16: i < INV_MAX prog.inv[i], else prog.box[i - INV_MAX] (the Bottomless Box) */
const InvItem *menu_entry(int i);
u32 menu_shown(u32 id);  /* the item a row shows: the filled flask while it holds Estus */
int menu_by_order(const void *a, const void *b);  /* qsort of such entries: DSR's list order */
int menu_attune_slots(int att);
struct ChrStats;
extern const struct ChrStats *menu_with;  /* the character's values (menu_tag_text) are these, coloured against the real ones; NULL: not */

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
/* The one-line box low on the screen: a question with the cursor on YES (sel 0) or NO (1), or a message with OK (< 0) */
void menu_line_box(const char *text, int sel, int alpha);
void menu_icon_at(u32 id, int node);
/* entry i's picture: plate, icon and what of BTN_ */
enum { BTN_COUNT = 1, BTN_SEAL = 2 };  /* how many, the red seal of what is worn */
void menu_item_button(int b, int i, int with);
void menu_list_row(int list, int i, int out);   /* its texts in a list_set, greyed out or not */
void menu_item_page(int lst, int i, int pg);    /* its page in the list's place (itempage.h PAGE_*) */
int menu_pages(int tab);                        /* how many a tab's items have, the rows' among them */
int menu_page_of(int tab, int n);               /* the n-th: PAGE_* */
void menu_pages_hide(int lst);                  /* none of them, before the list's drb_draw */
void menu_slot_rings(int col, int n);           /* the attunement slots column: a ring for each of n */
unsigned menu_hash(const char *s);              /* DrbNode.hash of an element's name */
/* DrbTextFn: a tag's text, or an item text by its element's name (itempage.h) */
const char *menu_tag_text(int node, const char *tag, void *ctx);

#endif
