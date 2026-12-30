/* DSR menu screens (drb.h; scr_*.bin format at the top of tools/export_screens.py) */
#include <dmaKit.h>
#include <kernel.h>
#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "drb.h"
#include "g2d.h"
#include "hud.h"
#include "items.h"
#include "mapstream.h"
#include "pack.h"
#include "render.h"
#include "texcache.h"
#include "chunk.h"

#define DRB_Z 0xFFFF
/* the icon sheet: a 256 x 256 PSMT4 texture, cell k (items.h) at (k % 8, k / 8) x 32; its 16 colours in a block each */
#define SHEET_W 256
#define SHEET_COLS (SHEET_W / ITEM_ICON)
#define SHEET_BYTES (SHEET_W * SHEET_W / 2)

/* scr_<name>.bin: a chunk file 'SCRN' (tools/export_screens.py), kept and read in place */
typedef struct {
    u32 nodes, roots, strings, sprites, grads;  /* grads: GouraudRect corners, 16 B each (hud_gradient order) */
    u16 aw, ah;                                 /* its own texture, 0 none */
} ScrHeader;  /* SHDR v2 */
typedef struct { u16 u, v, w, h, tex, pad; } ScrSprite;  /* SPRT v2: 1/16 texels; tex 0 its group's first screen's, 1 the shared art */

DrbStats drb_stats;

static float ui_pos[3];

/* The files, in groups that open on their first screen: the Start menu's on the bar, the bonfire's on its list, the item
 * get dialog, the gesture bar, the title's on the title. A first screen has the small texture; the art the others share and their layouts are
 * read behind it, so that a choice on it shows at once, and given back when the menu closes. The bar's file and the
 * gesture bar's are read once and kept (36 and 76 KB: they show in the frame of the press), the list's while a bonfire
 * is in reach (drb_near). */
enum { S_BAR, S_ART, S_INV, S_EQUIP, S_STATUS, S_SYSTEM, S_LIST, S_ARTB, S_LEVEL, S_FORGE, S_REPAIR, S_BOX, S_DIALOG,
       S_GESTURE, S_TITLE, S_ARTT, S_LOAD, S_CHARA, S_FACE, S_N };
static const char *const s_name[S_N] = {"R00", "art", "I01", "I02", "R02", "I06", "F04", "artb", "C01", "S02", "S01",
                                        "C07", "F25", "F15", "T00", "artt", "T01", "T02", "T03"};
#define FIRST(k) ((k) < S_LIST ? S_BAR : (k) < S_DIALOG ? S_LIST : (k) < S_TITLE ? (k) : S_TITLE)
#define IS_ART(k) ((k) == S_ART || (k) == S_ARTB || (k) == S_ARTT)
#define KEPT(k) ((k) == S_BAR || (k) == S_GESTURE)
static int near_;         /* drb_near */
typedef struct {
    int st;               /* 0 not here, 1 loading, 2 here, -1 failed */
    unsigned char *file;
    unsigned alloc, size;
    s8 *aux;              /* vis, pair, vleft, vstamp */
    unsigned aux_bytes;
    int npair;
} Scr;
static Scr scr[S_N];
static PackJob job;
static int loading = -1;  /* the file job is reading */
static int cur = -1;      /* the open screen */
static int state;         /* of it: 0 closed, 1 not all here yet, 3 ready, -1 failed */

/* The open screen's tables */
static const ScrHeader *hdr;
static const DrbNode *nodes;
static const u32 *roots;
static const ScrSprite *sprites;
static const DrbHelp *helps;
static int nhelp;
static const unsigned char *strs, *grads;  /* STRS (u32 offsets into itself, then the strings), GRAD */
static s8 *vis;            /* per node: 1 shown, 0 hidden, -1 default */
static s16 *pair, *vleft;  /* value candidates (npair: right-aligned texts); per node: last drawn left edge */
static int npair;
static u8 *vstamp;         /* frame (low byte) that value was last drawn */
/* cursors moved onto their targets: drawn in the DRB's own order (under the texts after them) */
#define MAX_PLACE 8
static struct { int node; float tx, ty, ax, ay, kx, ky; } place[MAX_PLACE];  /* template origin -> target box */
static int nplace;

/* VRAM lent by the map, from its end down: the first screen's texture, both textures' colours, the icon sheet
 * and its colours, the shared art. A first screen borrows only those two (the whole world shows around it); another
 * borrows down to what it needs and the menu keeps that until it closes. */
