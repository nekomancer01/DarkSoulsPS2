/* The gesture bar: Select in the world opens menu.drb's F15, seven gestures to play and a list to put others in their
 * places from. Rules, live DSR 2026-12-29: notes/MENUS.md section 10. A gesture is a request of the player's ESD (group 1
 * states 257-271) whose animation weapres.c reads once the cursor is on it. */
#ifndef GESTURE_H
#define GESTURE_H

struct Player;

int gesture_open(void);
/* Once a frame before the Start menu's update, with this frame's buttons; 1: it was open, no other menu gets them */
int gesture_update(unsigned short pressed, unsigned short held, float dt, const struct Player *p);
void gesture_draw(void);
int gesture_request(void);  /* the ESD request of the gesture just chosen, once its animation is here; else 0 */
void gesture_test_cmd(const char *cmd);

#endif
