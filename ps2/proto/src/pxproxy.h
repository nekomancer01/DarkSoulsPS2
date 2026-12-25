/* DSR's character proxy (ChrProxy around Havok's hkpCharacterProxy): one update moves a character's feet by its
 * desired displacement through the map collision as DSR does - the velocity in (walk / root motion, slope slide,
 * airborne carry, gravity), the lift and its headroom cast, Havok's integrate (manifold, contact planes, simplex
 * solver, cast move), the anti-tunnel cast, the ground sweep and the placement. Static map collision only (keyframed
 * objects: not yet). Rules and constants: notes/MOVEMENT.md ("The character proxy"), each with its exe address where
 * the code uses it. Keyframed object bodies: TECH_DEBT collision-20. */
#ifndef PXPROXY_H
#define PXPROXY_H

#define PX_MAN_MAX 16

/* a manifold point: normal from the surface to the character, separation, the triangle (block, v1 number) */
typedef struct {
    float n[3], d;
    int tri, block;
} PxContact;

typedef struct {
    float feet[3];          /* ChrProxy+0x10: the character's position (the proxy sits L above it during the update) */
    float disp[3];          /* Havok m_oldDisplacement (+0x70): the last integrate iteration's solved displacement */
    float hvel[3];          /* the Havok proxy's velocity (m_velocity) out of the last integrate */
    float d0[3];            /* ChrProxy+0xD0: m_velocity as it was when the last update began (out of the integrate
                             * before the last one: FUN_1402BBE40 stores it before setting the new velocity) */
    float slide[3];         /* ChrProxy+0x120: the slope slide velocity */
    float gn[3];            /* ChrProxy+0x190: the ground normal of the last sweep */
    PxContact man[PX_MAN_MAX];
    int nman;
    unsigned char grounded; /* +0x32: the last sweep found ground within reach */
    unsigned char airborne; /* +0x1F0: not grounded at the start of the update */
    unsigned char steep;    /* +0x33: the ground is a slide slope */
    unsigned char ec, ed, ee; /* the ground material's classes (+0xEC no slide, +0xED no slide + 0.8 lift, +0xEE
                               * slide) */
    unsigned char gmat;     /* the last grounded sweep's triangle material (collision.bin byte) */
    unsigned char f1f3;     /* +0x1F3: a jump's carry state, latched while +0x1F2, cleared when the sweep grounds */
    int gtri, gblock;       /* the last sweep's ground triangle (-1: none) */
    float lift;             /* the lift used this update (diagnostics) */
    int ran;                /* 1 if this update ran Havok (0: skipped as still and supported) */
    /* the character's proxy (px_shape): */
    float r;                /* ChrProxy+0x228: the capsule's radius, the lift's sphere (the NpcParam hit radius) */
    float h;                /* +0x224: the capsule's height, the lift's headroom (0 .. h; the hit height) */
    unsigned char dyn;      /* +0x23C bit 0x20: the lift's headroom cast and the anti-tunnel cast (the player's) */
    unsigned char unlifted; /* +0x6D: the next updates take FUN_1402BC9B0's path (an omitted character: no lift, no
                             * sweep, Havok's checkSupport grounds it, extra down friction 1); the caller sets it */
    float airtime;          /* +0x1B4: time since the last grounded update */
    float follow;           /* +0x1C0: the feet move this share of the update's result (FUN_1402BB460: a turn anim's
                             * share, else 1); the caller sets it before each update */
    unsigned ticks;         /* +0x100: the updates so far (a still enemy tests its overlap every 10th, below) */
    unsigned char bones_gate; /* FUN_1402BB150's still test may run: a big creature updates this frame ([0x141C77E50]
                             * +0x1F2C, the OR of the updated characters' +0x23C bit 0x01) and this character is not
                             * one (+0x23C bit 0x01 clear); the caller sets it */
    /* the still test's support cast, cached: its result depends only on the feet, the radius, the mask and the map */
    float sup_feet[3], sup_r;
    unsigned sup_mask, sup_gen; /* (sup_gen 0: none; collision.c col_gen starts at 1) */
    unsigned char sup_val;
    unsigned cc_pos;        /* this character's candidate cache entry (collision.c col_cache_select; 0: none) */
    float share;            /* CONCESSION (enemy-29): the DSR 60 Hz updates this update stands for (0 or 1: one), its
                             * per-update decays and slide steps compounded; the caller sets it */
} PxProxy;

