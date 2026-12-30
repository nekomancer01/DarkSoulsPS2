/* The bonfire's menus and people's on DSR's layouts (menu.drb F04, C01, S02, S01, C07, S00, S06, C05): the list of what can
 * be done there, its one-line questions, Level Up, Reinforce Weapon / Armor, a blacksmith's Modify Equipment, Repair, the
 * Bottomless Box, Warp's list of bonfires, a shop, what Frampt eats, Attune Magic (the last three: shopmenu.c). bonfire.c and
 * talk.c say what the list holds and act on its choices; the other screens do their work here. At a bonfire they end on
 * the list; with someone (restmenu_people) nothing shows after a choice, until their script opens the next one. Rules:
 * notes/MENUS.md sections 8 and 13. */
#ifndef RESTMENU_H
#define RESTMENU_H

#include <tamtypes.h>

enum { REST_LEVEL, REST_WEAPON, REST_ARMOR, REST_REPAIR, REST_BOX, REST_MODIFY, REST_SHOP, REST_FEED, REST_ATTUNE };  /* restmenu_go */
/* what restmenu_update reports: a row was chosen (restmenu_row), the list was closed, a question was answered YES (the
 * menu is closed then), a bonfire to warp to was chosen (restmenu_row; closed too). With people also: a message's OK, a
 * question's NO. REST_JOIN: the covenant to go over to (restmenu_row; the list stays) */
enum { REST_NONE, REST_PICK, REST_BACK, REST_YES, REST_WARP, REST_OK, REST_NO, REST_JOIN };

void restmenu_list(const char *const *rows, int n);  /* open the list, on its first row; rows: kept, not copied */
void restmenu_warps(const char *const *names, int n);  /* the bonfires to warp to, or that there are none; names: kept */
void restmenu_covenants(const char *const *names, int n, int at);  /* the covenants joined so far; at: the player's row */
void restmenu_say(const char *text);  /* in the list's place, then the list again: a line with OK */
void restmenu_ask(const char *text);  /* a question, on NO */
void restmenu_note(const char *text);  /* the same in a box in the middle of the screen */
void restmenu_go(int what);
void restmenu_people(void);     /* what is opened next is someone's, until restmenu_close */
int restmenu_peoples(void);     /* theirs is open, */
int restmenu_idle(void);        /* with nothing on it */
void restmenu_blank(void);      /* nothing on it from now on */
int restmenu_screen(void);      /* the screen that is open, by the number the talk scripts ask for (function 25); 0 none */
/* Modify Equipment's tabs, before restmenu_go: a kind of ascension by its event flag (331 .. 346), if the smith has the ember */
void restmenu_way(s32 ember, s32 way);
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
