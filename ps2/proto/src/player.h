#ifndef PLAYER_H
#define PLAYER_H

#include "render.h"

/* One frame of controller input, already mapped from the pad (or the demo script) */
typedef struct Input {
    float mx, my;      /* the move vector: the left stick through DSR's radial dead zone (input_move), length 0..1;
                        * my > 0 = forward (away from camera) */
    float raw_x, raw_y;  /* the left stick as read (-1..1), before the dead zone: records and tapes keep these */
    float cx, cy;      /* right stick */
    int r1;            /* R1 pressed this frame */
    int circle;        /* Circle held */
    int circle_used;   /* ... from a press a menu took (menu_filter_input): it can dash, not roll or step */
    /* held this frame (presses are found against the previous frame in player.c): R1, R2, L1, L2 */
    int r1_held, r2_held, l1_held, l2_held;
    int r3;            /* R3 pressed this frame: lock-on toggle */
    int square;        /* Square pressed this frame: use the quick item */
    int triangle;      /* Triangle pressed this frame: two-hand toggle */
    int gesture;       /* a gesture chosen on its bar: its request slot, else 0 */
    int dpad;          /* d-pad presses this frame: 1 up, 2 down, 4 left, 8 right */
    int dpad_held;     /* d-pad held this frame, the same bits (the bow's aim camera zooms while up / down is held) */
} Input;

/* ST_JUMP / ST_LAND play one animation like ST_ATTACK / ST_ROLL; ST_FALL = airborne loop; ST_DEAD = fall death */
typedef enum { ST_IDLE, ST_MOVE, ST_ATTACK, ST_ROLL, ST_JUMP, ST_FALL, ST_LAND, ST_DEAD } PlayerState;

/* ESD request slots (PadManipulator byte +0x84 + slot; f100 / f102 / f108 argument) */
#define REQ_SLOTS 53
#define REQ_R1 0
#define REQ_BACKSTEP 10
#define REQ_ROLL_F 15
#define REQ_JUMP 42
#define REQ_ITEM 14
/* PadManipulator FUN_140396860 writes: R1 -> slots 0 and 7, R2 -> 5; L1 / L2 by the left weapon (two-handing: the
 * held one; player.c): L1 -> 1 and 21 (21 = the guard hold) when it can guard or two-handing, 51 unless it can guard (two-handing a weapon
 * that cannot: both); L2 -> 20 (the
 * parry) when it can parry, else 52; 19 = 51 || 52. c0000 group 1 state 0 enters the parry (86) on f239 =
 * f100(20), the left-hand weapon attack (55) on f238 = f100(19) */
