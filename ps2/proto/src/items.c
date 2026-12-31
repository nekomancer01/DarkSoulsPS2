/* DSR's item database (items.h; file formats at the top of tools/export_items.py) */
#include <kernel.h>
#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "progress.h"
#include "mem.h"
#include "items.h"
#include "pack.h"
#include "chunk.h"
#include "vmath.h"

typedef struct { u32 row; u16 max; u8 type, flags; u16 rules; u8 anim, pad; u32 ask; } Goods;
typedef struct { u32 row; float pos[3], radius; s32 flag; } Invasion;
typedef struct { u32 row; u16 max, pad; } Ammo;
typedef struct { u32 id, card : 11, order : 11, tab : 3, slots : 5; } Idx;

static Pack mp;               /* menu.pak, kept open for the raw entries (cards.bin) */
static unsigned char *core;   /* items.bin */
static const Goods *goods;
static const Ammo *ammo;
static const Invasion *inva;  /* items.bin INVA: where the NPC invasions' items work */
static int ngoods, nammo, nidx, nrein, nreip, nforge, ninva;
static const ItemWeapon *wepn;  /* items.bin WEPN: per base weapon row, sorted */
static int nwepn;
static const Idx *idx;        /* items.bin IDX: every item, sorted by id */
static const ItemReinforce *rein;
static const ItemReinforceArmour *reip;
static const struct { u16 mat[16]; u8 n[16]; } *forge;  /* items.bin FORG: ways to reinforce, a step from each level */
static const u8 *forge_kind;  /* FKND: per idx row, its way + 1, 0 none; | NO_REPAIR */
#define NO_REPAIR 128
static const struct { u16 from, to, mat, n; } *ascd;  /* ASCD: a blacksmith's ascensions, by way (items.h item_ascend) */
static int nascd;

/* The cards in memory: whatever the player wears, what the menus show and are about to show (item_want), the rest by
 * age. Whoever needs an item asks (item_row, item_cell) and gets NULL until its card is here; items_step turns a
 * frame's asks into disc reads. */
static ItemCard card[ITEM_CELLS] __attribute__((aligned(64)));
static struct { s16 c; u8 state; unsigned last, gen; } cell[ITEM_CELLS];  /* card number; 0 empty, 1 reading, 2 here */
static unsigned clock_, gens;
static unsigned cards_off;    /* card 0's file offset in menu.pak, 0 without cards.bin */
/* The descriptions in memory: blocks of desc.bin's TEXT, the longest unused one given up for the next */
#define TEXT_BLOCK 2048       /* = export_items.py DESC_BLOCK */
#define TEXT_CELLS 4
static char text[TEXT_CELLS][TEXT_BLOCK] __attribute__((aligned(64)));
static struct { s16 b; unsigned last; } tcell[TEXT_CELLS];
static unsigned text_off;     /* of TEXT in menu.pak, 0 without desc.bin */
static int text_want = -1, text_cell, text_tk;  /* block asked for this frame; the cell and request of the read under way */
static int ncards, fails;
#define WANTS 96
static struct { s16 c; u8 now; } want[WANTS];  /* asked for since the last step; now: drawn this frame */
static int nwant;
/* A read is one run of the disc over neighbours in list order, the cards between them read and dropped: about 35 ms a
 * request plus the seek whether it carries 1 card or 32 KB (PCSX2, 2026-12-28) */
#define READS 3
#define SPAN (32 * 1024 / (int)sizeof(ItemCard))
static struct { int tk, n; unsigned bytes; u8 k[PACK_SEGS]; } rd[READS];

/* bytes [0, n) of a raw entry at offset off into dst (64-byte aligned, n a multiple of 64) */
static int read_head(unsigned off, void *dst, unsigned n)
{
    int r = -1;
    pack_async_wait();
    if (pack_read_async(&mp, off, dst, n)) {
        pack_async_wait();
        pack_async_done(&r);
        InvalidDCache(dst, (char *)dst + n - 1);
    }
    return r == (int)n;
}

int items_raw(const char *name, unsigned *off, unsigned *size) { return pack_entry_raw(&mp, name, off, size); }
int items_raw_read(unsigned off, void *dst, unsigned n) { return read_head(off, dst, n); }
int items_raw_start(unsigned off, void *dst, unsigned n) { return pack_req_read_first(&mp, off, dst, n); }

