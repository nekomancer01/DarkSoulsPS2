/* The character proxy's simplex solver (Havok's hkpSimplexSolver as DSR's hkpCharacterProxy::integrate runs it):
 * the velocity and displacement that respect every contact plane at once, over one integrate step. */
#ifndef PXSOLVE_H
#define PXSOLVE_H

/* A contact plane (hkSurfaceConstraintInfo): unit normal n towards the character, distance w (the contact's separation
 * less the keep distance; 0 when already inside), the surface's velocity v (a moving body's, plus the penetration
 * recovery push), priority (map 2, keyframed body 1). DSR's proxy has static friction 0, extra up 0 and dynamic friction
 * 1; its extra down friction is 1 in the +0x6D update (px_solve_friction), the only friction path that acts. */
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

/* the planes' extra down static friction for the next solves (the proxy's +0xA4: 1 while ChrProxy+0x6D, else 0) */
void px_solve_friction(float extra_down);
/* the same, with touched[i] = 1 for each plane that was active while time advanced (the solver output's interaction
 * flag, FUN_140AC7210: hkpCharacterProxy::checkSupport reads it) */
int px_solve_touched(const float vin[3], const PxPlane *planes, int np, float dt, float min_dt,
                     float max_surface_speed, float pos[3], float vout[3], float *tout, unsigned char *touched);

#endif