#define REQ_R1_STEP 7
#define REQ_L1 1
#define REQ_CAST_R 2
#define REQ_CAST_L 3
#define REQ_R2 5
#define REQ_L_ATK 19
#define REQ_L2 20
#define REQ_GUARD 21
#define REQ_L1_ATK 51
#define REQ_L2_ATK 52
#define REQ_GESTURE 22  /* .. 36: the gestures (group 1 states 257-271; gesture.c) */
typedef struct Player {
    V3 pos;
    float yaw;          /* facing; forward = (sin yaw, 0, cos yaw) */
    PlayerState state;
    int anim;           /* ANIM_* playing in ST_ATTACK / ST_ROLL */
    float t;            /* time in that animation */
    float speed;        /* current locomotion speed, m/s */
    int loco;           /* the locomotion loop while moving (player_loco.c loco_anim as loco_clip plays it, or a strafe) */
    float loco_t;       /* time in the looping walk/run/dash animation, advanced by speed */
    float idle_t;
    int stamina, stamina_max;  /* int, as chr+0x3F8 / +0x3FC in the game */
    int stamina_due;    /* the playing action pays stamina at its behaviour events (TECH_DEBT esd-3) */
    unsigned long long stamina_paid;  /* ... the event windows it has paid (bit = window index: nwin <= 64) */
    float regen_acc;    /* fractional regen carried between frames (chr+0x1E0) */
    float regen_off;    /* the TAE 225 regen register as the cut (1 - ctx+0x9C / 100): player_stamina.c regen_step */
    float dash_acc;     /* dash time since the last -1 tick (chr+0x1F0) */
    float dash_lock;    /* no-dash timer after a dash emptied stamina (chr+0x1F4) */
    int gait;           /* -1 no stick, 0 walk, 1 run (WalkAnim_Twist +0x140) */
    int gait_prev;      /* last frame's gait (the drawn body's turn rate reads it) */
    float run_t;        /* time in the run gait (WalkAnim_Twist +0x1B8) */
    float run_hold;     /* run gait with the stick under RUN_OFF: how long (WalkAnim +0x270; walk after RUN_HOLD) */
    float still_t;      /* time with no move input (WalkAnim +0x1C0): the large turn needs > TURN_STILL */
    float yaw_lag;      /* the drawn body's yaw minus the facing (DSR TurnAnim +0x74 and its SpinJoints on Upper_Root /
                         * Lower_Root): the facing snaps to the stick, the body follows at the turn rate */
    int lag_fast;       /* a swing's restart: the body closes its lag at the standing rate until it has caught up */
    float want_yaw_prev;  /* last frame's stick heading while moving (the quick turn's 105 deg jump test) */
    float cam_prev;     /* last frame's camera yaw: the stick turns by it (DSR moves the character before its camera) */
    int cam_prev_ok;
    int quick_turn;     /* ctx+0x1DC bit 0 (dashing) / 1 (running) set by a quick turn, for the ESD's next step */
    /* ESD request model, as the exe's ESD context (ctx = ChrCtrl+0x48) and PadManipulator keep it */
    unsigned char trig[REQ_SLOTS];        /* pad requests made this frame (manipulator +0x84[slot]; f100) */
    unsigned char latch[REQ_SLOTS];       /* buffered requests (ctx+0x468[slot]; f102 / f108) */
    unsigned char req_enable[REQ_SLOTS];  /* ctx+0xF2[slot]: "Anim Cancel" ChrActionFlags of the playing anim */
    unsigned char req_buffer[REQ_SLOTS];  /* ctx+0x1A0[slot]: "Key Input" ChrActionFlags: presses latch only here */
    /* hold-type requests (FUN_140388790): the pad's held state and hold time (manipulator +0xF0[slot]), hold windows
     * opened by ChrActionFlags (ctx+0x127 / +0x15C, FUN_140340580), the hold latch (ctx+0x3F4), the held result
     * read by f220 / f243 (ctx+0x2E1) and the slot-21 hold timer (ctx+0x320) */
    unsigned char pad_held[REQ_SLOTS], pad_prev[REQ_SLOTS];
    float hold_time[REQ_SLOTS];
    unsigned char hold_en[REQ_SLOTS], hold_acc[REQ_SLOTS], hold_latch[REQ_SLOTS], held[REQ_SLOTS];
    float hold_timer21;
    /* upper-body layer (ESD c1_4 / c1_13 on layer 4: the guard poses) over the locomotion */
    int ovl_anim;          /* ANIM_* or -1 */
    float ovl_t;
    int ovl_loop;
    float ovl_blend;       /* its fade-in: the anim's TAE 16 time, else the command's argument */
    int ovl_was;           /* it played last frame (its end brings the idle in from its start) */
    int ovl_missing;       /* the ESD asked for an upper-body anim this build does not carry */
    int ovl_cmd;           /* ESD command that started it: 3 (c1_3, ends f0) or 4 / 13 (end f1) */
    int motion_mode;       /* c1_109 (chr+0x270): 11 in every guard state of group 1 */
    int guarding;          /* guard up: an upper-body guard anim in motion mode 11 */
    int guard_hit;         /* a guarded hit landed this frame (f237 picks the guard row) */
    int parrying;          /* the parry anim's Parry attack window (TAE AttackType 64) is open */
    float fwd_flick;       /* time since the stick went from the dead zone to forward (f212, kick / jump attack) */
    float prev_tilt;
    void *lock;            /* lock-on target (CombatChr), NULL none (DSR's lock byte, PlayerIns+0x1A0) */
    void *lock_keep;       /* the target the locomotion still strafes on the frame after the lock dropped */
    int lock_rel;          /* R3 let the lock go this frame: it drops at the next */
    void *lock_soft;       /* not locked: last frame's best target (R3 takes it while it stays in range) */
    void *lock_next;       /* the right stick's switch: the lock moves to it next frame */
    int lock_pt, lock_keep_pt, lock_soft_pt, lock_next_pt;  /* which of the target's lock points (dummy 220-227) */
    float lock_range;      /* LockCamParam chrLockRangeMaxRadius of the floor's row, blended 0.1 a frame (+0x152C) */
    float lock_cool;       /* the switch's cooldown (LockTgtManImp +0x1440) */
    float lock_dead_t;     /* the locked target's time since it died or fell past 0.5 m (DSR keeps it 0.8 s) */
    int hold_style, hold_req;  /* ESD f207 (1 one-handed, 3 the right weapon two-handed) / f104 request (0 none) */
    int anim_hand;      /* the hand the playing anim is for (HAND_R / HAND_L: its weapon's behaviour rows, hits) */
    int switch_req;        /* ESD f109 this frame: 1 right weapon switch, 2 left (states 217 / 218) */
    float hitstop;         /* s the playing action anim stays frozen (AtkParam hitStopTime of a hit that landed) */
    int item_used;         /* ANIM_* + 1 of the item anim whose TAE 65 effect was applied, 0 none */
    float item_t;          /* its anim time then (a restart of the same anim re-arms it) */
    float item_prev;    /* p->t at the last frame's look for it */
    unsigned char ammo_idx[2][2];  /* the active ammo slot (0 / 1) per hand (HAND_R / HAND_L) and kind (0 arrows,
                                    * 1 bolts): DSR's equip +0x18 / +0x14 / +0x20 / +0x1C (player_bow.c) */
    unsigned ev_serial, ev_done;   /* player_bow.c: the anim play (anim_serial) whose events in ev_done (window bits)
                                    * have fired */
    int aim;                       /* the bow's aim mode (PlayerIns+0x2A6 bit 4, player_bow.c bow_aim_frame) */
    float aim_yaw;                 /* the aim camera's yaw while aiming (cam_input.c), the facing it keeps */
    int ovl_ev_anim;               /* ... and the upper-body layer's: its anim and time last frame, events fired */
    float ovl_ev_t;
    unsigned ovl_ev_done;
    int strafe;            /* locked locomotion direction: 0 forward, 1 back, 2 left, 3 right */
    int strafe_cls;        /* last frame's locked direction class (WalkAnim +0x13C), -1 none (standing, not locked) */
    float strafe_a;        /* the move's angle from its class's clip direction (WalkAnim_Twist's A, rad): turns the
                            * clip's motion onto the stick and the legs (player_draw) */
    float twist;           /* the Master SpinJoint's angle (WalkAnim_Twist): closes on strafe_a while moving locked on,
                            * on 0 otherwise, TWIST_RATE per 60 Hz frame; every root motion turns by it */
    float look_t;          /* locked on: the target's heading from the facing, handed to the head and spine (TurnAnim
                            * +0x68's T: player_draw); 0 otherwise (free movement zeroes it every frame) */
    float torso[2];        /* the vertical torso aim (TAE 232): Spine's and Spine1's tilt now, rad, > 0 up
                            * (player_draw.c player_torso_frame / player_torso_pose) */
    float twist_to;        /* the target handed to twist_step last frame */
    int twist_on, twist_was; /* moving locked on (an A for the joint) this frame / last frame */
    int twist_done;        /* stepped this frame (player_update clears it: one step a frame) */
    float lock_ref;        /* locked on, standing: the facing the standing turn is measured from (TurnAnim +0x70) */
    int lock_ref_on;       /* lock_ref set (TurnAnim +0x38) */
    void *throw_cc;        /* a backstab / riposte in progress: its target, anim, the damage windows already applied */
    int throw_anim;
    unsigned long long throw_done;  /* (bit = window index) */
    int anim_var, anim_model;
    int anim_override;     /* c1_134 SetAnimOverride (ctx+0x440): played instead while the weapon is too heavy */  /* the variation and model of the weapon the playing anim started with (its hits) */
    unsigned ctx_a0, ctx_a4;              /* ChrActionFlag bit sets (ctx+0xA0 / +0xA4) */
    unsigned ctx_1dc;                     /* ESD command flags (ctx+0x1DC; c1_107 ... c1_147) */
    int no_magic;                         /* ctx+0xF1 (flag 97): magic / item slots 2, 3, 14 disabled */
    int accept_all_state;                 /* group-1 state where c1_146 set ctx+0x1DC bit 19 */
    unsigned char ctx_1e0, ctx_454;       /* c1_133 / c1_140 values (read by f267 / f293) */
    int esd_layer, esd_group;  /* c1_3 layer (anim slot priority) and ESD group of the playing ESD anim */
    int esd_loco;       /* ESD c1_101: locomotion (WalkAnim) enabled */
    float circle_held;  /* seconds Circle has been down: tap = roll / backstep, hold = dash */
    /* Circle's stick memory (player.c roll_memory): the stick of the last frames (tilt, world heading, age in s),
     * the backstep armed at the press (stick centred), a step already fired this press, the roll's heading */
    float stick_mem_tilt[6], stick_mem_yaw[6], stick_mem_age[6];
    float stick_mem_x[6], stick_mem_y[6];  /* the stick's own axes (lateral, forward) per frame: the locked roll's */
    int step_armed, step_fired, roll_yaw_set;
    float roll_yaw;
    /* the locomotion's clips as DSR's anim blender keeps them (player_loco.c lb_*): the standing clip, the loops, an
     * action fading out under them; the last one not fading out is the current one. Empty = standing, full weight */
    struct LocoClip {
        short kind;     /* 0 standing, 1 a loop (ANIM_*), 2 an action fading out (ANIM_*, its root motion), 3 the
                         * guard's lowering (weight, no motion, not drawn) */
        short anim;
        unsigned char out, fresh, born;  /* fading out; its fade started this frame (no fade yet); the clip itself
                                          * started this frame (no time yet) */
        unsigned char held; /* an action the ESD left: its time stays, its last frame's root motion goes on */
        float t, e, blend, w0, w;  /* clip time, fade time, fade length, weight at the fade's start, weight now */
        float ya;       /* an action's: the facing its anim began at (its root motion's frame) */
    } lb[8];            /* (LB_MAX, player_i.h) */
    int nlb;
    struct {            /* the clips an action replaced (player.c start_anim), as they were on its start frame, and
                         * the standing clip's state: they fade out under it in the drawn pose (player_draw.c) */
        struct LocoClip lb[8];
        int n, stand_stop, stop_anim;
        unsigned serial;  /* the action's anim_serial */
        float stand_t, idle_t;
    } lb_left;
    int lb_act;         /* the action anim playing last frame (ANIM_*), -1 none: it fades out under what follows */
    float lb_act_t;
    int loco_cut;       /* the run came out of a large turn: no blend-out, a dead stop (player.c) */
    int loco_pending;   /* the stick left the dead zone last frame from standing: the loop clip starts this frame */
    int turning;        /* a large turn on the spot playing (a00 620, player.c TURN_LARGE) */
    int anim_src;       /* who started the playing anim: 1 the ESD (c1_3 / its death anims: what DSR's ChrCtrl+0x400
                         * shows), 2 the engine (events, throws, the large turn, the dash stop), 0 none */
    int invincible, hitting;
    float frame_dt;     /* last update's dt, for animation blending in player_draw */
    unsigned anim_serial;  /* start_anim's count: a restart of the same anim is a new play for the pose */
    float pose_blend;      /* the playing anim's pose fade-in, s (TAE event 16, else the ESD's blend argument) */
    int fade_anim;         /* the action anim it replaced (still drawn under it during pose_blend), -1 none */
    float fade_t;          /* that anim's time when it was replaced */
    int fade_stop;         /* an ESD stop (c1_3 -1) ended the action this frame: fade_anim holds it for a start now */
    int sync_b;            /* c1_12's second clip (an anims index) played with the action, synced to it; -1 none */
    int chain_next;        /* the attack its run-up leads into (anims index + 1; 0 none) and its hand: the halberds'
                            * running attack (player_esd.c run_up_for) */
    int chain_hand;
    float sync_w, sync_rate; /* its weight (f272), and the action's time rate that ends both at their blended length */
    int stand_stop;        /* the standing clip came from a stop: drawn as a00 804, then the idle (player_draw.c
                            * STOP_STAND) */
    int stop_anim;         /* that stop's own clip (ANIM_STOP_B / L / R, a run strafe's), -1: a00 804 (a run's), -2: the
                            * idle (a walk's) */
    float stand_t;         /* s since that standing clip came in */
    unsigned stand_serial; /* player_stand's count: the drawn pose starts afresh (no fade from the old spot) */
    float dash_t;          /* s in the dash loop (WalkAnim's dash timer: the jump, the dash quick turn) */
    int on_map;         /* walk on the map's navmesh instead of the infinite plane */
    int hp_own;         /* the part of hp_max the stats give (chrstat.h) */
    int hp, hp_max;     /* max from VIT (combat_player_hp_max, 594 for the Warrior); < 0 when dead (ESD f1000() < 0) */
    int last_fall_damage;  /* HP lost on the latest landing (HUD) */
    int deaths;            /* deaths so far (HUD) */
    float land_h;          /* height of the latest fall at its landing (ESD f224 once on the ground) */
    int airborne;       /* character proxy in the air (no floor within the step limits) */
    V3 vel;             /* the character proxy's velocity, m/s (its last update's: airborne, the carry and gravity) */
    float fall_y0;      /* height where the player left the ground (fall distance = fall_y0 - y) */
    V3 slide;           /* ChrProxy+0x120: slide velocity on ground steeper than 35 deg (the proxy's, pxproxy.c) */
    float floor_n[3];   /* normal of the floor the proxy stood on last frame (0 0 0 airborne) */

    float jump_window;  /* FUN_140398920 +0x340: 0.2 s after releasing Circle while dashing, a new press jumps */
} Player;

