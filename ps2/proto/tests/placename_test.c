/* placename.c against live DSR (2026-12-30, films of the running game; notes/MENUS.md "Place names"): the player's place over
 * time, and the names that came up. tools/ci/offline.sh runs it:
 *   cc -std=gnu99 -Ilab/stub -Isrc tests/placename_test.c && ./a.out */
#define HUD_H  /* (these two need gsKit: what placename.c takes of them) */
#define LOADING_H
int loading_covers(void);
enum { HUD_NAME_BYTES = 64, HUD_NAME_LINE };
void hud_layout(int l, int a);
void hud_name(int x, int y, int w, int h, int a);
void hud_name_send(const void *p, int w, int h);
#include "../src/placename.c"
#include <stdlib.h>

enum { FIRELINK = 1020, BURG = 1010, PARISH = 1011, READ = 3 };  /* READ: frames one takes */

static const Name rec[] = {{BURG, 0, 0, 16, 1, 0}, {PARISH, 0, 0, 16, 1, 16}, {FIRELINK, 0, 0, 16, 1, 32}};
static int in, covered, fails, left, got, reading, shown, on;

int dg_floor_name(void) { return in; }
int loading_covers(void) { return covered; }
int menu_pack_head(const char *n, void *d, unsigned s, unsigned *o, unsigned *z) { return (void)n, (void)d, (void)s, (int)(*o = *z = 0); }
Pack *menu_pack(void) { return 0; }
int chunk_open_part(ChunkFile *f, const void *b, unsigned h, unsigned s, u32 k, const char *n)
{
    return (void)f, (void)b, (void)h, (void)s, (void)k, (void)n, 0;
}
const void *chunk_get(const ChunkFile *f, u32 id, unsigned v, unsigned *n) { return (void)f, (void)id, (void)v, (void)n, NULL; }
int pack_req_read_first(Pack *p, unsigned off, void *d, unsigned n)
{
    (void)p, (void)d;
    reading = rec[off / 16].id, left = READ, got = fails ? fails--, -5 : (int)n;
    return 1;
}
int pack_req_done(int t, int *n) { return (void)t, --left > 0 ? 0 : (*n = got, 1); }
void hud_name_send(const void *p, int w, int h) { (void)p, (void)w, (void)h, shown = reading; }
void hud_layout(int l, int a) { (void)l, (void)a; }
void hud_name(int x, int y, int w, int h, int a) { (void)x, (void)y, (void)w, (void)h, (void)a, on = shown; }

/* what: "seconds:place ...", 0 a floor of no place, "cover" / "open" a loading screen, "fail" the next read; names: the ones
 * that came up, "/" between two showings */
static const struct { const char *name, *what, *names; float first; } k[] = {
    {"all the way across, each time", "2:1011 9:1010 16:1011", "1011 / 1010 / 1011", 2.8f},
    {"over one end of the bridge, 8 times", "2:1011 4:0 6:1011 8:0 10:1011 12:0 14:1011 16:0 18:1011", "1011", 2.8f},
    {"out and back within the wait", "2:1011 2.4:1010", "1010 / 1010", 2.9f},
    {"back while its name is up", "2:1011 4:1010", "1011 1010 / 1010", 2.8f},
    {"there and back while it is up", "2:1011 4:1010 5.2:1011", "1011 1010 1011 / 1011 / 1011", 2.8f},
    {"three entries at once", "2:1011 2.3:1010 2.6:1011", "1011 / 1011 / 1011", 2.8f},
    {"a game goes on: nothing", "0:1010", "", 0},
    {"a load elsewhere", "2:cover 3:1020 5:open", "1020", 5.8f},
    /* the port's own cases: a loading screen in the wait, a read that fails, one that comes too late */
    {"a load in the wait", "2:1011 2.3:cover 5:open", "1011", 5.8f},
    {"a failed read, later entries", "1:fail 2:1011 9:1010 16:1011", "1010 / 1011", 9.8f},
    {"out and back within a read", "2:1011 5:1010 5.04:1011", "1011 / 1011 / 1011", 2.8f}};

int main(void)
{
    int bad = 0, ups = 0;
    names = rec, nnames = 3;
    for (unsigned i = 0; i < sizeof k / sizeof *k; i++) {
        char out[256] = "";
        const char *s = k[i].what;
        float first = 0;
        int was = 0, last = 0;
        placename_reset(), have = want = failed = NULL, tk = 0;
        in = BURG, covered = fails = 0;
        for (int f = 0; f < 60 * 60; f++) {
            float at;
            int n;
            while (sscanf(s, " %f:%n", &at, &n) == 1 && at * 60 <= f + 0.5f) {
                s += n;
                if (*s == 'c') covered = 1;
                else if (*s == 'o') covered = 0;
                else if (*s == 'f') fails = 1;
                else in = atoi(s);
                s += strcspn(s, " ");
            }
            on = 0;
            placename_draw(1 / 60.0f);
            if (on && on != was)
                sprintf(out + strlen(out), !last ? "%d" : was ? " %d" : " / %d", on), first = first ? first : f / 60.0f, last = on;
            was = on;
        }
        if (strcmp(out, k[i].names) || (first > k[i].first ? first - k[i].first : k[i].first - first) > 0.15f)
            printf("FAIL %s: \"%s\" from %.2f s, expected \"%s\" from %.2f s\n", k[i].name, out, first, k[i].names, k[i].first), bad++;
    }
    /* 40 entries, one every 0.3 s and one every 0.6 s: DSR showed 21 and 22 names */
    for (int slow = 1; slow <= 2; slow++) {
        placename_reset(), in = BURG, ups = 0;
        for (int f = 0, was = 0; f < 60 * 130; f++) {
            if (f >= 60 && (f - 60) % (18 * slow) == 0 && (f - 60) / (18 * slow) < 40)
                in = in == BURG ? PARISH : BURG;
            on = 0, placename_draw(1 / 60.0f);
            ups += on && !was, was = on;
        }
        if (ups < 20 + (slow == 2) || ups > 22)
            printf("FAIL 40 entries: %d names\n", ups), bad++;
    }
    printf("placename_test: %d cases, %d failed\n", (int)(sizeof k / sizeof *k) + 2, bad);
    return bad != 0;
}
