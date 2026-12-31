/* Host test of src/tae.c: made-up animations, stepped at many rates, against DSR's rule worked out on its own 60 Hz
 * frames and its own clock, a running float sum compared with no tolerance. cc -std=gnu99 -O2 -Ips2/proto/src ps2/proto/tests/tae_test.c ps2/proto/src/tae.c -lm */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "tae.h"

typedef struct { short type; float start, end; } Rec;         /* as player_data.h Window */
typedef struct { short type, a, b, c; int d; float start, end, more[8]; } Big;  /* as enemy.c ChrWin: times further in */
enum { N = 40, FRAMES = 760 };
static int fails, checks;

#define CHECK(c, ...) do { checks++; if (!(c)) { if (fails++ < 10) printf("FAIL " __VA_ARGS__), putchar('\n'); } } while (0)
#define F(k) ((k) / 60.0f)

static TaeList list_of(const Rec *r, int n) { return (TaeList){r, n, sizeof *r, 4}; }

static float dsr_clock[FRAMES + 8];

/* DSR on whole frames: is event (s, e) on in one of the 60 Hz frames t0 + 1 .. t1? */
static int dsr_on(int s, int e, int t0, int t1)
{
    for (int f = t0 + 1; f <= t1; f++)
        if (F(s) <= dsr_clock[f] && dsr_clock[f - 1] < F(e))
            return 1;
    return 0;
}

/* the first frame whose clock has reached event time s */
static int dsr_first(int s)
{
    int f = 0;
    while (dsr_clock[f] < F(s))
        f++;
    return f;
}

static int live(const TaeTrack *k, int ev, int began)
{
    for (int i = 0; i < k->n; i++)
        if (k->live[i].ev == ev)
            return began ? k->live[i].began : k->live[i].on;
    return 0;
}

/* One play: rate 1, 2, 3, 4 DSR frames a frame, 0 mixed, with hit stops when `stops` */
static void play(unsigned seed, int rate, int stops)
{
    Rec r[N];
    int s[N], e[N], began[N] = {0}, late[N] = {0};
    srand(seed);
    for (int i = 0; i < N; i++) {
        s[i] = rand() % (i % 3 ? 100 : 700), e[i] = s[i] + 1 + rand() % (i % 4 ? 12 : 60);
        r[i] = (Rec){(short)i, F(s[i]), F(e[i])};
    }
    TaeTrack k;
    tae_play(&k, list_of(r, N), 0);
    float t = 0;
    int f = 0, f0;
    if (seed & 1)  /* (looked at only after its first step: that one from before the start) */
        tae_step(&k, list_of(r, N), -1, 0);
    for (int i = 0; i < N; i++) {
        CHECK(live(&k, i, 1) == (s[i] == 0) && live(&k, i, 0) == (s[i] == 0), "seed %u: event %d (%d) on the first frame", seed, i, s[i]);
        began[i] += live(&k, i, 1);
    }
    while (f < FRAMES) {
        int step = rate ? rate : 1 + rand() % 4;
        if (stops && rand() % 5 == 0)
            step = 0;
        f0 = f, f += step;
        const float was = t;
        t += step * TAE_DT;  /* (a float sum, as the game's clock) */
        tae_step(&k, list_of(r, N), was, t);
        float at[TAE_STEPS_MAX];
        const int n = tae_steps(&k, at);
        CHECK(n == (step ? step : 1), "seed %u: %d steps for %d", seed, n, step);
        for (int i = 0; i < N; i++) {
            const int on = step ? dsr_on(s[i], e[i], f0, f) : F(s[i]) <= dsr_clock[f] && dsr_clock[f] < F(e[i]);
            CHECK(live(&k, i, 0) == on && (tae_on(&k, i) != 0) == on, "seed %u rate %d frame %d-%d: event %d (%d-%d) on %d",
                  seed, rate, f0, f, i, s[i], e[i], on);
            began[i] += live(&k, i, 1);
            const int first = dsr_first(s[i]), lb = tae_began_late(&k, i);
            late[i] += lb;
            CHECK(!lb || (first + 1 > f0 && first + 1 <= f), "seed %u frame %d: event %d (%d) began late", seed, f, i, s[i]);
            CHECK(!live(&k, i, 1) || (first > f0 && first <= f), "seed %u frame %d: event %d (%d) began", seed, f, i, s[i]);
            for (int j = 0; step && j < n; j++)
                CHECK((tae_on_at(&k, i, at[j]) != 0) == dsr_on(s[i], e[i], f0 + j, f0 + j + 1), "seed %u step %d", seed, j);
        }
    }
    for (int i = 0; i < N; i++)
        CHECK(began[i] == 1 && late[i] == 1, "seed %u rate %d: event %d began %d times, late %d", seed, rate, i, began[i], late[i]);
}

