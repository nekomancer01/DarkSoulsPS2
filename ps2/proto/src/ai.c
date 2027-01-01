/* Enemy AI (ai.h): DSR's goal system around the original Lua scripts (lua0.c).
 *
 * Engine contract as the scripts use it (aiCommon top_goal / common_logic_func / approach_target / team_*_help ...):
 * - The top goal (GOAL_COMMON_TopGoal) holds the goals the logic adds with ai:AddTopGoal. The logic function runs
 *   when the top goal has no subgoals left, and after a perception state change (old top goals are dropped first).
 * - A goal is activated (Name_Activate(ai, goal)) when it first reaches the front of its parent's list. Each frame the
 *   whole chain of front subgoals is gone through (goal_update), but a goal's own Update, native or
 *   Name_Update(ai, goal, dT), only runs when it is due: 0.1 s after the last time, or REGISTER_GOAL_UPDATE_TIME(min,
 *   max); every frame while the character is not on its way somewhere (chain_due). Success pops a goal; a goal whose
 *   subgoals have all succeeded succeeds, unless its Update says otherwise. A failure at any depth, or a life that
 *   runs out with nothing decided, has the logic plan anew on the next frame.
 * - Interrupts (INTERUPT_*): all that were raised this frame are offered in one call to the active goals from the deepest
 *   up to the top goal (Name_Interupt, skipped for REGISTER_GOAL_NO_INTERUPT goals) and then to the logic's interrupt
 *   function, until one returns true (dispatch_interupt); ai:IsInterupt(code) asks for one of them.
 * - Native goals (no Lua body in the game; common_func.lua only registers them, CommonAttack's Lua is a stub) drive
 *   the character: Wait, Stay, MoveToSomewhere, Guard, SidewayMove, KeepDist, BackToHome, SpinStep, LeaveTarget,
 *   ApproachStep, Parry, CommonAttack, as the exe's own do it (TECH_DEBT enemy-10: which were compared live).
 * The order of a frame and every rule measured against live DSR: notes/PORTING.md "Enemy AI: the order of a frame".
 * Perception (not in the scripts): sight = DSR's FUN_140618680 (see sight()), hearing = a sound (ai_sound) within the
 * sound's radius and ear_dist; seen -> find state, battle within BattleStartDist, heard only -> caution; forgotten after Sight/SoundTargetForgetTime
 * (NpcThinkParam). The scripts' back-home rules (maxBackhomeDist / backhomeDist / backhomeBattleDist from home) end
 * a chase. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ai.h"
#include "enemy.h"  /* MAX_ENEMIES */
#include "event.h"
#include "lua0.h"
#include "nav.h"
#include "rng.h"
#include "speffect.h"
#include "testscript.h"

#define TAG_AI 1
#define TAG_GOAL 2
#define MAX_PARAMS 14
#define POOL 768
#define MAX_REGS 160
#define MAX_LOGICS 48
#define MAX_TEAM MAX_ENEMIES
#define MAX_SOUNDS 8
#define MAX_EVENTS 8
#define INF_LIFE 9999.0f  /* GetLife() of a goal added with life < 0 (never runs out) */

enum { R_FAILED = -1, R_CONTINUE = 0, R_SUCCESS = 1 };

/* ai_define.lua constants (fixed in DS1's scripts) */
enum { T_NONE = -2, T_SELF = -1, T_ENE0 = 0, T_FRI0 = 10, T_EVENT = 20, T_LOCALPLAYER = 21, P_INITIAL = 100,
       P_EVENT = 102, P_MOVE_POINT = 103, P_AI_FIXED = 107, P_INIT_POSE = 111, P_CURR_REQ = 114, P_LAST_SIGHT = 118 };
enum { DIR_CENTER, DIR_F, DIR_B, DIR_L, DIR_R };
/* INTERUPT_* codes (ai_define.lua) */
enum { I_FindEnemy, I_FindAttack, I_Damaged, I_Damaged_Stranger, I_FindMissile, I_SuccessGuard, I_MissSwing,
       I_GuardBegin, I_GuardFinish, I_GuardBreak, I_Shoot, I_ShootReady, I_UseItem, I_EnterBattleArea,
       I_LeaveBattleArea, I_CANNOT_MOVE, I_Inside_ObserveArea, I_ReboundByOpponentGuard, I_ForgetTarget,
       I_FriendRequestSupport, I_TargetIsGuard, I_HitEnemyWall, I_SuccessParry, I_CANNOT_MOVE_DisableInterupt,
       I_ParryTiming, I_RideNode_LadderBottom, I_FLAG_RideNode_Door, I_StraightByPath, I_ChangedAnimIdOffset,
       I_SuccessThrow, I_LookedTarget, I_LoseSightTarget, I_RideNode_InsideWall, I_MissSwingSelf, I_GuardBreakBlow,
       I_COUNT };
#define BIT(c) (1ull << (c))
enum { X_team_weight, X_maxBackhomeDist, X_backhomeDist, X_backhomeBattleDist, X_nonBattleActLife, X_BattleStartDist,
       X_bMoveOnHearSound, X_CannotMoveAction, X_battleGoalID, X_callHelp_IsCall = 12, X_callHelp_IsReply,
       X_callHelp_MyPeerId, X_callHelp_CallPeerId, X_callHelp_DelayTime, X_callHelp_CallActionId };

enum { N_LUA, N_WAIT, N_STAY, N_MOVE, N_GUARD, N_SIDEWAY, N_KEEPDIST, N_BACKHOME, N_SPINSTEP, N_LEAVE, N_APPSTEP,
       N_PARRY, N_ATTACK, N_UNKNOWN };
static const char *const NATIVE[] = {"", "Wait", "Stay", "MoveToSomewhere", "Guard", "SidewayMove", "KeepDist",
                                     "BackToHome", "SpinStep", "LeaveTarget", "ApproachStep", "Parry", "CommonAttack"};
/* s between a native goal's Updates, drawn from this range (READ: the goals' constructors; the others keep GoalImpl's 0.1,
 * FUN_1405D50E0). 0: every frame (LIVE: a hollow holding its guard) */
static const struct { float min, max; } NATIVE_WAIT[] = {
    [N_GUARD] = {0, 0}, [N_SPINSTEP] = {0, 0}, [N_APPSTEP] = {0, 0}, [N_PARRY] = {0, 0},
    [N_SIDEWAY] = {0.1f, 0.3f}, [N_KEEPDIST] = {0.1f, 0.3f}, [N_BACKHOME] = {0.1f, 0.3f},
    [N_WAIT] = {0.1f, 0.1f}, [N_STAY] = {0.1f, 0.1f}, [N_MOVE] = {0.1f, 0.1f}, [N_LEAVE] = {0.1f, 0.1f},
    [N_ATTACK] = {0.1f, 0.1f}};

typedef struct {
    int id, native;
    char name[40];
    LVal act, upd, term, intr;
    unsigned char resolved, no_update, no_interupt, combo_cancel, lua;  /* lua: registered with a Lua body's name */
    float ut_min, ut_max;
} GoalReg;

struct Goal {
    Ai *ai;
    GoalReg *reg;
    int id, np, in_use;
    float life, update_wait;
    LVal p[MAX_PARAMS];
    Goal *sub, *next, *parent;
    unsigned char activated, terminated, due;  /* due: its Update runs on the next frame, whatever its wait */
    int last_sub_result;
    float timer[4], number[4];
    int team_rec;            /* AddGoalScopedTeamRecord type while this goal lives, -1 none */
    /* native state */
    float t, turn_t;         /* SidewayMove: the way to its target at the start; CommonAttack: s it may still turn first */
};

typedef struct { int id; char fn[48], intr[48]; LVal f, i; int resolved; } LogicReg;

static GoalReg regs[MAX_REGS];
static int nregs;
static LogicReg logics[MAX_LOGICS];
static int nlogics;
static Goal pool[POOL];
static Goal *free_list;
static int scripts_ok;
static Ai *team[MAX_TEAM];
static V3 team_pos[MAX_TEAM];
static int nteam;
static struct { V3 pos; float r; } sounds[MAX_SOUNDS];
static int nsounds;
static struct { int code; V3 pos; float r; } events[MAX_EVENTS];  /* ai_event: this frame's target actions */
static int nevents;
int ai_target_guard;
#define LOS_PER_FRAME 3
static int los_budget = LOS_PER_FRAME;
static Ai *cur;              /* the AI being updated */
static int fallback_seen[64];
unsigned ai_lua_heap, ai_lua_instr;
int ai_lua_errors;
char ai_last_error[224];

/* ---- helpers ---- */

static float yaw_to(V3 from, V3 to) { return atan2f(to.x - from.x, to.z - from.z); }

static float dist_xz(V3 a, V3 b)
{
    float dx = a.x - b.x, dz = a.z - b.z;
    return sqrtf(dx * dx + dz * dz);
}

static Ai *friend_of(Ai *a)
{
    if (a->reply_to >= 0 && a->reply_to < nteam)
        return team[a->reply_to];
    Ai *best = NULL;
    float bd = 1e9f;
    for (int i = 0; i < nteam; i++)
        if (team[i] != a && team[i]->f) {
            float d = dist_xz(team_pos[i], a->f->pos);
            if (d < bd)
                bd = d, best = team[i];
        }
    return best;
}

/* Position (and facing) of a TARGET_* / POINT_* id */
static V3 target_pos(Ai *a, int t, float *yaw)
{
    const AiFrame *f = a->f;
    float y = f->yaw;
    V3 p = f->pos;
    switch (t) {
    case T_ENE0:
    case T_LOCALPLAYER: p = f->target, y = f->target_yaw; break;
    case T_FRI0: {
        Ai *fr = friend_of(a);
        if (fr && fr->f)
            p = fr->f->pos, y = fr->f->yaw;
        break;
    }
    case P_INITIAL:
    case P_MOVE_POINT:
    case P_AI_FIXED:
    case P_INIT_POSE: p = f->home, y = f->home_yaw; break;
    case P_LAST_SIGHT: p = a->last_sight; break;
    case P_EVENT:
        p = a->event_set ? a->event_pos : f->home, y = a->event_set ? a->event_yaw : f->home_yaw;
        break;
    default: break;
    }
    if (yaw)
        *yaw = y;
    return p;
}

/* Angle of a target relative to the self's facing (radians, + = left as game yaw grows) */
static float rel_angle(Ai *a, V3 p) { return wrap(yaw_to(a->f->pos, p) - a->f->yaw); }

static int lint(LVal v) { return v.t == LT_NUM ? (int)v.u.n : v.t == LT_BOOL ? v.u.b : 0; }
static float lflt(LVal v) { return v.t == LT_NUM ? v.u.n : v.t == LT_BOOL ? (float)v.u.b : 0; }
#define ARGN(i) (n > (i) ? lflt(a[i]) : 0.0f)
#define ARGI(i) (n > (i) ? lint(a[i]) : 0)
#define ARGB(i) (n > (i) && ltruthy(a[i]))
#define SELF_AI (a[0].tag == TAG_GOAL ? ((Goal *)a[0].u.p)->ai : (Ai *)a[0].u.p)
#define SELF_GOAL (a[0].tag == TAG_GOAL ? (Goal *)a[0].u.p : NULL)
#define RET_NUM(x) return (o[0] = lnum((float)(x)), 1)
#define RET_BOOL(x) return (o[0] = lbool(x), 1)

/* ---- goal registry ---- */

static GoalReg *reg_find(int id)
{
    for (int i = 0; i < nregs; i++)
        if (regs[i].id == id)
            return &regs[i];
    return NULL;
}

