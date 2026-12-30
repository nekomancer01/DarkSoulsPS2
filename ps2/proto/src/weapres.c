/* Weapon residency (weapres.h): the equipped weapons' entries of weapons.pak (tools/export_weapons.py) read raw into a
 * region reserved at boot (before the enemy loader and the map streamer size themselves to the heap that is left, so
 * swapping weapons cannot fragment their heap) and kept while an equipment slot needs them. Meshes are loaded in
 * place (model.c reads textures from the region), their textures in VRAM while a hand holds them; sets install their
 * anims (player_anims.h) and clips (model_clips_add); variations are read in place. */
#include <malloc.h>
#include <stdio.h>
#include <string.h>
#include <kernel.h>
#include "weapres.h"
#include "bullet.h"
#include "pack.h"
#include "chunk.h"
#include "items.h"
#include "progress.h"
#include "chrstat.h"
#include "gs.h"
#include "gamedata.h"
#include "player.h"
#include "player_anims.h"

/* The region (WR_REGION_KB, weapres.h): the held weapons' sets at the VR layout, meshes and variations, and what of
 * the other slots' fits. The weapon sets' clips left the player's model.bin (4356944 -> 3276112 B), so the heap the
 * enemy loader and the streamer size themselves to is ~0.45 MB smaller than before, for every weapon of the game. A
 * held weapon's load that does not fit once the unneeded entries went and the sets were compacted waits for the room
 * (the old weapon's anims still playing from theirs: an equip during an attack); its attack input waits with it */
#define WR_PAGE 4096
#define WR_PAGES (WR_REGION_KB * 1024 / WR_PAGE)
#define WR_SLOTS 48
#define SFX_MODEL 10000  /* a K_MESH key from here on: an effect model, a bullet's (export_weapons.py) */
#define REST_CLIP 10000  /* a weapon model's own clip at rest (export_weapons.py REST) */
#define WR_GRACE 60  /* frames an entry no slot wants stays (a quick swap back reloads nothing) */
/* A held weapon's entry the region has no room for (the old weapon's anims still playing from theirs): 0 waits for the
 * room (its attack input waits too: weapres_held_ready), 1 reads it into the heap */
#ifndef WR_HEAP_FALLBACK
#define WR_HEAP_FALLBACK 0
#endif
#define WR_RETRY 30  /* frames before a failed read (or a set the anim table had no room for) is tried again */
enum { WR_FREE, WR_LOADING, WR_READY, WR_FAILED };
enum { K_MESH, K_SET, K_VAR };

typedef struct {
    short id, bone;
    float p[3];
} WeaponDummy;

typedef struct {  /* WIDX HAND: a weapon's sets held right (s<set>) / held left (l<set>, K_SET key set + LEFT_PART) */
    unsigned row;
    unsigned char nr, nl, right[11], left[11];
} HandRow;
_Static_assert(sizeof(HandRow) == 28, "HandRow is tools/export_weapons.py's 28 B row");

typedef struct {
    int kind, key, state, tk, uploaded, heap;
    unsigned char *buf;
    unsigned size, pages;
    unsigned seen, req_seen;  /* the frames it was last wanted at all / by a held weapon */
    unsigned retry;           /* WR_FAILED: the frame it may be read again (0: never: not in the pack) */
    unsigned up_retry;        /* K_MESH: after a failed texture upload, the frame it is tried again */
    Model *mdl;  /* K_MESH */
    const WeaponDummy *dum;
    int ndum;
    int anim_first, nanim, clip_first, nclip;  /* K_SET */
    AnimSet *as;
    const VariationRows *vr;  /* K_VAR */
} WSlot;

static Pack wp;
static int wp_open;
static GSGLOBAL *wr_gs;
static WSlot slots[WR_SLOTS];
static unsigned wr_frame;
static unsigned char *region;
static unsigned char page_used[WR_PAGES];
static const HandRow *hand_rows;
static int nhand;
#define LEFT_PART 256  /* a K_SET key: the set's held-left part (weapons.pak l<set>) */
#define ONE_ANIM 10000  /* ... from here on: a gesture's anim (g<id>) */
static int gesture_anim;
static unsigned char *index_buf;

