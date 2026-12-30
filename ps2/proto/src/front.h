/* The screens before the game: the title and its list, the saved games (Data List), character creation. They run inside
 * the frame loop over a black screen, the world held still behind them, so a game is entered as a warp arrives
 * (bonfire.c game_enter). Rules and how DSR was measured: notes/MENUS.md, "The title". */
#ifndef FRONT_H
#define FRONT_H

#include "player.h"

#ifndef TITLE
#define TITLE 1  /* switches.h: 0 boots straight into the newest saved game */
#endif

/* The title. At boot (main loop's start, unless a test script runs) and after Quit Game; saved: 0 when the game could not
 * be written, so what is behind the title is newer than its files */
void front_open(int saved);
int front_on(void);  /* the world does not run nor show */
/* Once a frame before the other menus, pressed / held as menu_update's, in: the right stick turns the figure. 1 while it
 * is on. A test script that starts closes what it did not open */
int front_update(unsigned short pressed, unsigned short held, const Input *in, float dt, Player *pl);
void front_draw(void);
/* Test scripts ("title <cmd>"): open, at MODE [ROW], says TAG TEXT (a value of the character's page), used GAME NAME|- (its
 * character), row TEXT (the list's), ok 0|1 (a box's cursor), name TEXT (typed at once), fill NAME CLASS (creation: the first row of every other
 * list, the cursor on Accept), body HP MAX HOLD (the player's
 * HP and how it holds its weapon: 1 one-handed, 3 both hands) */
void front_test_cmd(const char *cmd);

#endif
