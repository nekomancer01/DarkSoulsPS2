/* The bonfire's menus on DSR's layouts (menu.drb F04, C01, S02, S01, C07): the list of what can be done there, its
 * one-line questions, Level Up, Reinforce Weapon / Armor, Repair, the Bottomless Box and Warp's list of bonfires. bonfire.c says what the list holds and acts on its choices;
 * the other screens do their work here and end on the list. Rules: notes/MENUS.md section 8. */
#ifndef RESTMENU_H
#define RESTMENU_H

#include <tamtypes.h>

enum { REST_LEVEL, REST_WEAPON, REST_ARMOR, REST_REPAIR, REST_BOX };  /* restmenu_go */
/* what restmenu_update reports: a row was chosen (restmenu_row), the list was closed, a question was answered YES (the
 * menu is closed then), a bonfire to warp to was chosen (restmenu_row; closed too) */
enum { REST_NONE, REST_PICK, REST_BACK, REST_YES, REST_WARP };

void restmenu_list(const char *const *rows, int n);  /* open the list, on its first row; rows: kept, not copied */
void restmenu_warps(const char *const *names, int n);  /* the bonfires to warp to, or that there are none; names: kept */
void restmenu_say(const char *text);  /* in the list's place, then the list again: a line with OK */
void restmenu_ask(const char *text);  /* a question, on NO */
void restmenu_go(int what);
int restmenu_update(u16 pressed, u16 held, float dt);  /* once a frame while the bonfire has the player */
int restmenu_row(void);
void restmenu_row_set(int row);  /* tests */
int restmenu_open(void);
void restmenu_close(void);
void restmenu_draw(void);
int restmenu_level_price(int level);  /* souls from that level to the next */
/* Test scripts ("rest <cmd>"): at MODE [ROW], says ELEMENT|TAG TEXT (menu.h's says), ask 0|1 (the box's cursor), row N, the
 * Bottomless Box: find ITEM, counts HELD STORED (the row under the cursor) */
void restmenu_test_cmd(const char *cmd);

#endif
