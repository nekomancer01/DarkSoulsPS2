/* A place's name in large letters on entering it (notes/MENUS.md "Place names"; menu.drb F23_MapName, the names' pictures
 * from names.bin, tools/export_menu.py). Which place: the collision part under the player (drawgrp.c dg_floor_name). */
#ifndef PLACENAME_H
#define PLACENAME_H

void placename_init(void);  /* boot, after items_init and hud_init */
void placename_reset(void);  /* another game goes on: the place it does so in says nothing */
/* Once a frame inside the HUD's draw (hud.c): dt 0 while the game stands still */
void placename_draw(float dt);
void placename_test_cmd(const char *s);  /* testscript "place ID": the name on the screen, 0 none */

#endif
