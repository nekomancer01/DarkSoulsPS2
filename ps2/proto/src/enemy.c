/* Enemies and NPCs (enemy.h): data from tools/export_chr.py / export_enemies.py, AI from DSR's Lua scripts (ai.c on
 * the lua0 VM), behaviour from enemyCommon.esd.
 *
 * Frame of one character: combat sync (hits taken -> the ESD's damage env functions) -> AI (ai.c: goals -> one
 * action request, locomotion, facing, guard pose) -> ESD (enemyCommon: turns the request into anims, c1_0 / c1_3) ->
 * anim time, root motion of the action anim or locomotion (walk / run anims at their own root-motion speed) through
 * DSR's character proxy (pxproxy.c, one update a frame: px_step) -> turning (NpcParam turnVellocity, not during TAE flag 7) -> pose -> attack sweeps (TAE AttackBehavior
 * windows, AtkParam_Npc dummy-poly capsule).
 * Physics from the chr hkx ragdoll (chr.bin v6, src/ragdoll.c): weapons hit the ragdoll's capsules (pelvis, spine,
 * head, limbs) instead of one cylinder, and a dead character falls into a simulated ragdoll at the death anim's TAE
 * flag 12 (or its end). Movement: towards a destination the AI names (MoveToSomewhere, approaches, BackToHome) the
 * route follows the navmesh (src/nav.c); walking stops at ledges, root motion and knockback can carry a character off
 * one, and it falls under gravity (the proxy).
 * Each placement uses its own chr.bin variant (NpcParam + ThinkParam row): HP, defence, capsule, model masks
 * (#NN# meshes), animIdOffset (a01_ / a02_ anims tried first), think values. teamType 2 characters (bonfire dummy,
 * NPCs, Frampt) ignore the player until hit. */
#include <malloc.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include "hitch.h"  /* HM_TAG (make HEAPMAP=1 only) */
#include "combat_data.h"
#include "mem.h"
#include <string.h>
#include <unistd.h>
#include "enemy.h"
#include "chunk.h"
#include "shadow.h"
#include "cvar.h"
#include "lpass.h" /* logic pass breakdown (Burg plan B6) */
#include "progress.h"
#include "model.h"
#include "vu1.h"
#include "ai.h"
#include "lua0.h"  /* LHeld (enemy_block_ai) */
#include "esd.h"
#include "combat.h"
#include "collision.h"
#include "pxproxy.h"
#include "pack.h"
#include "mapstream.h"
#include "world.h"  /* world_yield_spill */
#include "drawgrp.h"
#include "render.h"
#include "ev_chr.h"
#include "npc.h"
#include "sound.h"
#include "speffect.h"
#include "ragdoll.h"
#include "nav.h"
#include "pickup.h"
#include "testscript.h"
#include "ticks.h"
#include "omit.h"
#include "tae.h"
#include "governor.h"
#include "rng.h"

/* the boot area's + every world block's (enemy_block_types, at boot). 20 ran full at block 2 of the 14-block world: the
 * Depths and Darkroot placed only characters an earlier block had (81 types, 2026-11-15); 96 ran full at block 16 of the
 * 24-block world: Anor Londo's blocks loaded 0-3 types each and placed almost no one (2026-11-23). ~101 B of bss each;
 * the real fix is types loaded with a block's lite set (TECH_DEBT world-46 (3)) */
#define MAX_TYPES 192
#define ACTIVE_DIST 45.0f   /* characters farther from the player than this are frozen (DSR: by draw group / distance) */
/* DSR runs and draws a character only while its MSB DrawGroups meet those of the collision part under the player
 * (dg.bin per block, src/drawgrp.c: dg_mask_shown). On top of that, at most ACTIVE_MAX update a frame, the nearest
 * (3D) first; the rest stay frozen where they are. ASSUMED budget cap (EE time ~0.6 ms per active character), TECH_DEBT
 * world-4. Burg entry of the world build, 2026-11-01 (tests/block_enemies.txt): draw groups leave up to 30 characters
 * active there (20-25 fps uncapped); at 16 every shot holds 30 fps (was 10 before draw groups) */
#ifndef ACTIVE_MAX
#define ACTIVE_MAX 16
#endif
/* at most this many drawn a frame, the nearest to the eye (~0.7 ms of EE each), of those in the view frustum and
 * shown by draw group; farther ones are not drawn. ASSUMED budget cap, TECH_DEBT world-4 */
#ifndef DRAW_MAX
#define DRAW_MAX 16
#endif
#define DRAW_DIST 40.0f
#define DRAW_FADE 8.0f      /* m before DRAW_DIST over which a character fades into the fog colour (vu1_skin_fade) */
#define CORPSE_TIME 12.0f   /* seconds a dead enemy stays (ragdoll); ASSUMED, DSR keeps it until the map reloads */
#define BLEND_DEFAULT 0.15f
/* Character types stream by distance: model data in RAM and its textures in VRAM while a placement is within
 * LOAD_DIST of the player, both freed beyond UNLOAD_DIST (chr.bin stays resident: ~40 KB per type). Only the types
 * near the player hold VRAM, so every world block's roster fits (TECH_DEBT world-4) */
#define LOAD_DIST 60.0f
#define UNLOAD_DIST 75.0f
/* RAM a type's model load leaves free (AGENTS.md: 1.5 MB in the heaviest spot): a type that would go below waits,
 * without a try, until RAM frees (a block or type unloading). At the Burg seam with two blocks' lite sets the loads
 * ran RAM down to 0.5 MB and failed every 2 s (model.bin OUT OF RAM, route_enemies.txt from the ISO, 2026-11-05).
 * A load counts twice the model: its model.bin buffer takes the heap when the arena has no room, beside the compact
 * copy (the Taurus Demon's load took RAM to 278 KB under the bridge, ISO 2026-11-06) */
#define STREAM_RAM_FLOOR (1536u << 10)
/* The characters' capsules are in each other's proxy casts (px_chars): each holds the proxy's keepDistance (0.05) off
 * the other, neither pushes the other. Live DSR, AllNoMove off (shelf enematk): the player running into idle hollow A
 * stopped at 0.8500 m and slid round it at 0.851-0.852, the hollow unmoved; hollow A's attacks 3000 / 3002, root motion
 * into the standing player, held at 0.850 for 14 frames, the player unmoved. Both proxies' recorded updates against the
 * other's capsule (enematk takes px/lk_a_s1, px/wi_fwd): havok/model.py to 0.1 mm, pxproxy.c to 0.005 mm of it */
int enemy_ai_all_off;
static int ai_only = -1;  /* chrai: with every logic off, this one's is on */
void enemy_ai_all(int on) { enemy_ai_all_off = !on, ai_only = -1; }
static int ai_home_n;  /* chrai's "away": frames until its home is ai_home again */
static V3 ai_home;
#ifndef ENEMY_TMP_GENTLE
#define ENEMY_TMP_GENTLE 1  /* arena_get: never clear drawn cells while the heap has room (0 = the old order) */
#endif
/* A placement the player cannot meet yet holds its type only within LAZY_LOAD_DIST: one an event keeps off (the Taurus
 * Demon before its trigger, a later-phase NPC, the Asylum's dead-or-alive pairs) or in a draw group the map does not
 * show now (another room / level of the block: drawgrp.c). Within LOAD_DIST every such placement had its model in RAM
 * and VRAM, and walking past them loaded / unloaded types that were never seen (Ame, 2026-11-08: "enemies are being
 * allocated when unnecessary and might cause churn"). 20 m (ASSUMED): a load takes 0.2-1.5 s from cdrom0:, so a type
 * is in before the player reaches it. */
#define LAZY_LOAD_DIST 20.0f
#define ANIM_LOD_DIST 15.0f  /* beyond this, a character's pose is resampled every other frame */
/* the frame governor's pose cut (governor.h, gov_level 0-3): the every-other-frame distance. The pose still updates
 * (half rate), so nothing freezes; ASSUMED steps (frame-time plan Task 9) */
static const float enemy_gov_pose_m[4] = {ANIM_LOD_DIST, 10.0f, 6.0f, 3.0f};
#define TEAM_NEUTRAL 2      /* NpcParam teamType of the bonfire dummy, NPCs and Frampt */

/* chr.bin v22 (tools/export_chr.py) */
typedef struct {
    char magic[4];
    unsigned version, anims, windows, variants, anim_off, win_off, root_off, var_off, hide_bits;
    int spine;          /* the first Spine bone, -1 none (no use) */
    unsigned bones;     /* skeleton bones (model.bin's count; parents come before their children) */
    unsigned rag_off, rag_n;     /* ragdoll bodies (RagBody, src/ragdoll.h) */
    float rag_reach, rag_top;    /* their bind-pose bounds around the root */
    unsigned lock_off, lock_n;   /* the lock-on points (ChrLock) */
    float lod_m[2];     /* camera distance up to which FLVER LOD0 / LOD1 are drawn, LOD2 beyond (enemy_draw) */
} ChrHdr;
_Static_assert(sizeof(ChrHdr) == 80, "export_chr.py chr.bin header");
/* a lock-on point: the model's dummy poly 220-227 (DSR's candidates, one per point: FUN_140810180), in a bone's
 * space */
typedef struct { short bone, id; float p[3]; } ChrLock;
_Static_assert(sizeof(ChrLock) == 16, "export_chr.py chr.bin lock point");
typedef struct {
    int npc, think, hp, logic, battle, anim_offset;
    unsigned show_bits;
    float radius, height, turn, def_phys, poise;
    float eye_dist, eye_ang_x, eye_ang_y, ear_dist, ear_cut, near_d, mid_d, far_d, out_d, sight_forget, sound_forget;
    int goal_action_caution, goal_id_caution, goal_action_find, goal_id_find;
    float call_range, call_min_dist;
    int team_type;
    float excel[AI_EXCEL_N];
    float def_el[3];          /* NpcParam def_mag / def_fire / def_thunder */
    float def_type_pct[3];    /* NpcParam def_slash / def_blow / def_thrust: % on def_phys against typed attacks */
    float nose_dist, ear_ang_x, ear_ang_y;  /* NpcThinkParam (read by the AI) */
    int skip_arrival_visible_check;
    float weight;             /* NpcParam weight (kg; no use: characters do not push each other, px_chars) */
    float lock_dist;          /* NpcParam lockDist (m): the lock-on's extra radius (combat.c) */
    int fx[8];                /* NpcParam spEffectID0-7: the effects it is born with (the area tier 7002, 91111 ...) */
    short resist[4];          /* poison, toxic, bleed, curse */
    float part_rate[10];      /* by damage part id (RagBody.part): 0 = 1, 1-6 partsDamageRate1-6, 7 weakPartsDamageRate,
                               * 8 / 9 partsDamageRate7 / 8 */
    int parts_type;           /* NpcParam partsDamageType: 0 = a hit in an attack's core is x1.125, the rates unused */
    int turn_anim[5];         /* EnemyTurnAnim (turn_step): MoveParam turnL, trunR, largeTurnL, largeTurnR, and 606 */
    float turn_thr;           /* deg: a turn anim past this angle (FUN_14039E0F0 5; 35 for NpcParam moveType 4) */
    unsigned char turn_keep;  /* +0x34 (moveType 4): a playing turn anim leaves the next turn's start allowed */
    unsigned char turn_wait;  /* +0x35 (isMoveAnimWait): a turn anim hands over to the plain turn 90 % through */
    unsigned char move_type;
    unsigned char chr_layer;  /* its proxy's Havok collision layer: 5 with NpcParam useRagdoll (the big creatures), else 2 */
    unsigned char undulate;   /* NpcParam isUnduration: the body leans to the ground's slope (ChrProxy+0x1F6 0, px_step)
                               * at most maxUndurationAng, this many degrees (30 for every such row); 0: no lean */
    unsigned char pad_v[3];
    float guard_cut[4], guard_stab, guard_angle;  /* NpcParam *GuardCutRate (%), staminaGuardDef, guardAngle (deg; 0: 90) */
    float stamina, stamina_regen;                 /* stamina, staminaRecoverBaseVel (per s) */
    unsigned char guard_res[4];                   /* poison / disease / blood / curseGuardResist (%) */
    short guard_level, flick_power, flick_cut, knock_cut;  /* guardLevel, defFlickPower, flickDamageCutRate (%), knockbackRate (%) */
    short lean[2][5];         /* rats and dogs (WalkAnim_Bird): the walk and the run loop by turn_mode; 0: the others */
} ChrVar;
_Static_assert(sizeof(ChrVar) == 444, "export_chr.py chr.bin variant record");
typedef struct { int id; float length; unsigned first_win, nwin, first_root, nroot; int first_y; float blend; } ChrAnim;
_Static_assert(sizeof(ChrAnim) == 32, "export_chr.py chr.bin anim record");
typedef struct {
    short type, bone_a, bone_b, dmg_level;
    int atk_param;
    float start, end, phys, radius, poise, a[3], b[3], phys_rate;
    int attr;                 /* AtkParam atkAttribute (chrstat.h ATK_*) */
    float el[3];              /* atkMag / atkFire / atkThun x their corrections */
    float stam;               /* AtkParam atkStam x atkStamCorrection: stamina a guard pays */
    int no_guard;             /* AtkParam disableGuard */
    int fx[5], category;      /* AtkParam spEffectId0-4: what a hit puts on; BehaviorParam category (SPC_*) */
    float knock, hit_stop;    /* AtkParam knockbackDist, hitStopTime */
    int repel;                /* AtkParam guardAtkRate. (F_GUARD: phys its guardRate, radius its guardBreakRate) */
} ChrWin;
_Static_assert(sizeof(ChrWin) == 120, "export_chr.py chr.bin window record");
#define W_ATTACK -1
#define W_TURN_SPEED -2  /* TAE 224: the turn speed (deg/s, in phys) while it lasts (export_chr.py) */
#define W_EFFECT -3      /* the SpEffect in atk_param is on the character while it lasts */
#define W_EFFECT_ONCE -4 /* ... is put on it as the window begins */
#define W_ATTACK_MORE -6 /* another hit shape (AtkParam hit1-3) of the W_ATTACK before it: one attack, one hit each */
#define W_KNOCK -5       /* TAE 226: the % (in phys) of a push that a reaction lets through */
#define F_GUARD 3
#define F_PARRY 5
#define F_NO_TURN 7
#define F_INVINCIBLE 8
#define F_STEP_A 11      /* 11 / 79 -> ctx+0x19C bit1: f118 (steps) answers inside them */
#define F_RAGDOLL 12     /* the ragdoll takes over (ASSUMED, export_chr.py FLAGS) */
#define F_AI_COMBO 23    /* the AI's next attack of a combo is taken from here (IsEnableComboAttack) */
#define F_SUPER_ARMOR 24
#define EV_MSG_HOLD 0.1f   /* s a TAE event message stays visible to EMEVD 4[08] (ASSUMED, enemy_entity_msg) */
#define W_EVENT_MSG 10000  /* window type 10000 + id: a TAE 231 event message (export_chr.py EVENT_MSG) */
#define F_NO_GRAVITY 27  /* IGNORE_GRAVITY (export_player.py FLAG_IGNORE_GRAVITY): root motion sets the height */
#define F_STAGGERED 41   /* off balance: hits do x1.4 (combat.c) */
#define F_CORE 42        /* the attack's core: its hits x1.125 (FUN_1402d9660 p10, as the player's: combat.c core_on) */
#define F_MOVE 78        /* an order to move ends the action (ctx+0xA0 bit5) */
#define F_STEP_B 79
#define F_COMBO 86       /* -> ctx+0x19C bit4: f120 (next attack of a combo) answers inside it */

typedef struct {
    char name[8];
    const char *dir;  /* pack directory under PACK_ROOT: CHR_DIR, or a world block's "<block>/" (its own variants) */
    unsigned chr_size;
    unsigned chr_hash;   /* FNV-1a of the whole chr.bin: same-name types of two blocks with equal files are one */
    unsigned model_raw;  /* model.bin's decoded size (stream_types: room for it before its load starts) */
    /* chr.bin in two parts: h + vars (the header and the variants, ~0.3-2 KB) stay resident from boot in `head`;
     * the anims, windows, root motion and ragdoll bodies (~95 % of the file, ~25 KB a type) are only read while
     * the type's model is loaded, so the whole file streams in with it (`tail`, NULL while unloaded: anims, wins,
     * root and rag NULL then). Resident before: 447 KB for the 20 types of the Burg boot. */
    const ChrHdr *h;
    const ChrVar *vars;
    void *tail;
    const ChrAnim *anims;
    const ChrWin *wins;
    const float (*root)[3];
    const float *root_y;  /* root heights of the anims with first_y >= 0 (IGNORE_GRAVITY jumps) */
    Model *model;   /* NULL while the type is unloaded */
    int loaded;     /* model data in RAM (types load / unload by the player's distance to their placements) */
    float near_d;   /* player's distance to the nearest placement of this type (last frame) */
    int drawable;   /* the model has triangles (c1000, the bonfire dummy, has none) */
    unsigned retry; /* enemy_update frame before which a failed load is not tried again (each try waits on the IOP) */
    float walk_speed[3], run_speed[3];  /* by guard_loco */
    const RagBody *rag;  /* hkx ragdoll bodies (hit capsules, death ragdoll); NULL none (c1000) */
    int nrag;
    const ChrLock *locks;  /* the lock-on points (resident, after the variants); nlock 0: none in the model */
    int nlock;
    /* WORLD_CHR_LITE (world_i.h): types made when a block turns on (enemy_block_types_lite) */
    short refs;              /* on blocks placing it (counted once per block) */
    unsigned char stub;      /* name + pack only: its chr.bin head is still to be read (head_poll); never placed */
    unsigned char dead;      /* a free slot (its last block let it go) */
    unsigned char doomed;    /* refs went to 0 while its model was in or loading: freed once it is out */
    unsigned char keep;      /* made at boot (the boot area's): never freed */
    void *alias;             /* a merged stub: the twin (ChrType *) its block places; no head of its own */
} ChrType;

#define MIX_MAX 6    /* anims that move an enemy at once: the newest and those that fade (DSR's pool had 8 once: a rat in a corner) */
typedef struct {
    ChrType *ct;
    const ChrVar *var;
    AiThink think;
    int npc, thinkid, entity, index;
    V3 pos, home;
    float yaw, home_yaw;
    /* pose / from: for types of <= MAX_BONES bones a pose_pool slot (pose_slot, 1-based; NULL / 0 while it has none:
     * not updated, not drawn), else the slot's big_pose block (place()) */
    BoneLocal *pose, *from;
    int pose_slot;
    int posed;             /* pose holds a pose sampled from its type's current model (POSE_FILL) */
    float lpt[COMBAT_LOCK_PTS][3];  /* lock_points of enemy_update call lpt_at - 1 (0: none yet) */
    int lpt_n;
    unsigned lpt_at;
    unsigned pose_serial;  /* new value (pose_gen) at every write of pose: keys its world matrices in wcache */
    Omit om;               /* update omission level (src/omit.c, CHR_OMIT) */
    float blend, blend_time;
    /* action anim (attacks, steps, damage, death) started by the ESD; -1 = none (locomotion / idle) */
    int act, act_slot, act_layer, act_info;
    float act_t, act_prev_t;
    TaeTrack act_ev;      /* its events in this frame */
    int act_loop;
    unsigned act_serial;
    int hit_player;     /* its attack has hit the player since its last think */
    int test_req;       /* test scripts (chrreq): the request its AI makes + 1, -1 none but logged, 0 no script's */
    unsigned test_act;  /* test scripts (chract): act_serial + 1 of the action a script started (it faces the player) */
    float pitch;        /* the lean to the ground (an undulating character, px_step): about its right axis, nose up > 0 */
    V3 pos0;            /* last frame's spot and yaw (attack_sweeps: the 60 Hz test half way through a 30 Hz frame) */
    float yaw0;
    /* locomotion */
    int loco_enabled, loco_anim;
    float loco_t;
    int walking;        /* its locomotion moved it on the last frame */
    float act_step[2];  /* its action's root motion in the last 60 Hz frame (model x, z), and the frame + 1 of it */
    unsigned act_frame;
    unsigned updates;   /* its own updates so far: what "the last frame" is to one that far away is not updated on each (omit_step) */
    int no_turn;        /* the action a walk cut this frame does not let it turn */
    int ordered;        /* frames it has been told to walk, without a break */
    unsigned cut;       /* act_serial + 1 of the action walking takes over from on this frame, 0 none */
    unsigned lift_over; /* act_serial of an asked-for guard raise over a turn anim: the AI never sees it end */
    unsigned lift_own;  /* act_serial of a guard moved without the AI's asking (lowered): no action to it */
    unsigned turn_over; /* the frame after its turn anim's last */
    int act_twice;      /* the action that moved it was a guard raised or lowered, which DSR plays on two layers */
    int mixes;          /* it has acted once: from then on its walks, turns and stops are blended (mix) */
    int stood;          /* it stood on the last frame: a turn anim may start */
    int nmix;
    unsigned mix_frame; /* the frame after the last that the blend moved it */
    struct { int info, loop; float t, age, blend, w, step[2]; } mix[MIX_MAX];  /* the newest first */
    Ai ai;
    AiFrame frame;
    EsdCtx esd;
    CombatChr cc;
    int hits_seen, damaged, registered, hostile;
    int fire;                 /* the bonfire the floor part at fire_at names (fires_update), 0 none */
    float fire_at[3];
    float dmg_latch;  /* a hit stays visible to the ESD (f206 / f236) until group 0 reacts or this runs out */
    int dmg_state0;
    int req;  /* the AI's request this frame (ctx+0x528 in the exe): attack / step / combo / guard anim, -1 none */
    int stamina, no_regen;    /* what its guard pays from; c1_110: none comes back */
    float stamina_part;       /* the part of a point that came back */
    int guard_loco;           /* c1_115: it stands and walks with its guard up (1; 2 its second guard), 0 not */
    int blow, guard_class;    /* f202, f237 of the ESD's next step: what its blow or its guard met (99999 nothing) */
    float dead_t;
    int block;  /* world block (src/world.c) of the placement: 0 the boot area */
    int dg;     /* its MSB DrawGroups: piece-mask index in the block's dg.bin (drawgrp.c), -1 always shown */
    EvChr *ev;  /* what events set for its entity id (ev_chr.c), NULL none */
    int ev_team, ev_sp, ev_rot, ev_replan, ev_reset, ev_force;  /* ev's values / serials last applied */
    int sp_on;  /* in an event's special wait (2004[09]): its idle anim loops, no AI */
    int thrown;      /* playing its side of the player's backstab / riposte (ThrowParam defAnimId): no AI / ESD */
    int awarded;  /* this death's souls / humanity points given (or none due: killed before, 2004[04] arg 2 = 0) */
    unsigned char rec[ENEMY_REC];  /* its enemies.bin record and seed index: enemy_respawn places it again from them */
    int seed_i;
    /* physics: its character proxy (enemy_px[index], px_step) */
    float vy, fall_y0;  /* the proxy's vertical speed; airborne: the height it left the ground at */
    int air;            /* the proxy's last sweep found no ground */
    float pw[3];        /* this frame's desired displacement (move_by, the root motion's height), px_step's input */
    unsigned char px_live;  /* enemy_px[index] follows it (0: seat it afresh where it stands) */
    unsigned char px_ng;    /* the last frame's TAE IGNORE_GRAVITY (flag 27): this frame's +0x1F2 (as the player's) */
    /* the turn-in-place anim (turn_step): its anim id (-1 none), slot, chr.bin info + 1, time, and share */
    int turn_id, turn_slot, turn_info;
    float turn_t, turn_share;
    float share, share_last;  /* what it makes of its root motion on this frame; the share of the turn anim of the last one (else 1) */
    unsigned char turn_mode;  /* EnemyTurnAnim +0x2C: the plain turn's remainder x1.25 (1 / 2) or x1.75 (3 / 4) */
    int loco_info;            /* chr.bin info + 1 of the locomotion anim (its TAE 224 turn speed) */
    float loco_since;         /* s the locomotion anim has played (WalkAnim +0x1B8: the 606 large turn past 0.5) */
    int ev_msg;         /* the last TAE event message its action sent (EMEVD 4[08]), held EV_MSG_HOLD s */
    float ev_msg_t;
    Ragdoll *rag;       /* from rag_pool while its ragdoll is simulated, NULL otherwise */
    int rag_done;       /* the ragdoll ran (the pose is its last, kept) */
    /* navmesh route (src/nav.c): next corner towards where the AI's destination was when the way was planned (nav_route) */
    NavWay way;
    float nav_dest[3], nav_t, nav_hold;  /* (s until it plans again at the end of a way that fell short, until any new plan) */
    int nav_ok, nav_near, nav_late, nav_blk;  /* (nav_blk: the block whose navmesh it stands on, the last one while on none) */
    /* wall check (wall_check): where it stood after the last frame it was updated, and the moves of this frame */
    V3 wc_pos, wc_mesh;  /* ... and where it last stood on its block's navmesh */
    int wc_ok, wc_mesh_ok, wc_off;
    V3 leash;         /* ENEMY_WALLS: where it last stood on its navmesh (leash_ok) */
    int leash_ok;
    int stuck;        /* LOGIC_SPREAD: frames in a row its walk got nowhere (a wall it cannot pass) */
    float stuck_t;    /* > 0: standing that long before it tries again */
    unsigned wc_moves;
} Enemy;

static ChrType types[MAX_TYPES];
static void chr_attach(ChrType *t, void *cb);
static void pose_put(Enemy *e);
static void pose_fill(Enemy *e);
static int chr_same(const ChrType *t, const void *cb, unsigned size);
static int ntypes;
static Enemy enemies[MAX_ENEMIES];
static PxProxy enemy_px[MAX_ENEMIES];  /* each character's proxy (~0.5 KB) */
/* the characters' capsules every proxy update sees (px_chars): enemies[i] at [i] (r 0: not in the world), the player
 * at [nenemies], all where they stood at the end of the last frame (LIVE 2026-12-24: hollow A's proxy saw the player
 * there; c2500 on the Burg stairs saw every other enemy there, its 523 updates exact against the model with the
 * last-frame places, up to 6.8 cm off with this frame's) */
static PxChar px_list[MAX_ENEMIES + 1];
static V3 px_player_prev;
static int px_player_ok;
/* the big creatures' ragdoll bodies every proxy update sees (px_bodies, px_bones_build): posed as they stood at the
 * end of the last frame, as the model matched DSR (enematk takes/px/bw3460) */
#define PX_BONES_MAX 96
static PxBody px_bones[2][PX_BONES_MAX];
static int px_bones_who[2][PX_BONES_MAX], npx_bones[2], px_bones_cur;
static void px_bones_build(V3 ppos, float dt);

/* World bone matrices of posed enemies (mdl_world), kept while pose, pos and yaw stay the same, so the hurtbox tests,
 * the attack sweeps, the ragdoll start and the draw chain each pose once. A few enemies fight at once: WCACHE slots,
 * least recently used replaced (a miss only builds the matrices again). 3 KB a slot. */
#define WCACHE 8
#define WCACHE_BIG 1  /* slots for models of more than MAX_BONES bones (char-7 bone windows), 12 KB each */
static struct {
    const Enemy *e;
    const Model *model;
    unsigned serial, used;
    V3 pos;
    float yaw, pitch;
    float (*m)[12];  /* wc_small (models of <= MAX_BONES bones) or, for the WCACHE_BIG last slots, wc_big */
} wcache[WCACHE + WCACHE_BIG];
static float wc_small[WCACHE][MAX_BONES][12], wc_big[WCACHE_BIG][MDL_MAX_BONES][12];
static unsigned pose_gen, wcache_clock;

static void pose_changed(Enemy *e) { e->pose_serial = ++pose_gen; }
static unsigned pose_bytes(const Enemy *e) { return e->ct->h->bones * sizeof(BoneLocal); }
/* Poses of the characters near the player (type loaded, within POSE_GET m or event always-on), taken when they come
 * within POSE_GET and given back beyond POSE_PUT, when their type unloads or the slot is placed again. Each Enemy held
 * its own pair before: 3.5 KB of a 4.8 KB slot in bss (229 KB at MAX_ENEMIES 64), though only the ACTIVE_MAX nearest
 * update and the DRAW_MAX nearest within DRAW_DIST draw. POSE_GET covers ACTIVE_DIST and DRAW_DIST. With every slot
 * taken, the farthest holder beyond POSE_GET gives its slot to a nearer character; one with none stays frozen and
 * undrawn, as a placement of an unloaded type (logged with the peak). make DEFS=-DPOSE_SLOTS=MAX_ENEMIES = one each. */
#ifndef POSE_SLOTS
#define POSE_SLOTS 40
#endif
#define POSE_GET 50.0f
#define POSE_PUT 55.0f
#define POSE_TAKES 4  /* slots handed out a frame (each samples a pose): a warp into 30 characters spreads */
static BoneLocal pose_pool[POSE_SLOTS][2][MAX_BONES];
static void *pose_owner[POSE_SLOTS];
static int pose_used, pose_peak;
static unsigned pose_short;  /* frames a character within POSE_GET found no slot */
static BoneLocal *big_pose[MAX_ENEMIES];  /* poses of slots placed with a type of more than MAX_BONES bones */
/* POSE_FILL (default on; make DEFS=-DPOSE_FILL=0 = the old way): a big type's pose block (char-7, above MAX_BONES
 * bones) was sampled only by place() when the type was already loaded. Placed first and streamed in later (the usual
 * order: placements come by distance, types load by placements), the block kept whatever the heap held (malloc, or the
 * last type of that slot) until update_one posed it, and a character out of the ACTIVE_MAX nearest or beyond
 * ACTIVE_DIST is drawn (DRAW_DIST) without an update: c2550 / c3491 at 25-40 m skinned from garbage drew the
 * half-screen beige / black triangles at the Burg's second bonfire (ISO, about 1 run in 3; 2026-11-20). Now
 * pose_manage samples it once the type is in (pose_fill, as pose_take does for a pose_pool slot), a slot with no anim
 * to sample takes the reference pose instead of zeros, and enemy_draw skips a character not posed yet. */
