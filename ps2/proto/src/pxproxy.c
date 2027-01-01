/* DSR's character proxy (pxproxy.h; notes/MOVEMENT.md, "The character proxy"). Each step cites the exe function it
 * follows (READ); the constants are the player proxy's, read live from DSR's memory (LIVE: hkpCharacterProxy at
 * ChrProxy+0x38, ChrProxy fields) or stored in the exe (CONST: DAT_ / addresses). One rule is EMPIRICAL, fitted to
 * recordings of DSR: the order of tied cast hits and start points (cast()). The reference model these rules were
 * first checked in follows DSR's recorded proxy to under a millimetre per update over ~8,500 updates (walls, stairs,
 * slopes, slides, falls, jumps, rolls, the lift); this file replays it to under 0.4 mm per update in 25 of 26
 * recordings (TECH_DEBT collision-2 / -18 / -19 for the rest). */
#include <math.h>
#include <string.h>
#include "collision.h"
#include "pxgeom.h"
#include "pxproxy.h"
#include "pxsolve.h"

/* Havok proxy (live, hkpCharacterProxy offsets); the shape is the character's (px_shape): the player's capsule r 0.4,
 * axis 0.4 .. 1.1 above the proxy position (shape phantom, live) */
#define PX_R (p->r)
#define PX_AXIS_A (p->r)
#define PX_AXIS_B (p->h - p->r)
#define PX_KEEP 0.05f           /* +0xA8 keepDistance */
#define PX_KEEP_TOL 0.1f        /* +0xAC keepContactTolerance */
#define PX_ANGLE_SENS 10.0f     /* +0xB0 contactAngleSensitivity */
#define PX_MAX_SV 10.0f         /* +0xB8 maxCharacterSpeedForSolver */
#define PX_MAX_SLOPE_COS 0.5f   /* +0xD8 maxSlopeCosine */
#define PX_RECOVER 1.0f         /* +0xDC penetrationRecoverySpeed */
#define PX_MAX_CAST_IT 10       /* +0xE0 maxCastIterations */
#define PX_CAST_MAX_EXTRA 0.01f /* integrate's cast input maxExtraPenetration (DAT_1412DC48C) */
#define PX_EPS 1.1920929e-07f   /* DAT_14130CA90 / the lift and sweep casts' tolerances (0x34000000) */
/* DSR around Havok (ChrProxy, live / exe) */
#define PX_LIFT 0.31f           /* +0xE4 */
#define PX_LIFT_ED 0.8f         /* +0xE8, with the +0xED material class (FUN_1402BC4D0 copies it to +0x6C) */
#define PX_HEADROOM (p->h)      /* +0x224: the lift cast's length (the player's 1.5) */
#define PX_LIFT_R (p->r)        /* +0x228: the lift cast's sphere (0.4) */
#define PX_SWEEP_R (0.8f * p->r) /* 0.8 x +0x228 (DAT_1412B1A24; the player's 0.32) */
#define PX_SWEEP_D 0.8f         /* +0xE0: the sweep's reach below the lift */
#define PX_SWEEP_START 0.01f    /* DAT_141A2AE74 */
#define PX_GRAVITY -9.8f        /* world gravity (live) */
#define PX_AIR_XZ 0.975f        /* +0xF0: airborne x / z scale per update */
#define PX_SLIDE_G -0.5f        /* DAT_141A2AE48 */
#define PX_SLIDE_DECAY 0.65f    /* DAT_141A2AE4C */
#define PX_SLIDE_STOP2 0.005f   /* DAT_14130AD10 */
#define PX_COS35 0.81915204f    /* DAT_141A2AE50 35 deg: the slide slope */
#define PX_STILL2 1e-8f         /* DAT_14130D8C0 */

#define PX_STARTS_MAX 96
#define PX_HITS_MAX 96

#ifdef PX_TRACE  /* (host debug builds: a printout of each integrate iteration; px_trace switches it on) */
#include <stdio.h>
int px_trace;
#define TR(...) do { if (px_trace) printf(__VA_ARGS__); } while (0)
#else
#define TR(...) do { } while (0)
#endif

