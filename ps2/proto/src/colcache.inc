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
typedef struct { ColTri t; unsigned cells; unsigned short q[6]; unsigned short frag; } CTri;
typedef struct { const Frag *f; unsigned top; int ix0, iz0, w; int t0, nt; float blo[3], bhi[3], fx0, fz0, flo[3]; } CFrag;
typedef struct { ColBlock *c; int b, tx0, tz0, tw; int f0, nf; float inv; } CBlk;
static struct ColCacheS {
    int valid;
    float lo[3], hi[3];
    unsigned mask;
    CBlk blk[CC_BLKS];
    int nb;
    CFrag fr[CC_FRAGS];
    int nf;
    CTri tri[CC_TRIS];
    int nt;
} cc;

unsigned col_gen = 1;  /* bumped on every collision change (the proxy's support cache keys on it) */
void col_cache_drop(void) { cc.valid = 0, col_gen++; }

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
int col_cache_gather(const float lo[3], const float hi[3], unsigned mask)
{
    return gather1(lo, hi, mask);
}
static int gather1(const float lo[3], const float hi[3], unsigned mask)
{
    static short slot[256];
    static unsigned short sgen[256], gen;
    cc.valid = 0, cc.nb = cc.nf = cc.nt = 0;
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
                    if (!FRAG_IN(c, fi) || !fbox_hits(c, f, lo, hi))
                        continue;  /* (fstamp set: its other top cells skip it too) */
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
    return cc.valid && mask == cc.mask && lo[0] >= cc.lo[0] && lo[1] >= cc.lo[1] && lo[2] >= cc.lo[2] &&
           hi[0] <= cc.hi[0] && hi[1] <= cc.hi[1] && hi[2] <= cc.hi[2];
}

static int each1(const float lo[3], const float hi[3], unsigned mask, ColTriFn fn, void *u);
#define FN(t, u) fn((t), (u))
int col_cache_each(const float lo[3], const float hi[3], unsigned mask, ColTriFn fn, void *u)
{
    return each1(lo, hi, mask, fn, u);
}
static int each1(const float lo[3], const float hi[3], unsigned mask, ColTriFn fn, void *u)
{
    if (!col_cache_covers(lo, hi, mask)) {
        return -1;
    }
    for (int ib = 0; ib < cc.nb; ib++) {
        const CBlk *cb = &cc.blk[ib];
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
            const CFrag *cf = &cc.fr[i];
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
            for (const CTri *ct = &cc.tri[cf->t0], *e = ct + cf->nt; ct < e; ct++) {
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
