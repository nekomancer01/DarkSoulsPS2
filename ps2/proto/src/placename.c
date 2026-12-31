/* The place's name on entering it (placename.h). As in DSR (live), each entry into another place asks for one showing, the
 * showings come one after the other, and what one says is the place the player is in at that moment: turning back while a
 * name is up changes the words, not the fade. A stretch between two places belongs to neither (dg_floor_name 0): running
 * about there asks for nothing.
 * One name is in memory and in the HUD's texture at a time: it is read as soon as the player stands in its place, which
 * leaves the read the 0.8 s DSR waits anyway. */
#include <stdio.h>
#include <string.h>
#include "chunk.h"
#include "drawgrp.h"
#include "drb.h"
#include "hud.h"
#include "items.h"
#include "loading.h"
#include "pack.h"
#include "placename.h"

/* A showing, live DSR 2026-12-30, 60 pictures a second: nothing yet, then the name fades in, stays, fades out */
#define DELAY 0.8f
#define IN 1.2f
#define HOLD 2.3f
#define OUT 0.5f
#define ASKED_MAX 17  /* (40 entries within 12 s left DSR with 18 to come, within 24 s with 17) */

typedef struct { u32 id; s16 x, y; u16 w, h; u32 off; } Name;  /* names.bin NREC v1 */
#define NAMES_MAX 48
static struct { u32 h[4]; } head[(16 * (6 + NAMES_MAX) + 63) / 64 * 4] __attribute__((aligned(64)));  /* up to NPIX's header */
static const Name *names;
static int nnames;
static unsigned pix_off;  /* NPIX in menu.pak */
static u8 pix[HUD_NAME_BYTES] __attribute__((aligned(64)));

static int place;    /* the one the player is in: the last floor's that belongs to one. -1 not known, 0 none since the start */
static int before;   /* ... when the loading screen came */
static int asked;    /* showings to come */
static float t;      /* seconds into one, < 0 none */
static const Name *have, *want;  /* in the texture; being read */
static int tk;
static const Name *failed;  /* could not be read; tried again on the next entry into a place */

static int up;       /* its name is on the screen */

void placename_reset(void) { place = before = -1, asked = 0, t = -1; }

void placename_init(void)
{
    unsigned off, size, n, bytes;
    ChunkFile f;
    placename_reset();
    if (!menu_pack_head("names.bin", head, sizeof head, &off, &size) ||
        !chunk_open_part(&f, head, sizeof head, size, CHUNK_ID('P', 'N', 'A', 'M'), "names.bin")) {
        printf("TEST error: placename: names.bin unreadable: no place names\n");
        return;
    }
    const u32 *h = chunk_get(&f, CHUNK_ID('N', 'H', 'D', 'R'), 1, NULL);
    const Name *r = chunk_get(&f, CHUNK_ID('N', 'R', 'E', 'C'), 1, &n);
    const u8 *p = chunk_get(&f, CHUNK_ID('N', 'P', 'I', 'X'), 1, &bytes);
    if (!h || !r || !p || n != h[0] * sizeof(Name) || (h[1] & 0xFFFF) * (h[1] >> 16) > sizeof pix) {
        printf("TEST error: placename: names.bin bad\n");
        return;
    }
    names = r, nnames = h[0], pix_off = off + chunk_offset(&f, p);
}

static const Name *find(int id)
{
    for (int i = 0; i < nnames; i++)
        if (names[i].id == (u32)id)
            return &names[i];
    return NULL;
}

/* The texture on its way to name n: what it holds stays until the read is there. A read that comes too late, the player in
 * another place by then, is thrown away */
static void read_name(const Name *n)
{
    if (tk) {
        int got;
        if (!pack_req_done(tk, &got))
            return;
        tk = 0;
        if (got != want->w * want->h)
            printf("TEST error: placename: name %d not read (%d)\n", (int)want->id, got), failed = want;
        else if (want == n)
            hud_name_send(pix, want->w, want->h), have = want;
    }
    if (!n || have == n || failed == n)
        return;
    want = n;
    tk = pack_req_read_first(menu_pack(), pix_off + n->off, pix, n->w * n->h);
}

static void step(float dt)
{
    const int id = dg_floor_name(), covered = loading_covers();
    if (t >= 0 && (t += dt) >= DELAY + IN + HOLD + OUT)
        t = -1;
    if (place < 0)
        place = before = id;  /* where a game goes on it says nothing; from an edge (0) the next place does, whichever (LIVE) */
    if (id > 0 && id != place) {
        place = id, failed = NULL;
        if (find(id) && asked < ASKED_MAX)  /* (F23 has no picture for some) */
            asked++;
    }
    read_name(find(place));
    if (covered) {  /* one showing at most comes of a load: for another place, or for one whose words were still to come. (In
                     * DSR a death waits for every showing asked for, so none is left when its load comes: hud-10) */
        asked = (place != before || asked || (t >= 0 && !up)) && find(place), t = -1;
        return;
    }
    before = place;
    if (t < 0 && asked)
        asked--, t = 0, up = 0;
    if (t >= DELAY && !up) {  /* (once up, it keeps the words it has until the read of others is there: DSR has them at once) */
        const Name *n = find(place);
        up = n && have == n;
        if (!up)
            t = !n || failed == n ? -1 : DELAY;
    }
}

void placename_draw(float dt)
{
    if (!names)
        return;
    step(dt);
    if (t < DELAY || !up)
        return;
    const float u = t - DELAY, a = u < IN ? u / IN : u < IN + HOLD ? 1 : 1 - (u - IN - HOLD) / OUT;
    hud_layout(HUD_NAME_LINE, (int)(0x80 * a));
    hud_name(have->x, have->y, have->w, have->h, (int)(0x80 * a));
}

void placename_test_cmd(const char *s)
{
    int id;
    const int on = t >= DELAY && up ? (int)have->id : 0;
    if (sscanf(s, "%d", &id) == 1)
        printf("TEST place expect %d: %d (floor %d, in %d) %s\n", id, on, dg_floor_name(), place,
               on == id ? "PASS" : "FAIL");
    else
        printf("TEST error place: %s\n", s);
}