void player_init(Player *p);
/* the lock-on target's lock point (its dummy poly on the posed model; DSR's facing and camera track it), 0 when not
 * locked */
int player_lock_target(const Player *p, float out[3]);
/* The camera's view for this frame's move, and this frame's right stick and R3 for the camera's update after it
 * (src/cam_input.c: the frame's input phase, and the Lab's script runner) */
void cam_input(const Player *p, const Input *in, float *cam_yaw, float *cam_pitch, float dt);
/* The yaw the body is drawn (and the weapon placed) at: the facing plus the turn lag (Player.yaw_lag) */
float player_body_yaw(const Player *p);
int player_move_set(void);                  /* MoveParam row of the load class: 0 / 5 / 10 / 15 */
int player_regen_pct(const Player *p);      /* TAE 225 regen percent in force now (DSR ctx+0x9C) */
/* DSR's follow camera after the player's move (frame.c's simulate phase; cam_input.c): the eye and target out, then
 * r_camera. *cam_y = the smoothed player height, *cam_dist = the eye's distance from the target. A test script's camera
 * (cam / tape ... cam) is placed as given instead */
void cam_follow(const Player *p, float cam_yaw, float cam_pitch, float dt, int col_ok, float *cam_y, float *cam_dist,
                V3 *eye, V3 *target);