#ifndef POSE_FILL
#define POSE_FILL 1
#endif
static unsigned big_cap[MAX_ENEMIES];

/* An undulating character's lean (FUN_1402BB840: the proxy's matrix RotX(pitch) RotY(yaw) when +0x1F6 is 0): the n
 * world matrices w turned by pitch about the right axis through `pivot` (its feet), the forward (sin yaw, 0, cos yaw)
 * toward up */
static void lean(float pitch, V3 pivot, float yaw, float (*w)[12], int n)
{
    if (pitch == 0)
        return;
    const float ax = -cosf(yaw), az = sinf(yaw), c = cosf(pitch), s = sinf(pitch), t = 1 - c;
    const float R[3][3] = {{t * ax * ax + c, -s * az, t * ax * az}, {s * az, c, -s * ax}, {t * ax * az, s * ax, t * az * az + c}};
    for (int b = 0; b < n; b++) {
        float o[12];
        for (int i = 0; i < 3; i++)
            for (int j = 0; j < 3; j++)
                o[i * 3 + j] = R[i][0] * w[b][j] + R[i][1] * w[b][3 + j] + R[i][2] * w[b][6 + j];
        const float d[3] = {w[b][9] - pivot.x, w[b][10] - pivot.y, w[b][11] - pivot.z};
        o[9] = pivot.x + R[0][0] * d[0] + R[0][1] * d[1] + R[0][2] * d[2];
        o[10] = pivot.y + R[1][0] * d[0] + R[1][1] * d[1] + R[1][2] * d[2];
        o[11] = pivot.z + R[2][0] * d[0] + R[2][1] * d[1] + R[2][2] * d[2];
        memcpy(w[b], o, sizeof o);
    }
}

/* e's world matrices for its current pose: from wcache, else built there when `build` (NULL when not) */
static const float (*enemy_world(const Enemy *e, int build))[12]
{
    const Model *m = e->ct->model;
    int big = m && mdl_bones(m) > MAX_BONES, lru = big ? WCACHE : 0;
    for (int k = 0; k < WCACHE + WCACHE_BIG; k++) {
        if (wcache[k].e == e && wcache[k].model == m && wcache[k].serial == e->pose_serial &&
            wcache[k].pos.x == e->pos.x && wcache[k].pos.y == e->pos.y && wcache[k].pos.z == e->pos.z &&
            wcache[k].yaw == e->yaw && wcache[k].pitch == e->pitch) {
            wcache[k].used = ++wcache_clock;
            return (const float (*)[12])wcache[k].m;
        }
        if ((k >= WCACHE) == big && wcache[k].used < wcache[lru].used)
            lru = k;
    }
    if (!build)
        return NULL;
    wcache[lru].m = big ? wc_big[lru - WCACHE] : wc_small[lru];
    wcache[lru].e = e, wcache[lru].model = m, wcache[lru].serial = e->pose_serial;
    wcache[lru].pos = e->pos, wcache[lru].yaw = e->yaw, wcache[lru].pitch = e->pitch, wcache[lru].used = ++wcache_clock;
    mdl_world(m, e->pose, e->pos, e->yaw, wcache[lru].m);
    if (!e->rag)
        lean(e->pitch, e->pos, e->yaw, wcache[lru].m, mdl_bones(m));
    return (const float (*)[12])wcache[lru].m;
}
static int nenemies;
/* world blocks' placements (enemies.bin records, ENEMY_REC B), kept from boot; placed while the block is on */
static unsigned char *blk_rec[ENEMY_BLOCKS];
static int blk_n[ENEMY_BLOCKS];
/* ENEMY_KEEP_DEAD: placements the player killed, per block and enemies.bin index. A
 * block that turns off and on again placed every one of them alive (a fresh AI, its type loaded again for a body
 * nobody had left). DSR keeps a killed enemy dead until a bonfire rest or the player's death (enemy_respawn clears
 * this), wherever the player walked meanwhile. */
static unsigned blk_dead[ENEMY_BLOCKS][(MAX_ENEMIES + 31) / 32];
/* ENEMY_NEAR_PLACE (default on; 0 = every placement of a block when it turns on): a block's characters are placed
 * (an Enemy slot: AI, ESD, combat body) only while their placement is within PLACE_DIST of the player, at most
 * PLACE_PER_FRAME a frame, the nearest first, and taken out again beyond UNPLACE_DIST (Ame, 2026-11-15: "only load
 * enemies when nearby"; a block turning on placed its 30 characters, their poses and type loads in one frame). One
 * taken out keeps what DSR keeps while its map is loaded: dead (blk_dead, cleared by a rest / death: enemy_respawn) and
 * its HP (blk_hp); event state lives in its EvChr record (off, dead: bosses and unique characters stay dead through
 * their EMEVD flags) and applies whenever it is placed again. Events asking about an unplaced character get its
 * record's answer (enemy_entity), or pull it in (damage). PLACE_DIST covers LOAD_DIST: a type loads by placements. */
#ifndef ENEMY_NEAR_PLACE
#define ENEMY_NEAR_PLACE 1
#endif
#define PLACE_DIST 70.0f
#define UNPLACE_DIST 90.0f
#define PLACE_PER_FRAME 4
static short blk_slot[ENEMY_BLOCKS][MAX_ENEMIES];  /* slot of each kept placement while placed, -1 not */
static short blk_hp[ENEMY_BLOCKS][MAX_ENEMIES];    /* HP left when taken out hurt, 0 = full */
static unsigned char blk_on[ENEMY_BLOCKS];
#define EV_FREE 0x80      /* ev_off: a slot of a block that turned off (reused by the next enemy_block_add) */
#define ENT_FREE (-0x7fffffff)
static unsigned char ev_off[MAX_ENEMIES];  /* EMEVD (src/event.c): bit 0 disabled (Change Character Enable State),
                                            * bit 1 backread removed (Set Character Backread State); off if either */
static EsdProgram esd_prog;
static int esd_ok;
int enemy_active, enemy_drawn;
static int hits_on_player;
static unsigned frame;  /* enemy_update calls (anim LOD parity) */
/* Ragdolls simulated at once (~3 KB each; ~0.3 ms of EE each while moving, ASSUMED budget): a death beyond this takes
 * the slot of the oldest one, which keeps its last pose */
#define RAG_POOL 4
static Ragdoll rag_pool[RAG_POOL];
static Enemy *rag_owner[RAG_POOL];
#define NAV_MOVED 2.0f       /* m its destination moves before the way is planned anew (nav_route) */
#define NAV_HOLD 0.3f        /* s between two plans */
#define BIRD_AHEAD (87 * (PI / 180))  /* rats and dogs: a way this far off the body is ahead, past 93 deg behind (WalkAnim_Bird) */
#define NAV_AGAIN 1.5f       /* s before it plans again at the end of a way that did not reach its goal */
#define STUCK_FRAMES 10      /* LOGIC_SPREAD: walks in a row that got nowhere before it stands (update_one) */
#define STUCK_HOLD 1.0f      /* s it stands then */
#define NAV_SEARCH_MAX 1     /* route searches per frame, all characters (up to 3.1 ms each: PCSX2, the Burg) */
#define FALL_KILL_Y (-250.0f)  /* as the player (collision-4) */

/* ---- data ---- */

static const ChrAnim *anim_info(const ChrType *t, int id)
{
    for (unsigned i = 0; t->anims && i < t->h->anims; i++)
        if (t->anims[i].id == id)
            return &t->anims[i];
    return NULL;
}

/* The locomotion anims with c1_115's guard: none, its first, its second (walk: + 0 ahead, 1 back, 2 / 3 sideways). Live DSR, a
 * hollow with a shield: 0 -> 9900, 200-203 -> 9100-9103, 500 -> 9200. The second has no run of its own: it walks */
static const struct { short stand, walk, run; } loco_family[3] = {{0, 200, 500}, {9900, 9100, 9200}, {9310, 9300, 9300}};

/* Root-motion speed of a looping anim (m/s), from its first and last sample */
static float loop_speed(const ChrType *t, int id)
{
    const ChrAnim *a = anim_info(t, id);
    if (!a || a->nroot < 2 || a->length <= 0)
        return 0;
    const float *r0 = t->root[a->first_root], *r1 = t->root[a->first_root + a->nroot - 1];
    return sqrtf((r1[0] - r0[0]) * (r1[0] - r0[0]) + (r1[1] - r0[1]) * (r1[1] - r0[1])) / ((a->nroot - 1) / 30.0f);
}

/* Temporary model.bin buffers of types streamed in after boot come from the near-cell arena (mapstream_alloc drops
 * the farthest cells): in the heap each load left a hole of the blob's size below the type's kept data, and cycling
 * two world blocks' 18 types shredded it (OUT OF RAM with 3 MB free, 2026-11-01) */
static const Player *last_player;
static void *arena_get(unsigned n)
{
    static const float none[3];
    void *p = NULL;
    /* ENEMY_TMP_GENTLE (default on; 0 = the old order): the arena only where it holds nothing the player sees, else
     * the heap while it keeps STREAM_RAM_FLOOR over the temporary (job_begin waits for that much), and only then
     * the arena at any cost. The Taurus's 1.4 MB temporary cleared 1.4 MB of drawn cells around the player, near
     * level and floor included, and untextured horizon stood in at 0 m (Ame's report 2026-11-17 21:31, t 264.2
     * "random deloading": "alloc 1394 KB ok, 1378 KB of cells dropped") */
    if (ENEMY_TMP_GENTLE && !(p = mapstream_alloc_gentle(n)) && enemy_ram_free() >= n + STREAM_RAM_FLOOR)
        p = memalign(128, n);
    if (!p)
        p = mapstream_alloc(n, last_player ? &last_player->pos.x : none);
    if (!p && !(p = memalign(128, n)) && mapstream_heap_release(n))  /* the cells in it are all being drawn: the heap */
        p = memalign(128, n);  /* after the pages the streamer borrowed from it went back */
    if (!p)
        world_yield_spill(n);  /* a fourth block's lite set in the item pages: it goes until the retry (world-50) */
    return p;
}
static void arena_put(void *p, unsigned n)
{
    if (mapstream_owns(p))
        mapstream_free(p, n);
    else
        free(p);
}

/* the loaded type that draws with t's VRAM textures (a same-name twin of another block shares them), or NULL */
static const ChrType *tex_holder(const ChrType *t)
{
    for (int i = 0; i < ntypes; i++)
        if (&types[i] != t && types[i].loaded && !strncmp(types[i].name, t->name, 8))
            return &types[i];
    return NULL;
}

static void unload_model(ChrType *t)
{
    if (!t->model)
        return;
    t->loaded = 0;
    if (!tex_holder(t)) {  /* (its kept texture set goes with its last model: mdl_free) */
        char m[6] = {0};
        snd_chr_unload(memcpy(m, t->name, 5));  /* its sound bank (src/sound.c) */
    }
    mdl_free(t->model);
    t->model = NULL;
    free(t->tail);
    chr_attach(t, NULL);
    for (int i = 0; i < nenemies; i++)  /* their anim indices point into what went: type_streamed_in finds them again */
        if (enemies[i].ct == t)
            enemies[i].act_slot = -1, enemies[i].act_info = 0, enemies[i].posed = 0, pose_put(&enemies[i]),
                tae_swap(&enemies[i].act_ev, (TaeList){0});
}


/* A type's model from its built model (mdl_load_begin + mdl_load_step on mb: size bytes in a buffer of alloc from
 * the arena or the heap, freed here): its textures kept in RAM (or a loaded twin's set), compact copy, sound bank.
 * The textures go into VRAM only while drawn (model.c mdl_tex_keep): a type no longer waits for room in GSO_CHR's
 * row to load (before, a type whose textures did not fit was refused and tried again 2 s later, not placed meanwhile:
 * 54-106 refusals on the Burg wall route) */
static int model_from(ChrType *t, GSGLOBAL *gs, Model *m, void *mb, unsigned size, unsigned alloc, int in_arena)
{
#define FREE_MB() (in_arena ? arena_put(mb, alloc) : free(mb))
    if (!m) {
        FREE_MB();
        printf("enemy: %s: model.bin did not load\n", t->name);
        return 0;
    }
    const ChrType *twin = tex_holder(t);  /* the same character from another world block's packs: same textures */
    if (twin) {
        mdl_tex_keep_share(m, twin->model);
    } else if (!mdl_tex_keep(m, gs, t->name)) {
        printf("enemy: %.5s: no RAM to keep its textures, RAM free %uK\n", t->name, enemy_ram_free() >> 10);
        mdl_free(m), FREE_MB();
        return 0;
    }
    t->drawable = ((const unsigned *)mb)[3] > 0;  /* model.bin header: tris */
    if (!mdl_compact(m, size) && !(mapstream_heap_release(size / 2) && mdl_compact(m, size))) {
        printf("enemy: %.5s: no RAM to keep the model, RAM free %uK\n", t->name, enemy_ram_free() >> 10);
        mdl_free(m), FREE_MB();
        return 0;
    }
    FREE_MB();
    t->model = m;
    t->loaded = 1;
    char sm[6] = {0};
    snd_chr_load(memcpy(sm, t->name, 5));  /* its sound bank into SPU2 RAM (src/sound.c) */
    return 1;
#undef FREE_MB
}

static void model_path(char *path, unsigned cap, const ChrType *t)
{
    snprintf(path, cap, PACK_ROOT "%s%.8s.pak", t->dir, t->name);
}

/* A model.bin loads in the background (pack_job_*), one type at a time: from cdrom0: the synchronous
 * open + load took 0.2-1.3 s per type, each a frame stall (33 loads, 10.5 s of stalls in one tests/world_cross.txt
 * run from the ISO, 2026-11-03) */
static GSGLOBAL *gsg;  /* enemy_init's GS context */
static PackJob job;
static ChrType *job_t;  /* the type job loads, NULL when idle */
static void type_streamed_in(ChrType *t);
static Model *job_m;    /* its model while mdl_load_step builds the skin batches */
static void *job_chr;   /* its chr.bin (the job's first entry), handed to the type with the model; NULL before */
/* EE ticks per frame for building a streamed type's VU1 skin batches: in one frame mdl_load took up to 28 ms
 * (c2750), the smoke's worst frame 83.6 ms with the decode (2026-11-04) */
/* LOGIC_SPREAD: 1.5 ms (Burg plan B6: the 4 ms steps were the logic pass's spikes on every type load) */
#define SETUP_TICKS (3 * 294912u / 2)
static int job_arena;
static void *heap_get(unsigned n)
{
    void *p = memalign(128, n);
    return p || !mapstream_heap_release(n) ? p : memalign(128, n);
}
static void heap_put(void *p, unsigned n) { (void)n; free(p); }

static void job_begin(ChrType *t)
{
    /* the load's heap room back from the streamer first; a page holding drawn cells drains over a few frames
     * (mapstream.c x_release), so the load waits for it: started at once the Taurus Demon's load took RAM to 1.21 MB
     * with 0.8 MB still lent (ISO 2026-11-08) */
    unsigned need = STREAM_RAM_FLOOR + 2 * t->model_raw, hf = enemy_ram_free();
    if (hf < need && mapstream_stats.lent_kb) {
        mapstream_heap_release(need - hf);
        if ((hf = enemy_ram_free()) < need && mapstream_stats.lent_kb) {
            t->retry = frame + 5;
            return;
        }
    }
    char path[64];
    model_path(path, sizeof path, t);
    /* chr.bin first (small, kept in the heap with the type), then model.bin from the same pack (job_poll) */
    job_arena = 0, job_chr = NULL;
    pack_job_start(&job, path, "chr.bin", heap_get, heap_put);
    job_t = t;
}

/* 1 when the job finished this frame with t's model loaded, -1 failed, 0 otherwise. A frame does one part: a read /
 * decode step (pack.c, PACK_JOB_DECODE_MS), SETUP_TICKS of skin batches, or the rest of the set-up (textures, compact
 * copy, sound bank: ~2-5 ms) */
static int job_poll(void)
{
    if (!job_t)
        return 0;
    ChrType *t = job_t;
    if (!job_chr) {  /* stage 1: chr.bin */
        int r = pack_job_step(&job);
        if (!r)
            return 0;
        if (r > 0 && !chr_same(t, job.out, job.raw)) {
            job.put(job.out, job.alloc);
            printf("enemy: %s: chr.bin changed since boot\n", t->name);
            r = -1;
        }
        if (r > 0 && t->near_d > UNLOAD_DIST) {  /* walked away meanwhile */
            job.put(job.out, job.alloc);
            job_t = NULL;
            return 0;
        }
        if (r < 0) {
            job_t = NULL;
            t->near_d = 1e9f, t->retry = frame + 60;
            return -1;
        }
        job_chr = job.out;
        char path[64];
        model_path(path, sizeof path, t);
        job_arena = mapstream_ready();
        pack_job_start(&job, path, "model.bin", job_arena ? arena_get : heap_get, job_arena ? arena_put : heap_put);
        return 0;
    }
    if (!job_m) {
        int r = pack_job_step(&job);
        if (!r)
            return 0;
        if (r > 0 && t->near_d > UNLOAD_DIST) {  /* walked away meanwhile */
            job.put(job.out, job.alloc);
            free(job_chr), job_chr = NULL;
            job_t = NULL;
            return 0;
        }
        if (r > 0 && (job_m = mdl_load_begin(job.out)))
            return 0;
        if (r > 0) {
            job.put(job.out, job.alloc);
            printf("enemy: %s: model.bin did not load\n", t->name);
        }
        free(job_chr), job_chr = NULL;
        job_t = NULL;
        t->near_d = 1e9f, t->retry = frame + 60;  /* out of RAM: again in 2 s, not every frame */
        return -1;
    }
    if (!mdl_load_step(job_m, SETUP_TICKS))
        return 0;
    unsigned c0 = ticks();
    Model *m = job_m;
    void *cb = job_chr;
    job_t = NULL, job_m = NULL, job_chr = NULL;
    if (model_from(t, gsg, m, job.out, job.raw, job.alloc, job_arena)) {
        chr_attach(t, cb);
        type_streamed_in(t);
        printf("enemy: %.5s loaded, RAM free %uK, VRAM free %d, set-up %u ms\n", t->name, enemy_ram_free() >> 10,
               r_vram_avail(gsg), (ticks() - c0) / 294912);
        return 1;
    }
    free(cb);
    t->near_d = 1e9f, t->retry = frame + 60;
    return -1;
}

static unsigned fnv1a(const void *p, unsigned n)
{
    const unsigned char *b = p;
    unsigned h = 2166136261u;
    while (n--)
        h = (h ^ *b++) * 16777619u;
    return h;
}

/* t's chr.bin tail from the whole file cb (the copy streamed in with the model): anims, windows, root motion, ragdoll
 * bodies; NULL detaches them */
static void chr_attach(ChrType *t, void *cb)
{
    const ChrHdr *h = t->h;
    t->tail = cb;
    t->anims = cb ? (const ChrAnim *)((const char *)cb + h->anim_off) : NULL;
    t->wins = cb ? (const ChrWin *)((const char *)cb + h->win_off) : NULL;
    t->root = cb ? (const float (*)[3])((const char *)cb + h->root_off) : NULL;
    t->rag = cb && h->rag_n ? (const RagBody *)((const char *)cb + h->rag_off) : NULL;
    t->root_y = cb ? (const float *)((const char *)cb + h->rag_off + h->rag_n * sizeof(RagBody)) : NULL;
}

/* the chr.bin a type job read is the one load_type saw (the pack did not change under it) */
static int chr_same(const ChrType *t, const void *cb, unsigned size)
{
    return cb && size == t->chr_size && fnv1a(cb, size) == t->chr_hash;
}

/* t's resident chr.bin part (header + variants) and walk / run speeds from the whole file cb (the caller frees cb);
 * 0: a bad file or no RAM */
static int type_head(ChrType *t, void *cb, unsigned csize, unsigned hash)
{
    const ChrHdr *h = cb;
    if (!h || csize < sizeof *h || memcmp(h->magic, "DSRC", 4) || h->version != 23 || h->bones > MDL_MAX_BONES ||
        !h->variants || h->var_off + h->variants * sizeof(ChrVar) > csize || h->lock_n > COMBAT_LOCK_PTS ||
        h->lock_off + h->lock_n * sizeof(ChrLock) > csize) {
        printf("enemy: %.8s: bad chr.bin\n", t->name);
        return 0;
    }
    /* the resident part: header + variants + lock points */
    unsigned head_n = sizeof *h + h->variants * sizeof(ChrVar) + h->lock_n * sizeof(ChrLock);
    char *head = malloc(head_n);
    if (!head) {
        printf("enemy: %.8s: no RAM for its chr.bin header\n", t->name);
        return 0;
    }
    memcpy(head, h, sizeof *h);
    memcpy(head + sizeof *h, (const char *)cb + h->var_off, h->variants * sizeof(ChrVar));
    memcpy(head + sizeof *h + h->variants * sizeof(ChrVar), (const char *)cb + h->lock_off,
           h->lock_n * sizeof(ChrLock));
    t->locks = (const ChrLock *)(head + sizeof *h + h->variants * sizeof(ChrVar));
    t->nlock = (int)h->lock_n;
    for (int k = 0; k < t->nlock; k++)
        if (t->locks[k].bone < 0 || (unsigned)t->locks[k].bone >= h->bones) {
            printf("enemy: %.8s: lock point %d on bone %d of %u: none kept\n", t->name, k, t->locks[k].bone, h->bones);
            t->nlock = 0;
        }
    t->chr_size = csize;
    t->chr_hash = hash;
    t->h = (const ChrHdr *)head;
    t->vars = (const ChrVar *)(head + sizeof *h);
    t->nrag = h->rag_n > RAG_MAX ? RAG_MAX : h->rag_n;
    chr_attach(t, cb);  /* the speeds from the whole file, once */
    for (int g = 0; g < 3; g++) {
        t->walk_speed[g] = loop_speed(t, loco_family[g].walk), t->run_speed[g] = loop_speed(t, loco_family[g].run);
        if (t->run_speed[g] <= 0)
            t->run_speed[g] = t->walk_speed[g];
    }
    chr_attach(t, NULL);
    t->near_d = 1e9f;
    printf("enemy: %.8s %u variants, %u anims, chr.bin %u B (%u resident), RAM free %uK\n", t->name, t->h->variants,
           t->h->anims, csize, head_n, enemy_ram_free() >> 10);
    return 1;
}

static ChrType *load_type(GSGLOBAL *gs, const char *name, const char *dir)
{
    (void)gs;
    for (int i = 0; i < ntypes; i++)
        if (!types[i].dead && !strncmp(types[i].name, name, 8) && !strcmp(types[i].dir, dir))
            return &types[i];
    if (ntypes >= MAX_TYPES)
        return NULL;
    char path[64];
    snprintf(path, sizeof path, PACK_ROOT "%s%.8s.pak", dir, name);
    Pack pk;
    if (!pack_open(&pk, path))
        return NULL;
    unsigned csize = 0, model_raw = pack_entry_size(&pk, "model.bin");
    void *cb = pack_load(&pk, "chr.bin", &csize);
    pack_close(&pk);
    unsigned hash = cb ? fnv1a(cb, csize) : 0;
    for (int i = 0; cb && i < ntypes; i++)  /* the same character with the same variants in another block: one type */
        if (!types[i].dead && !types[i].stub && !strncmp(types[i].name, name, 8) && types[i].chr_size == csize &&
            types[i].chr_hash == hash) {
            free(cb);
            return &types[i];
        }
    if (!cb || ntypes >= MAX_TYPES) {
        free(cb);
        return NULL;
    }
    ChrType *t = &types[ntypes];
    memset(t, 0, sizeof *t);
    memcpy(t->name, name, 8);
    t->dir = dir;
    t->model_raw = model_raw;
    int ok = type_head(t, cb, csize, hash);
    free(cb);
    if (!ok)
        return NULL;
    ntypes++;  /* its model.bin, chr.bin tail and textures load once a placement comes near (stream_types) */
    return t;
}

/* ---- ESD hooks (enemyCommon.esd; ids from tools/esd.py dumps, meanings from how the ESD uses them) ---- */

/* Its action's events as tae.h asks for them */
static TaeList act_events(const Enemy *e)
{
    const ChrAnim *a = e->act_info ? &e->ct->anims[e->act_info - 1] : 0;
    return (TaeList){a ? e->ct->wins + a->first_win : 0, a ? (int)a->nwin : 0, sizeof(ChrWin), offsetof(ChrWin, start)};
}

/* the action's n-th event of this frame, NULL past the last */
static const ChrWin *act_event(const Enemy *e, int n)
{
    return e->act >= 0 && n < e->act_ev.n ? &((const ChrWin *)e->act_ev.list.at)[e->act_ev.live[n].ev] : 0;
}

/* a flag of the action, on in this frame. (The attack sweeps have their own rule: DSR's hit record is not a flag, see
 * hit_live) */
static int in_window(const Enemy *e, int type) { return e->act >= 0 && tae_on(&e->act_ev, type); }

/* ... in the 60 Hz frame that ends at the action's time ts */
static int in_window_at(const Enemy *e, int type, float ts) { return e->act >= 0 && tae_on_at(&e->act_ev, type, ts); }

static float player_seen, player_heard;  /* how far its effects let it be seen, heard (sp_shown), each frame */

static int stamina_max(const Enemy *e) { return (int)(e->var->stamina * sp_mul(&e->cc, SPF_maxStaminaRate)); }

/* The effects its animation holds on it (TAE 66, 67: a thrust in its attack hurts more, ...) or puts on once (302, 401) */
static void anim_effects(Enemy *e)
{
    const ChrWin *w;
    for (int i = 0; (w = act_event(e, i)); i++) {
        if (w->type == W_EFFECT && e->act_ev.live[i].on)
            sp_keep(&e->cc, w->atk_param);
        else if (w->type == W_EFFECT_ONCE && e->act_ev.live[i].began)
            sp_put(&e->cc, w->atk_param, &e->cc);
    }
    tae_seen(&e->act_ev);
}

static float act_length(const Enemy *e)
{
    if (e->act_info)
        return e->ct->anims[e->act_info - 1].length;
    return e->act_slot >= 0 ? mdl_anim_length(e->ct->model, e->act_slot) : 0;
}

/* When an anim of this length is over: on its last frame or, as DSR's clock has it, the one after (tae_due; LIVE: the
 * butcher's 0.5 s turn, the hollow's 1.27 s one) */
static float clip_over(float len) { return tae_due(len) - TAE_EPS; }

static int act_ended(const Enemy *e) { return e->act < 0 || (!e->act_loop && e->act_t >= clip_over(act_length(e))); }

/* raising or lowering its guard: played over a turn anim, which goes on to its end under it (LIVE, the hollow of Burg with a
 * shield: 9910 15 frames into 603, whose turn and weight stay whole; it walks once 603 is over) */
static int act_lifts(const Enemy *e)
{
    return e->act == 9910 || e->act == 9920 || e->act == 9311 || e->act == 9312;
}

static int enemy_env(EsdCtx *c, int id, const float *a, int n, float *out)
{
    Enemy *e = c->chr;
    float v = 0;
    switch (id) {
    case 0:    v = act_ended(e) || e->cut; break;                      /* action anim finished (group 1 -> state 0) */
    case 105:  v = -1; break;                                /* AI special action request (1000-1700): none */
    /* the AI's one request (exe: ctx float +0x528, reset to -1 every frame, written by the AI), gated by TAE flags */
    case 106:  v = e->req; break;                            /* action request (attacks 3000-4112, guards 9910 / 9920) */
    /* the combo's next attack (LIVE: the hollow's 3001 a frame after it is asked; one that is no combo's waits for 120:
     * its 3000 after 3000) */
    case 107:  v = in_window(e, F_AI_COMBO) && e->ai.combo_ok ? e->req : -1; break;
    case 118:  v = in_window(e, F_STEP_A) || in_window(e, F_STEP_B) ? e->req : -1; break;  /* steps 700-723 */
    case 119:  v = 0; break;                                 /* AI ctrl (ChrCtrl+0x258) +0x10 */
    case 120:  v = in_window(e, F_COMBO) ? e->req : -1; break;  /* next combo anim inside the TAE flag 86 window */
    case 200:  v = 0; break;                                 /* falling (state 1, anim 1500): never here */
    case 201:  v = 1; break;                                 /* on ground */
    case 202:  v = e->blow; break;                           /* what its blow or its guard met */
    case 205:  v = 0; break;
    case 206:  v = !e->damaged && e->blow == 99999; break;   /* 0 on the frame a hit landed (damage branches) */
    case 222:  {  /* hit direction, as esd_env_move.c read the reaction poses: 3 front, 2 behind, 0 / 1 sides (not the
                   * player's combat_damage_dir: live, hollow A hit from the front played 2000 with 2300, TECH_DEBT
                   * enemy-5) */
        float d = e->cc.hit_dir;
        v = fabsf(d) < PI / 4 ? 3 : fabsf(d) > 3 * PI / 4 ? 2 : d > 0 ? 0 : 1;
        break;
    }
    case 224:  v = 0; break;                                 /* fall distance */
    case 236:  v = e->damaged ? e->cc.damage_level : -1; break;  /* damage level of this frame's hit */
    case 237:  v = e->guard_class; break;                    /* how its guard takes this frame's hit */
    case 285:  v = 0; break;                                 /* damage info 4 (2 / 6: guarding variants) */
    case 1000: v = e->cc.hp; break;                          /* HP (below 0 once dead) */
    case 1001: v = e->stamina; break;
    case 1003: {                                             /* RandInt(min, max) */
        v = rng_mod("esd", (int)a[0], (int)a[1]);
        break;
    }
    case 305:  v = n > 0 && sp_state(&e->cc, (int)a[0]); break;  /* HasSpEffectStateInfo */
    default:   v = 0; break;                                 /* f247 / f264 hover, f250+ ladders... */
    }
    *out = v;
    return 1;
}

