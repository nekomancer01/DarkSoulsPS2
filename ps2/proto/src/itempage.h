/* What DSR's menus say about an item: the texts of its list row (list_arms, list_armor ...) and of its stats page
 * (data_simple_*), by the name of the DRB text element; rules in notes/MENUS.md section 7. menukit.c names the item and
 * the page, then draws the panel with these as its texts. */
#ifndef ITEMPAGE_H
#define ITEMPAGE_H

#include <tamtypes.h>

enum { PAGE_LIST, PAGE_STATS, PAGE_TEXT };
/* Item id (0 none) with that much durability spent, as it shows on a page. Compared with nothing until itempage_compare */
void itempage_item(u32 id, int wear, int page);
/* Its stats in blue where better than those of the item worn now, red where worse; id 0: than nothing worn */
void itempage_compare(u32 id, int wear);
/* The text of an element (DrbNode.hash) for that item; NULL: not one of these, or nothing to say */
const char *itempage_text(u32 hash);
const char *itempage_attack_type(void);  /* "Regular/Thrust" */
/* which of the stats page's icon sets fits a weapon */
enum { SET_NORMAL, SET_BOW, SET_CAST };
int itempage_set(u32 id);

/* v against w (more is better) or the other way round (less): a colour code (hud.h) for the text that follows */
const char *better(float v, float w, int less);

#endif