#define TEX0_BYTES (32 * 1024)
#define ART_BYTES (224 * 1024)
#define V_BAR (TEX0_BYTES + 8 * 1024)
#define V_ICONS (V_BAR + SHEET_BYTES + ITEM_CELLS * 256)
/* the gesture bar's and the title's own texture, higher, lie below the icons instead (tools/export_screens.py FIRST_H) */
#define BIG_BYTES(first) ((first) == S_GESTURE ? 64 * 1024 : (first) == S_TITLE ? 128 * 1024 : 0)
static int lent;           /* bytes borrowed */
static GSTEXTURE tex[2];   /* the first screen's, the shared art; Vram 0: not uploaded */

static GSTEXTURE sheet_t;
static u32 clut_vram;
static unsigned sheet_gen[ITEM_CELLS];  /* the card each cell of the sheet holds (item_cell_card), 0 none */
static unsigned frame, asked;  /* asked: when the open screen was */

static unsigned fnv(const char *s, int n)  /* FNV-1a */
{
    unsigned h = 0x811C9DC5u;
    for (int i = 0; i < n && s[i]; i++)
        h = (h ^ (unsigned char)s[i]) * 0x01000193u;
    return h;
}

unsigned drb_hash(const char *name) { return fnv(name, 64); }

void ui_set_pos(const float pos[3]) { memcpy(ui_pos, pos, sizeof ui_pos); }

void *ui_alloc(unsigned n)
{
    void *p = mapstream_ready() ? mapstream_alloc(n, ui_pos) : NULL;
    if (!p)
        p = memalign(128, n);
    if (p)
        drb_stats.ram_kb += (n + 1023) >> 10;
    else
        printf("drb: OUT OF RAM for %u B\n", n);
    return p;
}

void ui_free(void *p, unsigned n)
{
    if (!p)
        return;
    drb_stats.ram_kb -= (n + 1023) >> 10;
    if (mapstream_owns(p))
        mapstream_free(p, n);
    else
        free(p);
}

static void *job_get(unsigned n)
{
    void *p = KEPT(loading) ? memalign(128, n) : ui_alloc(n);  /* (kept: not from the map's arena) */
    if (p)
        scr[loading].alloc = n;
    return p;
}

static void job_put(void *p, unsigned n)
{
    if (KEPT(loading))
        free(p);
    else
        ui_free(p, n);
}

static void file_free(int k)
{
    if (k == loading) {
        pack_job_cancel(&job);
        loading = -1;
    }
    if (scr[k].file)
        ui_free(scr[k].file, scr[k].alloc);
    if (scr[k].aux)
        ui_free(scr[k].aux, scr[k].aux_bytes);
    scr[k] = (Scr){0};
}

/* the open screen's tables, everything on it back at its default */
static void tables(int k)
{
    ChunkFile f;
    unsigned nn, nr, ns, nsp, ng, nh;
    hdr = 0;
    const ScrHeader *h = chunk_open(&f, scr[k].file, scr[k].size, CHUNK_ID('S', 'C', 'R', 'N'), s_name[k]) ?
                         chunk_get(&f, CHUNK_ID('S', 'H', 'D', 'R'), 2, NULL) : NULL;
    if (!h)
        return;
    nodes = chunk_get(&f, CHUNK_ID('N', 'O', 'D', 'E'), 1, &nn);
    roots = chunk_get(&f, CHUNK_ID('R', 'O', 'O', 'T'), 1, &nr);
    strs = chunk_get(&f, CHUNK_ID('S', 'T', 'R', 'S'), 1, &ns);
    sprites = chunk_get(&f, CHUNK_ID('S', 'P', 'R', 'T'), 2, &nsp);
    grads = chunk_get(&f, CHUNK_ID('G', 'R', 'A', 'D'), 1, &ng);
    helps = chunk_get(&f, CHUNK_ID('H', 'E', 'L', 'P'), 1, &nh);
    nhelp = nh / sizeof *helps;
    if (!nodes || !roots || !strs || !sprites || !grads || !helps || nn != h->nodes * sizeof(DrbNode) || nr != 4 * h->roots ||
        ns < 4 * h->strings || nsp != h->sprites * sizeof(ScrSprite) || ng != 16 * h->grads)
        return;
    vis = scr[k].aux;
    pair = (s16 *)(vis + ((h->nodes + 1) & ~1)), vleft = pair + h->nodes, vstamp = (u8 *)(vleft + h->nodes);
    npair = scr[k].npair;
    memset(vis, -1, h->nodes);
    nplace = 0;
    hdr = h;
}