static GoalReg *reg_get(int id)
{
    GoalReg *r = reg_find(id);
    if (r || nregs >= MAX_REGS)
        return r;
    r = &regs[nregs++];
    memset(r, 0, sizeof *r);
    r->id = id;
    r->native = N_UNKNOWN;
    r->ut_min = r->ut_max = 0.1f;  /* (GoalImpl's own, FUN_1405D50E0) */
    return r;
}

static LVal fn_of(const char *name, const char *suffix)
{
    char b[64];
    snprintf(b, sizeof b, "%s_%s", name, suffix);
    return lua0_getglobal(b);
}

static void reg_resolve(GoalReg *r)
{
    if (r->resolved)
        return;
    r->resolved = 1;
    if (r->native != N_LUA)
        return;
    r->act = fn_of(r->name, "Activate"), r->upd = fn_of(r->name, "Update");
    r->term = fn_of(r->name, "Terminate"), r->intr = fn_of(r->name, "Interupt");
    if (r->act.t == LT_NIL && r->upd.t == LT_NIL)
        r->native = N_UNKNOWN;  /* registered but no body anywhere (e.g. a goal of another map's luabnd) */
}

/* ---- goal pool ---- */

static Goal *goal_new(Ai *ai, Goal *parent, int id, float life, const LVal *params, int np)
{
    Goal *g = free_list;
    if (!g)
        lua0_error("goal pool exhausted");
    free_list = g->next;
    memset(g, 0, sizeof *g);
    g->in_use = 1;
    g->ai = ai, g->parent = parent, g->id = id;
    g->reg = reg_get(id);
    if (g->reg)
        reg_resolve(g->reg);
    g->life = life;
    g->team_rec = -1;
    g->np = np > MAX_PARAMS ? MAX_PARAMS : np;
    for (int i = 0; i < g->np; i++)
        g->p[i] = params[i];
    for (int i = 0; i < 4; i++)
        g->timer[i] = -1;
    return g;
}

static int call_lua(Ai *a, LVal f, Goal *g, int with_dt, LVal *ret)
{
    if (f.t == LT_NIL)
        return 0;
    LVal args[3] = {lud(a, TAG_AI), lud(g, TAG_GOAL), lnum(a->f ? a->f->dt : 0)};
    LVal r = LNIL;
    void *prev = a->cur_goal;
    a->cur_goal = g;
    int n = lua0_call(f, args, with_dt ? 3 : 2, &r, 1);
    a->cur_goal = prev;
    if (n < 0) {
        a->errors++, ai_lua_errors++;
        snprintf(ai_last_error, sizeof ai_last_error, "%s: %s", g && g->reg ? g->reg->name : "logic", lua0_errmsg);
        if (ai_lua_errors < 20)
            printf("ai: %s\n", ai_last_error);
        return -1;
    }
    if (ret)
        *ret = r;
    return 1;
}

static void goal_free(Goal *g);
static void orders_clear(Ai *a);

static void goal_clear_subs(Goal *g)
{
    Goal *s = g->sub;
    g->sub = NULL;
    while (s) {
        Goal *nx = s->next;
        goal_free(s);
        s = nx;
    }
}

/* Terminate (Lua) and release a goal and its subgoals */
static void goal_free(Goal *g)
{
    goal_clear_subs(g);
    if (g->activated && !g->terminated && g->reg && g->reg->native == N_LUA) {
        g->terminated = 1;
        call_lua(g->ai, g->reg->term, g, 0, NULL);
    }
    if (g->activated)
        orders_clear(g->ai);
    g->in_use = 0;
    g->next = free_list;
    free_list = g;
}

static Goal *goal_add(Goal *parent, int id, float life, const LVal *params, int np, int front)
{
    Goal *g = goal_new(parent->ai, parent, id, life, params, np);
    if (front || !parent->sub) {
        g->next = parent->sub;
        parent->sub = g;
    } else {
        Goal *s = parent->sub;
        while (s->next)
            s = s->next;
        s->next = g;
    }
    return g;
}

static int life_over(const Goal *g) { return g->life >= 0 && g->life <= 0; }

/* DIST_Near -1, _Middle -2, _Far -3, _Out -4, _None -5 (ai:GetDistParam, FUN_14052E6E0) */
static float dist_param(const Ai *a, int k)
{
    const AiThink *th = a->th;
    return k == -1 ? th->near_d : k == -2 ? th->mid_d : k == -3 ? th->far_d : k == -4 ? th->out_d : k == -5 ? 1e30f : -1;
}

/* ---- orders ---- */

/* What the goals have told the character to do holds until another order replaces it or any goal ends (DSR
 * FUN_1405C4B40: it stays where it is, facing where it does). follow() turns the orders into AiOut every frame */
static void orders_clear(Ai *a)
{
    a->mv = a->mv_new = a->blocked = 0, a->turn = T_NONE;
    a->ez_anim = -1, a->ez_life = 0;
}

static void turn_to(Ai *a, int t) { a->turn = t; }

/* MoveTo / FollowPath: to within `dist` of a target (dir DIR_CENTER), or to a point that far beside it (radius + dist
 * the way dir says: 1-4 its front, back, left, right, 6 towards the character) */
static void move_to(Ai *a, int t, int dir, float dist, int walk)
{
    a->mv_new |= !a->mv;
    a->mv = 1, a->mv_target = t, a->mv_dir = dir, a->mv_dist = dist, a->mv_walk = walk;
}

static float target_radius(const Ai *a, int t) { return t == T_ENE0 || t == T_LOCALPLAYER ? a->f->target_r : t == T_FRI0 ? a->f->radius : 0; }

/* Is there such a target? TARGET_ENE_0 only while it knows of one (ai:IsSearchTarget) */
static int has_target(const Ai *a, int t) { return t != T_NONE && (t != T_ENE0 || a->state != AIS_NORMAL); }

static V3 move_dest(Ai *a)
{
    float yaw, r = target_radius(a, a->mv_target) + a->mv_dist;
    V3 p = target_pos(a, a->mv_target, &yaw);
    switch (a->mv_dir) {
    case 1: break;
    case 2: yaw += PI; break;
    case 3: yaw -= PI / 2; break;
    case 4: yaw += PI / 2; break;
    case 6: yaw = yaw_to(p, a->f->pos); break;
    default: return p;
    }
    return (V3){p.x + sinf(yaw) * r, p.y, p.z + cosf(yaw) * r};
}

/* ai:IsArrived (FUN_1405DEC20): also true with nowhere to go */
static int arrived(Ai *a)
{
    if (!a->mv)
        return 1;
    return v3dist(move_dest(a), a->f->pos) < a->f->radius + target_radius(a, a->mv_target) + (a->mv_dir ? 0 : a->mv_dist);
}

/* ai:GetDist: between the two bodies, not their middles */
static float gap(Ai *a, int t) { return v3dist(a->f->pos, target_pos(a, t, NULL)) - target_radius(a, t) - a->f->radius; }

/* ai:IsLookToTarget: facing it within deg either way */
static int looks_to(Ai *a, int t, float deg)
{
    if (t == T_NONE || t == T_SELF)
        return 1;
    float yaw;
    V3 p = target_pos(a, t, &yaw);
    return fabsf(t == P_INIT_POSE ? wrap(yaw - a->f->yaw) : rel_angle(a, p)) <= deg * (PI / 180);
}

static void attack_request(Ai *a, int anim)
{
    a->atk_asked = 1, a->atk_req = anim;
}

/* The attack asked for: has the character taken it up, is it over? (FUN_1405C3B40's head: +0xEC asked, +0xED playing,
 * +0xEE over, +0xE8 which.) DSR looks only on the frames its script changes state, here those that begin or end an action:
 * the same attack asked for again while the first one plays is not taken for begun (LIVE: the hollow's 3006 after 3006).
 * The ask itself is for one frame */
static void attack_step(Ai *a)
{
    const int acts = a->f->anim >= 0;
    if (a->f->act_serial != a->seen_serial || acts != a->seen_acts) {
        a->seen_serial = a->f->act_serial, a->seen_acts = acts;
        if (!acts || (!a->atk_on && a->atk_req < 0))
            a->atk_over |= a->atk_on, a->atk_on = 0, a->atk_id = -1;
        else
            a->atk_over = a->atk_on && a->atk_id != a->atk_req, a->atk_on = 1, a->atk_id = a->atk_req;
    }
    if (!a->atk_on)
        a->atk_hit = 0;
    a->atk_hit |= a->f->hit_target;
    a->atk_req = -1;
}

static void attack_reset(Ai *a)  /* a goal is activated (FUN_1405C4BE0) */
{
    a->atk_asked = a->atk_on = a->atk_over = a->atk_hit = 0;
    a->atk_id = a->atk_req = -1;
}

static int atk_started(const Ai *a) { return a->atk_asked && a->atk_on; }
static int atk_finished(const Ai *a) { return a->atk_asked && a->atk_over; }
static int can_combo(const Ai *a) { return atk_started(a) && a->f->combo_window; }
static int can_cancel_move(const Ai *a) { return atk_started(a) && a->f->cancel_window; }
static int can_cancel_attack(const Ai *a) { return atk_started(a) && a->f->cancel_attack; }

/* Has it got anywhere? (FUN_1405DEFC0, twice: under 0.2 m of way in 1 s, under 2 m in 3 s.) The two clocks run on through
 * attacks and waits, from the last place it was sent to, and start again only within 0.1 m of it; what they say counts
 * only while it has somewhere to go (LIVE: a hollow walking slowly backwards is told at 3 s and 9 s of the fight, whenever
 * the walk began). Over the navmesh DSR measures to the next corner of the way, here to its end */
static void stuck_step(Ai *a, float dt)
{
    static const struct { float s, m; } SPAN[2] = {{1, 0.2f}, {3, 2}};
    const float left = v3dist(a->way_to, a->f->pos), went = v3dist(a->way_at, a->f->pos);
    a->stuck = 0;
    for (int i = 0; i < 2; i++) {
        if (left <= 0.1f)
            a->way_t[i] = a->way_m[i] = 0;
        else
            a->way_t[i] += dt, a->way_m[i] += went;
        if (a->way_t[i] > SPAN[i].s) {
            a->stuck |= a->way_m[i] < SPAN[i].m;
            a->way_t[i] = a->way_m[i] = 0;
        }
    }
    a->way_at = a->f->pos;
}

static void follow(Ai *a)
{
    const AiFrame *f = a->f;
    AiOut *o = &a->out;
    a->arrived = arrived(a);
    a->blocked = 0;
    if (a->mv && has_target(a, a->mv_target)) {
        V3 p = move_dest(a);
        o->move = 1, o->run = !a->mv_walk || a->dash;
        o->move_yaw = yaw_to(f->pos, p);
        a->way_to = p;
        if (a->mv_dir == DIR_CENTER)  /* (over the navmesh; round a target or away from it: straight on) */
            o->dest = 1, o->dest_pos = p;
        /* straight on only as far as the navmesh goes: where it ends one radius ahead the character stays, and the goals that
         * walk that way are done (ai CannotMove; READ: FUN_1405E0E20, FUN_1405C7E40). Off the mesh it walks on (ASSUMED) */
        else if (f->nav_block >= 0) {
            const float at[3] = {f->pos.x, f->pos.y, f->pos.z};
            const float to[3] = {f->pos.x + sinf(o->move_yaw) * f->radius, f->pos.y, f->pos.z + cosf(o->move_yaw) * f->radius};
            if (nav_tri_at(f->nav_block, at) >= 0 && nav_here(f->nav_block, to) < 0) {
                a->blocked = 1, o->move = 0, a->way_to = f->pos;
                if (test_active())
                    printf("ai: cannot move from %.3f %.3f to %.3f %.3f\n", (double)at[0], (double)at[2], (double)to[0], (double)to[2]);
            }
        }
    }
    stuck_step(a, f->dt);
    if (a->turn == T_SELF)
        o->face_move = 1;
    else if (a->turn != T_NONE) {
        float yaw;
        V3 p = target_pos(a, a->turn, &yaw);
        o->face = 1, o->face_yaw = a->turn == P_INIT_POSE ? yaw : yaw_to(f->pos, p);
    }
    if (a->atk_req > 0 && a->atk_req >= 9900 && a->atk_req < 10000)
        o->guard = a->atk_req;
    else if (a->atk_req > 0)
        o->req = a->atk_req;
}

