/* ---- the proxy's candidate cache (lossless-collision prototype) ----
 * col_cache_gather(G) walks the map as col_each_tri(G) does and keeps every triangle it would visit, with what
 * col_each_tri needs to decide visiting for any box C inside G: the fragment's top-cell membership (a bit per top cell
 * of G's window), the triangle's cell membership in its fragment (a bit per fragment cell of G's window) and its
 * integer box on the fragment's vertex grid (qbox_out's three-vertex test is max < lo or min > hi). col_cache_each(C)
 * then visits exactly the triangles col_each_tri(C) visits (other order; every predicate is monotone in the box: C's
 * windows lie inside G's), with the same decoded vertices. Not cacheable (a v1 block, a window over 32 cells, full):
 * gather returns 0 and each returns -1 (the caller walks the map). */
#define CC_TRIS 160
#define CC_FRAGS 32
#define CC_BLKS 8
#define CC_PAGES 16
typedef struct { ColTri t; unsigned cells; unsigned short q[6]; unsigned short frag; } CTri;
typedef struct { const Frag *f; unsigned top; int ix0, iz0, w; int t0, nt; float blo[3], bhi[3], fx0, fz0, flo[3]; } CFrag;
typedef struct { ColBlock *c; int b, tx0, tz0, tw; int f0, nf; float inv; } CBlk;
typedef struct { unsigned char b, in; unsigned short pg; } CPage;  /* a page of the window's fragments: in memory? */
static struct ColCacheS {  /* the gather's work space */
    int valid;
    float lo[3], hi[3];
    unsigned mask;
    CBlk blk[CC_BLKS];
    int nb;
    CFrag fr[CC_FRAGS];
    int nf;
    CTri *tri;  /* (in the ring: the entry being gathered) */
    int nt;
    CPage pg[CC_PAGES];
    int np;
} cc;

/* Each gather is kept, packed, in a ring (the oldest overwritten first), and a character keeps its entry's position
 * across frames (PxProxy cc_pos): its next updates read it while their boxes stay inside it. Lossless: col_cache_each(C)
 * is exact for any gather box around C, whenever the gather ran, while the collision it read is unchanged: no load,
 * unload or triangle switch since (cc_gen), and every page of its window's fragments in memory or not as it was then
 * (a page's bytes are the same whenever it is in; the entry keeps decoded values and header pointers only). */
#ifndef CC_RING
#define CC_RING 65536u  /* bytes, a power of two (positions are absolute and wrap at 2^32). An entry is ~2-3 KB;
                         * 32 KB thrashed in the Burg crowd (iso_ame_report3 burg_c: 13-15 gathers a frame, 64 KB 8.6) */
#endif
typedef struct { unsigned pos, gen, mask; float lo[3], hi[3]; unsigned short nb, nf, nt, size16, np, pad; } CEnt;
#define CC_AL(n) (((n) + 15u) & ~15u)
#define CE_TRI(e) ((CTri *)((unsigned char *)(e) + CC_AL(sizeof(CEnt))))
#define CE_FR(e) ((CFrag *)((unsigned char *)CE_TRI(e) + CC_AL((e)->nt * sizeof(CTri))))
#define CE_BLK(e) ((CBlk *)((unsigned char *)CE_FR(e) + CC_AL((e)->nf * sizeof(CFrag))))
#define CE_PG(e) ((CPage *)((unsigned char *)CE_BLK(e) + CC_AL((e)->nb * sizeof(CBlk))))
#define CC_MAXSZ (CC_AL(sizeof(CEnt)) + CC_AL(CC_TRIS * sizeof(CTri)) + CC_AL(CC_FRAGS * sizeof(CFrag)) + \
                  CC_AL(CC_BLKS * sizeof(CBlk)) + CC_AL(CC_PAGES * sizeof(CPage)))