/* Anim slot for an ESD anim id: NpcParam animIdOffset's version (a01_ = +10000, a02_ = +20000) when exported */
static int anim_slot(const Enemy *e, int anim, int *full)
{
    int s = -1;
    *full = anim;
    if (!e->ct->model)  /* type not loaded: update_one picks the loco anim again once it is */
        return -1;
    if (e->var->anim_offset > 0 && (s = mdl_anim(e->ct->model, anim + e->var->anim_offset)) >= 0) {
        *full = anim + e->var->anim_offset;
        return s;
    }
    *full = anim;
    return mdl_anim(e->ct->model, anim);
}

/* t's model and chr.bin tail just came in: actions its characters were given while it was out (an event's special
 * wait, set when the placement went on) get their anim slot and windows now, at the time they had */
static void type_streamed_in(ChrType *t)
{
    for (int i = 0; i < nenemies; i++) {
        Enemy *e = &enemies[i];
        if (e->ct != t || e->act < 0)
            continue;
        int full;
        e->act_slot = anim_slot(e, e->act, &full);
        const ChrAnim *ai = anim_info(t, full);
        e->act_info = ai ? (int)(ai - t->anims) + 1 : 0;
        tae_swap(&e->act_ev, act_events(e));
    }
}

static void start_action(Enemy *e, int anim, int layer, float blend, int loop)
{
    e->act = anim, e->act_layer = layer, e->act_loop = loop;
    if (!act_lifts(e))
        e->turn_id = -1;  /* (an action replaces the turn anim) */
    e->mixes |= e->turn_id < 0;
    if (e->turn_id < 0) {
        if (e->pose)
            memcpy(e->from, e->pose, pose_bytes(e));
        e->blend = 0, e->blend_time = blend > 0 ? blend : 0.05f;
    }
    int full;
    e->act_slot = anim_slot(e, anim, &full);
    const ChrAnim *ai = anim_info(e->ct, full);
    e->act_info = ai ? (int)(ai - e->ct->anims) + 1 : 0;
    e->act_t = e->act_prev_t = 0;
    tae_play(&e->act_ev, act_events(e), 0);
    e->act_serial++;
    const int own = act_lifts(e) && anim != e->req;
    e->lift_own = own ? e->act_serial : 0;
    e->lift_over = !own && e->turn_id >= 0 ? e->act_serial : 0;
}

static int enemy_cmd(EsdCtx *c, int bank, int id, const float *a, int n)
{
    Enemy *e = c->chr;
    if (bank != 1)
        return 0;
    switch (id) {
    case 0:    /* c1_0(anim, layer, blend, loop): play / stop (-1) an anim on a layer */
    case 3:    /* c1_3(weapon sel, anim, layer, blend, loop) */
    {
        int k = id == 3 ? 1 : 0;
        if (n < k + 2)
            return 1;
        int anim = (int)a[k], layer = (int)a[k + 1];
        if (anim >= 0)
            start_action(e, anim, layer, n > k + 2 ? a[k + 2] : 0.1f, n > k + 3 ? a[k + 3] != 0 : 0);
        else if (e->act >= 0 && e->act_layer == layer)
            e->act = -1, e->act_info = 0, e->blend = 0, e->blend_time = BLEND_DEFAULT,
            e->pose ? memcpy(e->from, e->pose, pose_bytes(e)) : NULL;
        return 1;
    }
    case 101:  /* SetLocomotionEnabled */
        e->loco_enabled = n > 0 && a[0] != 0;
        return 1;
    /* c1_100: a reaction (group 0) holds the actions (group 1) in their first state until it ends. ASSUMED from where the
     * script calls it: on entering and leaving each of group 0's reactions (group 1's ladder states call it as well,
     * never reached here: not on themselves) (TECH_DEBT esd-1) */
    case 100:
        if (c->group == 0)
            esd_hold(c, 1, n > 0 && a[0] == 0);
        return 1;
    case 110:
        e->no_regen = n > 0 && a[0] != 0;
        return 1;
    case 115:
        e->guard_loco = n > 1 && a[0] != 0 && a[1] >= 1 && a[1] <= 2 ? (int)a[1] : 0;
        return 1;
    }
    return 1;  /* c1_11 additive layers, the other c1_102-144 context flags, c1_9000 debug print: no effect here */
}

/* ---- spawn ---- */

static int sight_line(V3 from, V3 to) __attribute__((unused));  /* (NO_AI_SCRIPTS builds never hand it to ai.c) */
static int swing_on, swing_hit, swing_missed;  /* player_swing (INTERUPT_MissSwing) */

static void think_of(AiThink *th, const ChrVar *v)
{
    th->npc = v->npc, th->think = v->think, th->logic = v->logic, th->battle = v->battle;
    th->eye_dist = v->eye_dist, th->eye_ang_x = v->eye_ang_x, th->eye_ang_y = v->eye_ang_y;
    th->ear_dist = v->ear_dist, th->ear_cut = v->ear_cut;
    th->nose_dist = v->nose_dist;  /* bosses 100 m (Taurus, Gargoyles, Asylum Demon): aware without a sight line */
    th->near_d = v->near_d, th->mid_d = v->mid_d, th->far_d = v->far_d, th->out_d = v->out_d;
    th->sight_forget = v->sight_forget, th->sound_forget = v->sound_forget;
    th->goal_action_caution = v->goal_action_caution, th->goal_id_caution = v->goal_id_caution;
    th->goal_action_find = v->goal_action_find, th->goal_id_find = v->goal_id_find;
    th->call_range = v->call_range, th->call_min_target_dist = v->call_min_dist;
    memcpy(th->excel, v->excel, sizeof th->excel);
}

unsigned enemy_ram_free(void)
{
    struct mallinfo mi = mallinfo();
    return 32 * 1024 * 1024 - 128 * 1024 - (unsigned)sbrk(0) + mi.fordblks;
}

/* EMEVD state of its entity (ev_chr.c). placing: the character was just placed (a block turned on): what events did
 * while it was not there applies now (TECH_DEBT event-12): enable bits, death, a special wait; one-shot ops (turn,
 * replan, anim reset) are not replayed */
static void ev_bind(Enemy *e, EvChr *c, int placing)
{
    e->ev = c;
    if (!c)
        return;
    e->ev_team = placing ? -2 : c->team;
    e->ev_sp = c->sp_serial - (placing && c->sp[0] >= 0);
    e->ev_rot = c->rot_serial, e->ev_replan = c->replan, e->ev_reset = c->anim_reset;
    e->ev_force = c->force_serial - (placing && c->force_serial && c->force_age < 1.0f);  /* fresh: still plays */
    if (!placing)
        return;
    ev_off[e->index] = c->off;
    if (c->dead)
        e->cc.hp = -1, e->cc.dead = 1, e->dead_t = CORPSE_TIME + 1, e->awarded = 1;  /* killed before: not shown again */
}

/* enemies.bin record r (type t) into slot i of world block `block`; seed_i: its index in the file (AI seed) */
static void rag_release(Enemy *e)
{
    for (int k = 0; k < RAG_POOL; k++)
        if (rag_owner[k] == e)
            rag_owner[k] = NULL, rag_pool[k].on = 0;
    e->rag = NULL;
}

/* combat.c's lock-on points (CombatChr.lock_points): the model's dummy polys 220-227 on the current pose (DSR's
 * FUN_140810180 rewrites them every frame from the drawn skeleton); without a pose or a model's points, one at the feet
 * + COMBAT_LOCK_Y */
static int lock_points(const CombatChr *c, float out[][3])
{
    Enemy *e = c->owner;
    if (e->lpt_at != frame + 1) {  /* (once a frame: a skeleton's world matrices each time) */
        const ChrType *t = e->ct;
        const float (*w)[12] = t->nlock && t->loaded && e->pose && e->posed ? enemy_world(e, 1) : NULL;
        if (!w) {
            e->lpt[0][0] = c->pos[0], e->lpt[0][1] = c->pos[1] + COMBAT_LOCK_Y, e->lpt[0][2] = c->pos[2];
            e->lpt_n = 1;
        } else {
            for (int k = 0; k < t->nlock; k++) {
                const V3 p = mdl_point(w[t->locks[k].bone], t->locks[k].p);
                e->lpt[k][0] = p.x, e->lpt[k][1] = p.y, e->lpt[k][2] = p.z;
            }
            e->lpt_n = t->nlock;
        }
        e->lpt_at = frame + 1;
    }
    memcpy(out, e->lpt, (size_t)e->lpt_n * sizeof out[0]);
    return e->lpt_n;
}

/* combat.c hurtbox test (CombatChr.hit_test): the attack capsule against the ragdoll capsules in the current pose */
static int hit_test(CombatChr *c, const float a[3], const float b[3], float r)
{
    Enemy *e = c->owner;
    const ChrType *t = e->ct;
    if (!t->rag || !t->model)
        return 1;
    c->hit_parts = rag_hit_mask(t->rag, t->nrag, enemy_world(e, 1), a, b, r);
    return c->hit_parts != 0;
}

static int first_part(CombatChr *c, const float pa[3], const float pb[3], const float a[3], const float b[3], float r)
{
    Enemy *e = c->owner;
    const ChrType *t = e->ct;
#ifdef LAB  /* LAB_BODIES=1: the hit capsules' frames (world) when a cast reaches this character (comparing poses) */
    if (getenv("LAB_BODIES") && t->rag && t->model) {
        const float (*w)[12] = enemy_world(e, 1);
        printf("bodies root %.3f %.3f %.3f yaw %.4f anim %d t %.3f\n", e->pos.x, e->pos.y, e->pos.z, e->yaw, e->act, e->act_t);
        for (int k = 0; k < t->nrag; k++) {
            const M34 *bw = (const M34 *)w[t->rag[k].bone];
            float o[3];
            m34_apply(bw, t->rag[k].t, o);
            float ea[3], eb[3];
            m34_apply(bw, t->rag[k].a, ea), m34_apply(bw, t->rag[k].b, eb);
            printf("bodies %d %.3f %.3f %.3f ends %.4f %.4f %.4f %.4f %.4f %.4f r %.4f\n", k, o[0], o[1], o[2], ea[0], ea[1],
                   ea[2], eb[0], eb[1], eb[2], t->rag[k].radius);
        }
    }
#endif
    return t->rag && t->model ? rag_first_hit(t->rag, t->nrag, enemy_world(e, 1), pa, pb, a, b, r) : -1;
}

/* the rate of the part a hit landed on (combat.c on_part): FUN_1402d9660 p12 = FUN_14034b250(npc, part) -> FUN_14052e560, the hit
 * part's NpcParam rate (RagBody.part: c####.hkxpwv; 1-6 partsDamageRate1-6, 7 weakPartsDamageRate, 8 / 9
 * partsDamageRate7 / 8) when partsDamageType is set or the attack is an arrow's (isArrowAtk; live DSR: the Poison Arrow
 * on the hollow's head x1.3, x1 with the flag cleared), else -1 (the sum's x1.125). Live DSR: the call is made only for a
 * hit on a part (the Club R1's on the hollow's head, part 7; none for the Crescent Axe R1's on its forearm) */
static float part_rate(CombatChr *c, int body, int arrow)
{
    Enemy *e = c->owner;
    const ChrType *t = e->ct;
    if ((!e->var->parts_type && !arrow) || body < 0 || !t->rag || body >= t->nrag || t->rag[body].part <= 0 ||
        t->rag[body].part > 9)
        return -1;
    return e->var->part_rate[t->rag[body].part];
}

static unsigned ent_gen;  /* bumped when a slot's entity can change (enemy_entity's index) */

static void place(ChrType *t, const unsigned char *r, int i, int block, int seed_i)
{
    Enemy *e = &enemies[i];
    ent_gen++;
    rag_release(e);
    pose_put(e);
    memset(e, 0, sizeof *e);
    ev_off[i] = 0;  /* a reused slot inherits no event state */
    if (t->h->bones > MAX_BONES) {  /* char-7: a big skeleton's poses in a block of the slot's own, kept for reuse */
        if (big_cap[i] < t->h->bones) {
            free(big_pose[i]);
            big_cap[i] = (big_pose[i] = malloc(2 * t->h->bones * sizeof(BoneLocal))) ? t->h->bones : 0;
        }
        if (!big_cap[i]) {  /* left as a free slot (as enemy_block_remove leaves one) */
            printf("enemy: %.5s: no RAM for a %u-bone pose, placement %d dropped\n", t->name, t->h->bones, i);
            ev_off[i] = EV_FREE;
            e->ct = t, e->pose = e->from = NULL;
            e->entity = ENT_FREE, e->dead_t = 1e9f, e->pos = v3(1e6f, 0, 1e6f), e->block = -1;
            return;
        }
        e->pose = big_pose[i], e->from = big_pose[i] + t->h->bones;
    } else
        e->pose = e->from = NULL;  /* a pose_pool slot once it comes near (pose_manage) */
    pose_changed(e);  /* the slot's old matrices in wcache are not this placement's */
    e->ct = t;
    e->block = e->nav_blk = block;
    memcpy(e->rec, r, sizeof e->rec), e->seed_i = seed_i;
    memcpy(&e->npc, r + 8, 4), memcpy(&e->thinkid, r + 12, 4), memcpy(&e->entity, r + 16, 4);
    e->var = &t->vars[0];
    for (unsigned v = 0; v < t->h->variants; v++)
        if (t->vars[v].npc == e->npc && t->vars[v].think == e->thinkid)
            e->var = &t->vars[v];
    e->index = i;
    float f[4];
    memcpy(f, r + 20, 16);
    e->pos = e->home = v3(f[0], f[1], f[2]);
    e->wc_ok = 0, e->wc_moves = 0;
    e->yaw = e->home_yaw = f[3];
    e->dg = dg_char(block, f);
    e->act = -1, e->turn_id = -1, e->share = e->share_last = 1;
    int full;
    e->loco_anim = anim_slot(e, 0, &full);
    if (t->loaded && e->pose)  /* else the pose is sampled when it gets one or the type comes in (pose_manage) */
        mdl_sample(t->model, e->loco_anim, 0, 1, e->pose), e->posed = 1;
    e->blend = 1;
    e->hostile = e->var->team_type != TEAM_NEUTRAL;
    think_of(&e->think, e->var);
    ai_init(&e->ai, &e->think, e->index), e->req = -1;
    CombatChr *cc = &e->cc;
    memcpy(cc->pos, &e->pos, 12);
    cc->yaw = e->yaw, cc->radius = e->var->radius, cc->height = e->var->height, cc->team = TEAM_ENEMY;
    cc->hp = cc->hp_max = e->var->hp, cc->def_phys = e->var->def_phys;
    /* typed physical defence: def_phys x (100 + NpcParam def_slash / blow / thrust) / 100, as FUN_1402dbda0 applies
     * the armour's typed %; ASSUMED the same rule for NpcParam (its caller is in the obfuscated .text, combat-2) */
    for (int k = 0; k < 3; k++)
        cc->def_el[k] = e->var->def_el[k], cc->def_typed[k] = e->var->def_phys * (100 + e->var->def_type_pct[k]) / 100;
    cc->has_typed = 1;
    cc->poise_max = e->var->poise;
    cc->fx.hp_base = cc->hp;
    for (int k = 0; k < SPG_COUNT; k++)
        cc->fx.resist[k] = e->var->resist[k];
    for (int k = 0; k < 8; k++)
        if (e->var->fx[k] > 0)
            sp_put(cc, e->var->fx[k], cc);  /* (its own: many rows, the immunities, may come from no one else) */
    for (int k = 0; k < 8 && test_active(); k++)
        if (e->var->fx[k] > 0 && !sp_on(cc, e->var->fx[k]))
            printf("TEST error: enemy: %s: NpcParam %d's effect %d is not on\n", e->ct->name, e->var->npc, e->var->fx[k]);
    sp_born(cc);
    cc->guard_stab = e->var->guard_stab, cc->guard_level = e->var->guard_level, cc->guard_angle = e->var->guard_angle;
    for (int k = 0; k < 4; k++)
        cc->guard_res[k] = e->var->guard_res[k];
    cc->flick_power = e->var->flick_power, cc->flick_cut = e->var->flick_cut, cc->knock_resist = e->var->knock_cut / 100.0f;
    e->stamina = stamina_max(e), cc->stamina = &e->stamina;
    e->blow = 99999;
    cc->owner = e, cc->lock_points = lock_points, cc->lock_dist = e->var->lock_dist;
    if (t->h->rag_n) {  /* + margin for poses reaching past the bind pose (ASSUMED 0.5 m / 0.3 m) */
        cc->hit_test = hit_test, cc->first_part = first_part, cc->part_rate = part_rate, cc->owner = e;
        cc->reach = t->h->rag_reach + 0.5f, cc->top = t->h->rag_top + 0.3f;
    }
    if (esd_ok) {
        esd_ctx_init(&e->esd, &esd_prog, ESD_ENEMY, e, enemy_env, enemy_cmd);
        esd_start(&e->esd);
    }
    ev_bind(e, ev_chr_get(e->entity, 0), 1);
    for (int k = 0; e->ev && k < 4; k++)
        sp_put(cc, e->ev->speffect[k], cc);
}

static int inited;  /* enemy_init ran (not with the test option noenemies): the VM / ESD exist */

/* enemies.bin: a chunk file 'ENMY' (tools/export_enemies.py), read in place: PLAC (ENEMY_REC bytes per placement)
 * and an optional NAV (src/nav.c). The placements (count in *n), NULL when the file is missing or refused. */
static const unsigned char *placements_of(const void *blob, unsigned blob_size, int block, unsigned *n, const void **nav,
                                          unsigned *nav_size)
{
    ChunkFile f;
    char name[32];
    snprintf(name, sizeof name, "enemies.bin (block %d)", block);
    *n = 0, *nav = NULL, *nav_size = 0;
    if (!chunk_open(&f, blob, blob_size, CHUNK_ID('E', 'N', 'M', 'Y'), name))
        return NULL;
    unsigned size;
    const unsigned char *r = chunk_get(&f, CHUNK_ID('P', 'L', 'A', 'C'), 1, &size);
    *nav = chunk_opt(&f, CHUNK_ID('N', 'A', 'V', ' '), 2, nav_size);
    *n = r ? size / ENEMY_REC : 0;
    return r;
}

int enemy_init(GSGLOBAL *gs, const void *placements, unsigned placements_size, const void *map_lua, int map_lua_size)
{
    gsg = gs;
    inited = 1;
    unsigned count, nav_size;
    const void *nav;
    const unsigned char *b = placements_of(placements, placements_size, 0, &count, &nav, &nav_size);
    if (!b)
        return 0;
    Pack pk;
    void *eb = NULL, *lb = NULL;
    unsigned lsize = 0;
    if (pack_open(&pk, PACK_ROOT CHR_DIR "common.pak")) {
        eb = pack_load_static(&pk, "esd.bin", 0);  /* boot lifetime (src/mem.h) */
        lb = pack_load_temp(&pk, "ai.lua0", &lsize);  /* aiCommon.luabnd (tools/lua50.py --pack) */
    }
    pack_close(&pk);
    esd_ok = esd_load(&esd_prog, eb);
#ifndef NO_AI_SCRIPTS
    ai_los = sight_line;
    ai_scripts(lb, (int)lsize, map_lua, map_lua_size);
#endif
    mem_release(lb);  /* the VM keeps its own copy of the code */
    for (unsigned i = 0; i < count && nenemies < MAX_ENEMIES; i++) {
        const unsigned char *r = b + ENEMY_REC * i;
        char name[9] = {0};
        memcpy(name, r, 8);
#ifdef ENEMY_ONLY
#define STR_(x) #x
#define STR(x) STR_(x)
        if (!strstr(STR(ENEMY_ONLY), name))  /* test builds: DEFS=-DENEMY_ONLY=c2900_c2540 */
            continue;
#endif
        if (!strcmp(name, "c0000")) {  /* human NPCs: stand-ins (npc.c) */
            npc_keep(0, r);
            continue;
        }
        ChrType *t = load_type(gs, name, CHR_DIR);
        if (!t)
            continue;
        place(t, r, nenemies++, 0, i);
    }
    int ntri = nav_load(0, nav, nav_size);
    for (int i = 0; i < ntypes; i++)  /* (the boot area's types stay: WORLD_CHR_LITE never lets them go) */
        types[i].keep = 1;
    /* every type starts unloaded; enemy_update loads the ones near the player */
    printf("enemy: %d characters of %d types, navmesh %d tris (%u B), RAM free %uK after unloading\n", nenemies,
           ntypes, ntri, nav_bytes(), enemy_ram_free() >> 10);
    return nenemies;
}

static char blk_dir[ENEMY_BLOCKS][32];
static ChrType *blk_type[ENEMY_BLOCKS][MAX_ENEMIES];  /* per kept placement (may be another block's identical type) */
static unsigned char blk_nav_lite[ENEMY_BLOCKS];  /* WORLD_NAV_LITE: the navmesh is bound with the lite set */

void enemy_nav_with_block(int block)
{
    if (block > 0 && block < ENEMY_BLOCKS)
        blk_nav_lite[block] = 1;
}

int enemy_block_nav(int block, const void *enm, unsigned enm_size)
{
    unsigned count, nav_size;
    const void *nav;
    if (block <= 0 || block >= ENEMY_BLOCKS || !placements_of(enm, enm_size, block, &count, &nav, &nav_size))
        return 0;
    int n = nav ? nav_bind(block, nav, nav_size) : 0;
    if (nav && !n)
        printf("enemy: block %d: navmesh not bound (%u B)\n", block, nav_size);
    return n;
}

/* ---- WORLD_CHR_LITE (world_i.h): a block's enemy types made when it turns on, from its enemies.bin in its lite set,
 * and let go when it turns off. DSR loads a block's characters with the block (WorldBlockChrPrepare in FUN_1403dac50,
 * notes/EXE_FINDINGS.md). A type starts as a stub (name + pack); its chr.bin head (header + variants, 0.3-2 KB) is read
 * in the background (head_poll: one pack job at a time, no frame stall, as the models load), then it may be placed.
 * Same-name types of two blocks with equal chr.bin are one (twin), as at boot. Counted once per block. ---- */
static unsigned char blk_typed[ENEMY_BLOCKS], blk_npc_done[ENEMY_BLOCKS];
/* up to HEAD_JOBS heads read at once (the disc server orders the requests by position; one at a time a 4-block warp's 29
 * heads took ~9 s on the ISO, 2026-11-25) */
#define HEAD_JOBS 4
/* HEAD_AFTER_LITE (default 1; 0: a head read starts as soon as its stub is made): no new head read while a wanted
 * block's lite set loads outside a warp. The map reader is held for that set (wplan.c lite_pending); head reads at
 * sync priority stretched it (Darkroot, iso_neighbours 2026-11-25: 13 heads, stage 1 0.7 -> 2.6 s, map reads held the
 * whole time, Parish -> Darkroot pop-ins 12-13 -> 18-21) */
#ifndef HEAD_AFTER_LITE
#define HEAD_AFTER_LITE 1
#endif
static PackJob hjobs[HEAD_JOBS];
static ChrType *hjob_ts[HEAD_JOBS];  /* the stub each head job reads, NULL idle */
static int head_busy(const ChrType *t)
{
    for (int j = 0; j < HEAD_JOBS; j++)
        if (hjob_ts[j] == t)
            return 1;
    return 0;
}


static void type_kill(ChrType *t)
{
    if (t->keep)
        return;
    for (int j = 0; j < HEAD_JOBS; j++)
        if (hjob_ts[j] == t)
            pack_job_abandon(&hjobs[j]), hjob_ts[j] = NULL;
    for (int i = 0; i < ntypes; i++)  /* (its aliases go with it) */
        if (types[i].alias == t)
            memset(&types[i], 0, sizeof types[i]), types[i].dead = 1;
    free((void *)t->h);
    memset(t, 0, sizeof *t);
    t->dead = 1;
    while (ntypes && types[ntypes - 1].dead)
        ntypes--;
}

static ChrType *type_stub(const char *name, const char *dir)
{
    int free_i = -1;
    for (int i = 0; i < ntypes; i++) {
        if (types[i].dead) {
            free_i = free_i < 0 ? i : free_i;
            continue;
        }
        if (!strncmp(types[i].name, name, 8) && !strcmp(types[i].dir, dir))
            return types[i].alias ? (ChrType *)types[i].alias : &types[i];
    }
    for (int i = 0; free_i < 0 && ntypes >= MAX_TYPES && i < ntypes; i++)  /* full: a head no on block places goes */
        if (!types[i].refs && !types[i].keep && !types[i].loaded && job_t != &types[i] && !head_busy(&types[i])) {
            type_kill(&types[i]);
            free_i = i < ntypes ? i : -1;
        }
    if (free_i < 0 && ntypes >= MAX_TYPES)
        return NULL;
    ChrType *t = &types[free_i >= 0 ? free_i : ntypes++];
    memset(t, 0, sizeof *t);
    memcpy(t->name, name, 8);
    t->dir = dir;
    t->stub = 1;
    t->near_d = 1e9f;
    return t;
}

static int blk_uses(int b, const ChrType *t)
{
    for (int k = 0; k < blk_n[b]; k++)
        if (blk_type[b][k] == t)
            return 1;
    return 0;
}

/* stub t is the same character as twin (equal chr.bin): every block placing t places twin, t goes */
static void type_merge(ChrType *t, ChrType *twin)
{
    for (int b = 1; b < ENEMY_BLOCKS; b++) {
        if (!blk_typed[b] || !blk_uses(b, t))
            continue;
        if (!blk_uses(b, twin))
            twin->refs++;
        for (int k = 0; k < blk_n[b]; k++)
            if (blk_type[b][k] == t)
                blk_type[b][k] = twin;
    }
    t->stub = 0, t->refs = 0, t->alias = twin;  /* (kept as the name + pack's alias: its next turn-on reads nothing) */
}

static int place_rec(int block, int k);

/* one head job: its result (a twin merges, else the type gets its head; its placements may be placed from now) */
static void head_done(PackJob *hj, ChrType *t, int r)
{
    if (r < 0 || !t->refs) {
        if (r > 0)
            hj->put(hj->out, hj->alloc);
        t->retry = frame + 60;  /* (a read error: again in 2 s) */
        return;
    }
    void *cb = hj->out;
    unsigned csize = hj->raw, hash = fnv1a(cb, csize);
    ChrType *twin = NULL;
    for (int i = 0; i < ntypes && !twin; i++)
        if (&types[i] != t && !types[i].dead && !types[i].stub && !types[i].alias && !strncmp(types[i].name, t->name, 8) &&
            types[i].chr_size == csize && types[i].chr_hash == hash)
            twin = &types[i];
    if (twin) {
        hj->put(cb, hj->alloc);
        type_merge(t, twin);
        return;
    }
    t->model_raw = pack_job_entry_size(hj, "model.bin");
    int ok = type_head(t, cb, csize, hash);
    hj->put(cb, hj->alloc);
    if (!ok) {
        t->retry = frame + 3600;  /* (a bad file: not every frame) */
        return;
    }
    t->stub = 0;
    for (int b = 1; !ENEMY_NEAR_PLACE && b < ENEMY_BLOCKS; b++)  /* (all placed at once: the ones that waited) */
        for (int k = 0; blk_on[b] && k < blk_n[b]; k++)
            if (blk_type[b][k] == t && blk_slot[b][k] < 0)
                place_rec(b, k);
}

static void head_poll(void)
{
    for (int j = 0; j < HEAD_JOBS; j++) {
        if (hjob_ts[j]) {
            int r = pack_job_step(&hjobs[j]);
            if (r) {
                ChrType *t = hjob_ts[j];
                hjob_ts[j] = NULL;
                head_done(&hjobs[j], t, r);
            }
        }
    }
    if (HEAD_AFTER_LITE && world_lite_busy())
        return;
    for (int j = 0; j < HEAD_JOBS; j++) {
        if (hjob_ts[j])
            continue;
        ChrType *t = NULL;
        for (int i = 0; i < ntypes && !t; i++)
            if (types[i].stub && !types[i].dead && types[i].refs && frame >= types[i].retry && !head_busy(&types[i]))
                t = &types[i];
        if (!t)
            return;
        char path[64];
        model_path(path, sizeof path, t);
        pack_job_start(&hjobs[j], path, "chr.bin", heap_get, heap_put);
        pack_job_first(&hjobs[j]);  /* (before the map streaming's reads: its placements wait for it) */
        hjob_ts[j] = t;
    }
}

void enemy_block_lua(const void *map_lua, int map_lua_size)
{
#ifndef NO_AI_SCRIPTS
    if (inited && map_lua)  /* (no VM without enemies: option noenemies never ran enemy_init) */
        ai_scripts_add(map_lua, map_lua_size);
#endif
}

#ifndef NO_AI_SCRIPTS
static LHeld blk_ai[ENEMY_BLOCKS];  /* WORLD_AI_UNLOAD: the chunks each block's map AI holds */
#endif

int enemy_block_ai(int block, const void *map_lua, int map_lua_size, int on)
{
#ifndef NO_AI_SCRIPTS
    if (!inited || block <= 0 || block >= ENEMY_BLOCKS)
        return 0;
    LHeld *h = &blk_ai[block];
    if (on && map_lua && !h->n)
        ai_block_load(map_lua, map_lua_size, h);
    else if (!on && h->n)
        ai_block_drop(h);
    return h->n > 0;  /* (a load error after some chunks: those are still given back at the turn-off) */
#else
    (void)block, (void)map_lua, (void)map_lua_size, (void)on;
    return 0;
#endif
}