/* The camera's position as DSR's would show it (before the eye drawn is pulled in front of a wall for the near plane):
 * the Lab's LAB_CAM rows */
V3 cam_shown(void);
/* The next frame's camera snaps behind the player (player_stand: spawns, respawns) */
void cam_snap(void);
/* Last frame's camera as the lock-on manager measures from it: the shown eye and the unit look direction; 0 before
 * the first camera */
int cam_view(float eye[3], float fwd[3]);
/* The bow's aim camera (cam_input.c): its yaw / pitch (pitch > 0 looks down) while the aim mode is on, 0 when off */
int cam_aim_angles(float *yaw, float *pitch);
/* ... and its unit look direction once it is fully in (DSR's ChrCam state 2: the shot flies along it), else 0 */
int cam_aim_view(float fwd[3]);
/* The floor's LockCamParam row (player.c): v = lock range (m), camera distance (m), pivot height (m), the free pitch's
 * lower limit (deg), the lock pitch shift ratio, the vertical field of view (deg); returns the row id (0 also before
 * any floor), -1 without the game data */
int player_lockcam(float v[6]);
/* DSR's auto lock-on option (player.c): a lost target hands the lock to the best other one */
extern int player_lock_auto;
/* cam_yaw: camera heading, so stick input is camera-relative */
void player_update(Player *p, const Input *in, float cam_yaw, float dt);
void player_draw(const Player *p);
/* Restart the ESD (both groups at their first state, requests cleared), e.g. after a respawn */
void player_esd_reset(Player *p);
/* Stand the player afresh where it is: no action, fall, locomotion clip, turn, guard, lock-on, knockback or ESD
 * request carried over (a respawn, a test script's spawn) */