static unsigned char cc_ring[CC_RING] __attribute__((aligned(16)));
_Static_assert(CC_RING >= CC_MAXSZ && !(CC_RING & (CC_RING - 1)), "CC_RING: a power of two, past the largest entry");
static unsigned cc_head;    /* absolute position of the next entry */
static const CEnt *cc_cur;  /* the entry col_cache_covers / col_cache_each read (NULL: none) */
unsigned col_cache_gathers, col_cache_lost, col_cache_bytes; /* (diagnostics: gathers; kept entries found
                                                                 * expired; bytes kept) */

unsigned col_gen = 1;  /* bumped on every collision change (the proxy's support cache keys on it) */
static unsigned cc_gen = 1;  /* bumped on loads, unloads, triangle switches: every kept entry expires */
void col_cache_drop(void) { cc.valid = 0, cc_cur = NULL, col_gen++, cc_gen++; }
/* a page in or out: the current entry is checked again (col_cache_select), kept entries check their own pages */
void col_cache_page(void) { cc_cur = NULL, col_gen++; }

/* the next entry's place: room for the largest entry from cc_head on (the ring's tail skipped if short; the skip is
 * counted, so older entries expire a little sooner); the gather writes its triangles there */
static CEnt *cc_reserve(void)
{
    unsigned off = cc_head & (CC_RING - 1);
    if (off + CC_MAXSZ > CC_RING)
        cc_head += CC_RING - off, off = 0;
    CEnt *e = (CEnt *)(cc_ring + off);
    cc.tri = CE_TRI(e);
    return e;
}
/* the gathered entry made whole (its fragments and blocks after its triangles) and current: its position + 1 */
static unsigned cc_commit(CEnt *e)
{
    e->pos = cc_head, e->gen = cc_gen, e->mask = cc.mask;
    for (int k = 0; k < 3; k++)
        e->lo[k] = cc.lo[k], e->hi[k] = cc.hi[k];
    e->nb = (unsigned short)cc.nb, e->nf = (unsigned short)cc.nf, e->nt = (unsigned short)cc.nt;
    e->np = (unsigned short)cc.np;
    const unsigned size = CC_AL(sizeof(CEnt)) + CC_AL(cc.nt * sizeof(CTri)) + CC_AL(cc.nf * sizeof(CFrag)) +
                          CC_AL(cc.nb * sizeof(CBlk)) + CC_AL(cc.np * sizeof(CPage));
    e->size16 = (unsigned short)(size >> 4);
    memcpy(CE_FR(e), cc.fr, cc.nf * sizeof(CFrag));
    memcpy(CE_BLK(e), cc.blk, cc.nb * sizeof(CBlk));
    memcpy(CE_PG(e), cc.pg, cc.np * sizeof(CPage));
    cc_head += size, col_cache_bytes += size;
    cc_cur = e;
    return e->pos + 1;
}

/* make the entry at position + 1 h current: 1 if it is still in the ring and the collision has not changed since */
int col_cache_select(unsigned h)
{
    if (!h-- || (h & 15))
        return 0;
    const CEnt *e = (const CEnt *)(cc_ring + (h & (CC_RING - 1)));
    if (cc_head - h > CC_RING || e->pos != h || e->gen != cc_gen) {  /* (overwritten: a later entry reached its bytes;
                                                                       * or a load, unload or triangle switch since) */
        col_cache_lost++;
        return 0;
    }
    const CPage *pg = CE_PG(e);
    for (int i = 0; i < e->np; i++)
        if (!blk[pg[i].b].pbuf[pg[i].pg] != !pg[i].in) {  /* (a page of its window in or out since) */
            col_cache_lost++;
            return 0;
        }
    cc_cur = e;
    return 1;
}