int items_init(void)
{
    if (!pack_open(&mp, PACK_ROOT "menu.pak")) {
        printf("items: no menu.pak\n");
        return 0;
    }
    unsigned size, n1, n2, n3, n4 = 0, n5 = 0, n6 = 0, n7 = 0, n8 = 0, n9 = 0, n10 = 0;
    core = pack_load_static(&mp, "items.bin", &size);  /* boot lifetime (src/mem.h) */
    ChunkFile f;  /* items.bin: chunk file 'ITEM' (tools/export_items.py), read in place */
    if (chunk_open(&f, core, size, CHUNK_ID('I', 'T', 'E', 'M'), "items.bin")) {
        goods = chunk_get(&f, CHUNK_ID('G', 'O', 'O', 'D'), 2, &n1);
        inva = chunk_get(&f, CHUNK_ID('I', 'N', 'V', 'A'), 1, &n6);
        ammo = chunk_get(&f, CHUNK_ID('A', 'M', 'M', 'O'), 1, &n2);
        idx = chunk_get(&f, CHUNK_ID('I', 'D', 'X', ' '), 2, &n3);
        rein = chunk_get(&f, CHUNK_ID('R', 'E', 'I', 'N'), 2, &n5);
        reip = chunk_get(&f, CHUNK_ID('R', 'E', 'I', 'P'), 1, &n7);
        forge = chunk_get(&f, CHUNK_ID('F', 'O', 'R', 'G'), 1, &n8);
        forge_kind = chunk_get(&f, CHUNK_ID('F', 'K', 'N', 'D'), 1, &n9);
        ascd = chunk_get(&f, CHUNK_ID('A', 'S', 'C', 'D'), 1, &n10);
        wepn = chunk_get(&f, CHUNK_ID('W', 'E', 'P', 'N'), 3, &n4);
    }
    if (!core || !goods || !inva || !ammo || !idx || !rein || !reip || !forge || !wepn || n9 < n3 / sizeof(Idx)) {
        printf("items: items.bin missing or bad\n");
        mem_release(core), core = 0;
        goods = 0, inva = 0, ammo = 0, idx = 0, rein = 0, reip = 0, forge = 0, wepn = 0;
        return 0;
    }
    ninva = n6 / sizeof(Invasion), ngoods = n1 / sizeof(Goods), nammo = n2 / sizeof(Ammo), nidx = n3 / sizeof(Idx);
    nwepn = n4 / sizeof(ItemWeapon), nrein = n5 / sizeof(ItemReinforce);
    nreip = n7 / sizeof(ItemReinforceArmour), nforge = n8 / sizeof *forge, nascd = n10 / sizeof *ascd;
    for (int k = 0; k < ITEM_CELLS; k++)
        cell[k].c = -1;
    static u32 ch[32] __attribute__((aligned(64)));  /* cards.bin 'CARD': its header, CHDR and CARD's place */
    unsigned off, csize;
    if (pack_entry_raw(&mp, "cards.bin", &off, &csize) && read_head(off, ch, sizeof ch) &&
        chunk_open_part(&f, ch, sizeof ch, csize, CHUNK_ID('C', 'A', 'R', 'D'), "cards.bin")) {
        const u32 *h = chunk_get(&f, CHUNK_ID('C', 'H', 'D', 'R'), 1, NULL);
        const void *c = chunk_get(&f, CHUNK_ID('C', 'A', 'R', 'D'), 3, NULL);
        if (h && c && h[1] == sizeof(ItemCard) && h[2] == ITEM_ICON)
            ncards = h[0], cards_off = off + chunk_offset(&f, c);
    }
    if (!cards_off)
        printf("TEST error: items: cards.bin unreadable: no names, stats or icons\n");
    for (int k = 0; k < TEXT_CELLS; k++)
        tcell[k].b = -1;
    if (pack_entry_raw(&mp, "desc.bin", &off, &csize) && read_head(off, ch, sizeof ch) &&
        chunk_open_part(&f, ch, sizeof ch, csize, CHUNK_ID('D', 'E', 'S', 'C'), "desc.bin")) {
        const void *t = chunk_get(&f, CHUNK_ID('T', 'E', 'X', 'T'), 2, NULL);
        text_off = t ? off + chunk_offset(&f, t) : 0;
    }
    if (!text_off)
        printf("TEST error: items: desc.bin unreadable: no descriptions\n");
    printf("items: %d goods, %d ammo rows, %d cards (%d B each, %d KB kept), resident %d B\n", ngoods, nammo, ncards,
           (int)sizeof(ItemCard), (int)(sizeof card >> 10), (int)size);
    return 1;
}

