#include <stdio.h>
#include <malloc.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <kernel.h>
#include <dmaKit.h>
#include "model.h"
#include "g2d.h"
#include "hitch.h"
#include "vu1.h"
#include "map.h"
#include "chrlight.h"
#include "vmath.h"
#include "mapstream.h"
#include "ticks.h"
#include "pack.h"
#ifdef VU1_CHECK
#include <stdio.h>
#endif

typedef struct {
    char magic[4];
    unsigned bones, verts, tris, anims, textures, groups;
    unsigned parents, ref, vert_off, tri_off, anim_off, tex_off, group_off, uv_off;
} Header;

typedef struct { unsigned w, h, clut, pix; } TexEntry;
typedef struct { int tex; unsigned first, count, flags; } Group;

typedef struct { short q[4], t[3], pad; } PackedBone;
typedef struct {
    float pa[3], pb[3];
    signed char na[3];
    unsigned char ba, bb, wa, r, g, b;
    unsigned char metal, spec;  /* _s map metalness / specular intensity x 255 (exporter; 0 in older blobs) */
} Vertex;

/* VU1 skinning streams (vu1skin2.vsm), built once per model: indexed batches (each vertex once, a triangle stream of
 * vertex numbers) of <= VU1_SKIN_TRIS triangles over <= VU1_SKIN_VERTS vertices per group, each batch one prebuilt VIF
 * packet (vu1_skin_packet, renderer plan PR 8) holding its streams */
#define MAX_TEX 12  /* the Warrior: 7 armour / weapon / skin + back of head, face, eyes, hair */
/* The anim table is sized per model from its header (the player carries ~100, enemy types up to export_chr.py's
 * MAX_ANIMS): a fixed 64 dropped every player anim past the 64th at load (they drew in the bind pose) */
typedef struct MdlAnim {
    int id, frames, fps, nrot, ntra, stride;
    int vr;  /* the VR layout (tools/anim_vr.py): data -> its body */
    const PackedBone *data;  /* full anims: frames * bones; compact: the base pose; VR: the body */
    const unsigned char *rot, *tra;
    const unsigned char *fdata;
    unsigned a_off, a_len;  /* the anim's bytes in the model.bin (mdl_compact copies them) */
} MdlAnim;

struct Model {
    const unsigned char *bin;
    const Header *hdr;
    const short *parents;
    const PackedBone *ref;
    const Vertex *verts;
    const unsigned short *tris;
    const Group *groups;
    const float *uvs;  /* [tri][3][2] texels */
    /* compact anims (tools/export_chr.py append_compact_anims): base pose + per-frame data of the moving bones only;
     * hdr->anims entries (heap, with apg) */
    MdlAnim *anims;
    int nanims;
    BoneLocal *vref;  /* VR anims: the bind pose as floats, unit quaternions (NULL: unpacked per sample) */
    GSTEXTURE tex[MAX_TEX];
    int ntex;
    /* the textures drawn with: tex, or a larger array (mdl_tex_capacity: breakable texture sets, objects.c) owned when
     * tex_own, else another model's (mdl_share_textures of a set) */
    GSTEXTURE *texv;
    int texcap, tex_own;
    struct TexSet *ts;  /* mdl_tex_keep: the kept set texv points into (NULL: textures uploaded once, mdl_upload) */
    /* the textures the skin batches' st are built for (skin_plan / skin_step, load time only): the model's own, or for
     * animated objects the pack's shared texture model's (mdl_load_tex). nte also decides at draw time which packets
     * hold st (textured) and which colours */
    const TexEntry *te;
    int nte;
    void *te_own;  /* mdl_keep_te: te copied out of the blob */
    void *sk_block;  /* the batch table, the windows and the page table (heap) */
    /* the packets, in pages of up to MDL_SKIN_PAGE bytes (sk_page[i], sk_psz[i] bytes; a page from the near-cell
     * arena when the heap had no hole: mapstream_owns) */
    unsigned char **sk_page;
    unsigned *sk_psz;
    int sk_npg, sk_pg;  /* pages; skin_step: the page the next batch's packet goes in */
    unsigned sk_off;    /* skin_step: where in it */
    int sk_has_ms;   /* the model has metal / specular streams */
    /* spec: the batch has metal / specular (vu1skin2 TexSpec); t0: its first triangle; nv: its vertices; win: its
     * bone window; pkt / bytes: its VIF packet (vu1_skin_packet: the vertex streams and the triangle stream) */
    struct SkBatch {
        short group, tris, spec, win;
        short hdr;  /* Polaris 2.2: its header block (skin_pk_build) */
        short nv;
        unsigned t0;
        int bytes;
        void *pkt;
    } *sk_batch;
    int nsk, nplan;
    /* bone windows (models with more than MDL_WIN_BONES bones, else nwin = 0 and the palette is uploaded whole):
     * window w uploads win_n[w] (slot, skeleton bone) pairs from win_ids + 2 win_first[w] before its first batch;
     * the palette slots it does not name keep what earlier windows put there (vu1_skin_window). Batch vertex bone
     * offsets are palette slots. */
    unsigned char *win_ids;
    unsigned short *win_first, *win_n;
    int nwin;
    int win_built;              /* skin_step: the last window applied to build_slot */
    unsigned char build_slot[256];  /* skin_step: skeleton bone -> palette slot after window win_built */
    unsigned hide;  /* group flag bits not drawn (model.h MDL_HIDE_*) */
    /* Polaris 2.2 prebuilt packets (skin_pk_*): one heap block made when the last batch is built, filled at the first
     * draw and again when a texture changes (pk_sig): vu1skin2 header blocks (one per group, triangle count and
     * specular), the segments (runs of batches with one bone window and one set of hideable group flags, each a DMA
     * chain ending in RET) and their table */
    void *pk_block;
    u64 *pk_hdr;              /* pk_nhdr x VU1_SKIN_HDR_QW qwords */
    u64 *pk_chain;            /* the segments' tags: 2 qw per batch, 1 RET per segment */
    struct SkSeg {
        void *at;
        short win, textured;
        unsigned flags, cbp;  /* group flags (mdl_hide bits), CLUT of the last textured batch (stats) */
    } *pk_seg;
    unsigned short *pk_entry;  /* program entry of each header block */
    int pk_nhdr, pk_nseg, pk_textured;
    unsigned pk_sig;          /* the textures the headers were built for (skin_pk_sig); 0 = not built */
    void *own;      /* mdl_compact's copy of the sections kept after load (freed by mdl_free) */
    void **apg;  /* MDL_ANIM_PAGES: the pages the anims were copied into (one per anim at most) */
    int napg;
};

static short fx12(float v)
{
    v *= 4096.0f;
    return v > 32767 ? 32767 : v < -32768 ? -32768 : (short)(v < 0 ? v - 0.5f : v + 0.5f);
}

/* The current batch's vertices (indexed batches; skin_plan, skin_step): a corner's vertex number and, in textured
 * groups, its st (model.bin keeps st per corner) name the batch vertex; vx_corner[k] = the first corner of batch vertex
 * k. A 128-slot open hash on the vertex number, emptied per batch by its stamp. */
static struct { unsigned stamp; unsigned short v, k; } vx_tab[128];
static unsigned vx_stamp;
static unsigned vx_corner[VU1_SKIN_VERTS];
static int vx_n;
static void vx_reset(void) { vx_stamp++, vx_n = 0; }
/* the batch vertex of corner c (triangle c / 3), -1 when it has none yet (add: then it gets the next one) */
static int vx_find(const Model *m, unsigned c, int textured, int add)
{
    unsigned v = m->tris[c], h = (v * 2654435761u) >> 25;
    for (; vx_tab[h].stamp == vx_stamp; h = (h + 1) & 127)
        if (vx_tab[h].v == v && (!textured || !memcmp(&m->uvs[2 * c], &m->uvs[2 * vx_corner[vx_tab[h].k]], 8)))
            return vx_tab[h].k;
    if (!add)
        return -1;
    vx_tab[h].stamp = vx_stamp, vx_tab[h].v = v, vx_tab[h].k = vx_n;
    vx_corner[vx_n] = c;
    return vx_n++;
}

/* Batch plan: batches of <= VU1_SKIN_TRIS triangles over <= VU1_SKIN_VERTS vertices per group in draw order (a batch
 * also ends where the next triangle's new vertices would not fit); with more than MDL_WIN_BONES bones each
 * batch also gets a bone window, greedily: a batch joins the current window while the bones it needs fit in the
 * MDL_WIN_BONES palette slots together with the window's others; a batch is cut short where the next triangle's bones
 * would not fit, and the next batch starts a new window. A new window keeps what the slots hold: a bone already in a
 * slot costs no upload, new bones go to slots the window does not need (empty ones first). DSR's own meshes use <= 38
 * bones each (FLVER mesh bone tables, all 171 chr/ FLVERs), so a window usually spans whole meshes and consecutive
 * windows share the spine / root bones. fill = 0: count batches, windows and uploads only, and add up the batches'
 * packet bytes (vu1_skin_packet, ms = the model has metal / specular) in plan_bytes. */
/* Skin packets go in pages, not one block (default on; make DEFS=-DMDL_SKIN_PAGE=0 = one block for all packets, the
 * old way). The Taurus Demon's 1.65 MB block found no heap run with 4.8 MB free in pieces (largest 1.4 MB; c2250
 * "model.bin did not load" x7 on the ISO Burg route, 2026-11-08). Fixed-size pages are the RenderWare free-list /
 * Sony shell MemoryPool idea (sdk-ref rwplcore.h RwFreeList, sdk303 extralibs/Shell/Core/shellMemory.c): any freed
 * page fits the next type's page, so loading and unloading types no longer leaves holes too small for the next one.
 * 64 KB = mapstream.c's page (a page from the arena fits any free arena page); a packet is <= 63 vertices (~2.6 KB),
 * so a page wastes at most one packet's room. */
