/* speffect.c against what DSR did (ps2/proto/tests/speffect_cases.txt, recorded frame by frame from the running game):
 * each case puts made-up rows on one character and gives, for every frame recorded, the HP, the gauges and the list.
 * Everything must match exactly: which rows, in which order, their clocks to the last bit, HP to the point.
 *   cc -std=gnu99 -Isrc '-D_Static_assert(a,b)=' tests/speffect_test.c src/speffect.c -lm && ./a.out tests/speffect_cases.txt
 * (the layout asserts of the generated headers are the EE's: 32-bit pointers). tools/ci/offline.sh runs it. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "combat.h"

#define ROWS 4
static SpRow rows[ROWS];
static float vals[ROWS * 16];
static unsigned char fields[ROWS * 16];
static SpeffectData data = {rows, vals, fields, 0, 0};
const SpeffectData *speffect_data = &data;

static CombatChr me, other;
CombatChr *combat_chr(int slot) { return slot == 0 ? &me : slot == 1 ? &other : 0; }
int test_active(void) { return 0; }

static char got[512], want[512], was[1024];

static void line(void *user, int id, float left, float tick, int flags)
{
    unsigned a, b;
    (void)user;
    memcpy(&a, &left, 4), memcpy(&b, &tick, 4);
    char f[8];
    int n = 0;
    if (flags & SP_NEW) f[n++] = 'n';
    if (flags & SP_COND) f[n++] = 'c';
    if (flags & SP_HELD) f[n++] = 'h';
    if (flags & SP_TICK) f[n++] = 't';
    if (flags & SP_ENDED) f[n++] = 'e';
    f[n] = 0;
    sprintf(got + strlen(got), " | %d %08x %08x %s", id, a, b, n ? f : "-");
}

/* A line without its frame number and clocks */
static const char *but_clocks(const char *s, char *to)
{
    char *t = to;
    for (int word = 0, of = -9; *s; word++) {  /* of: the word's place in its "| id left tick flags" */
        const int n = strcspn(s, " ");
        of = *s == '|' ? 0 : of + 1;
        if (word != 1 && of != 2 && of != 3)
            memcpy(t, s, n), t += n, *t++ = ' ';
        s += n, s += *s == ' ';
    }
    *t = 0;
    return to;
}

/* One hit's effect, "me" on "other": who gets it, and what a guard leaves of it. The numbers are live DSR's (2026-12-30:
 * the Butcher Knife +5 HP, the Chaos Blade -20, the Lifehunt Scythe's 40 bleed, on its wielder; a hollow whose *GuardResist
 * is 65 loses 14 of its own 40 when its blow is guarded, whatever the shield) */
static int hits(void)
{
    static const struct {
        const char *name;
        int on_src, target, guarded, src_guard, points, bleed, src_hp, src_spent, hp, spent;
        int rated;
        float part;  /* the rate of the part hit: DSR's own numbers, an arrow in the hollow's head, a club at 2 */
    } k[] = {
        {"heals who strikes", 1, 0x1f, 0, 0, -5, 0, 305, 0, 300, 0},
        {"hurts who strikes", 1, 0x1f, 0, 0, 20, 0, 280, 0, 300, 0},
        {"bleeds who strikes", 1, 0x1f, 0, 65, 0, 40, 300, 40, 300, 0},
        {"... guarded", 1, 0x1f, 1, 65, 0, 40, 300, 14, 300, 0},
        {"bleeds who is hit", 0, 0x1f, 0, 65, 0, 40, 300, 0, 300, 40},
        {"... guarded", 0, 0x1f, 1, 65, 0, 40, 300, 0, 300, 20},  /* (the shield of the one hit: 50) */
        {"an arrow's 5 on a head", 0, 0x1f, 0, 0, 0, 5, 300, 0, 300, 6, 1, 1.3f},
        {"its 30", 0, 0x1f, 0, 0, 0, 30, 300, 0, 300, 39, 1, 1.3f},
        {"a club's 33 on a part at 2", 0, 0x1f, 0, 0, 0, 33, 300, 0, 300, 66, 1, 2},
        {"the part's rate not on who strikes", 1, 0x1f, 0, 0, 0, 30, 300, 30, 300, 0, 1, 2},
        {"on a part at 0", 0, 0x1f, 0, 0, 0, 30, 300, 0, 300, 0, 1, 0},
        {"not without Self", 1, 0x1e, 0, 0, -5, 0, 300, 0, 300, 0},
        {"not without Player", 1, 0x17, 0, 0, -5, 0, 300, 0, 300, 0},
        {"without Enemy", 1, 0x1b, 0, 0, -5, 0, 305, 0, 300, 0},
        {"without AI", 1, 0x0f, 0, 0, -5, 0, 305, 0, 300, 0}};
    int bad = 0;
    for (unsigned i = 0; i < sizeof k / sizeof *k; i++) {
        sp_clear(&me), sp_clear(&other);
        memset(&me, 0, sizeof me), memset(&other, 0, sizeof other), memset(rows, 0, sizeof rows);
        me.team = TEAM_PLAYER, other.team = TEAM_ENEMY;
        me.hp = other.hp = 300, me.hp_max = other.hp_max = me.fx.hp_base = other.fx.hp_base = 659;
        me.fx.resist[SPG_BLEED] = other.fx.resist[SPG_BLEED] = 76;
        me.guard_res[SPG_BLEED] = k[i].src_guard, other.guard_res[SPG_BLEED] = 50;
        rows[0].id = 1, rows[0].cond_hp = -1, rows[0].save = -1, rows[0].target = k[i].target, rows[0].nval = 1;
        rows[0].bits = k[i].on_src ? SPB_effectTargetAttacker : 0;
        rows[0].state = k[i].bleed ? 6 : 0;
        fields[0] = k[i].bleed ? SPF_registBlood : SPF_changeHpPoint, vals[0] = k[i].bleed ? k[i].bleed : k[i].points;
        data.nrows = data.nvals = 1;
        sp_put_hit(&other, 1, &me, k[i].guarded, k[i].rated ? &k[i].part : 0);
        const int a = me.fx.spent[SPG_BLEED], b = other.fx.spent[SPG_BLEED];
        for (int f = 0; f < 4; f++)
            sp_update(&me, 1 / 60.0f), sp_update(&other, 1 / 60.0f);
        if (me.hp != k[i].src_hp || a != k[i].src_spent || other.hp != k[i].hp || b != k[i].spent)
            printf("FAIL a hit's effect %s: %d HP, %d bleed on who strikes, %d, %d on who is hit\n", k[i].name, me.hp, a,
                   other.hp, b), bad++;
    }
    return bad;
}