/* the next file to read: what the open screen waits for, then what the others will need; -1 none */
static int file_next(void)
{
    if (cur >= 0) {
        const int g = FIRST(cur);
        if (!scr[cur].st)
            return cur;
        for (int k = g; k < S_N && FIRST(k) == g; k++)
            if (!scr[k].st && !(IS_ART(k) && tex[1].Vram))
                return k;
        return -1;
    }
    return !scr[S_BAR].st ? S_BAR : !scr[S_GESTURE].st ? S_GESTURE : near_ && !scr[S_LIST].st ? S_LIST : -1;
}

static void files_step(void)
{
    if (loading < 0) {
        static char entry[16];  /* the job keeps the name pointer */
        const int k = file_next();
        if (k < 0)
            return;
        snprintf(entry, sizeof entry, "scr_%s.bin", s_name[k]);
        loading = k;
        scr[k].st = 1;
        pack_job_start(&job, PACK_ROOT "menu.pak", entry, job_get, job_put);
    }
    Scr *f = &scr[loading];
    if (state == 1)  /* waited for: before the map's reads (the ones behind the bar are not) */
        pack_job_first(&job);
    const int r = pack_job_step(&job);
    if (!r)
        return;
    const int k = loading;
    loading = -1;
    if (r > 0) {
        f->file = job.out, f->size = job.raw, f->st = 2;
        if (IS_ART(k))
            return;
        ChunkFile c;
        const ScrHeader *h = chunk_open(&c, f->file, f->size, CHUNK_ID('S', 'C', 'R', 'N'), s_name[k]) ?
                             chunk_get(&c, CHUNK_ID('S', 'H', 'D', 'R'), 2, NULL) : NULL;
        f->aux_bytes = h ? h->nodes * 6 + 2 : 0;
        f->aux = !h ? NULL : KEPT(k) ? memalign(64, f->aux_bytes) : ui_alloc(f->aux_bytes);
        if (f->aux)
            return;
        file_free(k);
    }
    f->st = -1;
    printf("TEST error: drb: scr_%s.bin failed to load\n", s_name[k]);
}

void drb_open(const char *name)
{
    int k = S_N - 1;
    while (k > 0 && strcmp(s_name[k], name))
        k--;
    if (strcmp(s_name[k], name))
        printf("TEST error: drb: no screen %s\n", name);
    if (cur >= 0 && FIRST(k) != FIRST(cur))
        drb_close();
    cur = k, state = 1, hdr = 0;
    asked = frame + 1;
    drb_step();  /* shown this frame when all of it is here */
}

void drb_close(void)
{
    if (drb_stats.icon_misses)
        printf("drb: closed; icons not there when drawn: %d (one a frame each)\n", drb_stats.icon_misses);
    drb_stats.icon_misses = 0;
    for (int k = 0; k < S_N; k++)
        if (!KEPT(k) && !(k == S_LIST && near_))
            file_free(k);
    tc_unpin();
    lent = 0, tex[0].Vram = tex[1].Vram = 0;
    drb_stats.vram_kb = 0;
    nplace = 0, hdr = 0;
    cur = -1, state = 0;
}

void drb_near(int on)
{
    near_ = on;
    if (!on && scr[S_LIST].st && (cur < 0 || FIRST(cur) != S_LIST))
        file_free(S_LIST);
}

int drb_ready(void) { return state == 3; }
const char *drb_screen(void) { return cur >= 0 ? s_name[cur] : ""; }

static int fail(const char *why)
{
    printf("drb: %s: %s\n", s_name[cur], why);
    const int k = cur;
    drb_close();
    cur = k, state = -1;
    return -1;
}

/* Atlas / icon sheet / CLUT upload on PATH3 from a fixed 11-qword chain: header (BITBLTBUF .. TRXDIR), IMAGE by REF
 * straight from mem, TEXFLUSH; waits on D2_CHCR STR before and after. Not gsKit_texture_send: it builds its chain in a
 * memalign block sized like the image (257 KB for a 512x512 T8 atlas) and frees it. With it the first icon sheet send
 * of I01 left PATH3 inside a packet (GIF_STAT APATH 3, OPH 1; D2 stopped on its END tag with MADR = TADR + 16, QWC 0)
 * and the map's next PATH2 DIRECT waited forever in vu1.c room(), every run at the same frame; waiting for the GIF
 * before the send, a page-aligned sheet or other sheet contents did not change it (PCSX2, 2026-11-03).
 * At most 32767 qw. */
