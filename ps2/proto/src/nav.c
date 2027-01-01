/* Enemy pathfinding (nav.h). Data: enemies.bin's NAV chunk (tools/export_enemies.py), read in place. */
#include <malloc.h>
#include <math.h>
#include <string.h>
#include "nav.h"
#include "enemy.h"  /* ENEMY_REC */

typedef struct {
    unsigned verts, tris, gw, gh;
    float org[3], x0, z0, cell;
    unsigned list;
} NavHdr;
_Static_assert(sizeof(NavHdr) == 44, "export_enemies.py NAV header");
typedef struct { unsigned short v[3], nbr[3]; } NavTri;
#define NONE 0xFFFF  /* no triangle there: the mesh's end */
#define CUT 0xFFFE   /* one that this block's mesh leaves out (its cut) */
/* NAV_QREJ (frame-time pass 2026-11-09): tri_at rejects a cell's triangles by
 * their integer vertex box before the float barycentric test (the ENEMY_WALLS leash calls it twice per enemy move) */
#define NAV_Q 64.0f  /* export_enemies.py NAV_Q: 1/64 m vertex grid */

typedef struct {
    void *mem;
    unsigned bytes;  /* heap bytes (nav_load's copy); 0 for a mesh bound in place */
    int bound;       /* nav_bind: mem points into the block's enemies.bin in its lite set (not ours to free) */
    NavHdr h;
    const short (*v)[3];
    const NavTri *t;
    const unsigned short *start, *list;
} Nav;
static Nav navs[NAV_BLOCKS];
int nav_searches, nav_searches_total;

/* the mesh's bytes after its header, 0 when the header does not fit the chunk */
static unsigned body_bytes(const void *nav, unsigned size, NavHdr *h)
{
    if (!nav || size < sizeof(NavHdr))
        return 0;
    memcpy(h, nav, sizeof *h);
    unsigned vbytes = (h->verts * 6 + 3) & ~3u, tbytes = h->tris * sizeof(NavTri), gbytes = (h->gw * h->gh + 1) * 2,
             n = vbytes + tbytes + gbytes + h->list * 2;
    return h->tris && sizeof *h + n <= size ? n : 0;
}

static void set_tables(Nav *nv)
{
    unsigned vbytes = (nv->h.verts * 6 + 3) & ~3u, tbytes = nv->h.tris * sizeof(NavTri);
    const unsigned char *m = nv->mem;
    nv->v = (const short (*)[3])m;
    nv->t = (const NavTri *)(m + vbytes);
    nv->start = (const unsigned short *)(m + vbytes + tbytes);
    nv->list = nv->start + nv->h.gw * nv->h.gh + 1;
}

int nav_load(int block, const void *nav, unsigned size)
{
    NavHdr h;
    unsigned n;
    if (block < 0 || block >= NAV_BLOCKS || !(n = body_bytes(nav, size, &h)))
        return 0;
    nav_free(block);
    Nav *nv = &navs[block];
    nv->mem = malloc(n);
    if (!nv->mem)
        return 0;
    memcpy(nv->mem, (const unsigned char *)nav + sizeof h, n);
    nv->bytes = n;
    nv->h = h;
    set_tables(nv);
    return h.tris;
}

int nav_bind(int block, const void *nav, unsigned size)
{
    NavHdr h;
    if (block < 0 || block >= NAV_BLOCKS || !body_bytes(nav, size, &h) || ((unsigned)nav & 3))
        return 0;
    nav_free(block);
    Nav *nv = &navs[block];
    nv->mem = (void *)((const unsigned char *)nav + sizeof h);  /* (the 44-byte header after a 16-aligned chunk payload: 4-aligned) */
    nv->bound = 1;
    nv->h = h;
    set_tables(nv);
    return h.tris;
}

void nav_unbind(int block)
{
    if (block >= 0 && block < NAV_BLOCKS && navs[block].bound)
        memset(&navs[block], 0, sizeof navs[block]);
}

void nav_free(int block)
{
    if (block < 0 || block >= NAV_BLOCKS)
        return;
    if (!navs[block].bound)  /* (a bound mesh is its lite set's: nav_unbind) */
        free(navs[block].mem);
    memset(&navs[block], 0, sizeof navs[block]);
}

