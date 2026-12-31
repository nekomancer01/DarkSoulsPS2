/* Which events of an animation are on. DSR's animations carry events (TAE): "from 0.533 to 0.667 s the blade hits". One
 * tracker per playing animation (the player's body, its upper body, each enemy) works out once a frame which of them began
 * and which are on; whoever acts on an event asks it, and needs no timing of its own.
 *
 * DSR's rule (FUN_140444780, live DSR: the rolls' i-frames, the attack windows; TECH_DEBT esd-18): an event is on in a
 * frame when start <= the time now and the time before it < end. The whole stretch the frame covers counts, so a long frame
 * steps over nothing, and an event is still on in the frame its end falls in.
 *
 * The time is DSR's clock, a running float sum of 1/60: a hair under the frame's own time from 44/60 to 253/60 s and from
 * 677/60 s on. An event time there (they all lie on the 60 Hz grid, to the bit) counts from the next frame: tae_due. Live
 * DSR, frame by frame: the no-turning and parry flags of two hollows' fight, 4,386 frames, and the player's flags, none
 * wrong; without it a frame wrong at every such edge.
 *
 * Some of DSR's systems run before its event walk and see last frame's events: turning, the stamina's recovery, item use
 * (live DSR: 1,115 frames that turn, 440 that recover, 5 drinks). They ask by _late or at a time TAE_DT back. */
#ifndef TAE_H
#define TAE_H

#define TAE_EPS 1e-4f           /* the events lie on the frame grid; the clock's float sum lands a hair off it */
#define TAE_DT (1 / 60.0f)      /* DSR's frame */
#define TAE_LIVE_MAX 24         /* in one frame: 17 is the player's most, 9 an enemy's */
#define TAE_STEPS_MAX 4

/* An animation's events: the player's (player_data.h Window) and an enemy's (enemy.c ChrWin) are records of their own */
typedef struct {
    const void *at;
    int n;
    short size, times;         /* a record's bytes; where its start and end are (its type is first) */
} TaeList;

typedef struct {
    TaeList list;
    float t0, t1;              /* the stretch this frame covered */
    unsigned char fresh;       /* played, not stepped yet */
    unsigned char n;
    struct {
        short type, ev;
        unsigned char began, on;
    } live[TAE_LIVE_MAX];      /* this frame's (began and not on: a play from past its end) */
} TaeTrack;

void tae_play(TaeTrack *k, TaeList list, float t);  /* a new play of an animation from t: what starts up to t begins now */
void tae_swap(TaeTrack *k, TaeList list);           /* another animation in its place, or none (list.n 0): the play goes on, so
                                                  * what lies before now does not begin */
void tae_step(TaeTrack *k, TaeList list, float t0, float t1);  /* once a frame, when its clock has moved from t0 to t1 (or
                                                  * stands, a hit stop: t0 = t1); the list again, its data may have moved.
                                                  * t0 -1: from before its start, for a play nobody looked at yet */
void tae_wrap(TaeTrack *k, float len);             /* after a step past a loop's end: the clock goes on from t1 - len, and the
                                                  * events of the loop's start are this frame's too */

int tae_on(const TaeTrack *k, int type);           /* is an event of this type on: its number + 1 */
int tae_began(const TaeTrack *k, int type);        /* did one begin in this frame: the same */
int tae_on_at(const TaeTrack *k, int type, float t);  /* the same in the one 60 Hz frame that ends at t */
int tae_began_late(const TaeTrack *k, int ev);     /* event number ev began, a 60 Hz frame late (after the step) */
int tae_steps(const TaeTrack *k, float t[TAE_STEPS_MAX]);  /* the 60 Hz frames in this frame, the last at t1 */

static inline float tae_start(const TaeList *l, int i)
{
    return *(const float *)((const char *)l->at + i * l->size + l->times);
}
static inline float tae_end(const TaeList *l, int i)
{
    return ((const float *)((const char *)l->at + i * l->size + l->times))[1];
}
static inline int tae_type(const TaeList *l, int i) { return *(const short *)((const char *)l->at + i * l->size); }

/* The frame an event time counts from (above) */
static inline float tae_due(float s)
{
    const int m = (int)(s * 60 + 0.5f);
    return (m >= 44 && m <= 253) || m >= 677 ? s + TAE_DT : s;
}

/* One event over (t0, t]; over the 60 Hz frame that ends at t */
static inline int tae_over(float start, float end, float t0, float t)
{
    return tae_due(start) <= t + TAE_EPS && t0 + TAE_EPS < tae_due(end);
}
static inline int tae_in(float start, float end, float t) { return tae_over(start, end, t - TAE_DT, t); }

#endif