static u64 up_chain[22] __attribute__((aligned(64)));
static void tex_send(const void *mem, int x, int y, int w, int h, u32 vram, int psm, int tbw)
{
    int qw = (psm == GS_PSM_T4 ? w * h / 2 : psm == GS_PSM_T8 ? w * h : psm == GS_PSM_CT16 ? w * h * 2 : w * h * 4) / 16;
    u64 *p = up_chain;
    while (*(volatile u32 *)0x1000A000 & 0x100)  /* D2_CHCR STR: the GIF channel is still sending */
        ;
    p[0] = DMA_TAG(6, 0, DMA_CNT, 0, 0, 0);
    p[1] = 0;
    p[2] = GIF_TAG(4, 0, 0, 0, GSKIT_GIF_FLG_PACKED, 1);
    p[3] = GIF_AD;
    p[4] = gs_blt_to(vram / 256, tbw, psm);
    p[5] = GSR_BITBLTBUF;
    p[6] = gs_trxpos(x, y);
    p[7] = GSR_TRXPOS;
    p[8] = gs_trxreg(w, h);
    p[9] = GSR_TRXREG;
    p[10] = GS_TRXDIR_HOST;
    p[11] = GSR_TRXDIR;
    p[12] = GIF_TAG(qw, 0, 0, 0, GSKIT_GIF_FLG_IMAGE, 0);
    p[13] = 0;
    p[14] = DMA_TAG(qw, 0, DMA_REF, 0, (u32)mem, 0);
    p[15] = 0;
    p[16] = DMA_TAG(2, 0, DMA_END, 0, 0, 0);
    p[17] = 0;
    p[18] = GIF_TAG(1, 1, 0, 0, GSKIT_GIF_FLG_PACKED, 1);
    p[19] = GIF_AD;
    p[20] = 0;
    p[21] = GSR_TEXFLUSH;
    SyncDCache((void *)mem, (char *)mem + qw * 16 - 1);
    SyncDCache(up_chain, (char *)up_chain + sizeof up_chain - 1);
    *(volatile u32 *)0x1000A020 = 0;                         /* D2_QWC */
    *(volatile u32 *)0x1000A030 = (u32)up_chain & 0x0FFFFFFF;  /* D2_TADR */
    *(volatile u32 *)0x1000A000 = 0x105;                     /* D2_CHCR: from memory, chain mode, STR */
    while (*(volatile u32 *)0x1000A000 & 0x100)
        ;
}

void drb_tex_send(const void *mem, int w, int h, u32 vram, int psm, int tbw) { tex_send(mem, 0, 0, w, h, vram, psm, tbw); }

void drb_icon_send(const ItemCard *c, u32 vram, int tbw, int x, int y, u32 clut)
{
    tex_send(c->pix, x, y, ITEM_ICON, ITEM_ICON, vram, GS_PSM_T4, tbw);
    tex_send(c->clut, 0, 0, 8, 2, clut, GS_PSM_CT16, 1);
}

/* A label's box often runs under the value printed at its right (DSR's narrower font fits, the port's HUD font does
 * not): a left-aligned text is squeezed only as far as needed to end before any right-aligned text drawn on its
 * line this frame or the last (text_box). Here: the list of those candidates. */
static void pair_labels(void)
{
    int n = hdr->nodes;
    if (npair)
        return;  /* (as found when this screen was first shown) */
    for (int j = 0; j < n; j++) {
        const DrbNode *v = &nodes[j];
        if (v->type == DRB_TEXT && (v->align & DRB_RIGHT) && !(v->flags & 1))
            pair[npair++] = j;
        vleft[j] = v->x1, vstamp[j] = frame - 9;
    }
    scr[cur].npair = npair;
}

/* room for left-aligned text node k: up to the nearest value drawn on its line, else its own box (-1) */
static float label_room(int k)
{
    const DrbNode *l = &nodes[k];
    float best = -1;
    for (int c = 0; c < npair; c++) {
        int j = pair[c];
        const DrbNode *v = &nodes[j];
        if ((u8)(frame - vstamp[j]) > 1 || vleft[j] <= l->x0 || vleft[j] >= l->x1)
            continue;
        int ov = (l->y1 < v->y1 ? l->y1 : v->y1) - (l->y0 > v->y0 ? l->y0 : v->y0);
        float room = vleft[j] - 4 - l->x0;
        if (2 * ov > l->y1 - l->y0 && (best < 0 || room < best))
            best = room;
    }
    return best;
}