/* ---- native goals ---- */

/* The thirteen goals DSR has in C++ (NS_FRPG::Goal_*), each as its own Activate and Update do it. np params P; a goal's
 * number 0 is its "give up / done" mark, number 1 CommonAttack's result once it is settled */
#define PI_(i) (g->np > (i) ? lint(g->p[i]) : 0)
#define PF_(i) (g->np > (i) ? lflt(g->p[i]) : 0.0f)

enum { G_WAIT = 2000, G_MOVE = 2019, G_STEP = 2020, G_GUARD = 2101, G_ATTACK = 2200 };

static void add_sub(Goal *g, int id, float life, int n, const float *v)
{
    LVal p[MAX_PARAMS];
    if (!free_list) {  /* (goal_add's error is for the scripts: none is running here) */
        printf("ai: no goal left for %d\n", id);
        return;
    }
    for (int i = 0; i < n; i++)
        p[i] = lnum(v[i]);
    goal_add(g, id, life, p, n, 0);
}
#define ADD_SUB(g, id, life, ...) add_sub(g, id, life, sizeof((float[]){__VA_ARGS__}) / sizeof(float), (float[]){__VA_ARGS__})

/* KeepDist, LeaveTarget, SidewayMove with a guard to hold meanwhile. res: its result when it can act again; ends: it succeeds when its
 * life, the goal's own, is over (it runs out with the goal's: one that fails plans everything anew. LIVE, the hollow of Burg, whose
 * two SidewayMoves follow each other) */
static void guard_meanwhile(Goal *g, float anim, int turn, int res, int ends)
{
    if (anim > 0)
        ADD_SUB(g, G_GUARD, g->life, anim, turn, res, ends);
}

/* CommonAttack's anim, or the one that reaches up / down when the target is that many degrees above / below */
static int attack_anim(Ai *a, Goal *g, int t, int anim)
{
    V3 p = target_pos(a, t, NULL);
    const float el = atan2f(p.y - a->f->pos.y, dist_xz(p, a->f->pos)) * (180 / PI);
    if (PF_(11) > 0 && el <= -PF_(11))
        return anim + 1100;
    return PF_(10) > 0 && el >= PF_(10) ? anim + 1000 : anim;
}

static void step_ask(Ai *a, Goal *g)
{
    attack_request(a, PI_(0));  /* (its free-space test on the navmesh, params 3 / 4, is not made: TECH_DEBT enemy-10) */
}

static void native_activate(Ai *a, Goal *g)
{
    switch (g->reg ? g->reg->native : N_UNKNOWN) {
    case N_STAY:       /* Stay(near dist, turn target) */
        ADD_SUB(g, G_WAIT, 5, PF_(1));
        break;
    case N_MOVE:       /* MoveToSomewhere(target, dir, dist, turn target, walk) */
        move_to(a, PI_(0), PI_(1), PF_(2), PF_(4) > 0);
        turn_to(a, PI_(3));
        break;
    case N_GUARD:      /* Guard(anim, turn target, result when it can act again, succeeds when its life is over) */
        attack_request(a, PI_(0));
        break;
    case N_SIDEWAY:    /* SidewayMove(target, right, angle, walk, succeeds when its life is over, guard anim, ...) */
        g->t = yaw_to(a->f->pos, target_pos(a, PI_(0), NULL));
        guard_meanwhile(g, PF_(5), PI_(0), PI_(6) == 1 ? 0 : PI_(6) == 2 ? -1 : 1, PF_(4) > 0);
        g->team_rec = PF_(1) > 0 ? 2 : 1;
        turn_to(a, PI_(0));
        move_to(a, T_SELF, PF_(1) > 0 ? 4 : 3, 10, PF_(3) > 0);
        break;
    case N_KEEPDIST:   /* KeepDist(target, min, max, turn target, walk, guard anim, ...) */
        turn_to(a, PI_(3));
        guard_meanwhile(g, PF_(5), PI_(3), PI_(6) == 1 ? 0 : PI_(6) == 2 ? -1 : 1, PF_(7) > 0);
        break;
    case N_LEAVE:      /* LeaveTarget(target, dist, turn target, walk, guard anim, ...) */
        if (gap(a, PI_(0)) < PF_(1)) {
            turn_to(a, PI_(2));
            move_to(a, PI_(0), 6, (a->f->radius + PF_(1)) * 1.5f, PF_(3) > 0);
            guard_meanwhile(g, PF_(4), PI_(2), PI_(5) == 0 ? 0 : PI_(5) == 2 ? -1 : 1, PF_(6) > 0);
        } else
            g->number[0] = 1;
        break;
    case N_BACKHOME:   /* BackToHome(near dist, fights on when hit) */
        if (a->th->excel[9] > 0 || gap(a, T_ENE0) < a->th->excel[10])
            ADD_SUB(g, G_MOVE, g->life, P_INITIAL, 0, 0, T_ENE0, 1, 0);
        g->timer[0] = a->th->excel[9];
        break;
    case N_SPINSTEP:   /* SpinStep(anim, turn target, turn time, dir, free space) */
        g->timer[0] = PF_(2) < 0 ? 1.5f : PF_(2);
        if (g->timer[0] > 0)
            turn_to(a, PI_(1));
        if (g->timer[0] <= 0 || looks_to(a, a->turn, 10))
            step_ask(a, g);
        break;
    case N_APPSTEP:    /* ApproachStep(anim, target, dist): steps until it is that near */
        ADD_SUB(g, G_STEP, 5, PF_(0), PF_(1), 0);
        break;
    case N_PARRY:      /* Parry(anim, target, dist): an attack with fixed limits (READ: FUN_14060F180) */
        ADD_SUB(g, G_ATTACK, g->life, PF_(0), PF_(1), PF_(2), 180, 1.5f, 10, 1, 1, 1);
        break;
    case N_ATTACK:     /* CommonAttack(anim, target, dist, angle to succeed, turn time, angle to start, combo, can cancel, guard
                        * break, does not turn, angle up, angle down) */
        g->turn_t = PF_(4);
        if (looks_to(a, PI_(1), PF_(5)) || g->turn_t <= 0)
            attack_request(a, attack_anim(a, g, PI_(1), PI_(0)));
        g->team_rec = 0;
        break;
    default: break;
    }
}

/* CommonAttack's Update: asks for the anim until it plays, then is settled by where the chain can go on: it has hit, or
 * the target is near and in front: success; else the attack was for nothing: failure, and the character thinks again */
static int attack_update(Ai *a, Goal *g)
{
    const int t = PI_(1);
    const float dist = PF_(2) < 0 ? dist_param(a, (int)PF_(2)) : PF_(2);
    const int good = a->atk_hit || (gap(a, t) <= dist && looks_to(a, t, PF_(3))) ? 1 : -1;
    const int combo = PF_(6) > 0 && can_combo(a), broke = PF_(8) > 0 && (a->raised & BIT(I_GuardBreak));
    const int end = (PF_(7) > 0 && can_cancel_move(a)) || can_cancel_attack(a) || atk_finished(a);
    a->combo_ok = 0;
    if (PF_(9) <= 0)
        turn_to(a, t);
    if (!combo && !broke && !end) {
        if (!atk_started(a) && (looks_to(a, t, PF_(5)) || g->turn_t <= 0))
            attack_request(a, attack_anim(a, g, t, PI_(0)));
        return R_CONTINUE;
    }
    if (g->number[1] == 0) {
        int r = 0;
        if (combo)  /* only when a goal that goes on from a combo is next, here or further up */
            for (Goal *q = g; q; q = q->parent)
                if (q->next) {
                    if (q->next->reg && q->next->reg->combo_cancel)
                        r = good, a->combo_ok = 1;
                    break;
                }
        if (end)
            r = good;
        if (broke && gap(a, t) > dist)
            r = -1;
        g->number[1] = r;
    }
    if (g->number[1] != 0 && (end || broke || (combo && g->number[1] != -1)))
        return (int)g->number[1];
    return R_CONTINUE;
}

static int native_update(Ai *a, Goal *g)
{
    switch (g->reg ? g->reg->native : N_UNKNOWN) {
    case N_WAIT:       /* Wait(turn target) */
        turn_to(a, PI_(0));
        return life_over(g) ? R_SUCCESS : R_CONTINUE;
    case N_STAY:
        return has_target(a, T_ENE0) && gap(a, T_ENE0) < PF_(0) ? R_SUCCESS : R_CONTINUE;
    case N_MOVE:
        turn_to(a, PI_(3));
        return arrived(a) ? R_SUCCESS : R_CONTINUE;
    case N_GUARD:
        turn_to(a, PI_(1));
        attack_request(a, PI_(0));
        if (atk_finished(a) || can_combo(a) || can_cancel_move(a)) {
            if (a->raised & BIT(I_Damaged))
                return R_FAILED;
            if (PI_(2))
                return PI_(2);
        }
        return !life_over(g) ? R_CONTINUE : PF_(3) > 0 ? R_SUCCESS : R_FAILED;
    case N_SIDEWAY: {
        const float turned = wrap(yaw_to(a->f->pos, target_pos(a, PI_(0), NULL)) - g->t) * (PF_(1) > 0 ? -1 : 1);  /* (going right, it comes round to the left) */
        if (a->blocked)
            return R_SUCCESS;
        return (PF_(4) > 0 && life_over(g)) || (turned >= 0 && turned > PF_(2) * (PI / 180)) ? R_SUCCESS : R_CONTINUE;
    }
    case N_KEEPDIST: {
        const float d = gap(a, PI_(0));
        if ((d >= PF_(1) && d <= PF_(2)) || a->blocked)
            return R_SUCCESS;
        if (d > PF_(2))
            move_to(a, PI_(0), DIR_CENTER, 0, PF_(4) > 0);
        else
            move_to(a, PI_(0), 6, PF_(2) * 1.5f, PF_(4) > 0);
        return R_CONTINUE;
    }
    case N_LEAVE:
        return gap(a, PI_(0)) >= PF_(1) || g->number[0] != 0 || a->blocked ? R_SUCCESS : R_CONTINUE;
    case N_BACKHOME: {
        const float d = gap(a, T_ENE0);
        if (((g->timer[0] <= 0 && a->th->excel[10] < d) || !has_target(a, T_ENE0)) && g->number[0] == 0) {
            goal_clear_subs(g);
            ADD_SUB(g, G_MOVE, g->life, P_INITIAL, 0, 0, T_SELF, 1, 0);
            g->number[0] = 1;
        }
        return (has_target(a, T_ENE0) && d < PF_(0)) || g->timer[1] > 0 ? R_FAILED : R_CONTINUE;
    }
    case N_SPINSTEP:
        if (can_combo(a) || can_cancel_move(a) || atk_finished(a))
            return R_SUCCESS;
        if (!atk_started(a) && (looks_to(a, a->turn, 10) || g->timer[0] <= 0))
            step_ask(a, g);
        turn_to(a, PI_(1));
        return R_CONTINUE;
    case N_APPSTEP:
        if (gap(a, PI_(1)) < PF_(2))
            return R_SUCCESS;
        if (g->last_sub_result != R_CONTINUE)
            ADD_SUB(g, G_STEP, 5, PF_(0), PF_(1), 0);
        return R_CONTINUE;
    case N_PARRY:
        return R_CONTINUE;
    case N_ATTACK:
        return attack_update(a, g);
    default:           /* a goal id with no body (e.g. Frampt's 533000_battle, not in this map's luabnd) */
        if (g->life < 0)
            g->life = 1.0f;
        return life_over(g) ? R_SUCCESS : R_CONTINUE;
    }
}
#undef PI_
#undef PF_

