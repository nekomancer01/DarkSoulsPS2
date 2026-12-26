/* The character proxy's simplex solver, as DSR runs it (hkpSimplexSolver: the time loop FUN_140AC7210, the active
 * set FUN_140AC7680, the line FUN_140AC7E50, the point FUN_140AC82B0, the sort FUN_140AC85D0; constants
 * DAT_1412DC488 minimum step 1e-4, DAT_1412ABE48 violation -0.001, penalty growth DAT_1412DCF94 2 / DAT_141471D80).
 * Behaviour as notes/MOVEMENT.md ("The character proxy") describes it, checked against the exe's own solver run
 * in an emulator on ~2,400 random inputs (1-5 planes, plane velocities up to 12 m/s, degenerate pairs and triples,
 * 4-plane reductions). Static friction 0 / dynamic friction 1 (DSR's player proxy, read live) leave only the
 * projections: a plane removes the relative velocity's normal part. */
#include <math.h>
#include <stddef.h>
#include "pxsolve.h"

#define PX_EPS 1.1920929e-07f
#define PX_MIN_STEP 1e-4f
#define PX_VIOL -0.001f
#define PX_PEN_GROW 2.3841858e-07f

typedef struct {
    const PxPlane *p;
    int status[PX_MAX_PLANES];  /* 0 free, 1 / 2: out of the time loop's search (a degenerate set) */
    float maxsv;
} Ctx;