#ifndef MDL_SKIN_PAGE
#define MDL_SKIN_PAGE (64u << 10)
#endif
#define SKIN_MAX_PG 256
static unsigned plan_bytes, plan_pg[SKIN_MAX_PG], plan_npg, plan_over;
static inline unsigned skin_page_cap(void) { return MDL_SKIN_PAGE ? MDL_SKIN_PAGE : ~0u; }
/* plan_pg / plan_npg: one more packet of b bytes, in build order */
static void plan_packet(unsigned b)
{
    if (!plan_npg || plan_pg[plan_npg - 1] + b > skin_page_cap()) {
        if (plan_npg == SKIN_MAX_PG) {  /* the page table is full: skin_alloc refuses the model */
            plan_over = 1;
            return;
        }
        plan_pg[plan_npg++] = 0;
    }
    plan_pg[plan_npg - 1] += b;
}
static void skin_plan(Model *m, int fill, int ms, int *nb, int *nw, int *nid)
{
    const Header *hdr = m->hdr;
    int windowed = hdr->bones > MDL_WIN_BONES, b = 0, w = 0, id = 0, nneed = 0;
    short occ[MDL_WIN_BONES], where[256];  /* slot -> bone / bone -> slot, -1 none */
    unsigned char need[MDL_WIN_BONES];     /* the current window's batches use the slot */
    memset(occ, -1, sizeof occ), memset(where, -1, sizeof where), memset(need, 0, sizeof need);
    if (fill && windowed)
        m->win_first[0] = 0, m->win_n[0] = 0;
    for (unsigned g = 0; g < hdr->groups; g++) {
        const Group *gr = &m->groups[g];
        unsigned t = gr->first, end = gr->first + gr->count;
        int textured = gr->tex >= 0 && gr->tex < m->nte;
        while (t < end) {
            unsigned t0 = t, nt = 0;
            int cut = 0;
            vx_reset();
            while (nt < VU1_SKIN_TRIS && t < end) {
                int add = 0;
                for (int k = 0; k < 3; k++)
                    add += vx_find(m, t * 3 + k, textured, 0) < 0;
                if (vx_n + add > VU1_SKIN_VERTS)
                    break;  /* the batch's vertices are full; the next batch goes on in this window */
                if (windowed) {
                    unsigned char tb[6];
                    int n = 0, extra = 0;
                    for (int k = 0; k < 3; k++) {
                        const Vertex *v = &m->verts[m->tris[t * 3 + k]];
                        unsigned char c[2] = {v->ba, v->bb};
                        for (int j = 0; j < 2; j++) {
                            int dup = 0;
                            for (int i = 0; i < n && !dup; i++)
                                dup = tb[i] == c[j];
                            if (!dup)
                                tb[n++] = c[j], extra += where[c[j]] < 0 || !need[where[c[j]]];
                        }
                    }
                    if (nneed + extra > MDL_WIN_BONES) {
                        if (nt) {  /* the batch ends here; the next one starts a new window */
                            cut = 1;
                            break;
                        }
                        /* the batch's first triangle: the window starts here (a fresh one holds any 6 bones) */
                        memset(need, 0, sizeof need), nneed = 0, w++;
                        if (fill)
                            m->win_first[w] = id, m->win_n[w] = 0;
                        continue;
                    }
                    for (int i = 0; i < n; i++) {
                        int s = where[tb[i]];
                        if (s >= 0 && need[s])
                            continue;
                        if (s < 0) {  /* upload: an empty slot, else the first one this window does not need */
                            for (s = 0; s < MDL_WIN_BONES && occ[s] >= 0; s++)
                                ;
                            if (s == MDL_WIN_BONES)
                                for (s = 0; need[s]; s++)
                                    ;
                            if (occ[s] >= 0)
                                where[occ[s]] = -1;
                            occ[s] = tb[i], where[tb[i]] = s;
                            if (fill)
                                m->win_ids[2 * id] = s, m->win_ids[2 * id + 1] = tb[i], m->win_n[w]++;
                            id++;
                        }
                        need[s] = 1, nneed++;
                    }
                }
                for (int k = 0; k < 3; k++)
                    vx_find(m, t * 3 + k, textured, 1);
                nt++, t++;
            }
            if (!fill) {
                unsigned pb = vu1_skin_packet(NULL, nt, vx_n, textured, ms, NULL);
                plan_bytes += pb;
                plan_packet(pb);
            }
            if (fill) {
                m->sk_batch[b].group = g, m->sk_batch[b].tris = nt, m->sk_batch[b].t0 = t0, m->sk_batch[b].nv = vx_n;
                m->sk_batch[b].win = windowed ? w : -1, m->sk_batch[b].spec = 0;
            }
            b++;
            if (cut) {  /* the next batch starts a new window */
                memset(need, 0, sizeof need), nneed = 0, w++;
                if (fill)
                    m->win_first[w] = id, m->win_n[w] = 0;
            }
        }
    }
    *nb = b, *nw = windowed ? w + 1 : 0, *nid = id;
}

static void skin_free_pages(Model *m)
{
    for (int i = 0; i < m->sk_npg; i++) {
        if (mapstream_owns(m->sk_page[i]))
            mapstream_free(m->sk_page[i], m->sk_psz[i]);
        else
            free(m->sk_page[i]);
        m->sk_page[i] = NULL;
    }
    m->sk_npg = 0;
}

static int skin_alloc(Model *m)
{
    const Header *hdr = m->hdr;
    int n, nw, nid;
    int ms = 0;
    for (unsigned i = 0; i < hdr->verts && !ms; i++)
        ms = m->verts[i].metal | m->verts[i].spec;
#ifdef SPEC_TEST  /* debug (make EE_DBGINFOFLAGS='-DSPEC_TEST=0.85,0.8'): metal m, specular s on every vertex */
    ms = 1;
#endif
    plan_bytes = 0, plan_npg = 0, plan_over = 0;
    HM_TAG("skin b%u v%u", hdr->bones, hdr->verts);
    skin_plan(m, 0, ms, &n, &nw, &nid);
    if (plan_over)
        return 0;  /* more than SKIN_MAX_PG pages (16 MB of packets: no model comes near) */
    /* the batch table, windows and page table in one small block; the packets in their pages (skin_page_cap), packed
     * in build order by skin_step */
    unsigned tab = (n * sizeof *m->sk_batch + 15) & ~15u;
    unsigned wsz = nw ? (nw * 4 + 2 * nid + 15) & ~15u : 0;
    unsigned ptab = (plan_npg * (sizeof(void *) + sizeof(unsigned)) + 15) & ~15u;
    unsigned char *q = memalign(64, tab + wsz + ptab ? tab + wsz + ptab : 64);
    m->sk_block = q;
    if (!q)
        return 0;
    memset(q, 0, tab + wsz + ptab);
    m->sk_batch = (void *)q, q += tab;
    unsigned char *wq = q;
    q += wsz;
    m->sk_page = (void *)q, m->sk_psz = (unsigned *)(m->sk_page + plan_npg);
    m->sk_npg = plan_npg, m->sk_pg = 0, m->sk_off = 0;
    for (unsigned i = 0; i < plan_npg; i++) {
        unsigned sz = plan_pg[i];
        void *pg = memalign(64, sz);
        if (!pg && mapstream_heap_release(sz + 1024))  /* pages the streamer borrowed from the heap go back first */
            pg = memalign(64, sz);
        if (!pg && mapstream_ready()) {  /* no heap hole of a page: the near-cell arena (clears cells for it) */
            static const float none[3];
            if ((pg = mapstream_alloc(sz, none)))
                printf("model: skin page %u of %u (%u KB) from the near-cell arena\n", i, plan_npg, sz >> 10);
        }
        if (!pg) {
            m->sk_npg = i;
            skin_free_pages(m);
            free(m->sk_block), m->sk_block = NULL;
            return 0;
        }
        memset(pg, 0, sz);  /* stream padding is read by VIF as NOPs */
        m->sk_page[i] = pg, m->sk_psz[i] = sz;
    }
    q = wq;
    m->sk_has_ms = ms;
    m->nwin = nw;
    if (nw) {
        m->win_first = (void *)q, m->win_n = m->win_first + nw, m->win_ids = (unsigned char *)(m->win_n + nw);
    }
    m->win_built = -1;
    skin_plan(m, 1, ms, &n, &nw, &nid);
    m->nplan = n;
    m->nsk = 0;
    return 1;
}

/* Polaris 2.2 prebuilt packets (default on; make DEFS=-DMDL_PREBUILT=0 = every batch's header written per draw, the
 * old path). Per draw the EE writes the palette, the per-draw block (vu1_skin_begin) and one CALL per segment instead
 * of a header (11 qw) and two tags per batch. Draws near the camera (vu1skinclip) and a chain's first textured draw
 * (CLD 2) still go batch by batch. */
#ifndef MDL_PREBUILT
#define MDL_PREBUILT 1
#endif
#define MDL_HIDE_BITS (~1u & ~0xF0000000u)  /* the group flag bits mdl_hide can hide (bit 0 cull, 28-31 spec k) */

/* header block of batch b: the first batch before it in its group with the same triangle count and specular, or -1 */
static int pk_same(const Model *m, int b)
{
    const struct SkBatch *sb = &m->sk_batch[b];
    for (int j = b - 1; j >= 0 && m->sk_batch[j].group == sb->group; j--)
        if (m->sk_batch[j].tris == sb->tris && !m->sk_batch[j].spec == !sb->spec)
            return j;
    return -1;
}

/* a new segment starts at batch b */
static int pk_cut(const Model *m, int b)
{
    const struct SkBatch *sb = &m->sk_batch[b];
    return !b || sb->win != sb[-1].win ||
           ((m->groups[sb->group].flags ^ m->groups[sb[-1].group].flags) & MDL_HIDE_BITS);
}

/* the block for a model whose batches are all built (skin_step); without it (MDL_PREBUILT 0, out of memory) every draw
 * goes batch by batch */
static void skin_pk_alloc(Model *m)
{
    if (!MDL_PREBUILT || m->pk_block || !m->nsk)
        return;
    int nh = 0, ns = 0;
    for (int b = 0; b < m->nsk; b++)
        nh += pk_same(m, b) < 0, ns += pk_cut(m, b);
    unsigned hq = nh * VU1_SKIN_HDR_QW, cq = 2 * m->nsk + ns;
    unsigned st = (ns * sizeof *m->pk_seg + nh * sizeof *m->pk_entry + 15) & ~15u;
    unsigned char *q = memalign(64, (hq + cq) * 16 + st);
    if (!q)
        return;
    m->pk_block = q;
    m->pk_hdr = (u64 *)q, m->pk_chain = (u64 *)(q + hq * 16);
    m->pk_seg = (void *)(q + (hq + cq) * 16), m->pk_entry = (unsigned short *)(m->pk_seg + ns);
    m->pk_nhdr = nh, m->pk_nseg = ns, m->pk_sig = 0;
}

static void skin_pk_free(Model *m)
{
    free(m->pk_block);
    m->pk_block = NULL, m->pk_nseg = 0, m->pk_sig = 0;
}

static inline const GSTEXTURE *pk_tex(const Model *m, const Group *g)
{
    return g->tex >= 0 && g->tex < m->ntex ? &m->texv[g->tex] : NULL;
}

/* what the headers depend on: the textures' VRAM places and formats (uploads, shared sets, frees) */
static unsigned skin_pk_sig(const Model *m)
{
    unsigned h = 2166136261u ^ (unsigned)m->ntex;
    for (int i = 0; i < m->ntex; i++) {
        const GSTEXTURE *t = &m->texv[i];
        const unsigned w[6] = {t->Vram, t->VramClut, t->Width, t->Height, t->PSM, t->ClutPSM};
        for (int k = 0; k < 6; k++)
            h = (h ^ w[k]) * 16777619u;
    }
    return h ? h : 1;
}

/* the header blocks and segments for the current textures (between frames: no chain refers to them while this runs,
 * textures change only in simulate phases) */