unsigned nav_bytes(void)
{
    unsigned n = 0;
    for (int i = 0; i < NAV_BLOCKS; i++)
        n += navs[i].bytes;
    return n;
}

static const Nav *nav_of(int block)
{
    return block >= 0 && block < NAV_BLOCKS && navs[block].mem ? &navs[block] : NULL;
}

static void vert(const Nav *nv, int i, float o[3])
{
    for (int c = 0; c < 3; c++)
        o[c] = nv->h.org[c] + nv->v[i][c] * (1.0f / NAV_Q);
}

static void centroid(const Nav *nv, int t, float o[3])
{
    float a[3], b[3], c[3];
    vert(nv, nv->t[t].v[0], a), vert(nv, nv->t[t].v[1], b), vert(nv, nv->t[t].v[2], c);
    for (int k = 0; k < 3; k++)
        o[k] = (a[k] + b[k] + c[k]) * (1.0f / 3);
}

/* Height of triangle t at (x, z) when (x, z) is inside it (1 mm margin) */
static int tri_height(const Nav *nv, int t, float x, float z, float *y)
{
    float a[3], b[3], c[3];
    vert(nv, nv->t[t].v[0], a), vert(nv, nv->t[t].v[1], b), vert(nv, nv->t[t].v[2], c);
    float d = (b[2] - c[2]) * (a[0] - c[0]) + (c[0] - b[0]) * (a[2] - c[2]);
    if (d > -1e-6f && d < 1e-6f)
        return 0;
    float l1 = ((b[2] - c[2]) * (x - c[0]) + (c[0] - b[0]) * (z - c[2])) / d;
    float l2 = ((c[2] - a[2]) * (x - c[0]) + (a[0] - c[0]) * (z - c[2])) / d;
    float l3 = 1 - l1 - l2;
    if (l1 < -1e-3f || l2 < -1e-3f || l3 < -1e-3f)
        return 0;
    *y = l1 * a[1] + l2 * b[1] + l3 * c[1];
    return 1;
}

/* Grid cell index of (x, z), -1 outside */
static int cell_of(const Nav *nv, float x, float z)
{
    int gx = (int)floorf((x - nv->h.x0) / nv->h.cell), gz = (int)floorf((z - nv->h.z0) / nv->h.cell);
    if (gx < 0 || gz < 0 || gx >= (int)nv->h.gw || gz >= (int)nv->h.gh)
        return -1;
    return gz * nv->h.gw + gx;
}

static int tri_at(const Nav *nv, const float p[3], float below, float above)
{
    int c = cell_of(nv, p[0], p[2]), best = -1;
    if (c < 0)
        return -1;
    float bd = 1e9f;
    /* the point and its height window on the vertex grid, a unit wider each side (tri_height's 1e-3
     * barycentric margin is ~1 mm on a 1 m triangle): a triangle with all three vertices to one side never holds it */
    const float q = NAV_Q;
    float fx = (p[0] - nv->h.org[0]) * q, fz = (p[2] - nv->h.org[2]) * q;
    float fy0 = (p[1] - below - nv->h.org[1]) * q, fy1 = (p[1] + above - nv->h.org[1]) * q;
    int qx0 = (int)floorf(fx) - 1, qx1 = (int)ceilf(fx) + 1, qz0 = (int)floorf(fz) - 1, qz1 = (int)ceilf(fz) + 1;
    int qy0 = (int)floorf(fy0) - 1, qy1 = (int)ceilf(fy1) + 1;
    for (unsigned k = nv->start[c]; k < nv->start[c + 1]; k++) {
        int t = nv->list[k];
        float y;
        const short *a = nv->v[nv->t[t].v[0]], *b = nv->v[nv->t[t].v[1]], *e = nv->v[nv->t[t].v[2]];
        if ((a[0] < qx0 && b[0] < qx0 && e[0] < qx0) || (a[0] > qx1 && b[0] > qx1 && e[0] > qx1) ||
            (a[2] < qz0 && b[2] < qz0 && e[2] < qz0) || (a[2] > qz1 && b[2] > qz1 && e[2] > qz1) ||
            (a[1] < qy0 && b[1] < qy0 && e[1] < qy0) || (a[1] > qy1 && b[1] > qy1 && e[1] > qy1))
            continue;
        if (!tri_height(nv, t, p[0], p[2], &y) || y < p[1] - below || y > p[1] + above)
            continue;
        float d = fabsf(y - p[1]);
        if (d < bd)
            bd = d, best = t;
    }
    return best;
}