static inline float dot3(const float *a, const float *b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
static inline void cross3(const float *a, const float *b, float *o)
{
    o[0] = a[1] * b[2] - a[2] * b[1], o[1] = a[2] * b[0] - a[0] * b[2], o[2] = a[0] * b[1] - a[1] * b[0];
}
static inline void cpy3(float *o, const float *a) { o[0] = a[0], o[1] = a[1], o[2] = a[2]; }

/* one plane: the velocity relative to the plane loses its normal part */
/* the planes' extra down static friction (hkpCharacterProxy +0xA4: 1 while ChrProxy+0x6D, else 0; FUN_1402BB020);
 * static friction 0, extra up 0, dynamic 1 always (LIVE) */
static float exdown;

void px_solve_friction(float extra_down)
{
    exdown = extra_down;
}

/* one plane (FUN_140AC7B20): the relative velocity's normal part removed; with extra down friction a downward
 * sliding along the plane sticks while it is no faster than the push into it, the plane's horizontal part kept */
static void proj1(const PxPlane *p, const float *v, float *o)
{
    float r[3] = {v[0] - p->v[0], v[1] - p->v[1], v[2] - p->v[2]};
    const float rn = dot3(r, p->n), rn2 = rn * rn, r2 = dot3(r, r);
    float t[3] = {r[0] - p->n[0] * rn, r[1] - p->n[1] * rn, r[2] - p->n[2] * rn};
    const float extra = t[1] <= 0 ? exdown : 0;  /* (t . up <= 0: extra down, else extra up) */
    if (extra <= 0) {
        if (r2 <= rn2) {  /* (static friction 0: (0 + 1) rn^2) */
            cpy3(o, p->v);
            return;
        }
    } else {
        float hz[3] = {p->n[2], 0, -p->n[0]}, h = 0;  /* up x n: the plane's horizontal */
        const float hh = dot3(hz, hz);
        if (hh > PX_EPS) {
            const float s = 1.0f / sqrtf(hh);
            hz[0] *= s, hz[2] *= s;
            h = dot3(hz, t);
            if (h * h <= 0) {  /* (static friction 0) */
                t[0] -= h * hz[0], t[1] -= h * hz[1], t[2] -= h * hz[2];
                h = 0;
            }
        }
        if ((r2 - h * h) - rn2 <= extra * extra * rn2) {
            if (h == 0) {
                cpy3(o, p->v);
                return;
            }
            t[0] = h * hz[0], t[1] = h * hz[1], t[2] = h * hz[2];
        }
    }
    if (extra <= 0)  /* (no friction acted: the plain projection, in its float order) */
        o[0] = p->v[0] + r[0] - p->n[0] * rn, o[1] = p->v[1] + r[1] - p->n[1] * rn, o[2] = p->v[2] + r[2] - p->n[2] * rn;
    else
        o[0] = p->v[0] + t[0], o[1] = p->v[1] + t[1], o[2] = p->v[2] + t[2];  /* (dynamic friction 1: none) */
}

static inline int too_fast(const Ctx *c, const float *x)
{
    return fabsf(x[0]) > c->maxsv || fabsf(x[1]) > c->maxsv || fabsf(x[2]) > c->maxsv;
}

/* two planes: along their line, at a particular velocity meeting both planes' normal speeds (plus half their mean
 * along the line). Parallel planes, or that velocity faster than the solver's limit in a component: both planes
 * leave the search (status 2) and the result is the two single-plane projections, the lower priority first */
static void proj2(Ctx *c, int ia, int ib, const float *v, float *o)
{
    const PxPlane *a = &c->p[ia], *b = &c->p[ib];
    float d[3];
    cross3(a->n, b->n, d);
    float dd = dot3(d, d);
    if (dd > PX_EPS) {
        float s = 1.0f / sqrtf(dd);
        d[0] *= s, d[1] *= s, d[2] *= s;
        float ca = dot3(a->v, a->n), cb = dot3(b->v, b->n), k = dot3(a->n, b->n), det = 1 - k * k;
        float al = (ca - k * cb) / det, be = (cb - k * ca) / det;
        float m[3] = {a->v[0] + b->v[0], a->v[1] + b->v[1], a->v[2] + b->v[2]}, h = 0.5f * dot3(m, d);
        float part[3];
        for (int i = 0; i < 3; i++)
            part[i] = a->n[i] * al + b->n[i] * be + d[i] * h;
        if (!too_fast(c, part)) {
            float r[3] = {v[0] - part[0], v[1] - part[1], v[2] - part[2]}, t = dot3(r, d);
            /* friction along the line (FUN_140AC7E50): the planes' frictions summed and halved (0.5,
             * DAT_141A51290), the extra one by the line's slope; sticks while the line speed is under it */
            const float extra = t * d[1] <= 0 ? exdown + exdown : 0, sf = extra * d[1] * 0.5f;
            if (t * t <= (dot3(r, r) - t * t) * sf * sf) {
                cpy3(o, part);
                return;
            }
            for (int i = 0; i < 3; i++)
                o[i] = part[i] + d[i] * t;
            return;
        }
    }
    c->status[ia] = c->status[ib] = 2;
    float w[3];
    if (b->prio < a->prio)
        proj1(b, v, w), proj1(a, w, o);
    else
        proj1(a, v, w), proj1(b, w, o);
}

/* the active set ascending by priority, ties by the planes' speed (selection, swapping on <=) */
static void sort_active(const Ctx *c, int *act, int n)
{
    for (int i = 1; i < n; i++)
        for (int j = i; j < n; j++) {
            const PxPlane *a = &c->p[act[i - 1]], *b = &c->p[act[j]];
            if (b->prio <= a->prio && (a->prio != b->prio || dot3(b->v, b->v) <= dot3(a->v, a->v))) {
                int t = act[i - 1];
                act[i - 1] = act[j], act[j] = t;
            }
        }
}

/* three planes: the velocity meeting all three normal speeds. Singular or too fast: (sorted active set first when
 * sort_act) all three get status 1 and the result is the pairwise lines A-B, A-C, B-C in turn */
static void proj3(Ctx *c, int ia, int ib, int ic, const float *v, int *sort_act, int nact, float *o)
{
    const float *m0 = c->p[ia].n, *m1 = c->p[ib].n, *m2 = c->p[ic].n;
    float c12[3], c20[3], c01[3];
    cross3(m1, m2, c12), cross3(m2, m0, c20), cross3(m0, m1, c01);
    float det = dot3(m0, c12);
    if (fabsf(det) >= PX_EPS) {
        float r0 = dot3(c->p[ia].v, m0), r1 = dot3(c->p[ib].v, m1), r2 = dot3(c->p[ic].v, m2), x[3];
        for (int i = 0; i < 3; i++)
            x[i] = (c12[i] * r0 + c20[i] * r1 + c01[i] * r2) / det;
        if (!too_fast(c, x)) {
            cpy3(o, x);
            return;
        }
    }
    if (sort_act) {
        sort_active(c, sort_act, nact);
        ia = sort_act[0], ib = sort_act[1], ic = sort_act[2];
    }
    c->status[ia] = c->status[ib] = c->status[ic] = 1;
    float w[3], w2[3];
    proj2(c, ia, ib, v, w);
    proj2(c, ia, ic, w, w2);
    proj2(c, ib, ic, w2, o);
}

static inline int ok(const PxPlane *p, const float *w)
{
    float r[3] = {w[0] - p->v[0], w[1] - p->v[1], w[2] - p->v[2]};
    return dot3(r, p->n) >= PX_VIOL;
}

/* the velocity for the active set act[0 .. *n) (newest last), always from the input velocity vin; drops planes the
 * result already clears (the set shrinks) */
static void solve_active(Ctx *c, int *act, int *n, const float *vin, float *o)
{
    const PxPlane *P = c->p;
    for (;;) {
        if (*n == 1) {
            proj1(&P[act[0]], vin, o);
            return;
        }
        float w[3];
        if (*n == 2) {
            proj1(&P[act[1]], vin, w);
            if (ok(&P[act[0]], w)) {
                act[0] = act[1], *n = 1;
                cpy3(o, w);
                return;
            }
            proj2(c, act[0], act[1], vin, o);
            return;
        }
        if (*n == 3) {
            proj1(&P[act[2]], vin, w);
            if (ok(&P[act[0]], w) && ok(&P[act[1]], w)) {
                act[0] = act[2], *n = 1;
                cpy3(o, w);
                return;
            }
            int red = 0;
            for (int k = 0; k < 2 && !red; k++) {
                proj2(c, act[k], act[2], vin, w);
                if (ok(&P[act[1 - k]], w)) {  /* the pair goes through the two-plane rules again */
                    act[0] = act[k], act[1] = act[2], *n = 2;
                    red = 1;
                }
            }
            if (red)
                continue;
            proj3(c, act[0], act[1], act[2], vin, act, 3, o);
            return;
        }
        /* four: sorted; a three-plane point that clears the fourth replaces it (entry k := entry 2, entry 2 :=
         * entry 3); none does: the four triples in turn, then the first plane with the highest status goes */
        sort_active(c, act, 4);
        int a4 = act[3], done = 0;
        for (int k = 0; k < 3 && !done; k++) {
            proj3(c, act[(k + 1) % 3], act[(k + 2) % 3], act[3], vin, 0, 0, w);
            if (ok(&P[act[k]], w)) {
                act[k] = act[2], act[2] = a4, *n = 3;
                done = 1;
            }
        }
        if (done)
            continue;
        static const int tri[4][3] = {{0, 1, 2}, {0, 1, 3}, {0, 2, 3}, {1, 2, 3}};
        float t[3];
        cpy3(w, vin);
        for (int k = 0; k < 4; k++) {
            proj3(c, act[tri[k][0]], act[tri[k][1]], act[tri[k][2]], w, 0, 0, t);
            cpy3(w, t);
        }
        int top = 0;
        for (int k = 0; k < 4; k++)
            top = c->status[act[k]] > top ? c->status[act[k]] : top;
        for (int k = 0; k < 4; k++)
            if (c->status[act[k]] == top) {
                if (k < 3)
                    act[k] = act[3];
                break;
            }
        *n = 3;
        for (int k = 0; k < 3; k++)
            c->status[act[k]] = 0;
    }
}

int px_solve(const float vin[3], const PxPlane *planes, int np, float dt, float min_dt, float max_surface_speed,
             float pos[3], float vout[3], float *tout)
{
    return px_solve_touched(vin, planes, np, dt, min_dt, max_surface_speed, pos, vout, tout, NULL);
}

int px_solve_touched(const float vin[3], const PxPlane *planes, int np, float dt, float min_dt,
                     float max_surface_speed, float pos[3], float vout[3], float *tout, unsigned char *touched)
{
    if (touched)
        for (int i = 0; i < np && i < PX_MAX_PLANES; i++)
            touched[i] = 0;
    if (np > PX_MAX_PLANES)
        return 0;
    Ctx c;
    c.p = planes, c.maxsv = max_surface_speed;
    float pen[PX_MAX_PLANES];
    unsigned char active[PX_MAX_PLANES];
    for (int i = 0; i < np; i++)
        c.status[i] = 0, pen[i] = 0, active[i] = 0;
    int act[5], na = 0;
    float v[3], total = 0, rem = dt;
    cpy3(v, vin);
    pos[0] = pos[1] = pos[2] = 0;
    while (rem >= 0) {
        /* the next plane the motion reaches: smallest time to contact among free planes it moves into */
        float best_t = rem;
        int best = -1;
        for (int i = 0; i < np; i++) {
            if (active[i] || c.status[i])
                continue;
            const PxPlane *p = &planes[i];
            float r[3] = {v[0] - p->v[0], v[1] - p->v[1], v[2] - p->v[2]}, appr = -dot3(r, p->n);
            if (appr > 0) {
                float q[3] = {pos[0] - p->v[0] * total, pos[1] - p->v[1] * total, pos[2] - p->v[2] * total};
                float d = dot3(q, p->n) + p->w;
                d = (d > PX_EPS ? d : 0) + pen[i];
                if (d < best_t * appr)
                    best_t = d / appr, best = i;
            }
        }
        if (best_t > PX_MIN_STEP) {
            total += best_t, rem -= best_t;
            pos[0] += v[0] * best_t, pos[1] += v[1] * best_t, pos[2] += v[2] * best_t;
            for (int k = 0; touched && k < na; k++)  /* (the active planes' surface time advances: touched) */
                touched[act[k]] = 1;
            if (total > min_dt) {
                cpy3(vout, v);
                *tout = total;
                return 1;
            }
        }
        if (best < 0)
            break;
        act[na++] = best;
        active[best] = 1;
        pen[best] = pen[best] * 2 + PX_PEN_GROW;
        solve_active(&c, act, &na, vin, v);
        for (int i = 0; i < np; i++)
            active[i] = 0;
        for (int k = 0; k < na; k++)
            active[act[k]] = 1;
        if (rem < 0) {
            cpy3(vout, v);
            *tout = total;
            return 1;
        }
    }
    cpy3(vout, v);
    *tout = dt;
    return 1;
}
