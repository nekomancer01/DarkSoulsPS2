/* Character proxy geometry, one triangle at a time: the closest points between the proxy's capsule axis (a segment) or
 * a sphere centre (a point segment) and a triangle, and Havok's iterative linear cast of a capsule / sphere against a
 * triangle (FUN_1408BA260, registered with hkpCapsuleTriangleAgent / hkpSphereTriangleAgent). */
#ifndef PXGEOM_H
#define PXGEOM_H

/* the cast's conservative-advancement early-out distance and iteration cap (the world's agent config, live) */
#define PX_CAST_EARLY_OUT 0.01f
#define PX_CAST_ITERS 20

/* closest points between segment pq and triangle abc: returns the distance, x on the segment, y on the triangle (a
 * segment through the triangle: 0, x == y the crossing point) */
float px_seg_tri(const float p[3], const float q[3], const float a[3], const float b[3], const float c[3], float x[3],
                 float y[3]);

/* One triangle in a linear cast of the segment pq (capsule axis, or p == q a sphere centre) swept by d, radius r (the
 * shape's plus a convex body's). Returns bit 1 when the start separation is under start_tol (*start_gap, start_n:
 * the separation and the normal from the triangle to the shape), bit 2 for a hit (*hit_f the fraction, hit_n the
 * normal there, *hit_gap the separation there). max_extra: the cast's maxExtraPenetration. */
#define PX_CAST_START 1
#define PX_CAST_HIT 2
int px_cast_tri(const float p[3], const float q[3], const float d[3], float r, const float a[3], const float b[3],
                const float c[3], float start_tol, float max_extra, float *start_gap, float start_n[3], float *hit_f,
                float hit_n[3], float *hit_gap);

/* px_cast_tri, told the hits the caller can use (cut 1: none past fcut; 2: none past fcut + 1e-5; 0: every one) */
int px_cast_tri_cut(const float p[3], const float q[3], const float d[3], float r, const float a[3], const float b[3],
                    const float c[3], float start_tol, float max_extra, int cut, float fcut, float *start_gap,
                    float start_n[3], float *hit_f, float hit_n[3], float *hit_gap);

/* px_cast_tri_cut with a memo of the start distance (have 0: computed and kept; 1: used): two casts of one segment
 * against one triangle (integrate's first and move casts from one place) share it */
typedef struct { int have; float d0, x[3], y[3]; } PxSegTri;
int px_cast_tri_memo(const float p[3], const float q[3], const float d[3], float r, const float a[3], const float b[3],
                     const float c[3], float start_tol, float max_extra, int cut, float fcut, PxSegTri *memo,
                     float *start_gap, float start_n[3], float *hit_f, float hit_n[3], float *hit_gap);

/* the same cast against a segment s0 s1 (another character's capsule axis; r: the two radii) */
int px_cast_seg(const float p[3], const float q[3], const float d[3], float r, const float s0[3], const float s1[3],
                float start_tol, float max_extra, float *start_gap, float start_n[3], float *hit_f, float hit_n[3],
                float *hit_gap);

/* the distance between segments p1 q1 and p2 q2 */
float px_seg_seg_dist(const float p1[3], const float q1[3], const float p2[3], const float q2[3]);

#endif