int nav_tri_at(int block, const float p[3])
{
    const Nav *nv = nav_of(block);
    return nv ? tri_at(nv, p, 1.0f, 2.0f) : -1;
}

int nav_here(int hint, const float p[3])
{
    if (nav_tri_at(hint, p) >= 0)
        return hint;
    for (int b = 0; b < NAV_BLOCKS; b++)
        if (b != hint && nav_tri_at(b, p) >= 0)
            return b;
    return -1;
}

/* A goal off the mesh (the player on a ledge, mid-jump, on an object): the triangle whose centroid is nearest in its
 * grid cell and the 8 around it, within 3 m of height */
static int tri_near(const Nav *nv, const float p[3])
{
    int t = tri_at(nv, p, 3.0f, 3.0f);
    if (t >= 0)
        return t;
    float bd = 1e9f;
    for (int dz = -1; dz <= 1; dz++)
        for (int dx = -1; dx <= 1; dx++) {
            int c = cell_of(nv, p[0] + dx * nv->h.cell, p[2] + dz * nv->h.cell);
            if (c < 0)
                continue;
            for (unsigned k = nv->start[c]; k < nv->start[c + 1]; k++) {
                float m[3];
                centroid(nv, nv->list[k], m);
                if (fabsf(m[1] - p[1]) > 3.0f)
                    continue;
                float d = (m[0] - p[0]) * (m[0] - p[0]) + (m[2] - p[2]) * (m[2] - p[2]);
                if (d < bd)
                    bd = d, t = nv->list[k];
            }
        }
    return t;
}

/* A triangle of a block's mesh. Each world block has its own mesh, cut at its border with the triangles that lie across it in
 * both: a way goes on in the next block's */
typedef struct { short b; unsigned short t; } Tri;

#define CROSS 0.05f  /* m past a border's edge where the next block's mesh is looked for (its vertices' grid is another) */

/* The triangle over edge e of t, .t NONE at the mesh's end */
static Tri beside(Tri t, int e)
{
    const Nav *nv = &navs[t.b];
    const NavTri *q = &nv->t[t.t];
    if (q->nbr[e] != CUT)
        return (Tri){t.b, q->nbr[e]};
    float a[3], b[3], c[3];
    vert(nv, q->v[e], a), vert(nv, q->v[(e + 1) % 3], b), vert(nv, q->v[(e + 2) % 3], c);
    float nx = b[2] - a[2], nz = a[0] - b[0], l = sqrtf(nx * nx + nz * nz);
    if (l < 1e-4f)
        return (Tri){0, NONE};
    l = (nx * (c[0] - a[0]) + nz * (c[2] - a[2]) > 0 ? -CROSS : CROSS) / l;
    const float p[3] = {(a[0] + b[0]) / 2 + nx * l, (a[1] + b[1]) / 2, (a[2] + b[2]) / 2 + nz * l};
    for (int k = 0; k < NAV_BLOCKS; k++) {
        if (k == t.b || !navs[k].mem)
            continue;
        const int n = tri_at(&navs[k], p, 0.5f, 0.5f);
        if (n >= 0)
            return (Tri){k, n};
    }
    return (Tri){0, NONE};
}

static void middle(Tri t, float o[3]) { centroid(&navs[t.b], t.t, o); }
static int same(Tri a, Tri b) { return a.t == b.t && a.b == b.b; }

/* ---- A* over triangles (node position: the centroid), bounded ---- */

#define SEARCH_MAX 384   /* nodes per search (~20 % of a block's triangles); beyond, the closest one found is used */
#define HASH 2048        /* tri -> node slot, open addressing (power of two, > 2 * SEARCH_MAX) */
typedef struct { Tri tri; float g, f; short parent; unsigned char closed; } Node;
static Node node[SEARCH_MAX];
static struct { float f; short i; } heap[SEARCH_MAX * 2];  /* (a node whose way got shorter goes in again) */
static short hval[HASH];
static int nnodes, nheap;

