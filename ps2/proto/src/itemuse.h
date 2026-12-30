/* Which options an item has in the menu, and how a use starts (notes/MENUS.md sections 2-4): the rules on its
 * EquipParamGoods row (items.h GR_*) with the player's state, the YES / NO question some items ask first, and the
 * request that makes the player use it. The use itself (anim, effect, consumption) is the player's: player.c. */
#ifndef ITEMUSE_H
#define ITEMUSE_H

#include <tamtypes.h>
#include "player.h"

int item_usable(u32 id);          /* Use Item is allowed now */
int item_busy(void);               /* in the air or an item in use: no Use Item, no Drop, for any item */
int item_droppable(int i);        /* so is Drop, of the inventory entry prog.inv[i] */

/* Use n of an item from the menu, which is closed by then: its question first when it has one */
void itemuse_menu(u32 id, int n);
/* The player's item request this frame (player.c, once a frame): Square with the quick item, or what the menu or a
 * question's YES asked for. 1: use chr_stats' item now */
int itemuse_request(Player *p, int square, float dt);

/* The question: up (the stick still moves the player, no button does anything to it, Start neither), its buttons, its
 * box (in the item get dialog's screen, which src/pickup.c opens) */
int itemuse_asking(void);
/* An Event_text with OK in the same place ("It's locked"): as a question, Cross or Circle closes it (live DSR). line: the
 * text alone for two seconds, in nobody's way ("Used Basement Key") */
void itemuse_say(int text);
void itemuse_line(int text);
void itemuse_update(float dt);     /* once a frame */
void itemuse_input(unsigned short pressed);
void itemuse_cancel(void);
void itemuse_draw(void);

#endif