/* ---- the region: first fit over pages ---- */

/* first fit: the sets from the bottom, the meshes and variations from the top (whatever their size: region_compact
 * moves only sets, so an entry of another kind among them would pin them and cut the room the next set needs) */
static unsigned char *region_alloc(unsigned n, int kind, unsigned *pages)
{
    const unsigned np = (n + WR_PAGE - 1) / WR_PAGE;
    const int down = kind != K_SET;
    for (unsigned k = 0, run = 0; region && k < WR_PAGES; k++) {
        const unsigned i = down ? WR_PAGES - 1 - k : k;
        run = page_used[i] ? 0 : run + 1;
        if (run == np) {
            const unsigned first = down ? i : i + 1 - np;
            memset(&page_used[first], 1, np);
            *pages = np;
            return region + first * WR_PAGE;
        }
    }
    return 0;
}

/* KB free in the region (largest: the largest run of free pages) */
static unsigned region_room(int largest)
{
    unsigned n = 0, run = 0, best = 0;
    for (unsigned i = 0; region && i < WR_PAGES; i++) {
        run = page_used[i] ? 0 : run + 1, n += !page_used[i];
        best = run > best ? run : best;
    }
    return (largest ? best : n) * WR_PAGE / 1024;
}

static void region_free(unsigned char *p, unsigned pages)
{
    if (p >= region && p < region + WR_PAGES * WR_PAGE)
        memset(&page_used[(p - region) / WR_PAGE], 0, pages);
}

/* ---- the equipment ---- */

/* The weapon an equipment slot holds (an empty one: Fists, DSR's weapon for an empty hand), NULL without WEPN */
static const ItemWeapon *slot_weapon(int eq)
{
    const u32 id = equip_item(eq);
    const ItemWeapon *w = id ? item_weapon(id) : 0;
    return w ? w : item_weapon(ITEM_WEAPON | ITEM_FISTS);
}

static const ItemWeapon *hand_held(int hand)
{
    const int two = chr_hand_slot[hand] & 1;
    return slot_weapon(hand == HAND_R ? (two ? EQ_WEP_R2 : EQ_WEP_R1) : (two ? EQ_WEP_L2 : EQ_WEP_L1));
}

int weapres_hand_model(int hand)
{
    const ItemWeapon *w = hand_held(hand);
    return w ? w->model : -1;
}

const WeaponAttach *weapres_attach(int hold_style, int hand)
{
    const ItemWeapon *w = hand_held(hand);
    const int row = w ? w->motion - ATTACH_CAT0 : 0, both = hand == HAND_R ? 3 : 2;
    const int hold = hold_style == 1 ? 1 : hold_style == both ? 2 : 0;
    return &combat_data->attach[combat_data->attach_row[(row > 0 && row < ATTACH_ROWS ? row : 0) * 6 +
                                                        (hand == HAND_L ? 3 : 0) + hold]];
}

int weapres_quiver_model(int bolts)
{
    const u32 id = equip_item(bolts ? EQ_BOLT : EQ_ARROW);
    const ItemWeapon *w = id ? item_weapon(id) : 0;
    return w ? w->model : -1;
}

static const HandRow *hand_of(unsigned row)
{
    int lo = 0, hi = nhand - 1;
    while (lo <= hi) {
        const int m = (lo + hi) / 2;
        if (hand_rows[m].row == row)
            return &hand_rows[m];
        if (hand_rows[m].row < row)
            lo = m + 1;
        else
            hi = m - 1;
    }
    return 0;
}

/* What the equipment needs: (kind, key, required) triples, the held weapons' first and required (they may evict any
 * entry they do not need and, last, go to the heap); the quivers' next, required but not waited for (REQ_SHOWN: no
 * attack needs them); the other slots' are a prefetch (the d-pad swap's): loaded into
 * the region's free or unwanted room only. A weapon's sets are those of the hand it is in, and of a set only that
 * hand's part (WIDX HAND: a shield held left loads neither the a23 fallbacks it would play held right nor the right-hand
 * moves of a48; a dagger held left the 8 anims of a20 its parry and left attacks play, 40 of a20's 388 KB) */