void player_stand(Player *p);
/* Current ESD state id of a group (0 airborne / damage, 1 actions), -1 without an ESD (test scripts, HUD) */
int player_esd_state(int group);
/* Rolling / backstepping (ESD group 1 states 32-35, 37-40) or dashing: breaks objects it runs into (objects.c) */
int player_breaks_objects(const Player *p);
/* TAE id of the attack animation playing (combat.c weapon sweeps), or -1 */
int player_attack_anim(const Player *p);
/* The weapon in a hand (HAND_R / HAND_L) as combat uses it (player_weapon.c): the behaviorVariationId its attacks'
 * BehaviorParam_PC rows use (a variation the build carries rows for), its model (equipModelId: the hit dummies) */
int player_weapon_variation(int hand);
int player_weapon_model(int hand);
/* Does the player play an anim of [first, first + n) (any of its clips: an action, the locomotion's, the upper-body
 * layer, a synced landing, a throw)? weapres.c keeps such a weapon set resident */
int player_anim_used(const Player *p, int first, int n);
/* The variation and model of the weapon the playing action started with (its hits: weapres keeps them resident); 0
 * when no action plays */
int player_anim_weapon(const Player *p, int *variation, int *model);
const char *player_state_name(const Player *p);
/* EMEVD 2003[18] on the player: play c0000 a00 anim `id` (exported ones only, tools/export_player.py) with its root
 * motion, outside the ESD; its length in s, 0 if this build does not carry it */
float player_event_anim(Player *p, int id);
#define STAND_UP_ID 6950  /* where a warp or a death puts the player, they stand up (live DSR); moving cuts it short */
int player_event_anim_playing(const Player *p);
int player_free(const Player *p);  /* stands or walks, nothing on the upper body: no action, no guard, not in the air */
int player_event_anim_id(const Player *p);  /* the event anim playing (its a00 id), -1 none */
/* Time of TAE 231 EzState message `msg` (the event Lua's OnCheckEzStateMessage) in anim `id`, -1 if it has none */
float player_anim_message(int id, int msg);

/* The pads' dead zones (cam_input.c): input_axis for one axis (main.c's idle check; the right stick is read raw and
 * scaled by the camera as DSR's), input_move for the left stick's
 * move vector from its raw x / y. main.c's pad read, the test scripts' stick and approach and the Lab's replay
 * all pass the left stick through input_move, so a script or a recorded trace plays like a real pad */
float input_axis(float v);
void input_move(float x, float y, float *mx, float *my);

#endif