/* a 512-wide PSMT8 texture of a file to VRAM, its colours to clut */
static int tex_up(int t, int k, unsigned id, u32 vram, int most, u32 clut)
{
    ChunkFile f;
    unsigned ncl, npx;
    if (!chunk_open(&f, scr[k].file, scr[k].size, id, s_name[k]))
        return 0;
    const u16 *wh = IS_ART(k) ? chunk_get(&f, CHUNK_ID('A', 'H', 'D', 'R'), 1, NULL) : &hdr->aw;
    const unsigned char *cl = chunk_get(&f, CHUNK_ID('C', 'L', 'U', 'T'), 1, &ncl);
    const unsigned char *px = chunk_get(&f, CHUNK_ID('P', 'I', 'X', 'L'), 1, &npx);
    if (!wh || !cl || !px || ncl < 1024 || npx < (unsigned)wh[0] * wh[1] || wh[0] * wh[1] > most)
        return 0;
    memset(&tex[t], 0, sizeof tex[t]);
    tex[t].Width = wh[0], tex[t].Height = wh[1], tex[t].TBW = wh[0] / 64;
    tex[t].PSM = GS_PSM_T8, tex[t].ClutPSM = GS_PSM_CT32, tex[t].ClutStorageMode = GS_CLUT_STORAGE_CSM1;
    tex[t].Filter = GS_FILTER_LINEAR;
    tex[t].Vram = vram, tex[t].VramClut = clut;
    drb_tex_send(px, wh[0], wh[1], vram, GS_PSM_T8, tex[t].TBW);
    drb_tex_send(cl, 16, 16, clut, GS_PSM_CT32, 1);
    return 1;
}

/* What the open screen draws with, once its files are here: VRAM from the map, the textures, its tables. 1 ready */
static int screen_setup(void)
{
    const int base_k = FIRST(cur), art = cur == base_k ? 0 : base_k + 1;  /* the files of texture 0 and 1 */
    if (scr[cur].st < 0 || scr[base_k].st < 0 || (art && scr[art].st < 0))
        return fail("load failed");
    if (scr[cur].st != 2 || scr[base_k].st != 2 || (art && !tex[1].Vram && scr[art].st != 2))
        return 0;
    const int big = BIG_BYTES(base_k), own = big ? V_ICONS + big : TEX0_BYTES;  /* own: from the end to texture 0 */
    const int need = art ? V_ICONS + big + ART_BYTES : big || cur == S_DIALOG ? V_ICONS + big : V_BAR;
    if (need > lent) {
        const u32 base = tc_pin_more(need);
        if (!base)
            return 0;  /* next frame */
        const u32 end = base + need;
        if (lent < V_ICONS && need >= V_ICONS) {
            memset(&sheet_t, 0, sizeof sheet_t);
            sheet_t.Width = sheet_t.Height = SHEET_W;
            sheet_t.PSM = GS_PSM_T4, sheet_t.ClutPSM = GS_PSM_CT16, sheet_t.ClutStorageMode = GS_CLUT_STORAGE_CSM1;
            sheet_t.Filter = GS_FILTER_LINEAR, sheet_t.TBW = SHEET_W / 64;
            sheet_t.Vram = end - V_ICONS;
            clut_vram = sheet_t.Vram + SHEET_BYTES;
            memset(sheet_gen, 0, sizeof sheet_gen);
        }
        tables(base_k);
        if (!tex[0].Vram && (!hdr || !tex_up(0, base_k, CHUNK_ID('S', 'C', 'R', 'N'), end - own, big ? big : TEX0_BYTES,
                                             end - V_BAR)))
            return fail("bad screen file");
        if (art) {
            if (!tex_up(1, art, CHUNK_ID('S', 'A', 'R', 'T'), end - need, ART_BYTES, end - V_BAR + 1024))
                return fail("bad art file");
            file_free(art);  /* in VRAM until the menu closes */
        }
        lent = need;
        drb_stats.vram_kb = lent >> 10;
    }
    tables(cur);
    if (!hdr)
        return fail("bad screen file");
    pair_labels();
    printf("drb: %s open after %u frames: %u nodes, %u sprites, VRAM %d KB lent, RAM %d KB\n", s_name[cur],
           frame - asked, (unsigned)hdr->nodes, (unsigned)hdr->sprites, drb_stats.vram_kb, drb_stats.ram_kb);
    return 1;
}