static inline float dot3(const float *a, const float *b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
static inline void cpy3(float *o, const float *a) { o[0] = a[0], o[1] = a[1], o[2] = a[2]; }

/* ---- casts over the map ---- */
typedef struct { float f; PxContact c; unsigned char material; } PxHit;
typedef struct {
    float p[3], q[3], d[3], r, tol, mx;
    PxContact starts[PX_STARTS_MAX];
    int nstart, want_starts, sphere;
    PxHit hits[PX_HITS_MAX];
    int nhit;
    int ntry;  /* start points offered (over PX_STARTS_MAX: the cache's visit order would matter, walk the map) */
} Cast;
/* the one cast buffer (large: not on the stack): no cast's results are read after the next cast of another function
 * begins (integrate, the lift, the support test, the sweep and the anti-tunnel cast never nest) */
static Cast cast_buf;

#define PX_MEMO_MAX 32
static PxSegTri memo[PX_MEMO_MAX];
static struct { int tri, block; } memo_k[PX_MEMO_MAX];
static int memo_n;
static float memo_pq[6];
static int memo_ok;  /* memo_pq holds the segment of the memo's entries */
static int cast_fn(const ColTri *t, void *u)
{
    Cast *k = u;
    float sg, sn[3], hf, hn[3], hg;
    /* (lossless-collision: the hits the cast's reader can use - a sphere cast those within 1e-5 of the first, the
     * capsule cast with start points its first alone, the move cast every one) */
    const int cut = !k->nhit ? 0 : k->sphere ? 2 : k->want_starts ? 1 : 0;
    /* (the start distance shared by the casts of one segment: memo keyed by the triangle) */
    PxSegTri *m = NULL;
    if (!k->sphere) {
        for (int i = 0; i < memo_n; i++)
            if (memo_k[i].tri == t->tri && memo_k[i].block == t->block) {
                m = &memo[i];
                break;
            }
        if (!m && memo_n < PX_MEMO_MAX) {
            memo_k[memo_n].tri = t->tri, memo_k[memo_n].block = t->block;
            m = &memo[memo_n++];
            m->have = 0;
        }
    }
    int fl = px_cast_tri_memo(k->p, k->q, k->d, k->r, t->a, t->b, t->c, k->tol, k->mx, cut, cut ? k->hits[0].f : 0, m,
                              &sg, sn, &hf, hn, &hg);
    if ((fl & PX_CAST_START) && k->want_starts && k->ntry++ < PX_STARTS_MAX) {
        PxContact *s = &k->starts[k->nstart++];
        cpy3(s->n, sn), s->d = sg, s->tri = t->tri, s->block = t->block;
    }
    if (fl & PX_CAST_HIT) {
        /* by fraction; equal fractions (several surfaces touched at 0) by triangle number. EMPIRICAL: DSR's order
         * there is its broadphase's (the cast collector's quicksort is unstable, FUN_140879980), not visible from
         * outside; the triangle order has matched DSR in every such tie seen but one (the rock slope's). A full list
         * keeps the first ones: a later hit goes in over the last when it comes before it */
        int i;
        if (k->nhit < PX_HITS_MAX)
            i = k->nhit++;
        else {
            const PxHit *l = &k->hits[PX_HITS_MAX - 1];
            if (!(l->f > hf ||
                  (l->f == hf && (l->c.block > t->block || (l->c.block == t->block && l->c.tri > t->tri)))))
                return 0;
            i = PX_HITS_MAX - 1;
        }
        while (i > 0 && (k->hits[i - 1].f > hf ||
                         (k->hits[i - 1].f == hf &&
                          (k->hits[i - 1].c.block > t->block ||
                           (k->hits[i - 1].c.block == t->block && k->hits[i - 1].c.tri > t->tri)))))
            k->hits[i] = k->hits[i - 1], i--;
        PxHit *h = &k->hits[i];
        h->f = hf, cpy3(h->c.n, hn), h->c.d = hg, h->c.tri = t->tri, h->c.block = t->block, h->material = t->material;
    }
    return 0;
}

static int nnear_c = -1, nnear_b = -1;  /* (the near lists below: -1 none) */
/* the other characters' capsules (px_chars) */
static const PxChar *chars;
static int nchars, self_char = -1, self_layer = PX_LAYER_PLAYER;

void px_chars(const PxChar *c, int n, int self, int layer)
{
    chars = c, nchars = n, self_char = self, self_layer = layer;
    nnear_c = -1;
}

/* the big creatures' ragdoll bodies (px_bodies) */
static const PxBody *bodies;
static int nbodies;

void px_bodies(const PxBody *b, int n)
{
    bodies = b, nbodies = n;
    nnear_b = -1;
}

/* the characters and bodies a cast inside the update's box can meet (lossless-collision): the per-character filters
 * and the box test once per update instead of once per cast; a cast outside the box walks the whole lists */
#define PX_NEAR_MAX 64
static unsigned short near_c[PX_NEAR_MAX], near_b[PX_NEAR_MAX];
static float near_lo[3], near_hi[3];
static void near_build(const float lo[3], const float hi[3])
{
    cpy3(near_lo, lo), cpy3(near_hi, hi);
    nnear_c = 0;
    for (int i = 0; i < nchars; i++) {
        const PxChar *o = &chars[i];
        if (i == self_char || o->r <= 0 || !px_layers_collide(self_layer, o->layer))
            continue;
        const float s0[3] = {o->x, o->y + o->r, o->z}, s1[3] = {o->x, o->y + o->h - o->r, o->z};
        if (s0[0] + o->r < lo[0] || s0[0] - o->r > hi[0] || s0[2] + o->r < lo[2] || s0[2] - o->r > hi[2] ||
            s1[1] + o->r < lo[1] || s0[1] - o->r > hi[1])
            continue;
        if (nnear_c == PX_NEAR_MAX) {
            nnear_c = -1;
            break;
        }
        near_c[nnear_c++] = (unsigned short)i;
    }
    nnear_b = 0;
    for (int i = 0; i < nbodies; i++) {
        const PxBody *o = &bodies[i];
        if (!px_layers_collide(self_layer, o->layer))
            continue;
        float bl[3], bh[3];
        for (int j = 0; j < 3; j++)
            bl[j] = (o->a[j] < o->b[j] ? o->a[j] : o->b[j]) - o->r, bh[j] = (o->a[j] > o->b[j] ? o->a[j] : o->b[j]) + o->r;
        if (bh[0] < lo[0] || bl[0] > hi[0] || bh[1] < lo[1] || bl[1] > hi[1] || bh[2] < lo[2] || bl[2] > hi[2])
            continue;
        if (nnear_b == PX_NEAR_MAX) {
            nnear_b = -1;
            break;
        }
        near_b[nnear_b++] = (unsigned short)i;
    }
}

/* the candidate cache (lossless-collision): every cast of an update inside one box around the feet, gathered once
 * (col_cache_gather) and kept, per character across frames (cc_pos), while its next updates' boxes stay inside it */
#define PX_CC_NEED 0.1f   /* the update's box past the casts' reach */
#define PX_CC_SLACK 0.3f  /* a new gather's box past that, so the next updates' boxes stay inside it */
static void cache_prepare(PxProxy *p, int x1f8, unsigned mask)
{
    /* the casts' reach from the feet: integrate's capsule (from the lifted feet; the feet for +0x6D) widened by
     * keepContactTolerance + keepDistance, the lift's headroom sphere (+0x23C bit 0x20), the sweep's sphere down to its
     * reach, the still test's support sphere */
    const float reach = PX_SWEEP_D * (x1f8 ? 2 : 1), hw = p->r + PX_KEEP_TOL + PX_KEEP;
    const float lift = p->unlifted ? 0 : p->ed ? PX_LIFT_ED : PX_LIFT;
    const float up = lift + p->h + PX_KEEP_TOL + PX_KEEP + (p->dyn ? p->r : 0);
    float down = p->unlifted ? PX_KEEP_TOL + PX_KEEP : reach + 1.6f * p->r + 0.02f;
    down = down > 0.8f * p->r + 0.12f ? down : 0.8f * p->r + 0.12f;
    const float nd = PX_CC_NEED, sl = PX_CC_SLACK;
    float lo[3] = {p->feet[0] - hw - nd, p->feet[1] - down - nd, p->feet[2] - hw - nd};
    float hi[3] = {p->feet[0] + hw + nd, p->feet[1] + up + nd, p->feet[2] + hw + nd};
    near_build(lo, hi);
    /* the current gather (this character's last update, or the one before it), else this character's kept one */
    if (col_cache_covers(lo, hi, mask) || (col_cache_select(p->cc_pos) && col_cache_covers(lo, hi, mask)))
        return;
    for (int i = 0; i < 3; i++)
        lo[i] -= sl, hi[i] += sl;
    p->cc_pos = col_cache_gather(lo, hi, mask);
}

/* Havok's linear cast (hkpWorld::linearCast, the iterative cast per triangle) of the segment base + a..b up (a = b = 0:
 * a sphere, the sweep / lift / support casts; a capsule whose a = b, hitHeight 2 x hitRadius, is still a capsule) with
 * radius r along d */
/* the update's cast box, prepared by its first cast (a still character answered from its support memo casts nothing
 * and gathers nothing); only px_update casts */
static PxProxy *prep_p;
static int prep_x1f8, prep_done;
static unsigned prep_mask;

static void cast(Cast *k, const float base[3], float a, float b, float r, const float d[3], float tol, float mx,
                 int want_starts, unsigned mask)
{
    if (!prep_done && prep_p)
        prep_done = 1, cache_prepare(prep_p, prep_x1f8, prep_mask);
    k->p[0] = base[0], k->p[1] = base[1] + a, k->p[2] = base[2];
    k->q[0] = base[0], k->q[1] = base[1] + b, k->q[2] = base[2];
    cpy3(k->d, d);
    k->r = r, k->tol = tol, k->mx = mx, k->want_starts = want_starts, k->nstart = k->nhit = 0;
    k->sphere = a == 0 && b == 0;
    if (!k->sphere && (!memo_ok || memcmp(memo_pq, k->p, 12) | memcmp(memo_pq + 3, k->q, 12)))  /* (another segment: memo afresh) */
        memo_n = 0, memo_ok = 1, cpy3(memo_pq, k->p), cpy3(memo_pq + 3, k->q);
    float lo[3], hi[3];
    for (int i = 0; i < 3; i++) {
        float m0 = k->p[i] < k->q[i] ? k->p[i] : k->q[i], m1 = k->p[i] > k->q[i] ? k->p[i] : k->q[i];
        lo[i] = (d[i] < 0 ? m0 + d[i] : m0) - r - tol, hi[i] = (d[i] > 0 ? m1 + d[i] : m1) + r + tol;
    }
    k->ntry = 0;
    if (col_cache_each(lo, hi, mask, cast_fn, k) < 0)
        col_each_tri(lo, hi, mask, cast_fn, k);
    else if (k->ntry > PX_STARTS_MAX) {  /* (the first PX_STARTS_MAX in the map walk's order: walk it) */
        k->nstart = k->nhit = k->ntry = 0;
        col_each_tri(lo, hi, mask, cast_fn, k);
    }
    /* the other characters' proxy capsules, in the capsule casts only (integrate's: LIVE 2026-12-24, hollow A's proxy
     * against the player's capsule, havok/model.py --others: every update with the contact to 0.1 mm; the sweep, lift
     * and support spheres do not see them there); after the map's triangles at equal fractions */
    /* (the update's near lists when the cast's box is inside theirs: the same characters in the same order) */
    const int in_near = nnear_c >= 0 && nnear_b >= 0 && lo[0] >= near_lo[0] && lo[1] >= near_lo[1] &&
                        lo[2] >= near_lo[2] && hi[0] <= near_hi[0] && hi[1] <= near_hi[1] && hi[2] <= near_hi[2];
    const int nci = in_near ? nnear_c : nchars, nbi = in_near ? nnear_b : nbodies;
    for (int ii = 0; (a != 0 || b != 0) && ii < nci; ii++) {
        const int i = in_near ? near_c[ii] : ii;
        const PxChar *o = &chars[i];
        if (i == self_char || o->r <= 0 || !px_layers_collide(self_layer, o->layer))
            continue;
        const float s0[3] = {o->x, o->y + o->r, o->z}, s1[3] = {o->x, o->y + o->h - o->r, o->z};
        if (s0[0] + o->r < lo[0] || s0[0] - o->r > hi[0] || s0[2] + o->r < lo[2] || s0[2] - o->r > hi[2] ||
            s1[1] + o->r < lo[1] || s0[1] - o->r > hi[1])
            continue;
        float sg, sn[3], hf, hn[3], hg;
        int fl = px_cast_seg(k->p, k->q, k->d, k->r + o->r, s0, s1, k->tol, k->mx, &sg, sn, &hf, hn, &hg);
        if ((fl & PX_CAST_START) && k->want_starts && k->nstart < PX_STARTS_MAX) {
            PxContact *s = &k->starts[k->nstart++];
            cpy3(s->n, sn), s->d = sg, s->tri = i, s->block = PX_CHAR_BLOCK;
        }
        if ((fl & PX_CAST_HIT) && k->nhit < PX_HITS_MAX) {
            int j = k->nhit++;
            while (j > 0 && k->hits[j - 1].f > hf)
                k->hits[j] = k->hits[j - 1], j--;
            PxHit *h = &k->hits[j];
            h->f = hf, cpy3(h->c.n, hn), h->c.d = hg, h->c.tri = i, h->c.block = PX_CHAR_BLOCK, h->material = 0;
        }
    }
    /* the big creatures' ragdoll bodies: keyframed rigid bodies, in the capsule casts only (LIVE, px_bodies); after
     * the characters at equal fractions */
    for (int ii = 0; (a != 0 || b != 0) && ii < nbi; ii++) {
        const int i = in_near ? near_b[ii] : ii;
        const PxBody *o = &bodies[i];
        if (!px_layers_collide(self_layer, o->layer))
            continue;
        float bl[3], bh[3];
        for (int j = 0; j < 3; j++)
            bl[j] = (o->a[j] < o->b[j] ? o->a[j] : o->b[j]) - o->r, bh[j] = (o->a[j] > o->b[j] ? o->a[j] : o->b[j]) + o->r;
        if (bh[0] < lo[0] || bl[0] > hi[0] || bh[1] < lo[1] || bl[1] > hi[1] || bh[2] < lo[2] || bl[2] > hi[2])
            continue;
        float sg, sn[3], hf, hn[3], hg;
        int fl = px_cast_seg(k->p, k->q, k->d, k->r + o->r, o->a, o->b, k->tol, k->mx, &sg, sn, &hf, hn, &hg);
        if ((fl & PX_CAST_START) && k->want_starts && k->nstart < PX_STARTS_MAX) {
            PxContact *s = &k->starts[k->nstart++];
            cpy3(s->n, sn), s->d = sg, s->tri = i, s->block = PX_BODY_BLOCK;
        }
        if ((fl & PX_CAST_HIT) && k->nhit < PX_HITS_MAX) {
            int j = k->nhit++;
            while (j > 0 && k->hits[j - 1].f > hf)
                k->hits[j] = k->hits[j - 1], j--;
            PxHit *h = &k->hits[j];
            h->f = hf, cpy3(h->c.n, hn), h->c.d = hg, h->c.tri = i, h->c.block = PX_BODY_BLOCK, h->material = 0;
        }
    }
    if (a == 0 && b == 0 && k->nhit > 1) {
        /* a sphere cast (the sweep, the lift, the support test: one closest hit kept): of the hits at the first
         * fraction (to 1e-5: one edge seen from several triangles; above float noise, under the 2.8e-5 DSR resolved by
         * fraction on the stairs) the last triangle wins (EMPIRICAL, LIVE: the Firelink stairs' coincident subparts of
         * materials 1 and 103, DSR grounds on the 103 one; at exact ties DSR's own rounding flips it: TECH_DEBT
         * collision-18);
         * integrate's capsule casts keep triangle order (the spawn ledge's and the rock slope's fraction-0 ties) */
        int n = 1;
        while (n < k->nhit && k->hits[n].f - k->hits[0].f <= 1e-5f)
            n++;
        for (int i = 1; i < n; i++) {
            PxHit h = k->hits[i];
            int j = i;
            while (j > 0 && (k->hits[j - 1].c.block < h.c.block ||
                             (k->hits[j - 1].c.block == h.c.block && k->hits[j - 1].c.tri < h.c.tri)))
                k->hits[j] = k->hits[j - 1], j--;
            k->hits[j] = h;
        }
    }
    /* the start points in triangle order too (the manifold's ties: the first of equal surface distances wins) */
    for (int i = 1; i < k->nstart; i++) {
        PxContact s = k->starts[i];
        int j = i;
        while (j > 0 && (k->starts[j - 1].block > s.block ||
                         (k->starts[j - 1].block == s.block && k->starts[j - 1].tri > s.tri)))
            k->starts[j] = k->starts[j - 1], j--;
        k->starts[j] = s;
    }
}

/* ---- the manifold (FUN_140A7B3E0 updateManifold, FUN_140A7C210 findSurface, FUN_140A7D4C0) ---- */
static float surface_distance(const PxContact *a, const PxContact *b)
{
    /* 0.1 |dv|^2 + 10 (1 - n.n') s^2 + (dd)^2: the bodies' velocities are 0 on the map */
    float dd = a->d - b->d;
    return 10.0f * (1 - dot3(a->n, b->n)) * PX_ANGLE_SENS * PX_ANGLE_SENS + dd * dd;
}

static int find_surface(const PxProxy *p, const PxContact *c)
{
    float best = 0.1f;  /* DAT_141615C5C */
    int bi = -1;
    for (int i = 0; i < p->nman; i++) {
        float sd = surface_distance(c, &p->man[i]);
        if (sd < best)
            best = sd, bi = i;
    }
    return bi;
}

static void man_del(PxProxy *p, int i)
{
    memmove(&p->man[i], &p->man[i + 1], (p->nman - i - 1) * sizeof p->man[0]);
    p->nman--;
}

static void man_add(PxProxy *p, const PxContact *c)
{
    if (p->nman < PX_MAN_MAX)
        p->man[p->nman++] = *c;
}

/* the start points replace the manifold points they continue (surface distance under 1.1, DAT_14132EBB8; none: the
 * point goes); the closest start points not already matched join, then the cast's first hit; then near-duplicates
 * go (under 0.1, from the last point back) */
static void update_manifold(PxProxy *p, const Cast *k, const PxContact *hit)
{
    PxContact tmp[PX_STARTS_MAX];
    int nt = k->nstart;
    memcpy(tmp, k->starts, nt * sizeof tmp[0]);
    float dmin = 3.4e38f;
    for (int j = 0; j < nt; j++)
        dmin = tmp[j].d < dmin ? tmp[j].d : dmin;
    for (int i = p->nman - 1; i >= 0; i--) {
        float best = 1.1f;
        int bj = -1;
        for (int j = 0; j < nt; j++) {
            float sd = surface_distance(&p->man[i], &tmp[j]);
            if (sd < best)
                best = sd, bj = j;
        }
        if (bj < 0)
            man_del(p, i);
        else {
            p->man[i] = tmp[bj];
            tmp[bj] = tmp[--nt];
        }
    }
    for (int j = 0; j < nt; j++)
        if (tmp[j].d == dmin && find_surface(p, &tmp[j]) < 0)
            man_add(p, &tmp[j]);
    if (hit && find_surface(p, hit) < 0)
        man_add(p, hit);
    for (int i = p->nman - 1; i > 0; i--)
        for (int j = i - 1; j >= 0; j--)
            if (surface_distance(&p->man[i], &p->man[j]) < 0.1f) {
                man_del(p, i);
                break;
            }
}

/* contact -> plane (FUN_140A7C040: distance less keepDistance; inside it: distance 0 and a recovery push along the
 * normal) and the steep-slope wall copies (FUN_140A7D250: a contact with 0.01 < n.up < maxSlopeCos also as a vertical
 * plane) */
static int constraints(const PxProxy *p, PxPlane *pl, float travelled)
{
    int n = 0;
    for (int i = 0; i < p->nman && n < PX_MAX_PLANES; i++) {
        PxPlane *q = &pl[n++];
        cpy3(q->n, p->man[i].n);
        q->w = p->man[i].d - PX_KEEP;
        q->v[0] = q->v[1] = q->v[2] = 0;
        q->prio = p->man[i].block == PX_CHAR_BLOCK ? 0 : 2;  /* the fixed map; another character's phantom: 0 */
        if (p->man[i].block == PX_BODY_BLOCK && p->man[i].tri >= 0 && p->man[i].tri < nbodies) {
            /* a keyframed body (hkpCharacterProxy): its velocity, the plane moved by it over the time travelled */
            const PxBody *o = &bodies[p->man[i].tri];
            cpy3(q->v, o->v);
            q->w -= dot3(q->n, o->v) * travelled;
            q->prio = 1;
        }
        if (q->w < -PX_EPS) {
            float s = PX_RECOVER * -q->w;
            q->v[0] += q->n[0] * s, q->v[1] += q->n[1] * s, q->v[2] += q->n[2] * s;
            q->w = 0;
        }
    }
    for (int i = 0, n0 = n; i < n0 && n < PX_MAX_PLANES; i++) {
        float cu = pl[i].n[1];
        if (cu > 0.01f && cu < PX_MAX_SLOPE_COS) {
            float h[3] = {pl[i].n[0], 0, pl[i].n[2]}, ln = sqrtf(h[0] * h[0] + h[2] * h[2]);
            PxPlane *q = &pl[n++];
            q->n[0] = h[0] / ln, q->n[1] = 0, q->n[2] = h[2] / ln;
            q->w = pl[i].w / ln;
            cpy3(q->v, pl[i].v);
            q->prio = pl[i].prio;
        }
    }
    return n;
}

/* hkpCharacterProxy::checkSupport down (FUN_140A790D0, the manifold not refreshed: hk+0xE4 0 on every character,
 * LIVE): the manifold's planes solved for 1/60 s from (0, -1, 0); unchanged (each component within 0.001) or no
 * touched plane facing up past -0.08: unsupported (0), else supported / sliding (1) */
static int check_support(const PxProxy *p)
{
    PxPlane pl[PX_MAX_PLANES];
    unsigned char touched[PX_MAX_PLANES];
    const int np = constraints(p, pl, 0);
    const float down[3] = {0, -1, 0};
    float D[3], vout[3], t;
    px_solve_touched(down, pl, np, 1 / 60.0f, 1 / 60.0f, PX_MAX_SV, D, vout, &t, touched);
    if (fabsf(vout[0] - down[0]) <= 0.001f && fabsf(vout[1] - down[1]) <= 0.001f && fabsf(vout[2] - down[2]) <= 0.001f)
        return 0;
    for (int i = 0; i < np; i++)
        if (touched[i] && -pl[i].n[1] < -0.08f)  /* (n . down below DAT_14146977C) */
            return 1;
    return 0;
}

/* hkpCharacterProxy::integrate (FUN_140A78ED0 / FUN_140A7A210) from *pos with velocity *vel over dt */
static void integrate(PxProxy *p, float pos[3], float vel[3], float dt, unsigned mask)
{
    Cast *const k = &cast_buf;  /* (large: not on the stack) */
    float rem = dt, vel0[3];
    cpy3(vel0, vel);
    for (int it = 0; rem > PX_EPS && it < PX_MAX_CAST_IT; it++) {
        /* the initial cast along the last displacement: start points within keepContactTolerance + keepDistance */
        cast(k, pos, PX_AXIS_A, PX_AXIS_B, PX_R, p->disp, PX_KEEP_TOL + PX_KEEP, PX_CAST_MAX_EXTRA, 1, mask);
        PxContact hit0;
        if (k->nhit) {
            hit0 = k->hits[0].c;
            hit0.d = -k->hits[0].f * dot3(hit0.n, p->disp);  /* (FUN_140A7D3C0: the fraction as a distance) */
        }
        TR("    it %d: rem %.5f vel0 (%.3f %.3f %.3f) disp (%.4f %.4f %.4f) starts %d hits %d\n", it, rem, vel0[0],
           vel0[1], vel0[2], p->disp[0], p->disp[1], p->disp[2], k->nstart, k->nhit);
        for (int j = 0; j < k->nstart; j++)
            TR("      start [%+.2f %+.2f %+.2f d%+.3f t%d]\n", k->starts[j].n[0], k->starts[j].n[1], k->starts[j].n[2],
               k->starts[j].d, k->starts[j].tri);
        update_manifold(p, k, k->nhit ? &hit0 : NULL);
        PxPlane pl[PX_MAX_PLANES];
        int np = constraints(p, pl, dt - rem);
        for (int j = 0; j < p->nman; j++)
            TR("      man [%+.2f %+.2f %+.2f d%+.3f t%d]\n", p->man[j].n[0], p->man[j].n[1], p->man[j].n[2],
               p->man[j].d, p->man[j].tri);
        /* the solver from m_velocity each iteration (written back only at the end), minDeltaTime 0.5 keep / |v| */
        float sp = sqrtf(dot3(vel0, vel0)), min_dt = sp > 0 ? 0.5f * PX_KEEP / sp : 0;
        float D[3], vout[3], tsol;
        px_solve(vel0, pl, np, rem, min_dt, PX_MAX_SV, D, vout, &tsol);
        TR("      solver D (%.4f %.4f %.4f) vout (%.3f %.3f %.3f) t %.5f (%d planes)\n", D[0], D[1], D[2], vout[0],
           vout[1], vout[2], tsol, np);
        float used = tsol;
        if (fabsf(D[0]) > 0.001f || fabsf(D[1]) > 0.001f || fabsf(D[2]) > 0.001f) {
            /* the cast move (FUN_140A7C650): to the first new surface along D, backed off by keepDistance; the time
             * used scales with the distance covered */
            cast(k, pos, PX_AXIS_A, PX_AXIS_B, PX_R, D, PX_KEEP_TOL + PX_KEEP, PX_CAST_MAX_EXTRA, 0, mask);
            int found = 0;
            for (int i = 0; i < k->nhit && !found; i++) {
                PxContact c = k->hits[i].c;
                float nd = dot3(c.n, D);
                c.d = -k->hits[i].f * nd;
                if (find_surface(p, &c) < 0) {
                    man_add(p, &c);
                    float f = k->hits[i].f;
                    float ff = nd < 0 ? f - PX_KEEP / -nd : f;
                    ff = ff < 0 ? 0 : ff > 1 ? 1 : ff;
                    pos[0] += ff * D[0], pos[1] += ff * D[1], pos[2] += ff * D[2];
                    used = ff * tsol;
                    found = 1;
                }
            }
            if (!found)
                pos[0] += D[0], pos[1] += D[1], pos[2] += D[2];
        } else
            pos[0] += D[0], pos[1] += D[1], pos[2] += D[2];
        rem -= used;
        cpy3(p->disp, D);
        cpy3(vel, vout);
    }
}

/* the still test's query (FUN_1402B0D60): the proxy's capsule at its feet against the ragdoll bodies */
static int bodies_overlap(const PxProxy *p)
{
    const float a[3] = {p->feet[0], p->feet[1] + PX_AXIS_A, p->feet[2]};
    const float b[3] = {p->feet[0], p->feet[1] + PX_AXIS_B, p->feet[2]};
    for (int i = 0; i < nbodies; i++)
        if (bodies[i].layer == PX_LAYER_BONES && px_seg_seg_dist(a, b, bodies[i].a, bodies[i].b) < PX_R + bodies[i].r + PX_KEEP)
            return 1;
    return 0;
}

/* ---- DSR around Havok ---- */
static void set_material(PxProxy *p, unsigned char m)
{
    /* FUN_1402BDCD0 (the collision byte keeps the classes: 300-399 -> 254, 400-599 -> 253, export_collision.py) */
    p->ec = m >= 100 && m < 200, p->ed = m == 254, p->ee = m == 253;
}

/* the lift (FUN_1402BD420): a sphere cast up the headroom from the lifted feet; a hit lowers the lift (to 0 at most) */
static float lift_of(const PxProxy *p, const float feet[3], float ls, unsigned mask)
{
    Cast *const k = &cast_buf;
    const float base[3] = {feet[0], feet[1] + ls, feet[2]}, d[3] = {0, PX_HEADROOM, 0};
    cast(k, base, 0, 0, PX_LIFT_R, d, PX_EPS, PX_EPS, 0, mask);
    if (!k->nhit)
        return ls;
    float l = ls - PX_HEADROOM * (1 - k->hits[0].f);
    return l > 0 ? l : 0;
}

/* the still character's support test (FUN_1402BD650): a sphere r 0.1 from feet + 0.01 down 0.8 x the capsule radius
 * (the player's 0.32) */
static int supported(PxProxy *p, const float feet[3], unsigned mask)
{
    /* (a still character asks the same each update: the last answer while feet, radius, mask and map are the same) */
    if (p->sup_gen == col_gen && p->sup_mask == mask && !memcmp(p->sup_feet, feet, 12) && !memcmp(&p->sup_r, &p->r, 4))
        return p->sup_val;
    Cast *const k = &cast_buf;
    const float base[3] = {feet[0], feet[1] + 0.01f, feet[2]}, d[3] = {0, -0.8f * p->r, 0};
    cast(k, base, 0, 0, 0.1f, d, PX_EPS, PX_EPS, 0, mask);
    cpy3(p->sup_feet, feet), p->sup_r = p->r, p->sup_mask = mask, p->sup_gen = col_gen, p->sup_val = k->nhit > 0;
    return p->sup_val;
}

/* the ground sweep (FUN_1402BCB00) from the proxy after integrate: returns the feet offset (+0xC4) */
static float sweep(PxProxy *p, const float pos[3], float l, int x1f8, float gm, unsigned st, unsigned mask)
{
    Cast *const k = &cast_buf;
    p->gn[0] = 0, p->gn[1] = 1, p->gn[2] = 0;
    float reach = PX_SWEEP_D * (x1f8 ? 2 : 1);
    /* +0x1F3: the sphere starts at the capsule's centre (ChrProxy+0x40's vtable +0x50, FUN_140879390: (A + B) / 2) */
    const float s0 = p->f1f3 ? 0.5f * (PX_AXIS_A + PX_AXIS_B) : PX_SWEEP_START + PX_SWEEP_R;
    const float base[3] = {pos[0], pos[1] + s0, pos[2]};
    const float d[3] = {0, -(s0 + l + reach + PX_SWEEP_R), 0};
    cast(k, base, 0, 0, PX_SWEEP_R, d, PX_EPS, PX_EPS, 0, mask);
    for (int i = 0; i < k->nhit && i < 3; i++)
        TR("    sweep hit f %.9f t%d m%d n (%.3f %.3f %.3f)\n", k->hits[i].f, k->hits[i].c.tri, k->hits[i].material,
           k->hits[i].c.n[0], k->hits[i].c.n[1], k->hits[i].c.n[2]);
    p->grounded = 0, p->gtri = p->gblock = -1;
    float off = -l;
    if (k->nhit) {
        const PxHit *h = &k->hits[0];
        float ln = sqrtf(dot3(h->c.n, h->c.n));
        p->gn[0] = h->c.n[0] / ln, p->gn[1] = h->c.n[1] / ln, p->gn[2] = h->c.n[2] / ln;
        float centre_y = base[1] + h->f * d[1], hh = pos[1] - centre_y + PX_SWEEP_R;
        float lim = p->airborne || p->f1f3 ? l : l + PX_R;
        if (!(st & (PX_ST_240 | PX_ST_1F4 | PX_ST_1F2)) && gm >= 1.0f && hh < lim) {  /* (DAT_141615C6C 1.0) */
            off = -hh;
            set_material(p, h->material);
            p->grounded = 1, p->gtri = h->c.tri, p->gblock = h->c.block, p->gmat = h->material;
            p->f1f3 = 0;  /* (grounding clears +0x1F3) */
        } else {
            /* +0x1F2 or a gravity multiplier below 1: the feet follow ground nearer than the lift, ungrounded */
            if ((st & PX_ST_1F2) || gm < 1.0f)
                off = hh < l ? -hh : -l;
            if ((st & PX_ST_240) || hh < l + PX_R || x1f8)
                set_material(p, h->material);
        }
    }
    p->steep = p->ee || p->gn[1] < PX_COS35;
    if (p->ec || p->ed)
        p->steep = 0;
    return off;
}

/* DSR's per-update factor f over a merged update (p->share 60 Hz updates: a concession, enemy-29) */
static float per_update(float f, const PxProxy *p)
{
    return p->share > 1 ? powf(f, p->share) : f;
}

/* the slope slide (FUN_1402BBE40, per update) */
static void slide_update(PxProxy *p)
{
    float *s = p->slide;
    if (!p->steep || p->ec || p->ed) {
        const float k = per_update(PX_SLIDE_DECAY, p);
        s[0] *= k, s[1] *= k, s[2] *= k;
        if (dot3(s, s) < PX_SLIDE_STOP2)
            s[0] = s[1] = s[2] = 0;
    } else {
        const float *n = p->gn;
        float gn = PX_SLIDE_G * n[1];  /* g . n, g = (0, -0.5, 0) */
        const float m = p->share > 1 ? p->share : 1;
        s[0] += m * -gn * n[0], s[1] += m * (PX_SLIDE_G - gn * n[1]), s[2] += m * -gn * n[2];
        s[0] = s[0] < -35 ? -35 : s[0] > 35 ? 35 : s[0];
        s[1] = s[1] < -60 ? -60 : s[1] > 60 ? 60 : s[1];
        s[2] = s[2] < -35 ? -35 : s[2] > 35 ? 35 : s[2];
    }
    p->steep = 0;
}

void px_init(PxProxy *p, const float feet[3])
{
    memset(p, 0, sizeof *p);
    cpy3(p->feet, feet);
    p->gn[1] = 1;
    p->grounded = 1;
    p->gtri = p->gblock = -1;
    px_shape(p, 0.4f, 1.5f, 1);
    p->follow = 1;
}

void px_shape(PxProxy *p, float r, float h, int dyn)
{
    p->r = r, p->h = h, p->dyn = (unsigned char)(dyn != 0);
}

void px_update(PxProxy *p, const float want[3], float yaw, float dt, int x1f8, float gm, unsigned st, unsigned mask)
{
    if (!(dt > 0))
        return;  /* (no time: no update; the velocity below divides by dt) */
    if (st & PX_ST_1F2)
        p->f1f3 = 1;  /* (FUN_14031FCA0: +0x1F3 latched while +0x1F2) */
    /* FUN_140379880: +0x1F0 = !+0x32; a +0x6D character is not airborne for its first second off the ground */
    p->airborne = !p->grounded && !(p->unlifted && p->airtime < 1.0f);
    float d0[3];  /* +0xD0 as this update reads it (then it takes the last integrate's velocity, 0x1402BBE40) */
    cpy3(d0, p->d0);
    cpy3(p->d0, p->hvel);
    const int no_slide = (st & (PX_ST_1F2 | PX_ST_1F4)) != 0;  /* (no slide in states +0x1F2 / +0x1F4) */
    if (!no_slide)
        slide_update(p);
    float v[3];
    if (no_slide) {
        float s = sinf(yaw), c = cosf(yaw);
        v[0] = (c * want[0] + s * want[2]) / dt, v[1] = want[1] / dt, v[2] = (-s * want[0] + c * want[2]) / dt;
    } else if ((p->f1f3 || (p->unlifted && !p->grounded)) && !p->airborne) {
        cpy3(v, d0);  /* +0x1F3, or +0x6D off the ground: +0xD0 carried (two integrates back), the move ignored */
    } else if (p->airborne) {
        /* the proxy's own velocity out of the last integrate, clamped (DAT_141A2AE54 / 58 / 5C), x / z damped */
        v[0] = p->hvel[0] < -6 ? -6 : p->hvel[0] > 6 ? 6 : p->hvel[0];
        v[1] = p->hvel[1] < -50 ? -50 : p->hvel[1] > 1 ? 1 : p->hvel[1];
        v[2] = p->hvel[2] < -6 ? -6 : p->hvel[2] > 6 ? 6 : p->hvel[2];
        const float k = per_update(PX_AIR_XZ, p);
        v[0] *= k, v[2] *= k;
    } else {
        /* the desired displacement turned by the yaw about up (FUN_1408E53E0), per second, plus the slide */
        float s = sinf(yaw), c = cosf(yaw);
        v[0] = (c * want[0] + s * want[2]) / dt + p->slide[0];
        v[1] = want[1] / dt + p->slide[1];
        v[2] = (-s * want[0] + c * want[2]) / dt + p->slide[2];
    }
    /* a still, supported character skips the Havok step (FUN_1402BB150) - unless its capsule overlaps a big creature's
     * ragdoll body (FUN_1402B0D60: Havok getClosestPoints with filter 0x34, layer 52, which meets 11 alone), tested
     * while a big creature updates (bones_gate), every update for the player (+0x23C bit 0x20), every 10th (+0x100)
     * for the others. Overlap = the capsules within keepDistance of each
     * other (LIVE, the giant rat walking into the player: not at 7.8 cm, at 2 cm or a little more) */
    memo_n = 0, memo_ok = 0;  /* (each update afresh: the map may change between updates) */
    prep_p = p, prep_x1f8 = x1f8, prep_mask = mask, prep_done = 0;  /* (cache_prepare at the first cast) */
    p->ran = 0;
    const int still_test = p->bones_gate && nbodies > 0 && (p->dyn || p->ticks % 10 == 0);
    p->ticks++;
    if (dot3(v, v) <= PX_STILL2 && supported(p, p->feet, mask) && !(still_test && bodies_overlap(p))) {
        if ((st & (PX_ST_1F4 | PX_ST_1F2)) || gm < 1.0f)
            p->grounded = 1;  /* (FUN_1402BB150 does the same for a skipped update) */
        else
            p->f1f3 = 0;  /* a carry of no velocity on the ground is over (ASSUMED, for the sweep that would ground it: an
                           * object used right after a spawn, its motion's flag 27, left the player unable to walk) */
        return;
    }
    p->ran = 1;
    if (!no_slide)  /* (FUN_1402BBE40: no gravity in states +0x1F2 / +0x1F4 either) */
        v[1] += PX_GRAVITY * dt * gm;  /* (the y part scaled by +0x1E4) */
    if (p->unlifted) {  /* FUN_1402BC9B0: integrate from the feet (extra down friction 1), then checkSupport */
        float pos[3];
        cpy3(pos, p->feet);
        px_solve_friction(1.0f);
        integrate(p, pos, v, dt, mask);
        px_solve_friction(0.0f);
        cpy3(p->hvel, v);
        p->lift = 0;
        p->grounded = check_support(p) || (st & (PX_ST_1F4 | PX_ST_1F2)) || gm < 1.0f;
        p->airtime = p->grounded ? 0 : p->airtime + dt;  /* (+0x1B4, FUN_1402BC4D0) */
        for (int i = 0; i < 3; i++)  /* (FUN_1402BB460: feet += (result - feet) x +0x1C0) */
            p->feet[i] += (pos[i] - p->feet[i]) * p->follow;
        return;
    }
    float ls = p->ed ? PX_LIFT_ED : PX_LIFT;
    /* the headroom-lowered lift with +0x23C bit 0x20 (FUN_1402BC650); else the static one */
    float l = p->dyn ? lift_of(p, p->feet, ls, mask) : ls;
    p->lift = l;
    float pos[3] = {p->feet[0], p->feet[1] + l, p->feet[2]}, pre[3];
    cpy3(pre, pos);
    integrate(p, pos, v, dt, mask);
    cpy3(p->hvel, v);
    /* the anti-tunnel cast (FUN_1402BC870): a capsule r 0.2 along the integrate's move; a hit cuts it there */
    float dm[3] = {pos[0] - pre[0], pos[1] - pre[1], pos[2] - pre[2]};
    if (p->dyn && dot3(dm, dm) > 0) {  /* (with +0x23C bit 0x20) */
        Cast *const k = &cast_buf;
        cast(k, pre, PX_AXIS_A, PX_AXIS_B, 0.2f, dm, PX_EPS, PX_EPS, 0, mask);
        if (k->nhit && k->hits[0].f >= 0 && k->hits[0].f <= 1)
            pos[0] = pre[0] + k->hits[0].f * dm[0], pos[1] = pre[1] + k->hits[0].f * dm[1],
            pos[2] = pre[2] + k->hits[0].f * dm[2];
    }
    /* (deliberately from the static lift ls, +0xE4, not the headroom-lowered one: as the reference model checked
     * against DSR's recorded proxy) */
    float off = sweep(p, pos, ls, x1f8, gm, st, mask);
    if ((st & (PX_ST_1F4 | PX_ST_1F2)) || gm < 1.0f)
        p->grounded = 1;  /* FUN_1402BC4D0 after the update: +0x32 := 1 in these states (never airborne) */
    p->airtime = p->grounded ? 0 : p->airtime + dt;
    const float res[3] = {pos[0], pos[1] + off, pos[2]};
    for (int i = 0; i < 3; i++)  /* (FUN_1402BB460: feet += (result - feet) x +0x1C0) */
        p->feet[i] += (res[i] - p->feet[i]) * p->follow;
}