static const Goods *find_goods(u32 row)
{
    int lo = 0, hi = ngoods - 1;
    while (lo <= hi) {
        int m = (lo + hi) / 2;
        if (goods[m].row == row)
            return &goods[m];
        if (goods[m].row < row)
            lo = m + 1;
        else
            hi = m - 1;
    }
    return 0;
}

int item_weapon_count(void) { return nwepn; }
const ItemWeapon *item_weapon_at(int i) { return i >= 0 && i < nwepn ? &wepn[i] : 0; }

const ItemWeapon *item_weapon(u32 id)
{
    if (ITEM_CAT(id) != ITEM_WEAPON || !nwepn)
        return 0;
    u32 row = ITEM_ROW(id) - ITEM_ROW(id) % 1000;  /* the base row: infusions and upgrades share it */
    int lo = 0, hi = nwepn - 1;
    while (lo <= hi) {
        int m = (lo + hi) / 2;
        if (wepn[m].row == row)
            return &wepn[m];
        if (wepn[m].row < row)
            lo = m + 1;
        else
            hi = m - 1;
    }
    return 0;
}

int item_dur_max(u32 id)
{
    const ItemWeapon *w = item_weapon(id);
    const ItemRow *r = ITEM_CAT(id) == ITEM_PROTECTOR ? item_row(id) : 0;
    return w ? w->dur_max : r ? r->dur : 0;
}

static const Ammo *find_ammo(u32 row)
{
    int lo = 0, hi = nammo - 1;
    while (lo <= hi) {
        int m = (lo + hi) / 2;
        if (ammo[m].row == row)
            return &ammo[m];
        if (ammo[m].row < row)
            lo = m + 1;
        else
            hi = m - 1;
    }
    return 0;
}

int item_max(u32 id)
{
    if (!core)
        return 99;
    if (ITEM_CAT(id) == ITEM_GOODS) {
        const Goods *g = find_goods(ITEM_ROW(id));
        return g ? (g->max ? g->max : 1) : 1;
    }
    if (ITEM_CAT(id) == ITEM_WEAPON) {
        const Ammo *a = find_ammo(ITEM_ROW(ITEM_BASE(id)));
        return a ? a->max : 1;
    }
    return 1;
}

int item_goods_type(u32 id)
{
    const Goods *g = ITEM_CAT(id) == ITEM_GOODS && core ? find_goods(ITEM_ROW(id)) : 0;
    return g ? g->type : -1;
}

int item_goods_flags(u32 id)
{
    const Goods *g = ITEM_CAT(id) == ITEM_GOODS && core ? find_goods(ITEM_ROW(id)) : 0;
    return g ? g->flags : 0;
}

int item_goods_rules(u32 id)
{
    const Goods *g = ITEM_CAT(id) == ITEM_GOODS && core ? find_goods(ITEM_ROW(id)) : 0;
    return g ? g->rules : 0;
}

int item_goods_ask(u32 id)
{
    const Goods *g = ITEM_CAT(id) == ITEM_GOODS && core ? find_goods(ITEM_ROW(id)) : 0;
    return g ? (int)g->ask : 0;
}

int item_place(u32 id, const float p[3])
{
    int r = -1;
    for (int i = 0; ITEM_CAT(id) == ITEM_GOODS && i < ninva; i++)
        if (inva[i].row == ITEM_ROW(id)) {
            const float *c = inva[i].pos, x = p[0] - c[0], y = p[1] - c[1], z = p[2] - c[2];
            if (x * x + y * y + z * z <= inva[i].radius * inva[i].radius)
                return 1;
            r = 0;
        }
    return r;
}

