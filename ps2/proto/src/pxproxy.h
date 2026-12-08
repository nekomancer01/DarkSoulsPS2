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
} PxProxy;

/* a proxy standing at feet: no contacts, no slide, grounded */
void px_init(PxProxy *p, const float feet[3]);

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
