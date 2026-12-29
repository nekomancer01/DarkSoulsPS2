/* The player's anim table: player.gd's anims (the moves and every a00 version, src/player_data.h) followed by the
 * anims of the weapon sets weapres.c has loaded, each set a run of entries installed while it is resident. An anim is
 * an index into it (Player.anim / loco / ovl_anim ...); a set's run stays put while any of them plays (weapres.c
 * pins it), and an unloaded run is dead (key -1, move -1) until another set takes it. */
#ifndef PLAYER_ANIMS_H
#define PLAYER_ANIMS_H

#include "player_data.h"

extern AnimData *anim_tab;
extern int anim_count;  /* entries in use, dead ones between them included */

/* Boot (weapres_init, before player_init): the table with player.gd's entries and room for the sets */
int anim_table_init(void);
/* A set's anims into a run of dead entries after player.gd's (else at the end): its first index, -1 when the table is
 * full. The entries point into the set's loaded blob; their id is the clip key model_anim finds once the set's clips
 * are added (model_clips_add) */
int anim_install(const AnimData *a, int n);
void anim_uninstall(int first, int n);

#endif