int item_tab(u32 id)
{
    switch (ITEM_CAT(id)) {
    case ITEM_GOODS:
        switch (item_goods_type(id)) {
        case GOODS_KEY: return TAB_KEY;
        case GOODS_MATERIAL: return TAB_MATERIAL;
        case GOODS_SPELL: return TAB_SPELL;
        default: return TAB_CONSUME;
        }
    case ITEM_WEAPON:
        return core && find_ammo(ITEM_ROW(ITEM_BASE(id))) ? TAB_AMMO : TAB_WEAPON;
    case ITEM_PROTECTOR:
        return TAB_ARMOR;
    default:
        return TAB_RING;
    }
}

static const Idx *find_idx(u32 id)
{
    id = ITEM_BASE(id);  /* the reinforcement levels share the base row */
    int lo = 0, hi = nidx - 1;
    while (lo <= hi) {
        int m = (lo + hi) / 2;
        if (idx[m].id == id)
            return &idx[m];
        if (idx[m].id < id)
            lo = m + 1;
        else
            hi = m - 1;
    }
    return 0;
}

int item_index(u32 id)
{
    const Idx *x = find_idx(id);
    return x ? (int)(x - idx) : -1;
}

int item_order(u32 id)
{
    const Idx *x = find_idx(id);
    return x ? (int)x->order : 0x7FFF;
}

int item_slots(u32 id)
{
    const Idx *x = find_idx(id);
    return x ? (int)x->slots : -1;
}

static int cell_of(int c)
{
    for (int k = 0; k < ITEM_CELLS; k++)
        if (cell[k].c == c)
            return k;
    return -1;
}

/* the cell that holds id's card, touched; else -1 with the card asked for */
static int ask(u32 id, int now)
{
    const Idx *x = find_idx(id);
    if (!x || !cards_off || x->card >= ncards)
        return -1;
    const int k = cell_of(x->card);
    if (k >= 0) {
        cell[k].last = clock_;
        return cell[k].state == 2 ? k : -1;
    }
    int i = 0;
    while (i < nwant && want[i].c != x->card)
        i++;
    if (i == nwant) {
        if (nwant == WANTS)
            return -1;
        want[nwant].c = x->card, want[nwant++].now = 0;
    }
    want[i].now |= now;
    return -1;
}

int item_want(u32 id) { return ask(id, 0) >= 0 || !find_idx(id); }

const ItemRow *item_row(u32 id)
{
    const int k = ask(id, 1);
    return k >= 0 ? &card[k].r : 0;
}

int item_cell(u32 id) { return ask(id, 1); }

const ItemCard *item_cell_card(int k, unsigned *gen)
{
    if (k < 0 || k >= ITEM_CELLS || cell[k].state != 2)
        return 0;
    *gen = cell[k].gen;
    return &card[k];
}

/* a cell to read into: an empty one, else the longest unused; none that was asked for since the last step */
static int victim(void)
{
    int best = -1;
    for (int k = 0; k < ITEM_CELLS; k++) {
        if (cell[k].state == 1 || (cell[k].state == 2 && cell[k].last + 1 >= clock_))
            continue;
        if (!cell[k].state)
            return k;
        if (best < 0 || cell[k].last < cell[best].last)
            best = k;
    }
    return best;
}

