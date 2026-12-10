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

/* These DSR frame counts become times here: each test puts its boundary half a DSR frame past the count, between two
 * frames. On the Lab's exact 1/30 s steps that changes no decision; on the console the frame time jitters, and a
 * boundary at the count itself would flip on it */
#define DSR_FRAME (1.0f / 60)

/* player.c */
void start_anim(Player *p, PlayerState st, int anim, int stamina_cost);
void lock_turn(Player *p, float want);
void twist_step(Player *p, float target, int at_once, float dt);
int playing_anim(const Player *p);
float grad_at(int anim, int type, float t, float none);  /* a TAE ramp's value at t, `none` outside its windows */
int esd_action(const Player *p);
int in_window(int anim, int type, float t);  /* a TAE window of this type is open at t */
float win_start(int anim, int type);  /* the first window of this type's start, -1 none */
float esd_f272(void);  /* ESD f272: the equip load 0..1, c1_12's blend weight */

/* player_stamina.c */
int stamina_max_for(int end);
void set_stamina(Player *p, int v);
void stamina_tick(Player *p, int anim, float t, float dt);
void stamina_due_tick(Player *p);  /* the playing action's cost, at its STAMINA_AT window */

/* player_loco.c */
void root_at(int anim, float t, float *fwd, float *side);
float root_yaw_at(int anim, float t);
float loop_len(int anim);
void turn_toward(Player *p, float target, float dt);
void face_snap(Player *p, float yaw);  /* the facing snaps to yaw; the drawn body follows (body_turn) */
void body_turn(Player *p, float dt);
int move_set(void);
/* the locomotion loops (walk / run / dash) per movement set, one-handed and two-handed (loco_set picks by hold style:
 * two-handed, 2 left / 3 right, plays a10's), and a loop's gait (ESD f219: 1 walk, 2 run, 3 dash) */
extern const int loco_anim[4][3], loco_anim_2h[4][3];
#define loco_set(p) ((p)->hold_style >= 2 ? loco_anim_2h : loco_anim)
/* locked on: [movement set][walk, run][forward, back, left, right] */
extern const int strafe_anim[4][2][4], strafe_anim_2h[4][2][4];
#define strafe_set(p) ((p)->hold_style >= 2 ? strafe_anim_2h : strafe_anim)
#define STOP_IDLE (-2)  /* p->stop_anim: a walk's stop, drawn as the idle (not a00 804) */
int loco_gait(int a);
#define IS_RUN(a) (loco_gait(a) == 2)
#define IS_DASH(a) (loco_gait(a) == 3)
/* the quick turns: run a00 640 (group 0 state 38), dash a00 610 (state 37) */
int is_side_strafe(int a);  /* a locked strafe's left / right loop (any movement set) */
#define IS_SIDE_STRAFE(a) is_side_strafe(a)
#define IS_LOCK_TURN(a) ((a) >= ANIM_LOCK_TURN_L && (a) <= ANIM_LOCK_TURN_LR)
#define IS_QTURN(a) ((a) == ANIM_QUICK_TURN || (a) == ANIM_DASH_TURN)
int dash_stop_anim(void);  /* a00 511 in the light movement set, 761 in the medium and heavy ones */
/* Locomotion moves as DSR's anim blender does (notes/MOVEMENT.md, "Locomotion"): every clip change (idle, walk, run,
 * dash, the dash stop) starts a new clip that fades in by a smoothstep over its own default blend time (TAE event
 * 16: idle / walk 0.30 s, run 0.333, medium run 0.40, dash 0.50; FUN_14043F1E0), while the clip it replaces fades out
 * from full weight over that same time (FUN_14043F270) and older fading clips go on with their own fades; every clip's
 * time runs on. The root motion is the weighted mean of the clips' root motion over their total weight (the standing
 * clip counts with none; getDeltaReferenceFrame FUN_140843CC0, the total floored at LB_WMIN). That one rule gives
 * DSR's start ramp, its stop, the jump of a short run's release and every gait change. A clip starts on its frame
 * with no time: its time and fade count from the next frame (live: the loop's anim shows one frame after the stick,
 * its time 1/60 there, the weight smoothstep(k / 20) k frames on) */
#define LB_MAX 8
float smooth01(float x);
float lb_blend_of(int kind, int anim);
struct LocoClip *lb_main(Player *p);  /* the current clip: the last one not fading out, NULL standing */
void lb_push(Player *p, int kind, int anim, float t, int now);
void lb_step(Player *p, float dt, float *dx, float *dz, int act);
void lb_sync(Player *p);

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
void esd_step(Player *p, const Input *in, float dt);  /* the ESD's step, the last thing in the frame */
int anim_for(int sel, int id);
int player_esd_env(EsdCtx *c, int id, const float *a, int n, float *out);
int player_esd_cmd(EsdCtx *c, int bank, int id, const float *a, int n);

#endif