static void skin_pk_build(Model *m)
{
    u64 *c = m->pk_chain;
    int nh = 0, s = -1;
    u32 prev = 0;
    m->pk_textured = 0;
    for (int b = 0; b < m->nsk; b++) {
        struct SkBatch *sb = &m->sk_batch[b];
        const Group *g = &m->groups[sb->group];
        GSTEXTURE *gt = (GSTEXTURE *)pk_tex(m, g);
        int textured = g->tex >= 0 && g->tex < m->nte;  /* the packet's st kind (skin_step) */
        if (pk_cut(m, b)) {
            if (s >= 0)
                c = vu1_skin_seg_end(c, prev);
            s++;
            m->pk_seg[s].at = c, m->pk_seg[s].win = sb->win, m->pk_seg[s].flags = g->flags & MDL_HIDE_BITS;
            m->pk_seg[s].textured = 0, m->pk_seg[s].cbp = 0;
            prev = 0;
        }
        int j = pk_same(m, b), h;
        if (j < 0) {
            h = nh++;
            m->pk_entry[h] = vu1_skin_hdr(m->pk_hdr + h * 2 * VU1_SKIN_HDR_QW, gt, textured, g->flags & 1, sb->tris,
                                          g->flags >> 28 ? g->flags >> 28 : 1, m->sk_has_ms && sb->spec);
        } else {
            h = m->sk_batch[j].hdr;
        }
        sb->hdr = h;
        c = vu1_skin_seg_batch(c, m->pk_hdr + h * 2 * VU1_SKIN_HDR_QW, sb->pkt, sb->bytes, prev);
        prev = m->pk_entry[h];
        if (gt && textured)
            m->pk_seg[s].textured = 1, m->pk_seg[s].cbp = gt->VramClut, m->pk_textured = 1;
    }
    if (s >= 0)
        vu1_skin_seg_end(c, prev);
    SyncDCache(m->pk_block, (char *)m->pk_seg);  /* headers and tags go to VIF1 by DMA from memory */
}

/* The planned skin batches from nsk on, until `budget` EE ticks have passed: 1 when every batch is built */
static int skin_step(Model *m, unsigned budget)
{
    const TexEntry *te = m->te;
    unsigned c0 = ticks();
    while (m->nsk < m->nplan) {
        int b = m->nsk;
        unsigned g = m->sk_batch[b].group, t0 = m->sk_batch[b].t0, nt = m->sk_batch[b].tris;
        const Group *gr = &m->groups[g];
        int textured = gr->tex >= 0 && gr->tex < m->nte;
        float iw = textured ? 1.0f / te[gr->tex].w : 0, ih = textured ? 1.0f / te[gr->tex].h : 0;
        unsigned char *slot = m->build_slot;  /* skeleton bone -> palette slot (identity without windows) */
        if (m->sk_batch[b].win < 0) {
            if (m->win_built != -2)
                for (int i = 0; i < 256; i++)
                    slot[i] = i;
            m->win_built = -2;
        } else
            while (m->win_built < m->sk_batch[b].win) {  /* the windows up to this batch's, in order */
                int w = ++m->win_built;
                const unsigned char *u = m->win_ids + 2 * m->win_first[w];
                for (int i = 0; i < m->win_n[w]; i++)
                    slot[u[2 * i + 1]] = u[2 * i];
            }
        {
            struct SkBatch *sb = &m->sk_batch[b];
            void *s[6];
            unsigned need = vu1_skin_packet(NULL, nt, sb->nv, textured, m->sk_has_ms, NULL);
            if (m->sk_off + need > m->sk_psz[m->sk_pg])  /* the same cut as plan_packet */
                m->sk_pg++, m->sk_off = 0;
            sb->pkt = m->sk_page[m->sk_pg] + m->sk_off;
            sb->bytes = vu1_skin_packet(sb->pkt, nt, sb->nv, textured, m->sk_has_ms, s);
            m->sk_off += sb->bytes;
            /* the triangle stream: 4 x each corner's batch vertex (the plan's vertices, in the plan's order) */
            unsigned char *ix = s[5];
            vx_reset();
            for (unsigned k = 0; k < nt * 3; k++)
                ix[k] = 4 * vx_find(m, t0 * 3 + k, textured, 1);
            if (vx_n != sb->nv)  /* (cannot happen: skin_plan counted them the same way) */
                printf("model: skin batch %d has %d vertices, planned %d\n", b, vx_n, sb->nv);
            short (*pa)[4] = s[0], (*pb)[4] = s[1], (*nr)[4] = s[2];
            unsigned char (*msq)[4] = s[3];
            float (*st)[2] = s[4];
            for (int k = 0; k < vx_n && k < sb->nv; k++) {
                unsigned cn = vx_corner[k];
                const Vertex *v = &m->verts[m->tris[cn]];
                for (int c = 0; c < 3; c++) {
                    pa[k][c] = fx12(v->pa[c]);
                    pb[k][c] = fx12(v->pb[c]);
                    nr[k][c] = fx12(v->na[c] / 127.0f);
                }
                pa[k][3] = 4 * slot[v->ba];
                pb[k][3] = 4 * slot[v->bb];
                nr[k][3] = fx12(v->wa / 255.0f);
                if (textured) {
                    if (msq) {  /* f = s m + 0.04 s^2 (1 - m): the specular weight of vu1skin2's colour */
                        float mm = v->metal / 255.0f, ss = v->spec / 255.0f;
#ifdef SPEC_TEST
                        mm = ((const float[2]){SPEC_TEST})[0], ss = ((const float[2]){SPEC_TEST})[1];
#endif
                        float f = ss * mm + 0.04f * ss * ss * (1 - mm);
                        unsigned char *q = msq[k];
                        q[0] = q[1] = 0, q[2] = (unsigned char)(mm * 255 + 0.5f), q[3] = (unsigned char)(f * 255 + 0.5f);
                        sb->spec |= q[2] | q[3];
                    }
                    st[k][0] = m->uvs[cn * 2] * iw;
                    st[k][1] = m->uvs[cn * 2 + 1] * ih;
                } else {
                    unsigned char *col = (unsigned char *)st + k * 4;
                    col[0] = v->r, col[1] = v->g, col[2] = v->b, col[3] = 0x80;
                }
            }
        }
        m->nsk++;
        unsigned c = ticks();
        if (c - c0 >= budget && m->nsk < m->nplan)
            return 0;
    }
    skin_pk_alloc(m);
    FlushCache(0);  /* the streams go to VIF1 by DMA straight from memory */
    return 1;
}

static Model *load_begin(const void *blob, const Model *tex);
static void unpack(const PackedBone *b, BoneLocal *o);

/* One anim entry of a model.bin's anim section (or of a clip list, mdl_clips_add): fills a, returns the next entry.
 * Full: u32 id, frames, frames x bones PackedBone; compact (frames bit 31): u8 fps, rotated, translated, pad, their
 * bone ids, base pose, frames; VR (frames bit 30, tools/anim_vr.py): u32 bytes, the body */
static const unsigned char *anim_parse(MdlAnim *a, const unsigned char *p, unsigned bones)
{
    const unsigned *h = (const unsigned *)p;
    a->id = h[0];
    a->fps = 30, a->vr = 0, a->rot = a->tra = a->fdata = NULL, a->nrot = a->ntra = a->stride = 0;
    if (h[1] & 0x40000000) {
        a->frames = h[1] & 0x3FFFFFFF, a->vr = 1;
        a->data = (const PackedBone *)(p + 12);
        return p + 12 + h[2];
    }
    a->frames = h[1] & 0x7FFFFFFF;
    if (!(h[1] & 0x80000000)) {
        a->data = (const PackedBone *)(p + 8);
        return p + 8 + a->frames * bones * sizeof(PackedBone);
    }
    a->fps = p[8], a->nrot = p[9], a->ntra = p[10];
    a->rot = p + 12, a->tra = p + 12 + a->nrot;
    p += 12 + ((a->nrot + a->ntra + 3) & ~3);
    a->data = (const PackedBone *)p;
    p += bones * sizeof(PackedBone);
    a->fdata = p;
    a->stride = (a->nrot * 8 + a->ntra * 6 + 3) & ~3;
    return p + a->frames * a->stride;
}

/* The bind pose as unit float quaternions, once a model samples VR anims (a failed allocation leaves it NULL: the
 * sampler unpacks the bind pose each time instead) */