static int has_key(const int kind[], const int key[], int n, int k, int v)
{
    for (int i = 0; i < n; i++)
        if (kind[i] == k && key[i] == v)
            return 1;
    return 0;
}

enum { REQ_SHOWN = 2 };

static int wanted(int kind[], int key[], int req[], int max)
{
    const ItemWeapon *w[6] = {hand_held(HAND_R), hand_held(HAND_L), slot_weapon(EQ_WEP_R1), slot_weapon(EQ_WEP_R2),
                              slot_weapon(EQ_WEP_L1), slot_weapon(EQ_WEP_L2)};
    static const unsigned char right[6] = {1, 0, 1, 1, 0, 0};
    int n = 0;
    for (int i = 0; i < 6; i++) {
        if (i == 2 && gesture_anim && n < max)
            kind[n] = K_SET, key[n] = ONE_ANIM + gesture_anim, req[n++] = REQ_SHOWN;
        for (int b = 0; i == 2 && b < 2 && n < max; b++)
            if (weapres_quiver_model(b) > 0)
                kind[n] = K_MESH, key[n] = weapres_quiver_model(b), req[n++] = REQ_SHOWN;
        if (!w[i])
            continue;
        const int k[2] = {K_MESH, K_VAR}, v[2] = {w[i]->model, w[i]->variation};
        for (int j = 0; j < 2 && n < max; j++)
            kind[n] = k[j], key[n] = v[j], req[n++] = i < 2;
        /* a held bow / crossbow shoots by its ammo's rows (FUN_140341670: the ammo's behaviorVariationId): every ammo
         * slot's variation (arrows for a bow, bolts for a crossbow) with it */
        for (int a = 0; i < 2 && (w[i]->category == WC_BOW || w[i]->category == WC_CROSSBOW) && a < 2 && n < max; a++) {
            const u32 aid = equip_item((w[i]->category == WC_BOW ? EQ_ARROW : EQ_BOLT) + a * 2);
            const ItemWeapon *am = aid ? item_weapon(aid) : 0;
            if (!am)
                continue;
            kind[n] = K_VAR, key[n] = am->variation, req[n++] = 1;
            /* and the models its bullets draw (the arrow / bolt in flight), once its rows are in */
            const VariationRows *vr = weapres_variation(am->variation);
            for (int b = 0; vr && b < vr->nbullets && n < max; b++)
                if (vr->bullets[b].model > 0 && !has_key(kind, key, n, K_MESH, vr->bullets[b].model))
                    kind[n] = K_MESH, key[n] = vr->bullets[b].model, req[n++] = 1;
        }
        const HandRow *hr = hand_of(w[i]->row);
        const int ns = hr ? (right[i] ? hr->nr : hr->nl) : 0;
        const unsigned char *ss = hr ? (right[i] ? hr->right : hr->left) : 0;
        for (int j = 0; j < ns && n < max; j++)
            kind[n] = K_SET, key[n] = ss[j] + (right[i] ? 0 : LEFT_PART), req[n++] = i < 2;
    }
    return n;
}

/* ---- slots ---- */

static WSlot *find(int kind, int key)
{
    for (int i = 0; i < WR_SLOTS; i++)
        if (slots[i].state != WR_FREE && slots[i].kind == kind && slots[i].key == key)
            return &slots[i];
    return 0;
}

static void entry_name(int kind, int key, char *name)
{
    if (kind == K_MESH)
        sprintf(name, "m%04d", key);
    else if (kind == K_SET && key >= ONE_ANIM)
        sprintf(name, "g%04d", key - ONE_ANIM);
    else if (kind == K_SET)
        sprintf(name, "%c%03d", key >= LEFT_PART ? 'l' : 's', key % LEFT_PART);
    else
        sprintf(name, "v%05d", key);
}

/* weapres_report: heap fallbacks (count, peak KB at once), the region's peak use, frames a held weapon was not ready
 * (its attack input waited) */
static unsigned st_heap, st_heap_kb, st_heap_peak, st_peak_pages, st_wait, st_wait_cur, st_wait_max;
static int wait_logged;  /* a wait for room logged its holders (until the held weapons are ready) */