/* top-cell range of box [lo, hi] in block c (each_tri2's): 0 if empty */
static inline int top_range(const ColBlock *c, const float lo[3], const float hi[3], int *tx0, int *tz0, int *tx1, int *tz1)
{
    const Header2 *h2 = c->h2;
    *tx0 = ifloor((lo[0] - h2->x0) * c->inv_top), *tz0 = ifloor((lo[2] - h2->z0) * c->inv_top);
    *tx1 = ifloor((hi[0] - h2->x0) * c->inv_top), *tz1 = ifloor((hi[2] - h2->z0) * c->inv_top);
    *tx0 = *tx0 < 0 ? 0 : *tx0, *tz0 = *tz0 < 0 ? 0 : *tz0;
    *tx1 = *tx1 >= (int)h2->gw ? (int)h2->gw - 1 : *tx1, *tz1 = *tz1 >= (int)h2->gd ? (int)h2->gd - 1 : *tz1;
    return *tx0 <= *tx1 && *tz0 <= *tz1;
}
/* fragment-cell range of box [lo, hi] in fragment f (each_tri2's) */
static inline void frag_range(const ColBlock *c, const Frag *f, const float lo[3], const float hi[3], int *ix0, int *iz0,
                              int *ix1, int *iz1)
{
    float fx0, fz0;
    forigin(c, f, &fx0, &fz0);
    *ix0 = ifloor((lo[0] - fx0) * c->inv_fcell), *iz0 = ifloor((lo[2] - fz0) * c->inv_fcell);
    *ix1 = ifloor((hi[0] - fx0) * c->inv_fcell), *iz1 = ifloor((hi[2] - fz0) * c->inv_fcell);
    *ix0 = *ix0 < 0 ? 0 : *ix0, *iz0 = *iz0 < 0 ? 0 : *iz0;
    *ix1 = *ix1 >= f->gw ? f->gw - 1 : *ix1, *iz1 = *iz1 >= f->gd ? f->gd - 1 : *iz1;
}
static inline unsigned rect_bits(int x0, int z0, int x1, int z1, int ox, int oz, int w)
{
    unsigned m = 0;
    for (int z = z0; z <= z1; z++)
        for (int x = x0; x <= x1; x++)
            m |= 1u << ((z - oz) * w + (x - ox));
    return m;
}