static void vref_make(Model *m)
{
    if (m->vref || !(m->vref = malloc(m->hdr->bones * sizeof *m->vref)))
        return;
    for (unsigned b = 0; b < m->hdr->bones; b++) {
        unpack(&m->ref[b], &m->vref[b]);
        float *q = m->vref[b].q, l = 1.0f / sqrtf(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
        q[0] *= l, q[1] *= l, q[2] *= l, q[3] *= l;
    }
}

Model *mdl_load_begin(const void *blob)
{
    return load_begin(blob, NULL);
}

static Model *load_begin(const void *blob, const Model *tex)
{
    const Header *hdr = blob;
    if (!blob || memcmp(hdr->magic, "DSRM", 4) || hdr->bones > MDL_MAX_BONES || hdr->verts > 65535)
        return NULL;
    Model *m = calloc(1, sizeof *m);
    if (!m)
        return NULL;
    unsigned na = hdr->anims ? hdr->anims : 1;
    if (!(m->anims = calloc(na, sizeof *m->anims)) || !(m->apg = calloc(na, sizeof *m->apg))) {
        free(m->anims), free(m);
        return NULL;
    }
    m->texv = m->tex, m->texcap = MAX_TEX;
    m->bin = blob;
    m->hdr = hdr;
    m->parents = (const short *)(m->bin + hdr->parents);
    m->ref = (const PackedBone *)(m->bin + hdr->ref);
    m->verts = (const Vertex *)(m->bin + hdr->vert_off);
    m->tris = (const unsigned short *)(m->bin + hdr->tri_off);
    m->groups = (const Group *)(m->bin + hdr->group_off);
    m->uvs = (const float *)(m->bin + hdr->uv_off);
    m->te = (const TexEntry *)(m->bin + hdr->tex_off), m->nte = hdr->textures;
    if (tex && tex->te && !hdr->textures)  /* groups index the shared texture model's textures */
        m->te = tex->te, m->nte = tex->nte;
    const unsigned char *p = m->bin + hdr->anim_off;
    for (m->nanims = 0; m->nanims < (int)hdr->anims; m->nanims++) {
        typeof(m->anims[0]) *a = &m->anims[m->nanims];
        a->a_off = (unsigned)(p - m->bin);
        p = anim_parse(a, p, hdr->bones);
        a->a_len = (unsigned)(p - m->bin) - a->a_off;
        if (a->vr)
            vref_make(m);
    }
    int sk = skin_alloc(m);
    HM_TAG0();
    if (!sk)
        return free(m->anims), free(m->apg), free(m), NULL;
    return m;
}

int mdl_load_step(Model *m, unsigned budget) { return skin_step(m, budget); }

Model *mdl_load(const void *blob)
{
    return mdl_load_tex(blob, NULL);
}

Model *mdl_load_tex(const void *blob, const Model *tex)
{
    Model *m = load_begin(blob, tex);
    if (m)
        skin_step(m, ~0u);
    return m;
}

/* 8-bit palettized textures (PSMT8, CLUT in CSM1 order) into the VRAM left after the frame/Z buffers, placed by
 * render.c's block allocator (V6). V5: the exporters write CT32 CLUTs; characters are drawn alpha-tested only (VU1
 * skin TEST GEQUAL 0x40, no blending), so they go up as CT16 (RGB5A1, A = alpha >= 0x40; gsKit's TEXA maps A to
 * 0 / 0x80): 512 B instead of 1 KB per CLUT. Returns the bytes of VRAM still free, or -1 if a texture did not fit. */
int mdl_upload(Model *m, GSGLOBAL *gs, GsOwner o)
{
    const TexEntry *te = (const TexEntry *)(m->bin + m->hdr->tex_off);
    static u16 clut16[256] __attribute__((aligned(64)));
    FlushCache(0);
    for (m->ntex = 0; m->ntex < (int)m->hdr->textures && m->ntex < m->texcap; m->ntex++) {
        GSTEXTURE *t = &m->texv[m->ntex];
        memset(t, 0, sizeof *t);
        t->Width = te[m->ntex].w;
        t->Height = te[m->ntex].h;
        t->PSM = GS_PSM_T8;
        t->ClutPSM = GS_PSM_CT16;
        t->ClutStorageMode = GS_CLUT_STORAGE_CSM1;
        t->Mem = (u32 *)(m->bin + te[m->ntex].pix);
        const u32 *c32 = (const u32 *)(m->bin + te[m->ntex].clut);
        dmaKit_wait_fast();  /* the previous texture's CLUT upload still reads clut16 */
        for (int i = 0; i < 256; i++) {
            u32 c = c32[i];
            clut16[i] = (c >> 3 & 0x1F) | (c >> 11 & 0x1F) << 5 | (c >> 19 & 0x1F) << 10 | ((c >> 24) >= 0x40) << 15;
        }
        SyncDCache(clut16, clut16 + 256);
        t->Clut = t->ClutPSM == GS_PSM_CT16 ? (u32 *)clut16 : (u32 *)c32;
        t->Filter = GS_FILTER_LINEAR;
        t->Vram = r_vram_tex(gs, t->Width, t->Height, t->PSM, o);
        t->VramClut = r_vram_clut(gs, t->ClutPSM, o);
        if (t->Vram == GSKIT_ALLOC_ERROR || t->VramClut == GSKIT_ALLOC_ERROR) {
            r_vram_free_tex(t->Vram, t->Width, t->Height, t->PSM);
            r_vram_free_clut(t->VramClut, t->ClutPSM);
            mdl_free_textures(m);  /* the ones before it: a failed upload holds no VRAM */
            return -1;
        }
        g2d_tex_upload(gs, t);
        t->Clut = NULL;  /* clut16 is reused by the next texture */
    }
    return r_vram_avail(gs);
}

int mdl_upload_from(Model *m, const void *blob, GSGLOBAL *gs, GsOwner o)
{
    const Header *h = m->hdr;
    const unsigned char *bin = m->bin;
    m->hdr = blob, m->bin = blob;
    int r = mdl_upload(m, gs, o);
    m->hdr = h, m->bin = bin;
    for (int i = 0; i < m->ntex; i++)
        m->texv[i].Mem = m->texv[i].Clut = NULL;
    return r;
}

/* ---- kept texture sets (mdl_tex_keep): VRAM while drawn, an EE RAM copy until uploaded or read back ---- */
typedef struct TexSet {
    int refs, n, resident;
    int bad;               /* resident but its uploads did not all go in the chain: placed again next frame */
    int short_on;         /* the last want found no room (the warn line once per spell) */
    unsigned drawn, tried;  /* ts_frame of its last want / last failed placement */
    unsigned placed;       /* ts_frame of its last placement (its uploads have landed once the clock passed it) */
    unsigned retry;        /* a failed read-back: not tried again before this ts_frame */
    unsigned hash;         /* FNV-1a of the first copy: a read-back must match it */
    unsigned blocks;       /* GS blocks the set takes when resident */
    unsigned char *ram;    /* pixels (16-byte aligned each), then the CT16 CLUTs (512 B each); NULL once uploaded */
    unsigned bytes;
    unsigned pix[MAX_TEX], clut[MAX_TEX];  /* offsets in ram */
    unsigned spix[MAX_TEX], sclut[MAX_TEX];  /* where they lie in model.bin (the source CLUTs are CT32, 1 KB) */
    unsigned src0, src1;   /* the byte range of model.bin holding them all */
    GSTEXTURE tv[MAX_TEX];  /* what the models draw with (Vram 0 while not resident) */
    struct TexSet *next;
    char name[9];
    char pack[64];         /* the pack its model.bin is in ("": the RAM copy stays) */
} TexSet;
static TexSet *ts_all;
static unsigned ts_frame = GS_RECLAIM_FRAMES;  /* (a new set's drawn 0 is idle from the start) */
static GSGLOBAL *ts_gs;
static PackJob ts_job;   /* the read-back of one set at a time */
static TexSet *ts_jset;  /* the set it reads, NULL idle */
MdlTexStats mdl_tex_stats;

/* s->ram for its copy (the heap, the streamer's borrowed pages given back if need be); 0 out of RAM */
static int ts_alloc(TexSet *s)
{
    s->ram = memalign(64, s->bytes);
    if (!s->ram && mapstream_heap_release(s->bytes))
        s->ram = memalign(64, s->bytes);
    if (s->ram)
        mdl_tex_stats.ram_kb += (s->bytes + 1023) / 1024, memset(s->ram, 0, s->bytes);  /* (the padding: ts_hash) */
    return s->ram != NULL;
}

static void ts_drop(TexSet *s)
{
    if (s->ram)
        mdl_tex_stats.ram_kb -= (s->bytes + 1023) / 1024;
    free(s->ram), s->ram = NULL;
}

/* the copy from model.bin bytes (bin: where its byte 0 would be): T8 pixels as they are, CLUTs CT16 as mdl_upload
 * makes them (RGB5A1, A = alpha >= 0x40) */
static void ts_fill(TexSet *s, const unsigned char *bin)
{
    for (int i = 0; i < s->n; i++)
        memcpy(s->ram + s->pix[i], bin + s->spix[i], s->tv[i].Width * s->tv[i].Height);
    for (int i = 0; i < s->n; i++) {
        const u32 *c32 = (const u32 *)(bin + s->sclut[i]);
        u16 *c16 = (u16 *)(s->ram + s->clut[i]);
        for (int k = 0; k < 256; k++) {
            u32 c = c32[k];
            c16[k] = (c >> 3 & 0x1F) | (c >> 11 & 0x1F) << 5 | (c >> 19 & 0x1F) << 10 | ((c >> 24) >= 0x40) << 15;
        }
    }
    SyncDCache(s->ram, s->ram + s->bytes);  /* the uploads read it by DMA */
}

static unsigned ts_hash(const TexSet *s)
{
    unsigned h = 2166136261u;
    for (unsigned i = 0; i < s->bytes; i++)
        h = (h ^ s->ram[i]) * 16777619u;
    return h;
}

static void *ts_get(unsigned n)
{
    void *p = memalign(128, n);
    return p || !mapstream_heap_release(n) ? p : memalign(128, n);
}
static void ts_put_buf(void *p, unsigned n) { (void)n; free(p); }

static void ts_unplace(TexSet *s)
{
    for (int i = 0; i < s->n; i++) {
        GSTEXTURE *t = &s->tv[i];
        if (t->Vram)
            r_vram_free_tex(t->Vram, t->Width, t->Height, t->PSM);
        if (t->VramClut)
            r_vram_free_clut(t->VramClut, t->ClutPSM);
        t->Vram = t->VramClut = 0;
    }
    if (s->resident)
        mdl_tex_stats.resident--, mdl_tex_stats.vram_kb -= s->blocks / 4;
    s->resident = 0;
}

/* GS reclaimer of GSO_CHR (gs.h) and ts_place's: free resident sets not drawn for GS_RECLAIM_FRAMES, least recently
 * drawn first, until `want` blocks came back */
static unsigned ts_reclaim(unsigned want)
{
    unsigned got = 0;
    while (got < want) {
        TexSet *lru = NULL;
        for (TexSet *s = ts_all; s; s = s->next)
            if (s->resident && ts_frame - s->drawn >= GS_RECLAIM_FRAMES && (!lru || s->drawn < lru->drawn))
                lru = s;
        if (!lru)
            break;
        got += lru->blocks;
        ts_unplace(lru);
        mdl_tex_stats.evictions++;
    }
    return got;
}

/* VRAM for the set and its uploads in the open character chain; 0 = no room (nothing held then) or no copy */
static int ts_place(TexSet *s)
{
    if (!s->ram)
        return 0;
    unsigned room = gs_vram_room(GSO_CHR);
    if (s->blocks > room && (ts_reclaim(s->blocks - room), s->blocks > gs_vram_room(GSO_CHR)))
        return 0;
    HM_TAG("enemy %.5s", s->name);  /* HEAPMAP: its textures in the VRAM census (render.c) */
    int ok = 1;
    for (int i = 0; i < s->n && ok; i++) {
        GSTEXTURE *t = &s->tv[i];
        t->Vram = r_vram_tex(ts_gs, t->Width, t->Height, t->PSM, GSO_CHR);
        t->VramClut = r_vram_clut(ts_gs, t->ClutPSM, GSO_CHR);
        ok = t->Vram && t->VramClut;
    }
    HM_TAG0();
    if (!ok) {  /* VRAM itself full (r_vram said so): nothing kept */
        ts_unplace(s);
        return 0;
    }
    s->resident = 1;
    mdl_tex_stats.resident++, mdl_tex_stats.vram_kb += s->blocks / 4;
    for (int i = 0; i < s->n && ok; i++) {
        GSTEXTURE *t = &s->tv[i];
        ok = vu1_upload_tex(t->Vram / 256, t->PSM, t->Width, t->Height, s->ram + s->pix[i], t->Width * t->Height) &&
             vu1_upload_tex(t->VramClut / 256, t->ClutPSM, 16, 16, s->ram + s->clut[i], 512);
    }
    if (!ok) {  /* the chain full: the set keeps its blocks until the next frame (part of it is queued into them, so
                 * no one else may write there before that lands) and is placed again then */
        s->bad = 1;
        return 0;
    }
    unsigned kb = (s->bytes + 1023) / 1024;
    s->placed = ts_frame;
    mdl_tex_stats.uploads++, mdl_tex_stats.upload_kb += kb, mdl_tex_stats.frame_kb += kb;
    if (mdl_tex_stats.frame_kb > mdl_tex_stats.max_frame_kb)
        mdl_tex_stats.max_frame_kb = mdl_tex_stats.frame_kb;
    return 1;
}

static void ts_put(TexSet *s)
{
    if (!s || --s->refs > 0)
        return;
    ts_unplace(s);  /* (between frames: the chains that drew or uploaded it are done) */
    for (TexSet **p = &ts_all; *p; p = &(*p)->next)
        if (*p == s) {
            *p = s->next;
            break;
        }
    if (s == ts_jset)  /* its read-back no longer wanted */
        pack_job_abandon(&ts_job), ts_jset = NULL;
    mdl_tex_stats.sets--;
    ts_drop(s), free(s);
}

int mdl_tex_keep(Model *m, GSGLOBAL *gs, const char *name, const char *pack)
{
    const TexEntry *te = (const TexEntry *)(m->bin + m->hdr->tex_off);
    int n = (int)m->hdr->textures < MAX_TEX ? (int)m->hdr->textures : MAX_TEX;
    if (!n)  /* nothing to keep: drawn untextured as with mdl_upload */
        return m->ntex = 0, 1;
    TexSet *s = calloc(1, sizeof *s);
    if (!s)
        return 0;
    s->n = n, s->src0 = ~0u;
    for (int i = 0; i < n; i++) {
        GSTEXTURE *t = &s->tv[i];
        t->Width = te[i].w, t->Height = te[i].h;
        t->PSM = GS_PSM_T8, t->ClutPSM = GS_PSM_CT16, t->ClutStorageMode = GS_CLUT_STORAGE_CSM1;
        t->Filter = GS_FILTER_LINEAR;
        s->blocks += r_vram_blocks(t->Width, t->Height, t->PSM) + r_vram_blocks(16, 16, t->ClutPSM);
        s->spix[i] = te[i].pix, s->sclut[i] = te[i].clut;
        unsigned lo = te[i].pix < te[i].clut ? te[i].pix : te[i].clut;
        unsigned hi = te[i].pix + te[i].w * te[i].h > te[i].clut + 1024 ? te[i].pix + te[i].w * te[i].h : te[i].clut + 1024;
        s->src0 = lo < s->src0 ? lo : s->src0, s->src1 = hi > s->src1 ? hi : s->src1;
        s->pix[i] = s->bytes;
        s->bytes += (te[i].w * te[i].h + 15) & ~15u;
    }
    for (int i = 0; i < n; i++)
        s->clut[i] = s->bytes, s->bytes += 512;
    if (!ts_alloc(s)) {
        free(s);
        return 0;
    }
    ts_fill(s, m->bin);
    s->hash = ts_hash(s);
    ts_gs = gs;
    s->refs = 1;
    snprintf(s->name, sizeof s->name, "%.8s", name);
    snprintf(s->pack, sizeof s->pack, "%s", pack && strlen(pack) < sizeof s->pack ? pack : "");
    s->next = ts_all, ts_all = s;
    static int reg;
    if (!reg++)
        gs_vram_reclaimer(GSO_CHR, ts_reclaim);
    mdl_tex_stats.sets++;
    m->ts = s, m->texv = s->tv, m->texcap = MAX_TEX, m->ntex = 0;
    return 1;
}

void mdl_tex_keep_share(Model *dst, const Model *src)
{
    if (!src->ts)
        return;
    src->ts->refs++;
    dst->ts = src->ts, dst->texv = src->ts->tv, dst->texcap = MAX_TEX, dst->ntex = 0;
}

void mdl_tex_frame(void)
{
    ts_frame++;
    mdl_tex_stats.frame_kb = 0;
    /* the copies uploaded last frame or before: those chains are done (phase_present waited for them, and their gates
     * for the uploads) */
    for (TexSet *s = ts_all; s; s = s->next)
        if (s->ram && s->resident && !s->bad && s->placed < ts_frame && s->pack[0])
            ts_drop(s), mdl_tex_stats.dropped++;
}

void mdl_tex_poll(void)
{
    TexSet *s = ts_jset;
    if (!s)
        return;
    int r = pack_job_step(&ts_job);
    if (!r)
        return;
    ts_jset = NULL;
    if (r < 0) {  /* (pack.c logged why) */
        s->retry = ts_frame + 60;
        return;
    }
    if (ts_alloc(s)) {
        ts_fill(s, ts_job.out + ts_job.rskip - s->src0);
        mdl_tex_stats.rereads++, mdl_tex_stats.reread_kb += (ts_job.packed + 1023) / 1024;
        if (ts_hash(s) != s->hash)
            printf("TEST error: chr tex: %s read back from %s differs from its first copy\n", s->name, s->pack);
    } else {
        printf("chr tex: %s: no RAM to read its textures back (%u KB)\n", s->name, (s->bytes + 1023) / 1024);
        s->retry = ts_frame + 60;
    }
    ts_job.put(ts_job.out, ts_job.alloc);
    ts_job.out = NULL;
}

int mdl_tex_want(Model *m)
{
    TexSet *s = m->ts;
    if (!s)
        return 1;
    if (s->bad && s->tried != ts_frame)  /* last frame's partial placement has landed: let go and place again */
        s->bad = 0, ts_unplace(s);
    s->drawn = ts_frame;
    if (!s->resident && !s->ram) {  /* reclaimed after its copy went: read back (one set at a time), untextured till then */
        if (!ts_jset && (int)(ts_frame - s->retry) >= 0) {
            pack_job_start(&ts_job, s->pack, "model.bin", ts_get, ts_put_buf);
            pack_job_range(&ts_job, s->src0, s->src1);
            pack_job_first(&ts_job);  /* (one block or two, for a character on screen: before the map's background reads) */
            ts_jset = s;
            printf("chr tex: %s read back from its pack (%u KB of model.bin)\n", s->name, (s->src1 - s->src0 + 1023) / 1024);
        }
        if (s->tried != ts_frame)
            s->tried = ts_frame, mdl_tex_stats.misses++;
        return m->ntex = 0, 0;
    }
    /* a set that found no room tries again next frame (sets go idle only between frames) */
    if (!s->resident && s->tried != ts_frame && !ts_place(s)) {
        s->tried = ts_frame;
        mdl_tex_stats.misses++;
        if (!s->short_on++)
            printf("TEST warn: chr tex: %s (%u KB) drawn untextured: %u KB of the %u KB row drawn lately\n", s->name,
                   s->blocks / 4, gs_vram_blocks(GSO_CHR) / 4, GSB_CHR_KB);
    } else if (s->resident && !s->bad) {
        s->short_on = 0;
    }
    if (s->bad)
        s->tried = ts_frame;
    int ok = s->resident && !s->bad;
    m->ntex = ok ? s->n : 0;
    return ok;
}

void mdl_free_textures(Model *m)
{
    if (m->ts) {
        ts_put(m->ts);
        m->ts = NULL, m->texv = m->tex, m->texcap = MAX_TEX, m->ntex = 0;
        return;
    }
    for (int i = 0; i < m->ntex; i++) {
        r_vram_free_tex(m->texv[i].Vram, m->texv[i].Width, m->texv[i].Height, m->texv[i].PSM);
        r_vram_free_clut(m->texv[i].VramClut, m->texv[i].ClutPSM);
    }
    m->ntex = 0;
}

int mdl_bones(const Model *m) { return m->hdr->bones; }
const short *mdl_parents(const Model *m) { return m->parents; }

/* Keep only what drawing / sampling needs after mdl_load + mdl_upload (header, parents, reference pose, groups,
 * anims) in one new block, so the caller can free the blob: vertices, triangles, UVs and texture pixels live on in
 * the VU1 streams and VRAM. anim_end = the blob's size (enemy model.bin keeps its anims at the end). */
/* Anims kept after load go in pages of up to MDL_ANIM_PAGE bytes (an anim larger than that gets a block of its own)
 * instead of one copy of the whole anim section (default on; make DEFS=-DMDL_ANIM_PAGE=0 = one copy, the old way):
 * the Taurus Demon's is 489 KB, and the compact copy was the load's second large heap block next to its model.bin
 * buffer (enemy.c STREAM_RAM_FLOOR). Same page size as the skin packets, so a freed page fits the next type's. */
#ifndef MDL_ANIM_PAGE
#define MDL_ANIM_PAGE (64u << 10)
#endif
static void anim_free_pages(Model *m)
{
    for (int i = 0; i < m->napg; i++)
        free(m->apg[i]), m->apg[i] = NULL;
    m->napg = 0;
}

static void *page_get(unsigned n)
{
    void *p = memalign(16, n);
    if (!p && mapstream_heap_release(n))
        p = memalign(16, n);
    return p;
}

static int compact(Model *m, unsigned blob_size);
int mdl_compact(Model *m, unsigned blob_size)
{
    HM_TAG("anim b%u v%u", m->hdr->bones, m->hdr->verts);
    int r = compact(m, blob_size);
    HM_TAG0();
    return r;
}

static int compact(Model *m, unsigned blob_size)
{
    if (MDL_ANIM_PAGE && m->nanims) {
        const Header *h = m->hdr;
        unsigned np = (h->bones * 2 + 3) & ~3u, nr = h->bones * sizeof(PackedBone), ng = h->groups * sizeof(Group);
        /* page plan: anims in order, a page closes when the next one does not fit */
        unsigned psz[m->nanims], npg = 0, cur = 0;
        for (int i = 0; i < m->nanims; i++) {
            unsigned n = (m->anims[i].a_len + 15) & ~15u;
            if (!npg || cur + n > MDL_ANIM_PAGE)
                psz[npg++] = 0, cur = 0;
            psz[npg - 1] += n, cur += n;
        }
        unsigned char *b = page_get(sizeof(Header) + np + nr + ng);
        if (!b)
            return 0;
        m->napg = 0;
        for (unsigned i = 0; i < npg; i++)
            if (!(m->apg[m->napg++] = page_get(psz[i]))) {
                m->napg--;
                anim_free_pages(m);
                free(b);
                return 0;
            }
        unsigned char *q = b;
        memcpy(q, h, sizeof(Header)), q += sizeof(Header);
        memcpy(q, m->parents, np), m->parents = (const short *)q, q += np;
        memcpy(q, m->ref, nr), m->ref = (const PackedBone *)q, q += nr;
        memcpy(q, m->groups, ng), m->groups = (const Group *)q;
        int pg = -1;
        unsigned char *dst = NULL;
        for (int i = 0; i < m->nanims; i++) {
            unsigned n = (m->anims[i].a_len + 15) & ~15u;
            if (pg < 0 || cur + n > MDL_ANIM_PAGE)
                dst = m->apg[++pg], cur = 0;
            const unsigned char *src = m->bin + m->anims[i].a_off;
            memcpy(dst + cur, src, m->anims[i].a_len);
            long d = (dst + cur) - src;
            m->anims[i].data = (const PackedBone *)((const unsigned char *)m->anims[i].data + d);
            if (m->anims[i].rot)
                m->anims[i].rot += d, m->anims[i].tra += d, m->anims[i].fdata += d;
            m->anims[i].a_off = 0;
            cur += n;
        }
        m->hdr = (const Header *)b;
        m->bin = NULL, m->verts = NULL, m->tris = NULL, m->uvs = NULL, m->te = NULL;
        for (int i = 0; i < m->ntex; i++)
            m->texv[i].Mem = m->texv[i].Clut = NULL;
        m->own = b;
        return 1;
    }
    const Header *h = m->hdr;
    unsigned np = (h->bones * 2 + 3) & ~3u, nr = h->bones * sizeof(PackedBone), ng = h->groups * sizeof(Group);
    /* the anim section ends at the next section after it (the player's model.bin has textures, groups and UVs
     * behind its anims; enemy model.bin keeps them at the end) */
    unsigned anim_end = blob_size, after[] = {h->vert_off, h->tri_off, h->tex_off, h->group_off, h->uv_off};
    for (int i = 0; i < 5; i++)
        if (after[i] > h->anim_off && after[i] < anim_end)
            anim_end = after[i];
    unsigned na = anim_end > h->anim_off ? anim_end - h->anim_off : 0;
    unsigned char *b = memalign(16, sizeof(Header) + np + nr + ng + na);
    if (!b)
        return 0;
    unsigned char *q = b;
    memcpy(q, h, sizeof(Header)), q += sizeof(Header);
    memcpy(q, m->parents, np), m->parents = (const short *)q, q += np;
    memcpy(q, m->ref, nr), m->ref = (const PackedBone *)q, q += nr;
    memcpy(q, m->groups, ng), m->groups = (const Group *)q, q += ng;
    memcpy(q, m->bin + h->anim_off, na);
    for (int i = 0; i < m->nanims; i++) {
        long d = q - (m->bin + h->anim_off);
        m->anims[i].data = (const PackedBone *)((const unsigned char *)m->anims[i].data + d);
        if (m->anims[i].rot)
            m->anims[i].rot += d, m->anims[i].tra += d, m->anims[i].fdata += d;
    }
    m->hdr = (const Header *)b;
    m->bin = NULL, m->verts = NULL, m->tris = NULL, m->uvs = NULL, m->te = NULL;
    for (int i = 0; i < m->ntex; i++)
        m->texv[i].Mem = m->texv[i].Clut = NULL;
    m->own = b;
    return 1;
}

void mdl_strip(Model *m)
{
    skin_pk_free(m);
    if (m->sk_block)
        skin_free_pages(m);
    anim_free_pages(m);
    free(m->sk_block), free(m->own);
    m->sk_block = NULL;
    m->sk_batch = NULL, m->sk_page = NULL, m->sk_psz = NULL, m->own = NULL;
    m->nsk = 0, m->nanims = 0;
}

int mdl_keep_te(Model *m)
{
    if (!m->te || m->te_own || !m->nte)
        return 1;
    void *c = malloc(m->nte * sizeof *m->te);
    if (!c)
        return 0;
    memcpy(c, m->te, m->nte * sizeof *m->te);
    m->te = c, m->te_own = c;
    return 1;
}

void mdl_free(Model *m)
{
    if (!m)
        return;
    mdl_strip(m);
    free(m->te_own);
    ts_put(m->ts);
    if (m->tex_own)
        free(m->texv);
    free(m->anims), free(m->apg), free(m->vref);
    free(m);
}

int mdl_tex_capacity(Model *m, int n)
{
    if (n <= m->texcap)
        return 1;
    GSTEXTURE *t = calloc(n, sizeof *t);
    if (!t)
        return 0;
    memcpy(t, m->texv, m->ntex * sizeof *t);
    if (m->tex_own)
        free(m->texv);
    m->texv = t, m->texcap = n, m->tex_own = 1;
    return 1;
}

/* Textures already in VRAM (an earlier load of the same model): use them instead of uploading */
void mdl_share_textures(Model *dst, const Model *src)
{
    dst->ntex = src->ntex;
    if (src->ntex > MAX_TEX) {  /* a texture set (mdl_tex_capacity): drawn from its array */
        if (dst->tex_own)
            free(dst->texv), dst->tex_own = 0;
        dst->texv = src->texv, dst->texcap = src->texcap;
        return;
    }
    if (!dst->tex_own)
        dst->texv = dst->tex, dst->texcap = MAX_TEX;
    memcpy(dst->texv, src->texv, src->ntex * sizeof *src->texv);
}

int mdl_anim(const Model *m, int id)
{
    for (int i = 0; id >= 0 && i < m->nanims; i++)  /* (removed clips carry id -1: mdl_clips_remove) */
        if (m->anims[i].id == id)
            return i;
    return -1;
}

int mdl_anim_id(const Model *m, int anim) { return m->anims[anim].id; }

int mdl_clips_add(Model *m, const void *clips, unsigned bytes, int *first)
{
    const unsigned char *p = clips, *end = p + bytes;
    int n = 0;
    MdlAnim tmp;
    while (p + 12 <= end && ((const unsigned *)p)[1])  /* (a clip list ends at its bytes or at a zero frame word) */
        p = anim_parse(&tmp, p, m->hdr->bones), n++;
    *first = -1;
    if (!n)
        return 0;
    /* a run of n dead entries (a removed clip list's), else room at the end */
    int at = -1;
    for (int i = 0, run = 0; i < m->nanims && at < 0; i++) {
        run = m->anims[i].id == -1 && !m->anims[i].frames ? run + 1 : 0;
        if (run == n)
            at = i - n + 1;
    }
    if (at < 0) {
        MdlAnim *na = realloc(m->anims, (m->nanims + n) * sizeof *na);
        if (!na)
            return 0;
        m->anims = na, at = m->nanims, m->nanims += n;
    }
    p = clips;
    for (int i = 0; i < n; i++) {
        MdlAnim *a = &m->anims[at + i];
        memset(a, 0, sizeof *a);
        p = anim_parse(a, p, m->hdr->bones);
        if (a->vr)
            vref_make(m);
    }
    *first = at;
    return n;
}

void mdl_clips_rebase(Model *m, int first, int n, long delta)
{
    for (int i = first; i >= 0 && i < first + n && i < m->nanims; i++) {
        MdlAnim *a = &m->anims[i];
        a->data = (const PackedBone *)((const unsigned char *)a->data + delta);
        if (a->rot)
            a->rot += delta, a->tra += delta, a->fdata += delta;
    }
}

void mdl_clips_remove(Model *m, int first, int n)
{
    for (int i = first; i >= 0 && i < first + n && i < m->nanims; i++)
        memset(&m->anims[i], 0, sizeof m->anims[i]), m->anims[i].id = -1;
}

/* ---- VR anims (tools/anim_vr.py): random access, every track inside its error budget ---- */
typedef struct { unsigned id; unsigned short frames; unsigned char fps, pad; unsigned short tracks, statics; } VrHead;
typedef struct { unsigned char bone, kind, step, bits; short lo[3]; unsigned short span[3]; } VrTrack;
typedef struct { unsigned char bone, kind; short v[3]; } VrStatic;

/* bits at bit position pos (LSB first); the encoder pads every clip by 3 bytes, so the 3-byte read stays inside */
static inline unsigned vr_bits(const unsigned char *p, unsigned pos, unsigned bits)
{
    const unsigned char *b = p + (pos >> 3);
    unsigned v = b[0] | b[1] << 8 | b[2] << 16;
    return (v >> (pos & 7)) & ((1u << bits) - 1);
}

static inline void vr_qmul(const float *a, const float *b, float *o, int norm)
{
    float x = a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1];
    float y = a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0];
    float z = a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3];
    float w = a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2];
    float l = norm ? 1.0f / sqrtf(x * x + y * y + z * z + w * w) : 1.0f;
    o[0] = x * l, o[1] = y * l, o[2] = z * l, o[3] = w * l;
}