int enemy_block_types_lite(int block, const char *dir, const void *enm, unsigned enm_size)
{
    unsigned count, nav_size;
    const void *nav;
    if (!inited || block <= 0 || block >= ENEMY_BLOCKS || blk_typed[block])
        return 0;
    const unsigned char *b = placements_of(enm, enm_size, block, &count, &nav, &nav_size);
    if (!b)
        return 0;
    snprintf(blk_dir[block], sizeof blk_dir[block], "%s/", dir);
    free(blk_rec[block]);
    blk_rec[block] = malloc(count * ENEMY_REC + 1);
    blk_n[block] = 0;
    int stubs = 0;
    for (unsigned i = 0; blk_rec[block] && i < count && i < MAX_ENEMIES; i++) {
        const unsigned char *r = b + ENEMY_REC * i;
        char name[9] = {0};
        memcpy(name, r, 8);
        if (!strcmp(name, "c0000")) {  /* human NPCs (npc.c): kept once, as at boot */
            if (!blk_npc_done[block])
                npc_keep(block, r);
            continue;
        }
        ChrType *t = type_stub(name, blk_dir[block]);
        if (!t)
            continue;
        if (!blk_uses(block, t))
            t->refs++, stubs += t->stub;
        blk_type[block][blk_n[block]] = t;
        memcpy(blk_rec[block] + ENEMY_REC * blk_n[block]++, r, ENEMY_REC);
    }
    blk_npc_done[block] = 1;
    blk_typed[block] = 1;
    printf("enemy: block %d types: %d placements, %d types (%d heads to read), RAM free %uK\n", block, blk_n[block],
           ntypes, stubs, enemy_ram_free() >> 10);
    return blk_n[block];
}

void enemy_block_untypes(int block)
{
    if (block <= 0 || block >= ENEMY_BLOCKS || !blk_typed[block])
        return;
    for (int k = 0; k < blk_n[block]; k++) {
        ChrType *t = blk_type[block][k];
        int first = 1;
        for (int j = 0; j < k && first; j++)
            first = blk_type[block][j] != t;
        if (!t || !first || --t->refs > 0)
            continue;
        if (t->stub)  /* (its head never came: nothing to keep) */
            type_kill(t);
        /* else its head (0.3-2 KB: 80 KB for the 137 types of 27 blocks) stays for the block's next turn-on, which then
         * places at once; type_stub evicts it only when the table is full. Its model unloads by distance as before */
    }
    for (int k = 0; k < blk_n[block]; k++)
        blk_type[block][k] = NULL;
    free(blk_rec[block]), blk_rec[block] = NULL, blk_n[block] = 0;
    blk_typed[block] = 0;
}

int enemy_block_types(GSGLOBAL *gs, int block, const char *dir, const void *placements, unsigned placements_size,
                      const void *map_lua, int map_lua_size)
{
    unsigned count, nav_size;
    const void *nav;
    if (!inited || block <= 0 || block >= ENEMY_BLOCKS)
        return 0;
    const unsigned char *b = placements_of(placements, placements_size, block, &count, &nav, &nav_size);
    if (!b)
        return 0;
    snprintf(blk_dir[block], sizeof blk_dir[block], "%s/", dir);
    free(blk_rec[block]);
    blk_rec[block] = malloc(count * ENEMY_REC + 1);
    blk_n[block] = 0;
    for (unsigned i = 0; blk_rec[block] && i < count && i < MAX_ENEMIES; i++) {
        const unsigned char *r = b + ENEMY_REC * i;
        char name[9] = {0};
        memcpy(name, r, 8);
        int npc, think;
        memcpy(&npc, r + 8, 4), memcpy(&think, r + 12, 4);
        if (!strcmp(name, "c0000")) {
            npc_keep(block, r);
            continue;
        }
        ChrType *t = NULL;
        for (int j = 0; j < ntypes && !t; j++)  /* a loaded type of this character with this placement's variant */
            for (unsigned v = 0; v < types[j].h->variants && !strncmp(types[j].name, name, 8); v++)
                if (types[j].vars[v].npc == npc && types[j].vars[v].think == think) {
                    t = &types[j];
                    break;
                }
        if (!t)
            t = load_type(gs, name, blk_dir[block]);  /* the IOP reads happen here, at boot, never while walking */
        if (!t)
            continue;
        blk_type[block][blk_n[block]] = t;
        memcpy(blk_rec[block] + ENEMY_REC * blk_n[block]++, r, ENEMY_REC);
    }
#ifndef NO_AI_SCRIPTS
    if (map_lua)
        ai_scripts_add(map_lua, map_lua_size);  /* the block's map logic functions join the one VM */
#endif
    int ntri = blk_nav_lite[block] ? 0 : nav_load(block, nav, nav_size);  /* kept for the session (WORLD_NAV_LITE:
                                                                            * bound with the lite set instead) */
    printf("enemy: block %d: %d placements, %d types, navmesh %d tris (%u B all blocks), RAM free %uK\n", block,
           blk_n[block], ntypes, ntri, nav_bytes(), enemy_ram_free() >> 10);
    return blk_n[block];
}

/* placement k of block `block` into a free slot; the slot, -1 when none is free */
static int place_rec(int block, int k)
{
    ChrType *t = blk_type[block][k];
    if (!t || t->stub)  /* (WORLD_CHR_LITE: its head is still being read) */
        return -1;
    int i = 0;
    while (i < nenemies && !(ev_off[i] & EV_FREE))
        i++;
    if (i == MAX_ENEMIES)
        return -1;
    if (i == nenemies)
        nenemies++;
    place(t, blk_rec[block] + ENEMY_REC * k, i, block, k);
    Enemy *e = &enemies[i];
    if (blk_dead[block][k >> 5] >> (k & 31) & 1) {  /* killed since the last rest / death */
        e->cc.hp = -1, e->cc.dead = 1, e->dead_t = CORPSE_TIME + 1, e->awarded = 1;
    } else if (blk_hp[block][k] > 0 && blk_hp[block][k] < e->cc.hp_max) {
        e->cc.hp = blk_hp[block][k];  /* hurt when it was taken out */
    }
    blk_hp[block][k] = 0;
    blk_slot[block][k] = i;
    return i;
}

/* slot i out of the roster (its block turns off, or it is far: unplace) */
static void slot_free(int i)
{
    Enemy *e = &enemies[i];
    combat_remove(&e->cc), e->registered = 0;
    /* its goal tree goes back to the pool (Lua terminate runs, as at death): place() memsets the slot, and a live
     * tree was lost there. tests/world_blockoff.txt, 2026-11-01: ~100 of the 768 pool slots lost per Burg block
     * off (623 in use after 6 rounds), 49 steady with this */
    ai_reset(&e->ai);
    rag_release(e);
    pose_put(e);
    e->ev = NULL;
    ev_off[i] = EV_FREE;  /* update / draw skip it (ev_off != 0); stream_types / status by dead_t */
    e->entity = ENT_FREE, e->dead_t = 1e9f, e->pos = v3(1e6f, 0, 1e6f), e->block = -1;
}

void enemy_block_add(int block)
{
    if (block <= 0 || block >= ENEMY_BLOCKS)
        return;
    int n = 0;
    blk_on[block] = 1;
    for (int k = 0; k < MAX_ENEMIES; k++)
        blk_slot[block][k] = -1;
    for (int k = 0; !ENEMY_NEAR_PLACE && k < blk_n[block]; k++)
        n += place_rec(block, k) >= 0;
    npc_block(block, 1);
    printf("enemy: block %d on: %d characters (%d slots), %d placements by distance, %d goals in use\n", block, n,
           nenemies, ENEMY_NEAR_PLACE ? blk_n[block] : 0, ai_goals_in_use());
}

/* ENEMY_NEAR_PLACE: place the on blocks' placements within PLACE_DIST (PLACE_PER_FRAME a frame, the nearest first),
 * take out the placed ones beyond UNPLACE_DIST */
static void place_near(const Player *pl)
{
    int got = 0;
    for (int i = 0; i < nenemies; i++) {
        Enemy *e = &enemies[i];
        if ((ev_off[i] & EV_FREE) || e->block <= 0 || e->registered || e->rag || (e->ev && e->ev->always_on) ||
            (e->cc.dead && !e->awarded))  /* its death is booked (blk_dead) by enemy_update first */
            continue;
        V3 d = v3sub(e->pos, pl->pos), h = v3sub(e->home, pl->pos);
        if (d.x * d.x + d.y * d.y + d.z * d.z <= UNPLACE_DIST * UNPLACE_DIST ||
            h.x * h.x + h.y * h.y + h.z * h.z <= UNPLACE_DIST * UNPLACE_DIST)
            continue;
        int b = e->block, k = e->seed_i;
        if (k >= 0 && k < MAX_ENEMIES) {
            blk_hp[b][k] = !e->cc.dead && e->cc.hp < e->cc.hp_max ? (short)e->cc.hp : 0;
            blk_slot[b][k] = -1;
        }
        slot_free(i);
        got = 1;
    }
    if (got) {
        ent_gen++;
        while (nenemies && (ev_off[nenemies - 1] & EV_FREE))
            nenemies--;
    }
    for (int n = 0; n < PLACE_PER_FRAME; n++) {
        int bb = -1, bk = -1;
        float best = PLACE_DIST * PLACE_DIST;
        for (int b = 1; b < ENEMY_BLOCKS; b++)
            for (int k = 0; blk_on[b] && k < blk_n[b]; k++) {
                if (blk_slot[b][k] >= 0 || !blk_type[b][k] || blk_type[b][k]->stub)
                    continue;
                float f[3];
                memcpy(f, blk_rec[b] + ENEMY_REC * k + 20, 12);
                float dx = f[0] - pl->pos.x, dy = f[1] - pl->pos.y, dz = f[2] - pl->pos.z, d = dx * dx + dy * dy + dz * dz;
                if (d < best)
                    best = d, bb = b, bk = k;
            }
        if (bb < 0 || place_rec(bb, bk) < 0)
            break;
    }
}

/* the kept placement of an on block with this entity id that is not placed now: its block (k in *kp), -1 none */
static int unplaced_rec(int entity, int *kp)
{
    for (int b = 1; ENEMY_NEAR_PLACE && b < ENEMY_BLOCKS; b++)
        for (int k = 0; blk_on[b] && k < blk_n[b]; k++)
            if (blk_slot[b][k] < 0 && blk_type[b][k]) {
                int ent;
                memcpy(&ent, blk_rec[b] + ENEMY_REC * k + 16, 4);
                if (ent == entity) {
                    *kp = k;
                    return b;
                }
            }
    return -1;
}

/* Bonfire rest / map load (src/bonfire.c): every placed character (all blocks that are on) back to its MSB placement with
 * full HP, its AI and ESD from the start, as when its block was placed. At a rest the event state stays (ev_bind:
 * disabled ones stay off, ones killed by an event stay dead) and the restarted events set the rest again; at a load
 * event_reload has forgotten it before. c0000 NPCs (npc.c) are not
 * revived: DSR keeps a killed NPC dead through its event flags. */
void enemy_respawn(void)
{
    int n = 0;
    memset(blk_dead, 0, sizeof blk_dead);
    memset(blk_hp, 0, sizeof blk_hp);
    for (int i = 0; i < nenemies; i++) {
        Enemy *e = &enemies[i];
        if (ev_off[i] & EV_FREE)
            continue;
        combat_remove(&e->cc);
        ai_reset(&e->ai);  /* the goal tree back to the pool (place() memsets the slot) */
        unsigned char r[ENEMY_REC];
        memcpy(r, e->rec, sizeof r);
        n += e->cc.dead;
        place(e->ct, r, i, e->block, e->seed_i);
    }
    printf("enemy: respawn: %d characters, %d were dead, %d goals in use\n", nenemies, n, ai_goals_in_use());
}

void enemy_block_remove(int block)
{
    if (block <= 0)
        return;
    for (int i = 0; i < nenemies; i++) {
        Enemy *e = &enemies[i];
        if (e->block != block || (ev_off[i] & EV_FREE))
            continue;
        slot_free(i);
    }
    blk_on[block] = 0;
    memset(blk_hp[block], 0, sizeof blk_hp[block]);  /* DSR: a map that unloads comes back at full HP */
    ent_gen++;
    while (nenemies && (ev_off[nenemies - 1] & EV_FREE))
        nenemies--;
    npc_block(block, 0);
    printf("enemy: block %d off: %d slots, %d goals in use, RAM free %uK\n", block, nenemies, ai_goals_in_use(),
           enemy_ram_free() >> 10);
}

/* a type the player is near enough to load that is neither in nor loading, with room for it */
int (*enemy_load_gate)(const char *key);

/* a type's name in traces and enemy_load_gate: "c2540@" + its pack directory (same-name types of two blocks differ) */
static const char *type_key(const ChrType *t)
{
    static char k[48];
    snprintf(k, sizeof k, "%.8s@%s", t->name, t->dir ? t->dir : "");
    return k;
}

static int wants_load(const ChrType *t)
{
    if (enemy_load_gate)  /* a replay: resident exactly while the recording had it (enemy.h) */
        return !t->loaded && t != job_t && enemy_load_gate(type_key(t));
    return !t->loaded && t->near_d < LOAD_DIST && t != job_t && frame >= t->retry &&
           /* + pages the streamer borrowed: they go back when the load needs them (mapstream_heap_release) */
           enemy_ram_free() + (mapstream_stats.lent_kb << 10) >= STREAM_RAM_FLOOR + 2 * t->model_raw;
}

static int wants_unload(const ChrType *t)
{
    return t->loaded && (enemy_load_gate ? !enemy_load_gate(type_key(t)) : t->near_d > UNLOAD_DIST);
}

/* Load the types whose placements came within LOAD_DIST, one at a time in the background, the nearest first (also
 * on the first frame: loaded there at once, the 8 Firelink types kept the ISO's boot loading screen up 10.5 s longer);
 * free the ones beyond UNLOAD_DIST. A placement whose type is not in yet is not active: no AI, no combat body, not
 * drawn (enemy_update `on`), so the types near the spawn appear over the first seconds (TECH_DEBT load-6) */
static void stream_types(const Player *pl)
{
    for (int i = 0; i < ntypes; i++)
        types[i].near_d = 1e9f;
    for (int i = 0; i < nenemies; i++) {
        Enemy *e = &enemies[i];
        /* 3D: a placement on a level far above / below (the Burg under Firelink's bonfire, 32-41 m lower) does not hold
         * its type's model in RAM (2026-11-01: xz kept c2500 + c3491 loaded at the bonfire, 0.85 MB) */
        float d = sqrtf((e->pos.x - pl->pos.x) * (e->pos.x - pl->pos.x) + (e->pos.y - pl->pos.y) * (e->pos.y - pl->pos.y) +
                        (e->pos.z - pl->pos.z) * (e->pos.z - pl->pos.z));
        if (d > LAZY_LOAD_DIST && (ev_off[i] || !dg_mask_shown(e->block, e->dg)))
            continue;
        if (e->dead_t <= CORPSE_TIME && d < e->ct->near_d)
            e->ct->near_d = d;
    }
    head_poll();
    job_poll();
    for (int i = 0; i < ntypes; i++)  /* WORLD_CHR_LITE: let go by its last block, now out */
        if (types[i].doomed && !types[i].loaded && job_t != &types[i])
            type_kill(&types[i]);
    ChrType *next = NULL;
    for (int i = 0; i < ntypes; i++) {
        ChrType *t = &types[i];
        if (wants_unload(t)) {
            unload_model(t);
            printf("enemy: %.5s unloaded, RAM free %uK, VRAM free %d\n", t->name, enemy_ram_free() >> 10,
                   r_vram_avail(gsg));
        } else if (wants_load(t) && (!next || t->near_d < next->near_d)) {
            next = t;
        }
    }
    if (next && !job_t)
        job_begin(next);
}

int enemy_trace_lines(char *buf, int cap, unsigned frame)
{
    int n = 0;
    for (int i = 0; i < nenemies && n < cap - 160; i++) {
        const Enemy *e = &enemies[i];
        if (!e->ct->loaded)
            continue;
        n += snprintf(buf + n, cap - n, "%u %d %.4f %.4f %.4f %.4f %d/%d %d %d %d %d %d %.1f %.1f\n", frame, e->entity, e->pos.x,
                      e->pos.y, e->pos.z, e->yaw, e->esd.prog && e->esd.prog->ngroups > 0 ? e->esd.cur[0] : -1,
                      e->esd.prog && e->esd.prog->ngroups > 1 ? e->esd.cur[1] : -1, e->ai.state, e->act, e->cc.hp, e->om.level,
                      dg_mask_shown(e->block, e->dg), e->home.x, e->home.z);
    }
    return n;
}

int enemy_trace_types(char *buf, int cap, unsigned frame)
{
    int n = snprintf(buf, cap, "%u T", frame);
    for (int i = 0; i < ntypes && n < cap - 48; i++)
        if (types[i].loaded)
            n += snprintf(buf + n, cap - n, " %s", type_key(&types[i]));
    return n + snprintf(buf + n, cap - n, "\n");
}

int enemy_stream_settled(void)
{
    if (job_t || hjob_ts[0] || hjob_ts[1] || hjob_ts[2] || hjob_ts[3])
        return 0;
    for (int i = 0; i < ntypes; i++)  /* (WORLD_CHR_LITE: a placed block's heads first) */
        if (types[i].stub && types[i].refs > 0 && !types[i].dead && frame >= types[i].retry)
            return 0;
    for (int i = 0; i < ntypes; i++)
        if (wants_load(&types[i]))
            return 0;
    return 1;
}

int enemy_near_loaded(V3 p, float r)
{
    for (int i = 0; i < nenemies; i++)
        if (!ev_off[i] && enemies[i].dead_t <= CORPSE_TIME && !enemies[i].ct->loaded && !enemies[i].ct->dead &&
            v3dist(enemies[i].pos, p) < r)
            return 0;
    return 1;
}

/* ---- update ---- */

/* Root-motion sample of the action anim at time t (x, z, yaw in model space, linear between 30 fps samples) */
static void root_at_info(const Enemy *e, int info, float t, float *o)
{
    const ChrAnim *a = &e->ct->anims[info - 1];
    if (!a->nroot) {
        o[0] = o[1] = o[2] = 0;
        return;
    }
    float f = t * 30;
    if (f < 0)
        f = 0;
    if (f > a->nroot - 1)
        f = a->nroot - 1;
    int i = (int)f, j = i + 1 < (int)a->nroot ? i + 1 : i;
    float k = f - i;
    for (int c = 0; c < 3; c++)
        o[c] = e->ct->root[a->first_root + i][c] * (1 - k) + e->ct->root[a->first_root + j][c] * k;
}

/* Where in an anim its root motion starts to count: one that blends in moves its character by weight / 0.025 of its
 * first 60 Hz frame while the blend's weight (a smoothstep over the blend time) is under that (LIVE, 2026-12-31: 104 starts of
 * turns, walks and attacks over 0.267 s move 0.448 of it; one over 0.167 s, and one without a blend, all of it) */
#define ROOT_WEIGHT 0.025f
#define TURN_BLEND 0.25f  /* s: the anim pool's blend into a turn or locomotion anim (LIVE: 602 from 0, 200 from 603) */
static float root_start(float blend)
{
    const float x = blend > TAE_DT ? TAE_DT / blend : 1, w = x * x * (3 - 2 * x);
    return w < ROOT_WEIGHT ? (1 - w / ROOT_WEIGHT) * TAE_DT : 0;
}

/* The anim's own blend time (TAE event 16), which wins over the ESD command's (LIVE, as the player's: player_esd.c) */
static float blend_of(const Enemy *e, int info, float other)
{
    const float b = info ? e->ct->anims[info - 1].blend : -1;
    return b > 0 ? b : other;
}

/* A step of a clip's root motion, r0 to r1, seen from the way the clip itself faces at r0: what its character does along its own
 * facing (LIVE: the dog's turn 602, which goes 0.33 m aside and 0.26 m back while it turns 90 deg, at any share of that turn) */
static void root_local(const float *r0, const float *r1, float *dx, float *dz)
{
    const float c = cosf(r0[2]), s = sinf(r0[2]), x = r1[0] - r0[0], z = r1[1] - r0[1];
    *dx = c * x - s * z, *dz = s * x + c * z;
}

static void root_at(const Enemy *e, float t, float *o)
{
    root_at_info(e, e->act_info, t, o);
}

/* the weight of an anim t s into its blend */
static float fade_in(float t, float blend)
{
    const float x = t < blend ? t / blend : 1;
    return x * x * (3 - 2 * x);
}


/* Root height of the action anim at time t (m above its start; 0 for anims without one) */
static float root_y_at(const Enemy *e, float t)
{
    const ChrAnim *a = &e->ct->anims[e->act_info - 1];
    if (a->first_y < 0 || !a->nroot || !e->ct->root_y)
        return 0;
    float f = t * 30;
    if (f < 0)
        f = 0;
    if (f > a->nroot - 1)
        f = a->nroot - 1;
    int i = (int)f, j = i + 1 < (int)a->nroot ? i + 1 : i;
    float k = f - i;
    const float *y = e->ct->root_y + a->first_y;
    return y[i] * (1 - k) + y[j] * k;
}

/* A move this frame: added to the character's desired displacement, which its proxy takes in one update (px_step).
 * walking: the AI's own locomotion, which stops at a ledge (DSR's AI keeps to the navmesh: px_step undoes a walk that
 * leaves the ground); root motion and knockback can carry it off one, and it falls. */
/* wall check: which kind of move is running (the move_by callers set it; wall_check names them on a hit) */
#define WC_H 1.0f        /* m above the feet: above kerbs and steps, below every character's top */
#define WC_FALL_M 4.0f  /* m: a landing this far below where it left the ground is logged ("enemy: fell") */
enum { MV_ROOT = 1, MV_WALK = 2, MV_SEP = 4, MV_AIR = 8, MV_FALL = 16, MV_GROUND_LOST = 32, MV_NO_FLOOR = 64, MV_LEASH = 128 };
static unsigned mv_tag;

/* ENEMY_WALLS (Burg plan B7, Ame's report 2026-11-09: enemies through the walls on the stairs after the Firelink ->
 * Burg tunnel). On the ISO the hollows there chasing the player went past the end of their navmesh by their attacks'
 * root motion, through a stair railing the exported collision lacks, and fell 5-20 m (tests/iso_burg_walls.txt,
 * "enemy: fell" lines). A grounded character that stands on its block's navmesh keeps to it: a move that ends more
 * than LEASH_M from the last point it stood on a block's mesh, off every mesh, is refused (px_step), as a walk at a ledge is.
 * Exempt: a character in a damage reaction (the player's
 * hits still knock it off ledges, as in DSR); from the mesh rule, one placed off the mesh or on a block without one. ASSUMED (DSR's character proxy and AI keep
 * enemies on walkable space by rules not decoded; TECH_DEBT enemy-21) */
#define LEASH_M 1.0f
static int leash_ok(Enemy *e, const float p[3], int on_floor)
{
    float o[3] = {e->pos.x, e->pos.y, e->pos.z};
    if (nav_here(e->nav_blk, o) >= 0)
        e->leash = e->pos, e->leash_ok = 1;
    if (e->damaged)
        return 1;
    if (!on_floor)
        return 0;  /* off a ledge by its own move (on the mesh or not: hollows placed on the Burg stairs fell 11-13 m) */
    if (!e->leash_ok)
        return 1;
    if (nav_here(e->nav_blk, p) >= 0)
        return 1;
    float x = p[0] - e->leash.x, z = p[2] - e->leash.z;
    return x * x + z * z <= LEASH_M * LEASH_M;
}

/* AI_PERCEPT sight line (DSR FUN_140618a60 casts against the world collision, filter 0x28): seen when no solid
 * triangle lies between the two points */
static int sight_line(V3 from, V3 to)
{
    float a[3] = {from.x, from.y, from.z}, b[3] = {to.x, to.y, to.z};
    ColHit hit;
    return !col_ray(a, b, COL_SOLID, &hit);
}

/* MOVE_PROF: the frame's moves (move_by: added up) and the proxy updates (px_step) */
static unsigned mp_sub[4];  /* MOVE_PROF: ticks in the proxy updates / the leash (nav) */
static unsigned mp_px[2][3];  /* MOVE_PROF: proxy updates [lifted, +0x6D][ran, skipped still, ticks] */
static int move_by(Enemy *e, float dx, float dz, int walking)
{
    (void)walking;
    e->wc_moves |= mv_tag | (e->air ? MV_AIR : 0);
    e->pw[0] += dx, e->pw[2] += dz;
    return 1;
}

/* MOVE_PROF (Burg plan B9 polish): "enemy: moves" every 120 frames, per kind of
 * move (root motion, walk, separation push, airborne): calls, EE ms and wall contacts per frame, and how many of the
 * calls moved under 1 mm, to see what in the logic pass's "move" part costs at the Burg bonfires */
static unsigned mp_n[5], mp_t[5], mp_c[5], mp_tiny[5], mp_frames, mp_last = ~0u;
static int move_prof(Enemy *e, float dx, float dz, int walking)
{
    if (mp_last != frame) {
        mp_last = frame;
        if (++mp_frames == 120) {
            static const char *nm[5] = {"root", "walk", "sep", "air", "other"};
            printf("enemy: moves per frame (calls / ms / contacts / under 1 mm):");
            for (int i = 0; i < 5; i++)
                printf(" %s %.1f / %.2f / %.1f / %.1f", nm[i], mp_n[i] / 120.0f, mp_t[i] / 120.0f / 294912.0f,
                       mp_c[i] / 120.0f, mp_tiny[i] / 120.0f);
            static unsigned g0, l0, b0;
            printf(" | ms proxy %.2f leash %.2f | px lifted %.1f ran %.1f still %.2f ms, 6D %.1f ran %.1f still %.2f ms"
                   " | cache gathers %.2f expired %.2f bytes %.0f\n",
                   mp_sub[0] / 120.0f / 294912.0f, mp_sub[1] / 120.0f / 294912.0f, mp_px[0][0] / 120.0f,
                   mp_px[0][1] / 120.0f, mp_px[0][2] / 120.0f / 294912.0f, mp_px[1][0] / 120.0f, mp_px[1][1] / 120.0f,
                   mp_px[1][2] / 120.0f / 294912.0f, (col_cache_gathers - g0) / 120.0f, (col_cache_lost - l0) / 120.0f,
                   col_cache_gathers > g0 ? (col_cache_bytes - b0) / (float)(col_cache_gathers - g0) : 0.0f);
            g0 = col_cache_gathers, l0 = col_cache_lost, b0 = col_cache_bytes;
            memset(mp_px, 0, sizeof mp_px);
            memset(mp_sub, 0, sizeof mp_sub);
            memset(mp_n, 0, sizeof mp_n), memset(mp_t, 0, sizeof mp_t), memset(mp_c, 0, sizeof mp_c);
            memset(mp_tiny, 0, sizeof mp_tiny), mp_frames = 0;
        }
    }
    int i = e->air ? 3 : mv_tag == MV_ROOT ? 0 : mv_tag == MV_WALK ? 1 : mv_tag == MV_SEP ? 2 : 4;
    int c0 = col_contacts;
    unsigned t0 = lpass_now();
    int r = move_by(e, dx, dz, walking);
    mp_t[i] += lpass_now() - t0, mp_n[i]++, mp_c[i] += (unsigned)(col_contacts - c0);
    mp_tiny[i] += dx * dx + dz * dz < 1e-6f;
    return r;
}
#define move_by move_prof


/* The ground under a character at (x, z), its feet from top down to bottom (a warp's landing spot): where DSR's
 * character proxy's ground sweep holds it, a sphere of COL_SWEEP_K x its radius (col_sphere_floor). Live (2026-12-24, the hollows' paths
 * of nine DSR takes on Firelink's slope fed to the port's proxy, 6,863 moving frames): the proxy gives DSR's height to
 * 1.9 mm (mean; p95 3.3 mm), the sphere alone 2.4 mm (p95 7 mm), the old point floor (col_floor) 2.0 cm lower (p95
 * 3.9 cm, up to 15 cm). The player's own path there: the proxy 2.0 mm too (the port's collision grid). The sphere's
 * radius follows the character's: ChrProxy+0x228 is the hit radius (LIVE: 0.1, 0.4, 0.6 m, enematk/pxprobe.py) */
static int enemy_floor(const Enemy *e, float x, float z, float top, float bottom, unsigned mask, ColHit *hit)
{
    return col_sphere_floor(x, z, top, bottom, COL_SWEEP_K * e->var->radius, mask, hit);
}

/* A frame's root motion out of an action (LIVE, 2027-01-01, hollows, the Butcher, the dog: walks, turns, stops, to 0.1 mm a frame).
 * Every anim still in the blend moves it by its weight over the sum of the weights: the new one, the loops before it, which run on,
 * and the action, which holds its last step. An old one fades from the weight it had, over the blend time of the one that took over.
 * info: the walk, turn or stand of this frame; again: the same one from its start. A guard raised or lowered counts twice, and the
 * walk that is replaced meanwhile as if it were whole (LIVE, the hollow of Burg, once).
 * Before its first action an enemy has all of a new walk's or turn's way at once instead (root_start, LIVE) */
