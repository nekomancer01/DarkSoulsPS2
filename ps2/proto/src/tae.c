/* Which events of an animation are on (tae.h) */
#include <stdio.h>
#include "tae.h"

/* The events of the stretch (t0, t1]; those past `from` begin in it */
static void walk(TaeTrack *k, float t0, float t1, float from)
{
    for (int i = 0; i < k->list.n; i++) {
        const float s = tae_due(tae_start(&k->list, i));
        const int began = s <= t1 + TAE_EPS && s > from + TAE_EPS, on = s <= t1 + TAE_EPS && t0 + TAE_EPS < tae_due(tae_end(&k->list, i));
        if (!began && !on)
            continue;
        int h = 0;
        while (h < k->n && k->live[h].ev != i)  /* (a loop: at its end and at its start) */
            h++;
        if (h == TAE_LIVE_MAX) {
            printf("TEST error: tae: over %d events at once\n", TAE_LIVE_MAX);
            return;
        }
        if (h == k->n)
            k->n++, k->live[h].type = (short)tae_type(&k->list, i), k->live[h].ev = (short)i, k->live[h].began = k->live[h].on = 0;
        k->live[h].began |= began, k->live[h].on |= on;
    }
}

void tae_play(TaeTrack *k, TaeList list, float t)
{
    k->list = list;
    k->t0 = k->t1 = t;
    k->fresh = 1, k->n = 0;
    walk(k, t, t, -1);
}

void tae_swap(TaeTrack *k, TaeList list)
{
    k->list = list;
    k->n = 0;
    walk(k, k->t0, k->t1, k->t1);
}

void tae_step(TaeTrack *k, TaeList list, float t0, float t1)
{
    k->list = list;
    k->t0 = t0, k->t1 = t1;
    k->n = 0;
    walk(k, t0, t1, t0);
    k->fresh = 0;
}

void tae_wrap(TaeTrack *k, float len)
{
    k->t0 -= len, k->t1 -= len;
    walk(k, k->t0, k->t1, -1);
}

int tae_on(const TaeTrack *k, int type)
{
    for (int i = 0; i < k->n; i++)
        if (k->live[i].type == type && k->live[i].on)
            return k->live[i].ev + 1;
    return 0;
}

int tae_began(const TaeTrack *k, int type)
{
    for (int i = 0; i < k->n; i++)
        if (k->live[i].type == type && k->live[i].began)
            return k->live[i].ev + 1;
    return 0;
}

int tae_on_at(const TaeTrack *k, int type, float t)
{
    for (int i = 0; i < k->list.n; i++)
        if (tae_type(&k->list, i) == type && tae_in(tae_start(&k->list, i), tae_end(&k->list, i), t))
            return i + 1;
    return 0;
}

int tae_began_late(const TaeTrack *k, int ev)
{
    const float s = tae_due(tae_start(&k->list, ev)) + TAE_DT;
    return s <= k->t1 + TAE_EPS && s > k->t0 + TAE_EPS;
}

int tae_steps(const TaeTrack *k, float t[TAE_STEPS_MAX])
{
    int n = (int)((k->t1 - k->t0) / TAE_DT + 0.5f);
    n = n < 1 ? 1 : n > TAE_STEPS_MAX ? TAE_STEPS_MAX : n;
    for (int i = 0; i < n; i++)
        t[i] = k->t1 - (k->t1 - k->t0) * (n - 1 - i) / n;
    return n;
}