/* ---- goal update ---- */

/* Name_Activate, and so on down the front of what it adds (DSR FUN_1405D1640) */
static void goal_activate(Ai *a, Goal *g)
{
    if (!g || g->activated)
        return;
    g->activated = 1;
    attack_reset(a);
    if (g->parent && (!g->reg || g->reg->native != N_LUA))
        native_activate(a, g);
    else if (g->reg && g->reg->native == N_LUA && call_lua(a, g->reg->act, g, 0, NULL) < 0)
        a->failed = 1;
    goal_activate(a, g->sub);
}

/* One goal's frame, its subgoals' inside it (DSR FUN_1405D16D0). Each goal, native or not, draws its next wait from the
 * shared generator when it is due, also from a range of no width, and before its subgoals do */
static int goal_update(Ai *a, Goal *g)
{
    const float dt = a->f->dt;
    GoalReg *r = g->reg;
    const int native = r ? r->native : N_UNKNOWN, scripted = native == N_LUA || !g->parent;
    goal_activate(a, g);
    if (g->life >= 0)
        g->life = g->life > dt ? g->life - dt : 0;
    for (int i = 0; i < 4; i++)
        if (g->timer[i] > 0)
            g->timer[i] = g->timer[i] > dt ? g->timer[i] - dt : 0;
    if (g->turn_t > 0)
        g->turn_t -= dt;
    g->update_wait -= dt;
    int due = g->due || g->update_wait <= 0 || life_over(g), res = R_CONTINUE;
    if (due)
        g->due = 0, g->update_wait = r ? rng_float(r->name, r->ut_min, r->ut_max) : 0;
    g->last_sub_result = R_CONTINUE;
    if (g->sub) {
        Goal *s = g->sub;
        int sr = goal_update(a, s);
        if (sr == R_SUCCESS && g->sub == s) {
            g->sub = s->next;
            goal_free(s);
            goal_activate(a, g->sub);
            sr = g->sub ? R_CONTINUE : R_SUCCESS;
        }
        g->last_sub_result = sr;
        due |= sr != R_CONTINUE;
    }
    if (due && !scripted)
        res = native_update(a, g);
    else if (due && r && !r->no_update && r->upd.t != LT_NIL) {
        LVal rv = LNIL;
        res = call_lua(a, r->upd, g, 1, &rv) < 0 ? R_FAILED : lint(rv);
    }
    if (res != R_SUCCESS && res != R_FAILED)  /* (+0x108: a move is not done because what it did on the way is) */
        res = g->last_sub_result == R_SUCCESS && !g->sub && native != N_MOVE ? R_SUCCESS : life_over(g) ? R_FAILED : R_CONTINUE;
    if (res == R_FAILED)
        a->failed = 1;  /* (FUN_1405C5CF0) */
    return res;
}

/* Plan anew: the top goal's subgoals go, the logic adds new ones and the first is activated; they are updated from the
 * top goal's next Update on (DSR FUN_1405CA1A0) */
static LogicReg *logic_of(int id);
static void plan(Ai *a)
{
    LogicReg *lg = logic_of(a->th->logic);
    a->failed = 0;
    goal_clear_subs(a->root);
    if (!lg || lg->f.t == LT_NIL)
        return;
    LVal arg = lud(a, TAG_AI);
    if (lua0_call(lg->f, &arg, 1, NULL, 0) < 0) {
        a->errors++, ai_lua_errors++;
        snprintf(ai_last_error, sizeof ai_last_error, "logic %s: %s", lg->fn, lua0_errmsg);
        if (ai_lua_errors < 20)
            printf("ai: %s\n", ai_last_error);
    }
    goal_activate(a, a->root->sub);
}

/* Is every goal of the chain due on the next frame? DSR asks the character's path follower once the goals are updated
 * (FUN_1405E01B0 -> FUN_1405D2990): while it has somewhere to go the goals wait their time, also once it is near enough
 * (LIVE, the butcher: it walked on to its walk goal's next turn, 6 frames); standing or attacking, they all update
 * every frame. One that cannot move has still its order: they wait (LIVE, the hollow of Burg) */
static void chain_due(Ai *a)
{
    if (!a->out.move && !a->blocked)
        for (Goal *g = a->root; g; g = g->sub)
            g->due = 1;
}

static Goal *deepest(Goal *g)
{
    while (g->sub)
        g = g->sub;
    return g;
}

/* The frame's interrupts, all in one call (ai:IsInterupt asks for one of them): from the deepest goal up until one answers
 * true, which is then asked a second time (DSR FUN_1405D1A90: both calls are there, and live the butcher's handler draws its
 * 7 numbers twice), else the logic's */
static void dispatch_interupt(Ai *a)
{
    for (Goal *g = deepest(a->root); g; g = g->parent) {
        GoalReg *r = g->reg;
        if (r && r->native == N_BACKHOME && g->activated && (a->raised & (BIT(I_Damaged) | BIT(I_Damaged_Stranger)))) {
            if (g->np > 1 && lflt(g->p[1]) > 0)
                a->force_battle = 1;
            g->timer[1] = 99999;
            return;
        }
        if (!r || r->native != N_LUA || r->no_interupt || r->intr.t == LT_NIL || !g->activated)
            continue;
        LVal rv = LNIL;
        if (call_lua(a, r->intr, g, 0, &rv) > 0 && ltruthy(rv)) {
            call_lua(a, r->intr, g, 0, NULL);
            goal_activate(a, g->sub);
            return;
        }
    }
    for (int i = 0; i < nlogics; i++)
        if (logics[i].id == a->th->logic && logics[i].i.t != LT_NIL) {
            call_lua(a, logics[i].i, a->root, 0, NULL);
            goal_activate(a, a->root->sub);
            break;
        }
}

static LogicReg *logic_of(int id)
{
    for (int i = 0; i < nlogics; i++)
        if (logics[i].id == id) {
            LogicReg *l = &logics[i];
            if (!l->resolved)
                l->resolved = 1, l->f = lua0_getglobal(l->fn), l->i = lua0_getglobal(l->intr);
            return l;
        }
    return NULL;
}

/* ---- perception ---- */

int (*ai_los)(V3 from, V3 to);

/* DSR's sight test, FUN_140618680 (called per target from FUN_14061cda0):
 * - within nose_dist + both radii: noticed, whatever the direction, no sight line;
 * - else within eye_dist + both radii: the horizontal direction to the target within eye_angY degrees of the facing
 *   (cos test on the xz vectors), its elevation within eye_angX degrees (|dy| against the xz distance), then a
 *   collision ray (FUN_140618a60: filter 0x28) from eye height above the feet to target_h above the target's feet;
 *   eye_dist is scaled by the target's sight rate (record +0x44, from its SpEffects: sp_shown).
 * Both angles are half-angles in degrees (DAT_141615c54 = pi / 180). */
static int sight(Ai *a, float d)
{
    const AiFrame *f = a->f;
    const AiThink *th = a->th;
    float rr = f->radius + f->target_r;
    if (th->nose_dist > 0 && d < th->nose_dist + rr)
        return 1;
    if (d >= th->eye_dist * f->target_seen + rr)
        return 0;
    float dx = f->target.x - f->pos.x, dz = f->target.z - f->pos.z, h = sqrtf(dx * dx + dz * dz);
    float fx = sinf(f->yaw), fz = cosf(f->yaw);
    float c_yaw = h > 1e-4f ? (dx * fx + dz * fz) / h : 1.0f;
    if (c_yaw < cosf(th->eye_ang_y * (PI / 180)))
        return 0;
    float dy = fabsf(f->target.y - f->pos.y), l = sqrtf(h * h + dy * dy);
    float c_pitch = l > 1e-4f ? h / l : 1.0f;
    if (c_pitch < cosf(th->eye_ang_x * (PI / 180)))
        return 0;
    if (ai_los) {
        V3 from = {f->pos.x, f->pos.y + f->eye_h, f->pos.z};
        V3 to = {f->target.x, f->target.y + f->target_h, f->target.z};
        los_budget--;
        return ai_los(from, to);
    }
    return 1;
}

static void perceive(Ai *a)
{
    const AiFrame *f = a->f;
    const AiThink *th = a->th;
    float dt = f->dt;
    a->seen_t += dt, a->heard_t += dt;
    float d = v3dist(f->pos, f->target);
    int seen = 0, heard = 0;
    /* it looks for its target every 1.0-1.2 s (FUN_14061C600), also once it knows of one: in between it remembers (LIVE: a hollow
     * that turned its back on the player for 1 s lost nothing). PS2 cost: LOS_PER_FRAME rays a frame (1 ms each on the Burg
     * route), the other characters look on the next one */
    a->search_t -= dt;
    const int search = a->search_t <= 0 && los_budget > 0;
    if (search)
        a->search_t = rng_unit("target search") * 0.2f + 1.0f;
    if (f->target_alive) {
        seen = search && sight(a, d);
        for (int i = 0; i < nsounds; i++) {
            float sd = v3dist(f->pos, sounds[i].pos);
            /* DSR FUN_140623b30 -> FUN_140623d10: heard when the distance between the two capsules' surfaces is
             * under the sound's radius minus ear_soundcut_dist, plus scale * ear_dist / 100 (scale: the sound
             * record +0x2C / +0x30, ASSUMED its maker's hearing cut). No ear_dist cap. Narrow ear cones (ear_angX < 90 or
             * ear_angY < 180, 8 NpcThinkParam rows) take the cylinder test FUN_140624270: not done, heard as wide. */
            float surf = sd - f->radius - f->target_r;
            if (surf < sounds[i].r - th->ear_cut + f->target_heard * th->ear_dist / 100.0f)
                heard = 1, a->sound_pos = sounds[i].pos;
        }
        if (f->damaged)
            seen = 1;
    }
    if (seen)
        a->seen_t = 0, a->last_sight = f->target;
    if (heard)
        a->heard_t = 0;
    if (search && !seen && a->sees && a->state >= AIS_FIND)
        a->raised |= BIT(I_LoseSightTarget);  /* (FUN_1405CA290: seen until now, and no longer) */
    if (search || seen)
        a->sees = seen;
    int st;
    if (!f->target_alive)
        st = AIS_NORMAL, a->seen_t = a->heard_t = 1e6f;
    else if (a->seen_t <= th->sight_forget) {
        /* a target it has seen is on "find" until it comes within BattleStartDist (feet to feet), hits it, or its friends call;
         * from then on it is battle until the target is forgotten (FUN_14061ACE0) */
        if (d < th->excel[X_BattleStartDist] || f->damaged)
            a->fights = 1;
        st = a->fights ? AIS_BATTLE : AIS_FIND;
    }
    else if (a->heard_t <= th->sound_forget)
        st = AIS_CAUTION;
    else
        st = AIS_NORMAL;
    if (st < AIS_FIND)
        a->fights = 0;
    if (st != a->state) {
        a->changed = 1;  /* (planned for on the next frame) */
        if (st == AIS_NORMAL)
            a->raised |= BIT(I_ForgetTarget);
        a->prev_state = a->state;
        a->state = st;
    }
    if (f->damaged)
        a->raised |= BIT(I_Damaged);
    const int held = a->mv && a->stuck;
    if (held && !a->held)
        a->raised |= BIT(I_CANNOT_MOVE);
    a->held = held;
    /* what the target did this frame (ai_event): offered to characters that have seen it, within the event's radius */
    for (int i = 0; i < nevents && a->state >= AIS_FIND; i++)
        if (dist_xz(f->pos, events[i].pos) <= events[i].r)
            a->raised |= BIT(events[i].code);
    /* the target starting an attack nearby (dodges / guards in the battle goals' interrupts) */
    if (f->target_attack >= 0 && f->target_attack != a->prev_target_attack && d < 8 && a->state >= AIS_FIND)
        a->react_t = rng_unit("reaction") * 0.5f + 0.2f;  /* (FUN_14061B070 / B4D0: told 0.2-0.7 s after it began) */
    if (a->react_t > 0 && (a->react_t -= dt) <= 0)
        a->raised |= BIT(I_FindAttack);
    a->prev_target_attack = f->target_attack;
    for (int i = 0; i < 4; i++) {
        if (!a->observe[i].on)
            continue;
        V3 p = target_pos(a, a->observe[i].target, NULL);
        float rel = rel_angle(a, p), dir = a->observe[i].dir == DIR_B ? PI : a->observe[i].dir == DIR_L ? -PI / 2
                                                                        : a->observe[i].dir == DIR_R ? PI / 2 : 0;
        int in = a->observe[i].region ? event_in_region(a->observe[i].region, p) :
                 dist_xz(f->pos, p) <= a->observe[i].dist && fabsf(wrap(rel - dir)) <= a->observe[i].angle * (PI / 360);
        if (in && !a->observe[i].inside)
            a->raised |= BIT(I_Inside_ObserveArea);
        a->observe[i].inside = in;
    }
}