static int slot_of(Tri tri, int add)
{
    unsigned h = ((tri.t + tri.b * 40503u) * 2654435761u) >> 21 & (HASH - 1);
    while (hval[h] >= 0) {
        if (same(node[hval[h]].tri, tri))
            return hval[h];
        h = (h + 1) & (HASH - 1);
    }
    if (!add || nnodes >= SEARCH_MAX)
        return -1;
    hval[h] = nnodes;
    node[nnodes].tri = tri, node[nnodes].closed = 0;
    return nnodes++;
}

static void heap_push(int n)
{
    if (nheap >= SEARCH_MAX * 2)
        return;
    int i = nheap++;
    for (; i > 0 && heap[(i - 1) >> 1].f > node[n].f; i = (i - 1) >> 1)
        heap[i] = heap[(i - 1) >> 1];
    heap[i].f = node[n].f, heap[i].i = n;
}

static int heap_pop(void)
{
    const int top = heap[0].i, n = heap[--nheap].i;
    const float f = heap[nheap].f;
    int i = 0;
    for (int l; (l = 2 * i + 1) < nheap; i = l) {
        if (l + 1 < nheap && heap[l + 1].f < heap[l].f)
            l++;
        if (heap[l].f >= f)
            break;
        heap[i] = heap[l];
    }
    heap[i].f = f, heap[i].i = n;
    return top;
}

/* Node slot of the goal (or of the closest node to it when the search ran out / the goal is not connected). As DSR's (READ:
 * FUN_1405E43E0 over the mesh's FUN_140608F10 / FUN_140609030): a step costs the way between the two centroids, the estimate to
 * the goal's centroid counts twice, a node that is done opens again when a shorter way reaches it */
static int astar(Tri s, Tri g)
{
    memset(hval, 0xFF, sizeof hval);
    nnodes = nheap = 0;
    int si = slot_of(s, 1), best = si;
    float c[3], to[3], bh;
    middle(s, c), middle(g, to);
    node[si].parent = -1, node[si].g = 0, node[si].f = bh = 2 * dist3(c, to);
    heap_push(si);
    while (nheap) {
        int i = heap_pop();
        if (node[i].closed)
            continue;
        node[i].closed = 1;
        const Tri t = node[i].tri;
        if (same(t, g))
            return i;
        float ct[3];
        middle(t, ct);
        float h = node[i].f - node[i].g;
        if (h < bh)
            bh = h, best = i;
        for (int e = 0; e < 3; e++) {
            const Tri n = beside(t, e);
            if (n.t == NONE)
                continue;
            int j = slot_of(n, 0);
            float cn[3];
            middle(n, cn);
            float gn = node[i].g + dist3(ct, cn);
            if (j >= 0 && node[j].g <= gn)
                continue;
            if (j < 0 && (j = slot_of(n, 1)) < 0)
                return best;  /* out of nodes */
            node[j].parent = i, node[j].g = gn, node[j].f = gn + 2 * dist3(cn, to), node[j].closed = 0;
            heap_push(j);
        }
    }
    return best;
}

/* ---- the way along the triangles found: towards their centroids, as far ahead as a straight walk over the mesh goes ---- */

#define WALK_MAX 100  /* triangles one straight walk crosses at most */
#define SKIP_MAX 30   /* way points passed over at once at most */
#define REACH 2.0f    /* of its radius: a character this near across has reached a way point, its height up or down (LIVE: the path
                       * controller's own numbers: the giant rat 3.8 m and 4.0, the dog 1.0 and 1.21) */

/* From p in triangle t straight to the centroid of triangle g, over shared edges (READ: FUN_1406074C0; `not`: the triangle it
 * may not go back into, NONE: any). No margin from the mesh's border */