static void loops(void)
{
    const Rec r[] = {{1, 0, F(2)}, {2, F(50), F(60)}, {3, F(10), F(11)}, {4, 0, F(60)}};
    for (int rate = 1; rate <= 4; rate++) {
        TaeTrack k;
        int began[4] = {0};
        float t = 0;
        tae_play(&k, list_of(r, 4), 0);
        for (int i = 0; i < 4; i++)
            began[i] += live(&k, i, 1);
        for (int f = 0; f < 3 * 60 + 30; f += rate) {
            const float was = t;
            tae_step(&k, list_of(r, 4), was, t += rate * TAE_DT);
            const int tail = live(&k, 1, 0);
            if (t >= 1 - TAE_EPS) {
                tae_wrap(&k, 1), t -= 1;
                CHECK(live(&k, 1, 0) == tail && live(&k, 0, 0) && live(&k, 3, 0), "rate %d: a loop's end and start", rate);
            }
            for (int i = 0; i < 4; i++)
                began[i] += live(&k, i, 1);
        }
        CHECK(began[0] == 4 && began[1] == 3 && began[2] == 4 && began[3] == 4, "rate %d: loops began %d %d %d %d", rate, began[0],
              began[1], began[2], began[3]);
    }
}

static void swaps(void)
{
    const Rec a[] = {{1, F(5), F(6)}, {2, F(10), F(20)}}, b[] = {{1, F(5), F(6)}, {2, F(12), F(30)}, {3, F(20), F(21)}};
    TaeTrack k;
    tae_play(&k, list_of(a, 2), 0);
    int one = 0, three = 0;
    for (int f = 2; f <= 40; f += 2) {
        if (f == 16)
            tae_swap(&k, list_of(b, 3));
        tae_step(&k, f < 16 ? list_of(a, 2) : list_of(b, 3), F(f - 2), F(f));
        for (int i = 0; i < k.n; i++)
            one += k.live[i].type == 1 && k.live[i].began, three += k.live[i].type == 3 && k.live[i].began;
        CHECK((tae_on(&k, 2) != 0) == (f >= 10 && f < 32), "swap: event 2 at %d", f);
    }
    CHECK(one == 1 && three == 1, "swap: began %d %d", one, three);
    tae_play(&k, (TaeList){0}, 0);
    tae_step(&k, (TaeList){0}, 0, 1);
    CHECK(k.n == 0 && !tae_on(&k, 1) && !tae_on_at(&k, 1, 1), "no animation");
    /* (a play from past an event: it begins, and is not on) */
    tae_play(&k, list_of(a, 2), F(7));
    CHECK(k.n == 1 && k.live[0].began && !k.live[0].on && !tae_on(&k, 1), "a late first look");
    const Big g[] = {{7, 1, 2, 3, 4, F(3), F(4), {0}}, {8, 1, 2, 3, 4, F(5), F(9), {0}}};
    tae_play(&k, (TaeList){g, 2, sizeof *g, 12}, 0);
    tae_step(&k, k.list, 0, F(5));
    CHECK(k.n == 2 && tae_on(&k, 7) == 1 && tae_on(&k, 8) == 2, "the wider record");
}

int main(void)
{
    for (int f = 1; f < FRAMES + 8; f++) {
        volatile float sum = dsr_clock[f - 1] + F(1);  /* (float, whatever the host's registers hold) */
        dsr_clock[f] = sum;
    }
    for (unsigned seed = 1; seed <= 60; seed++)
        for (int rate = 0; rate <= 4; rate++)
            play(seed, rate, 0), play(seed, rate, 1);
    loops();
    swaps();
    printf("tae_test: %d checks, %d failed\n", checks, fails);
    return fails != 0;
}