/* ---- the frame ---- */

void ai_init(Ai *a, const AiThink *th, int index)
{
    memset(a, 0, sizeof *a);
    a->th = th, a->index = index, a->reply_to = -1;
    a->seen_t = a->heard_t = 1e6f;
    a->prev_target_attack = -1;
    orders_clear(a), attack_reset(a);
    a->out.req = a->out.guard = -1;
    for (int i = 0; i < 4; i++)
        a->ev_req[i] = -1;
    for (int i = 0; i < 8; i++)
        a->timer[i] = -1;
}

void ai_reset(Ai *a)
{
    if (a->root) {
        goal_free(a->root);
        a->root = NULL;
    }
    orders_clear(a), attack_reset(a);
    a->out = (AiOut){.req = -1, .guard = -1};
}

void ai_replan(Ai *a, int forget)
{
    if (a->root)
        goal_clear_subs(a->root), a->failed = 1;
    if (forget)
        a->seen_t = a->heard_t = 1e6f, a->state = AIS_NORMAL, a->force_battle = 0, a->fights = 0;
}

int ai_goals_in_use(void)
{
    int n = 0;
    for (int i = 0; i < POOL; i++)
        n += pool[i].in_use;
    return n;
}

#ifdef PROFILE
/* Polaris census (make PROFILE=1, src/prof.c): lua0 instructions per battle goal (one row per enemy type's script),
 * summed over each PROF log interval */
#define AIP_N 32
static struct { int battle; unsigned instr, calls; } aip[AIP_N];
static void aip_add(const Ai *a, unsigned instr)
{
    int id = a->th ? a->th->battle : -1, i;
    for (i = 0; i < AIP_N && aip[i].calls && aip[i].battle != id; i++)
        ;
    if (i == AIP_N)
        i = AIP_N - 1, id = -2;  /* full: the last row collects the rest */
    aip[i].battle = id, aip[i].instr += instr, aip[i].calls++;
}
void ai_prof_log(void)
{
    for (int i = 0; i < AIP_N && aip[i].calls; i++) {
        const GoalReg *r = aip[i].battle >= 0 ? reg_get(aip[i].battle) : NULL;
        printf("PROFQ ai battle %d %s: %u instr in %u updates (%u per update)\n", aip[i].battle,
               r && r->name[0] ? r->name : "?", aip[i].instr, aip[i].calls, aip[i].instr / aip[i].calls);
    }
    memset(aip, 0, sizeof aip);
}
#endif

void ai_update(Ai *a, const AiFrame *f)
{
    a->f = f;
    a->out.req = -1, a->out.move = a->out.run = a->out.face = a->out.face_move = a->out.dest = 0;
    a->out.guard = -1;
    if (!scripts_ok)
        return;
    cur = a;
    a->arrived = 0;
#ifdef PROFILE
    unsigned prof_i0 = lua0_instructions;
#endif
    for (int i = 0; i < 8; i++)
        if (a->timer[i] > 0)
            a->timer[i] = a->timer[i] > f->dt ? a->timer[i] - f->dt : 0;
    if (!a->root) {
        GoalReg *top = NULL;
        for (int i = 0; i < nregs; i++)
            if (!strcmp(regs[i].name, "TopGoal"))
                top = &regs[i];
        a->root = goal_new(a, NULL, top ? top->id : -1, -1, NULL, 0);
        a->root->activated = 1, a->failed = 1;
    }
    /* (DSR's order: FUN_1405C3B40) */
    a->change = a->changed, a->changed = 0;
    if (a->change || a->failed)
        plan(a);
    attack_step(a);
    a->raised = a->pending;  /* raised by the game since the last update (ai_raise) */
    a->pending = 0;
    perceive(a);
    if (a->raised)
        dispatch_interupt(a);
    if (goal_update(a, a->root) != R_CONTINUE || !a->root->sub)
        plan(a);
    if (a->ez_life > 0) {  /* DoEzAction: asked for every frame for its life, or until a goal ends */
        if (a->atk_req < 0)
            attack_request(a, a->ez_anim);
        a->ez_life -= f->dt;
    }
    follow(a);
    chain_due(a);
    a->change = 0;
#ifdef PROFILE
    aip_add(a, lua0_instructions - prof_i0);
#endif
    cur = NULL;
}

const char *ai_goal_name(const Ai *a)
{
    static const char *const ST[] = {"NORMAL", "CAUTION", "FIND", "BATTLE"};
    if (!a->root || !a->root->sub)
        return ST[a->state & 3];
    const Goal *g = deepest(a->root);
    return g->reg && g->reg->name[0] ? g->reg->name : "?";
}

void ai_raise(Ai *a, int code)
{
    if (a && code >= 0 && code < I_COUNT)
        a->pending |= BIT(code);
}

void ai_way_over(Ai *a)
{
    for (Goal *g = a->root; g; g = g->sub)
        g->due = 1;
}

void ai_path(Ai *a, int straight)
{
    if (a->mv_new && straight && !a->arrived)
        a->pending |= BIT(I_StraightByPath);
    a->mv_new = 0;
}

void ai_event(int code, V3 pos, float radius)
{
    if (nevents < MAX_EVENTS)
        events[nevents].code = code, events[nevents].pos = pos, events[nevents].r = radius, nevents++;
}

void ai_sound(V3 pos, float radius)
{
    if (nsounds < MAX_SOUNDS)
        sounds[nsounds].pos = pos, sounds[nsounds].r = radius, nsounds++;
}

void ai_team(Ai **all, const V3 *pos, int n)
{
    nteam = n > MAX_TEAM ? MAX_TEAM : n;
    for (int i = 0; i < nteam; i++)
        team[i] = all[i], team_pos[i] = pos[i];
}

static void mark_goals(void)
{
    for (int i = 0; i < POOL; i++)
        if (pool[i].in_use)
            for (int k = 0; k < pool[i].np; k++)
                lua0_mark(pool[i].p[k]);
    for (int i = 0; i < nregs; i++)
        lua0_mark(regs[i].act), lua0_mark(regs[i].upd), lua0_mark(regs[i].term), lua0_mark(regs[i].intr);
    for (int i = 0; i < nlogics; i++)
        lua0_mark(logics[i].f), lua0_mark(logics[i].i);
}

/* Lua GC: a collection starts once LUA_GC_KB were allocated since the last one (a sweep every ~33 s in the 30-minute
 * soak, TECH_DEBT world-5); its mark runs in one frame, its sweep LUA_GC_STEP_US per frame after that (ASSUMED: 1 ms
 * of the 33.3 ms frame, as event_update's EV_BUDGET_US share; 0 = the whole sweep in the mark's frame, the old
 * stop-the-world collection, for A/B builds) */
#define LUA_GC_KB 192
#ifndef LUA_GC_STEP_US
#define LUA_GC_STEP_US 1000
#endif

void ai_end_frame(void)
{
    nsounds = 0, nevents = 0, los_budget = LOS_PER_FRAME;
    if (scripts_ok)
        lua0_gc_step(mark_goals, LUA_GC_KB * 1024, LUA_GC_STEP_US);
    ai_lua_heap = lua0_heap, ai_lua_instr = lua0_instructions;
}

/* ---- engine globals (REGISTER_*, loadstring) ---- */

static int f_register_goal(LVal *a, int n, LVal *o, const LVal *up)
{
    (void)o, (void)up;
    GoalReg *r = reg_get(ARGI(0));
    const char *name = n > 1 ? lua0_cstr(a[1]) : NULL;
    if (!r || !name)
        return 0;
    snprintf(r->name, sizeof r->name, "%s", name);
    r->native = N_LUA;
    for (int i = 1; i < N_UNKNOWN; i++)
        if (!strcmp(name, NATIVE[i]))
            r->native = i, r->ut_min = NATIVE_WAIT[i].min, r->ut_max = NATIVE_WAIT[i].max;
    r->lua = r->native == N_LUA;
    return 0;
}

static int f_no_update(LVal *a, int n, LVal *o, const LVal *up)
{
    (void)o, (void)up;
    GoalReg *r = reg_get(ARGI(0));
    if (r)
        r->no_update = ARGB(1);
    return 0;
}

static int f_no_interupt(LVal *a, int n, LVal *o, const LVal *up)
{
    (void)o, (void)up;
    GoalReg *r = reg_get(ARGI(0));
    if (r)
        r->no_interupt = ARGB(1);
    return 0;
}

static int f_update_time(LVal *a, int n, LVal *o, const LVal *up)
{
    (void)o, (void)up;
    GoalReg *r = reg_get(ARGI(0));
    if (r)
        r->ut_min = ARGN(1), r->ut_max = ARGN(2);
    return 0;
}

static int f_combo_cancel(LVal *a, int n, LVal *o, const LVal *up)
{
    (void)o, (void)up;
    GoalReg *r = reg_get(ARGI(0));
    if (r)
        r->combo_cancel = 1;
    return 0;
}

static int f_register_logic(LVal *a, int n, LVal *o, const LVal *up)
{
    (void)o, (void)up;
    if (n < 2)
        return 0;
    LogicReg *l = NULL;  /* (one entry per id: a chunk that runs again registers its logic again) */
    for (int i = 0; i < nlogics && !l; i++)
        if (logics[i].id == ARGI(0))
            l = &logics[i];
    if (!l) {
        if (nlogics >= MAX_LOGICS)
            return 0;
        l = &logics[nlogics++];
    }
    memset(l, 0, sizeof *l);
    l->id = ARGI(0);
    snprintf(l->fn, sizeof l->fn, "%s", lua0_cstr(a[1]) ? lua0_cstr(a[1]) : "");
    snprintf(l->intr, sizeof l->intr, "%s", n > 2 && lua0_cstr(a[2]) ? lua0_cstr(a[2]) : "");
    return 0;
}

static int f_nop(LVal *a, int n, LVal *o, const LVal *up)
{
    (void)a, (void)n, (void)o, (void)up;
    return 0;
}

/* loadstring: the only use (if.lua) builds "return function (arg) NAME(arg.ai, arg.goal, arg.codeNo) end".
 * Returns a chunk whose call gives a function calling the global NAME with those three fields. */
