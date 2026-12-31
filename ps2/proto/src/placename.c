/* The place's name on entering it (placename.h). One name is in memory and in the HUD's texture at a time: it is read
 * as soon as the player stands in another place, which leaves the read the 0.8 s DSR waits anyway. */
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

/* Live DSR 2026-12-30, 60 pictures a second: from the first step in the place, then from the name's first frame */
#define DELAY 0.8f
#define IN 1.2f
#define HOLD 2.3f
#define OUT 0.5f

typedef struct { u32 id; s16 x, y; u16 w, h; u32 off; } Name;  /* names.bin NREC v1 */
#define NAMES_MAX 48
static struct { u32 h[4]; } head[(16 * (6 + NAMES_MAX) + 63) / 64 * 4] __attribute__((aligned(64)));  /* up to NPIX's header */
static const Name *names;
static int nnames;
static unsigned pix_off;  /* NPIX in menu.pak */
static u8 pix[HUD_NAME_BYTES] __attribute__((aligned(64)));

static int place;      /* the one the player is in, as far as shown: DSR says a name when the floor's differs. -1 not known */
static float wait, t;  /* seconds in another place; seconds the name has been up, < 0 none */
static const Name *have, *want;  /* in the texture; being read */
static int tk;

void placename_reset(void) { place = -1, wait = 0, t = -1; }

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

/* 1 once name n is in the texture (it is not on the screen now), -1 it cannot be read */
static int ready(const Name *n)
{
    if (tk) {
        int got;
        if (!pack_req_done(tk, &got))
            return 0;
        tk = 0;
        if (got == want->w * want->h)
            hud_name_send(pix, want->w, want->h), have = want;
        else {
            printf("TEST error: placename: name %d not read (%d)\n", (int)want->id, got);
            if (want == n)
                return -1;  /* (else it was the last place's: this one's is still to come) */
        }
    }
    if (have == n)
        return 1;
    have = NULL, want = n;
    tk = pack_req_read_first(menu_pack(), pix_off + n->off, pix, n->w * n->h);
    return 0;
}

static void step(float dt)
{
    const int id = dg_floor_name();
    if (t >= 0 && (t += dt) >= IN + HOLD + OUT)
        t = -1, wait = 0;
    if (place < 0)
        place = id;  /* where a game goes on it says nothing; from an edge (0) the next place does, whichever (LIVE) */
    if (loading_covers()) {
        t = -1, wait = 0;  /* (one that was up when a load began does not go on after it: ASSUMED) */
        return;
    }
    if (t >= 0)
        return;
    const Name *n = id > 0 && id != place ? find(id) : NULL;
    if (!n) {
        if (id > 0)
            place = id;  /* a place without a name (F23 has no picture for it) */
        wait = 0;
        return;
    }
    wait += dt;
    const int r = ready(n);
    if (r < 0)
        place = id;
    else if (r && wait >= DELAY)
        place = id, t = 0;
}

void placename_draw(float dt)
{
    if (!names)
        return;
    step(dt);
    if (t < 0)
        return;
    const float a = t < IN ? t / IN : t < IN + HOLD ? 1 : 1 - (t - IN - HOLD) / OUT;
    hud_layout(HUD_NAME_LINE, (int)(0x80 * a));
    hud_name(have->x, have->y, have->w, have->h, (int)(0x80 * a));
}

void placename_test_cmd(const char *s)
{
    int id;
    if (sscanf(s, "%d", &id) == 1)
        printf("TEST place expect %d: %d (floor %d, in %d) %s\n", id, t >= 0 ? (int)have->id : 0, dg_floor_name(), place,
               (t >= 0 ? (int)have->id : 0) == id ? "PASS" : "FAIL");
    else
        printf("TEST error place: %s\n", s);
}