/* One read: the most urgent card asked for and its neighbours, as far as a run and its segments go. 0: nothing to do */
static int read_start(int r)
{
    int p = -1;
    for (int i = 0; i < nwant && (p < 0 || !want[p].now); i++)
        if (cell_of(want[i].c) < 0 && (p < 0 || want[i].now))
            p = i;
    if (p < 0)
        return 0;
    const int first = want[p].now;
    for (int i = 0; i < READS && !first; i++)  /* ahead of need: one read at a time, the asks of its wait go in the next */
        if (rd[i].tk)
            return 0;
    int take[PACK_SEGS], n = 1, segs = 1, lo = want[p].c, hi = lo;
    take[0] = lo;
    for (;;) {  /* the nearest card asked for on either side */
        int best = -1, bd = SPAN;
        for (int i = 0; i < nwant; i++) {
            const int c = want[i].c, d = c < lo ? lo - c : c > hi ? c - hi : SPAN;
            if (d < bd && cell_of(c) < 0)
                bd = d, best = c;
        }
        if (best < 0 || (best > hi ? best - lo : hi - best) >= SPAN || segs + (bd > 1 ? 2 : 1) > PACK_SEGS)
            break;
        segs += bd > 1 ? 2 : 1;
        if (best > hi)
            take[n++] = hi = best;
        else {
            memmove(take + 1, take, n++ * sizeof *take);
            take[0] = lo = best;
        }
    }
    PackSeg seg[PACK_SEGS];
    int ns = 0, m = 0;
    for (int i = 0; i < n; i++) {
        const int k = victim();
        if (k < 0)
            break;  /* (the ones placed so far still make a run) */
        if (i && take[i] > take[i - 1] + 1)
            seg[ns++] = (PackSeg){NULL, (take[i] - take[i - 1] - 1) * sizeof(ItemCard)};
        cell[k].c = take[i], cell[k].state = 1, cell[k].last = clock_;
        rd[r].k[m++] = k;
        seg[ns++] = (PackSeg){&card[k], sizeof(ItemCard)};
    }
    if (!m)
        return 0;
    rd[r].n = m, rd[r].bytes = (take[m - 1] - lo + 1) * sizeof(ItemCard);
    rd[r].tk = pack_req_readv(&mp, cards_off + lo * sizeof(ItemCard), seg, ns, 1);  /* before the map's: with it streaming, those took 24 to 127 frames, these 4 to 7 (Burg, 2026-12-28) */
    if (rd[r].tk > 0)
        return 1;
    rd[r].tk = 0;  /* every request slot taken: next frame */
    for (int i = 0; i < m; i++)
        cell[rd[r].k[i]].c = -1, cell[rd[r].k[i]].state = 0;
    return 0;
}

static void read_collect(int r)
{
    int got;
    if (!rd[r].tk || !pack_req_done(rd[r].tk, &got))
        return;
    rd[r].tk = 0;
    const int good = got == (int)rd[r].bytes;
    if (!good && !fails++)
        printf("TEST error: items: cards.bin read %d of %u B\n", got, rd[r].bytes);
    for (int i = 0; i < rd[r].n; i++) {
        const int k = rd[r].k[i];
        InvalidDCache(&card[k], (char *)&card[k + 1] - 1);
        if (good)
            cell[k].state = 2, cell[k].gen = ++gens;
        else
            cell[k].state = 0, cell[k].c = -1;
    }
}

/* what the player wears (chrstat.c reads it, the Equipment screen opens on it) stays in memory */
static int equipped(void)
{
    int n = ask(ITEM_WEAPON | ITEM_FISTS, 0) < 0;
    for (int s = 0; s < EQ_SLOTS; s++) {
        u32 id = equip_item(s);
        if (id)
            n += ask(id, 0) < 0 && find_idx(id);
        if (id == (ITEM_GOODS | ESTUS_ID))
            n += ask(id + 1, 0) < 0;
    }
    return cards_off ? n : 0;
}

/* one block at a time: what the page shows is one item's */
static void text_step(void)
{
    int got;
    if (text_tk && pack_req_done(text_tk, &got)) {
        text_tk = 0;
        InvalidDCache(text[text_cell], text[text_cell] + TEXT_BLOCK - 1);
        if (got != TEXT_BLOCK) {
            tcell[text_cell].b = -1;
            if (!fails++)
                printf("TEST error: items: desc.bin read %d of %d B\n", got, TEXT_BLOCK);
        }
    }
    if (text_want >= 0 && !text_tk && fails < 4) {
        text_cell = 0;
        for (int k = 1; k < TEXT_CELLS; k++)
            if (tcell[k].last < tcell[text_cell].last)
                text_cell = k;
        const PackSeg s = {text[text_cell], TEXT_BLOCK};
        tcell[text_cell].b = -1;
        text_tk = pack_req_readv(&mp, text_off + text_want * TEXT_BLOCK, &s, 1, 1);
        if (text_tk > 0)
            tcell[text_cell].b = text_want, tcell[text_cell].last = clock_;
        else
            text_tk = 0;  /* (every request slot taken: next frame) */
    }
    text_want = -1;
}

const char *item_text(u32 id)
{
    const int c = ask(id, 1);
    if (c < 0)
        return find_idx(id) ? NULL : "";
    const ItemRow *r = &card[c].r;
    if (r->desc_len <= 1 || !text_off)
        return "";
    const int b = r->text / TEXT_BLOCK;
    for (int k = 0; k < TEXT_CELLS; k++)
        if (tcell[k].b == b) {
            tcell[k].last = clock_;
            return text_tk && k == text_cell ? NULL : text[k] + r->text % TEXT_BLOCK;
        }
    text_want = b;
    return NULL;
}