/* the cards that arrived since the last frame (all of them for a screen just opened) into the sheet */
static void icons_step(void)
{
    for (int k = 0; lent >= V_ICONS && k < ITEM_CELLS; k++) {
        unsigned gen;
        const ItemCard *c = item_cell_card(k, &gen);
        if (!c || sheet_gen[k] == gen)
            continue;
        drb_icon_send(c, sheet_t.Vram, sheet_t.TBW, k % SHEET_COLS * ITEM_ICON, k / SHEET_COLS * ITEM_ICON, clut_vram + k * 256);
        sheet_gen[k] = gen;
    }
}

int drb_step(void)
{
    frame++;
    files_step();
    if (state == 1) {
        const int r = screen_setup();
        if (r)
            state = r > 0 ? 3 : -1;
    }
    if (state == 3)
        icons_step();
    return state == 3 ? 1 : state < 0 ? -1 : 0;
}

const DrbNode *drb_node(int i) { return state == 3 && i >= 0 && i < (int)hdr->nodes ? &nodes[i] : 0; }

const char *drb_string(int s)
{
    if (state != 3 || s < 0 || s >= (int)hdr->strings)
        return "";
    return (const char *)(strs + ((const u32 *)strs)[s]);
}

int drb_help(const char *dialog, const DrbHelp **rows)
{
    if (state != 3)
        return 0;
    const unsigned h = fnv(dialog, 64);
    for (int d = 0, n = 0; d < (int)hdr->nodes; d++) {
        if (nodes[d].hash != h)
            continue;
        for (int k = 0; k < nhelp; k++)
            if (helps[k].node > d && helps[k].node < nodes[d].end && !n++)
                *rows = &helps[k];
        if (n)
            return n;  /* (the icon bar has a dialog called I02-03 as well) */
    }
    return 0;
}

int drb_child(int parent, const char *name)
{
    if (state != 3 || parent < 0)
        return -1;
    unsigned h = fnv(name, 64);
    for (int k = parent + 1; k < nodes[parent].end; k++)
        if (nodes[k].hash == h)
            return k;
    return -1;
}

int drb_find(int root, const char *path)
{
    if (state != 3)
        return -1;
    int cur = root;
    while (*path) {
        const char *e = strchr(path, '/');
        int n = e ? e - path : (int)strlen(path);
        unsigned h = fnv(path, n);
        int found = -1;
        if (cur < 0) {
            for (unsigned r = 0; r < hdr->roots && found < 0; r++)
                if (nodes[roots[r]].hash == h)
                    found = roots[r];
        } else
            for (int k = cur + 1; k < nodes[cur].end && found < 0; k = nodes[k].end)
                if (nodes[k].hash == h)
                    found = k;
        if (found < 0)
            return -1;
        cur = found;
        path += n + (e != 0);
    }
    return cur;
}

void drb_show(int node, int on)
{
    if (state == 3 && node >= 0 && node < (int)hdr->nodes)
        vis[node] = on;
}

static u64 rgba(int r, int g, int b, int a) { return GS_SETREG_RGBAQ(r, g, b, a, 0); }

static void sprite(const DrbNode *n, float x0, float y0, float x1, float y1, int a)
{
    int s = n->spr;
    if (s < 0 || s >= (int)hdr->sprites)
        return;
    const ScrSprite *p = &sprites[s];
    const float u = p->u / 16.0f, v = p->v / 16.0f, w = p->w / 16.0f, h = p->h / 16.0f;
    g2d_prim_sprite_texture(hud_gs(), &tex[p->tex], R_HX(x0), y0, u + 0.5f, v + 0.5f, R_HX(x1), y1, u + w - 0.5f,
                              v + h - 0.5f, DRB_Z,
                              rgba((n->r + 1) >> 1, (n->g + 1) >> 1, (n->b + 1) >> 1, n->a * a >> 7));  /* DRB tint */
}

/* MonoRect / GouraudRect: untextured, so r, g, b are the colour itself (0..255), not a 0x80 = 1.0 modulation */
static void rect(const DrbNode *n, float x0, float y0, float x1, float y1, int a)
{
    if (n->spr >= 0 && (u32)n->spr < hdr->grads)
        hud_gradient(x0, y0, x1 - x0, y1 - y0, grads + 16 * n->spr, a);
    else
        g2d_prim_sprite(hud_gs(), R_HX(x0), y0, R_HX(x1), y1, DRB_Z, rgba(n->r, n->g, n->b, n->a * a >> 7));
}