static void mix_move(Enemy *e, int info, int loop, int again, float dt, int walk)
{
    const int on = e->mix_frame == e->updates, out = !on && e->act_frame == e->updates;  /* an action moved it on the last frame */
    if (!on)
        e->nmix = 0;
    e->mix_frame = e->updates + 1;
    if (out || !e->nmix || e->mix[0].info != info || again) {
        const float blend = blend_of(e, info, TURN_BLEND);
        if (out) {
            e->nmix = 2, e->mix[1].info = 0, e->mix[1].w = e->act_twice ? 2 : 1;
            e->mix[1].step[0] = e->act_step[0], e->mix[1].step[1] = e->act_step[1];
        } else if (e->nmix) {
            const int whole = e->nmix > 1 && e->mix[1].info == 0 && e->mix[1].w > 1;
            const float w = whole ? 1 : e->nmix > 1 ? fade_in(e->mix[0].age, e->mix[0].blend) : 1;
            e->nmix = e->nmix < MIX_MAX ? e->nmix + 1 : MIX_MAX;
            memmove(&e->mix[1], &e->mix[0], (e->nmix - 1) * sizeof e->mix[0]);
            e->mix[1].w = w;
        } else
            e->nmix = 1;
        if (e->nmix > 1)
            e->mix[1].age = 0, e->mix[1].blend = blend;
        e->mix[0].info = info, e->mix[0].loop = loop;
        e->mix[0].t = e->mix[0].age = 0, e->mix[0].blend = blend;
    }
    const int n = (int)ceilf(dt / TAE_DT - 0.01f);  /* (60 Hz steps, or as near as the frame divides) */
    const float h = dt / (n > 0 ? n : 1);
    float dx = 0, dz = 0, dy = 0;
    for (int i = 0; i < n; i++) {
        float x = 0, z = 0, y = 0, sum = 0;
        for (int k = 0; k < e->nmix; k++) {
            e->mix[k].age += h;
            const float f = fade_in(e->mix[k].age, e->mix[k].blend), w = k ? e->mix[k].w * (1 - f) : f;
            sum += w;
            if (!e->mix[k].info) {
                x += w * e->mix[k].step[0] * (h / TAE_DT), z += w * e->mix[k].step[1] * (h / TAE_DT);
                continue;
            }
            const float len = e->ct->anims[e->mix[k].info - 1].length;
            float r0[3], r1[3], a, b;
            root_at_info(e, e->mix[k].info, e->mix[k].t, r0);
            e->mix[k].t += h;
            if (e->mix[k].loop && len > 0 && e->mix[k].t > len) {
                root_at_info(e, e->mix[k].info, len, r1);
                root_local(r0, r1, &a, &b);
                x += w * a, z += w * b, y += w * (r1[2] - r0[2]);
                e->mix[k].t -= len;
                root_at_info(e, e->mix[k].info, 0, r0);
            }
            root_at_info(e, e->mix[k].info, e->mix[k].t, r1);
            root_local(r0, r1, &a, &b);
            x += w * a, z += w * b, y += w * (r1[2] - r0[2]);
        }
        if (sum > 0)
            dx += x / sum, dz += z / sum, dy += y / sum;
        while (e->nmix > 1 && e->mix[e->nmix - 1].age > e->mix[e->nmix - 1].blend - TAE_EPS)
            e->nmix--;
    }
    e->yaw = wrap(e->yaw + dy * e->share);
    const float c = cosf(e->yaw + PI), s = sinf(e->yaw + PI);
    mv_tag = walk ? MV_WALK : MV_ROOT;
    if (walk || dx != 0 || dz != 0)
        move_by(e, c * dx + s * dz, -s * dx + c * dz, walk);
}

/* One proxy update a frame (DSR's ChrProxy update, pxproxy.c) on the frame's desired displacement (e->pw): the map,
 * the other characters' capsules (px_list), gravity, the slope slide, the ground sweep. A TAE IGNORE_GRAVITY window
 * (flag 27) is the proxy's +0x1F2 (no gravity, the root motion's height moves it, held off the ground it nears), read a
 * frame late as the player's (FUN_14032FC90); the TAE's gravity ramp (type 27, +0x1E4) is not read for enemies: 1
 * (enemy-29). The enemy's proxy: the player's Havok values with its own capsule (NpcParam hit radius / height) and
 * +0x23C bit 0x20 clear (no headroom cast, no anti-tunnel cast), LIVE 2026-12-24 (enematk/pxprobe.py: every Firelink
 * character); hollow A's recorded proxy (enematk takes/px/lk_a_s1: 596 updates, walks, attacks, contacts with the
 * player) replays in havok/model.py to under 0.1 mm per update, pxproxy.c to 0.005 mm of the model.
 * walking: a walk that leaves the ground undoes the update (the AI's ledge rule), and so does the leash (leash_ok,
 * enemy-21) for a walk or root motion from the ground; a move off the ground over a world block still loading
 * (world_wait) waits, as the player's. Returns 1 when a walk was undone. */
#define PX_FOLLOW 0.5f  /* m: moved this far at most since its last update (a warp's settle), the proxy follows */
static int px_step(Enemy *e, float dt, int walking)
{
    const int i = (int)(e - enemies);
    PxProxy *p = &enemy_px[i];
    float w[3] = {e->pw[0], e->pw[1], e->pw[2]};
    e->pw[0] = e->pw[1] = e->pw[2] = 0;
    const int ng = e->act >= 0 && e->act_info && !act_ended(e) && in_window(e, F_NO_GRAVITY);
    const unsigned st0 = e->px_ng ? PX_ST_1F2 : 0, st1 = ng ? PX_ST_1F2 : 0;
    e->px_ng = (unsigned char)ng;
    if (e->ev && e->ev->no_maphit) {  /* 2004[31]: through the map */
        e->pos.x += w[0], e->pos.y += w[1], e->pos.z += w[2];
        e->px_live = 0;
        return 0;
    }
    const float ex = e->pos.x - p->feet[0], ey = e->pos.y - p->feet[1], ez = e->pos.z - p->feet[2];
    if (e->px_live && (fabsf(ex) > 1e-3f || fabsf(ey) > 1e-3f || fabsf(ez) > 1e-3f) && fabsf(ex) < PX_FOLLOW &&
        fabsf(ey) < PX_FOLLOW && fabsf(ez) < PX_FOLLOW)
        p->feet[0] = e->pos.x, p->feet[1] = e->pos.y, p->feet[2] = e->pos.z;
    if (!e->px_live || fabsf(p->feet[0] - e->pos.x) > 1e-3f || fabsf(p->feet[1] - e->pos.y) > 1e-3f ||
        fabsf(p->feet[2] - e->pos.z) > 1e-3f) {  /* placed, warped, respawned: afresh there */
        const float at[3] = {e->pos.x, e->pos.y, e->pos.z};
        px_init(p, at);
        px_shape(p, e->var->radius > 0 ? e->var->radius : 0.4f, e->var->height > 0 ? e->var->height : 1.5f, 0);
        p->grounded = !e->air;
        p->hvel[1] = e->air ? e->vy : 0;
        e->px_live = 1;
    }
    /* the leash (enemy-21) on the character's own moves, a walk or root motion, from the ground */
    const int guard = !e->air && (walking || (e->wc_moves & MV_ROOT)) && (w[0] != 0 || w[2] != 0);
    /* ChrProxy+0x6D (FUN_140379880 -> FUN_1402BB020): an omitted character (its update-omission level, ChrIns+0x164,
     * not 0: omit.c's) takes the cheaper update - no lift, no sweep, Havok's checkSupport, extra down friction 1.
     * LIVE 2026-12-24: the Firelink rat at level 5 had it, the hollows at 0 not; hollow A forced into it
     * ([0x141C749D0] 1, enematk takes/px/f6d: 597 updates) follows havok/model.py --unlifted to the update */
    p->unlifted = CHR_OMIT && e->om.level != 0;
    /* a turn anim's share (ChrProxy+0x1C0, FUN_1402BB460): the feet follow the update's result that much */
    p->follow = e->share;
    static PxProxy before;
    if (guard)
        before = *p;
    const float old[3] = {p->feet[0], p->feet[1], p->feet[2]};
    int n60 = (int)(dt * 60.0f + 0.5f);
    n60 = n60 < 1 ? 1 : n60 > 4 ? 4 : n60;
    /* CONCESSION (enemy-29, Evan 2026-12-25): a full-rate character takes 30 Hz updates, one a frame at 30 fps, each over two of DSR's
     * 60 Hz updates (the displacement summed, dt 1/30, the +0x1F2 state of either). DSR runs 60 Hz updates. */
    int n = (n60 + 1) / 2, merged = n < n60;
    /* an omitted character's run (omit.c: the time since its last update) is ONE proxy update over all of it, as DSR
     * (LIVE: the Firelink rat on +0x6D, enematk takes/px/rat: ChrProxy+0x100, the update count, steps every 5th frame
     * and the carried velocity is gravity x 5/60) */
    if (CHR_OMIT && e->om.level > 0)
        n = 1, merged = 0;
    /* the lean's step per update: DSR's tenth per 60 Hz update, compounded over a merged update's share */
    const float lean_k = merged ? 1.0f - powf(0.9f, (float)n60 / n) : 0.1f;
    p->share = merged ? (float)n60 / n : 1.0f;  /* (its slide and air decays likewise: pxproxy.c per_update) */
    unsigned t0 = lpass_now();
    px_chars(px_list, nenemies + px_player_ok, i, e->var->chr_layer);
    px_bodies(px_bones[px_bones_cur], npx_bones[px_bones_cur]);
    p->bones_gate = e->var->chr_layer != PX_LAYER_BIG;  /* (a big creature is in the list whenever it has bodies) */
    for (int k = 0; k < n; k++) {
        const float wk[3] = {w[0] / n, w[1] / n, w[2] / n};
        unsigned tk = lpass_now();
        px_update(p, wk, 0, dt / n, 0, 1.0f, k == 0 ? (merged ? st0 | st1 : st0) : st1, COL_CHAR_ENEMY);
        mp_px[p->unlifted][p->ran ? 0 : 1]++, mp_px[p->unlifted][2] += lpass_now() - tk;
        if (e->var->undulate) {
            /* the lean to the ground (ChrProxy+0x0, LIVE 2026-12-25: the Burg rat on a 17 deg slope, enematk
             * takes/px/rat2, 586 of 600 updates to 1e-6 rad, all to 5e-5): a tenth of the way each update to the slope
             * along its facing, from this update's ground normal (+0x190) and the yaw before the frame's turn */
            const float nf = p->gn[0] * sinf(e->yaw) + p->gn[2] * cosf(e->yaw), mx = e->var->undulate * (PI / 180);
            e->pitch += lean_k * (-atan2f(nf, p->gn[1]) - e->pitch);
            e->pitch = e->pitch > mx ? mx : e->pitch < -mx ? -mx : e->pitch;  /* (maxUndurationAng: ASSUMED on the lean,
                                                                                * the take's targets past 30 deg not cut) */
            static unsigned char lean_logged[MAX_ENEMIES];
            if (test_active() && fabsf(e->pitch) > 0.1f && !lean_logged[i]++)
                printf("enemy: %s entity %d leans %.1f deg (ground n.y %.3f)\n", e->ct->name, e->entity,
                       e->pitch * (180 / PI), p->gn[1]);
        }
    }
    px_chars(NULL, 0, -1, 0);
    px_bodies(NULL, 0);
    mp_sub[0] += lpass_now() - t0;
    if (guard) {
        unsigned t1 = lpass_now();
        const int leash = leash_ok(e, p->feet, p->grounded);
        mp_sub[1] += lpass_now() - t1;
        if ((walking && !p->grounded) || !leash) {
            e->wc_moves |= p->grounded ? MV_LEASH : MV_NO_FLOOR;
            *p = before;
            return walking;
        }
    }
    if (!p->grounded && world_wait(p->feet)) {  /* over a world block still loading (src/world.c): wait there */
        p->feet[0] = old[0], p->feet[1] = old[1], p->feet[2] = old[2];
        p->hvel[0] = p->hvel[1] = p->hvel[2] = 0;
        e->wc_moves |= MV_NO_FLOOR;
        return 0;
    }
    ColHit hit;
    const int lethal = p->feet[1] < old[1] && col_floor(p->feet[0], p->feet[2], old[1], p->feet[1], COL_DEATH, &hit);
    if (lethal) {  /* a kill plane / lethal fall triangle crossed: it dies there */
        p->feet[1] = hit.y, p->grounded = 1;
        p->hvel[0] = p->hvel[1] = p->hvel[2] = 0;
    }
    const int was_air = e->air;
    e->pos = v3(p->feet[0], p->feet[1], p->feet[2]);
    e->vy = p->hvel[1];
    if (was_air)
        e->wc_moves |= MV_FALL;
    if (p->grounded) {
        sp_ground(&e->cc, p->gmat);
        if (was_air) {  /* landed: the player's fall damage as a share of its HP (ASSUMED for enemies, 5 m .. 20 m) */
            if (test_active() && e->fall_y0 - e->pos.y > WC_FALL_M)  /* a long fall: from where, by what move */
                printf("enemy: fell %d %s entity %d block %d %.1f m to %.2f %.2f %.2f (left the ground at y %.2f), "
                       "moves%s%s%s r %.2f\n", e->index, e->ct->name, e->entity, e->block,
                       (double)(e->fall_y0 - e->pos.y), (double)e->pos.x, (double)e->pos.y, (double)e->pos.z,
                       (double)e->fall_y0, e->wc_moves & MV_ROOT ? " root" : "", e->wc_moves & MV_WALK ? " walk" : "",
                       e->wc_moves & MV_GROUND_LOST ? " ledge" : "", (double)e->var->radius);
            const float rate = lethal ? 1 : combat_fall_rate(e->fall_y0 - e->pos.y);
            if (rate > 0 && !e->cc.dead) {
                e->cc.hp -= (int)ceilf(rate * e->cc.hp_max);
                if (e->cc.hp <= 0)
                    e->cc.hp = -1, e->cc.dead = 1;
            }
        } else if (lethal && !e->cc.dead)
            e->cc.hp = -1, e->cc.dead = 1;
        e->air = 0;
    } else {
        if (!was_air) {
            e->air = 1, e->fall_y0 = old[1];
            e->wc_moves |= MV_GROUND_LOST;
            if (test_active())  /* which move took it off the ground, and where */
                printf("enemy: left the ground %d %s at %.2f %.2f %.2f by %s\n", e->index, e->ct->name,
                       (double)e->pos.x, (double)e->pos.y, (double)e->pos.z,
                       e->wc_moves & MV_ROOT ? "root motion" : e->wc_moves & MV_WALK ? "walk" : "?");
        }
        if (e->pos.y < FALL_KILL_Y && !e->cc.dead)
            e->cc.hp = -1, e->cc.dead = 1;
    }
    return 0;  /* (px_list keeps its last-frame place: the other enemies see it there, LIVE) */
}

/* The way to dest over the navmesh: where to walk now. Planned to where dest is when the order is new, and again only once dest
 * has moved NAV_MOVED m from there (5 m for one over 30 m away) and NAV_HOLD s have gone by (READ: FUN_1405E05C0; LIVE: the
 * Butcher's heading with the player going round it changes each 2.00 m), or once it has got there (ASSUMED); so an enemy walks to
 * where somebody was, not where they are. Between plans it goes along the way it has (nav_follow). At most NAV_SEARCH_MAX
 * searches a frame (the others go on as they were). 0 = no navmesh here (walk straight). */
static int nav_route(Enemy *e, V3 dest, V3 *wp)
{
    static unsigned searched_frame;
    static int searches;
    if (searched_frame != frame)
        searched_frame = frame, searches = 0;
    const float from[3] = {e->pos.x, e->pos.y, e->pos.z}, to[3] = {dest.x, dest.y, dest.z};
    const V3 planned = v3(e->nav_dest[0], e->nav_dest[1], e->nav_dest[2]);
    const float dx = e->way.end[0] - from[0], dz = e->way.end[2] - from[2];
    const int there = e->way.n <= 0 && (e->way.more || (e->nav_t <= 0 && dx * dx + dz * dz < 0.25f * 0.25f));
    const int fresh = e->ai.mv_new || e->nav_late || (!e->nav_ok && e->nav_hold <= 0) || there
                      || (e->nav_hold <= 0 && v3dist(dest, planned) > (v3dist(dest, e->pos) > 30 ? 5 : NAV_MOVED));
    e->nav_late = fresh && searches >= NAV_SEARCH_MAX;  /* (the next frame then) */
    if (fresh && !e->nav_late) {
        const int before = nav_searches_total;
        memcpy(e->nav_dest, to, 12), e->nav_hold = NAV_HOLD;
        const int r = nav_plan(e->nav_blk, from, to, &e->way);
        searches += nav_searches_total - before;  /* (none for one that is on no mesh, or there already) */
        e->nav_ok = r > 0;
        e->nav_near = nav_reached(from, to, e->var->radius, e->var->height);  /* (so near that it just walks there) */
        ai_path(&e->ai, r == 0 || (r == 2 && !e->way.n));  /* (no navmesh here: straight on) */
        e->nav_t = r == 1 ? NAV_AGAIN : 0;
    }
    if (!e->nav_ok)
        return 0;
    float at[3];
    if (!nav_follow(from, e->var->radius, e->var->height, &e->way, at) && !e->nav_near &&
        nav_reached(from, at, e->var->radius, e->var->height))
        ai_way_over(&e->ai);
    *wp = v3(at[0], at[1], at[2]);
    return 1;
}

/* DSR's hit test of an enemy's attack (FUN_1403c8dd0 -> FUN_1403c6850, one call per hit shape per 60 Hz frame): on every
 * frame its AttackBehavior event is on (tae.h; live, shelf enematk, hardware traps on hollow A's 3000 / 3001 at the player:
 * 3000's window 0.8667-1.0333 tested at anim time 0.8833 ... 1.0500, 3001's 0.8000-0.9333 at 0.8167 ... 0.9500). Each test
 * casts the shape with this frame's orientation from the last test's place of its first dummy poly (the record's first
 * test: where it is, combat_cast) against the player's hit capsules on the drawn pose (combat_cast, player_first_part); the contact, the
 * damage sum and the HP write fall in one frame. A 30 Hz frame tests its two 60 Hz frames, the first at the action
 * clip's pose half way, placed half way between last frame's spot and this one's */
#define HIT_DT (1 / 60.0f)
static int hit_live(const ChrWin *w, float ts)
{
    return tae_in(w->start, w->end, ts);
}

#define HIT_REC 128  /* open hit records, every enemy together (a crowd's windows at once: 16 cycled each other out) */
static struct {  /* the open hit records' last shape ends: (enemy, action, window), tested last on `frame` */
    const Enemy *e;
    unsigned serial, frame;
    int win;
    float a[3], b[3];
} hit_rec[HIT_REC];

static void attack_sweeps(Enemy *e)
{
    if (e->act < 0 || !e->act_info || e->cc.dead)
        return;
    const ChrAnim *an = &e->ct->anims[e->act_info - 1];
    const Model *m = e->ct->model;
    float subs[2];
    int nsub = 0;
    if (e->act_prev_t >= 0 && e->act_t - e->act_prev_t > 1.5f * HIT_DT)
        subs[nsub++] = (e->act_prev_t + e->act_t) * 0.5f;
    subs[nsub++] = e->act_t;
    unsigned attack = 0;  /* the window of the attack's first shape: the shapes are tested in their order, the first that lands is the hit */
    for (unsigned i = 0; i < an->nwin; i++) {
        const ChrWin *w = &e->ct->wins[an->first_win + i];
        if (w->type == W_ATTACK)
            attack = i;
        if ((w->type != W_ATTACK && w->type != W_ATTACK_MORE) || (!hit_live(w, subs[0]) && !hit_live(w, subs[nsub - 1])))
            continue;
        /* (a record tested this frame or the last is open: never taken for another; the oldest other one is) */
        int r = -1, old = -1;
        for (int k = 0; k < HIT_REC; k++) {
            if (hit_rec[k].e == e && hit_rec[k].serial == e->act_serial && hit_rec[k].win == (int)i)
                r = k;
            else if ((!hit_rec[k].e || frame - hit_rec[k].frame > 1) && (old < 0 || hit_rec[k].frame < hit_rec[old].frame))
                old = k;
        }
        if (r < 0 && old < 0) {
            static int said;
            if (!said++)
                printf("enemy: all %d hit records open, a window waits\n", HIT_REC);
            continue;
        }
        int have = r >= 0 && hit_rec[r].frame + 1 == frame;
        if (r < 0)
            r = old, hit_rec[r].e = e, hit_rec[r].serial = e->act_serial, hit_rec[r].win = (int)i;
        CombatAttack atk = {.team = TEAM_ENEMY, .atk_param = w->atk_param, .phys = w->phys,
                            .atk_phys_rate = w->phys_rate,
                            .poise_dmg = w->poise, .damage_level = w->dmg_level,
                            .window = (e->index << 20) | ((e->act_serial & 0x3FFF) << 6) | (int)(attack & 63),
                            .el = {w->el[0], w->el[1], w->el[2]},
                            .el_rate = {1, 1, 1}, .attr = w->attr,
                            .stam_dmg = w->stam, .repel = w->repel, .unblockable = w->no_guard, .src = &e->cc,
                            /* live DSR (TECH_DEBT enemy-28): the hollows' 13000-13004 (animIdOffset 10000), flag 42
                             * over each AttackBehavior, hit the player x1.125 against the port's damage; the 3000s,
                             * without it, x1. The player has no damage parts: the part rate never replaces it */
                            .core = in_window_at(e, F_CORE, e->act_t), .core_rate = 1.125f,  /* (the hit's 60 Hz frame) */
                            .fx = {w->fx[0], w->fx[1], w->fx[2], w->fx[3], w->fx[4]},
                            .knock = w->knock};
        memcpy(atk.src_pos, &e->pos, 12);
        combat_attack_fx(&e->cc, w->category, &atk);
        for (int s = 0; s < nsub; s++) {
            const float ts = subs[s];
            if (!hit_live(w, ts)) {
                have = 0;
                continue;
            }
            atk.core = in_window_at(e, F_CORE, ts);  /* (each 60 Hz test's own frame) */
            float wa[12], wb[12];
            if (s + 1 < nsub) {  /* half way: the clip at ts, placed half way */
                BoneLocal pose[mdl_bones(m)];
                mdl_sample(m, e->act_slot, ts, e->act_loop, pose);
                /* (the action still blending in from what was drawn: the drawn pose's mix, half a step back) */
                const float bw = e->blend - (e->blend_time > 0 ? (e->act_t - ts) / e->blend_time : 1);
                if (bw < 1 && e->from) {
                    BoneLocal clip[mdl_bones(m)];
                    memcpy(clip, pose, sizeof clip);
                    mdl_blend(m, e->from, clip, bw, pose);
                }
                V3 p = v3((e->pos0.x + e->pos.x) * 0.5f, (e->pos0.y + e->pos.y) * 0.5f, (e->pos0.z + e->pos.z) * 0.5f);
                float yaw = e->yaw0 + wrap(e->yaw - e->yaw0) * 0.5f;
                mdl_bone_world(m, pose, p, yaw, w->bone_a, wa);
                mdl_bone_world(m, pose, p, yaw, w->bone_b, wb);
                lean(e->pitch, p, yaw, (float (*)[12])wa, 1), lean(e->pitch, p, yaw, (float (*)[12])wb, 1);
            } else {
                const float (*world)[12] = enemy_world(e, 1);
                memcpy(wa, world[w->bone_a], sizeof wa), memcpy(wb, world[w->bone_b], sizeof wb);
            }
            V3 pa = mdl_point(wa, w->a), pb = mdl_point(wb, w->b);
            float fa[3] = {pa.x, pa.y, pa.z}, fb[3] = {pb.x, pb.y, pb.z};
            int h = combat_cast(hit_rec[r].a, hit_rec[r].b, have, fa, fb, w->radius, &atk);
            if (test_active() && (e->test_act == e->act_serial + 1 || cv_RNG_LOG))
                printf("enemy: test %d t %.4f a %.4f %.4f %.4f b %.4f %.4f %.4f cast %d hit %d\n", e->index,
                       (double)ts, (double)fa[0], (double)fa[1], (double)fa[2], (double)fb[0], (double)fb[1],
                       (double)fb[2], have, h);
            memcpy(hit_rec[r].a, fa, 12), memcpy(hit_rec[r].b, fb, 12), have = 1;
            if (h)
                ev_chr_player_hit(e->entity);  /* EMEVD 4[01] with the player as target */
            if (h && test_active())
                printf("enemy: hit %d frame %u act %d t %.4f window %.4f-%.4f core %d\n", e->index, frame, e->act,
                       (double)ts, (double)w->start, (double)w->end, atk.core);
            hits_on_player += h, e->hit_player |= h;
            if (h)
                rng_u32("hit");  /* (FUN_140327AD0: one drawn by each hit that lands; what its low bit does is not known) */
        }
        hit_rec[r].frame = frame;
    }
}

/* EMEVD team types that fight the player: the exe's table by team type (0x141a2b033) */
static int team_hostile(int team) { return team >= 0 && team < 24 && (0x476EC8u >> team & 1); }

/* What events changed since the last frame (ev_chr.c) */
static void ev_apply(Enemy *e, int new_hit)
{
    EvChr *v = e->ev;
    if (new_hit)
        v->hit_t = 0;  /* only the player hits enemies */
    if (v->team != e->ev_team) {
        e->ev_team = v->team;
        e->hostile = v->team >= 0 ? team_hostile(v->team) : e->var->team_type != TEAM_NEUTRAL;
    }
    if (v->has_home)
        e->home = v3(v->home[0], v->home[1], v->home[2]);
    if (v->ai_logic > 0)
        e->think.logic = v->ai_logic;
    memcpy(e->ai.ev_req, v->ai_req, sizeof e->ai.ev_req);
    if (v->replan != e->ev_replan)
        e->ev_replan = v->replan, ai_replan(&e->ai, 0);
    if (v->rot_serial != e->ev_rot) {
        e->ev_rot = v->rot_serial;
        e->yaw = atan2f(v->rot_to[0] - e->pos.x, v->rot_to[2] - e->pos.z);  /* ASSUMED instant */
    }
    if (v->anim_reset != e->ev_reset) {
        e->ev_reset = v->anim_reset;
        e->act = -1, e->act_info = 0, e->sp_on = 0;
    }
    if (v->sp_serial != e->ev_sp) {
        e->ev_sp = v->sp_serial;
        if (v->sp[0] >= 0)
            start_action(e, v->sp[0], 0, 0.2f, 1), e->sp_on = 1;
        else if (e->sp_on) {  /* wait over: its cancel anim (the skeletons' 9061 getting up), or back to idle */
            e->sp_on = 0;
            if (v->sp[2] >= 0)
                start_action(e, v->sp[2], 0, 0.2f, 0);
            else
                e->act = -1, e->act_info = 0;
        }
    }
    if (v->force_serial != e->ev_force) {  /* 2003[18]: the event's anim from its start (a boss entry: AI off meanwhile) */
        e->ev_force = v->force_serial;
        e->sp_on = 0;
        start_action(e, v->force_anim, 0, 0.2f, v->force_loop);
        if (test_active())
            printf("enemy: event anim %d %s entity %d plays %d%s\n", e->index, e->ct->name, e->entity, v->force_anim,
                   e->act_info ? "" : " (not in its chr.bin)");
    }
    if (e->sp_on && new_hit) {  /* a hit ends the wait (its damage anim if it has one; ASSUMED) */
        e->sp_on = 0;
        if (v->sp[1] >= 0)
            start_action(e, v->sp[1], 0, 0.1f, 0);
    }
}

static int is_death_anim(int id) { return (id % 10000) >= 2200 && (id % 10000) < 2300; }

/* A ragdoll slot: a free one, else one at rest, else the oldest; its last owner keeps the pose it has */
static Ragdoll *rag_take(Enemy *e)
{
    int k = -1;
    for (int i = 0; i < RAG_POOL && k < 0; i++)
        if (!rag_owner[i])
            k = i;
    for (int i = 0; i < RAG_POOL && k < 0; i++)
        if (rag_pool[i].asleep)
            k = i;
    for (int i = 0; i < RAG_POOL; i++)
        if (k < 0 || (rag_owner[k] && !rag_pool[k].asleep && rag_pool[i].age > rag_pool[k].age))
            k = i;
    if (rag_owner[k])
        rag_owner[k]->rag = NULL;
    rag_owner[k] = e;
    return &rag_pool[k];
}

/* The death ragdoll. Starts at the death anim's TAE flag 12 window (or the anim's end), at once when the character
 * dies in the air, or 2.5 s after death when no death anim plays (killed mid-action); from then on the bodies drive
 * the pose. Returns 1 once started. */
static int dead_ragdoll(Enemy *e, float dt)
{
    ChrType *t = e->ct;
    if (!t->rag || !t->model || !e->cc.dead)
        return 0;
    if (!e->rag_done) {
        int death = e->act >= 0 && is_death_anim(e->act);
        if (!(e->air || (death && (in_window(e, F_RAGDOLL) || act_ended(e))) || (!death && e->dead_t > 2.5f)))
            return 0;
        int nb = mdl_bones(t->model);  /* on the stack (VLA): <= 21 KB at MDL_MAX_BONES, once per death */
        float prev[nb][12], bind[nb][12];
        BoneLocal tmp[nb];
        const float (*world)[12] = enemy_world(e, 1);
        if (e->act >= 0 && e->act_slot >= 0 && e->act_t > dt) {
            mdl_sample(t->model, e->act_slot, e->act_t - dt, e->act_loop, tmp);
            mdl_world(t->model, tmp, e->pos, e->yaw, prev);
            lean(e->pitch, e->pos, e->yaw, prev, nb);  /* (as world: no turn of its own in the start velocities) */
        } else
            memcpy(prev, world, sizeof prev);
        mdl_sample(t->model, -1, 0, 0, tmp);
        mdl_world(t->model, tmp, e->pos, e->yaw, bind);
        e->rag = rag_take(e);
        rag_start(e->rag, t->rag, t->nrag, (const float (*)[12])bind, world,
                  (const float (*)[12])prev, dt);
        if (e->air)  /* falling: keep the fall speed */
            for (int k = 0; k < e->rag->n; k++)
                e->rag->v[k][1] += e->vy;
        printf("enemy: %.5s %d ragdoll (%s, anim %d at %.2f s), %d bodies\n", t->name, e->entity,
               e->air ? "in the air" : !death ? "no death anim" : in_window(e, F_RAGDOLL) ? "flag 12" : "anim end",
               e->act, e->act_t, e->rag->n);
        e->rag_done = 1, e->air = 0;
    }
    if (e->rag && !e->rag->asleep) {
        rag_step(e->rag, dt);
        rag_pose(e->rag, t->model, e->pose, e->pos, e->yaw, e->pose);
        pose_changed(e);
        if (e->rag->asleep)
            printf("enemy: %.5s %d ragdoll at rest after %.1f s\n", t->name, e->entity, e->rag->age);
    }
    return 1;
}