/* a bone's bind rotation as a unit quaternion (the model's vref, else unpacked and normalised) */
static inline void vr_ref(const Model *m, int bone, float *q)
{
    if (m->vref) {
        memcpy(q, m->vref[bone].q, 16);
        return;
    }
    float l = 0;
    for (int c = 0; c < 4; c++)
        q[c] = m->ref[bone].q[c] / 32767.0f, l += q[c] * q[c];
    l = 1.0f / sqrtf(l);
    for (int c = 0; c < 4; c++)
        q[c] *= l;
}

/* the track data's blocks (tools/anim_vr.py CHORD): the keys at the block ends stored, the keys inside a block as the
 * residual from the chord between them */
#define VR_CHORD 8

static inline unsigned vr_u24(const unsigned char *p)
{
    return p[0] | p[1] << 8 | p[2] << 16;
}

/* key i of a block of n between its end keys k0, k1: the chord, rounded half away from zero (anim_vr._pred) */
static inline int vr_pred(int k0, int k1, int i, int n)
{
    const int d = (k1 - k0) * i;
    if (n == VR_CHORD)  /* (every block but a track's last: shifts, no divide) */
        return k0 + (d >= 0 ? (int)((unsigned)(2 * d + VR_CHORD) / (2 * VR_CHORD))
                         : -(int)((unsigned)(-2 * d + VR_CHORD) / (2 * VR_CHORD)));
    return k0 + (d >= 0 ? (2 * d + n) / (2 * n) : -((-2 * d + n) / (2 * n)));
}