static int f_if_call(LVal *a, int n, LVal *o, const LVal *up)
{
    if (n < 1 || a[0].t != LT_TABLE)
        return 0;
    LVal args[3] = {lua0_get(a[0], lua0_str("ai")), lua0_get(a[0], lua0_str("goal")), lua0_get(a[0], lua0_str("codeNo"))};
    LVal fn = lua0_getglobal(lua0_cstr(*up));
    int r = lua0_call(fn, args, 3, o, 8);
    if (r < 0)
        lua0_error("%s", lua0_errmsg);
    return r;
}

static int f_chunk(LVal *a, int n, LVal *o, const LVal *up)
{
    (void)a, (void)n;
    o[0] = lua0_cfunc(f_if_call, *up);
    return 1;
}

static int f_loadstring(LVal *a, int n, LVal *o, const LVal *up)
{
    (void)up;
    const char *s = n > 0 ? lua0_cstr(a[0]) : NULL, *k = s ? strstr(s, "(arg) ") : NULL;
    if (!k) {
        o[0] = LNIL;
        return 1;
    }
    k += 6;
    char name[64];
    int i = 0;
    while (k[i] && k[i] != '(' && i < 63)
        name[i] = k[i], i++;
    name[i] = 0;
    o[0] = lua0_cfunc(f_chunk, lua0_str(name));
    return 1;
}

/* ---- ai / goal methods ---- */

static int m_GetDist(LVal *a, int n, LVal *o, const LVal *up)
{
    (void)up;
    Ai *ai = SELF_AI;
    RET_NUM(gap(ai, ARGI(1)));
}

static int m_GetDistXZ(LVal *a, int n, LVal *o, const LVal *up)
{
    (void)up;
    Ai *ai = SELF_AI;
    RET_NUM(dist_xz(ai->f->pos, target_pos(ai, ARGI(1), NULL)) - ai->f->radius);
}

static int m_GetDistY(LVal *a, int n, LVal *o, const LVal *up)
{
    (void)up;
    Ai *ai = SELF_AI;
    RET_NUM(fabsf(target_pos(ai, ARGI(1), NULL).y - ai->f->pos.y));
}

static int m_GetDistYSigned(LVal *a, int n, LVal *o, const LVal *up)
{
    (void)up;
    Ai *ai = SELF_AI;
    RET_NUM(target_pos(ai, ARGI(1), NULL).y - ai->f->pos.y);
}

static int m_GetRandam_Int(LVal *a, int n, LVal *o, const LVal *up)
{
    (void)n, (void)up;
    int lo = ARGI(1), hi = ARGI(2);
    RET_NUM(rng_int("script int", lo, hi));
}

static int m_GetRandam_Float(LVal *a, int n, LVal *o, const LVal *up)
{
    (void)n, (void)up;
    float lo = ARGN(1), hi = ARGN(2);
    RET_NUM(rng_float("script float", lo, hi));
}

/* IsInsideTarget(target, dir, angle): target within the full angle around the self's front / back / left / right */
static int inside(Ai *ai, int t, int dir, float angle)
{
    float rel = rel_angle(ai, target_pos(ai, t, NULL));
    float c = dir == DIR_B ? PI : dir == DIR_L ? -PI / 2 : dir == DIR_R ? PI / 2 : 0;
    return fabsf(wrap(rel - c)) <= angle * (PI / 360);
}

static int m_IsInsideTarget(LVal *a, int n, LVal *o, const LVal *up)
{
    (void)up;
    RET_BOOL(inside(SELF_AI, ARGI(1), ARGI(2), ARGN(3)));
}

/* Replaning(): the logic plans anew on the next frame (READ: FUN_1405C5CF0) */
static int m_Replaning(LVal *a, int n, LVal *o, const LVal *up)
{
    (void)n, (void)o, (void)up;
    SELF_AI->failed = 1;
    return 0;
}

/* IsInsideTargetEx(target, self or target origin, dir, angle, dist) */
static int m_IsInsideTargetEx(LVal *a, int n, LVal *o, const LVal *up)
{
    (void)up;
    Ai *ai = SELF_AI;
    RET_BOOL(inside(ai, ARGI(1), ARGI(3), ARGN(4)) && dist_xz(ai->f->pos, target_pos(ai, ARGI(1), NULL)) <= ARGN(5));
}

static int m_TurnTo(LVal *a, int n, LVal *o, const LVal *up)
{
    (void)o, (void)up;
    Ai *ai = SELF_AI;
    turn_to(ai, n > 1 ? ARGI(1) : T_ENE0);
    return 0;
}

/* IsLookToTarget() / (angle) / (target, angle): the self faces the target within the angle (default 10 deg) */
static int m_IsLookToTarget(LVal *a, int n, LVal *o, const LVal *up)
{
    (void)up;
    Ai *ai = SELF_AI;
    int t = T_ENE0;
    float ang = 10;
    if (n == 2)
        ang = ARGN(1);
    else if (n >= 3)
        t = ARGI(1), ang = ARGN(2);
    RET_BOOL(looks_to(ai, t, ang));
}

static int m_GetHpRate(LVal *a, int n, LVal *o, const LVal *up)
{
    (void)up;
    Ai *ai = SELF_AI;
    int t = ARGI(1);
    if (t == T_ENE0 || t == T_LOCALPLAYER)
        RET_NUM(ai->f->target_hp_max > 0 ? (float)ai->f->target_hp / ai->f->target_hp_max : 0);
    RET_NUM(ai->f->hp_max > 0 ? (float)ai->f->hp / ai->f->hp_max : 0);
}

static int m_IsBattleState(LVal *a, int n, LVal *o, const LVal *up) { (void)n, (void)up; RET_BOOL(SELF_AI->state == AIS_BATTLE); }
static int m_IsCautionState(LVal *a, int n, LVal *o, const LVal *up) { (void)n, (void)up; RET_BOOL(SELF_AI->state == AIS_CAUTION); }
static int m_IsFindState(LVal *a, int n, LVal *o, const LVal *up) { (void)n, (void)up; RET_BOOL(SELF_AI->state == AIS_FIND); }
static int m_IsChangeState(LVal *a, int n, LVal *o, const LVal *up) { (void)n, (void)up; RET_BOOL(SELF_AI->change); }

static int m_IsSearchTarget(LVal *a, int n, LVal *o, const LVal *up)
{
    (void)n, (void)up;
    RET_BOOL(SELF_AI->state != AIS_NORMAL);
}

/* exe FUN_1405b59d0: the target record (FUN_1405c9070) -> its vtable +0x10 (guard state) */
static int m_IsTargetGuard(LVal *a, int n, LVal *o, const LVal *up)
{
    (void)a, (void)n, (void)up;
    RET_BOOL(ai_target_guard);
}

static int m_IsInterupt(LVal *a, int n, LVal *o, const LVal *up)
{
    (void)up;
    int i = ARGI(1);
    RET_BOOL(i >= 0 && i < I_COUNT && (SELF_AI->raised & BIT(i)));
}

static int m_GetExcelParam(LVal *a, int n, LVal *o, const LVal *up)
{
    (void)up;
    Ai *ai = SELF_AI;
    int i = ARGI(1);
    RET_NUM(i >= 0 && i < AI_EXCEL_N ? ai->th->excel[i] : 0);
}

static int m_GetNpcThinkParamID(LVal *a, int n, LVal *o, const LVal *up) { (void)n, (void)up; RET_NUM(SELF_AI->th->think); }
static int m_GetBattleGoalId(LVal *a, int n, LVal *o, const LVal *up) { (void)n, (void)up; RET_NUM(SELF_AI->th->battle); }

static int m_GetDistParam(LVal *a, int n, LVal *o, const LVal *up)
{
    (void)up;
    RET_NUM(dist_param(SELF_AI, ARGI(1)));
}

/* Replanning (GetReplanningGoalAction / ID): NpcThinkParam goalAction_ToCaution / ToFind and their goal ids */
static int m_GetReplanningGoalAction(LVal *a, int n, LVal *o, const LVal *up)
{
    (void)n, (void)up;
    Ai *ai = SELF_AI;
    RET_NUM(ai->state == AIS_CAUTION ? ai->th->goal_action_caution : ai->state == AIS_FIND ? ai->th->goal_action_find : 0);
}

static int m_GetReplanningGoalID(LVal *a, int n, LVal *o, const LVal *up)
{
    (void)n, (void)up;
    Ai *ai = SELF_AI;
    RET_NUM(ai->state == AIS_CAUTION ? ai->th->goal_id_caution : ai->state == AIS_FIND ? ai->th->goal_id_find : 0);
}

static int m_GetMovePointNumber(LVal *a, int n, LVal *o, const LVal *up) { (void)a, (void)n, (void)up; RET_NUM(-1); }

static int m_GetMovePointEffectRange(LVal *a, int n, LVal *o, const LVal *up)
{
    (void)n, (void)up;
    Ai *ai = SELF_AI;
    RET_NUM(dist_xz(ai->f->pos, ai->f->home));
}

static int add_goal(LVal *a, int n, LVal *o, Goal *parent, int front)
{
    if (!parent)
        return 0;
    Goal *g = goal_add(parent, ARGI(1), n > 2 ? ARGN(2) : -1, a + 3, n > 3 ? n - 3 : 0, front);
    o[0] = lud(g, TAG_GOAL);
    return 1;
}

static int m_AddTopGoal(LVal *a, int n, LVal *o, const LVal *up) { (void)up; return add_goal(a, n, o, SELF_AI->root, 0); }
static int m_AddSubGoal(LVal *a, int n, LVal *o, const LVal *up) { (void)up; return add_goal(a, n, o, SELF_GOAL, 0); }
static int m_AddSubGoal_Front(LVal *a, int n, LVal *o, const LVal *up) { (void)up; return add_goal(a, n, o, SELF_GOAL, 1); }

static int m_ClearSubGoal(LVal *a, int n, LVal *o, const LVal *up)
{
    (void)n, (void)o, (void)up;
    Goal *g = SELF_GOAL;
    if (!g && SELF_AI->root)
        g = SELF_AI->root;
    if (g)
        goal_clear_subs(g);
    return 0;
}

static int m_HasTopSubgoal(LVal *a, int n, LVal *o, const LVal *up) { (void)n, (void)up; RET_BOOL(SELF_AI->root && SELF_AI->root->sub); }

static int has_goal(const Goal *g, int id)
{
    for (; g; g = g->next)
        if (g->id == id || has_goal(g->sub, id))
            return 1;
    return 0;
}

static int m_HasGoal(LVal *a, int n, LVal *o, const LVal *up) { (void)up; RET_BOOL(SELF_AI->root && has_goal(SELF_AI->root->sub, ARGI(1))); }

static int m_GetLife(LVal *a, int n, LVal *o, const LVal *up)
{
    (void)n, (void)up;
    Goal *g = SELF_GOAL;
    RET_NUM(!g ? 0 : g->life < 0 ? INF_LIFE : g->life);
}

static int m_GetParam(LVal *a, int n, LVal *o, const LVal *up)
{
    (void)up;
    Goal *g = SELF_GOAL;
    int i = ARGI(1);
    o[0] = g && i >= 0 && i < g->np ? g->p[i] : LNIL;
    return 1;
}

static int m_IsExistParam(LVal *a, int n, LVal *o, const LVal *up)
{
    (void)up;
    Goal *g = SELF_GOAL;
    int i = ARGI(1);
    RET_BOOL(g && i >= 0 && i < g->np && g->p[i].t != LT_NIL);
}

static int m_GetSubGoalNum(LVal *a, int n, LVal *o, const LVal *up)
{
    (void)n, (void)up;
    int c = 0;
    for (Goal *s = SELF_GOAL ? SELF_GOAL->sub : NULL; s; s = s->next)
        c++;
    RET_NUM(c);
}