/* The turn-in-place controller (NS_FRPG::EnemyTurnAnim at ChrCtrl+0x308; READ: its update around 0x14039D1A0, the
 * selector FUN_14039D030, set up by FUN_14037F7B0 / FUN_14039E8B0 / FUN_14039E0F0; LIVE: enematk takes px/t_*, rat2):
 * asked to face a yaw while it may turn in place (DSR's EnemyCtrl move request FUN_14037FB90 with its turn flag), a
 * character past the threshold angle (5 deg; 35 for moveType 4) plays a turn anim, MoveParam's turnL / trunR to 90 deg
 * (share = the angle / 90), largeTurnL / R past it (the angle / 180), whose root rotation and movement it takes x the
 * share (ChrProxy+0x1BC / +0x1C0: hollow A's 11.3 deg turn 602 moved its feet 0.1255 of each proxy update and turned
 * 0.196 rad); while one plays it plays on (with isMoveAnimWait: to 90 % of it); otherwise the plain turn at the
 * turn speed (turn_speed: TAE 224, else turnVellocity), its remainder under a step x the mode of the step before
 * (+0x2C from WalkAnim +0x1C8). "May turn in place": ChrCtrl+0x1B0 (FUN_140378D00) and WalkAnim not moving (+0x140
 * -1): LIVE +0x1B0 was 0 on every action frame of five takes (1,468) and 1 on every loco / turn one; its stamina term
 * (ChrIns+0x3F8 >= 1, +0x1F4 <= 0) is not modelled (its second value is not known). A large turn takes 606 past
 * 0.5 s of the move anim (WalkAnim +0x1B8) when the type has one (only c1200 does). */
#define TURN_TIE 1e-3f  /* deg: exactly the threshold turns (LIVE, the butcher: 175 to 180 deg) */
static float turn_len(const Enemy *e)
{
    return e->turn_info ? clip_over(e->ct->anims[e->turn_info - 1].length) : 0;
}

static void turn_end(Enemy *e)
{
    if (e->turn_id < 0)
        return;
    e->turn_id = -1;
    if (e->pose)
        memcpy(e->from, e->pose, pose_bytes(e));
    e->blend = 0, e->blend_time = TURN_BLEND;
}

/* what its reaction lets through of a push as it starts (combat_knock_step) */
static float knock_share(const Enemy *e)
{
    if (e->act < 0 || !e->act_info)
        return 1;
    const ChrAnim *a = &e->ct->anims[e->act_info - 1];
    for (unsigned i = 0; i < a->nwin; i++)
        if (e->ct->wins[a->first_win + i].type == W_KNOCK)
            return e->ct->wins[a->first_win + i].phys / 100.0f;
    return 1;
}

/* the turn speed (deg/s) now: the TAE 224 window of the current anim (the action, else the turn anim, else the
 * locomotion loop: DSR's latest-started anim's, LIVE the rat's walk 201 at 60 deg/s blending in under its 604),
 * else NpcParam turnVellocity (the -1 default, FUN_14038A3E0), `back` seconds ago */
static float turn_speed(const Enemy *e, float back)
{
    int info = 0;
    float t = 0;
    if (e->act >= 0 && e->act_info && !act_ended(e))
        info = e->act_info, t = e->act_t - back;
    else if (e->turn_id >= 0 && e->turn_info)
        info = e->turn_info, t = e->turn_t - back;
    else if (e->loco_info) {
        const float len = e->ct->anims[e->loco_info - 1].length;
        info = e->loco_info, t = len > 0 ? fmodf(e->loco_t > back ? e->loco_t - back : 0, len) : 0;
    }
    float speed = e->var->turn;
    if (info) {
        const ChrAnim *a = &e->ct->anims[info - 1];
        for (unsigned i = 0; i < a->nwin; i++) {  /* (the later one where two meet: LIVE, the dog's 702 from 180 to 30 deg/s) */
            const ChrWin *w = &e->ct->wins[a->first_win + i];
            if (w->type == W_TURN_SPEED && tae_in(w->start, w->end, t))
                speed = w->phys;
        }
    }
    return speed;
}

/* the turn anim for an angle (rad) and its share; -1: the plain turn */
static int turn_pick(const Enemy *e, float ang, float *share)
{
    const ChrVar *v = e->var;
    const float deg = fabsf(ang) * (180 / PI);
    *share = 1;
    if (deg > 90) {  /* (FUN_14039D030: DAT_141A2C138 90 deg; the share over DAT_1412CCC88 180) */
        int f6;  /* 606 instead past 0.5 s of the move anim (+0x38 = WalkAnim +0x1B8, FUN_14037FB90), if it has one */
        *share = deg / 180;
        return e->loco_since > 0.5f && v->turn_anim[4] >= 0 && anim_slot(e, v->turn_anim[4], &f6) >= 0 ? v->turn_anim[4]
                                                                                                          : v->turn_anim[ang > 0 ? 3 : 2];
    }
    *share = deg / 90;  /* (over DAT_14130D8CC 90) */
    return deg > v->turn_thr - TURN_TIE ? v->turn_anim[ang > 0 ? 1 : 0] : -1;
}

/* would it turn by an anim to face that way? */
static int turns_first(const Enemy *e, float face_yaw)
{
    float share;
    int full;
    const int anim = turn_pick(e, wrap(face_yaw - e->yaw), &share);
    return anim >= 0 && anim_slot(e, anim, &full) >= 0;
}

/* one 60 Hz step of the controller towards face_yaw; free_: it may start a turn anim. Returns 1 when the plain turn
 * runs this step (the caller turns it at turn_speed, the remainder under a step x the mode) */
static int turn_step(Enemy *e, float face_yaw, int free_)
{
    const ChrVar *v = e->var;
    const float ang = wrap(face_yaw - e->yaw), len = turn_len(e);
    const int playing = e->turn_id >= 0 && e->turn_t < len;
    const int near_end = v->turn_wait && playing && len > 0 && e->turn_t >= 0.9f * len;
    if (!near_end && playing)
        return 0;  /* (state 0: it plays on, the share applied) */
    if (!near_end && ((v->turn_keep && playing) || free_)) {
        float share;
        const int anim = turn_pick(e, ang, &share);
        int full, slot = anim >= 0 ? anim_slot(e, anim, &full) : -1;
        const ChrAnim *ai = slot >= 0 ? anim_info(e->ct, full) : NULL;
        if (slot >= 0 && ai) {  /* (state 1: the turn anim starts) */
            if (e->pose)
                memcpy(e->from, e->pose, pose_bytes(e));
            e->blend = 0, e->blend_time = TURN_BLEND;
            e->turn_id = anim, e->turn_slot = slot, e->turn_info = (int)(ai - e->ct->anims) + 1;
            e->turn_t = 0, e->turn_share = share;
            if (test_active())
                printf("enemy: turn anim %d %s entity %d anim %d share %.4f (%.1f deg)\n", e->index, e->ct->name,
                       e->entity, anim, (double)share, (double)(ang * (180 / PI)));
            return 0;
        }
    }
    turn_end(e);  /* (state 2: the turn anims stopped, the plain turn) */
    return 1;
}

/* A frame's turning, before its movement (LIVE: a turn of the same frame already turns the attack's root motion): NpcParam
 * turnVellocity, not inside TAE "disable turning" windows, by 60 Hz frames (a 30 Hz one has two), each with its own flag 7
 * and turn speed (live, two hollows' fight: 942 frames that turn, by last frame's flag; one test at 30 Hz lost half a
 * frame's turn at each edge, 2-3 deg) */
static void turn_frame(Enemy *e, const AiOut *o, float dt, int moving)
{
    if (!o->face || e->cc.dead) {
        e->turn_mode = 0;
        return;
    }
    const int n = dt > 1.5f * TAE_DT ? 2 : 1;
    const float h = dt / n;
    for (int k = 0; k < n; k++) {
        /* the turn-in-place controller (turn_step) when it stands; the plain turn otherwise */
        const int free_ = !moving && !e->air && (e->act < 0 || act_ended(e)) && (e->stood || e->turn_id >= 0);
        const float back = (n - 1 - k) * h + TAE_DT, d = wrap(o->face_yaw - e->yaw);
        const unsigned char mode = e->turn_mode;
        /* WalkAnim's turn-rate class of this step's remaining angle (FUN_1403A2700: over 75 deg/s x dt 3 / 4, over
         * 30 1 / 2; only with locomotion on, +0x160), for the next step's plain turn (EnemyTurnAnim +0x2C). Under a turn anim
         * too: a step or an attack out of it has the class of its last frame (LIVE, the dog's 703 out of 602) */
        if (e->loco_enabled) {
            const float ad = fabsf(d), q = h * (PI / 180);
            e->turn_mode = ad > 75 * q ? (d > 0 ? 4 : 3) : ad > 30 * q ? (d > 0 ? 2 : 1) : 0;
        }
        if ((free_ || e->turn_id >= 0) && !turn_step(e, o->face_yaw, free_))
            continue;
        /* (last frame's: tae.h; an action's first frame does not turn. LIVE: the hollow's first attack and its combo, the
         * butcher's step) */
        if (e->act >= 0 && !act_ended(e) && !act_lifts(e) && e->act_t - back < TAE_EPS && e->act_prev_t <= 0)
            continue;
        if (in_window_at(e, F_NO_TURN, e->act_t - back) || (e->no_turn && !k))
            continue;
        /* the plain turn (state 2): a full step at the turn speed, a remainder under it x the mode's factor
         * (LIVE, the rat's capture: 0.0216 -> 0.0378 in mode 4, -0.0167 -> -0.0208 in mode 1) */
        const float step = turn_speed(e, back) * (PI / 180) * h;
        const float mult = mode == 1 || mode == 2 ? 1.25f : mode == 3 || mode == 4 ? 1.75f : 1.0f;
        e->yaw = wrap(e->yaw + (fabsf(d) >= step && d != 0 ? copysignf(step, d) : d * mult));  /* (speed 0: none) */
    }
}

/* the animation it plays (tests): the action, else the locomotion's */
static int plays(const Enemy *e)
{
    return e->act >= 0 && !act_ended(e) ? e->act : e->loco_info ? e->ct->anims[e->loco_info - 1].id : 0;
}

/* what its animations say of it to who hits it: the guard it holds (ChrActionFlag 3, of the action or the locomotion, with the
 * guard's own row), whether it can be parried, is off balance, invincible, ... */
static void hurt_state(Enemy *e)
{
    CombatChr *c = &e->cc;
    const ChrVar *v = e->var;
    memcpy(c->pos, &e->pos, 12);
    c->yaw = e->yaw;
    c->fall = e->air ? e->fall_y0 - e->pos.y : 0;
    c->invincible = in_window(e, F_INVINCIBLE) || (e->ev && e->ev->invincible);
    c->super_armor = in_window(e, F_SUPER_ARMOR);
    c->parry_open = in_window(e, F_PARRY);
    c->staggered = in_window(e, F_STAGGERED);
    const ChrWin *g = 0, *w;
    for (int i = 0; (w = act_event(e, i)); i++)  /* (the frame it ends in too) */
        if (w->type == F_GUARD && e->act_ev.live[i].on)
            g = w;
    if (!g && (e->act < 0 || act_ended(e)) && e->loco_info && e->ct->anims) {
        const ChrAnim *a = &e->ct->anims[e->loco_info - 1];
        for (unsigned i = 0; i < a->nwin; i++)
            if (e->ct->wins[a->first_win + i].type == F_GUARD)  /* (a loop's holds all of it) */
                g = &e->ct->wins[a->first_win + i];
    }
    c->guarding = g != 0;
    if (g) {
        for (int k = 0; k < 4; k++)
            c->guard_cut[k] = v->guard_cut[k] * (1 + g->phys / 100);
        c->guard_repel = g->radius;
    }
}

static void update_one(Enemy *e, Player *pl, float dt)
{
    ChrType *t = e->ct;
    e->updates++;
    e->pos0 = e->pos, e->yaw0 = e->yaw;
    /* hits taken -> the damage env functions. Each ESD group steps once per frame, so a one-frame flag can be missed
     * (e.g. while group 0 leaves a hit-reaction state): latch it until group 0 changes state (0.2 s at most), and
     * keep a dead enemy flagged until a death anim plays */
    int new_hit = 0;
    if (e->cc.hit_count != e->hits_seen) {
        e->hits_seen = e->cc.hit_count;
        if (e->cc.guard_hit)  /* its guard's own reaction, unless it has none (guardLevel 0: the open body's) */
            e->guard_class = combat_guard_class(e->cc.guard_level, e->cc.damage_level);
        if (e->cc.guard_hit && e->cc.guard_broken)
            e->blow = 1001, e->stamina = stamina_max(e), ai_raise(&e->ai, AI_I_GuardBreak);
        else if (e->guard_class)
            ai_raise(&e->ai, AI_I_SuccessGuard);
        else
            e->dmg_latch = 0.2f, e->dmg_state0 = esd_state(&e->esd, 0);
        new_hit = 1, e->hostile = 1;
        swing_hit |= swing_on;
    } else if (e->dmg_latch > 0) {
        e->dmg_latch -= dt;
        if (esd_state(&e->esd, 0) != e->dmg_state0)
            e->dmg_latch = 0;
    }
    e->damaged = e->dmg_latch > 0 || (e->cc.dead && e->act != 2200 && e->act != 2205);
    if (e->cc.parried)
        e->blow = 5, e->cc.parried = 0;
    else if (e->cc.bounced)
        e->blow = 1000, ai_raise(&e->ai, AI_I_ReboundByOpponentGuard);
    e->cc.bounced = 0;
    if (!e->no_regen && e->stamina < stamina_max(e)) {
        e->stamina_part += e->var->stamina_regen * dt;
        e->stamina += (int)e->stamina_part, e->stamina_part -= (int)e->stamina_part;
        if (e->stamina > stamina_max(e))
            e->stamina = stamina_max(e);
    }
    if (e->cc.dead) {
        if (e->registered)
            combat_unregister(&e->cc), e->registered = 0;
        if (e->dead_t == 0)
            ai_reset(&e->ai), sp_clear(&e->cc);
        e->dead_t += dt;
    } else {
        anim_effects(e);
    }

    LG_BEGIN(esd0);
    if (e->ev)
        ev_apply(e, new_hit);
    LG_END(esd0, LG_ESD);

    /* thrown: its throw anim plays to its end, then the ESD takes over again (a dead one goes on to its death) */
    {   /* knockback of the latest hit (combat_knock_step), through its wall / ledge move */
        float k[2];
        combat_knock_step(&e->cc, dt, knock_share(e), k);
        if (k[0] != 0 || k[1] != 0)
            move_by(e, k[0], k[1], 0);
    }
    if (e->thrown && (e->act < 0 || act_ended(e)))
        e->thrown = 0;
    /* DSR's frame (LIVE, two enemies at 60 Hz): the ESD takes up what the AI asked for on the last frame, the AI sees it
     * begin and decides, and the character moves by the last frame's orders */
    /* walking cuts an action's end short from where its flag 78 opens, a frame after (LIVE: the Butcher's step 701 at 0.93 of
     * its 2 s, and only there: the order and flag 79 were both 10 frames earlier). An order of one frame does not (LIVE: the
     * hollow's 3001, told to walk to somebody within reach and to attack on the next frame). To the ESD it is over on this
     * frame: it takes up the next request on the following one (LIVE, the hollow of Burg: 3002, a frame of 202, 9910) */
    e->ordered = e->ai.out.move ? e->ordered + 1 : 0;
    const int no_turn = e->act >= 0 && in_window(e, F_NO_TURN);
    e->cut = e->ordered > 1 && !e->cc.dead && !e->air && !act_ended(e) && in_window(e, F_MOVE) ? e->act_serial + 1 : 0;
    LG_BEGIN(esd);
    if (esd_ok && !e->thrown) {
        e->esd.dt = dt;
        esd_update(&e->esd);
        e->blow = 99999, e->guard_class = 0;
    }
    LG_END(esd, LG_ESD);
    AiOut ord = e->ai.out;

    /* AI: what it sees this frame */
    AiFrame *f = &e->frame;
    if (e->index == ai_only && ai_home_n > 0 && --ai_home_n == 0)
        e->home = ai_home;
    f->pos = e->pos, f->home = e->home, f->yaw = e->yaw, f->home_yaw = e->home_yaw, f->radius = e->var->radius;
    f->hp = e->cc.hp, f->hp_max = e->cc.hp_max;
    f->target = pl->pos, f->target_yaw = pl->yaw, f->target_hp = pl->hp, f->target_hp_max = pl->hp_max;
    f->target_alive = pl->hp > 0 && e->hostile;
    f->target_attack = player_attack_anim(pl);
    int playing = e->act >= 0 && !act_ended(e);
    /* A guard raised standing is an action that ends, and the goal that asked for it with it; one raised over a turn anim stays
     * "playing" to the AI until another action begins. Lowered without being asked for, it is none: the attack that follows is
     * the first (LIVE, the hollow of Burg with a shield: all three) */
    f->anim = e->lift_own == e->act_serial ? -1 : playing ? e->act : e->lift_over == e->act_serial ? 9910 : -1;
    f->anim_t = e->act_t, f->anim_len = act_length(e);
    f->act_serial = e->act_serial;
    f->combo_window = in_window(e, F_AI_COMBO), f->cancel_window = in_window(e, F_STEP_A) || in_window(e, F_STEP_B);
    f->cancel_attack = in_window(e, F_COMBO);
    f->hit_target = e->hit_player, e->hit_player = 0;
    f->damaged = new_hit;
    f->target_seen = player_seen, f->target_heard = player_heard;
    f->eye_h = e->var->height * 0.9f;  /* ASSUMED: the exe reads it through the ChrIns vtable +0x28 (not decoded) */
    f->target_h = COL_PLAYER_H * 0.9f, f->target_r = COL_PLAYER_R;
    {
        const float at[3] = {e->pos.x, e->pos.y, e->pos.z};
        const int b = nav_here(e->nav_blk, at);
        e->nav_blk = b >= 0 ? b : e->nav_blk;
    }
    f->nav_block = e->nav_blk;
    f->cc = &e->cc, f->target_cc = combat_player();
    f->dt = dt;
    const AiOut *o = &e->ai.out;
    LG_BEGIN_X(ai);
    if (!e->cc.dead && !e->sp_on && !e->thrown && !(e->ev && e->ev->ai_off) && (!enemy_ai_all_off || e->index == ai_only)) {
        int st0 = e->ai.state;
        ai_update(&e->ai, f);
        if (test_active() && e->ai.state != st0)  /* perception A/B (AI_PERCEPT): every state change, test runs */
            printf("ai: state %d %s entity %d %d -> %d dist %.1f dy %.1f\n", e->index, e->ct->name, e->entity, st0,
                   e->ai.state, (double)v3dist(e->pos, pl->pos), (double)(pl->pos.y - e->pos.y));
    }
    else if (!e->cc.dead) {
        e->ai.out = (AiOut){.req = -1, .guard = -1};  /* logic off / special wait: stands still */
        if (e->test_act == e->act_serial + 1 && playing)  /* chract: the Attack goal's turn while it plays (ai.c) */
            e->ai.out.face = 1, e->ai.out.face_yaw = atan2f(pl->pos.x - e->pos.x, pl->pos.z - e->pos.z);
    }
    if (e->test_req > 0 && e->act == e->test_req - 1 && e->act < 9000)
        e->test_req = -1;  /* (an attack: once) */
    if (e->test_req > 0)
        e->ai.out.req = e->test_req - 1;
    LG_END_X(ai, LG_AI);
    e->req = e->cc.dead ? -1 : o->req >= 0 ? o->req : o->guard;
    /* a destination: the way there over the navmesh replaces the straight line */
    if (e->nav_t > 0)
        e->nav_t -= dt;
    if (e->nav_hold > 0)
        e->nav_hold -= dt;
    LG_BEGIN(nav);
    if (o->move && o->dest && !e->cc.dead) {
        V3 wp;
        if (nav_route(e, o->dest_pos, &wp) && fabsf(wp.x - e->pos.x) + fabsf(wp.z - e->pos.z) > 0.05f) {
            float yaw = atan2f(wp.x - e->pos.x, wp.z - e->pos.z);
            e->ai.out.move_yaw = yaw;
        }
    }
    LG_END(nav, LG_NAV);
    /* (a turn towards somebody is this frame's, one along its way turns to the way of the last) */
    ord.face = o->face_move ? ord.move : o->face;
    ord.face_yaw = o->face_move ? ord.move_yaw : o->face_yaw;
    /* rats and dogs cannot walk sideways: on their way they keep the body on it, ahead or backwards, whoever they look at
     * (LIVE: a dog going home from the player backs up with its tail on the next corner of the way, 0.00 deg off) */
    if (ord.move && ord.face && !o->face_move && e->var->lean[0][0] > 0)
        ord.face_yaw = fabsf(wrap(ord.move_yaw - e->yaw)) < BIRD_AHEAD ? ord.move_yaw : wrap(ord.move_yaw + PI);
    o = &ord;
    LG_BEGIN(rag);
    int ragged = e->cc.dead && dead_ragdoll(e, dt);
    LG_END(rag, LG_RAGDOLL);
    if (ragged) {  /* the ragdoll owns the pose now */
        memcpy(e->cc.pos, &e->pos, 12);
        e->blend = 1;
        return;
    }

    /* the walk that takes over from an action's end (e->cut, above) */
    e->no_turn = no_turn && e->act < 0;  /* (the flags of an action that is over hold for this frame still) */
    if (e->cut == e->act_serial + 1 && e->act >= 0) {
        if (e->pose)
            memcpy(e->from, e->pose, pose_bytes(e));
        e->no_turn = in_window(e, F_NO_TURN);  /* (the action's flags hold for this frame still) */
        e->act = -1, e->act_info = 0, e->blend = 0, e->blend_time = BLEND_DEFAULT;
        e->loco_enabled = 1;
    }

    /* animation time and movement */
    if (e->ev_msg_t > 0)
        e->ev_msg_t -= dt;
    if (e->act >= 0) {
        e->act_prev_t = e->act_t;
        e->act_t += dt;
        tae_step(&e->act_ev, act_events(e), e->act_prev_t, e->act_t);
        float len = act_length(e);
        if (e->act_loop && len > 0 && e->act_t >= len)
            e->act_t -= len, e->act_prev_t -= len, tae_wrap(&e->act_ev, len);
        const ChrWin *w;
        for (int i = 0; (w = act_event(e, i)); i++)
            if (w->type >= W_EVENT_MSG) {
                if (test_active() && (e->ev_msg != w->type - W_EVENT_MSG || e->ev_msg_t <= 0))
                    printf("enemy: event message %d %s entity %d anim %d msg %d\n", e->index, e->ct->name, e->entity, e->act,
                           w->type - W_EVENT_MSG);
                e->ev_msg = w->type - W_EVENT_MSG, e->ev_msg_t = EV_MSG_HOLD;
            }
    }
    int moving = !e->cc.dead && !e->air && (e->act < 0 || act_ended(e)) && e->loco_enabled && o->move;
    if (moving && !e->walking && o->face && ((e->turn_id >= 0 && e->turn_t < turn_len(e)) || (e->stood && e->turn_over != e->updates && turns_first(e, o->face_yaw))))
        moving = 0;  /* (one that stands turns first and walks once the turn anim is over, wherever it looks then: LIVE, the
                      * Butcher's 5 deg, and 16 deg short of somebody going round it. Out of an action it walks at once: LIVE, the
                      * dog at 62 deg) */
    turn_frame(e, o, dt, moving);
    {   /* a turn anim's share is that of all its root motion, a 60 Hz frame late (LIVE: a turn's first frame has none, a run that
         * still fades under it has, and the first of an attack out of it: the dog's 3002 and 703 by 0.42 and 0.44) */
        const float now = e->turn_id >= 0 && (e->act < 0 || act_ended(e) || act_lifts(e)) ? e->turn_share : 1;
        e->share = dt > 1.5f * TAE_DT ? (e->share_last + now) / 2 : e->share_last;
        e->share_last = now;
    }
    if (e->act >= 0) {
        if (e->act_info && !e->cc.dead) {
            LG_BEGIN(root);
            float r0[3], r1[3];
            root_at(e, e->act_prev_t > 0 ? e->act_prev_t : root_start(blend_of(e, e->act_info, 0)), r0);
            root_at(e, e->act_t, r1);
            float dx, dz;
            root_local(r0, r1, &dx, &dz);
            e->yaw = wrap(e->yaw + (r1[2] - r0[2]) * e->share);
            /* model space -> world: the model faces -Z; place rotation is yaw + pi */
            float c = cosf(e->yaw + PI), s = sinf(e->yaw + PI);
            mv_tag = MV_ROOT;
            move_by(e, c * dx + s * dz, -s * dx + c * dz, 0);
            float rl[3];
            root_at(e, e->act_t - TAE_DT, rl);
            root_local(rl, r1, &e->act_step[0], &e->act_step[1]);
            e->act_frame = e->updates + 1;
            e->act_twice = act_lifts(e);
            /* inside a TAE IGNORE_GRAVITY window the root motion's height moves it too (px_step: the proxy's +0x1F2).
             * The Taurus Demon's entry (m10_01 event 11015382: 2003[18] Force Animation 9061 on 1010700) leaps up 3.3 m
             * and comes down 11.5 m onto the bridge inside its 0-1.73 s window; its 3008 jump attack the same */
            if (e->ct->anims[e->act_info - 1].first_y >= 0 && in_window(e, F_NO_GRAVITY))
                e->pw[1] += root_y_at(e, e->act_t) - root_y_at(e, e->act_prev_t);
            LG_END(root, LG_MOVE);
        }
    }
    /* the turn anim's time and root motion (turn_step) */
    const int turning = e->turn_id >= 0 && (e->act < 0 || act_ended(e) || act_lifts(e)) && !e->cc.dead;
    if (turning && !e->mixes) {
        const float t0 = e->turn_t;
        e->turn_t += dt;
        float r0[3], r1[3], dx, dz;
        root_at_info(e, e->turn_info, t0 > 0 ? t0 : root_start(blend_of(e, e->turn_info, 0)), r0);
        root_at_info(e, e->turn_info, e->turn_t, r1);
        root_local(r0, r1, &dx, &dz);
        e->yaw = wrap(e->yaw + (r1[2] - r0[2]) * e->share);
        const float c = cosf(e->yaw + PI), s = sinf(e->yaw + PI);
        mv_tag = MV_ROOT;
        move_by(e, c * dx + s * dz, -s * dx + c * dz, 0);  /* (the proxy's feet follow x the share: px_step) */
        if (e->turn_t >= turn_len(e))
            turn_end(e), e->turn_over = e->updates + 1;
    }
    const int gl = t->walk_speed[e->guard_loco] > 0 ? e->guard_loco : 0;  /* (a character without these anims) */
    int loco = loco_family[gl].stand;
    float walk_speed = 0;  /* > 0: the AI walks this frame (m/s) */
    float stride = 0;      /* where in its loop a walk that begins now starts (s) */
    if (moving && e->turn_id >= 0)
        turn_end(e);
    if (moving) {
        /* SpEffect stateInfo 102 (the Stone Greatsword's aura, SpEffect 500): the AI's run becomes a walk (READ:
         * EnemyCtrl's move request FUN_14037fb90 passes HasState(102) to WalkAnim, which turns gait 1 into 0) */
        const int run = o->run && !sp_state(&e->cc, 102);
        /* (the run has no sideways or backward clip: more than 45 deg off the facing it is the walk's. LIVE, the Butcher told to
         * run at 61 deg: 203, and 500 again under 45) */
        const float rel = wrap(o->move_yaw - e->yaw);
        const short *lean = !gl && e->var->lean[0][0] > 0 ? e->var->lean[run] : NULL;
        /* (a rat or a dog goes ahead up to 87 deg off its facing and backs from 93, and its loop is that of its turn: READ,
         * WalkAnim_Bird FUN_1403A2700; LIVE, the dog's 503 until it faces the player, then 500) */
        const float ahead = lean ? BIRD_AHEAD : PI / 4, back = lean ? PI - ahead : 3 * PI / 4;
        const int fast = run && fabsf(rel) < ahead;
        float speed = fast ? t->run_speed[gl] : t->walk_speed[gl];
        loco = fast ? loco_family[gl].run :
               loco_family[gl].walk + (fabsf(rel) < ahead ? 0 : fabsf(rel) > back ? 1 : rel > 0 ? 3 : 2);
        int lean_full;
        if (lean && fabsf(rel) < ahead && anim_slot(e, lean[e->turn_mode], &lean_full) >= 0)
            loco = lean[e->turn_mode];
        if (e->stuck_t > 0)
            e->stuck_t -= dt, moving = 0, loco = loco_family[gl].stand;  /* against a wall it cannot pass: stands, as at a ledge */
        else {
            /* by the loop's own root motion, the way it faces (LIVE: 1,480 walked frames 0.04 deg off the facing) */
            int lf, ls = anim_slot(e, loco, &lf);
            const ChrAnim *wi = ls >= 0 ? anim_info(e->ct, lf) : NULL;
            mv_tag = MV_WALK;
            walk_speed = speed;
            if (wi && wi->nroot > 1 && wi->length > 0) {
                const int info = (int)(wi - e->ct->anims) + 1, go = ls != e->loco_anim;
                if (e->mixes)
                    mix_move(e, info, 1, !e->walking, dt, 1);
                else {
                    /* one walk after another goes on at the same share of its loop (LIVE: 9102 / 9103 at every change; after standing
                     * or a turn from 0) */
                    if (go && e->walking && e->loco_info && e->ct->anims[e->loco_info - 1].length > 0) {
                        const float len = e->ct->anims[e->loco_info - 1].length;
                        stride = fmodf(e->loco_t, len) / len * wi->length;
                    }
                    float r0[3], r1[3], re[3] = {0, 0, 0}, t0 = go ? stride : fmodf(e->loco_t, wi->length), t1 = t0 + dt;
                    root_at_info(e, info, go ? t0 + root_start(blend_of(e, info, 0)) : t0, r0);
                    if (t1 > wi->length)
                        root_at_info(e, info, wi->length, re), t1 -= wi->length;
                    root_at_info(e, info, t1, r1);
                    const float dx = r1[0] + re[0] - r0[0], dz = r1[1] + re[1] - r0[1], c = cosf(e->yaw + PI), s = sinf(e->yaw + PI);
                    move_by(e, c * dx + s * dz, -s * dx + c * dz, 1);
                }
            } else
                move_by(e, sinf(o->move_yaw) * speed * dt, cosf(o->move_yaw) * speed * dt, 1);
        }
    }
    e->stood = !moving && e->turn_id < 0 && (e->act < 0 || act_ended(e)) && e->act_frame <= e->updates;
    if (e->mixes && !moving && !e->cc.dead && (turning || e->stood)) {
        if (turning && e->turn_id >= 0) {
            mix_move(e, e->turn_info, 0, e->turn_t <= 0, dt, 0);
            e->turn_t += dt;
            if (e->turn_t >= turn_len(e))
                turn_end(e), e->turn_over = e->updates + 1;
        } else {
            int sf, ss = anim_slot(e, loco_family[gl].stand, &sf);
            const ChrAnim *si = ss >= 0 ? anim_info(e->ct, sf) : NULL;
            if (si)
                mix_move(e, (int)(si - e->ct->anims) + 1, 1, 0, dt, 0);
        }
    }
    LG_BEGIN(walk);
    {   /* the frame's proxy update: every move above (root motion, walk, knockback), gravity, the characters */
        V3 p0 = e->pos;
        if (px_step(e, dt, walk_speed > 0))
            moving = 0, loco = loco_family[gl].stand, e->nav_ok = 0;  /* at a ledge: stands (and searches the route again) */
        else if (walk_speed > 0) {
            const float speed = walk_speed;
            /* a walk that got under a tenth of its step for STUCK_FRAMES frames in a row is pinned on a wall (no route
             * to the player, who stands above or behind it: the Burg bonfire, 2026-11-08 ISO, two hollows pushing at
             * the same wall for 20 s, each push a wall walk with contacts, ~1 ms of EE a frame). It stands STUCK_HOLD s
             * and searches the route again, as the ledge rule does. ASSUMED timings: DSR's own stuck rule is not decoded */
            float gx = e->pos.x - p0.x, gz = e->pos.z - p0.z, step = speed * dt;
            e->stuck = gx * gx + gz * gz < 0.01f * step * step ? e->stuck + 1 : 0;
            if (e->stuck >= STUCK_FRAMES) {
                e->stuck = 0, e->stuck_t = STUCK_HOLD, e->nav_ok = 0, moving = 0, loco = loco_family[gl].stand;
                /* the scripts' answer to a wall in the way (INTERUPT_HitEnemyWall: e.g. a backing-off KeepDist /
                 * LeaveTarget stops and attacks or turns). ASSUMED trigger: the exe's raise site is not located; the
                 * native goals walk straight, as here, and NpcThinkParam BackHomeLife_OnHitEneWal goes with it */
                ai_raise(&e->ai, AI_I_HitEnemyWall);
            }
        }
    }
    LG_END(walk, LG_MOVE);
    int full, la = anim_slot(e, loco, &full);
    if (la < 0)
        la = anim_slot(e, 0, &full);
    if (!e->loco_info) {  /* (the stand it was placed in: its events count too. LIVE, the rat's first walk does not turn) */
        const ChrAnim *li = la == e->loco_anim ? anim_info(e->ct, full) : NULL;
        e->loco_info = li ? (int)(li - e->ct->anims) + 1 : 0;
    }
    if (la != e->loco_anim) {
        if (e->act < 0)
            memcpy(e->from, e->pose, pose_bytes(e)), e->blend = 0, e->blend_time = TURN_BLEND;
        e->loco_anim = la;
        e->loco_since = 0, e->loco_t = moving ? stride : 0;
        const ChrAnim *li = anim_info(e->ct, full);
        e->loco_info = li ? (int)(li - e->ct->anims) + 1 : 0;
    } else if (e->loco_enabled)  /* (WalkAnim's update returns early without it: +0x1B8 kept) */
        e->loco_since += dt;
    e->loco_t += dt;
    e->walking = moving;
    {  /* TAE sound events of the action anim, else the locomotion loop (src/sound.c) */
        int acting = e->act >= 0 && !act_ended(e), la_ok = e->loco_anim >= 0 && t->model;
        float len = la_ok ? mdl_anim_length(t->model, e->loco_anim) : 0;
        snd_anim(SND_OWNER_ENEMY(e->index), atoi(e->ct->name + 1), acting ? e->act : la_ok ? mdl_anim_id(t->model, e->loco_anim) : -1,
                 acting ? e->act_t : len > 0 ? fmodf(e->loco_t, len) : e->loco_t, (const float *)&e->pos);
    }
    if (e->index == ai_only && enemy_ai_all_off)
        printf("enemy: ai %d frame %u dist %.3f goal %s mask %llx path %d\n", e->index, frame, (double)v3dist(e->pos, pl->pos),
               ai_goal_name(&e->ai), e->ai.raised, e->nav_ok);
    if (e->test_req)
        printf("enemy: req %d frame %u plays %d t %.4f pos %.4f %.4f %.4f yaw %.4f stamina %d player %d/%d %.4f %.4f %.4f stamina %d\n",
               e->index, frame, plays(e), (double)(e->act >= 0 && !act_ended(e) ? e->act_t : e->loco_t), (double)e->pos.x,
               (double)e->pos.y, (double)e->pos.z, (double)e->yaw, e->stamina, player_attack_anim(pl), pl->ovl_anim, (double)pl->pos.x,
               (double)pl->pos.y, (double)pl->pos.z, pl->stamina);
    if (e->test_act == e->act_serial + 1 && e->act >= 0 && !act_ended(e) && test_active())  /* chract: per frame */
        printf("enemy: act %d frame %u t %.4f pos %.4f %.4f %.4f yaw %.4f player %.4f %.4f %.4f\n", e->index, frame,
               (double)e->act_t, (double)e->pos.x, (double)e->pos.y, (double)e->pos.z, (double)e->yaw,
               (double)pl->pos.x, (double)pl->pos.y, (double)pl->pos.z);

    /* pose: only for characters on screen or inside an attack window (the hit capsules read it); beyond
     * ANIM_LOD_DIST every other frame (CHR pass budget) */
    V3 eye, right, up, fwd;
    float fo, fy, zs;
    r_camera_basis(&eye, &right, &up, &fwd, &fo, &fy, &zs);
    V3 dv = v3sub(e->pos, eye);
    float z = dv.x * fwd.x + dv.y * fwd.y + dv.z * fwd.z, dd = dv.x * dv.x + dv.z * dv.z;
    int on_screen = z > -(e->var->height + 2) && dd < DRAW_DIST * DRAW_DIST;
    int attacking = e->act >= 0 && e->act_info && t->anims[e->act_info - 1].nwin > 0;
    /* with CHR_OMIT a character past level 0 already updates every few frames: no parity skip on top */
    float lod_m = enemy_gov_pose_m[gov_level & 3];  /* ANIM_LOD_DIST at governor level 0 */
    int lod_skip = !(CHR_OMIT && e->om.level > 0) && dd > lod_m * lod_m && ((frame + e->index) & 1);
    if (!attacking && (!on_screen || lod_skip)) {
        hurt_state(e);
        e->blend += e->blend_time > 0 ? dt / e->blend_time : 1;
        return;
    }
    LG_BEGIN(pose);
    BoneLocal target[mdl_bones(t->model)];  /* VLA: the type's bones (<= 7 KB at MDL_MAX_BONES) */
    if (e->turn_id >= 0 && e->turn_slot >= 0 && (e->act < 0 || act_ended(e) || act_lifts(e)))
        mdl_sample(t->model, e->turn_slot, e->turn_t, 0, target);  /* the turn anim (turn_step) */
    else if (e->act >= 0 && e->act_slot >= 0)
        mdl_sample(t->model, e->act_slot, e->act_t, e->act_loop, target);
    else {
        mdl_sample(t->model, e->loco_anim, e->loco_t, 1, target);
    }
    e->blend += e->blend_time > 0 ? dt / e->blend_time : 1;
    if (e->blend < 1)
        mdl_blend(t->model, e->from, target, e->blend, e->pose);
    else
        memcpy(e->pose, target, pose_bytes(e));
    pose_changed(e);
    LG_END(pose, LG_POSE);

    hurt_state(e);
    LG_BEGIN(hits);
    attack_sweeps(e);
    LG_END(hits, LG_HITS);
}

