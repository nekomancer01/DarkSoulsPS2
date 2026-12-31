/* Internal interface of the player modules (player.c, player_loco.c, player_stamina.c, player_move.c, player_esd.c,
 * player_draw.c): constants and functions more than one of them uses, by the module that defines them. */
#ifndef PLAYER_I_H
#define PLAYER_I_H
#include "player.h"
#include "esd.h"
#include "model.h"
#include "player_data.h"
#include "items.h"

#include "player_anims.h"

/* the player anims (player_anims.h: player.gd's and the loaded weapon sets'); after the includes: model.h has an
 * `anims` field */
#define anims anim_tab
#define ANIM_COUNT anim_count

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
TaeList anim_events(int anim);  /* an anim's events as tae.h asks for them, none for -1 */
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
#define MOVE_CLASSES 5  /* a movement set: its group x 5 + the load class (0 the Dark Wood Grain Ring's, 1 .. 4 by load) */
int move_set(void);
float load_class_pos(void);
#define CTX_A0_MOVE_CANCEL 0x20  /* ctx+0xA0 bit 5: ChrActionFlag 11 / 78 or flag 11's TAE 300 ramp (FUN_14037b3e0) */  /* the position inside the equip load class, 0..1 (TAE 300 cancel ramps' input 1) */
/* the locomotion loops (0 walk / 1 run / 2 dash) of a movement set as a00's anims, which loco_clip plays from the weapon's
 * locomotion set (two-handing the Longsword: a10's), and a loop's gait (ESD f219: 1 walk, 2 run, 3 dash) */
int loco_anim(int set, int gait);
#define LOCO_ANIM(p, set, gait) loco_clip(p, loco_anim(set, gait))
/* locked on: walk or run, forward / back / left / right */
int strafe_anim(int set, int run, int dir);
#define STRAFE_ANIM(p, set, run, dir) loco_clip(p, strafe_anim(set, run, dir))
extern const int walk_anim[3][4], run_anim[3][4];  /* the light, medium and heavy sets' */
#define STOP_IDLE (-2)  /* p->stop_anim: a walk's stop, drawn as the idle (not a00 804) */
int loco_gait(int a);
#define IS_RUN(a) (loco_gait(a) == 2)
#define IS_DASH(a) (loco_gait(a) == 3)
/* the quick turns: run a00 640 (group 0 state 38), dash a00 610 (state 37) */
int is_side_strafe(int a);  /* a locked strafe's left / right loop (any movement set) */
#define IS_SIDE_STRAFE(a) is_side_strafe(a)
#define IS_LOCK_TURN(a) (anim_base(a) >= ANIM_LOCK_TURN_L && anim_base(a) <= ANIM_LOCK_TURN_LR)
#define IS_QTURN(a) (anim_base(a) == ANIM_QUICK_TURN || anim_base(a) == ANIM_DASH_TURN)
int dash_stop_anim(const Player *p);  /* a00 511 in the light movement set, 761 in the medium and heavy ones */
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
int player_esd_env(EsdCtx *c, int id, const float *a, int n, float *out);
int player_esd_cmd(EsdCtx *c, int bank, int id, const float *a, int n);

/* player_weapon.c: the equipped weapons and DSR's anim resolver (FUN_140325f70) */
int sel_hand(const Player *p, int sel);    /* the hand a weaponSel names (HAND_R / HAND_L) */
const ItemWeapon *hand_weapon(int h);      /* a hand's active weapon (Fists when empty; NULL without WEPN) */
int anim_key(int key);                     /* the anim with this key (set * 10000 + id, a00 bare), -1 none */
/* The whiff (combat.c): an attack whose ChrActionFlag WHIFF_FLAG window closes with nothing hit goes on as its entry +
 * WHIFF from the same time, WHIFF_LAG after the window's end; player_whiff swaps the playing action for that entry
 * without a fade (player.c) */
#define WHIFF_FLAG 42
#define WHIFF 40
#define WHIFF_LAG (2 / 60.0f)
void player_whiff(Player *p, int anim);
/* The run-up (player_esd.c): the halberds' running attack (a38 / a67 x3500, x4500) plays its run-up entry first, + 2
 * out of a dash, + 1 out of a backstep, then itself; run_up_end starts the attack when the run-up has played */