static int m_GetLastSubGoalResult(LVal *a, int n, LVal *o, const LVal *up) { (void)n, (void)up; RET_NUM(SELF_GOAL ? SELF_GOAL->last_sub_result : 0); }

static float *timer_slot(LVal *a, int i)
{
    if (a[0].tag == TAG_GOAL)
        return i >= 0 && i < 4 ? &((Goal *)a[0].u.p)->timer[i] : NULL;
    return i >= 0 && i < 8 ? &((Ai *)a[0].u.p)->timer[i] : NULL;
}

static int m_SetTimer(LVal *a, int n, LVal *o, const LVal *up)
{
    (void)o, (void)up;
    float *t = timer_slot(a, ARGI(1));
    if (t)
        *t = ARGN(2);
    return 0;
}

static int m_GetTimer(LVal *a, int n, LVal *o, const LVal *up)
{
    (void)up;
    float *t = timer_slot(a, ARGI(1));
    RET_NUM(t ? *t : 0);
}

static int m_IsFinishTimer(LVal *a, int n, LVal *o, const LVal *up)
{
    (void)up;
    float *t = timer_slot(a, ARGI(1));
    RET_BOOL(!t || *t <= 0);
}

static float *number_slot(LVal *a, int i)
{
    if (a[0].tag == TAG_GOAL)
        return i >= 0 && i < 4 ? &((Goal *)a[0].u.p)->number[i] : NULL;
    return i >= 0 && i < 16 ? &((Ai *)a[0].u.p)->number[i] : NULL;
}

static int m_SetNumber(LVal *a, int n, LVal *o, const LVal *up)
{
    (void)o, (void)up;
    float *v = number_slot(a, ARGI(1));
    if (v)
        *v = ARGN(2);
    return 0;
}

/* GetEventRequest([slot]): the AI command an event set for this character (EMEVD 2004[17]), -1 none */
static int m_GetEventRequest(LVal *a, int n, LVal *o, const LVal *up)
{
    (void)up;
    int s = ARGI(1);
    RET_NUM(s >= 0 && s < 4 ? SELF_AI->ev_req[s] : -1);
}

static int m_GetNumber(LVal *a, int n, LVal *o, const LVal *up)
{
    (void)up;
    float *v = number_slot(a, ARGI(1));
    RET_NUM(v ? *v : 0);
}

/* SetAttackRequest(anim): request an action this frame (TeamCallHelp's call action); IsStartAttack / IsFinishAttack */
static int m_SetAttackRequest(LVal *a, int n, LVal *o, const LVal *up)
{
    (void)o, (void)up;
    attack_request(SELF_AI, ARGI(1));
    return 0;
}

static int m_IsStartAttack(LVal *a, int n, LVal *o, const LVal *up) { (void)n, (void)up; RET_BOOL(atk_started(SELF_AI)); }
static int m_IsFinishAttack(LVal *a, int n, LVal *o, const LVal *up) { (void)n, (void)up; RET_BOOL(atk_finished(SELF_AI)); }

/* DoEzAction(life, anim): asked for every frame for that long */
static int m_DoEzAction(LVal *a, int n, LVal *o, const LVal *up)
{
    (void)o, (void)up;
    Ai *ai = SELF_AI;
    ai->ez_life = ARGN(1) > 0 ? ARGN(1) : INF_LIFE, ai->ez_anim = ARGI(2);
    return 0;
}

static int m_IsEnableComboAttack(LVal *a, int n, LVal *o, const LVal *up) { (void)n, (void)up; RET_BOOL(can_combo(SELF_AI)); }
static int m_IsEnableCancelMove(LVal *a, int n, LVal *o, const LVal *up) { (void)n, (void)up; RET_BOOL(can_cancel_move(SELF_AI)); }
static int m_IsEnableCancelAttack(LVal *a, int n, LVal *o, const LVal *up) { (void)n, (void)up; RET_BOOL(can_cancel_attack(SELF_AI)); }
static int m_IsHitAttack(LVal *a, int n, LVal *o, const LVal *up) { (void)n, (void)up; RET_BOOL(SELF_AI->atk_hit); }
static int m_StartDash(LVal *a, int n, LVal *o, const LVal *up) { (void)n, (void)o, (void)up; SELF_AI->dash = 1; return 0; }
static int m_EndDash(LVal *a, int n, LVal *o, const LVal *up) { (void)n, (void)o, (void)up; SELF_AI->dash = 0; return 0; }

static int m_IsForceBattleGoal(LVal *a, int n, LVal *o, const LVal *up) { (void)n, (void)up; RET_BOOL(SELF_AI->force_battle); }
static int m_ClearForceBattleGoal(LVal *a, int n, LVal *o, const LVal *up) { (void)n, (void)o, (void)up; SELF_AI->force_battle = 0; return 0; }

/* AddObserveArea(slot, observer, target, dir, angle, dist): INTERUPT_Inside_ObserveArea when the target enters */
static int m_AddObserveArea(LVal *a, int n, LVal *o, const LVal *up)
{
    (void)o, (void)up;
    Ai *ai = SELF_AI;
    int s = ARGI(1);
    if (s >= 0 && s < 4) {
        ai->observe[s].on = 1, ai->observe[s].target = ARGI(3), ai->observe[s].dir = ARGI(4);
        ai->observe[s].angle = ARGN(5), ai->observe[s].dist = ARGN(6), ai->observe[s].region = ai->observe[s].inside = 0;
    }
    return 0;
}

/* AddObserveRegion(slot, target, region): the same when the target enters an MSB region (READ: AiRegionObserve, which takes the
 * slot over; on entering: ASSUMED as the area's) */
static int m_AddObserveRegion(LVal *a, int n, LVal *o, const LVal *up)
{
    (void)o, (void)up;
    Ai *ai = SELF_AI;
    int s = ARGI(1);
    if (s >= 0 && s < 4) {
        if (!ai->observe[s].on || ai->observe[s].region != ARGI(3) || ai->observe[s].target != ARGI(2))
            ai->observe[s].inside = 0;
        ai->observe[s].on = 1, ai->observe[s].target = ARGI(2), ai->observe[s].region = ARGI(3);
    }
    return 0;
}

static int m_IsInsideTargetRegion(LVal *a, int n, LVal *o, const LVal *up)  /* (target, region) */
{
    (void)up;
    Ai *ai = SELF_AI;
    V3 p = target_pos(ai, ARGI(1), NULL);
    RET_BOOL(ai->f && has_target(ai, ARGI(1)) && event_in_region(ARGI(2), p));
}

static int m_SetEventMoveTarget(LVal *a, int n, LVal *o, const LVal *up)  /* (region): where POINT_EVENT is from now on */
{
    (void)o, (void)up;
    Ai *ai = SELF_AI;
    float p[3];
    if (event_entity(ARGI(1), p, &ai->event_yaw))
        ai->event_pos = (V3){p[0], p[1], p[2]}, ai->event_set = 1;
    return 0;
}

static int m_GetDistAtoB(LVal *a, int n, LVal *o, const LVal *up)  /* between the two capsules (READ: FUN_1405b5700) */
{
    (void)up;
    Ai *ai = SELF_AI;
    const int p = ARGI(1), q = ARGI(2);
    const float rp = p == T_SELF ? ai->f->radius : target_radius(ai, p), rq = q == T_SELF ? ai->f->radius : target_radius(ai, q);
    RET_NUM(v3dist(target_pos(ai, p, NULL), target_pos(ai, q, NULL)) - rp - rq);
}

static int m_HasSpecialEffectId(LVal *a, int n, LVal *o, const LVal *up)  /* (whom, effect) */
{
    (void)up;
    Ai *ai = SELF_AI;
    const int t = ARGI(1);
    const struct CombatChr *c = t == T_SELF ? ai->f->cc : t == T_ENE0 || t == T_LOCALPLAYER ? ai->f->target_cc : NULL;
    RET_BOOL(c && sp_on(c, ARGI(2)));
}

static int m_IsInsideObserve(LVal *a, int n, LVal *o, const LVal *up)
{
    (void)up;
    Ai *ai = SELF_AI;
    int s = ARGI(1);
    RET_BOOL(s >= 0 && s < 4 && ai->observe[s].on && ai->observe[s].inside);
}

/* Team: call help (callHelp_MyPeerId / CallPeerId peers within callHelp_CallValidRange), goal-scoped records */
static int m_TeamHelp_IsValidCall(LVal *a, int n, LVal *o, const LVal *up)
{
    (void)n, (void)up;
    Ai *ai = SELF_AI;
    RET_BOOL(!ai->call_done && ai->th->excel[X_callHelp_IsCall] != 0 && ai->state == AIS_BATTLE);
}

static int m_TeamHelp_ReserveCall(LVal *a, int n, LVal *o, const LVal *up) { (void)n, (void)o, (void)up; SELF_AI->calling = 1; return 0; }

static int m_TeamHelp_Call(LVal *a, int n, LVal *o, const LVal *up)
{
    (void)n, (void)o, (void)up;
    Ai *ai = SELF_AI;
    ai->call_done = 1, ai->calling = 0;
    int peer = (int)ai->th->excel[X_callHelp_CallPeerId];
    for (int i = 0; i < nteam; i++) {
        Ai *b = team[i];
        if (b == ai || !b->f || (int)b->th->excel[X_callHelp_MyPeerId] != peer || b->state == AIS_BATTLE)
            continue;
        if (dist_xz(team_pos[i], ai->f->pos) <= ai->th->call_range && b->th->excel[X_callHelp_IsReply] != 0)
            b->called = 1, b->reply_to = ai->index, b->changed = 1;
    }
    return 0;
}

/* GetTeamOrder(type): 0 its role in the group, 1 whether it was called for help. Roles (READ: FUN_140612b80): those who are after
 * the same target, the nearest first, attack (0) as long as their weights (NpcThinkParam TeamAttackEffectivity, 25 for most) come
 * to 100 at most, surround it (1) up to 200 and watch (2) beyond; -1 without a target */
static int m_GetTeamOrder(LVal *a, int n, LVal *o, const LVal *up)
{
    (void)up;
    Ai *ai = SELF_AI;
    if (ARGI(1) != 0)
        RET_NUM(ai->called ? 1 : -1);
    if (!ai->f || !has_target(ai, T_ENE0))
        RET_NUM(-1);
    const float mine = v3dist(ai->f->pos, ai->f->target);
    float sum = ai->th->excel[X_team_weight];
    for (int i = 0; i < nteam; i++) {
        Ai *b = team[i];
        if (b == ai || !b->f || b->f->hp <= 0 || !has_target(b, T_ENE0))
            continue;
        const float d = v3dist(team_pos[i], ai->f->target);
        if (d < mine || (d == mine && b->index < ai->index))
            sum += b->th->excel[X_team_weight];
    }
    RET_NUM(sum <= 100 ? 0 : sum <= 200 ? 1 : 2);
}

static int m_TeamHelp_IsValidReply(LVal *a, int n, LVal *o, const LVal *up) { (void)n, (void)up; RET_BOOL(SELF_AI->called); }

static int m_TeamHelp_Reply(LVal *a, int n, LVal *o, const LVal *up)
{
    (void)n, (void)o, (void)up;
    Ai *ai = SELF_AI;
    ai->called = 0;
    ai->seen_t = 0, ai->fights = 1;  /* the caller's target becomes known, and it fights (ASSUMED: at once) */
    if (ai->f)
        ai->last_sight = ai->f->target;
    return 0;
}