/* The player's noise for the AI's hearing (DSR: sound events from TAE / footsteps; radii here are guesses) */
static void player_sounds(const Player *pl)
{
    float r = 0;
    switch (pl->state) {
    case ST_MOVE: r = pl->speed > 4.5f ? 10 : pl->speed > 2.5f ? 6 : 2; break;
    case ST_ROLL:
    case ST_LAND: r = 8; break;
    case ST_ATTACK: r = 8; break;
    default: break;
    }
    if (r > 0 && pl->hp > 0)
        ai_sound(pl->pos, r);
}

/* Within ACTIVE_DIST of the player, or always updated by an event (2004[35]) */
static int near(const Enemy *e, V3 d)
{
    return d.x * d.x + d.z * d.z <= ACTIVE_DIST * ACTIVE_DIST || (e->ev && e->ev->always_on);
}

static void pose_put(Enemy *e)
{
    if (!e->pose_slot)
        return;  /* none, or a big type's own block */
    pose_owner[e->pose_slot - 1] = NULL, pose_used--;
    e->pose_slot = 0, e->pose = e->from = NULL, e->posed = 0;
}

/* e takes slot k, posed where its anims have it now (the action at its time, else the locomotion loop) */
static void pose_take(Enemy *e, int k)
{
    pose_owner[k] = e, e->pose_slot = k + 1;
    if (++pose_used > pose_peak && (pose_peak = pose_used) % 8 == 0)
        printf("enemy: %d pose slots in use (of %d)\n", pose_used, POSE_SLOTS);
    e->pose = pose_pool[k][0], e->from = pose_pool[k][1];
    pose_fill(e);
}

/* e's pose (a pose_pool slot or its big type's block) sampled where its anims have it now: the action at its time,
 * else the locomotion loop, else the reference pose (zeros before POSE_FILL: every bone at the root, and divides by a
 * view depth of 0 where the clip program met them) */
static void pose_fill(Enemy *e)
{
    const Model *m = e->ct->model;
    int full;
    if (e->loco_anim < 0)  /* placed while the type was out */
        e->loco_anim = anim_slot(e, 0, &full);
    if (e->act >= 0 && e->act_slot >= 0)
        mdl_sample(m, e->act_slot, e->act_t, e->act_loop, e->pose);
    else if (e->loco_anim >= 0)
        mdl_sample(m, e->loco_anim, e->loco_t, 1, e->pose);
    else if (POSE_FILL)
        mdl_sample(m, -1, 0, 0, e->pose);
    else
        memset(e->pose, 0, pose_bytes(e));
    e->blend = 1;  /* the blend's start pose went with the slot it had (or is the garbage of a new block) */
    e->posed = 1;
    pose_changed(e);
}

/* Hand pose_pool slots to the characters that may update or draw (POSE_SLOTS) */
static void pose_manage(const Player *pl)
{
    float dd[MAX_ENEMIES];
    for (int i = 0; i < nenemies; i++) {  /* xz distance², -1 = holds no slot / may not */
        Enemy *e = &enemies[i];
        float dx = e->pos.x - pl->pos.x, dz = e->pos.z - pl->pos.z, d = dx * dx + dz * dz;
        int may = e->ct->loaded && e->ct->h->bones <= MAX_BONES && !(ev_off[i] & EV_FREE) && e->dead_t <= CORPSE_TIME;
        if (may && e->ev && e->ev->always_on)
            d = 0;
        dd[i] = may ? d : -1;
        if (POSE_FILL && e->pose && !e->pose_slot && !e->posed && e->ct->loaded && !(ev_off[i] & EV_FREE))
            pose_fill(e);  /* a big type's block (char-7), placed before its type came in */
        if (e->pose_slot && (!may || (d > POSE_PUT * POSE_PUT && !e->registered))) {
            rag_release(e);
            pose_put(e);
        }
    }
    for (int n = 0; n < POSE_TAKES; n++) {  /* the nearest waiting ones first, POSE_TAKES a frame */
        int i = -1;
        for (int j = 0; j < nenemies; j++)
            if (!enemies[j].pose_slot && dd[j] >= 0 && dd[j] <= POSE_GET * POSE_GET &&
                enemies[j].ct->h->bones <= MAX_BONES && (i < 0 || dd[j] < dd[i]))
                i = j;
        if (i < 0)
            break;
        Enemy *e = &enemies[i];
        int k = 0;
        while (k < POSE_SLOTS && pose_owner[k])
            k++;
        if (k == POSE_SLOTS) {  /* all taken: the farthest holder beyond POSE_GET and this one */
            int far = -1;
            for (int j = 0; j < nenemies; j++)
                if (enemies[j].pose_slot && !enemies[j].registered && dd[j] > POSE_GET * POSE_GET && dd[j] > dd[i] &&
                    (far < 0 || dd[j] > dd[far]))
                    far = j;
            if (far < 0) {
                if (!pose_short++)
                    printf("enemy: %.5s %d: all %d pose slots taken\n", e->ct->name, e->entity, POSE_SLOTS);
                break;
            }
            k = enemies[far].pose_slot - 1;
            rag_release(&enemies[far]);
            pose_put(&enemies[far]);
        }
        pose_take(e, k);
    }
}

void enemy_stream(const Player *pl)
{
    last_player = pl;
    if (ENEMY_NEAR_PLACE)
        place_near(pl);
    stream_types(pl);
}

/* Wall check (Burg plan B7; test runs only): an active, living character whose
 * centre crossed a wall since the last frame it was updated (a segment at WC_H above its feet, from where it stood to
 * where it stands, hits a non-floor solid triangle) went through it. Logged as "enemy: through wall" with its index,
 * type, entity, block, both positions, the triangle's block / index / hit filter / normal and the moves of the frame
 * (root motion, walk, capsule push-apart, in the air, falling, a ledge left), so the cause can be told apart:
 * a move that slid through (collision.c push-out), a gap in the exported collision (tools/navwalls.py, a part
 * switched off), or no collision under it at all. At most WC_LOG_MAX lines; every one counts in the run total,
 * which tools/test-run.py --walls-max gates. Cost: one col_ray per active character a frame. */
#define WC_JUMP 4.0f     /* m in one frame: a warp or respawn, not a move */
#define WC_LOG_MAX 40
#define WC_OFF_M 1.5f    /* m from its last navmesh spot: off the navmesh (the mesh stays a capsule radius off walls) */
unsigned enemy_through_walls, enemy_off_mesh, enemy_wall_checks;  /* in the run */

static void wall_check(Enemy *e)
{
    unsigned moves = e->wc_moves;
    e->wc_moves = 0;
    if (!test_active() || e->cc.dead || (e->ev && e->ev->no_maphit)) {
        e->wc_ok = 0;
        return;
    }
    V3 a = e->wc_pos, b = e->pos, d = v3sub(b, a);
    e->wc_pos = b;
    int ok = e->wc_ok;
    e->wc_ok = 1;
    float h = e->var->height < WC_H * 1.5f ? e->var->height * 0.66f : WC_H;
    if (!ok || d.x * d.x + d.y * d.y + d.z * d.z > WC_JUMP * WC_JUMP || d.x * d.x + d.z * d.z < 1e-6f)
        return;
    enemy_wall_checks++;
    /* a grounded character more than WC_OFF_M from where it last stood on its navmesh walked off the walkable space:
     * through a wall the collision lacks (a part switched off, tools/navwalls.py) or over an edge it should not
     * cross; logged once per excursion */
    float fp[3] = {b.x, b.y, b.z};
    if (!e->air && nav_here(e->nav_blk, fp) >= 0)
        e->wc_mesh = b, e->wc_mesh_ok = 1, e->wc_off = 0;
    else if (!e->air && e->wc_mesh_ok && !e->wc_off) {
        V3 m = v3sub(b, e->wc_mesh);
        if (m.x * m.x + m.z * m.z > WC_OFF_M * WC_OFF_M) {
            e->wc_off = 1;
            if (++enemy_off_mesh <= WC_LOG_MAX)
                printf("enemy: off navmesh %d %s entity %d block %d at %.2f %.2f %.2f, last on it %.2f %.2f %.2f; %u in "
                       "the run\n", e->index, e->ct->name, e->entity, e->block, (double)b.x, (double)b.y, (double)b.z,
                       (double)e->wc_mesh.x, (double)e->wc_mesh.y, (double)e->wc_mesh.z, enemy_off_mesh);
        }
    }
    float from[3] = {a.x, a.y + h, a.z}, to[3] = {b.x, b.y + h, b.z};
    ColHit hit;
    if (!col_ray(from, to, COL_SOLID, &hit) || fabsf(hit.n[1]) >= COL_WALKABLE_NY)
        return;
    if (++enemy_through_walls <= WC_LOG_MAX)
        printf("enemy: through wall %d %s entity %d block %d from %.2f %.2f %.2f to %.2f %.2f %.2f tri %d/%d filter %u "
               "n %.2f %.2f %.2f moves%s%s%s%s%s%s r %.2f; %u in the run\n", e->index, e->ct->name, e->entity,
               e->block, (double)a.x, (double)a.y, (double)a.z, (double)b.x, (double)b.y, (double)b.z, hit.block,
               hit.tri, hit.hit_filter, (double)hit.n[0], (double)hit.n[1], (double)hit.n[2],
               moves & MV_ROOT ? " root" : "", moves & MV_WALK ? " walk" : "", moves & MV_SEP ? " sep" : "",
               moves & MV_AIR ? " air" : "", moves & MV_FALL ? " fall" : "", moves & MV_GROUND_LOST ? " ledge" : "",
               (double)e->var->radius, enemy_through_walls);
    else if (!(enemy_through_walls & 63))
        printf("enemy: through wall (lines over %d not printed); %u in the run\n", WC_LOG_MAX, enemy_through_walls);
}

/* INTERUPT_MissSwing (battle scripts attack into it at once): the player's attack ended without landing a hit.
 * ASSUMED: raised when the attack state ends (the exe's source not located), offered within MISS_SWING_M like
 * FindAttack. swing_hit is set by any enemy taking a hit while the attack plays. */
#define MISS_SWING_M 8.0f

static void player_swing(const Player *pl)
{
    if (swing_missed)
        ai_event(AI_I_MissSwing, pl->pos, MISS_SWING_M);
    swing_missed = 0;
    int on = pl->state == ST_ATTACK && pl->hp > 0;
    if (on && !swing_on)
        swing_hit = 0;
    if (!on && swing_on && !swing_hit)
        swing_missed = 1;  /* offered next frame: this frame's ai_events are already in use */
    swing_on = on;
}

/* The player's throws (combat_throw_hook; ThrowParam rows of AtkChrId 0 in combat.gd): a placed, living, hostile
 * enemy within the row's Dist whose facing differs from the player's by DiffAngMin..DiffAngMax. Backstab (type 0,
 * with the Hornet Ring 11): the player stands behind it; riposte (type 8 or 12): in front of it, while it is parried. Rows for its own chr id win
 * over the generic DefChrId 0 rows; the enemy must carry the row's defAnimId. ASSUMED (TECH_DEBT combat-11): the
 * "behind / in front" half-angle 60 deg; no alignment by the rows' sorb dummy polys (the player keeps its spot). */
/* Test scripts ("behind"): the nearest placed, living enemy */
int enemy_nearest_live(const float pos[3], V3 *at, float *yaw)
{
    float best = 1e9f;
    for (int i = 0; i < MAX_ENEMIES; i++) {
        const Enemy *e = &enemies[i];
        if (!e->ct || !e->registered || e->cc.dead || !e->pose)
            continue;
        float dx = e->pos.x - pos[0], dy = e->pos.y - pos[1], dz = e->pos.z - pos[2], d = dx * dx + dy * dy + dz * dz;
        if (d < best)
            best = d, *at = e->pos, *yaw = e->yaw;
    }
    return best < 1e9f;
}

int enemy_throw_try(const float pos[3], float yaw, ThrowStart *out)
{
    const int up = sp_has(combat_player(), SPF_throwCondition, 5);  /* (FUN_1403aca00: such rows alone, or none) */
    for (int pass = 0; pass < 2; pass++)
        for (int i = 0; i < MAX_ENEMIES; i++) {
            Enemy *e = &enemies[i];
            if (!e->ct || !e->registered || e->cc.dead || e->thrown || !e->pose || !e->ct->anims)
                continue;
            if (sp_has(&e->cc, SPF_throwCondition, 1))  /* (FUN_1403aca00) in the middle of most attacks: no throw */
                continue;
            int num = atoi(e->ct->name + 1);
            float dx = pos[0] - e->pos.x, dz = pos[2] - e->pos.z, d = sqrtf(dx * dx + dz * dz);
            float face = fabsf(wrap(e->yaw - yaw)) * 57.29578f;
            float side = fabsf(wrap(atan2f(dx, dz) - e->yaw)) * 57.29578f;  /* 0 = player in front of it */
            for (int k = 0; k < NTHROWS; k++) {
                const ThrowRow *r = &throws[k];
                const int back = r->type == 0 || r->type == 11;
                if ((r->type > 8) != up)
                    continue;
                if (r->def_chr != (pass ? 0 : num) || d > r->dist || face < r->ang_min || face > r->ang_max)
                    continue;
                /* a riposte: SpEffect 30 (throwCondition 2), which its parried animation holds on it for 1.83 s */
                if (back ? side < 120 : (side > 60 || !sp_has(&e->cc, SPF_throwCondition, 2)))
                    continue;
                int full;
                if (anim_slot(e, r->def_anim, &full) < 0)
                    continue;
                e->thrown = 1;
                start_action(e, r->def_anim, 0, 0.1f, 0);
                *out = (ThrowStart){&e->cc, r->atk_anim, atan2f(-dx, -dz)};
                printf("enemy: %s %s by the player (row def %d, anims %d / %d)\n", e->ct->name,
                       back ? "backstabbed" : "riposted", r->def_chr, r->atk_anim, r->def_anim);
                return 1;
            }
        }
    return 0;
}

static void fires_update(const Player *pl);
void enemy_update(Player *pl, float dt)
{
    last_player = pl;
    enemy_active = 0;
    if (++frame == 1 || frame == 120)
        printf("enemy: frame %u, Lua heap %u, %d characters, RAM free %uK\n", frame, ai_lua_heap, nenemies,
               enemy_ram_free() >> 10);
    player_seen = sp_shown(combat_player(), SPF_sightSearchEnemyCut);
    player_heard = sp_shown(combat_player(), SPF_hearingSearchEnemyCut);
    player_sounds(pl);
    player_swing(pl);
    for (int i = 0; i < nenemies; i++) {  /* 2004[12] immortal: HP stays >= 1 (an event's kill still kills) */
        Enemy *e = &enemies[i];
        if (e->ev && e->ev->immortal && !e->ev->dead && e->cc.hp < 1 && e->dead_t == 0)
            e->cc.hp = 1, e->cc.dead = 0;
        /* FUN_14032f900, once per death wherever it happened (an inactive one included): souls (NpcParam getSoul)
         * and humanity points (FUN_14032fb30) */
        if (e->cc.dead && !e->awarded && !(ev_off[i] & EV_FREE)) {
            e->awarded = 1;
            if (e->block > 0 && e->block < ENEMY_BLOCKS && e->seed_i >= 0 && e->seed_i < MAX_ENEMIES)
                blk_dead[e->block][e->seed_i >> 5] |= 1u << (e->seed_i & 31);
            progress_enemy_killed(e->rec[36] | e->rec[37] << 8, e->rec[38], e->rec[39]);
            s32 npc;  /* FUN_1403fc600: NpcParam.itemLotId_1 rolled now, the drop at the corpse (src/pickup.c) */
            memcpy(&npc, e->rec + 8, 4);
            pickup_enemy_drop(npc, (const float[3]){e->pos.x, e->pos.y, e->pos.z});
        }
    }
    npc_update(pl, dt);
    static Ai *team[MAX_ENEMIES];
    static V3 tpos[MAX_ENEMIES];
    for (int i = 0; i < nenemies; i++)
        team[i] = &enemies[i].ai, tpos[i] = enemies[i].pos;
    ai_team(team, tpos, nenemies);
    pose_manage(pl);
    Enemy *act[MAX_ENEMIES], *cand[MAX_ENEMIES];
    int na = 0, nc2 = 0;
    float d3[MAX_ENEMIES], lim = 1e30f;
    int nc = 0;
    for (int i = 0; i < nenemies; i++) {
        V3 d = v3sub(enemies[i].pos, pl->pos);
        d3[i] = d.x * d.x + d.y * d.y + d.z * d.z;
        nc += enemies[i].ct->loaded && enemies[i].pose && near(&enemies[i], d) &&
              enemies[i].dead_t <= CORPSE_TIME && !ev_off[i] && dg_mask_shown(enemies[i].block, enemies[i].dg);
    }
    if (nc > ACTIVE_MAX) {  /* the ACTIVE_MAX-th smallest distance of the candidates */
        float c[MAX_ENEMIES];
        int m = 0;
        for (int i = 0; i < nenemies; i++) {
            V3 d = v3sub(enemies[i].pos, pl->pos);
            if (enemies[i].ct->loaded && enemies[i].pose && near(&enemies[i], d) &&
                enemies[i].dead_t <= CORPSE_TIME && !ev_off[i] && dg_mask_shown(enemies[i].block, enemies[i].dg))
                c[m++] = d3[i];
        }
        for (int k = 0; k < ACTIVE_MAX; k++)  /* partial selection sort */
            for (int j = k + 1; j < m; j++)
                if (c[j] < c[k]) {
                    float t = c[k];
                    c[k] = c[j], c[j] = t;
                }
        lim = c[ACTIVE_MAX - 1];
    }
    /* the player walking into ragdolls kicks them (its speed from the last frame) */
    static V3 last_pos;
    float pvel[3] = {0, 0, 0}, feet[3] = {pl->pos.x, pl->pos.y, pl->pos.z};
    if (dt > 0)
        pvel[0] = (pl->pos.x - last_pos.x) / dt, pvel[2] = (pl->pos.z - last_pos.z) / dt;
    if (pvel[0] * pvel[0] + pvel[2] * pvel[2] > 100)
        pvel[0] = pvel[2] = 0;  /* a warp, not a walk */
    last_pos = pl->pos;
    LG_BEGIN(ragpush);
    for (int k = 0; k < RAG_POOL; k++)
        if (rag_owner[k])
            rag_push(&rag_pool[k], feet, COL_PLAYER_R, COL_PLAYER_H, pvel);
    LG_END(ragpush, LG_RAGDOLL);
    for (int i = 0; i < nenemies; i++) {
        Enemy *e = &enemies[i];
        V3 d = v3sub(e->pos, pl->pos);
        int on = e->ct->loaded && e->pose && near(e, d) && e->dead_t <= CORPSE_TIME &&
                 !ev_off[i] && dg_mask_shown(e->block, e->dg) && (d3[i] <= lim || pl->lock == &e->cc);  /* (the lock-on
                  * target stays on whatever the budget: DSR's lock holds it to 15 m) */
        if (!on)
            e->wc_ok = 0;  /* frozen: the next update starts a new segment */
        if (!on && e->rag)
            rag_release(e);  /* gone or frozen: the slot goes back */
        /* combat slots only for characters near the player (COMBAT_MAX_CHRS is smaller than the roster) */
        int want = on && !e->cc.dead && e->ct->drawable;
        if (want && !e->registered)
            e->registered = combat_register(&e->cc) >= 0;
        else if (!want && e->registered)
            combat_unregister(&e->cc), e->registered = 0;
        if (!on) {
            omit_reset(&e->om);
            continue;
        }
        cand[nc2++] = e;
    }
    enemy_active = nc2;
    /* CHR_OMIT: levels for the active characters (src/omit.h: DSR FUN_14036e8d0), then the ones due this frame
     * update with the time gathered since their last update; the rest stand, obstacles in the proxies' casts */
    if (CHR_OMIT) {
        static OmitIn oin[MAX_ENEMIES];
        V3 eye, right, up, fwd;
        float fo, fy, zs;
        r_camera_basis(&eye, &right, &up, &fwd, &fo, &fy, &zs);
        for (int k = 0; k < nc2; k++) {
            Enemy *e = cand[k];
            V3 dv = v3sub(e->pos, eye);
            float r = e->var->radius, mn[3] = {e->pos.x - r, e->pos.y, e->pos.z - r},
                  mx[3] = {e->pos.x + r, e->pos.y + e->var->height, e->pos.z + r};
            int st = e->ai.state;
            /* ASSUMED stand-ins for the exe's vtable +0x150 (always full) and +0x148 (level 5 out of view) tests */
            int full = st == AIS_BATTLE || e->cc.hit_count != e->hits_seen || e->dmg_latch > 0 || e->rag || e->air ||
                       (e->cc.dead && e->dead_t < 3.0f) ||
                       (e->act >= 0 && e->act_info && e->ct->anims[e->act_info - 1].nwin > 0);
            oin[k] = (OmitIn){.o = &e->om, .cam_d2 = dv.x * dv.x + dv.y * dv.y + dv.z * dv.z,
                              .in_view = r_box_classify(mn, mx) != 0, .force_full = full,
                              .alert = st == AIS_CAUTION || st == AIS_FIND};
        }
        omit_rank(oin, nc2);
    }
    /* the characters the proxies see (px_list): the ones in the world, alive, with a capsule */
    for (int i = 0; i < nenemies; i++) {
        const Enemy *e = &enemies[i];
        const int in = e->ct->loaded && e->ct->drawable && !e->cc.dead && !ev_off[i] && e->var->radius > 0 &&
                       dg_mask_shown(e->block, e->dg) && v3dist(e->pos, pl->pos) < ACTIVE_DIST + 10;
        px_list[i] = (PxChar){e->pos.x, e->pos.y, e->pos.z, in ? e->var->radius : 0, e->var->height,
                              e->var->chr_layer};
    }
    px_list[nenemies] = (PxChar){px_player_prev.x, px_player_prev.y, px_player_prev.z, COL_PLAYER_R, COL_PLAYER_H,
                                 PX_LAYER_PLAYER};
    for (int k = 0; k < nc2; k++) {
        Enemy *e = cand[k];
        float run_dt = dt;
        if (CHR_OMIT && !omit_step(&e->om, dt, frame, (unsigned)e->index, &run_dt))
            continue;  /* (left out this frame: it stands, an obstacle in px_list) */
        update_one(e, pl, run_dt);
        act[na++] = e;
    }
    if (CHR_OMIT && test_active() && !(frame % 300)) {  /* every 10 s of frames at 30 fps */
        printf("omit: %u updates run, %u left out (levels 0/2/5/30: %u %u %u %u)\n", omit_ran, omit_skipped,
               omit_lv[0], omit_lv[1], omit_lv[2], omit_lv[3]);
        omit_ran = omit_skipped = omit_lv[0] = omit_lv[1] = omit_lv[2] = omit_lv[3] = 0;
    }
    LG_BEGIN(gc);
    ai_end_frame();
    LG_END(gc, LG_GC);
#ifdef ENEMY_HIT_TEST
    /* test build (make DEFS=-DENEMY_HIT_TEST): a Longsword-like hit on the nearest live enemy every 2 s, to see the
     * ESD's damage reactions (f206 / f236 -> 2000-series anims) and the death (HP < 0 -> 2200) without pad input */
    static float hit_clock;
    if ((hit_clock += dt) > 2.0f) {
        hit_clock = 0;
        Enemy *n = NULL;
        float nd = 1e9f;
        for (int i = 0; i < na; i++) {
            V3 d = v3sub(act[i]->pos, pl->pos);
            if (!act[i]->cc.dead && act[i]->registered && d.x * d.x + d.z * d.z < nd)
                nd = d.x * d.x + d.z * d.z, n = act[i];
        }
        static int win = 0x7F000000;
        CombatAttack atk = {.team = TEAM_PLAYER, .atk_param = 0, .phys = 141, .atk_phys_rate = 1, .poise_dmg = 20, .repel = 9999,
                            .damage_level = 1, .window = win++};
        if (n) {
            memcpy(atk.src_pos, &pl->pos, 12);
            combat_apply(&n->cc, &atk);
        }
    }
#endif
    for (int i = 0; i < na; i++)
        memcpy(act[i]->cc.pos, &act[i]->pos, 12);
    fires_update(pl);
    px_player_prev = pl->pos, px_player_ok = 1;  /* the next frame's enemies see the player here */
    px_bones_build(pl->pos, dt);  /* ... and the next frame's proxies the big creatures' bodies as posed now */
    for (int i = 0; i < na; i++)
        wall_check(act[i]);
    if (test_active() && !(frame % 900)) {  /* every 30 s of frames: the check ran */
        printf("enemy: wall check: %u segments, %u through walls, %u off the navmesh in the run\n", enemy_wall_checks,
               enemy_through_walls, enemy_off_mesh);
        const MdlTexStats *ts = &mdl_tex_stats;
        printf("enemy: chr tex: %d sets (%u KB RAM), %d in VRAM (%u KB); %u placed (%u KB, most %u KB a frame), %u "
               "reclaimed, %u untextured set-frames\n", ts->sets, ts->ram_kb, ts->resident, ts->vram_kb, ts->uploads,
               ts->upload_kb, ts->max_frame_kb, ts->evictions, ts->misses);
    }
}