/* a residual of width w at bit pos (stored + 1 << (w - 1); width 0: all 0) */
static inline int vr_res(const unsigned char *p, unsigned pos, int w)
{
    return w ? (int)vr_bits(p, pos, w) - (1 << (w - 1)) : 0;
}

/* scale of a track / static: rotation / 32767 (kinds 0 and 3), translation / (4096 >> shift) m, twist / 8192 rad */
static inline float vr_scale(int kind)
{
    const int k = kind & 15, sh = kind >> 4;
    return k == 0 || k == 3 ? 1.0f / 32767 : k == 1 ? (float)(1 << sh) / 4096 : 1.0f / 8192;
}

/* the clip at float frame f over out (the bind pose already there): statics, then the tracks in bone order */
static void vr_sample(const Model *m, const unsigned char *clip, float f, BoneLocal *out)
{
    const VrHead *h = (const VrHead *)clip;
    const VrTrack *tr = (const VrTrack *)(clip + sizeof(VrHead));
    const VrStatic *st = (const VrStatic *)(tr + h->tracks);
    const unsigned char *data = (const unsigned char *)(st + h->statics);
    const int nf = h->frames;
    for (int i = 0; i < h->statics; i++) {
        const VrStatic *s = &st[i];
        const float sc = vr_scale(s->kind), v[3] = {s->v[0] * sc, s->v[1] * sc, s->v[2] * sc};
        if ((s->kind & 15) == 0) {
            float w = 1 - v[0] * v[0] - v[1] * v[1] - v[2] * v[2], r[4] = {v[0], v[1], v[2], w > 0 ? sqrtf(w) : 0}, b[4];
            vr_ref(m, s->bone, b);
            vr_qmul(b, r, out[s->bone].q, 1);
        } else if ((s->kind & 15) == 3) {  /* a kind 3 track's reference: absolute, smallest three (dropped: kind >> 4) */
            const int drop = s->kind >> 4;
            float w = 1 - v[0] * v[0] - v[1] * v[1] - v[2] * v[2], *q = out[s->bone].q, l = 0;
            for (int c = 0, k = 0; c < 4; c++)
                q[c] = c == drop ? (w > 0 ? sqrtf(w) : 0) : v[k++];
            for (int c = 0; c < 4; c++)
                l += q[c] * q[c];
            l = 1.0f / sqrtf(l);
            for (int c = 0; c < 4; c++)
                q[c] *= l;
        } else
            out[s->bone].t[0] = v[0], out[s->bone].t[1] = v[1], out[s->bone].t[2] = v[2];
    }
    unsigned pos = 0;
    for (int i = 0; i < h->tracks; i++) {
        const VrTrack *t = &tr[i];
        const int s = t->step, kind = t->kind & 15, nc = kind == 2 ? 1 : 3, bits = t->bits;
        int nk, j;
        float a = 0;
        if (!s) {  /* half steps: keys at 0, 0.5, 1, ... (tracks 30 fps keys cannot follow between frames) */
            nk = 2 * nf - 1, j = (int)(f * 2);
            j = j > nk - 2 ? nk - 2 : j, j = j < 0 ? 0 : j;  /* (a one-key track: 0) */
            a = f * 2 - j;
        } else {
            nk = (nf - 1 + s - 1) / s + 1, j = (int)(f / s);
            j = j > nk - 2 ? nk - 2 : j, j = j < 0 ? 0 : j;  /* (a one-key track: 0) */
            if (nk > 1) {
                const int f0 = j * s, f1 = (j + 1) * s < nf - 1 ? (j + 1) * s : nf - 1;
                a = (f - f0) / (float)(f1 - f0);
            }
        }
        a = a < 0 ? 0 : a > 1 ? 1 : a;
        /* keys j and j + 1: both in block b (j <= nk - 2), j + 1 perhaps its end key */
        const int nb = (nk - 1 + VR_CHORD - 1) / VR_CHORD, ng = (nb + 7) / 8, b = j / VR_CHORD;
        const unsigned char *tp = data + (pos >> 3), *bs = tp + 3 * ng;
        const unsigned wbase = (nb + 1) * nc * bits, mask = (1u << bits) - 1;
        const int a0 = b * VR_CHORD, n = a0 + VR_CHORD < nk - 1 ? VR_CHORD : nk - 1 - a0;
        unsigned off = wbase + nb * nc * 5 + (b >= 8 ? vr_u24(tp + 3 * (b / 8 - 1)) : 0);
        for (int bb = b & ~7; bb < b; bb++) {  /* (the blocks before b in its group: their residual bits; a block's
                                                * nc widths in one read) */
            const unsigned ws = vr_bits(bs, wbase + bb * nc * 5, nc * 5);
            off += (VR_CHORD - 1) * ((ws & 31) + (ws >> 5 & 31) + (ws >> 10));
        }
        const unsigned wb = nb ? vr_bits(bs, wbase + b * nc * 5, nc * 5) : 0;
        const float sc = vr_scale(t->kind), inv = sc / mask;
        float v[3], v1[3];
        for (int c = 0; c < nc; c++) {
            const int e0 = vr_bits(bs, (b * nc + c) * bits, bits);
            const int e1 = nb ? (int)vr_bits(bs, ((b + 1) * nc + c) * bits, bits) : e0;
            const int w = wb >> 5 * c & 31;
            const int i = j - a0;
            int k0 = e0, k1 = i + 1 >= n ? e1 : 0;  /* (a one-key track: n 0, e1 its key) */
            if (i)
                k0 = (vr_pred(e0, e1, i, n) + vr_res(bs, off + (i - 1) * w, w)) & mask;
            if (i + 1 < n)
                k1 = (vr_pred(e0, e1, i + 1, n) + vr_res(bs, off + i * w, w)) & mask;
            off += (n - 1) * w;
            const float sp = inv * t->span[c], lo = t->lo[c] * sc;
            v[c] = lo + k0 * sp, v1[c] = lo + k1 * sp;
        }
        pos += (3 * ng + (((nb + 1) * nc * bits + nb * nc * 5 + (nb ? vr_u24(tp + 3 * (ng - 1)) : 0) + 7) >> 3)) << 3;
        if (kind == 1) {
            for (int c = 0; c < 3; c++)
                out[t->bone].t[c] = v[c] + (v1[c] - v[c]) * a;
        } else if (kind == 0 || kind == 3) {  /* both keys rebuilt (w >= 0), nlerped the short way, then on the bind
                                                * rotation (kind 3: on the reference its static put in out) */
            float w0 = 1 - v[0] * v[0] - v[1] * v[1] - v[2] * v[2], w1 = 1 - v1[0] * v1[0] - v1[1] * v1[1] - v1[2] * v1[2];
            float q0[4] = {v[0], v[1], v[2], w0 > 0 ? sqrtf(w0) : 0}, q1[4] = {v1[0], v1[1], v1[2], w1 > 0 ? sqrtf(w1) : 0};
            float d = q0[0] * q1[0] + q0[1] * q1[1] + q0[2] * q1[2] + q0[3] * q1[3], s1 = d < 0 ? -a : a, r[4], b[4];
            float l = 0;
            for (int c = 0; c < 4; c++)
                r[c] = q0[c] * (1 - a) + q1[c] * s1, l += r[c] * r[c];
            l = 1.0f / sqrtf(l);
            for (int c = 0; c < 4; c++)
                r[c] *= l;
            if (kind == 0)
                vr_ref(m, t->bone, b);
            else
                memcpy(b, out[t->bone].q, 16);
            vr_qmul(b, r, out[t->bone].q, 0);
        } else {  /* twist: an angle about x on the sibling bone's rotation (decoded before it: the encoder's order) */
            const float hh = (v[0] + (v1[0] - v[0]) * a) * 0.5f, r[4] = {sinf(hh), 0, 0, cosf(hh)};
            vr_qmul(out[t->lo[1]].q, r, out[t->bone].q, 1);
        }
    }
}