static void drop(WSlot *s)
{
    if (s->state == WR_LOADING)
        pack_req_cancel(s->tk);
    if (s->mdl) {
        if (s->uploaded)
            mdl_free_textures(s->mdl);
        mdl_free(s->mdl);
    }
    if (s->nanim)
        anim_uninstall(s->anim_first, s->nanim);
    if (s->nclip)
        model_clips_remove(s->clip_first, s->nclip);
    if (s->heap)
        free(s->buf), st_heap_kb -= (s->size + 1023) / 1024;
    else if (s->buf)
        region_free(s->buf, s->pages);
    memset(s, 0, sizeof *s);
}

/* The entry failed (a read error, a bad entry, no room in the anim table): its memory goes back, the slot stays
 * failed (find() answers it: nothing reads it every frame) until its retry frame */
static void failed(WSlot *s)
{
    if (s->heap)
        free(s->buf), st_heap_kb -= (s->size + 1023) / 1024;
    else if (s->buf)
        region_free(s->buf, s->pages);
    s->buf = 0, s->heap = 0, s->pages = 0, s->mdl = 0, s->as = 0, s->vr = 0, s->dum = 0, s->ndum = 0;
    s->state = WR_FAILED, s->retry = wr_frame + WR_RETRY;
}

/* The entry landed: parse it in place */
static void ready(WSlot *s)
{
    ChunkFile f;
    char name[16];
    unsigned n = 0;
    entry_name(s->kind, s->key, name);
    s->state = WR_LOADING;
    if (s->kind == K_MESH) {
        if (!chunk_open(&f, s->buf, s->size, CHUNK_ID('W', 'P', 'N', 'M'), name))
            return failed(s);
        unsigned nd = 0;
        const void *mdl = chunk_opt(&f, CHUNK_ID('M', 'O', 'D', 'L'), 1, &n);
        s->dum = chunk_opt(&f, CHUNK_ID('D', 'U', 'M', 'Y'), 1, &nd);
        s->ndum = s->dum ? (int)(nd / sizeof(WeaponDummy)) : 0;
        s->mdl = mdl ? mdl_load(mdl) : 0;
        if (s->mdl && mdl_bones(s->mdl) > WEAPON_BONES) {
            printf("weapres: %s: %d bones, over %d\n", name, mdl_bones(s->mdl), WEAPON_BONES);
            mdl_free(s->mdl);
            return failed(s);
        }
        if (mdl && !s->mdl)
            printf("weapres: %s: mesh not loaded\n", name);
    } else if (s->kind == K_SET) {
        if (!chunk_open(&f, s->buf, s->size, CHUNK_ID('W', 'S', 'E', 'T'), name))
            return failed(s);
        unsigned nc = 0;
        void *anim = (void *)chunk_get(&f, CHUNK_ID('A', 'N', 'I', 'M'), 1, &n);
        const void *clips = chunk_get(&f, CHUNK_ID('C', 'L', 'I', 'P'), 1, &nc);
        AnimSet *as = anim ? (AnimSet *)gamedata_relocate(anim, n, PLAYER_LAYOUT, sizeof(AnimSet), name) : 0;
        if (!as || !clips)
            return failed(s);
        s->nclip = model_clips_add(clips, nc, &s->clip_first);
        if (!s->nclip || (s->anim_first = anim_install(as->anims, as->nanims)) < 0) {
            printf("weapres: %s: the %s is full\n", name, s->nclip ? "anim table" : "model's clip table");
            if (s->nclip)
                model_clips_remove(s->clip_first, s->nclip), s->nclip = 0;
            return failed(s);
        }
        s->nanim = as->nanims, s->as = as;
    } else {
        if (!chunk_open(&f, s->buf, s->size, CHUNK_ID('W', 'V', 'A', 'R'), name))
            return failed(s);
        void *rows = (void *)chunk_get(&f, CHUNK_ID('V', 'R', 'O', 'W'), 1, &n);
        if (!rows || !(s->vr = gamedata_relocate(rows, n, COMBAT_LAYOUT, sizeof(VariationRows), name)))
            return failed(s);
    }
    s->state = WR_READY;
}

/* A loaded set moved to `to` (inside the region, below it): its bytes, its pages, and every pointer into it - the
 * relocated AnimData (and the anim table's copies of them) and the player model's clip entries */
