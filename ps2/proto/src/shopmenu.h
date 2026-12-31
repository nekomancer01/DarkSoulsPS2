/* What is bought and sold and Attune Magic: menu.drb S00 (a shop), S06 (what Frampt eats) and C05 on restmenu.c's frame.
 * The wares and what Frampt pays come with a person's talk script (talk.c, tools/export_talk.py). Rules, measured on live DSR:
 * notes/MENUS.md section 13. */
#ifndef SHOPMENU_H
#define SHOPMENU_H

#include <tamtypes.h>

typedef struct { u32 row, item; s32 price, flag, stock; } ShopRow;  /* talk.bin SHOP; stock -1: any number */
void shop_stock(const ShopRow *rows, int n);  /* what restmenu_go(REST_SHOP) will sell; rows: kept */
int shop_bought(void);                        /* something was, in the shop opened last */
/* talk.bin SELL, before restmenu_go(REST_FEED): values, then a u8 per item of the game */
void shop_feed(const s32 *values);

#endif