static int walk_straight(const float p[3], Tri not, Tri t, Tri g)
{
    float to[3];
    middle(g, to);
    const float dx = to[0] - p[0], dz = to[2] - p[2];
    for (int k = 0; k < WALK_MAX; k++) {
        if (same(t, g))
            return 1;
        const Nav *nv = &navs[t.b];
        float v[3][3], side[3];
        for (int i = 0; i < 3; i++) {
            vert(nv, nv->t[t.t].v[i], v[i]);
            side[i] = dx * (v[i][2] - p[2]) - dz * (v[i][0] - p[0]);
        }
        Tri next = {0, NONE};
        for (int i = 0; i < 3 && next.t == NONE; i++) {
            const int j = (i + 1) % 3;
            if (side[i] * side[j] > 0)
                continue;
            const float ex = v[i][0] - v[j][0], ez = v[i][2] - v[j][2];  /* p and the goal on the edge's two sides */
            const float a = (p[0] - v[j][0]) * ez - (p[2] - v[j][2]) * ex, b = (to[0] - v[j][0]) * ez - (to[2] - v[j][2]) * ex;
            if (a * b > 0)
                continue;
            const Tri n = beside(t, i);
            if (!same(n, not))
                next = n;
        }
        if (next.t == NONE)
            return 0;
        not = t, t = next;
    }
    return 0;
}

static Tri way_tri(const NavWay *w, int i) { return (Tri){w->blk[i], w->tri[i]}; }

/* Pass over the way points it can walk straight past (READ: FUN_1405EBCC0); one left is the goal's own triangle: gone too */
static void way_skip(NavWay *w, const float p[3])
{
    const Tri none = {0, NONE}, first = w->n > 1 ? way_tri(w, w->n - 1) : none;
    Tri not = none;
    for (int i = 0; i < SKIP_MAX && w->n > 1; i++) {
        const Tri t = way_tri(w, w->n - 1), u = way_tri(w, w->n - 2);
        if (!walk_straight(p, not, t, u) || !walk_straight(p, none, first, u))
            break;
        not = t, w->n--;
    }
    if (w->n == 1 && !w->more)
        w->n = 0;
}

/* The triangle a way to p ends in: under it in the block where the way starts, else in any, else one close by */
static Tri goal_tri(int block, const float p[3])
{
    for (int pass = 0; pass < 2; pass++)
        for (int k = -1; k < NAV_BLOCKS; k++) {
            const int b = k < 0 ? block : k;
            const Nav *nv = k == block ? NULL : nav_of(b);
            const int t = !nv ? -1 : pass ? tri_near(nv, p) : tri_at(nv, p, 3.0f, 3.0f);
            if (t >= 0)
                return (Tri){b, t};
        }
    return (Tri){0, NONE};
}

int nav_plan(int block, const float from[3], const float to[3], NavWay *w)
{
    const Nav *nv = nav_of(block);
    memset(w, 0, sizeof *w);
    memcpy(w->end, to, 12);
    if (!nv)
        return 0;
    const Tri s = {block, tri_at(nv, from, 1.0f, 2.0f)};
    if (s.t == NONE)
        return 0;
    const Tri g = goal_tri(block, to);
    if (same(g, s) || g.t == NONE)
        return 2;
    nav_searches++, nav_searches_total++;
    const int last = astar(s, g), got = same(node[last].tri, g);
    if (!got)
        middle(node[last].tri, w->end);  /* unreachable: as close as the mesh allows */
    int n = 0;
    for (int j = last; j >= 0; j = node[j].parent)
        n++;
    /* the goal first, the start last, as DSR's; of a longer way the part nearest the start */
    w->more = n > NAV_WAY;
    for (int j = last, k = n; j >= 0; j = node[j].parent)
        if (--k < NAV_WAY)
            w->blk[w->n] = node[j].tri.b, w->tri[w->n++] = node[j].tri.t;
    way_skip(w, from);
    return got ? 2 : 1;
}

int nav_reached(const float p[3], const float at[3], float radius, float height)
{
    const float dx = at[0] - p[0], dz = at[2] - p[2], r = radius * REACH;
    return dx * dx + dz * dz < r * r && at[1] >= p[1] - height && at[1] <= p[1] + height;
}

int nav_follow(const float p[3], float radius, float height, NavWay *w, float out[3])
{
    memcpy(out, w->end, 12);
    for (int i = 0; i < w->n; i++)
        if (!navs[w->blk[i]].mem)  /* (a block gone from memory takes the way with it) */
            w->n = 0, w->more = 1;
    if (w->n <= 0)
        return 0;
    middle(way_tri(w, w->n - 1), out);
    if (nav_reached(p, out, radius, height)) {
        w->n--;
        way_skip(w, p);
    }
    return 1;
}