static int gather1(const float lo[3], const float hi[3], unsigned mask);
unsigned col_cache_gather(const float lo[3], const float hi[3], unsigned mask)
{
    col_cache_gathers++;
    cc_cur = NULL;
    CEnt *e = cc_reserve();
    if (gather1(lo, hi, mask))
        return cc_commit(e);
    cc_head += CC_AL(sizeof(CEnt)) + CC_AL(cc.nt * sizeof(CTri));  /* (the bytes written: what they held is gone) */
    return 0;
}
static int gather1(const float lo[3], const float hi[3], unsigned mask)
{
    static short slot[256];
    static unsigned short sgen[256], gen;
    cc.valid = 0, cc.nb = cc.nf = cc.nt = cc.np = 0;
    for (int b = 0; b < COL_BLOCKS; b++) {
        ColBlock *c = &blk[b];
        if (!box_hits(c, lo, hi))
            continue;
        int tx0, tz0, tx1, tz1;
        if (!c->h2 || cc.nb == CC_BLKS)
            goto fail;
        if (!top_range(c, lo, hi, &tx0, &tz0, &tx1, &tz1))
            continue;
        const int tw = tx1 - tx0 + 1;
        if (tw * (tz1 - tz0 + 1) > 32)
            goto fail;
        CBlk *cb = &cc.blk[cc.nb++];
        cb->c = c, cb->b = b, cb->tx0 = tx0, cb->tz0 = tz0, cb->tw = tw, cb->f0 = cc.nf, cb->nf = 0;
        cb->inv = 1.0f / c->hdr->scale;  /* (qbox's) */
        const Header2 *h2 = c->h2;
        /* the fragments of the window, each with its top cells there */
        next_fstamp(c);
        const unsigned short fcur = c->fcur;
        for (int tz = tz0; tz <= tz1; tz++)
            for (int tx = tx0; tx <= tx1; tx++) {
                unsigned k = tz * h2->gw + tx;
                const unsigned bit = 1u << ((tz - tz0) * tw + (tx - tx0));
                for (unsigned j = c->top[k]; j < c->top[k + 1]; j++) {
                    unsigned fi = c->toplist[j];
                    const Frag *f = &c->frag[fi];
                    if (c->fstamp[fi] == fcur) {
                        for (int i = cb->f0; i < cc.nf; i++)
                            if (cc.fr[i].f == f) {
                                cc.fr[i].top |= bit;
                                break;
                            }
                        continue;
                    }
                    c->fstamp[fi] = fcur;
                    if (!fbox_hits(c, f, lo, hi))
                        continue;  /* (fstamp set: its other top cells skip it too) */
                    if (c->pbuf) {  /* (the page's state, in or out, is part of what this gather read) */
                        int k = 0;
                        while (k < cc.np && !(cc.pg[k].b == b && cc.pg[k].pg == c->fpg[fi]))
                            k++;
                        if (k == cc.np) {
                            if (cc.np == CC_PAGES)
                                goto fail;
                            cc.pg[cc.np].b = (unsigned char)b, cc.pg[cc.np].pg = c->fpg[fi];
                            cc.pg[cc.np++].in = c->pbuf[c->fpg[fi]] != NULL;
                        }
                    }
                    if (!FRAG_IN(c, fi))
                        continue;
                    if (cc.nf == CC_FRAGS)
                        goto fail;
                    CFrag *cf = &cc.fr[cc.nf++];
                    cf->f = f, cf->top = bit, cf->nt = 0;
                }
            }
        cb->nf = cc.nf - cb->f0;
        for (int i = cb->f0; i < cc.nf; i++) {
            CFrag *cf = &cc.fr[i];
            const Frag *f = cf->f;
            const unsigned fi = (unsigned)(f - c->frag);
            int ix0, iz0, ix1, iz1;
            frag_range(c, f, lo, hi, &ix0, &iz0, &ix1, &iz1);
            const int w = ix1 - ix0 + 1;
            if (w * (iz1 - iz0 + 1) > 32)
                goto fail;
            cf->ix0 = ix0, cf->iz0 = iz0, cf->w = w, cf->t0 = cc.nt;
            {  /* (each_tri2's per-fragment values, computed as it computes them, for the casts' tests) */
                const Header *h = c->hdr;
                for (int k = 0; k < 3; k++) {
                    cf->bhi[k] = h->origin[k] + f->hi[k] * h->scale + 0.02f;
                    cf->blo[k] = h->origin[k] + f->lo[k] * h->scale - 0.02f;
                    cf->flo[k] = f->lo[k];
                }
                forigin(c, f, &cf->fx0, &cf->fz0);
            }
            QBox qb;
            qbox(c, f, lo, hi, &qb);
            const unsigned char *tr = ftris(c, f), *ls = flist(c, f);
            const unsigned short *cs = fcells(c, f), *fv = (const unsigned short *)fbase(c, f), *gt;
            if (!c->pgid)
                gt = c->gid + f->tri0;
            else {
                unsigned pi = c->fpg[fi];
                gt = (const unsigned short *)(c->pbuf[pi] + c->pgid[2 * pi + 1]) + (f->tri0 - c->pgid[2 * pi]);
            }
            if (++gen == 0) {
                memset(sgen, 0, sizeof sgen);
                gen = 1;
            }
            for (int iz = iz0; iz <= iz1; iz++)
                for (int ix = ix0; ix <= ix1; ix++) {
                    unsigned ck = iz * f->gw + ix;
                    const unsigned bit = 1u << ((iz - iz0) * w + (ix - ix0));
                    for (unsigned q = cs[ck]; q < cs[ck + 1]; q++) {
                        unsigned lt = ls[q];
                        if (sgen[lt] == gen) {
                            if (slot[lt] >= 0)
                                cc.tri[slot[lt]].cells |= bit;
                            continue;
                        }
                        const unsigned char *t = tr + lt * 4;
                        const unsigned short *a = fv + t[0] * 3, *bb = fv + t[1] * 3, *d = fv + t[2] * 3;
                        unsigned short mn[3], mx[3];
                        for (int k = 0; k < 3; k++) {
                            mn[k] = a[k] < bb[k] ? a[k] : bb[k], mn[k] = d[k] < mn[k] ? d[k] : mn[k];
                            mx[k] = a[k] > bb[k] ? a[k] : bb[k], mx[k] = d[k] > mx[k] ? d[k] : mx[k];
                        }
                        sgen[lt] = gen, slot[lt] = -1;
                        /* (a triangle G's box rejects, any C inside rejects too: no slot) */
                        if (mx[0] < qb.lo[0] || mn[0] > qb.hi[0] || mx[2] < qb.lo[2] || mn[2] > qb.hi[2] ||
                            mx[1] < qb.lo[1] || mn[1] > qb.hi[1])
                            continue;
                        if (!(mask >> (c->pat[t[3]] & 0xff) & 1))
                            continue;
                        unsigned g = gt[lt];
                        if (TRI_OFF(c, g))
                            continue;
                        if (cc.nt == CC_TRIS)
                            goto fail;
                        CTri *ct = &cc.tri[cc.nt];
                        slot[lt] = (short)cc.nt++;
                        tri2(c, f, t, ct->t.a, ct->t.b, ct->t.c);
                        ct->t.tri = (int)g, ct->t.block = b;
                        ct->t.hit_filter = c->pat[t[3]] & 0xff, ct->t.material = c->pat[t[3]] >> 8;
                        ct->cells = bit, ct->frag = (unsigned short)i;
                        for (int k = 0; k < 3; k++)
                            ct->q[k] = mn[k], ct->q[3 + k] = mx[k];
                    }
                }
            cf->nt = cc.nt - cf->t0;
        }
    }
    for (int k = 0; k < 3; k++)
        cc.lo[k] = lo[k], cc.hi[k] = hi[k];
    cc.mask = mask, cc.valid = 1;
    return 1;
fail:
    cc.valid = 0;
    return 0;
}

