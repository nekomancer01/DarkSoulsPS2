/* Enemy AI: DSR's own Lua 5.0 AI scripts (script/aiCommon.luabnd + script/<map>.luabnd) run unchanged on the lua0
 * VM, with the engine side of DSR's goal system in C (ai.c). See notes/PORTING.md "Enemy AI: Lua 5.0 VM".
 *
 * Per NpcThinkParam the engine runs a logic function (logicId: REGISTER_LOGIC_FUNC, e.g. common10000_Logic ->
 * COMMON_EasySetup3) whenever the top goal has no subgoals or the perception state changed; the logic adds top goals
 * (battle goal battleGoalID, NonBattleAct, TeamCallHelp...). Goals are Lua (Name_Activate / _Update / _Terminate /
 * _Interupt, REGISTER_GOAL) or native C++ in the game (Wait, Stay, MoveToSomewhere, Guard, SidewayMove, KeepDist,
 * BackToHome, SpinStep, LeaveTarget, ApproachStep, Parry, CommonAttack), implemented here. The native goals drive the
 * character through AiOut: one action request for the ESD (the exe's ctx+0x528), locomotion, facing, guard pose. */
#ifndef AI_H
#define AI_H

#include "render.h"

/* What the AI asks of its character this frame (read by enemy.c and the ESD env functions) */
typedef struct {
    int req;           /* action request (attacks 3000.., steps 700.., call-help / reply actions), -1 none */
    int move;          /* walk / run along move_yaw */
    int run;
    float move_yaw;    /* game yaw: forward = (sin, 0, cos) */
    int face;          /* turn towards face_yaw */
    float face_yaw;
    int face_move;     /* it is to face the way it moves (face / face_yaw unused) */
    int guard;         /* guard pose anim to hold while moving (DoEzAction / Guard goal: 9910), -1 none */
    int dest;          /* the move heads for dest_pos (MoveToSomewhere / approach / BackToHome): enemy.c routes it
                        * over the navmesh (src/nav.c) and replaces move_yaw by the way there */
    V3 dest_pos;
} AiOut;

/* NpcThinkParam / NpcParam values for one placement (chr.bin variant, tools/export_chr.py) */
#define AI_EXCEL_N 24  /* AI_EXCEL_THINK_PARAM_TYPE__* (ai_define.lua): GetExcelParam index -> value */
typedef struct {
    int npc, think, logic, battle;
    float eye_dist, eye_ang_x, eye_ang_y, ear_dist, ear_cut;
    float nose_dist;         /* NpcThinkParam nose_dist: seen within it in any direction, no sight line (0 = none) */
    float near_d, mid_d, far_d, out_d;
    float sight_forget, sound_forget;
    int goal_action_caution, goal_id_caution, goal_action_find, goal_id_find;
    float call_range, call_min_target_dist;
    float excel[AI_EXCEL_N];
} AiThink;

/* What the AI sees this frame (filled by enemy.c) */
typedef struct {
    V3 pos, home;
    float yaw, home_yaw, radius;
    int hp, hp_max;
    V3 target;               /* TARGET_ENE_0 = the player */
    float target_yaw;
    int target_hp, target_hp_max, target_alive;
    int target_attack;       /* the player's attack anim playing, -1 none */
    int anim;                /* action anim playing (attack / step / damage), -1 none */
    float anim_t, anim_len;
    unsigned act_serial;     /* a count of the actions it has begun */
    /* TAE flag windows of the action (DSR FUN_140340580): 23 the next attack of a combo, 11 / 79 a step or a move, 86 another attack */
    int combo_window, cancel_window, cancel_attack;
    int hit_target;          /* its attack hit the target on the last frame */
    int damaged;             /* a hit landed this frame */
    float eye_h;             /* sight ray start above pos (the exe's sight record +0x30) */
    float target_h;          /* sight ray end above the target's feet (target chr +0x224, record +0x4C) */
    float target_seen, target_heard;  /* x 0..1: how far its effects let it be seen, heard (sp_shown) */
    float target_r;          /* target capsule radius, added to the sight ranges (record +0x50) */
    int nav_block;           /* the world block whose navmesh it walks on (nav.h), -1 none */
    const struct CombatChr *cc, *target_cc;  /* whose effects HasSpecialEffectId asks for */
    float dt;
} AiFrame;