void drb_draw_at(int node, float x, float y, float w, float h, int alpha)
{
    const DrbNode *n = drb_node(node);
    if (!n)
        return;
    if (n->type == DRB_SPRITE)
        sprite(n, x, y, x + w, y + h, alpha);
    else if (n->type == DRB_RECT)
        rect(n, x, y, x + w, y + h, alpha);
}

const char *drb_button_tag(const char *tag)
{
    /* DS1 on the PS3 confirmed with Cross and went back with Circle; the PC text tags name the actions */
    static const struct { const char *tag, *name; } map[] = {
        {"conclusion", HUD_S_CROSS}, {"cancel", HUD_S_CIRCLE}, {"selectUD", "Up/Down"}, {"selectLR", "Left/Right"},
        {"select", "D-pad"}, {"pageUp", "L1"}, {"pageDown", "R1"}, {"pageUp2", "L2"}, {"pageDown2", "R2"},
        {"detail", HUD_S_SQUARE}, {"sort", HUD_S_TRIANGLE}, {"change", HUD_S_TRIANGLE}, {"startAction", "START"},
        {"selectAction", "SELECT"},
    };
    for (unsigned i = 0; i < sizeof map / sizeof map[0]; i++)
        if (!strcmp(tag, map[i].tag))
            return map[i].name;
    return NULL;
}

/* s with every <?tag?> replaced (fn first, then button names, else dropped) */
static const char *expand(const char *s, char *out, int n, int node, DrbTextFn fn, void *ctx)
{
    if (!strstr(s, "<?"))
        return s;
    int o = 0;
    while (*s && o < n - 1) {
        if (s[0] == '<' && s[1] == '?') {
            const char *e = strstr(s + 2, "?>");
            if (!e)
                break;
            char tag[40];
            int tn = e - (s + 2) < (int)sizeof tag - 1 ? e - (s + 2) : (int)sizeof tag - 1;
            memcpy(tag, s + 2, tn);
            tag[tn] = 0;
            const char *v = fn ? fn(node, tag, ctx) : NULL;
            if (!v)
                v = drb_button_tag(tag);
            for (; v && *v && o < n - 1; v++)
                out[o++] = *v;
            s = e + 2;
        } else
            out[o++] = *s++;
    }
    out[o] = 0;
    return out;
}

static int text_a = 0x80;
void drb_text_alpha(int a) { text_a = a; }

static void text_box(int k, const DrbNode *t, float dx, float dy, const char *s, int alpha)
{
    if (!*s)
        return;
    /* DRB Text +28 font size class (9 item names / titles, 7 descriptions, 6 most labels and values): the HUD font at
     * its own size for all (scaled by class it read too small at 640x448: TECH_DEBT menu-3) */
    float fs = 1.0f;
    float lh = hud_line_height() * fs;
    float x0 = t->x0 + dx, x1 = t->x1 + dx, y0 = t->y0 + dy, y1 = t->y1 + dy;
    float y = t->align & DRB_MIDDLE ? (y0 + y1 - lh) / 2 : t->align & DRB_BOTTOM ? y1 - lh : y0;
    int r = t->r >> 1, g = t->g >> 1, b = t->b >> 1, a = (t->a * alpha >> 7) * text_a >> 7;
    /* one line per \n, the box's width wraps nothing (the FMG text has its own line breaks); a line wider than its box
     * is squeezed to fit, down to half width (TECH_DEBT menu-3) */
    char line[160];
    const char *first = s;
    while (*s) {
        const char *e = strchr(s, '\n');
        int n = e ? e - s : (int)strlen(s);
        if (n > (int)sizeof line - 1)
            n = sizeof line - 1;
        memcpy(line, s, n);
        line[n] = 0;
        float w = hud_text_width(line) * fs, bw = x1 - x0, sx = fs;
        if (k >= 0 && !(t->align & (DRB_RIGHT | DRB_CENTER))) {  /* a label: room up to its value, if one is drawn */
            float room = label_room(k);
            if (room > 0)
                bw = room;
        }
        if (w > bw && bw > 8) {
            float q = bw / w < 0.5f ? 0.5f : bw / w;
            sx *= q, w *= q;
        }
        if (t->align & DRB_RIGHT) {
            hud_text_ex(x1, y, line, r, g, b, a, 1, sx, fs);
            if (k >= 0 && s == first)  /* for the label on its left (next frame) */
                vleft[k] = x1 - w - dx, vstamp[k] = frame;
        } else if (t->align & DRB_CENTER)
            hud_text_ex((x0 + x1 - w) / 2, y, line, r, g, b, a, 0, sx, fs);
        else
            hud_text_ex(x0, y, line, r, g, b, a, 0, sx, fs);
        y += lh;
        if (!e)
            break;
        s = e + 1;
    }
}