/* 1 if box [lo, hi] lies inside the cache's box (same mask) */
int col_cache_covers(const float lo[3], const float hi[3], unsigned mask)
{
    const CEnt *e = cc_cur;
    return e && mask == e->mask && lo[0] >= e->lo[0] && lo[1] >= e->lo[1] && lo[2] >= e->lo[2] && hi[0] <= e->hi[0] &&
           hi[1] <= e->hi[1] && hi[2] <= e->hi[2];
}

static int each1(const float lo[3], const float hi[3], unsigned mask, ColTriFn fn, void *u);
#define FN(t, u) fn((t), (u))
#ifdef CC_VERIFY
#include <stdio.h>
/* (test build: every cached visit compared with the map walk's, as sets of triangles with their decoded values) */
#define CCV_MAX 512
typedef struct { int n; ColTri t[CCV_MAX]; } CcvSet;
static int ccv_add(const ColTri *t, void *u)
{
    CcvSet *v = u;
    if (v->n < CCV_MAX)
        v->t[v->n] = *t;
    v->n++;
    return 0;
}
static int ccv_cmp(const void *a, const void *b)
{
    const ColTri *x = a, *y = b;
    return x->block != y->block ? (x->block < y->block ? -1 : 1) : x->tri != y->tri ? (x->tri < y->tri ? -1 : 1) : 0;
}
static int ccv_same(const ColTri *x, const ColTri *y)
{
    return x->block == y->block && x->tri == y->tri && x->hit_filter == y->hit_filter && x->material == y->material &&
           !memcmp(x->a, y->a, sizeof x->a) && !memcmp(x->b, y->b, sizeof x->b) && !memcmp(x->c, y->c, sizeof x->c);
}
unsigned ccv_checked, ccv_bad;
#endif
int col_cache_each(const float lo[3], const float hi[3], unsigned mask, ColTriFn fn, void *u)
{
#ifdef CC_VERIFY
    if (col_cache_covers(lo, hi, mask)) {
        static CcvSet w, c;
        w.n = c.n = 0;
        col_each_tri(lo, hi, mask, ccv_add, &w);
        each1(lo, hi, mask, ccv_add, &c);
        int ok = w.n == c.n && w.n <= CCV_MAX;
        if (ok) {
            qsort(w.t, w.n, sizeof w.t[0], ccv_cmp), qsort(c.t, c.n, sizeof c.t[0], ccv_cmp);
            for (int i = 0; i < w.n && ok; i++)
                ok = ccv_same(&w.t[i], &c.t[i]);
        }
        ccv_checked++;
        if (!ok && ccv_bad++ < 20)
            printf("TEST error: colcache: cached visit differs from the map walk (%d vs %d triangles) box %.3f %.3f %.3f "
                   "- %.3f %.3f %.3f\n", c.n, w.n, lo[0], lo[1], lo[2], hi[0], hi[1], hi[2]);
        if (ccv_checked % 50000 == 0)
            printf("colcache: verify %u cached visits, %u differ, %u gathers\n", ccv_checked, ccv_bad, col_cache_gathers);
    }
#endif
    return each1(lo, hi, mask, fn, u);
}
static int each1(const float lo[3], const float hi[3], unsigned mask, ColTriFn fn, void *u)
{
    if (!col_cache_covers(lo, hi, mask)) {
        return -1;
    }
    const CEnt *e = cc_cur;
    const CBlk *eb = CE_BLK(e);
    const CFrag *ef = CE_FR(e);
    const CTri *et = CE_TRI(e);
    for (int ib = 0; ib < e->nb; ib++) {
        const CBlk *cb = &eb[ib];
        ColBlock *c = cb->c;
        int tx0, tz0, tx1, tz1;
        if (!box_hits(c, lo, hi) || !top_range(c, lo, hi, &tx0, &tz0, &tx1, &tz1))
            continue;
        const unsigned tm = rect_bits(tx0, tz0, tx1, tz1, cb->tx0, cb->tz0, cb->tw);
        const Header *h = c->hdr;
        float ul[3], uh[3];  /* (qbox's (box - origin) / scale, shared by the block's fragments) */
        for (int k = 0; k < 3; k++)
            ul[k] = (lo[k] - h->origin[k]) * cb->inv, uh[k] = (hi[k] - h->origin[k]) * cb->inv;
        for (int i = cb->f0; i < cb->f0 + cb->nf; i++) {
            const CFrag *cf = &ef[i];
            if (!(cf->top & tm) || !cf->nt || lo[0] > cf->bhi[0] || hi[0] < cf->blo[0] || lo[1] > cf->bhi[1] ||
                hi[1] < cf->blo[1] || lo[2] > cf->bhi[2] || hi[2] < cf->blo[2])
                continue;
            const Frag *f = cf->f;
            int ix0 = ifloor((lo[0] - cf->fx0) * c->inv_fcell), iz0 = ifloor((lo[2] - cf->fz0) * c->inv_fcell);
            int ix1 = ifloor((hi[0] - cf->fx0) * c->inv_fcell), iz1 = ifloor((hi[2] - cf->fz0) * c->inv_fcell);
            ix0 = ix0 < 0 ? 0 : ix0, iz0 = iz0 < 0 ? 0 : iz0;
            ix1 = ix1 >= f->gw ? f->gw - 1 : ix1, iz1 = iz1 >= f->gd ? f->gd - 1 : iz1;
            const unsigned cm = rect_bits(ix0, iz0, ix1, iz1, cf->ix0, cf->iz0, cf->w);
            QBox qb;
            for (int k = 0; k < 3; k++) {
                float a = ul[k] - cf->flo[k] - 1, b = uh[k] - cf->flo[k] + 1;
                a = a < -2 ? -2 : a > 70000 ? 70000 : a, b = b < -2 ? -2 : b > 70000 ? 70000 : b;
                qb.lo[k] = ifloor(a), qb.hi[k] = iceil(b);
            }
            for (const CTri *ct = &et[cf->t0], *ce = ct + cf->nt; ct < ce; ct++) {
                if (!(ct->cells & cm) || ct->q[3] < qb.lo[0] || ct->q[0] > qb.hi[0] || ct->q[5] < qb.lo[2] ||
                    ct->q[2] > qb.hi[2] || ct->q[4] < qb.lo[1] || ct->q[1] > qb.hi[1])
                    continue;
                if (FN(&ct->t, u))
                    return 1;
            }
        }
    }
    return 0;
}