/* another character's proxy capsule for the casts (px_chars): feet, radius r, height h (axis r .. h - r) */
typedef struct {
    float x, y, z, r, h;
    int layer;  /* its Havok collision layer (PX_LAYER_*) */
} PxChar;
/* The characters' Havok collision layers (NS_FRPG::FrpgCollisionFilter, its per-layer rows at +0x48 read live
 * 2026-12-24, enematk hkrows.py; the base layer from FUN_14037CBD0 / ChrProxy+0x1C4, survey.py over 359 characters):
 * the player 1 and the enemies 2 collide with each other; an enemy with NpcParam useRagdoll (the Taurus Demon, the
 * wandering demon, the armored tusk, the Hellkite, the giant crow) takes 5, which collides only with another 5 - the
 * player and the other enemies pass through it. (Dead, disabled: 0x35, nothing: not in the lists.) */
#define PX_LAYER_PLAYER 1
#define PX_LAYER_ENEMY 2
#define PX_LAYER_BIG 5
/* A big creature's ragdoll bodies (ChrCtrl+0x30's filter, FUN_14037CE70: ChrCtrl+0x130 = 11 with useRagdoll, 8
 * without; LIVE over 217 characters, the Hellkite's 12 alone apart, which blocks the same characters): the player's
 * and the enemies' proxies collide with them, the big ones' own (5) not; the normal ones' bodies (8) no proxy */
#define PX_LAYER_BONES 11
static inline int px_layers_collide(int a, int b)
{
    /* the rows of the layers here (LIVE): 1 and 2 meet 1, 2, 11; 5 meets 5 */
    const unsigned row = a == PX_LAYER_PLAYER || a == PX_LAYER_ENEMY ? 1u << 1 | 1u << 2 | 1u << 11
                         : a == PX_LAYER_BIG ? 1u << 5 : a == PX_LAYER_BONES ? 1u << 1 | 1u << 2 : 0;
    return b >= 0 && b < 32 && (row >> b & 1);
}
/* a manifold point on another character's capsule: block PX_CHAR_BLOCK, tri its index in px_chars (section 6 of the
 * shelf SPEC: a phantom, not a rigid body - velocity 0, priority 0) */
#define PX_CHAR_BLOCK 0x7FFFFFFF
/* the characters the next updates see (n of them; self: the updating character's own index, -1 none). The list is
 * read during px_update: keep it alive. DSR: an enemy's proxy sees the player where it stood after the last frame
 * (LIVE 2026-12-24) */
void px_chars(const PxChar *c, int n, int self, int self_layer);
/* a keyframed rigid body for the casts (px_bodies): a big creature's ragdoll capsule a..b (world), radius r, its
 * velocity v (Havok's hard keyframe: toward this frame's pose over the step), layer PX_LAYER_BONES. In integrate's
 * capsule casts only, not the sweep / lift / support spheres (LIVE 2026-12-25, enematk takes/px/bw3460: the player
 * walked into the Burg's c3460, 101 manifold points on its layer-11 bodies; the model to 0.04 cm per update with them
 * in the capsule casts only, 0.9 cm in the spheres too); a contact on one is a plane of priority 1 moving with v
 * (hkpCharacterProxy: a keyframed body) */
typedef struct {
    float a[3], b[3], r, v[3];
    int layer;
} PxBody;
#define PX_BODY_BLOCK 0x7FFFFFFE
/* the bodies the next updates see (read during px_update: keep the list alive) */
void px_bodies(const PxBody *b, int n);

/* a proxy standing at feet: no contacts, no slide, grounded; the player's shape */
void px_init(PxProxy *p, const float feet[3]);
/* the character's proxy: capsule radius r and height h, dyn = +0x23C bit 0x20 (LIVE 2026-12-24, every character in
 * Firelink and the Burg: the capsule from 0 to h with radius r, axis r .. h - r, +0x224 = h, +0x228 = r for r 0.1, 0.4,
 * 0.6; bit 0x20 set for the player only) */
void px_shape(PxProxy *p, float r, float h, int dyn);

/* One proxy update (one frame at DSR's 60 Hz): want = the desired displacement this frame in the character's frame
 * (ChrProxy+0x70), yaw = its rotation about up (+0x4), dt = the frame's time (1/60), x1f8 = ChrProxy+0x1F8 (a doubled
 * sweep reach), gm = the gravity multiplier (+0x1E4: the TAE's type-27 ramp, 0 in an ignore-gravity window), mask = the
 * solid hit filters (COL_SOLID). */
#define PX_ST_1F2 1u /* ChrProxy+0x1F2: FUN_14032FC90 (ChrActionFlag 27, ctx+0xA0 bit 0x1000: a jump's take-off) */
#define PX_ST_1F4 2u /* +0x1F4 */
#define PX_ST_240 4u /* +0x240 */
/* states: the PX_ST_* the character sets before this update in the same frame (FUN_14031FCA0) */
void px_update(PxProxy *p, const float want[3], float yaw, float dt, int x1f8, float gm, unsigned states,
               unsigned mask);

#endif