int run_up_for(const Player *p, int anim);
void run_up_end(Player *p);
int anim_for(const Player *p, int sel, int id);  /* c1_3(weaponSel, animId) -> anim, -1 not exported */
int loco_set_id(const Player *p);          /* the locomotion set (weaponSel 2): 0 = a00, else a02 / a03 / a10-a16 */
int anim_base(int a);                      /* the move an anim is a version of (ANIM_<move>) */
int loco_clip(const Player *p, int a00);   /* an a00 locomotion anim as the current locomotion set plays it */
int loco_clip_in(int set, int a00);        /* ... as a given set plays it */
int anim_hand(const Player *p, int sel);   /* the hand an anim requested with this weaponSel plays for */
int anim_stamina(int a, int hand);         /* its stamina cost from its behaviour windows and the hand's variation */
int throw_able(const Player *p);
void anim_set_hand(Player *p, int hand);
int weapon_f311(const Player *p, int sel);  /* the weaponSel's weapon's durability, -1 at 0 (ESD f311) */
int weapon_f312(const Player *p, int sel);  /* its special spends durability in that hand (f312) */
int weapon_durability(const Player *p, int h);     /* hand h's weapon's durability (its maximum when not held) */
void weapon_wear(const Player *p, int h, int n);   /* spend n of it (floored at 0; n < 0 gives it back) */
float weapon_dur_factor(const Player *p, int h);   /* its attack factor: 1, 0.7 at <= 30 %, 0.5 broken */
int weapon_too_heavy(const Player *p);     /* STR below the checked weapon's properStrength (vt+0x550) */
int esd_anim_for(const Player *p, int sel, int id);  /* anim_for with the c1_134 override (FUN_140325f70) */  /* anim_hand + the weapon's variation / model as the anim starts */         /* the right weapon can backstab / riposte (its rows have the throw's) */
int switch_request(const Player *p);      /* ESD f109: which weapon switch is asked for */
int hand_motion(int h);                    /* wepmotionCategory of a hand's weapon */
int hand_guard_motion(int h);              /* guardmotionCategory (f278) */
int two_hand_guard_motion(const Player *p);  /* f278(-1) */
/* TAE sets by number: a00 shared, a02-a16 the locomotion sets (wepmotionOneHandId / BothHandId), a20-a48 the weapon
 * categories' attacks (wepmotionCategory), a50 and up the special attacks (spAtkcategory) */
#define LOCO_SET(s) ((s) > 0 && (s) < 20)
#define ATTACK_SET(s) ((s) >= 20)
/* player_bow.c: bows and crossbows (the ammo, the shot) */
int bow_no_ammo(const Player *p, int sel);  /* ESD f245(sel): the hand's bow / crossbow has no usable ammo */
int bow_turning(const Player *p);           /* ESD f259 / f260: a turn in place (TurnAnim) playing */
void bow_events(Player *p);                 /* the upper body's TAE weapon / ammo switch and hold style events */
void bow_event(Player *p, int type);        /* one of them */
void player_set_hold(Player *p, int style); /* the hold style (c1_104, TAE 32: player_esd.c) */
int bow_hand(int h);                        /* the hand holds a bow / crossbow */
int bow_ammo_slot(const Player *p, int h);  /* the equip slot (EQ_ARROW ..) it shoots from, -1 not a bow */
int bow_shot_variation(const Player *p, int h);  /* its usable ammo's behaviorVariationId, -1 none */
void bow_shot_taken(const Player *p, int h);     /* one of that ammo used up */
void bow_aim_frame(Player *p, int l1);      /* the aim mode: L1 toggles it (two-handed bow), the facing */

/* player_draw.c: the vertical torso aim (TAE 232) - player_torso_frame eases p->torso toward the playing action anim's
 * aim at t (once a frame, before anything poses the body), player_torso_pose turns a pose's Spine / Spine1 by it;
 * player_draw_drop: the drawn body's foot placement offset last frame (m, added to pos.y; 0 before any draw) */
void player_torso_frame(Player *p, const AnimData *an, float dt);
void player_torso_pose(const Player *p, BoneLocal *pose);
float player_draw_drop(void);
/* the last drawn pose: its bones' model-space matrices into ms (as model_world at the origin, yaw 0: 0..8 the rotation,
 * 9..11 the position), where it stood (x, y with the drop, z, the drawn yaw); returns the bone count (LAB_POSEDUMP) */
int player_draw_bones(float (*ms)[12], float at[4]);
void player_draw_standing(const Player *p, float t);  /* the one-handed standing clip at t, at the origin, facing +z (portrait.c) */
/* player_drawn_world: the last drawn pose's bones in world space, as drawn (the player's hit capsules ride it); the
 * bone count, 0 before the first draw */
int player_drawn_world(float (*w)[12]);
/* the last drawn frame's fade (before the guard layer, the twist, the torso aim, the foot placement): its two poses in
 * model space and the target's weight (1: no fade) */
float player_draw_fade(float (*from)[12], float (*target)[12]);

#endif