/* (a removed clip, mdl_clips_remove: 0) */
float mdl_anim_length(const Model *m, int anim)
{
    return m->anims[anim].fps ? (m->anims[anim].frames - 1) / (float)m->anims[anim].fps : 0;
}

static void unpack(const PackedBone *b, BoneLocal *o)
{
    for (int k = 0; k < 4; k++)
        o->q[k] = b->q[k] / 32767.0f;
    for (int k = 0; k < 3; k++)
        o->t[k] = b->t[k] / 4096.0f;
}

/* One bone of the nlerp; k 0 or 1 copies the end (keyframes are unit quaternions to int16 precision) */
static void blend1(const BoneLocal *a, const BoneLocal *b, float k, BoneLocal *o)
{
    if (k <= 0 || k >= 1) {
        *o = k <= 0 ? *a : *b;
        return;
    }
    float d = 0, s = 1, l = 0;
    for (int c = 0; c < 4; c++)
        d += a->q[c] * b->q[c];
    if (d < 0)
        s = -1;  /* shortest path */
    for (int c = 0; c < 4; c++) {
        o->q[c] = a->q[c] * (1 - k) + s * b->q[c] * k;
        l += o->q[c] * o->q[c];
    }
    l = 1.0f / sqrtf(l);
    for (int c = 0; c < 4; c++)
        o->q[c] *= l;
    for (int c = 0; c < 3; c++)
        o->t[c] = a->t[c] * (1 - k) + b->t[c] * k;
}

void mdl_blend(const Model *m, const BoneLocal *a, const BoneLocal *b, float k, BoneLocal *out)
{
    if (k <= 0 || k >= 1) {
        if (out != (k <= 0 ? a : b))
            memmove(out, k <= 0 ? a : b, m->hdr->bones * sizeof *out);
        return;
    }
    for (unsigned i = 0; i < m->hdr->bones; i++)
        blend1(&a[i], &b[i], k, &out[i]);
}

void mdl_sample(const Model *m, int anim, float t, int loop, BoneLocal *out)
{
    BoneLocal fa[m->hdr->bones], fb[m->hdr->bones];  /* VLA: <= 14 KB of stack at MDL_MAX_BONES */
    if (anim < 0 || anim >= m->nanims || m->anims[anim].frames <= 0) {  /* (frames 0: a removed clip) */
        for (unsigned i = 0; i < m->hdr->bones; i++)
            unpack(&m->ref[i], &out[i]);
        return;
    }
    int n = m->anims[anim].frames;
    float f = t * m->anims[anim].fps;
    if (loop && n > 1)
        f = fmodf(f, (float)(n - 1));
    if (f < 0)
        f = 0;
    if (f > n - 1)
        f = n - 1;
    if (m->anims[anim].vr) {  /* the bind pose, then the clip's statics and tracks */
        if (m->vref)
            memcpy(out, m->vref, m->hdr->bones * sizeof *out);
        else
            for (unsigned i = 0; i < m->hdr->bones; i++)
                unpack(&m->ref[i], &out[i]);
        vr_sample(m, (const unsigned char *)m->anims[anim].data, f, out);
        return;
    }
    int i0 = (int)f, i1 = i0 + 1 < n ? i0 + 1 : i0;
    float k = f - i0;
    if (m->anims[anim].rot) {  /* compact: base pose, then the moving bones of both frames */
        const typeof(m->anims[0]) *c = &m->anims[anim];
        unsigned nb = m->hdr->bones;
        unsigned char mv[MDL_MAX_BONES];  /* 1: the bone has keyed rotation or translation */
        memset(mv, 0, nb);
        for (int r = 0; r < c->nrot; r++)
            mv[c->rot[r]] = 1;
        for (int r = 0; r < c->ntra; r++)
            mv[c->tra[r]] = 1;
        /* bones without keys hold the base pose in both frames: the blend leaves them as they are */
        for (unsigned i = 0; i < nb; i++)
            if (!mv[i])
                unpack(&c->data[i], &out[i]);
            else
                unpack(&c->data[i], &fa[i]), fb[i] = fa[i];
        int k0 = k >= 1 ? 1 : 0, k1 = k <= 0 ? 1 : 2;  /* at k 0 only frame i0 counts, at k 1 only i1 */
        for (int kk = k0; kk < k1; kk++) {
            const short *d = (const short *)(c->fdata + (kk ? i1 : i0) * c->stride);
            BoneLocal *o = kk ? fb : fa;
            for (int r = 0; r < c->nrot; r++, d += 4)
                for (int q = 0; q < 4; q++)
                    o[c->rot[r]].q[q] = d[q] / 32767.0f;
            for (int r = 0; r < c->ntra; r++, d += 3)
                for (int q = 0; q < 3; q++)
                    o[c->tra[r]].t[q] = d[q] / 4096.0f;
        }
        for (unsigned i = 0; i < nb; i++)
            if (mv[i])
                blend1(&fa[i], &fb[i], k, &out[i]);
        return;
    }
    const PackedBone *a = m->anims[anim].data + i0 * m->hdr->bones, *b = m->anims[anim].data + i1 * m->hdr->bones;
    if (k <= 0 || i1 == i0) {  /* on a keyframe: no blend */
        for (unsigned i = 0; i < m->hdr->bones; i++)
            unpack(&a[i], &out[i]);
        return;
    }
    for (unsigned i = 0; i < m->hdr->bones; i++) {
        unpack(&a[i], &fa[i]);
        unpack(&b[i], &fb[i]);
        blend1(&fa[i], &fb[i], k, &out[i]);
    }
}

