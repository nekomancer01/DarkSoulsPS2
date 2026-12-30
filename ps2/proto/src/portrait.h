/* portrait.h: the player standing on a menu screen's plate (the Status screen's second page), drawn over the finished
 * menus by the characters' own VU1 programs. notes/MENUS.md section 9. */
#ifndef PORTRAIT_H
#define PORTRAIT_H

#include <gsKit.h>
#include "player.h"

/* menu.c, in every frame that shows it: the plate's box on the 640x448 screen; light: 1, less while an explanation
 * darkens the screen */
void portrait_show(float x0, float y0, float x1, float y1, float light);
/* of the figure asked for in this frame: turned by yaw, or its head and shoulders alone (character creation) */
void portrait_view(float yaw, int head);
void portrait_hole(void);  /* where the figure goes, once the plate is drawn: what is drawn after this stays in front of it */
int portrait_on(void);  /* asked for in this frame */
/* in an open segment of the characters' buffer, after the menus (frame.c phase_present) */
void portrait_draw(GSGLOBAL *gs, const Player *p, float dt);

#endif