static void move_set(WSlot *s, unsigned char *to)
{
    const long d = to - s->buf;
    memmove(to, s->buf, s->size);
    memset(&page_used[(s->buf - region) / WR_PAGE], 0, s->pages);
    memset(&page_used[(to - region) / WR_PAGE], 1, s->pages);
    AnimSet *as = (AnimSet *)((unsigned char *)s->as + d);
    AnimData *anims = (AnimData *)((unsigned char *)as->anims + d);  /* (the set's own copy: written here) */
    as->anims = anims;
    for (int i = 0; i < as->nanims; i++) {
        AnimData *a = &anims[i];
        a->name = (const char *)((const unsigned char *)a->name + d);
        a->win = (const Window *)((const unsigned char *)a->win + d);
        a->root = (const RootSample *)((const unsigned char *)a->root + d);
        a->grad = (const Grad *)((const unsigned char *)a->grad + d);
    }
    memcpy(&anim_tab[s->anim_first], as->anims, as->nanims * sizeof *as->anims);
    model_clips_rebase(s->clip_first, s->nclip, d);
    s->buf = to, s->as = as;
}

/* Slide the region's sets down over the free pages below them, lowest first (the meshes and variations, placed from
 * the top and loaded in place, stay where they are): what a held weapon's set needs when the region has the room
 * only in pieces */
static void region_compact(void)
{
    unsigned dst = 0;
    for (;;) {
        while (dst < WR_PAGES && page_used[dst])
            dst++;
        WSlot *next = 0;  /* the lowest set above the hole */
        for (int i = 0; i < WR_SLOTS; i++) {
            WSlot *s = &slots[i];
            if (s->kind == K_SET && s->state == WR_READY && !s->heap && s->buf >= region + dst * WR_PAGE &&
                (!next || s->buf < next->buf))
                next = s;
        }
        if (!next)
            return;
        const unsigned at = (next->buf - region) / WR_PAGE;
        unsigned free_run = 0;
        while (dst + free_run < at && !page_used[dst + free_run])
            free_run++;
        if (dst + free_run < at) {  /* something fixed between: past it */
            dst += free_run;
            continue;
        }
        move_set(next, region + dst * WR_PAGE);
        dst += next->pages;
    }
}

/* Does the player play from the entry: a set's anims, or the variation / model of the weapon the playing action
 * started with (equipped over mid-swing: the swing keeps hitting with it) */
static int in_use(const struct Player *p, const WSlot *s)
{
    int v, m;
    if (s->kind == K_VAR && bullet_uses_variation(s->key))
        return 1;  /* a weapon special's bullets still fly by its rows (bullet.c) */
    if (!p)
        return 0;
    if (s->nanim)
        return player_anim_used(p, s->anim_first, s->nanim);
    return player_anim_weapon(p, &v, &m) && ((s->kind == K_VAR && s->key == v) || (s->kind == K_MESH && s->key == m));
}

/* An entry that may go to make room: not needed by a held weapon this frame and nothing plays from it; with
 * `prefetched` 0 also no slot wanted it this frame. The least recently wanted first, unwanted before prefetched */
static WSlot *evictable(const struct Player *p, int prefetched)
{
    WSlot *old = 0;
    for (int i = 0; i < WR_SLOTS; i++) {
        WSlot *s = &slots[i];
        if (s->state == WR_FREE || s->state == WR_LOADING || s->req_seen == wr_frame ||
            (!prefetched && s->seen == wr_frame))
            continue;
        if (in_use(p, s))
            continue;
        if (!old || (s->seen == wr_frame) < (old->seen == wr_frame) ||
            ((s->seen == wr_frame) == (old->seen == wr_frame) && s->seen < old->seen))
            old = s;
    }
    return old;
}

static unsigned pf_hold;  /* no prefetch before this frame (one did not fit) */

/* The log line of a held weapon's entry the region has no room for: what holds the region (r a held weapon's, p the
 * player plays from it) */