void enemy_draw(void)
{
    V3 eye, right, up, fwd;
    float f, fy, zs;
    r_camera_basis(&eye, &right, &up, &fwd, &f, &fy, &zs);
    enemy_drawn = 0;
    float d3[MAX_ENEMIES], lim = 1e30f;
    int nd = 0;
    for (int i = 0; i < nenemies; i++) {
        Enemy *e = &enemies[i];
        V3 d = v3sub(e->pos, eye);
        /* view cone: a box around the capsule with room for limbs and weapons (ASSUMED 1.5 m; poses are not bounded) */
        float R = e->var->radius + 1.5f;
        const float mn[3] = {e->pos.x - R, e->pos.y - 0.5f, e->pos.z - R},
                    mx[3] = {e->pos.x + R, e->pos.y + e->var->height + 1.0f, e->pos.z + R};
        d3[i] = !e->ct->loaded || !e->pose || (POSE_FILL && !e->posed) || !e->ct->drawable || e->dead_t > CORPSE_TIME || ev_off[i] ||
                        d.x * d.x + d.z * d.z > DRAW_DIST * DRAW_DIST || !dg_mask_shown(e->block, e->dg) ||
                        !r_box_classify(mn, mx)
                    ? -1
                    : d.x * d.x + d.y * d.y + d.z * d.z;
        if (d3[i] >= 0)
            nd++;
    }
    if (nd > DRAW_MAX) {  /* the DRAW_MAX-th smallest distance */
        float c[MAX_ENEMIES];
        int m = 0;
        for (int i = 0; i < nenemies; i++)
            if (d3[i] >= 0)
                c[m++] = d3[i];
        for (int k = 0; k < DRAW_MAX; k++)
            for (int j = k + 1; j < m; j++)
                if (c[j] < c[k]) {
                    float t = c[k];
                    c[k] = c[j], c[j] = t;
                }
        lim = c[DRAW_MAX - 1];
    }
    /* the drawn types' kept textures into VRAM nearest first (model.c mdl_tex_want: when GSO_CHR's row runs short,
     * the farthest draw untextured) */
    mdl_tex_frame();
    {
        short ord[MAX_ENEMIES];
        int no = 0;
        for (int i = 0; i < nenemies; i++)
            if (d3[i] >= 0 && d3[i] <= lim) {
                int k = no++;
                for (; k > 0 && d3[ord[k - 1]] > d3[i]; k--)
                    ord[k] = ord[k - 1];
                ord[k] = (short)i;
            }
        for (int k = 0; k < no; k++)
            mdl_tex_want(enemies[ord[k]].ct->model);
    }
    for (int i = 0; i < nenemies; i++) {
        Enemy *e = &enemies[i];
        V3 d = v3sub(e->pos, eye);
        if (d3[i] < 0 || d3[i] > lim)
            continue;
        unsigned show = e->var->show_bits;
        if (e->ev)  /* 2004[26] display mask */
            show = (show | e->ev->disp_on) & ~e->ev->disp_off;
        /* the FLVER LOD for the camera distance (DSR's LodBank border distances; export_chr.py writes the levels the
         * distances reach) */
        const float *lm = e->ct->h->lod_m;
        unsigned lod = d3[i] < lm[0] * lm[0] ? MDL_LOD(0) : d3[i] < lm[1] * lm[1] ? MDL_LOD(1) : MDL_LOD(2);
        /* #NN# meshes of other variants, the other levels */
        mdl_hide(e->ct->model, (e->ct->h->hide_bits & ~show) | (MDL_LOD_ALL & ~lod));
        /* fade into the fog over the last DRAW_FADE m instead of popping at DRAW_DIST (render-distance; ASSUMED) */
        float fd = (DRAW_DIST - sqrtf(d.x * d.x + d.z * d.z)) / DRAW_FADE;
        vu1_skin_fade(fd < 1 ? 255 * fd : 255);
        const float (*w)[12] = enemy_world(e, 0);  /* built this frame by a sweep or hurtbox test */
        if (w)
            mdl_draw_world(e->ct->model, w, e->pos, 0);
        else
            mdl_draw(e->ct->model, e->pose, e->pos, e->yaw, 0);
        shadow_add(e->pos, e->var->radius, fd);  /* blob shadow (shadow.c), fading with the model */
        enemy_drawn++;
    }
    npc_draw();
}

int enemy_view(int index, V3 *pos, float *height, float *yaw)
{
    if (index < 0 || index >= nenemies)
        return 0;
    *pos = enemies[index].pos, *height = enemies[index].var->height, *yaw = enemies[index].yaw;
    return 1;
}

void enemy_status(char *buf, int n)
{
    if (pack_error[0]) {  /* a failed load stays on the HUD (pack.c) */
        snprintf(buf, n, "%s", pack_error);
        return;
    }
    const Enemy *best = NULL;
    float bd = 1e9f;
    for (int i = 0; i < nenemies && last_player; i++) {
        const Enemy *e = &enemies[i];
        V3 d = v3sub(e->pos, last_player->pos);
        float dd = d.x * d.x + d.z * d.z;
        if (e->dead_t <= CORPSE_TIME && e->ct->loaded && e->ct->drawable && dd < bd)
            bd = dd, best = e;
    }
    if (!best) {
        snprintf(buf, n, "ENEMIES %d LUA %uK E%d", nenemies, ai_lua_heap >> 10, ai_lua_errors);
        return;
    }
    /* name, AI goal, distance, HP, action anim, ESD states (group 0 / 1), hits landed on the player, Lua heap */
    snprintf(buf, n, "%.5s %s %dM HP%d A%d S%d/%d PH%d L%uK E%d", best->ct->name,
             best->cc.dead ? "DEAD" : ai_goal_name(&best->ai), (int)sqrtf(bd), best->cc.hp, best->act,
             esd_state(&best->esd, 0), esd_state(&best->esd, 1), hits_on_player, ai_lua_heap >> 10, ai_lua_errors);
}

/* EMEVD hooks (src/event.c): placements by MSB entity id */
/* LOGIC_SPREAD: entity id -> the first slot holding it. Event conditions ask for a character's HP, death or
 * activity ~200 times a frame at the Burg (2026-11-08 ISO: ~1.4 ms of event_update was these scans over ~120 slots
 * plus npc.c's); rebuilt when a slot is placed or freed */
#define ENT_HASH 512  /* power of two, > 2 * MAX_ENEMIES */
static short ent_hash[ENT_HASH];
static unsigned ent_hash_gen = ~0u;
static int ent_slot(int entity)
{
    if (ent_hash_gen != ent_gen || ent_hash_gen == ~0u) {
        for (int k = 0; k < ENT_HASH; k++)
            ent_hash[k] = -1;
        for (int i = 0; i < nenemies; i++) {
            unsigned h = (unsigned)enemies[i].entity * 2654435761u >> 23 & (ENT_HASH - 1);
            while (ent_hash[h] >= 0 && enemies[ent_hash[h]].entity != enemies[i].entity)
                h = (h + 1) & (ENT_HASH - 1);
            if (ent_hash[h] < 0)
                ent_hash[h] = (short)i;  /* the lowest slot of an id, as the scan found it */
        }
        ent_hash_gen = ent_gen;
    }
    for (unsigned h = (unsigned)entity * 2654435761u >> 23 & (ENT_HASH - 1);; h = (h + 1) & (ENT_HASH - 1))
        if (ent_hash[h] < 0 || enemies[ent_hash[h]].entity == entity)
            return ent_hash[h];
}

/* EMEVD 4[08] Character Has Event Message: the action anim passed a TAE 231 window with this id lately (the event
 * reads it the frame after; ASSUMED hold, DSR's message lifetime is not decoded) */
int enemy_entity_msg(int entity, int msg)
{
    for (int i = 0; i < nenemies; i++)
        if (enemies[i].entity == entity)
            return enemies[i].ev_msg == msg && enemies[i].ev_msg_t > 0;
    return 0;
}

/* EMEVD 2004[41] Issue Short Warp Request on a character: to pos, facing yaw (the Taurus Demon's jump alignment,
 * m10_01 event 11015386); grounded on the floor there */
int enemy_entity_warp(int entity, const float pos[3], float yaw)
{
    for (int i = 0; i < nenemies; i++) {
        Enemy *e = &enemies[i];
        if (e->entity != entity)
            continue;
        ColHit h;
        int ok = enemy_floor(e, pos[0], pos[2], pos[1] + 2, pos[1] - 5, COL_CHAR_ENEMY, &h);  /* (the floors its proxy stands on) */
        e->pos = v3(pos[0], ok ? h.y : pos[1], pos[2]);
        e->yaw = yaw, e->air = 0, e->vy = 0, e->px_live = 0, e->fall_y0 = e->pos.y;
        if (test_active())
            printf("enemy: event warp %d %s entity %d to %.2f %.2f %.2f\n", i, e->ct->name, entity, (double)e->pos.x,
                   (double)e->pos.y, (double)e->pos.z);
        return 1;
    }
    return 0;
}

float enemy_entity_anim_length(int entity, int anim)
{
    for (int i = 0; i < nenemies; i++)
        if (enemies[i].entity == entity && enemies[i].ct && enemies[i].ct->anims) {
            const ChrAnim *a = anim_info(enemies[i].ct, anim);
            return a ? a->length : 0;
        }
    return 0;
}

/* a dying body still counts: live DSR 2026-12-29, 118 frames of 60 after a hollow's HP was 0. ASSUMED the same for all */
#define FIRE_DEAD_T 1.95f
#define FIRE_STEP 0.25f
static int fire_moved(const Enemy *e, float d)
{
    return fabsf(e->pos.x - e->fire_at[0]) > d || fabsf(e->pos.y - e->fire_at[1]) > 4 * d ||
           fabsf(e->pos.z - e->fire_at[2]) > d;
}

/* The floor part under each character near the player, looked up again once it moved FIRE_STEP: its proxy knows the ground
 * only while it moves (pxproxy.c: a still one casts nothing) */
static void fires_update(const Player *pl)
{
    for (int i = 0; i < nenemies; i++) {
        Enemy *e = &enemies[i];
        ColHit h;
        if (!e->hostile || e->dead_t > 0 || ev_off[i] || !near(e, v3sub(e->pos, pl->pos)) || !fire_moved(e, FIRE_STEP) ||
            !enemy_floor(e, e->pos.x, e->pos.z, e->pos.y + 0.5f, e->pos.y - 2, COL_CHAR_ENEMY, &h))
            continue;
        e->fire = dg_tri_bonfire(h.block, h.tri);
        e->fire_at[0] = e->pos.x, e->fire_at[1] = e->pos.y, e->fire_at[2] = e->pos.z;
    }
}

int enemy_at_bonfire(int bonfire)
{
    for (int i = 0; i < nenemies; i++)
        if (enemies[i].fire == bonfire && enemies[i].hostile && enemies[i].dead_t < FIRE_DEAD_T && !ev_off[i] &&
            !fire_moved(&enemies[i], FIRE_STEP * 2))  /* (not put elsewhere since) */
            return 1;
    return 0;
}

int enemy_entity(int entity, V3 *pos, int *dead, float *hp_ratio, int *active)
{
    int i0 = 0;
    i0 = ent_slot(entity);
    if (i0 < 0)
        i0 = nenemies;  /* not an enemy: straight to the NPCs */
    for (int i = i0; i < nenemies; i++) {
        const Enemy *e = &enemies[i];
        if (e->entity != entity)
            continue;
        V3 d = last_player ? v3sub(e->pos, last_player->pos) : v3(0, 0, 0);
        if (pos) *pos = e->pos;
        if (dead) *dead = e->cc.dead;
        if (hp_ratio) *hp_ratio = e->cc.hp_max > 0 ? (float)e->cc.hp / e->cc.hp_max : 1;
        if (active) *active = !ev_off[i] && e->ct->loaded && d.x * d.x + d.z * d.z <= ACTIVE_DIST * ACTIVE_DIST;
        return i;
    }
    int k = npc_entity(entity, pos, dead, hp_ratio, active);  /* a c0000 stand-in */
    if (k >= 0)
        return MAX_ENEMIES + k;
    int b = unplaced_rec(entity, &k);  /* ENEMY_NEAR_PLACE: in the roster, not placed now: from its record */
    if (b < 0)
        return -1;
    const unsigned char *r = blk_rec[b] + ENEMY_REC * k;
    const EvChr *c = ev_chr_get(entity, 0);
    int dd = (blk_dead[b][k >> 5] >> (k & 31) & 1) || (c && c->dead);
    if (pos) {
        float f[3];
        memcpy(f, r + 20, 12);
        *pos = v3(f[0], f[1], f[2]);
    }
    if (dead) *dead = dd;
    if (hp_ratio) {
        const ChrType *t = blk_type[b][k];
        int npc, think, hp = blk_hp[b][k], hpm = 0;
        memcpy(&npc, r + 8, 4), memcpy(&think, r + 12, 4);
        for (unsigned v = 0; t->h && v < t->h->variants; v++)
            if (!v || (t->vars[v].npc == npc && t->vars[v].think == think))
                hpm = t->vars[v].hp;
        *hp_ratio = dd ? 0 : hp > 0 && hpm > 0 ? (float)hp / hpm : 1;
    }
    if (active) *active = 0;
    return 2 * MAX_ENEMIES + NPC_MAX + b * MAX_ENEMIES + k;  /* not a slot (enemy_view refuses it) */
}

int enemy_entity_enable(int entity, int on, int bit)
{
    int n = 0;
    for (int i = 0; i < nenemies; i++)
        if (enemies[i].entity == entity) {
            int was = ev_off[i] != 0;
            ev_off[i] = on ? ev_off[i] & ~bit : ev_off[i] | bit, n++;
            if (was != (ev_off[i] != 0))
                printf("enemy: %d %.5s (placement %d) %s by an event\n", entity, enemies[i].ct->name, i,
                       ev_off[i] ? "off" : "on");
            on = !ev_off[i];
            if (!on && enemies[i].registered)
                combat_unregister(&enemies[i].cc), enemies[i].registered = 0;
        }
    return n + npc_entity_enable(entity, on, bit);
}

int enemy_entity_kill(int entity, int award)
{
    for (int i = 0; i < nenemies; i++)
        if (enemies[i].entity == entity && !enemies[i].cc.dead) {
            enemies[i].cc.hp = -1, enemies[i].cc.dead = 1;  /* below 0: the ESD death test f1000() < 0 */
            enemies[i].awarded = !award;
            return 1;
        }
    int k, b = unplaced_rec(entity, &k);
    if (b >= 0) {  /* not placed now: dead from its record (EvChr dead is set by ev_chr_kill) */
        const unsigned char *r = blk_rec[b] + ENEMY_REC * k;
        if (!(blk_dead[b][k >> 5] >> (k & 31) & 1)) {
            blk_dead[b][k >> 5] |= 1u << (k & 31);
            if (award)
                progress_enemy_killed(r[36] | r[37] << 8, r[38], r[39]);
        }
        return 1;
    }
    return npc_entity_kill(entity);
}

/* test hook (test scripts' chrwarp / chrdrop): the living enemy nearest `at` across (within 1.5 m, 4 m up or down)
 * moves to `to`, its floor under it, facing yaw if set_yaw; with `fall`, at `to` in the air, to fall from there */
int enemy_warp_near(const float at[3], const float to[3], int set_yaw, float yaw, int fall)
{
    Enemy *best = 0;
    float bd = 6.0f * 6.0f;  /* the nearest within 6 m (a knocked-back target moved by the next warp) */
    for (int i = 0; i < nenemies; i++) {
        Enemy *e = &enemies[i];
        const float dx = e->pos.x - at[0], dz = e->pos.z - at[2], d = dx * dx + dz * dz;
        if (!e->cc.dead && e->registered && fabsf(e->pos.y - at[1]) < 4 && d < bd)
            bd = d, best = e;
    }
    if (!best)
        return 0;
    ColHit h;
    const int ok = !fall && enemy_floor(best, to[0], to[2], to[1] + 1, to[1] - 2, COL_CHAR_ENEMY, &h);
    best->pos = v3(to[0], ok ? h.y : to[1], to[2]);
    best->air = fall != 0, best->vy = 0, best->px_live = 0, best->fall_y0 = best->pos.y;
    if (set_yaw)
        best->yaw = best->cc.yaw = yaw;
    best->cc.pos[0] = best->pos.x, best->cc.pos[1] = best->pos.y, best->cc.pos[2] = best->pos.z;
    return 1;
}

/* Test hook (testscript `ev killnear R`): every placed, living enemy within r m of p dies at once (ESD death anim, then
 * its ragdoll), without souls. Returns how many */
int enemy_kill_near(V3 p, float r)
{
    int n = 0;
    for (int i = 0; i < nenemies; i++) {
        Enemy *e = &enemies[i];
        float dx = e->pos.x - p.x, dy = e->pos.y - p.y, dz = e->pos.z - p.z;
        if (!e->cc.dead && e->registered && dx * dx + dy * dy + dz * dz < r * r)
            e->cc.hp = -1, e->cc.dead = 1, e->awarded = 1, n++;
    }
    return n;
}

/* The player's move against the characters' capsules (player_move.c, each proxy step): a living enemy within reach
 * height-wise blocks the player at the two radii + keepDistance (CHR_KEEP), the enemy unmoved. Live DSR (the damage
 * rig, AllNoMove hollow): a Longsword R1 from 1.1 m stopped at 0.85 m = 0.4 + 0.4 + 0.05 from the hollow; the port had
 * walked to 0.42 m and was pushed out after. AllNoMove off: the same (CHR_KEEP) */
/* The big creatures' ragdoll bodies as they stand now, for the next frame's proxy updates: every useRagdoll character
 * (chr_layer PX_LAYER_BIG) in the world and alive, each ragdoll capsule posed by the animation (its bodies are DSR's
 * hit capsules: c3460's 21 equal DSR's live in radius and length). Its velocity is the move of the capsule's middle
 * since the last build over the frame (Havok's hard keyframe; the angular part left out, as havok/model.py). A dead
 * one's bodies leave (FUN_14037CE70: 0x35) */
static void px_bones_build(V3 ppos, float dt)
{
    const int last = px_bones_cur, cur = px_bones_cur ^= 1;
    int n = 0;
    for (int i = 0; i < nenemies; i++) {
        const Enemy *e = &enemies[i];
        const ChrType *t = e->ct;
        if (e->var->chr_layer != PX_LAYER_BIG || !t || !t->loaded || !t->drawable || !t->rag || !t->model || e->cc.dead ||
            ev_off[i] || !e->pose || !e->posed || !dg_mask_shown(e->block, e->dg) ||
            v3dist(e->pos, ppos) > ACTIVE_DIST + 10)
            continue;
        const float (*w)[12] = enemy_world(e, 1);
        for (int k = 0; k < t->nrag && n < PX_BONES_MAX; k++) {
            const M34 *bw = (const M34 *)w[t->rag[k].bone];
            PxBody *b = &px_bones[cur][n];
            m34_apply(bw, t->rag[k].a, b->a), m34_apply(bw, t->rag[k].b, b->b);
            b->r = t->rag[k].radius, b->layer = PX_LAYER_BONES;
            b->v[0] = b->v[1] = b->v[2] = 0;
            const int who = i * RAG_MAX + k;
            for (int j = 0; j < npx_bones[last] && dt > 0; j++)
                if (px_bones_who[last][j] == who) {
                    const PxBody *o = &px_bones[last][j];
                    float m[3];
                    for (int c = 0; c < 3; c++)
                        m[c] = ((b->a[c] + b->b[c]) - (o->a[c] + o->b[c])) * 0.5f;
                    if (m[0] * m[0] + m[1] * m[1] + m[2] * m[2] <= WC_JUMP * WC_JUMP)  /* (a warp is no velocity) */
                        for (int c = 0; c < 3; c++)
                            b->v[c] = m[c] / dt;
                    break;
                }
            px_bones_who[cur][n++] = who;
        }
    }
    if (test_active() && (n > 0) != (npx_bones[last] > 0))
        printf("enemy: %d big-creature ragdoll bodies in the proxies' casts\n", n);
#ifdef LAB
    static int since;
    since = n ? since + 1 : 0;
    if (getenv("PX_BONES_DUMP") && since == 60) {  /* (debug: the bodies two seconds after they appear) */
        for (int j = 0; j < n; j++) {
            const Enemy *e = &enemies[px_bones_who[cur][j] / RAG_MAX];
            const PxBody *b = &px_bones[cur][j];
            printf("pxbone %d root %.3f %.3f %.3f yaw %.4f act %d a %.3f %.3f %.3f b %.3f %.3f %.3f r %.3f\n", j, e->pos.x,
                   e->pos.y, e->pos.z, e->yaw, e->act, b->a[0], b->a[1], b->a[2], b->b[0], b->b[1], b->b[2], b->r);
        }
    }
#endif
    npx_bones[cur] = n;
}

/* the big creatures' bodies for the player's proxy (player_move.c): px_bodies' list, valid until the next frame */
int enemy_px_bodies(const PxBody **out)
{
    *out = px_bones[px_bones_cur];
    return npx_bones[px_bones_cur];
}

int enemy_px_chars(PxChar *out, int max)
{
    int n = 0;
    for (int i = 0; i < nenemies && n < max; i++) {
        const Enemy *e = &enemies[i];
        if (e->cc.dead || !e->registered || !e->ct || !e->ct->drawable || e->var->radius <= 0)
            continue;
        out[n++] = (PxChar){e->pos.x, e->pos.y, e->pos.z, e->var->radius, e->var->height, e->var->chr_layer};
    }
    return n;
}

/* chract: an action replayed from a DSR take (shelf enematk): the AI's choice played as the ESD would start it
 * (start_action, DSR's 0.25 s blend from what plays); logged with the frame, as each hit of it (attack_sweeps) */
int enemy_act_near(V3 p, float r, int anim)
{
    Enemy *best = NULL;
    float bd = r * r;
    for (int i = 0; i < nenemies; i++) {
        Enemy *e = &enemies[i];
        float dx = e->pos.x - p.x, dy = e->pos.y - p.y, dz = e->pos.z - p.z, d = dx * dx + dy * dy + dz * dz;
        if (!e->cc.dead && e->registered && d < bd)
            best = e, bd = d;
    }
    if (!best)
        return 0;
    start_action(best, anim, 0, 0.25f, 0);
    best->test_act = best->act_serial + 1;
    printf("enemy: test act %d %s plays %d (%s) frame %u\n", best->index, best->ct->name, anim,
           best->act_info ? "in its chr.bin" : "NOT in its chr.bin", frame);
    return 1;
}

/* chrreq (ask) / chris: the living enemy nearest p within r; returns the animation it plays, -1 no such enemy */
int enemy_req_near(V3 p, float r, int anim, int ask)
{
    Enemy *best = NULL;
    float bd = r * r;
    for (int i = 0; i < nenemies; i++) {
        Enemy *e = &enemies[i];
        const float dx = e->pos.x - p.x, dy = e->pos.y - p.y, dz = e->pos.z - p.z, d = dx * dx + dy * dy + dz * dz;
        if (!e->cc.dead && e->registered && d < bd)
            best = e, bd = d;
    }
    if (!best)
        return -1;
    if (ask)
        best->test_req = anim >= 0 ? anim + 1 : -1;
    return plays(best);
}

/* chrai (after "ai 0"): the living enemy nearest p within r starts to think, alone and from nothing, its home where it
 * stands (facing as it was placed; away: its home left where the map has it), its next look for a target in 0.5 s, on the generator's state sa, sb: a live DSR take's start. Its place and
 * goal are logged every frame, each number drawn too. 0: no such enemy */
int enemy_think_near(V3 p, float r, unsigned sa, unsigned sb, int away)
{
    if (enemy_req_near(p, r, -1, 1) < 0)
        return 0;
    for (int i = 0; i < nenemies; i++) {
        Enemy *e = &enemies[i];
        if (e->test_req != -1 || v3dist(e->pos, p) > r)
            continue;
        ai_only = e->index, ai_home = e->home, ai_home_n = away ? 10 : 0;
        e->home = e->pos;  /* (away: from its tenth frame on; its first plan is the one made at home) */
        ai_reset(&e->ai);
        ai_init(&e->ai, &e->think, e->index), e->req = -1;
        e->ai.search_t = 0.4999f, e->loco_t = TAE_DT;  /* (0.5 s, whichever way the last bit rounds) */
    }
    cvar_set("RNG_LOG", 1);
    rng_seed(sa, sb);
    return 1;
}

int enemy_set_hp_near(V3 p, float r, int hp)
{
    int n = 0;
    for (int i = 0; i < nenemies; i++) {
        Enemy *e = &enemies[i];
        float dx = e->pos.x - p.x, dy = e->pos.y - p.y, dz = e->pos.z - p.z;
        if (e->cc.dead || !e->registered || dx * dx + dy * dy + dz * dz >= r * r)
            continue;
        e->cc.hp = hp, n++;
        if (hp > e->cc.hp_max)  /* over its maximum: that too, as speffect.c holds a character's HP to it (DSR's rig
                                 * writes the NpcParam row's hp) */
            e->cc.hp_max = e->cc.fx.hp_base = hp;
    }
    return n;
}

int enemy_entity_damage(int entity, int hp)
{
    ev_chr_hit(entity);
    int k, b = unplaced_rec(entity, &k);
    if (b >= 0 && place_rec(b, k) >= 0)  /* not placed now: in, so the hit lands as on a placed one */
        ent_gen++;
    for (int i = 0; i < nenemies; i++) {
        Enemy *e = &enemies[i];
        if (e->entity != entity || e->cc.dead || (e->ev && e->ev->invincible))
            continue;
        e->cc.hp -= hp, e->cc.hit_count++;  /* update_one sees a hit (hostile, damage reaction) */
        e->cc.guard_hit = e->cc.guard_broken = 0;
        if (e->cc.hp <= 0)
            e->cc.hp = -1, e->cc.dead = 1;  /* below 0: the ESD death test f1000() < 0 */
        if (e->ev && e->ev->immortal && e->cc.hp < 1)
            e->cc.hp = 1, e->cc.dead = 0;
        return 1;
    }
    return npc_entity_damage(entity, hp);
}

CombatChr *enemy_entity_chr(int entity)
{
    for (int i = 0; i < nenemies; i++)
        if (enemies[i].entity == entity && !(ev_off[i] & EV_FREE))
            return &enemies[i].cc;
    return npc_entity_chr(entity);
}

void enemy_entity_bind(int entity, EvChr *c)
{
    for (int i = 0; i < nenemies; i++)
        if (enemies[i].entity == entity && !(ev_off[i] & EV_FREE))
            ev_bind(&enemies[i], c, 0);
    npc_entity_bind(entity, c);
}
