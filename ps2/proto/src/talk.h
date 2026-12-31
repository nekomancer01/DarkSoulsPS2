/* People: what they say when the player comes near or asks them, and the menus they open (shop, blacksmith, covenant
 * questions). Each has a talk script of the game's own (tools/export_talk.py, menu.pak talk.bin), an EzState run by
 * esd.c; this file gives it the player, the flags and the menus (restmenu.h). Only the nearest one's is in memory. The
 * voices are not played: a line shows as long as its voice lasts. */
#ifndef TALK_H
#define TALK_H

#include <tamtypes.h>
#include "player.h"

void talk_init(void);               /* boot, after items_init */
/* Once a frame, before the world gets the pad: 1 when a menu took it, 2 when only Cross was used (a line cut short) */
int talk_input(u16 pressed, u16 held, float dt);
void talk_update(Player *p, float dt);  /* once a frame, in the simulation: who is near, their script */
const char *talk_prompt(void);      /* "Talk" while someone would answer, else NULL */
int talk_action(void);              /* Cross on it */
/* The j-th weapon that a boss's soul makes of weapon id at this smith's, with the soul; undo: what id was made of. 0 none */
int talk_soul_weapon(u32 id, int j, int undo, u32 *to, u32 *soul);
void talk_draw(void);               /* the line being said */
/* Test scripts ("talk <cmd>"): meet ID (waits until that talk id's script runs), on (Cross at each line until nothing more
 * is said), says TEXT ("-": nothing), state N, menu 0|1, reads N (at
 * most N scripts read since the boot). 1: call again next frame, t s after the first; pad: to press */
int talk_test_cmd(const char *cmd, float t, u16 *pad);

#endif