static void holders(const struct Player *p, const WSlot *s, const char *name, unsigned size, const char *what)
{
    printf("weapres: %s (%u B) %s: the region has %u KB free, %u KB in one run; held:", name, size, what,
           region_room(0), region_room(1));
    for (int i = 0; i < WR_SLOTS; i++) {
        const WSlot *o = &slots[i];
        char on[16];
        if (o == s || o->state == WR_FREE || o->heap || !o->buf)
            continue;
        entry_name(o->kind, o->key, on);
        printf(" %s %uK%s%s", on, o->pages * WR_PAGE / 1024, o->req_seen == wr_frame ? "r" : "",
               in_use(p, o) ? "p" : "");
    }
    printf("\n");
}

/* Start reading an entry (sync: the boot's, before the background requests; req: a held weapon's); 0: not now */
static int start(int kind, int key, int sync, int req, const struct Player *p)
{
    char name[16];
    unsigned off, size;
    entry_name(kind, key, name);
    if (!pack_entry_raw(&wp, name, &off, &size))
        size = 0;
    WSlot *s = 0;
    for (int i = 0; i < WR_SLOTS && !s; i++)
        if (slots[i].state == WR_FREE)
            s = &slots[i];
    if (!s && (s = evictable(p, req)))
        drop(s);
    if (!s) {
        if (req && !wait_logged)
            printf("weapres: %s waits: all %d slots in use\n", name, WR_SLOTS), wait_logged = 1;
        return 0;
    }
    s->kind = kind, s->key = key, s->seen = wr_frame, s->req_seen = req ? wr_frame : 0;
    if (!size) {  /* (no such entry: remembered as failed, never retried) */
        s->state = WR_FAILED, s->retry = 0;
        return 1;
    }
    /* the sets slide down over the holes first while the region is in pieces (a small entry placed in a hole between
     * sets would pin it); else the unwanted entries go, then (a held weapon's) the prefetched ones, the sets sliding
     * down again after each */
    if (region_room(1) < region_room(0))
        region_compact();
    unsigned char *buf = region_alloc(size, kind, &s->pages);
    if (!buf && region_room(0) * 1024 >= size)
        region_compact(), buf = region_alloc(size, kind, &s->pages);
    WSlot *old;
    while (!buf && (old = evictable(p, req)) && old != s) {
        drop(old), buf = region_alloc(size, kind, &s->pages);
        if (!buf && region_room(0) * 1024 >= size)
            region_compact(), buf = region_alloc(size, kind, &s->pages);
    }
    if (!buf && req) {
#if WR_HEAP_FALLBACK
        if ((buf = memalign(128, (size + 127) & ~127u))) {
            st_heap++, st_heap_kb += (size + 1023) / 1024;
            st_heap_peak = st_heap_kb > st_heap_peak ? st_heap_kb : st_heap_peak;
            s->heap = 1;
            holders(p, s, name, size, "in the heap");
        }
#else
        if (!wait_logged)  /* (once a wait: it retries every frame until the room is there) */
            holders(p, s, name, size, "waits"), wait_logged = 1;
#endif
    }
    if (!buf) {  /* (a held weapon waiting holds the prefetch off too: it would read back what the wait evicted) */
        pf_hold = wr_frame + (req ? WR_GRACE : 2 * WR_GRACE);
        memset(s, 0, sizeof *s);
        return 0;
    }
    const int tk = sync ? pack_req_read_first(&wp, off, buf, size) : pack_req_read(&wp, off, buf, size);
    if (!tk) {
        if (s->heap)
            free(buf), st_heap_kb -= (size + 1023) / 1024;
        else
            region_free(buf, s->pages);
        memset(s, 0, sizeof *s);
        return 0;
    }
    s->state = WR_LOADING, s->tk = tk, s->buf = buf, s->size = size;
    return 1;
}

static int poll(WSlot *s)
{
    int r;
    if (s->state != WR_LOADING || !pack_req_done(s->tk, &r))
        return 0;
    if (r < (int)s->size) {
        char name[16];
        entry_name(s->kind, s->key, name);
        printf("weapres: %s: read failed (%d)\n", name, r);
        failed(s);
        return 1;
    }
    InvalidDCache(s->buf, s->buf + s->size - 1);
    ready(s);
    return 1;
}

void weapres_anim_want(int id) { gesture_anim = id; }