/* model -> world: rotate by yaw + pi (model faces -Z), then translate */
static M34 placement(V3 pos, float yaw)
{
    float c = cosf(yaw + 3.14159265f), s = sinf(yaw + 3.14159265f);
    M34 place = {{c, 0, s, 0, 1, 0, -s, 0, c, pos.x, pos.y, pos.z}};
    return place;
}

/* The bone chain under root transform `root`: one 3x4 multiply per bone */
static void chain(const Model *m, const BoneLocal *pose, const M34 *root, M34 *w)
{
    for (unsigned i = 0; i < m->hdr->bones; i++) {
        M34 local = m34_from_qt(pose[i].q, pose[i].t);
        w[i] = m->parents[i] < 0 ? m34_mul(root, &local) : m34_mul(&w[m->parents[i]], &local);
    }
}

void mdl_world(const Model *m, const BoneLocal *pose, V3 pos, float yaw, float (*world)[12])
{
    M34 place = placement(pos, yaw);
    chain(m, pose, &place, (M34 *)world);
}

V3 mdl_point(const float *w, const float *l)
{
    return v3(w[0] * l[0] + w[1] * l[1] + w[2] * l[2] + w[9], w[3] * l[0] + w[4] * l[1] + w[5] * l[2] + w[10],
              w[6] * l[0] + w[7] * l[1] + w[8] * l[2] + w[11]);
}

/* World -> view of the current camera */
static M34 view_matrix(void)
{
    V3 eye, right, up, fwd;
    float focal, focal_y, zscale;
    r_camera_basis(&eye, &right, &up, &fwd, &focal, &focal_y, &zscale);
    M34 view = {{right.x, right.y, right.z, up.x, up.y, up.z, fwd.x, fwd.y, fwd.z,
                 -(right.x * eye.x + right.y * eye.y + right.z * eye.z),
                 -(up.x * eye.x + up.y * eye.y + up.z * eye.z),
                 -(fwd.x * eye.x + fwd.y * eye.y + fwd.z * eye.z)}};
    return view;
}

/* VU1 skin palette (C44, vmath.h): per bone the columns of view * world, and the light direction in bone space in
 * the rotation columns' .w (the light direction in bone space is R^T L for world rotation R; with V R in the palette,
 * V orthonormal, the camera basis, that is (V R)^T (V L)). Built on VU0 by c44_mul_skin (refactor target 5). */
static float palette[MDL_MAX_BONES][4][4] __attribute__((aligned(16)));

/* The area light for a character at pos (sent to the skin program) and its direction in view space -> Lv */
static void skin_light(const M34 *view, V3 pos, float *Lv)
{
    /* DSR-fitted light of the area (map.c: area LightBank row, tone map) and the point lights around pos (chrlight.c:
     * the two strongest with a direction, the rest in the ambient term; CHR_LIGHTS 0 = all in the ambient term) */
    float amb[3], sun[3], L[3], pd[2][3], pc[2][3];
    int np;
    chrl_pick(pos, amb, sun, L, &np, pd, pc);
    vu1_skin_light(amb, sun);
    vu1_skin_lights(L, np, (const float (*)[3])pd, (const float (*)[3])pc);
    {   /* specular terms of the area (map.c map_char_spec: GI_EnvSpc probe x envSpc, LightBank specular light) */
        float env_up[3], env_down[3], spec_i[3], spec_dir[3];
        map_char_spec(env_up, env_down, spec_i, spec_dir);
        vu1_skin_spec(env_up, env_down, spec_i, spec_dir);
    }
    for (int j = 0; j < 3; j++)
        Lv[j] = view->m[j * 3] * L[0] + view->m[j * 3 + 1] * L[1] + view->m[j * 3 + 2] * L[2];
    Lv[3] = 0;
}

/* Skin chains of the palette's pose */
static void skin_draw(const Model *cm, int tint)
{
    /* light: amb + sun max(n . L, 0) for texture modulation, vertex colour * 0x80 (0.5 + 0.75 max(n . L, 0)) when
     * untextured; i-frames add a warm gold */
    static const float tint_tex[3] = {70, 45, 0}, tint_flat[3] = {90, 60, 0}, none[3] = {0, 0, 0};
    Model *m = (Model *)cm;  /* (the prebuilt packets are a cache: built here at the first draw) */
    mdl_tex_want(m);  /* a kept set into VRAM for the frame (ntex 0 when it found no room: drawn untextured) */
    int win = m->nwin ? 0 : -1;
    vu1_skin_tint(tint ? tint_tex : NULL, tint ? tint_flat : NULL);
    vu1_skin_begin(palette, m->hdr->bones, m->nwin ? m->win_ids : NULL, m->nwin ? m->win_n[0] : 0);
    if (m->pk_block && m->nsk == m->nplan) {  /* Polaris 2.2: the model's segments, one CALL each */
        unsigned sig = skin_pk_sig(m);
        if (sig != m->pk_sig)
            skin_pk_build(m), m->pk_sig = sig;
        if (vu1_skin_can_call(m->pk_textured)) {
            for (int s = 0; s < m->pk_nseg; s++) {
                const struct SkSeg *sg = &m->pk_seg[s];
                while (win >= 0 && win < sg->win) {  /* windows in order even past hidden segments */
                    win++;
                    vu1_skin_window(palette, m->win_ids + 2 * m->win_first[win], m->win_n[win]);
                }
                if (!(sg->flags & m->hide))
                    vu1_skin_call(sg->at, sg->textured ? sg->cbp : 0);
            }
            return;
        }
    }
    for (int b = 0; b < m->nsk; b++) {
        const struct SkBatch *sb = &m->sk_batch[b];
        const Group *g = &m->groups[sb->group];
        /* the next bone windows (char-7), in order even past hidden batches: each builds on the slots before it */
        while (win >= 0 && win < m->sk_batch[b].win) {
            win++;
            vu1_skin_window(palette, m->win_ids + 2 * m->win_first[win], m->win_n[win]);
        }
        if (g->flags & m->hide)
            continue;
        GSTEXTURE *gt = g->tex >= 0 && g->tex < m->ntex ? (GSTEXTURE *)&m->texv[g->tex] : NULL;
        int textured = g->tex >= 0 && g->tex < m->nte;  /* the packet's st kind (skin_step) */
#ifdef VU1_CHECK
        if (!gt != !textured) {
            static int nrep;
            if (nrep++ < 20)
                printf("DSRPROTO VU1_CHECK model %p batch %d: group %d tex %d, ntex %d, hdr textures %d, tris %d: %s\n",
                       (void *)m, b, sb->group, g->tex, m->ntex, m->nte, sb->tris,
                       gt ? "texture without st: drawn flat" : "st without texture: drawn grey");
        }
#endif
        vu1_skin_add_pkt(gt, textured, g->flags & 1, sb->tris, !tint ? none : gt && textured ? tint_tex : tint_flat,
                         g->flags >> 28 ? g->flags >> 28 : 1 /* Blinn 2^k from the _s roughness (export_model) */,
                         m->sk_has_ms && sb->spec, sb->pkt, sb->bytes);
    }
}

/* mdl_light_at: where the next draws take their light from instead of their placement position (breakables pass world
 * bone poses with the identity placement at the origin, so their light came from the world origin: no player point
 * light, no bonfire light, src/objects.c) */
static V3 light_at;
static int light_at_on;
void mdl_light_at(const float *p)
{
    light_at_on = p != NULL;
    if (p)
        light_at = v3(p[0], p[1], p[2]);
}

void mdl_draw(const Model *m, const BoneLocal *pose, V3 pos, float yaw, int tint)
{
    /* the chain is built in view space (view folded into the root placement), straight into the palette: one VU0
     * multiply per bone, a parent's palette entry is its child's left factor */
    static float root[4][4] __attribute__((aligned(16))), local[4][4] __attribute__((aligned(16)));
    static float Lv[4] __attribute__((aligned(16)));
    M34 view = view_matrix(), place = placement(pos, yaw), vp = m34_mul(&view, &place);
    skin_light(&view, light_at_on ? light_at : pos, Lv);
    c44_from_m34(&vp, root);
    for (unsigned i = 0; i < m->hdr->bones; i++) {
        const float (*parent)[4] = m->parents[i] < 0 ? root : palette[m->parents[i]];
        c44_from_qt(pose[i].q, pose[i].t, local);
        c44_mul_skin(palette[i], parent, (const float (*)[4])local, Lv);
    }
    skin_draw(m, tint);
}

void mdl_draw_world(const Model *m, const float (*world)[12], V3 pos, int tint)
{
    static float vc[4][4] __attribute__((aligned(16))), wc[4][4] __attribute__((aligned(16)));
    static float Lv[4] __attribute__((aligned(16)));
    M34 view = view_matrix();
    skin_light(&view, light_at_on ? light_at : pos, Lv);
    c44_from_m34(&view, vc);
    for (unsigned i = 0; i < m->hdr->bones; i++) {
        c44_from_m34((const M34 *)world[i], wc);
        c44_mul_skin(palette[i], (const float (*)[4])vc, (const float (*)[4])wc, Lv);
    }
    skin_draw(m, tint);
}

/* ---- the player's model (player_draw.c keeps the single-model calls) ---- */
static Model *pm;

int model_init(const void *blob)
{
    if (!(pm = mdl_load(blob)))
        return 0;
    model_helmet(1);  /* the Warrior starts with the helm on */
    return 1;
}
int model_upload(GSGLOBAL *gs) { return mdl_upload(pm, gs, GSO_CHR_PLAYER); }
int model_compact(void *blob, unsigned size)
{
    if (!pm || !mdl_compact(pm, size))
        return 0;
    free(blob);
    return 1;
}
int model_anim(int id) { return mdl_anim(pm, id); }
float model_anim_length(int anim) { return mdl_anim_length(pm, anim); }
void model_sample(int anim, float t, int loop, BoneLocal *out) { mdl_sample(pm, anim, t, loop, out); }
void model_blend(const BoneLocal *a, const BoneLocal *b, float k, BoneLocal *out) { mdl_blend(pm, a, b, k, out); }
void model_draw(const BoneLocal *pose, V3 pos, float yaw, int tint) { mdl_draw(pm, pose, pos, yaw, tint); }
void model_world(const BoneLocal *pose, V3 pos, float yaw, float (*world)[12]) { mdl_world(pm, pose, pos, yaw, world); }

void mdl_hide(Model *m, unsigned bits) { m->hide = bits & ~1u & ~0xF0000000u; }  /* bit 0 cull, 28-31 spec k */
void model_helmet(int on) { mdl_hide(pm, on ? MDL_HIDE_UNDER_HELM : MDL_HIDE_HELMET); }
int model_clips_add(const void *clips, unsigned bytes, int *first) { return mdl_clips_add(pm, clips, bytes, first); }
void model_clips_remove(int first, int n) { mdl_clips_remove(pm, first, n); }
void model_clips_rebase(int first, int n, long delta) { mdl_clips_rebase(pm, first, n, delta); }
