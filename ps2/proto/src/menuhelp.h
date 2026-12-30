/* Select on the status screen, an item's page, Level Up or Reinforce: everything darkens but one row, and what its number
 * means stands under it. The rows and texts are the screen's own (drb.h DrbHelp). Rules, live DSR 2026-12-29: notes/MENUS.md
 * section 11. For menu.c and restmenu.c only. */
#ifndef MENUHELP_H
#define MENUHELP_H

#include <tamtypes.h>

enum { HELP_INV, HELP_PICK, HELP_FORGE, HELP_LEVEL };
/* the layout that explains item id's page of numbers in the inventory, a pick list, Reinforce or beside Level Up's column;
 * NULL: it has none (rings, goods) */
const char *help_layout(int where, u32 id);
void help_open(const char *layout);  /* a dialog under the open screen, on its first row; NULL: nothing happens */
void help_close(void);
int help_on(void);
#define HELP_LIGHT 0.215f  /* what is behind them, of its brightness (live DSR) */
void help_input(u16 hit);            /* this frame's buttons (menu_repeat) while it is on: Circle closes it, no other does */
void help_draw(void);                /* over the screen, after everything else of it */
const char *help_text(void);         /* of the row under the cursor (tests) */

#define HELP_KEYS "D-pad:Select " HUD_S_CIRCLE ":Close"

#endif