int weapres_anim_ready(int id)
{
    const WSlot *s = find(K_SET, ONE_ANIM + id);
    return s && s->state == WR_READY;
}

void weapres_update(const struct Player *p)
{
    if (!wp_open)
        return;
    wr_frame++;
    {
        unsigned used = 0;
        for (unsigned i = 0; i < WR_PAGES; i++)
            used += page_used[i];
        st_peak_pages = used > st_peak_pages ? used : st_peak_pages;
        const int ready = weapres_held_ready();
        if (ready && st_wait_cur > 15)  /* (a wait past a read's time: the room was held by what still played) */
            printf("weapres: the held weapons waited %u frames for room\n", st_wait_cur);
        st_wait += !ready, st_wait_cur = ready ? 0 : st_wait_cur + 1;
        wait_logged = ready ? 0 : wait_logged;
        st_wait_max = st_wait_cur > st_wait_max ? st_wait_cur : st_wait_max;
    }
    int kind[64], key[64], req[64], n = wanted(kind, key, req, 64), busy = 0;
    for (int i = 0; i < WR_SLOTS; i++)
        if (poll(&slots[i]) || slots[i].state == WR_LOADING)
            busy |= slots[i].state == WR_LOADING;
    for (int k = 0; k < n; k++) {
        WSlot *s = find(kind[k], key[k]);
        if (s)
            s->seen = wr_frame, s->req_seen = req[k] ? wr_frame : s->req_seen;
    }
    /* one new read at a time, in want order (the held weapons first; the prefetch while there is room) */
    for (int k = 0; k < n && !busy; k++)
        if (!find(kind[k], key[k]) && (req[k] || wr_frame >= pf_hold))
            busy = start(kind[k], key[k], 0, req[k], p);
    /* dropped: wanted by no slot for WR_GRACE frames, and nothing plays from it; a failed one also at its retry frame
     * (read again when still wanted) */
    for (int i = 0; i < WR_SLOTS; i++) {
        WSlot *s = &slots[i];
        if (((s->state == WR_READY || s->state == WR_FAILED) && wr_frame - s->seen > WR_GRACE &&
             !in_use(p, s)) ||
            (s->state == WR_FAILED && s->retry && wr_frame >= s->retry))
            drop(s);
    }
    /* VRAM for what is drawn only: the held weapons', the quivers' and a bow's arrow in flight, there while it is
     * resident (the player's row holds these: export_weapons.py) */
    const int held[4] = {weapres_hand_model(HAND_R), weapres_hand_model(HAND_L), weapres_quiver_model(0),
                         weapres_quiver_model(1)};
    for (int i = 0; i < WR_SLOTS; i++) {
        WSlot *s = &slots[i];
        if (s->state != WR_READY || !s->mdl || !wr_gs)  /* (the Lab: no GS) */
            continue;
        const int on = s->key == held[0] || s->key == held[1] || s->key == held[2] || s->key == held[3] ||
                       s->key >= SFX_MODEL;
        if (on && !s->uploaded && wr_frame >= s->up_retry) {
            /* (no VRAM for it: tried again WR_RETRY frames on, not every frame, each try a cache flush and the
             * uploads of the textures before the one that failed) */
            s->uploaded = mdl_upload(s->mdl, wr_gs, GSO_CHR_PLAYER) >= 0;
            if (!s->uploaded)
                s->up_retry = wr_frame + WR_RETRY;
        }
        else if (!on && s->uploaded)
            mdl_free_textures(s->mdl), s->uploaded = 0;
    }
}