void drb_text(int node, float dx, float dy, const char *s, int alpha)
{
    const DrbNode *t = drb_node(node);
    if (t && s)
        text_box(node, t, dx, dy, s, alpha);
}

void drb_place(int node, int at)
{
    const DrbNode *t = drb_node(node), *a = drb_node(at);
    int i;
    for (i = 0; i < nplace && place[i].node != node; i++)
        ;
    if (!t || !a) {  /* no target: hide it */
        if (t)
            vis[node] = 0;
        if (i < nplace)
            place[i] = place[--nplace];
        return;
    }
    if (i == nplace) {
        if (nplace == MAX_PLACE)
            return;
        nplace++;
    }
    place[i].node = node;
    place[i].tx = t->x0, place[i].ty = t->y0, place[i].ax = a->x0, place[i].ay = a->y0;
    place[i].kx = t->x1 > t->x0 ? (float)(a->x1 - a->x0) / (t->x1 - t->x0) : 1;
    place[i].ky = t->y1 > t->y0 ? (float)(a->y1 - a->y0) / (t->y1 - t->y0) : 1;
    vis[node] = 1;
}

void drb_draw(int node, float dx, float dy, int alpha, DrbTextFn fn, void *ctx)
{
    if (state != 3 || node < 0 || node >= (int)hdr->nodes)
        return;
    char buf[256];
    int end = nodes[node].end;
    int cur = -1, cur_end = 0;  /* the placed cursor being drawn (not nested) */
    for (int k = node; k < end;) {
        if (cur >= 0 && k >= cur_end)
            cur = -1;
        const DrbNode *n = &nodes[k];
        for (int i = 0; cur < 0 && i < nplace; i++)
            if (place[i].node == k)
                cur = i, cur_end = n->end;
        /* inside a placed cursor the template's off-screen default hiding no longer applies */
        int shown = k == node || (vis[k] < 0 ? !(n->flags & 1) || cur >= 0 : vis[k] > 0);
        if (!shown) {
            k = n->end;
            continue;
        }
        DrbNode m = *n;  /* its box: stretched from the template onto the target inside a placed cursor */
        if (cur >= 0) {
            float kx = place[cur].kx, ky = place[cur].ky, ax = place[cur].ax - place[cur].tx * kx,
                  ay = place[cur].ay - place[cur].ty * ky;
            m.x0 = ax + n->x0 * kx, m.x1 = ax + n->x1 * kx, m.y0 = ay + n->y0 * ky, m.y1 = ay + n->y1 * ky;
        }
        switch (m.type) {
        case DRB_SPRITE:
            sprite(&m, m.x0 + dx, m.y0 + dy, m.x1 + dx, m.y1 + dy, alpha);
            break;
        case DRB_RECT:
            rect(&m, m.x0 + dx, m.y0 + dy, m.x1 + dx, m.y1 + dy, alpha);
            break;
        case DRB_TEXT:
            if (m.spr >= 0)
                text_box(cur >= 0 ? -1 : k, &m, dx, dy, expand(drb_string(m.spr), buf, sizeof buf, k, fn, ctx), alpha);
            else if (fn) {  /* no string of its own: filled by the caller (by node hash) */
                const char *s = fn(k, NULL, ctx);
                if (s)
                    text_box(cur >= 0 ? -1 : k, &m, dx, dy, s, alpha);
            }
            break;
        }
        k++;
    }
}

int drb_icon(u32 id, float x, float y, float w, float h, int alpha)
{
    unsigned gen;
    const int k = state == 3 && lent >= V_ICONS ? item_cell(id) : -1;
    if (k < 0 || !item_cell_card(k, &gen) || sheet_gen[k] != gen) {
        drb_stats.icon_misses += item_order(id) != 0x7FFF;  /* (not one without a card) */
        return 0;
    }
    const float u = k % SHEET_COLS * ITEM_ICON, v = k / SHEET_COLS * ITEM_ICON;
    sheet_t.VramClut = clut_vram + k * 256;
    g2d_prim_icon(hud_gs(), &sheet_t, R_HX(x), y, u + 0.5f, v + 0.5f, R_HX(x + w), y + h, u + ITEM_ICON - 0.5f,
                  v + ITEM_ICON - 0.5f, DRB_Z, rgba(0x80, 0x80, 0x80, alpha));
    return 1;
}