typedef struct Goal Goal;
typedef struct Ai {
    const AiThink *th;
    const AiFrame *f;
    AiOut out;
    Goal *root;
    int index;
    int state, prev_state;   /* AIS_* perception state */
    int fights;              /* its seen target has come near enough, or hit it: battle until forgotten */
    int change;              /* the state changed on the last frame, so this one planned anew (IsChangeState) */
    int changed, failed;     /* plan on the next frame: the state has changed, a goal has failed */
    int arrived;             /* the move this frame asks for is where it was going */
    int blocked;             /* told to walk straight on, and the navmesh ends ahead */
    float search_t;          /* s until the next look for a target */
    float seen_t, heard_t;   /* seconds since the target was last seen / heard (large = never) */
    V3 last_sight, sound_pos;
    V3 event_pos;            /* POINT_EVENT: the middle of the region SetEventMoveTarget named (its home until then: ASSUMED) */
    float event_yaw;
    int event_set;
    unsigned long long raised;  /* interrupt bits (1 << INTERUPT_* code) raised this frame */
    unsigned long long pending; /* raised by the game (ai_raise) for the next update */
    float timer[8], number[16];
    int force_battle;
    int called;              /* TeamHelp: a call from a peer is waiting for a reply */
    int reply_to;            /* index of the caller (TARGET_FRI_0) */
    int calling;             /* TeamHelp_ReserveCall .. TeamHelp_Call */
    int call_done;
    struct { int on, target, dir; float angle, dist; int region, inside; } observe[4];  /* region: its entity id, 0 an area */
    int dash;
    int prev_target_attack, target_attack_seen;
    int prev_anim;
    /* the orders that hold until they are replaced or a goal ends (orders_clear) */
    int mv, mv_target, mv_dir, mv_walk;  /* on its way: to a target, or mv_dist beside it */
    float mv_dist;
    int mv_new;              /* no path to it yet (ai_path) */
    int turn;                /* the TARGET_* / POINT_* it turns to */
    int ez_anim;             /* DoEzAction: asked for every frame for ez_life s */
    float ez_life;
    /* the attack asked for: this frame's ask (-1 none), asked since the goal began, playing (atk_id), over, has hit */
    int atk_req, atk_asked, atk_on, atk_id, atk_over, atk_hit;
    unsigned seen_serial;    /* the action of the last change attack_step saw (AiFrame.act_serial), and whether one played */
    int seen_acts;
    int combo_ok;            /* the script may take the next attack inside flag 23 (ctx+0x31C bit 5; FUN_14060E890) */
    V3 way_to, way_at;       /* where it was last sent, where it was on the last frame (stuck_step) */
    float way_t[2], way_m[2];
    int stuck, held;         /* it got nowhere; the same last frame, with somewhere to go */
    int errors;
    void *cur_goal;          /* goal whose Lua function is running */
    int sees;                /* what its last look for the target found */
    float react_t;           /* s until it is told of the target's attack (INTERUPT_FindAttack) */
    int ev_req[4];           /* EMEVD 2004[17] AI command per slot (ai:GetEventRequest), -1 none; set by enemy.c */
} Ai;

enum { AIS_NORMAL, AIS_CAUTION, AIS_FIND, AIS_BATTLE };

/* Load the scripts (lua0 packs: aiCommon from common.pak, the map's from the area pack) and register the engine
 * functions; returns chunks loaded, -1 on failure */
int ai_scripts(const void *common, int common_size, const void *map, int map_size);
/* a further map's ai_map.lua0 (world blocks) into the same VM */
int ai_scripts_add(const void *map, int map_size);
struct LHeld;
/* world-46: a block's map AI at turn-on (counted chunks, listed in *h) and at its turn-off (h's chunks) */
int ai_block_load(const void *map, int map_size, struct LHeld *h);
int ai_block_drop(struct LHeld *h);
void ai_init(Ai *a, const AiThink *th, int index);
/* One think step + goal update; fills a->out */
void ai_update(Ai *a, const AiFrame *f);
/* Clear all goals (death) */
void ai_reset(Ai *a);
/* EMEVD 2004[20] logic replanning: the top goal's subgoals go, the logic runs again next update; forget (2004[16]
 * target clear): also what it saw / heard */
void ai_replan(Ai *a, int forget);
int ai_goals_in_use(void);  /* goal pool slots held (leak check at world block on / off) */
/* A noise this frame at pos audible within radius (player footsteps, rolls, attacks): "heard" (ear_dist) */
void ai_sound(V3 pos, float radius);
/* Interrupts the game raises (INTERUPT_* codes of ai_define.lua, offered at the character's next update).
 * ai_raise: to one character (its attack rebounded off a guard: 17, its guard held: 5, its guard broken: 9, ...).
 * ai_event: something the target did this frame at pos, offered to every character in battle within radius
 * (the player shooting: 10, using an item: 12, guarding: 7 / 8, swinging and missing: 6, ...). */
enum { AI_I_SuccessGuard = 5, AI_I_MissSwing = 6, AI_I_GuardBegin = 7, AI_I_GuardFinish = 8, AI_I_GuardBreak = 9,
       AI_I_Shoot = 10, AI_I_UseItem = 12, AI_I_ReboundByOpponentGuard = 17, AI_I_TargetIsGuard = 20,
       AI_I_HitEnemyWall = 21, AI_I_SuccessParry = 22, AI_I_ParryTiming = 24, AI_I_MissSwingSelf = 33 };
void ai_raise(Ai *a, int code);
void ai_event(int code, V3 pos, float radius);
/* The way to its destination was searched: a new one it can walk straight to raises INTERUPT_StraightByPath on its next update */
void ai_path(Ai *a, int straight);
/* It has reached the end of its way over the navmesh: every goal of the chain is due on the next frame (an order to walk still
 * ends by its own distance) */
void ai_way_over(Ai *a);
/* ai:IsTargetGuard: the player is holding a guard (set by the player's code; 0 while it has none) */
extern int ai_target_guard;
/* After all enemies updated: drop this frame's sounds, collect garbage */
void ai_end_frame(void);
/* Deepest active goal's name (HUD) */
const char *ai_goal_name(const Ai *a);
/* Allies for call-help / team records / TARGET_FRI_0 (enemy.c registers every Ai with its position) */
void ai_team(Ai **all, const V3 *pos, int n);
/* AI_PERCEPT: DSR's sight check FUN_140618680 and hearing check FUN_140623d10. ai_los answers whether nothing solid lies between two points (enemy.c: col_ray). */
extern int (*ai_los)(V3 from, V3 to);
extern unsigned ai_lua_heap, ai_lua_instr;
extern int ai_lua_errors;
extern char ai_last_error[224];

#endif