int weapres_init(GSGLOBAL *gs)
{
    wr_gs = gs;
    if (!anim_table_init()) {
        printf("weapres: no memory for the anim table\n");
        return 0;
    }
    if (!pack_open(&wp, PACK_ROOT "weapons.pak")) {
        printf("weapres: no weapons.pak (no weapon drawn, no weapon sets)\n");
        return 0;
    }
    wp_open = 1;
    unsigned off, size;
    ChunkFile f;
    unsigned nh = 0;
    if (pack_entry_raw(&wp, "index", &off, &size) && (index_buf = memalign(64, (size + 63) & ~63u))) {
        int r, tk = pack_req_read_first(&wp, off, index_buf, size);
        while (tk && !pack_req_done(tk, &r))
            pack_pump();
        InvalidDCache(index_buf, index_buf + size - 1);
        if (chunk_open(&f, index_buf, size, CHUNK_ID('W', 'I', 'D', 'X'), "index") &&
            (hand_rows = chunk_get(&f, CHUNK_ID('H', 'A', 'N', 'D'), 1, &nh)))
            nhand = (int)(nh / sizeof(HandRow));
    }
    if (!(region = memalign(128, WR_PAGES * WR_PAGE)))
        printf("weapres: no %u KB region (no weapon sets)\n", WR_REGION_KB);
    /* the equipment's entries before play, one read at a time (each lands before the next starts) */
    int kind[64], key[64], req[64], n = wanted(kind, key, req, 64), nres = 0, used = 0;
    for (int k = 0; k < n; k++)
        if (!find(kind[k], key[k]) && start(kind[k], key[k], 1, req[k], 0)) {
            WSlot *s = find(kind[k], key[k]);
            while (s && s->state == WR_LOADING)
                if (!poll(s))
                    pack_pump();
        }
    for (int i = 0; i < WR_SLOTS; i++)
        nres += slots[i].state == WR_READY;
    for (int i = 0; i < WR_PAGES; i++)
        used += page_used[i];
    printf("weapres: weapons.pak, %d weapons indexed, %d entries resident, region %u / %u KB (R %d, L %d)\n", nhand,
           nres, used * WR_PAGE / 1024, WR_REGION_KB, weapres_hand_model(HAND_R), weapres_hand_model(HAND_L));
    return 1;
}

Model *weapres_mesh(int model)
{
    const WSlot *s = find(K_MESH, model);
    return s && s->state == WR_READY && s->uploaded ? s->mdl : 0;
}

int weapres_bones(int model, const M34 *hand, const M34 *away, int key, float t, M34 out[WEAPON_BONES])
{
    const WSlot *s = find(K_MESH, model);
    if (!s || s->state != WR_READY)
        return 0;
    out[0] = *hand;
    const int n = s->mdl ? mdl_bones(s->mdl) : 1;
    const short *parent = s->mdl ? mdl_parents(s->mdl) : 0;
    int first = 1;
    if (n > 1 && parent[1] < 0)
        out[first++] = *away;
    if (n > first) {
        static BoneLocal pose[WEAPON_BONES];
        int anim = key >= 0 ? mdl_anim(s->mdl, key) : -1;
        if (anim < 0)
            anim = mdl_anim(s->mdl, REST_CLIP), t = 0;
        mdl_sample(s->mdl, anim, t, 0, pose);
        for (int i = first; i < n; i++) {
            const M34 l = m34_from_qt(pose[i].q, pose[i].t);
            out[i] = m34_mul(&out[parent[i]], &l);
        }
    }
    return n;
}

const float *weapres_dummy(int model, int id, int *bone)
{
    const WSlot *s = find(K_MESH, model);
    if (!s || s->state != WR_READY)
        return 0;
    for (int i = 0; i < s->ndum; i++)
        if (s->dum[i].id == id)
            return *bone = s->dum[i].bone, s->dum[i].p;
    return 0;
}

void weapres_report(void)
{
    printf("weapres: stats: region peak %u / %u KB, heap fallbacks %u (peak %u KB at once), frames waiting %u (longest %u)\n",
           st_peak_pages * WR_PAGE / 1024, WR_REGION_KB, st_heap, st_heap_peak, st_wait, st_wait_max);
}

int weapres_held_ready(void)
{
    if (!wp_open || !region)  /* (no region: nothing will ever load; the a00 / fallback moves play rather than none) */
        return 1;
    int kind[64], key[64], req[64], n = wanted(kind, key, req, 64);
    for (int k = 0; k < n; k++) {
        const WSlot *s = find(kind[k], key[k]);
        if (req[k] == 1 && (!s || s->state == WR_LOADING || (s->state == WR_FAILED && s->retry)))
            return 0;
    }
    return 1;
}

const VariationRows *weapres_variation(int variation)
{
    const WSlot *s = find(K_VAR, variation);
    return s && s->state == WR_READY ? s->vr : 0;
}
