/* Start-button menu: equipment, inventory, status and system with DSR's layouts, names and icons */
#ifndef MENU_H
#define MENU_H

#include "player.h"

/* pressed: buttons that went down this frame, held: down now (libpad PAD_* bits). Start opens / closes, the d-pad moves
 * the cursor (held it repeats), L1 / R1 go to the next screen, L2 / R2 a page, Circle back. Returns 1 while it is open. */
int menu_update(unsigned short pressed, unsigned short held, float dt);
/* What the player gets of this frame's input: seated (the bonfire's menu) nothing, with the Start menu open (menu) the
 * two sticks only, as DSR: every button reads as released */
void menu_filter_input(Input *in, int seated, int menu);
void menu_draw(const Player *p);
int menu_open(void);  /* 1 while any menu screen is up */
/* Test runner: "go ITEM" puts the inventory's cursor on an item, "at MODE ITEM ROW" checks the screen (menu.c
 * MODE_NAMES), the item under the cursor and its place in the tab, "qty N" the quantity box, "ask N" an item's question */
void menu_test_cmd(const char *cmd);
/* A new load (death, warp, Quit Game): nothing lies on the ground any more, whoever dropped it, and the warp's question
 * starts on OK again (live DSR 2026-12-29) */
void menu_loaded(void);
void menu_shut(void);  /* the menu goes, whatever it shows: before a loading screen, which draws from the same memory */
/* where "Warp to selected bonfire" starts: 0 OK, 1 CANCEL once a Drop box was open since the last load (live DSR) */
extern int menu_warp_sel;

#endif