static int m_AddGoalScopedTeamRecord(LVal *a, int n, LVal *o, const LVal *up)
{
    (void)o, (void)up;
    Goal *g = SELF_GOAL;
    if (g)
        g->team_rec = ARGI(1);
    return 0;
}

static int has_rec(const Goal *g, int type)
{
    for (; g; g = g->next)
        if (g->team_rec == type || has_rec(g->sub, type))
            return 1;
    return 0;
}

/* GetTeamRecordCount(type, target, dist): allies within dist that hold such a record */
static int m_GetTeamRecordCount(LVal *a, int n, LVal *o, const LVal *up)
{
    (void)up;
    Ai *ai = SELF_AI;
    int c = 0;
    float range = n > 3 ? ARGN(3) : 1e9f;
    for (int i = 0; i < nteam; i++)
        if (team[i] != ai && team[i]->root && has_rec(team[i]->root->sub, ARGI(1)) &&
            dist_xz(team_pos[i], ai->f->pos) <= range)
            c++;
    RET_NUM(c);
}

static int m_IsLocalPlayer(LVal *a, int n, LVal *o, const LVal *up)
{
    (void)up;
    int t = ARGI(1);
    RET_BOOL(t == T_ENE0 || t == T_LOCALPLAYER);
}

static int m_PrintText(LVal *a, int n, LVal *o, const LVal *up)
{
    (void)o, (void)up;
    if (n > 1 && lua0_cstr(a[1]))
        printf("ai[%d]: %s\n", SELF_AI->index, lua0_cstr(a[1]));
    return 0;
}

static int m_true(LVal *a, int n, LVal *o, const LVal *up) { (void)a, (void)n, (void)up; RET_BOOL(1); }

/* Methods with no game state behind them yet (ladders, objects, events, SpEffects, weapons, paths, odds params):
 * Is / Has / Can / Last... -> false, everything else -> 0 (logged once). */
static int m_stub(LVal *a, int n, LVal *o, const LVal *up)
{
    (void)a, (void)n;
    const char *name = lua0_cstr(*up);
    int is = name && (!strncmp(name, "Is", 2) || !strncmp(name, "Has", 3) || !strncmp(name, "Can", 3) ||
                      !strncmp(name, "Last", 4) || !strncmp(name, "DbgAutoRemo_Is", 14));
    unsigned h = 0;
    for (const char *c = name ? name : ""; *c; c++)
        h = h * 31 + (unsigned char)*c;
    if (!fallback_seen[h % 64]) {
        fallback_seen[h % 64] = 1;
        printf("ai: method %s not implemented (returns %s)\n", name ? name : "?", is ? "false" : "0");
    }
    if (is)
        RET_BOOL(0);
    if (name && !strcmp(name, "GetEzStateAnimId"))
        RET_NUM(-1);
    RET_NUM(0);
}

static LVal method_fallback(int tag, LVal key)
{
    (void)tag;
    return lua0_cfunc(m_stub, key);
}

static const struct { const char *name; LCFunc f; } METHODS[] = {
    {"GetDist", m_GetDist}, {"GetDistXZ", m_GetDistXZ}, {"GetDistY", m_GetDistY}, {"GetDistYSigned", m_GetDistYSigned},
    {"GetRandam_Int", m_GetRandam_Int}, {"GetRandam_Float", m_GetRandam_Float},
    {"IsInsideTarget", m_IsInsideTarget}, {"IsInsideTargetEx", m_IsInsideTargetEx}, {"TurnTo", m_TurnTo},
    {"IsLookToTarget", m_IsLookToTarget}, {"GetHpRate", m_GetHpRate}, {"IsBattleState", m_IsBattleState},
    {"IsCautionState", m_IsCautionState}, {"IsFindState", m_IsFindState}, {"IsChangeState", m_IsChangeState},
    {"IsSearchTarget", m_IsSearchTarget}, {"IsTargetGuard", m_IsTargetGuard}, {"IsInterupt", m_IsInterupt}, {"GetExcelParam", m_GetExcelParam},
    {"GetNpcThinkParamID", m_GetNpcThinkParamID}, {"GetBattleGoalId", m_GetBattleGoalId},
    {"GetDistParam", m_GetDistParam}, {"GetReplanningGoalAction", m_GetReplanningGoalAction},
    {"GetReplanningGoalID", m_GetReplanningGoalID}, {"GetMovePointNumber", m_GetMovePointNumber},
    {"GetMovePointEffectRange", m_GetMovePointEffectRange}, {"AddTopGoal", m_AddTopGoal},
    {"AddSubGoal", m_AddSubGoal}, {"AddSubGoal_Front", m_AddSubGoal_Front}, {"AddLifeParentSubGoal", m_AddSubGoal},
    {"ClearSubGoal", m_ClearSubGoal}, {"HasTopSubgoal", m_HasTopSubgoal}, {"HasGoal", m_HasGoal},
    {"GetLife", m_GetLife}, {"GetParam", m_GetParam}, {"IsExistParam", m_IsExistParam},
    {"GetSubGoalNum", m_GetSubGoalNum}, {"GetLastSubGoalResult", m_GetLastSubGoalResult},
    {"SetTimer", m_SetTimer}, {"IsFinishTimer", m_IsFinishTimer}, {"SetNumber", m_SetNumber},
    {"GetNumber", m_GetNumber}, {"SetAttackRequest", m_SetAttackRequest}, {"IsStartAttack", m_IsStartAttack},
    {"GetEventRequest", m_GetEventRequest},
    {"IsFinishAttack", m_IsFinishAttack}, {"DoEzAction", m_DoEzAction},
    {"IsEnableComboAttack", m_IsEnableComboAttack}, {"IsEnableCancelMove", m_IsEnableCancelMove},
    {"IsEnableCancelStep", m_IsEnableCancelMove}, {"IsEnableCancelAttack", m_IsEnableCancelAttack}, {"IsHitAttack", m_IsHitAttack},
    {"StartDash", m_StartDash}, {"EndDash", m_EndDash}, {"IsForceBattleGoal", m_IsForceBattleGoal},
    {"ClearForceBattleGoal", m_ClearForceBattleGoal}, {"AddObserveArea", m_AddObserveArea},
    {"IsInsideObserve", m_IsInsideObserve}, {"TeamHelp_IsValidCall", m_TeamHelp_IsValidCall},
    {"TeamHelp_ReserveCall", m_TeamHelp_ReserveCall}, {"TeamHelp_Call", m_TeamHelp_Call},
    {"TeamHelp_IsValidReply", m_TeamHelp_IsValidReply}, {"TeamHelp_Reply", m_TeamHelp_Reply},
    {"TeamHelp_ValidateCall", f_nop}, {"TeamHelp_ValidateReply", f_nop},
    {"AddGoalScopedTeamRecord", m_AddGoalScopedTeamRecord}, {"GetTeamRecordCount", m_GetTeamRecordCount},
    {"IsLocalPlayer", m_IsLocalPlayer}, {"PrintText", m_PrintText}, {"ReqPlatoonState", f_nop},
    {"IsOnNearMeshByPos", m_true}, {"SetMoveLROnly", f_nop}, {"ChangeEquipItem", f_nop},
    {"ChangeEquipMagic", f_nop}, {"AddObserveChrDmySphere", f_nop}, {"SetAIFixedMoveTarget", f_nop},
    {"SetEventMoveTarget", m_SetEventMoveTarget}, {"AddObserveRegion", m_AddObserveRegion},
    {"IsInsideTargetRegion", m_IsInsideTargetRegion}, {"GetDistAtoB", m_GetDistAtoB},
    {"HasSpecialEffectId", m_HasSpecialEffectId}, {"GetTimer", m_GetTimer}, {"GetTeamOrder", m_GetTeamOrder},
    {"SetAllowTriggerNearObjAct", f_nop}, {"ClearFinishObjAct", f_nop},
    {"KickEvent", f_nop}, {"Replaning", m_Replaning}, {"DbgSetLastActIdx", f_nop},
};

int ai_scripts(const void *common, int common_size, const void *map, int map_size)
{
    for (int i = 0; i < POOL; i++)
        pool[i].next = i + 1 < POOL ? &pool[i + 1] : NULL;
    free_list = &pool[0];
    lua0_init();
    lua0_register("REGISTER_GOAL", f_register_goal);
    lua0_register("REGISTER_GOAL_NO_UPDATE", f_no_update);
    lua0_register("REGISTER_GOAL_NO_INTERUPT", f_no_interupt);
    lua0_register("REGISTER_GOAL_UPDATE_TIME", f_update_time);
    lua0_register("REGISTER_DBG_GOAL_PARAM", f_nop);
    lua0_register("REGISTER_LOGIC_FUNC", f_register_logic);
    lua0_register("ENABLE_COMBO_ATK_CANCEL", f_combo_cancel);
    lua0_register("loadstring", f_loadstring);
    LVal mt = lua0_newtable();
    for (unsigned i = 0; i < sizeof METHODS / sizeof METHODS[0]; i++)
        lua0_set(mt, lua0_str(METHODS[i].name), lua0_cfunc(METHODS[i].f, LNIL));
    lua0_methods(TAG_AI, mt, method_fallback);
    lua0_methods(TAG_GOAL, mt, method_fallback);
    int n = 0, k;
    if (common && (k = lua0_load(common, common_size)) > 0)
        n += k;
    if (map && (k = lua0_load(map, map_size)) > 0)
        n += k;
    for (int i = 0; i < nregs; i++)
        reg_resolve(&regs[i]);
    lua0_gc(mark_goals);
    scripts_ok = n > 0;
    ai_lua_heap = lua0_heap;
    printf("ai: %d chunks, %d goals, %d logics, Lua heap %u bytes\n", n, nregs, nlogics, lua0_heap);
    return scripts_ok ? n : -1;
}

/* the registry's functions from the globals again, after chunks came or went (a goal registered with a Lua body whose
 * chunk was not loaded when it resolved was left N_UNKNOWN; one whose chunk went is now) */
static void reresolve(void)
{
    for (int i = 0; i < nregs; i++) {
        GoalReg *r = &regs[i];
        r->resolved = 0, r->act = r->upd = r->term = r->intr = LNIL;
        if (r->lua)
            r->native = N_LUA;
        reg_resolve(r);
    }
    for (int i = 0; i < nlogics; i++)
        logics[i].resolved = 0, logics[i].f = logics[i].i = LNIL;
}

/* world-46 (WORLD_AI_UNLOAD): a world block's map AI with its lite set, from its turn-on to its turn-off. Chunks are
 * counted (lua0.c), so a chunk shared by blocks loads once and goes with the last of them. No collection here: the
 * frame's incremental one (ai_end_frame) frees what went. */
int ai_block_load(const void *map, int map_size, LHeld *h)
{
    int k = lua0_load_held(map, map_size, h);
    reresolve();
    printf("ai: block +%d chunks (%u loaded, %u to free), %d goals, %d logics, Lua heap %u bytes\n", k,
           lua0_chunks_live, lua0_chunks_pending(), nregs, nlogics, lua0_heap);
    return k;
}

int ai_block_drop(LHeld *h)
{
    int k = lua0_release(h);
    reresolve();
    printf("ai: block -%d chunks (%u loaded, %u to free, %u freed), Lua heap %u bytes\n", k, lua0_chunks_live,
           lua0_chunks_pending(), lua0_chunks_freed, lua0_heap);
    return k;
}

int ai_scripts_add(const void *map, int map_size)
{
    int first = nregs, k = lua0_load(map, map_size);
    for (int i = first; i < nregs; i++)
        reg_resolve(&regs[i]);
    lua0_gc(mark_goals);
    ai_lua_heap = lua0_heap;
    printf("ai: +%d chunks, %d goals, %d logics, Lua heap %u bytes\n", k, nregs, nlogics, lua0_heap);
    return k;
}
