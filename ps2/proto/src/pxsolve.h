/* The character proxy's simplex solver (Havok's hkpSimplexSolver as DSR's hkpCharacterProxy::integrate runs it):
 * the velocity and displacement that respect every contact plane at once, over one integrate step. */
#ifndef PXSOLVE_H
#define PXSOLVE_H

/* A contact plane (hkSurfaceConstraintInfo): unit normal n towards the character, distance w (the contact's separation
 * less the keep distance; 0 when already inside), the surface's velocity v (a moving body's, plus the penetration
 * recovery push), priority (map 2, keyframed body 1). DSR's proxy has static friction 0 and dynamic friction 1, which
 * make the solver's friction paths no-ops: they are not implemented. */
typedef struct {
    float n[3], w, v[3];
    int prio;
} PxPlane;

#define PX_MAX_PLANES 32

/* One solve from velocity vin over dt: *pos the displacement, *vout the velocity, *tout the time used (the step ends
 * early once a plane change comes after min_dt). max_surface_speed: the proxy's maxCharacterSpeedForSolver (10).
 * Returns 0 if np exceeds PX_MAX_PLANES. */
int px_solve(const float vin[3], const PxPlane *planes, int np, float dt, float min_dt, float max_surface_speed,
             float pos[3], float vout[3], float *tout);

#endif
