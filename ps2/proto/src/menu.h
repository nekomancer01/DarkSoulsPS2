/* Start-button menu: the Warrior's equipment, inventory and status with DSR's names and icons (read-only) */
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

#endif