void items_step(void)
{
    clock_++;
    text_step();
    for (int r = 0; r < READS; r++)
        read_collect(r);
    equipped();
    for (int r = 0; r < READS; r++)
        if (!rd[r].tk && !read_start(r))
            break;
    nwant = 0;
}

int items_equipped(void) { return !equipped(); }

int items_wait(u32 id)
{
    while (fails < 4 && (id ? ask(id, 1) < 0 && find_idx(id) && cards_off : !items_equipped())) {
        items_step();
        pack_pump();
    }
    return id ? ask(id, 1) >= 0 : items_equipped();
}

const ItemReinforce *item_reinforce(int type, int level)
{
    u32 key = type + level;
    int lo = 0, hi = nrein - 1;
    while (lo <= hi) {
        int m = (lo + hi) / 2;
        if (rein[m].id == key)
            return &rein[m];
        if (rein[m].id < key)
            lo = m + 1;
        else
            hi = m - 1;
    }
    return 0;
}

const ItemReinforceArmour *item_reinforce_armour(int type, int level)
{
    for (int i = 0; i < nreip; i++)
        if (reip[i].id == (u32)(type + level))
            return &reip[i];
    return 0;
}

int item_forge(u32 id, u32 *mat, int *n)
{
    const Idx *x = ITEM_CAT(id) <= ITEM_PROTECTOR ? find_idx(id) : 0;
    const int k = x ? forge_kind[x - idx] & ~NO_REPAIR : 0, lv = ITEM_LEVEL(id);
    if (!k || k > nforge || lv > 15 || !forge[k - 1].mat[lv])
        return 0;
    *mat = ITEM_GOODS | forge[k - 1].mat[lv], *n = forge[k - 1].n[lv];
    return 1;
}

int item_ascend(u32 id, int way, u32 *to, u32 *mat, int *n)
{
    const u32 is = id % 1000, own = id - is, kind = is - is % 100;
    const Idx *x = ITEM_CAT(id) == ITEM_WEAPON ? find_idx(own) : 0;
    const int k = x ? forge_kind[x - idx] & ~NO_REPAIR : 0;
    int best = -1;
    if (!k || k > nforge || !forge[k - 1].mat[6])  /* only what is reinforced past +6 is ever ascended */
        return 0;
    *mat = 0, *n = 0;
    for (int w = 0; w < nascd; w++)
        if (way == ASC_UNDO) {
            if (ascd[w].to <= is && ascd[w].to >= kind && (best < 0 || ascd[w].to > ascd[best].to))
                best = w;
        } else if (w == way && ascd[w].from == is && find_idx(own + ascd[w].to))
            return *to = own + ascd[w].to, *mat = ITEM_GOODS | ascd[w].mat, *n = ascd[w].n, 1;
    return best >= 0 ? *to = own + ascd[best].from, 1 : 0;
}

int item_fixable(u32 id)
{
    const Idx *x = find_idx(id);
    return x && !(forge_kind[x - idx] & NO_REPAIR);
}

int item_fix_price(const ItemRow *r, int wear)
{
    /* price x (1 - durability / max), rounded up, each step rounded as on the PC: live DSR 2026-12-29, 40 of 250 left at
     * 500 souls costs 421, not 420 */
    if (!r->dur || wear <= 0)
        return 0;
    const float left = wear < r->dur ? near_div(r->dur - wear, r->dur) : 0;
    const float cost = near_mul(near_sub(1, left), r->fix);
    return (int)cost + (cost > (int)cost);
}

const char *item_name(u32 id, char *buf, int n)
{
    const int k = ask(id, 1);
    if (k >= 0 && ITEM_LEVEL(id))
        snprintf(buf, n, "%s%s+%d", card[k].text, ITEM_CAT(id) == ITEM_PROTECTOR ? " " : "", ITEM_LEVEL(id));
    else
        snprintf(buf, n, "%s", k >= 0 ? card[k].text : "");
    return buf;
}

const u16 *item_aux(u32 id)
{
    const int k = ask(id, 1);
    return k >= 0 ? card[k].aux : 0;
}

const char *item_help(u32 id)
{
    const int k = ask(id, 1);
    return k >= 0 ? card[k].text + card[k].r.help_at : "";
}