int main(int argc, char **argv)
{
    FILE *f = argc > 1 ? fopen(argv[1], "r") : 0;
    char s[512], name[512] = "";
    int frame = 0, cases = 0, frames = 0, bad = 0, failed = 0;
    if (!f)
        return printf("usage: speffect_test speffect_cases.txt\n"), 2;
    while (fgets(s, sizeof s, f)) {
        s[strcspn(s, "\r\n")] = 0;
        int id, v, n;
        if (!strncmp(s, "case ", 5)) {
            sp_clear(&me);
            memset(&me, 0, sizeof me), memset(&other, 0, sizeof other);
            me.team = TEAM_PLAYER, other.team = TEAM_ENEMY;
            data.nrows = data.nvals = 0;
            snprintf(name, sizeof name, "%s", s + 5), cases++, failed = 0, frame = 0;
        } else if (!strncmp(s, "chr ", 4)) {
            /* HP, maximum, resistances, what the gauges miss, steps since they last came back a point */
            int *r = me.fx.resist, *m = me.fx.spent, beat;
            sscanf(s, "chr %d %d %d %d %d %d %d %d %d %d %d", &me.hp, &me.hp_max, r, r + 1, r + 2, r + 3, m, m + 1, m + 2,
                   m + 3, &beat);
            me.fx.hp_base = me.hp_max, me.fx.beat = beat;
        } else if (!strncmp(s, "row ", 4)) {  /* (by id, ascending) */
            SpRow *r = &rows[data.nrows++];
            int cat, prio, state, bits;
            memset(r, 0, sizeof *r);
            sscanf(s, "row %d %f %f %f %d %d %d %d%n", &r->id, &r->time, &r->interval, &r->cond_hp, &cat, &prio, &state,
                   &bits, &n);
            r->cat = cat, r->prio = prio, r->state = state, r->bits = bits, r->save = -1, r->target = 0x1f;
            r->first = data.nvals;
            float x;
            for (char *p = s + n; sscanf(p, " %d=%f%n", &v, &x, &n) == 2; p += n)
                fields[data.nvals] = v, vals[data.nvals++] = x, r->nval++;
        } else if (sscanf(s, "put %d %d", &id, &v) == 2) {
            const int r = sp_put(&me, id, &me);
            if (r != v)
                printf("FAIL %s: frame %d put %d gives %d, DSR %d\n", name, frame, id, r, v), bad++;
        } else if (sscanf(s, "hp %d", &v) == 1) {
            me.hp = v;
        } else if (sscanf(s, "at %d", &v) == 1) {  /* (a frame the recording missed) */
            for (; frame < v; frame++)
                sp_update(&me, 1 / 60.0f);
        } else if (s[0] == '=') {
            /* "= frame hp max poison toxic bleed curse | id left tick flags ...". Frames without a line of their own are
             * like the one before but for the clocks */
            const int to = atoi(s + 2);
            for (int skipped = 0; frame < to; skipped = 1) {
                if (skipped && strcmp(but_clocks(got, was), but_clocks(want, was + 512)) && !failed++)
                    printf("FAIL %s\n  DSR  %s (still)\n  port %s\n", name, want, got), bad++;
                sp_update(&me, 1 / 60.0f), frame++, frames++;
                sprintf(got, "= %d %d %d", frame, me.hp, me.hp_max);
                for (int g = 0; g < SPG_COUNT; g++)
                    sprintf(got + strlen(got), " %d", me.fx.resist[g] - me.fx.spent[g]);
                sp_each(&me, line, 0);
            }
            if (strcmp(got, s) && !failed++)
                printf("FAIL %s\n  DSR  %s\n  port %s\n", name, s, got), bad++;
            strcpy(want, s);
        }
    }
    bad += hits();
    printf("speffect_test: %d cases, %d frames, %d failed\n", cases, frames, bad);
    return bad != 0 || !cases;
}
