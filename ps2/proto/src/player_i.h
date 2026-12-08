/* Internal interface of the player modules (player.c, player_loco.c, player_stamina.c, player_move.c, player_esd.c,
 * player_draw.c): constants and functions more than one of them uses, by the module that defines them. */
#ifndef PLAYER_I_H
#define PLAYER_I_H
#include "player.h"
#include "esd.h"
#include "model.h"
#include "player_data.h"

/* the player anims (src/player_data.h, loaded from c0000.pak); after the includes: model.h has an `anims` field */
#define anims (player_data->anims)

/* player.c */
void start_anim(Player *p, PlayerState st, int anim, int stamina_cost);
int playing_anim(const Player *p);
float grad_at(int anim, int type, float t, float none);  /* a TAE ramp's value at t, `none` outside its windows */
int esd_action(const Player *p);

/* player_stamina.c */
int stamina_max_for(int end);
void set_stamina(Player *p, int v);
void stamina_tick(Player *p, int anim, float t, float dt);

/* player_loco.c */
void root_at(int anim, float t, float *fwd, float *side);
float loop_len(int anim);
void turn_toward(Player *p, float target, float dt);
int move_set(void);

/* player_move.c */
extern int respawn_src;  /* this death's respawn point is a streaming source (world_source) */
void respawn(Player *p);
void constrain(Player *p, V3 old);

/* player_esd.c */
extern EsdProgram esd_prog;
extern EsdCtx esd;
extern int esd_ok;
extern int esd_moving;  /* this frame's stick state, for actions the ESD starts */
extern float esd_stick_yaw;
extern int event_anim;
void update_requests(Player *p);
int anim_for(int sel, int id);
int player_esd_env(EsdCtx *c, int id, const float *a, int n, float *out);
int player_esd_cmd(EsdCtx *c, int bank, int id, const float *a, int n);

#endif
