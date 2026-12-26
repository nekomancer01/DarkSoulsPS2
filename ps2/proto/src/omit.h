/* Character update omission (CHR_OMIT): characters that matter less this frame update every few frames, with the
 * skipped frames' time handed to the update that runs. DSR does this per ChrIns (FUN_14036e8d0, once a frame over the
 * active characters; level at ChrIns +0x164, bit 0 of +0x2a5 = forced by the event command ForceSetOmissionLevel,
 * FUN_1404af3b0):
 *   -1   inactive (not drawn / not loaded)
 *    0   full: in view and among the nearest OMIT_FULL_N in view (the camera's sort, FUN_140373ba0), or a character
 *        the exe marks through ChrIns vtable +0x150 (always 0; ASSUMED here: battle with the player, attacking, hit)
 *    2   in view, past the nearest OMIT_FULL_N; kept at 2 past OMIT_MID_N when inside the near sphere (flag 0x10)
 *    5   in view past the nearest OMIT_MID_N; out of view but within OMIT_NEAR_M of the camera, or marked through
 *        vtable +0x148 (ASSUMED here: AI caution / find)
 *   30   out of view and far
 * A character at level L updates once every L of DSR's 60 Hz frames, one proxy update over the time since its last
 * (LIVE 2026-12-25, enematk omitprobe.py, the Burg: ChrProxy+0x100 stepped every frame at 0, every 2nd at 2, every
 * 5th at 5; 3,158 updates of 22 characters). The three numbers the exe reads from its settings object ([0x141C77E88]
 * +0x2c, +0x30, +0x34; set in Arxan-encrypted code, constructor FUN_140374230) read live the same day: 10, 20, 40 m
 * (the probe's 22 characters: 10 at level 0). */
#ifndef OMIT_H
#define OMIT_H

#include "cvar.h"

#ifndef CHR_OMIT
#define CHR_OMIT cv_CHR_OMIT  /* runtime switch, default 1 (src/cvar.h); 0 = every active character every frame */
#endif
#ifndef OMIT_FULL_N
#define OMIT_FULL_N 10  /* in-view characters at level 0 (exe +0x2c, LIVE) */
#endif
#ifndef OMIT_MID_N
#define OMIT_MID_N 20   /* in-view characters at level 2 or better (exe +0x30, LIVE) */
#endif
#ifndef OMIT_NEAR_M
#define OMIT_NEAR_M 40.0f  /* out of view within this: level 5, not 30 (exe +0x34, LIVE); also the near sphere for in view */
#endif
#ifndef OMIT_DT_MAX
#define OMIT_DT_MAX 0.5f   /* longest step handed to one update: level 30's period (30 / 60 s); more (a long frame)
                            * is dropped: the character's clock runs slow rather than one long step through collision */
#endif

enum { OMIT_OFF = -1, OMIT_FULL = 0 };

typedef struct {
    signed char level;  /* this frame's level */
    unsigned char now;  /* moved to a better level: updates this frame */
    float dt;           /* time gathered since the last update */
    float acc;          /* the schedule's clock: an update each time it passes level / 60 s (DSR's frames) */
    signed char seen;   /* the level acc runs for */
} Omit;

/* what omit_rank needs to know about one active character this frame */
typedef struct {
    Omit *o;
    float cam_d2;      /* squared distance to the camera */
    unsigned char in_view, force_full, alert;
} OmitIn;

/* Levels for this frame's active characters (n of them; in[] is reordered) */
void omit_rank(OmitIn *in, int n);
/* Gathers dt; 1 when the character updates this frame, with the time to step in *run_dt (all the time since its last
 * update). A character at level L updates each time its schedule clock passes L / 60 s (DSR's L frames at 60 Hz: at
 * 30 fps level 2 every frame, level 5 every 2 or 3 frames); phase (its slot index) offsets the clock at a reset so
 * the characters of one level spread over frames. frame: unused (kept for the callers). */
int omit_step(Omit *o, float dt, unsigned frame, unsigned phase, float *run_dt);
/* A character that left the active set: its gathered time is dropped, the next update is at once */
void omit_reset(Omit *o);

/* Totals for the "omit:" log line (enemy.c): character updates run / left out since the last line */
extern unsigned omit_ran, omit_skipped, omit_lv[4];

#endif
