/* Character proxy geometry (pxgeom.h). The closest-point rule (one exact point per triangle: Havok's
 * hkpCapsuleTriangleAgent getClosestPoints FUN_1408A7420, checked against the exe in an emulator on 400 random
 * triangles) and the iterative linear cast (FUN_1408BA260; its early-out 0.01 and 20 iterations are the world agent
 * config's, read live): from the start, a triangle is hit only when the motion closes on it (path . n below
 * -max_extra and gap + path . n <= 0); a gap within the early-out hits at fraction 0 when the motion covers it;
 * otherwise advance by gap / approach and look again: moving away -> no hit; the remaining path along the new normal
 * shorter than the new gap -> no hit; a gap within the early-out -> a hit there; the iterations used up -> a hit where
 * it stands. (notes/MOVEMENT.md, "The character proxy".) */
#include <math.h>
#include <stddef.h>
#include "pxgeom.h"
#define CNT(i) do { } while (0)

static inline float dot3(const float *a, const float *b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
static inline void sub3(const float *a, const float *b, float *o)
{
    o[0] = a[0] - b[0], o[1] = a[1] - b[1], o[2] = a[2] - b[2];
}
static inline void cpy3(float *o, const float *a) { o[0] = a[0], o[1] = a[1], o[2] = a[2]; }
static inline void lerp3(const float *a, const float *d, float s, float *o)
{
    o[0] = a[0] + d[0] * s, o[1] = a[1] + d[1] * s, o[2] = a[2] + d[2] * s;
}

/* the closest point of triangle abc to point pt (Voronoi regions: corners, edges, face) */
/* a triangle's edge vectors and face normal, computed once per cast (lossless-collision: the same arithmetic the
 * closest-point and segment tests did per call, so the same bits) */
typedef struct { float ab[3], ac[3], n[3], bc[3], ca[3], ee[3]; } TriPre;
static inline void tri_pre(const float *a, const float *b, const float *c, TriPre *t)
{
    sub3(b, a, t->ab), sub3(c, a, t->ac), sub3(c, b, t->bc), sub3(a, c, t->ca);
    t->n[0] = t->ab[1] * t->ac[2] - t->ab[2] * t->ac[1], t->n[1] = t->ab[2] * t->ac[0] - t->ab[0] * t->ac[2];
    t->n[2] = t->ab[0] * t->ac[1] - t->ab[1] * t->ac[0];
    t->ee[0] = dot3(t->ab, t->ab), t->ee[1] = dot3(t->bc, t->bc), t->ee[2] = dot3(t->ca, t->ca);
}

static void closest_pt_tri_p(const float *pt, const float *a, const float *b, const float *c, const TriPre *P, float *o)
{
    const float *ab = P->ab, *ac = P->ac;
    float ap[3], bp[3], cp[3];
    sub3(pt, a, ap);
    float d1 = dot3(ab, ap), d2 = dot3(ac, ap);
    if (d1 <= 0 && d2 <= 0) {
        cpy3(o, a);
        return;
    }
    sub3(pt, b, bp);
    float d3 = dot3(ab, bp), d4 = dot3(ac, bp);
    if (d3 >= 0 && d4 <= d3) {
        cpy3(o, b);
        return;
    }
    float vc = d1 * d4 - d3 * d2;
    if (vc <= 0 && d1 >= 0 && d3 <= 0) {
        lerp3(a, ab, d1 / (d1 - d3), o);
        return;
    }
    sub3(pt, c, cp);
    float d5 = dot3(ab, cp), d6 = dot3(ac, cp);
    if (d6 >= 0 && d5 <= d6) {
        cpy3(o, c);
        return;
    }
    float vb = d5 * d2 - d1 * d6;
    if (vb <= 0 && d2 >= 0 && d6 <= 0) {
        lerp3(a, ac, d2 / (d2 - d6), o);
        return;
    }
    float va = d3 * d6 - d5 * d4;
    if (va <= 0 && (d4 - d3) >= 0 && (d5 - d6) >= 0) {
        lerp3(b, P->bc, (d4 - d3) / ((d4 - d3) + (d5 - d6)), o);
        return;
    }
    float den = 1.0f / (va + vb + vc), v = vb * den, w = vc * den;
    o[0] = a[0] + ab[0] * v + ac[0] * w, o[1] = a[1] + ab[1] * v + ac[1] * w, o[2] = a[2] + ab[2] * v + ac[2] * w;
}

/* closest points between segments p1q1 and p2 + d2 (e = d2 . d2), d1 = q1 - p1 and a = d1 . d1 given */
static inline void seg_seg_d(const float *p1, const float *d1, float a, const float *p2, const float *d2, float e,
                             float *x, float *y)
{
    float r[3];
    sub3(p1, p2, r);
    float f = dot3(d2, r), c = dot3(d1, r), b = dot3(d1, d2);
    float denom = a * e - b * b, s = 0, t = 0;
    if (denom > 1e-12f) {
        s = (b * f - c * e) / denom;
        s = s < 0 ? 0 : s > 1 ? 1 : s;
    }
    if (e > 1e-12f)
        t = (b * s + f) / e;
    float ia = a > 1e-12f ? a : 1;
    if (t < 0) {
        s = -c / ia;
        s = s < 0 ? 0 : s > 1 ? 1 : s;
    } else if (t > 1) {
        s = (b - c) / ia;
        s = s < 0 ? 0 : s > 1 ? 1 : s;
    }
    t = t < 0 ? 0 : t > 1 ? 1 : t;
    lerp3(p1, d1, s, x), lerp3(p2, d2, t, y);
}

/* closest points between segments p1q1 and p2q2 */
static void seg_seg(const float *p1, const float *q1, const float *p2, const float *q2, float *x, float *y)
{
    float d1[3], d2[3], r[3];
    sub3(q1, p1, d1), sub3(q2, p2, d2), sub3(p1, p2, r);
    float a = dot3(d1, d1), e = dot3(d2, d2), f = dot3(d2, r), c = dot3(d1, r), b = dot3(d1, d2);
    float denom = a * e - b * b, s = 0, t = 0;
    if (denom > 1e-12f) {
        s = (b * f - c * e) / denom;
        s = s < 0 ? 0 : s > 1 ? 1 : s;
    }
    if (e > 1e-12f)
        t = (b * s + f) / e;
    float ia = a > 1e-12f ? a : 1;
    if (t < 0) {
        s = -c / ia;
        s = s < 0 ? 0 : s > 1 ? 1 : s;
    } else if (t > 1) {
        s = (b - c) / ia;
        s = s < 0 ? 0 : s > 1 ? 1 : s;
    }
    t = t < 0 ? 0 : t > 1 ? 1 : t;
    lerp3(p1, d1, s, x), lerp3(p2, d2, t, y);
}

float px_seg_seg_dist(const float p1[3], const float q1[3], const float p2[3], const float q2[3])
{
    float x[3], y[3], d[3];
    seg_seg(p1, q1, p2, q2, x, y);
    sub3(x, y, d);
    return sqrtf(dot3(d, d));
}

/* px_seg_tri with the triangle's TriPre (dp, dq: (p - a) . n and (q - a) . n, as px_seg_tri computes them) */
static float seg_tri_p(const float *p, const float *q, const float *a, const float *b, const float *c, const TriPre *P,
                       float dp, float dq, float *x, float *y)
{
    CNT(0);
    float best, X[3], Y[3];
    if (dp * dq < 0) {
        float t = dp / (dp - dq), pq[3];
        sub3(q, p, pq);
        lerp3(p, pq, t, X);
        closest_pt_tri_p(X, a, b, c, P, Y);
        float e[3];
        sub3(X, Y, e);
        if (dot3(e, e) < 1e-10f) {
            cpy3(x, X), cpy3(y, X);
            return 0;
        }
    }
    closest_pt_tri_p(p, a, b, c, P, Y);
    float e[3];
    sub3(p, Y, e);
    best = dot3(e, e), cpy3(x, p), cpy3(y, Y);
    closest_pt_tri_p(q, a, b, c, P, Y);
    sub3(q, Y, e);
    if (dot3(e, e) < best)
        best = dot3(e, e), cpy3(x, q), cpy3(y, Y);
    float d1[3];
    sub3(q, p, d1);
    const float aa = dot3(d1, d1);
    const float *E0[3] = {a, b, c}, *Ed[3] = {P->ab, P->bc, P->ca};
    for (int k = 0; k < 3; k++) {
        seg_seg_d(p, d1, aa, E0[k], Ed[k], P->ee[k], X, Y);
        sub3(X, Y, e);
        if (dot3(e, e) < best)
            best = dot3(e, e), cpy3(x, X), cpy3(y, Y);
    }
    return sqrtf(best);
}

static inline float seg_tri_pre(const float *p, const float *q, const float *a, const TriPre *P, const float *b,
                                const float *c, float *x, float *y)
{
    float pa[3], qa[3];
    sub3(p, a, pa), sub3(q, a, qa);
    return seg_tri_p(p, q, a, b, c, P, dot3(pa, P->n), dot3(qa, P->n), x, y);
}

float px_seg_tri(const float p[3], const float q[3], const float a[3], const float b[3], const float c[3], float x[3],
                 float y[3])
{
    TriPre P;
    tri_pre(a, b, c, &P);
    return seg_tri_pre(p, q, a, &P, b, c, x, y);
}

static inline void contact_normal_p(const float *x, const float *y, float dist, const TriPre *P, float *n)
{
    if (dist > 1e-9f)
        sub3(x, y, n);
    else
        cpy3(n, P->n);
    float l = sqrtf(dot3(n, n));
    if (l > 0)
        n[0] /= l, n[1] /= l, n[2] /= l;
}

/* The cheap rejection (lossless-collision): the start distance d0 is at least the distance of the segment's nearer end
 * to the triangle's plane when both ends lie on one side of it; a cast rejects every triangle with d0 - r >= start_tol
 * + len, so one whose plane distance exceeds that by PX_LB_MARGIN (far above the float error of either distance at map
 * coordinates) is rejected without the closest-point tests: the same result */
#ifndef PX_LB_MARGIN
#define PX_LB_MARGIN 0.01f
#endif
/* cut (lossless-collision): the caller needs no hit past fcut - mode 1: none with f > fcut (integrate's first cast
 * reads its first hit alone); mode 2: none with f - fcut > 1e-5 (a sphere cast keeps the hits within 1e-5 of the
 * first: pxproxy.c cast()). The iterates of the linear cast only grow (each adds gap / approach, both positive), so
 * a triangle whose iterate passes the cut would report a later fraction still: it stops there, no hit. Mode 2 also
 * skips a triangle whose plane is so far along the cast that its first iterate (gap / approach >= gap / len) would
 * pass the cut (the margins as the rejection's) */
#define PX_CUT_FMARGIN 1e-4f
int px_cast_tri_memo(const float p[3], const float q[3], const float d[3], float r, const float a[3], const float b[3],
                     const float c[3], float start_tol, float max_extra, int cut, float fcut, PxSegTri *memo,
                     float *start_gap, float start_n[3], float *hit_f, float hit_n[3], float *hit_gap)
{
    float x[3], y[3], n[3];
    CNT(2);
    float len = sqrtf(dot3(d, d));
    TriPre P;
    tri_pre(a, b, c, &P);
    float pa[3], qa[3];
    sub3(p, a, pa), sub3(q, a, qa);
    const float dp = dot3(pa, P.n), dq = dot3(qa, P.n);
    float d0;
    if (memo && memo->have) {  /* (the same segment and triangle: the same start distance and points) */
        d0 = memo->d0, cpy3(x, memo->x), cpy3(y, memo->y);
        goto have_d0;
    }
#ifndef PX_NO_LB
    /* (not a sliver: the cross product's direction error, float eps / sin of the corner, times an edge stays under
     * PX_LB_MARGIN for corners over 1e-3 rad and edges to 10 m) */
    if (dp * dq > 0 && dot3(P.n, P.n) > 1e-6f * P.ee[0] * P.ee[2]) {
        const float m = fabsf(dp) < fabsf(dq) ? fabsf(dp) : fabsf(dq), R = r + start_tol + len + PX_LB_MARGIN;
        if (m * m > R * R * dot3(P.n, P.n))
            return 0;
        if (cut == 2) {
            const float s = len * (fcut + 1e-5f + PX_CUT_FMARGIN), T = r + PX_LB_MARGIN + (s > 0.01f ? s : 0.01f);
            if (m * m > T * T * dot3(P.n, P.n))
                return 0;  /* (mode 2: a sphere cast, its start points not read) */
        }
    }
#endif
    d0 = seg_tri_p(p, q, a, b, c, &P, dp, dq, x, y);
    if (memo)
        memo->have = 1, memo->d0 = d0, cpy3(memo->x, x), cpy3(memo->y, y);
have_d0:
    if (d0 - r >= start_tol + len)
        return 0;
    contact_normal_p(x, y, d0, &P, n);
    float gap = d0 - r;
    int out = 0;
    if (gap < start_tol) {
        *start_gap = gap, cpy3(start_n, n);
        out |= PX_CAST_START;
    }
    if (len < 1e-9f)
        return out;
    float path = dot3(d, n);
    if (!(gap + path <= 0 && max_extra + path < 0))
        return out;
    if (gap <= PX_CAST_EARLY_OUT) {
        if (gap <= 0 || gap <= -path)
            *hit_f = 0, cpy3(hit_n, n), *hit_gap = gap, out |= PX_CAST_HIT;
        return out;
    }
    float f = 0;
    int ok = 0, it;
    for (it = 0; it < PX_CAST_ITERS; it++) {
        CNT(1);
        f += gap / -path;
        if (f > 1)
            break;
        if ((cut == 1 && f > fcut) || (cut == 2 && f - fcut > 1e-5f))
            break;
        float pf[3], qf[3];
        lerp3(p, d, f, pf), lerp3(q, d, f, qf);
        float dist = seg_tri_pre(pf, qf, a, &P, b, c, x, y);
        if (dist < 1e-9f) {
            ok = 1;
            break;
        }
        contact_normal_p(x, y, dist, &P, n);
        path = dot3(d, n);
        if (path >= 0)
            break;
        gap = dist - r;
        if (-path < f * -path + gap)  /* the rest of the path along the new normal is shorter than the gap */
            break;
        if (gap <= PX_CAST_EARLY_OUT) {
            ok = 1;
            break;
        }
    }
    if (it == PX_CAST_ITERS)
        ok = f <= 1;
    if (ok && f <= 1)
        *hit_f = f, cpy3(hit_n, n), *hit_gap = gap, out |= PX_CAST_HIT;
    return out;
}

int px_cast_tri_cut(const float p[3], const float q[3], const float d[3], float r, const float a[3], const float b[3],
                    const float c[3], float start_tol, float max_extra, int cut, float fcut, float *start_gap,
                    float start_n[3], float *hit_f, float hit_n[3], float *hit_gap)
{
    return px_cast_tri_memo(p, q, d, r, a, b, c, start_tol, max_extra, cut, fcut, NULL, start_gap, start_n, hit_f,
                            hit_n, hit_gap);
}

int px_cast_tri(const float p[3], const float q[3], const float d[3], float r, const float a[3], const float b[3],
                const float c[3], float start_tol, float max_extra, float *start_gap, float start_n[3], float *hit_f,
                float hit_n[3], float *hit_gap)
{
    return px_cast_tri_cut(p, q, d, r, a, b, c, start_tol, max_extra, 0, 0, start_gap, start_n, hit_f, hit_n, hit_gap);
}

/* the closest points' normal between two segments (from y to x); coincident: up (as the model) */
static float seg_seg_n(const float *p, const float *q, const float *s0, const float *s1, float *n)
{
    float x[3], y[3], v[3];
    seg_seg(p, q, s0, s1, x, y);
    sub3(x, y, v);
    float dist = sqrtf(dot3(v, v));
    if (dist > 1e-9f)
        n[0] = v[0] / dist, n[1] = v[1] / dist, n[2] = v[2] / dist;
    else
        n[0] = 0, n[1] = 1, n[2] = 0;
    return dist;
}

int px_cast_seg(const float p[3], const float q[3], const float d[3], float r, const float s0[3], const float s1[3],
                float start_tol, float max_extra, float *start_gap, float start_n[3], float *hit_f, float hit_n[3],
                float *hit_gap)
{
    float n[3];
    float len = sqrtf(dot3(d, d));
    float d0 = seg_seg_n(p, q, s0, s1, n);
    if (d0 - r >= start_tol + len)
        return 0;
    float gap = d0 - r;
    int out = 0;
    if (gap < start_tol) {
        *start_gap = gap, cpy3(start_n, n);
        out |= PX_CAST_START;
    }
    if (len < 1e-9f)
        return out;
    float path = dot3(d, n);
    if (!(gap + path <= 0 && max_extra + path < 0))
        return out;
    if (gap <= PX_CAST_EARLY_OUT) {
        if (gap <= 0 || gap <= -path)
            *hit_f = 0, cpy3(hit_n, n), *hit_gap = gap, out |= PX_CAST_HIT;
        return out;
    }
    float f = 0;
    int ok = 0, it;
    for (it = 0; it < PX_CAST_ITERS; it++) {
        f += gap / -path;
        if (f > 1)
            break;
        float pf[3], qf[3];
        lerp3(p, d, f, pf), lerp3(q, d, f, qf);
        float dist = seg_seg_n(pf, qf, s0, s1, n);
        if (dist < 1e-9f) {
            ok = 1;
            break;
        }
        path = dot3(d, n);
        if (path >= 0)
            break;
        gap = dist - r;
        if (-path < f * -path + gap)
            break;
        if (gap <= PX_CAST_EARLY_OUT) {
            ok = 1;
            break;
        }
    }
    if (it == PX_CAST_ITERS)
        ok = f <= 1;
    if (ok && f <= 1)
        *hit_f = f, cpy3(hit_n, n), *hit_gap = gap, out |= PX_CAST_HIT;
    return out;
}
