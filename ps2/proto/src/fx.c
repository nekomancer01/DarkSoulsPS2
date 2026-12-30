/* Effects runtime: the area's FFX particle systems (fx.bin, layout in tools/export_effects.py) as EE billboards.
 *
 * Each placed instance (bonfire o0200: fire at the part, light at its dummy poly 100; MSB SFX regions) runs its effect's particle systems
 * while the camera is within FX_RANGE: every system emits per_emit particles each interval up to max_alive, in its
 * emitter shape (point / disc / sphere / box / cone / square) along its axis, then the particles move (speed,
 * acceleration, drag), age through the exported size and colour curves (8 samples over the life) and play
 * their flipbook. A newly active instance is prewarmed by one particle life. Particles face the camera; additive
 * ones are unfogged (fog would add its colour), alpha ones are sorted far to near and fogged. All of them are depth
 * tested against the map / characters without writing Z (render.c tri_list, R_BLEND).
 * A particle keeps its spawn state (position, velocity, age): its position at an age is closed form (ppos), so the EE
 * does not move particles. Each frame an instance's particles are classed together by a bound of everything they can
 * reach (inst_class): off screen (skipped), clear of the near plane and the guard band (VU1 moves, animates and expands
 * them: vu1fx.vsm, Polaris 2.6), or near the camera (each one moved on the EE, then VU1 or the EE clip path).
 * Effect lights (FFX action 24, e.g. the bonfire's 90006) light characters by distance with DSR's cubic falloff and
 * the light's flicker (amb samples precomputed in map_char_light's units, 0x80 = 1.0, for the area's tone map). */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <kernel.h>
#include <malloc.h>
#include "fx.h"
#include "g2d.h"
#include "drawgrp.h"  /* dg_entity_hidden: the list of entities events switched off (event-5) */
#include "hud.h"
#include "ev_misc.h"  /* ev_bonfire_fire: a bonfire instance shows by its bonfire's state */
#include "vu1.h"
#include "gs.h"
#include "ot.h"
#include "ticks.h"
#include "governor.h"

/* FX_VU1 1 (default): particles away from the near plane and the guard band go to VU1 (vu1fx.vsm, renderer plan
 * PR 7, Polaris 2.6): the EE sends one 3-qword vertex per particle (spawn state and age), VU1 does the motion, curves,
 * roll, flipbook, projection and the sprite, camera-facing or fixed in the effect frame (fog walls); the rest keep the
 * EE billboards below. FX_VU1=0 builds draw them all on the EE (A/B; TECH_DEBT fx-14) */
#ifndef FX_VU1
#define FX_VU1 1
#endif
/* FX_QCLIP (frame-time pass, default on; =0: r_tri_clip per triangle): an EE billboard past the guard band but in front
 * of the near plane is clipped as one flat polygon and drawn in the current batch instead of two r_tri_clip calls with
 * their own GS packets. Measured on the u3f69w thread (2026-11-09, iso_burg_taurus bonfire_o0002): 141 of 227
 * particles a frame took the per-triangle clip, fx draw 1.86 -> 1.23 ms */
#ifndef FX_QCLIP
#define FX_QCLIP 1
#endif
/* the frame governor's particle cut (governor.h, gov_level 0-3): % of the particles an emission spawns (a running
 * remainder over all emitters, so a 1-particle emitter still spawns every few emissions). Particles already alive
 * finish; ASSUMED steps (frame-time plan Task 9) */
static const unsigned char fx_gov_spawn[4] = {100, 75, 50, 35};
static unsigned fx_gov_acc;/* Polaris 2.6 fallbacks (each 1 by default; 0 = the path before it):
 * FX_CLOSED  particles keep their spawn state and ppos gives the position at an age (VU1 moves them); 0 = the EE
 *            integrates every particle each frame (v = (v + a dt)(1 - drag dt), p += v dt, roll += spin dt) and VU1
 *            only expands what the EE moved
 * FX_CULL    an instance whose bound is off screen is skipped whole (inst_class); 0 = every particle goes on to the
 *            per-particle near-plane test
 * FX_VU_ORIENT  quads fixed in the effect frame (FFX orientation 2) move and draw on VU1; 0 = always the EE path */
#ifndef FX_CLOSED
#define FX_CLOSED 1
#endif
#ifndef FX_CULL
#define FX_CULL 1
#endif
#ifndef FX_VU_ORIENT
#define FX_VU_ORIENT 1
#endif

#define FX_MAX 384        /* particle pool (all instances) */
#define FX_RANGE 40.0f    /* m: instances farther from the eye stop emitting (their particles finish) */
#define FX_BATCH 48       /* particles per GS packet */
#define FX_CURVE 8
#define FX_TEX_BUCKETS 64 /* additive draw buckets (textures beyond go through the sort) */

typedef struct {
    char magic[4];
    u32 version, n_tex, n_sys, n_eff, n_inst, n_light, n_ref;
    u32 off_tex, off_sys, off_eff, off_inst, off_light, off_ref, off_model, pad;
} FxHeader;

typedef struct { u16 w, h, fpr, nframes; u32 pix, clut; } FxTex;

/* = export_effects.SYS_FMT */
typedef struct {
    u16 tex;
    u8 blend, shape;          /* blend 0 additive, 1 alpha; shape 0 point 1 disc 2 sphere 3 box 4 cone 5 square */
    u16 per_emit, max_alive;
    float life, life_min, interval, delay;
    float org[3], axis[3], ext[3];   /* effect frame: offset, emission axis, shape half extents */
    float spread;                    /* Degree: largest angle from the axis, rad */
    float speed[3];                  /* speed = s0 x (s1 + s2 U) */
    float drag, turn, turn_dt;       /* 1/s; turn / turn_dt: movement 84 wobble, unused (0, TECH_DEBT fx-6) */
    float accel[3];                  /* world, m/s^2 */
    float size[4];                   /* half extents x, y x (size[2] + size[3] U) */
    float rot[2], spin[3];           /* rot = r0 + r1 U; spin = s0 x (s1 + s2 U) rad/s */
    float kx[FX_CURVE], ky[FX_CURVE];  /* size multiplier over the life */
    u8 rgba[FX_CURVE][4];            /* colour over the life, 0x80 = 1.0 */
    float frame[2], rate;            /* first frame = f0 + f1 U; frames per second */
    float total;                     /* emissions (-1 = forever) */
    float spread_k, dist, dist_sqrt; /* Spread, circle Distribution, 1 = sqrt of the radius (DistributionMode 0) */
    u16 fpr, nframes;
    float normal[3];                 /* circle plane normal (the system frame's local Z) */
    u8 orient, model, pad2[2];       /* orient 1: the quad lies in the effect frame (FFX Orientation 2: fog walls);
                                      * model 1: the quad stands for an FFX model (export_effects FX_MODEL) */
    float qx[3], qy[3];              /* its x / y axes in the effect frame (export_effects FX_ORIENT) */
} FxSys;

typedef struct { u16 first_ref, n_ref, first_light, n_light; } FxEff;
typedef struct { u16 sys, pad; } FxRef;
/* frame: columns local x, y, z; entity: MSB SFX entity id (0 none): off while events deleted it (fx_entity_*), or
 * the bonfire object of a bonfire instance. flags (= export_effects.BF_*): 0 always; FXI_FIRE | kindle index: the fire
 * while the bonfire is at that index; FXI_LIGHT: its light while lit; FXI_BURST | n: one-shot (fx_bonfire_burst) */
typedef struct { u16 eff, flags; float pos[3], frame[9]; s32 entity; float pad; } FxInst;
#define FXI_FIRE 0x100
#define FXI_LIGHT 0x200
#define FXI_BURST 0x400
#define FXI_DYN 0x800  /* = export_effects.SHINE_FLAG: placed at run time (fx_shine_*, set FX_SHINE) */
#define FX_SHINE FX_SETS  /* the treasure shine set (menu.pak shine.bin) after the world blocks' */
#define FX_NSETS (FX_SETS + 1)
/* Shine instances emitting at once, nearest first: each white glow keeps ~80 particles alive (10 systems), the pool
 * is FX_MAX for everything. ASSUMED cap (TECH_DEBT item-1) */
#define SHINE_ACTIVE 4
/* Emission time of a bonfire burst: 90007 (ignite) emits for ever in its data; its end comes from the FFX state
 * machine, which fx.c does not run. ASSUMED 0.5 s (TECH_DEBT fx-3) */
#define FX_BURST_T 0.5f
#define FX_BURSTS 8
typedef struct {
    u16 flags, pad;
    float off[3], radius, begin, period;
    float mean[3], pad1[5];
    u8 amb[FX_CURVE][3];
    float pad2;
} FxLight;

/* p, v: position and velocity at spawn (ppos gives the position at its age); rot: roll at spawn */
typedef struct {
    float p[3], v[3];
    float age, life, sx, sy, rot, spin, f0;
    u16 sys, inst;
    u8 set, pad[3];  /* the fx.bin (set) sys / inst index into */
} Particle;

typedef struct { float timer; int emitted, alive; } EmitState;

FxStats fx_stats;
static const FxHeader *hdr;
static const FxTex *tex;
static const FxSys *sys;
static const FxEff *eff;
static const FxRef *ref;
static const FxInst *inst;
static const FxLight *light;
static GSTEXTURE *gtex;
static EmitState *emit;       /* per instance, per system ref of its effect */
static int *emit_first;       /* instance -> first EmitState */
static u8 *inst_on;
static u32 *tkey;             /* per texture: content hash (pixels + CLUT), the key of the shared VRAM copy */
static float *vtab;           /* FX_VU1: per system VU1_FX_TABF floats: 8 x (kx, ky), then 8 x u8 (r, g, b, a) */
static float *kmax;           /* per system: largest size multiplier of its curves */
static float *srad;           /* per system: farthest a particle reaches from its instance (m); < 0: not VU1-movable */
static float *irad;           /* per instance: the largest srad of its systems (scaled by its frame) */
static u8 *icls;              /* per instance: FXC_* this frame (0 not classed yet) */
/* one set per fx.bin: 0 the boot area (fx_init), k world block k (fx_block_load at boot, on while the block is) */
typedef struct {
    const FxHeader *hdr;
    const FxTex *tex;
    const FxSys *sys;
    const FxEff *eff;
    const FxRef *ref;
    const FxInst *inst;
    const FxLight *light;
    GSTEXTURE *gtex;
    EmitState *emit;
    int *emit_first;
    u8 *inst_on;
    u32 *tkey;
    float *vtab, *kmax, *srad, *irad;
    u8 *icls;
    int on;
    int bound;  /* WORLD_FX_LITE: tables in place in the block's lite set (fx_block_tables .. fx_block_drop) */
    unsigned drawn;  /* fx_frame a particle of it last drew */
    int gone;        /* set 0: fx_vram_reclaim took its textures (its particles are not drawn until restore0) */
} FxSet;
static FxSet fset[FX_NSETS];
static unsigned fx_frame;  /* fx_draw calls */
static int cur_set;
static struct { int set, inst; float t; } bursts[FX_BURSTS];  /* bursts emitting (t > 0) */
static u8 *shine_on;          /* per FX_SHINE instance: 0 free, 1 placed, 2 placed and near enough to emit */
static FxInst *shine_inst;    /* FX_SHINE's instances, writable (their positions move) */
/* What a player's dropped item shows (export_effects.drop_models): effect DROP_EFF + k of the shine set has model k */
#define DROP_EFF 2
#define DROP_VERTS 512
typedef struct { u16 v0, nv, i0, ni; float glow; } DropModel;
typedef struct { s16 x, y, z; u8 u, v; } DropVert;
static struct { u32 n; const DropModel *m; const DropVert *v; const u16 *i; } drops;
static float *shine_t;        /* per instance: s since it was placed */

/* the globals above describe set k */
static void bind(int k)
{
    FxSet *c = &fset[cur_set];
    c->hdr = hdr, c->tex = tex, c->sys = sys, c->eff = eff, c->ref = ref, c->inst = inst, c->light = light;
    c->gtex = gtex, c->emit = emit, c->emit_first = emit_first, c->inst_on = inst_on, c->tkey = tkey;
    c->vtab = vtab, c->kmax = kmax, c->srad = srad, c->irad = irad, c->icls = icls;
    const FxSet *n = &fset[cur_set = k];
    hdr = n->hdr, tex = n->tex, sys = n->sys, eff = n->eff, ref = n->ref, inst = n->inst, light = n->light;
    gtex = n->gtex, emit = n->emit, emit_first = n->emit_first, inst_on = n->inst_on, tkey = n->tkey;
    vtab = n->vtab, kmax = n->kmax, srad = n->srad, irad = n->irad, icls = n->icls;
}
static Particle pool[FX_MAX];
static int n_alive;
static float clock;
static u32 seed = 0x2545F491;

static inline float rnd(void)
{
    seed = seed * 1664525u + 1013904223u;
    return (seed >> 8) * (1.0f / 16777216.0f);
}

static GSGLOBAL *fx_gs;
/* Effect textures in VRAM, shared by content: the Burg blocks' fx.bin repeat most of each other's (and Firelink's)
 * textures (4 sets: 471 KB of textures, 214 KB different) */
#define FX_VTEX 64
static struct { u32 key, vram, clut; u16 w, h; int refs; } vtex[FX_VTEX];

static void free_tex(void)
{
    for (u32 i = 0; i < hdr->n_tex; i++) {
        for (int k = 0; gtex[i].Vram && k < FX_VTEX; k++)
            if (vtex[k].refs && vtex[k].vram == gtex[i].Vram && !--vtex[k].refs) {
                r_vram_free_tex(vtex[k].vram, vtex[k].w, vtex[k].h, GS_PSM_T8);
                r_vram_free_clut(vtex[k].clut, GS_PSM_CT32);
            }
        gtex[i].Vram = gtex[i].VramClut = 0;
    }
}

/* the bound set's textures to VRAM from b (its fx.bin), or another set's copy of the same texture; 0 = VRAM full
 * (none kept) */
static int upload_tex(GSGLOBAL *gs, const u8 *b)
{
    FlushCache(0);
    for (u32 i = 0; i < hdr->n_tex; i++) {
        GSTEXTURE *t = &gtex[i];
        t->Width = tex[i].w;
        t->Height = tex[i].h;
        t->PSM = GS_PSM_T8;
        t->ClutPSM = GS_PSM_CT32;
        t->ClutStorageMode = GS_CLUT_STORAGE_CSM1;
        t->Filter = GS_FILTER_LINEAR;
        int k = 0, free_k = -1;
        while (k < FX_VTEX && !(vtex[k].refs && vtex[k].key == tkey[i] && vtex[k].w == t->Width && vtex[k].h == t->Height))
            free_k = free_k < 0 && !vtex[k].refs ? k : free_k, k++;
        if (k < FX_VTEX) {
            vtex[k].refs++;
            t->Vram = vtex[k].vram, t->VramClut = vtex[k].clut;
            continue;
        }
        t->Vram = free_k >= 0 ? r_vram_tex(gs, t->Width, t->Height, t->PSM, GSO_FX) : GSKIT_ALLOC_ERROR;
        t->VramClut = t->Vram != GSKIT_ALLOC_ERROR ? r_vram_clut(gs, t->ClutPSM, GSO_FX) : GSKIT_ALLOC_ERROR;
        if (t->Vram == GSKIT_ALLOC_ERROR || t->VramClut == GSKIT_ALLOC_ERROR) {
            r_vram_free_tex(t->Vram, t->Width, t->Height, t->PSM);
            t->Vram = 0;
            free_tex();
            return 0;
        }
        t->Mem = (u32 *)(b + tex[i].pix);
        t->Clut = (u32 *)(b + tex[i].clut);
        g2d_tex_upload(gs, t);
        t->Mem = t->Clut = NULL;
        vtex[free_k].key = tkey[i], vtex[free_k].vram = t->Vram, vtex[free_k].clut = t->VramClut;
        vtex[free_k].w = t->Width, vtex[free_k].h = t->Height, vtex[free_k].refs = 1;
    }
    return 1;
}

/* gs.h GsReclaim: set 0's textures when it had no live particle (drawn or culled) in GS_RECLAIM_FRAMES fx_draw frames:
 * the eye is out of FX_RANGE of all its instances. Only set 0 can come
 * back: the boot area's fx.bin stays in RAM (main.c), so restore0 uploads it again. The world blocks' and the shine's
 * pixels went with their reads (wblock.c frees the texture buffer after the upload), and taking theirs would turn that
 * block's effects off until it turns on again: the refusal moved, not avoided. Textures another set shares stay
 * (vtex refs), so this frees only set 0's own. Called inside an upload (gs_vram_admit): bind restores the globals. */
static unsigned fx_vram_reclaim(unsigned want)
{
    (void)want;  /* (one set: all or nothing) */
    FxSet *s = &fset[0];
    if (!s->on || s->gone || !s->hdr || fx_frame - s->drawn < GS_RECLAIM_FRAMES)
        return 0;
    unsigned b0 = gs_vram_blocks(GSO_FX);
    int was = cur_set;
    bind(0);
    free_tex();
    bind(was);
    s->gone = 1;
    return b0 - gs_vram_blocks(GSO_FX);
}

/* set 0 back in VRAM from the boot fx.bin once a particle of it is alive again. From fx_block_on only: it runs in
 * world_update, where texture uploads may go (the GIF channel idle, g2d.h), and a block going off is when room comes
 * back. Tried only when its textures not already up fit the FX row (a refusal would count against the route) */
static void restore0(void)
{
    FxSet *s = &fset[0];
    int alive = 0;
    for (int i = 0; s->gone && i < n_alive && !alive; i++)
        alive = pool[i].set == 0;
    if (!alive)
        return;
    int was = cur_set;
    bind(0);
    unsigned need = 0;  /* blocks: PSMT8 pixels + a CT32 CLUT (4) per texture no set holds now (a lower bound) */
    for (u32 i = 0; i < hdr->n_tex; i++) {
        int k = 0;
        while (k < FX_VTEX && !(vtex[k].refs && vtex[k].key == tkey[i] && vtex[k].w == tex[i].w && vtex[k].h == tex[i].h))
            k++;
        need += k < FX_VTEX ? 0 : ((u32)tex[i].w * tex[i].h + 255) / 256 + 4;
    }
    if ((gs_vram_blocks(GSO_FX) + need) / 4 <= GSB_FX_KB && upload_tex(fx_gs, (const u8 *)hdr)) {
        s->gone = 0, s->drawn = fx_frame;
        printf("fx: boot set textures back in VRAM\n");
    }
    bind(was);
}

static float len3(const float *v) { return sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]); }

/* the bound set's srad / irad: how far a particle can get from its instance's origin. Spawn offset + shape, the
 * fastest launch over the longest life (drag only slows it), gravity over that life, and the largest rolled half size
 * the curves reach (twice that for quads fixed in the effect frame); negative drag scales the launch and gravity terms by
 * its growth. Systems VU1 cannot move (vu1fx.vsm's motion pass:
 * drag in 0..VU1_FX_XMAX over the life, gravity only along world Y) get a negative srad: the EE moves them. */
static int bounds(void)
{
    int vu_n = 0;
    for (u32 i = 0; i < hdr->n_sys; i++) {
        const FxSys *s = &sys[i];
        float sp = fabsf(s->speed[0]) * fmaxf(fabsf(s->speed[1]), fabsf(s->speed[1] + s->speed[2])) * fmaxf(1, len3(s->axis));
        float L = s->life > s->life_min ? s->life : s->life_min;
        float half = fmaxf(s->size[0], s->size[1]) * (s->size[2] + fmaxf(s->size[3], 0)) * kmax[i] * 1.42f;
        /* time factors of the launch and the acceleration over L: t and t^2 / 2 bound them for drag >= 0; negative
         * drag (rising smoke, Burg street sys 49: drag -0.5, life 6 s, 51 m from its instance) grows both by e^(-drag t) */
        float x = -s->drag * L, gv = L, ga = 0.5f * L * L;
        if (x > 1e-3f)
            gv = (expf(x) - 1) / -s->drag, ga = (expf(x) - 1 - x) / (s->drag * s->drag);
        float r = len3(s->org) + len3(s->ext) + sp * gv + len3(s->accel) * ga + half * (s->orient ? 2 : 1);
        int vu = FX_CLOSED && (FX_VU_ORIENT || !s->orient) && s->drag >= 0 && s->drag * L <= VU1_FX_XMAX &&
                 s->accel[0] == 0 && s->accel[2] == 0;
        srad[i] = vu ? r : -r;
        vu_n += vu;
    }
    for (u32 ii = 0; ii < hdr->n_inst; ii++) {
        const FxInst *in = &inst[ii];
        const FxEff *e = &eff[in->eff];
        float k = fmaxf(1, fmaxf(len3(in->frame), fmaxf(len3(in->frame + 3), len3(in->frame + 6)))), r = 0;
        for (int j = 0; j < e->n_ref; j++)
            r = fmaxf(r, fabsf(srad[ref[e->first_ref + j].sys]));
        irad[ii] = r * k;
    }
    return vu_n;
}

/* the bound set's texture content keys (FNV-1a over the pixels and the CLUT) from b, its whole fx.bin */
static void hash_tex(const u8 *b)
{
    for (u32 i = 0; tkey && i < hdr->n_tex; i++) {
        u32 k = 2166136261u;
        for (u32 j = 0; j < (u32)tex[i].w * tex[i].h; j++)
            k = (k ^ b[tex[i].pix + j]) * 16777619u;
        for (u32 j = 0; j < 1024; j++)
            k = (k ^ b[tex[i].clut + j]) * 16777619u;
        tkey[i] = k;
    }
}

/* upload = 0: tables only, the textures go up with fx_block_on; hash = 0: blob is only the tables (fx_block_tables:
 * the pixels are hashed by fx_block_on, from the whole file) */
static int load_set_ex(GSGLOBAL *gs, const void *blob, int upload, int hash);
static int load_set(GSGLOBAL *gs, const void *blob, int upload) { return load_set_ex(gs, blob, upload, 1); }
static int load_set_ex(GSGLOBAL *gs, const void *blob, int upload, int hash)
{
    hdr = blob;
    if (!blob || memcmp(hdr->magic, "DSFX", 4) || hdr->version != FX_VERSION || sizeof(FxSys) != 304 ||
        sizeof(FxLight) != 88 || sizeof(FxInst) != 60) {
        printf("DSRPROTO fx: %s\n", blob ? "fx.bin bad" : "no fx.bin");
        hdr = 0;
        return 0;
    }
    const u8 *b = blob;
    tex = (const FxTex *)(b + hdr->off_tex);
    sys = (const FxSys *)(b + hdr->off_sys);
    eff = (const FxEff *)(b + hdr->off_eff);
    ref = (const FxRef *)(b + hdr->off_ref);
    inst = (const FxInst *)(b + hdr->off_inst);
    light = (const FxLight *)(b + hdr->off_light);
    gtex = calloc(hdr->n_tex ? hdr->n_tex : 1, sizeof *gtex);  /* (0 textures: calloc(0) may give NULL, read as out of RAM) */
    tkey = calloc(hdr->n_tex ? hdr->n_tex : 1, sizeof *tkey);
    if (hash)
        hash_tex(b);
    emit_first = calloc(hdr->n_inst + 1, sizeof *emit_first);
    inst_on = calloc(hdr->n_inst ? hdr->n_inst : 1, 1);
    int ns = 0;
    for (u32 i = 0; emit_first && i < hdr->n_inst; i++)  /* (was walked before the out-of-RAM check below) */
        emit_first[i] = ns, ns += eff[inst[i].eff].n_ref;
    if (emit_first)
        emit_first[hdr->n_inst] = ns;
    emit = calloc(ns ? ns : 1, sizeof *emit);
    kmax = calloc(hdr->n_sys ? hdr->n_sys : 1, sizeof *kmax);
    srad = calloc(hdr->n_sys ? hdr->n_sys : 1, sizeof *srad);
    irad = calloc(hdr->n_inst ? hdr->n_inst : 1, sizeof *irad);
    icls = calloc(hdr->n_inst ? hdr->n_inst : 1, 1);
    vtab = FX_VU1 ? memalign(16, (hdr->n_sys ? hdr->n_sys : 1) * VU1_FX_TABF * sizeof *vtab) : NULL;
    for (u32 i = 0; kmax && i < hdr->n_sys; i++)
        for (int k = 0; k < FX_CURVE; k++) {
            const FxSys *y = &sys[i];
            float m = y->kx[k] > y->ky[k] ? y->kx[k] : y->ky[k];
            kmax[i] = m > kmax[i] ? m : kmax[i];
            if (!vtab)
                continue;
            float *t = &vtab[VU1_FX_TABF * i];
            t[2 * k] = y->kx[k], t[2 * k + 1] = y->ky[k];
            memcpy(&t[16 + k], y->rgba[k], 4);
            t[VU1_FX_ROWF] = t[VU1_FX_ROWF + 1] = 0, t[VU1_FX_ROWF + 2] = y->drag, t[VU1_FX_ROWF + 3] = y->accel[1];
        }
    if (vtab)
        SyncDCache(vtab, vtab + VU1_FX_TABF * hdr->n_sys);  /* vu1_fx_add sends the tables by DMA reference */
    if (!gtex || !tkey || !emit_first || !inst_on || !emit || !kmax || !srad || !irad || !icls || (FX_VU1 && !vtab)) {
        printf("DSRPROTO fx: out of RAM\n");
        free(gtex), free(tkey), free(emit_first), free(inst_on), free(emit), free(kmax), free(vtab);
        free(srad), free(irad), free(icls);
        gtex = NULL, tkey = NULL, emit_first = NULL, inst_on = NULL, emit = NULL, kmax = NULL, vtab = NULL;
        srad = irad = NULL, icls = NULL;
        hdr = 0;
        return 0;
    }
    int vu_moved = bounds();
    if (upload && !upload_tex(gs, b)) {
        printf("DSRPROTO fx: VRAM full, effects off\n");
        hdr = 0;
        return 0;
    }
    int vram = 0;
    for (u32 i = 0; i < hdr->n_tex; i++)
        vram += tex[i].w * tex[i].h + 1024;
    printf("DSRPROTO fx: %u instances, %u effects, %u systems (%d moved on VU1, %d on the EE), %u lights, %u textures "
           "(%d KB VRAM%s)\n", hdr->n_inst, hdr->n_eff, hdr->n_sys, vu_moved, (int)hdr->n_sys - vu_moved, hdr->n_light,
           hdr->n_tex, vram / 1024, upload ? "" : " while on");
    return 1;
}

int fx_init(GSGLOBAL *gs, const void *blob)
{
    fx_gs = gs;
    bind(0);
    int r = load_set(gs, blob, 1);
    fset[0].on = r, fset[0].gone = 0, fset[0].drawn = fx_frame;
    gs_vram_reclaimer(GSO_FX, fx_vram_reclaim);
    bind(0);
    return r;
}

int fx_block_load(GSGLOBAL *gs, int block, const void *blob, unsigned size)
{
    if (block <= 0 || block >= FX_SETS || !blob)
        return 0;
    int was = cur_set;
    fx_gs = gs;
    bind(block);
    int r = load_set(gs, blob, 0);
    if (r) {  /* keep the tables (everything before the first pixels / CLUT); the pixels come with fx_block_on */
        const u8 *b = blob;
        u32 keep = size;
        for (u32 i = 0; i < hdr->n_tex; i++)
            keep = tex[i].clut < keep ? tex[i].clut : keep, keep = tex[i].pix < keep ? tex[i].pix : keep;
        u8 *t = memalign(16, keep);
        if (!t) {
            r = 0;
        } else {
            memcpy(t, b, keep);
            hdr = (const FxHeader *)t;
            tex = (const FxTex *)(t + hdr->off_tex), sys = (const FxSys *)(t + hdr->off_sys);
            eff = (const FxEff *)(t + hdr->off_eff), ref = (const FxRef *)(t + hdr->off_ref);
            inst = (const FxInst *)(t + hdr->off_inst), light = (const FxLight *)(t + hdr->off_light);
        }
    }
    if (!r)
        hdr = 0;
    fset[block].on = 0;
    bind(was);
    return r;
}

void fx_block_on(int block, int on, const void *blob)
{
    if (block <= 0 || block >= FX_SETS || !fset[block].hdr || fset[block].on == on)
        return;
    for (int i = 0; !on && i < n_alive;) {  /* its particles go */
        if (pool[i].set == block)
            pool[i] = pool[--n_alive];
        else
            i++;
    }
    int was = cur_set;
    bind(block);
    memset(inst_on, 0, hdr->n_inst);  /* prewarmed again when it comes back */
    memset(emit, 0, emit_first[hdr->n_inst] * sizeof *emit);
    if (on && blob && fset[block].bound)
        hash_tex(blob);  /* (WORLD_FX_LITE: the tables came without the pixels) */
    if (!on)
        free_tex();  /* its particles are gone: nothing draws them after this frame */
    else if (!blob || !upload_tex(fx_gs, blob))
        printf("DSRPROTO fx: block %d: %s, effects off (VRAM free %d)\n", block, blob ? "VRAM full" : "no fx.bin",
               r_vram_avail(fx_gs)), on = 0;
    fset[block].on = on;
    bind(was);
    restore0();
}

unsigned fx_head_bytes(const void *blob, unsigned size)
{
    const FxHeader *h = blob;
    if (!blob || size < sizeof *h || memcmp(h->magic, "DSFX", 4) || h->version != FX_VERSION || h->off_tex > size ||
        h->n_tex > (size - h->off_tex) / sizeof(FxTex))
        return 0;
    const FxTex *t = (const FxTex *)((const u8 *)blob + h->off_tex);
    u32 keep = size;
    for (u32 i = 0; i < h->n_tex; i++)
        keep = t[i].clut < keep ? t[i].clut : keep, keep = t[i].pix < keep ? t[i].pix : keep;
    return keep;
}

int fx_block_tables(int block, const void *head, unsigned size)
{
    if (block <= 0 || block >= FX_SETS || !head || fset[block].hdr)
        return 0;
    const FxHeader *h = head;
    if (size < sizeof *h || h->off_tex > size || h->off_sys > size || h->off_eff > size || h->off_ref > size ||
        h->off_inst > size || h->off_light > size) {
        printf("fx: block %d: tables FAILED (head %u B)\n", block, size);
        return 0;
    }
    int was = cur_set;
    bind(block);
    int r = load_set_ex(fx_gs, head, 0, 0);  /* (tables in place: the lite set keeps the blob until fx_block_drop) */
    if (!r) {
        hdr = 0;
        printf("fx: block %d: tables FAILED\n", block);
    }
    fset[block].on = 0;
    bind(was);
    fset[block].bound = r;
    return r;
}

void fx_block_drop(int block)
{
    if (block <= 0 || block >= FX_SETS || !fset[block].bound)
        return;
    fx_block_on(block, 0, NULL);  /* (no-op when it is off: its particles and textures went with it) */
    for (int b = 0; b < FX_BURSTS; b++)
        if (bursts[b].set == block)
            bursts[b].t = 0;
    int was = cur_set;
    bind(block);
    free(gtex), free(tkey), free(emit_first), free(inst_on), free(emit), free(kmax), free(vtab);
    free(srad), free(irad), free(icls);
    gtex = NULL, tkey = NULL, emit_first = NULL, inst_on = NULL, emit = NULL, kmax = NULL, vtab = NULL;
    srad = irad = NULL, icls = NULL;
    hdr = 0, tex = 0, sys = 0, eff = 0, ref = 0, inst = 0, light = 0;
    bind(was);
    fset[block].bound = 0;
}

int fx_entity_particles(int id, int kill)
{
    int was = cur_set, found = 0, n = 0;
    for (int k = 0; k < FX_NSETS; k++) {
        bind(k);
        if (!hdr)
            continue;
        for (u32 ii = 0; ii < hdr->n_inst; ii++)
            found |= inst[ii].entity == id;
        for (int i = 0; i < n_alive;) {
            if (pool[i].set != k || inst[pool[i].inst].entity != id) {
                i++;
            } else if (kill) {
                const FxEff *e = &eff[inst[pool[i].inst].eff];  /* (same alive-- as a natural death in step) */
                for (int r = 0; r < e->n_ref; r++)
                    if (ref[e->first_ref + r].sys == pool[i].sys) {
                        emit[emit_first[pool[i].inst] + r].alive--;
                        break;
                    }
                pool[i] = pool[--n_alive];
                n++;
            } else {
                i++, n++;
            }
        }
    }
    bind(was);
    return found ? n : -1;
}

static void frame_apply(const FxInst *in, const float l[3], float out[3])
{
    for (int k = 0; k < 3; k++)
        out[k] = in->frame[k] * l[0] + in->frame[3 + k] * l[1] + in->frame[6 + k] * l[2];
}

/* u, w: unit vectors perpendicular to n and each other */
static void basis(const float *n, float *u, float *w)
{
    float t[3] = {1, 0, 0};
    if (fabsf(n[0]) > 0.9f)
        t[0] = 0, t[1] = 1;
    w[0] = n[1] * t[2] - n[2] * t[1];
    w[1] = n[2] * t[0] - n[0] * t[2];
    w[2] = n[0] * t[1] - n[1] * t[0];
    float l = 1.0f / sqrtf(w[0] * w[0] + w[1] * w[1] + w[2] * w[2]);
    for (int k = 0; k < 3; k++)
        w[k] *= l;
    u[0] = w[1] * n[2] - w[2] * n[1];
    u[1] = w[2] * n[0] - w[0] * n[2];
    u[2] = w[0] * n[1] - w[1] * n[0];
}

static void spawn(int ii, int si)
{
    if (n_alive >= FX_MAX)
        return;
    const FxInst *in = &inst[ii];
    const FxSys *s = &sys[si];
    Particle *p = &pool[n_alive++];
    float l[3] = {0, 0, 0};
    float r = s->ext[0] > s->ext[2] ? s->ext[0] : s->ext[2];
    switch (s->shape) {
    case 1: {  /* circle in the system's local XY plane; radius bias from Distribution (FXEmitterUtility.inl) */
        float a = rnd() * 6.2831853f, u[3], w[3];
        float d = s->dist <= 0 ? powf(rnd(), 1 + s->dist) : 1 - powf(rnd(), 1 - s->dist);
        if (s->dist_sqrt > 0)
            d = sqrtf(d);
        d *= r;
        basis(s->normal, u, w);
        for (int k = 0; k < 3; k++)
            l[k] = (u[k] * cosf(a) + w[k] * sinf(a)) * d;
        break;
    }
    case 2: {
        float x, y, z;
        do
            x = rnd() * 2 - 1, y = rnd() * 2 - 1, z = rnd() * 2 - 1;
        while (x * x + y * y + z * z > 1);
        l[0] = x * r, l[1] = y * r, l[2] = z * r;
        break;
    }
    case 3:
    case 5:
        for (int k = 0; k < 3; k++)
            l[k] = (rnd() * 2 - 1) * s->ext[k];
        break;
    }
    for (int k = 0; k < 3; k++)
        l[k] += s->org[k];
    float wp[3];
    frame_apply(in, l, wp);
    /* direction (FUN_140f639e0): angle from the axis Degree x U^(1 + Spread) (Spread <= 0) or
     * Degree x (1 - U^(1 - Spread)), turned by a uniform angle around it */
    float dir[3] = {s->axis[0], s->axis[1], s->axis[2]};
    if (s->spread > 0) {
        float t = s->spread_k <= 0 ? s->spread * powf(rnd(), 1 + s->spread_k)
                                   : s->spread * (1 - powf(rnd(), 1 - s->spread_k));
        float a = rnd() * 6.2831853f, u[3], w[3], ct = cosf(t), st = sinf(t);
        basis(s->axis, u, w);
        for (int k = 0; k < 3; k++)
            dir[k] = s->axis[k] * ct + (u[k] * cosf(a) + w[k] * sinf(a)) * st;
    }
    float wd[3];
    frame_apply(in, dir, wd);
    float sp = s->speed[0] * (s->speed[1] + s->speed[2] * rnd());
    for (int k = 0; k < 3; k++)
        p->p[k] = in->pos[k] + wp[k], p->v[k] = wd[k] * sp;
    p->age = 0;
    p->life = s->life_min + (s->life - s->life_min) * rnd();
    float k = s->size[2] + s->size[3] * rnd();
    p->sx = s->size[0] * k, p->sy = s->size[1] * k;
    p->rot = s->rot[0] + s->rot[1] * rnd();
    p->spin = s->spin[0] * (s->spin[1] + s->spin[2] * rnd());
    p->f0 = s->frame[0] + s->frame[1] * rnd();
    p->sys = si, p->inst = ii, p->set = cur_set;
}

/* particle p (system s) at its age: the motion v' = accel - drag v in closed form, p = p0 + v0 t phi1(x) + accel t^2
 * phi2(x), x = drag t, phi1 = (1 - e^-x) / x, phi2 = (x - 1 + e^-x) / x^2 (vu1fx.vsm's motion pass computes the same).
 * The exe's particle integrator is not decoded (TECH_DEBT fx-6); this is the continuous form of the old per-frame
 * steps v = (v + a dt)(1 - drag dt), p += v dt, without their frame-rate dependence. */
static void ppos(const Particle *p, const FxSys *s, float out[3])
{
    if (!FX_CLOSED) {  /* step() moved it */
        out[0] = p->p[0], out[1] = p->p[1], out[2] = p->p[2];
        return;
    }
    float t = p->age, d = s->drag, x = d * t, g, h;
    if (x < 0.02f && x > -0.02f) {  /* series: (1 - e) / d and (t - g) / d lose their digits here */
        g = t * (1 - x * (0.5f - x * (1.0f / 6)));
        h = t * t * (0.5f - x * (1.0f / 6 - x * (1.0f / 24)));
    } else {
        g = (1 - expf(-x)) / d;
        h = (t - g) / d;
    }
    for (int k = 0; k < 3; k++)
        out[k] = p->p[k] + p->v[k] * g + s->accel[k] * h;
}

/* one < 0: every particle and every on instance of every on set; one >= 0: only instance one of the bound set
 * (the prewarm of an instance coming into range leaves the other live effects alone) */
static void step(float dt, int one)
{
    int was = cur_set;
    for (int i = 0; i < n_alive;) {
        Particle *p = &pool[i];
        if (one >= 0 && (p->set != was || p->inst != one)) {
            i++;
            continue;
        }
        if (p->set != cur_set)
            bind(p->set);
        p->age += dt;
        if (p->age >= p->life) {
            int es = emit_first[p->inst];
            for (int r = 0; r < eff[inst[p->inst].eff].n_ref; r++)
                if (ref[eff[inst[p->inst].eff].first_ref + r].sys == p->sys) {
                    emit[es + r].alive--;
                    break;
                }
            *p = pool[--n_alive];
            continue;
        }
        if (!FX_CLOSED) {  /* the old per-frame steps (FX_CLOSED=0) */
            const FxSys *s = &sys[p->sys];
            float dr = 1 - s->drag * dt;
            dr = dr < 0 ? 0 : dr;
            for (int k = 0; k < 3; k++) {
                p->v[k] = (p->v[k] + s->accel[k] * dt) * dr;
                p->p[k] += p->v[k] * dt;
            }
            p->rot += p->spin * dt;
        }
        i++;
    }
    for (int k = 0; k < FX_NSETS; k++) {
        if (!fset[k].on || (one >= 0 && k != was))
            continue;
        bind(k);
    for (u32 ii = 0; ii < hdr->n_inst; ii++) {
        if (!inst_on[ii] || (one >= 0 && (int)ii != one))
            continue;
        const FxEff *e = &eff[inst[ii].eff];
        for (int r = 0; r < e->n_ref; r++) {
            EmitState *es = &emit[emit_first[ii] + r];
            int si = ref[e->first_ref + r].sys;
            const FxSys *s = &sys[si];
            if (s->total >= 0 && es->emitted >= (int)s->total)
                continue;
            es->timer += dt;
            if (es->timer < s->delay)
                continue;
            while (es->timer - s->delay >= s->interval) {
                es->timer -= s->interval;
                es->emitted++;
                for (int n = 0; n < s->per_emit && es->alive < s->max_alive; n++) {
                    if ((fx_gov_acc += fx_gov_spawn[gov_level & 3]) < 100)
                        continue;  /* (level 0: never) */
                    fx_gov_acc -= 100;
                    if (n_alive >= FX_MAX)
                        break;  /* pool full: spawn() would refuse, so count nothing */
                    es->alive++;
                    spawn(ii, si);
                }
            }
        }
    }
    }
    bind(was);
}

static int burst_left(int ii)
{
    for (int b = 0; b < FX_BURSTS; b++)
        if (bursts[b].t > 0 && bursts[b].set == cur_set && bursts[b].inst == ii)
            return 1;
    return 0;
}

/* instance ii of the bound set shown by its event / bonfire state */
static int inst_state(int ii)
{
    const FxInst *in = &inst[ii];
    if (in->flags & FXI_DYN)
        return shine_on && shine_on[ii] == 2;  /* placed and among the SHINE_ACTIVE nearest (fx_update) */
    if (!in->flags)
        return !(in->entity && dg_entity_hidden(in->entity));  /* Delete Map SFX (event.c) */
    int lv = ev_bonfire_fire(in->entity);  /* -1: not registered (2009[03] creates the fire) */
    if (in->flags & FXI_FIRE)
        return lv == (in->flags & 0xFF);
    if (in->flags & FXI_LIGHT)
        return lv >= 1;
    return burst_left(ii);
}

void fx_bonfire_burst(int entity, int n)
{
    int was = cur_set;
    for (int k = 0; k < FX_NSETS; k++) {
        if (!fset[k].on)
            continue;
        bind(k);
        for (u32 ii = 0; ii < hdr->n_inst; ii++) {
            if (inst[ii].entity != entity || inst[ii].flags != (FXI_BURST | n))
                continue;
            int b = 0;
            while (b < FX_BURSTS - 1 && bursts[b].t > 0 && !(bursts[b].set == k && bursts[b].inst == (int)ii))
                b++;
            bursts[b].set = k, bursts[b].inst = ii, bursts[b].t = FX_BURST_T;
            memset(&emit[emit_first[ii]], 0, (emit_first[ii + 1] - emit_first[ii]) * sizeof *emit);
            inst_on[ii] = 2;  /* on without the prewarm (fx_update) */
        }
    }
    bind(was);
}

/* ---- effect 90010, a rest's smoke: a sheet 2 m in front of the camera and larger than its view, for 3 s. Its texture
 * times itself twice, each layer going its own way (EffectCall 90010's multitexture): here three passes over the
 * picture, the first in the smoke's colour, the others darkening it, and one to brighten the whole. Its alpha and the
 * layers' speeds (screens a second) are live DSR's, its brightness is fitted to the mean of live DSR's picture ---- */
#define SMOKE_T 3.0f
#define SMOKE_W (0.9f * 640)   /* a tile of the texture on the screen */
#define SMOKE_H (0.87f * 448)
static float smoke_t = -1;

void fx_smoke(int on) { smoke_t = on ? 0 : -1; }

/* any loaded bonfire's: they share the texture */
static const GSTEXTURE *smoke_tex(void)
{
    const GSTEXTURE *t = NULL;
    const int was = cur_set;
    for (int k = 0; k < FX_SETS && !t; k++) {
        if (!fset[k].on)
            continue;
        bind(k);
        for (u32 i = 0; i < hdr->n_inst && !t; i++)
            if (inst[i].flags == (FXI_BURST | 1) && eff[inst[i].eff].n_ref)
                t = &gtex[sys[ref[eff[inst[i].eff].first_ref].sys].tex];
        t = t && t->Vram ? t : NULL;
    }
    bind(was);
    return t;
}

static void smoke_layer(GSGLOBAL *gs, const GSTEXTURE *t, float x, float y, u64 colour)
{
    x -= SMOKE_W * floorf(x / SMOKE_W) + SMOKE_W, y -= SMOKE_H * floorf(y / SMOKE_H) + SMOKE_H;
    for (float ty = y; ty < 448; ty += SMOKE_H)
        for (float tx = x; tx < 640; tx += SMOKE_W) {
            const float x0 = tx < 0 ? 0 : tx, y0 = ty < 0 ? 0 : ty, x1 = tx + SMOKE_W > 640 ? 640 : tx + SMOKE_W,
                        y1 = ty + SMOKE_H > 448 ? 448 : ty + SMOKE_H, ku = t->Width / SMOKE_W, kv = t->Height / SMOKE_H;
            if (x1 > x0 && y1 > y0)
                g2d_prim_sprite_texture(gs, t, R_HX(x0), y0, (x0 - tx) * ku, (y0 - ty) * kv, R_HX(x1), y1, (x1 - tx) * ku,
                                        (y1 - ty) * kv, 1, colour);
        }
}

void fx_smoke_draw(float dt)
{
    if (smoke_t < 0)
        return;
    const float s = smoke_t;
    smoke_t = s + dt < SMOKE_T ? s + dt : -1;
    const GSTEXTURE *t = smoke_tex();
    const float a = s < 2 / 3.0f ? 1.5f * s : s < 2 ? 1 : 1.5f * (1 - (s - 1.5f) / 1.5f);
    if (!t || a <= 0)
        return;
    const int fix = (int)(0x80 * (a < 1 ? a : 1));
    GSGLOBAL *gs = hud_gs();
    hud_begin();
    gs_primalpha(gs, GS_ALPHA_FIX(fix));
    smoke_layer(gs, t, 0.06f * 640 * s, 0.087f * 448 * s, GS_SETREG_RGBAQ(0x8D, 0x6F, 0x48, 0x80, 0));
    gs_primalpha(gs, GS_ALPHA_LAYER);
    smoke_layer(gs, t, 200 + 0.06f * 640 * s, 150 + 0.218f * 448 * s, GS_SETREG_RGBAQ(0x80, 0x80, 0x80, fix, 0));
    smoke_layer(gs, t, 410 - 0.06f * 640 * s, 290 + 0.218f * 448 * s, GS_SETREG_RGBAQ(0x80, 0x80, 0x80, fix, 0));
    /* all of it brighter by a part of itself (the texture's colour alone clips at white) */
    const float up = s < 0.5f ? 1 : s < 1.5f ? 1 - 0.4f * (s - 0.5f) : 0.6f - 0.4f * (s - 1.5f);
    gs_primalpha(gs, GS_ALPHA_GAIN((int)(up * fix)));
    g2d_prim_sprite(gs, 0, 0, R_HX(640), 448, 1, GS_SETREG_RGBAQ(0, 0, 0, 0x80, 0));
    hud_end();
}

void fx_update(float dt, V3 eye)
{
    int any = 0;
    for (int k = 0; k < FX_NSETS; k++)
        any |= fset[k].on;
    if (!any)
        return;
    unsigned t0 = ticks();
    if (dt > 0.1f)
        dt = 0.1f;
    clock += dt;
    int active = 0;
    if (shine_on) {  /* the SHINE_ACTIVE placed shines nearest the eye emit (inst_state reads 2) */
        const FxHeader *h = fset[FX_SHINE].hdr;
        float best[SHINE_ACTIVE];
        int bi[SHINE_ACTIVE], nb = 0;
        for (u32 ii = 0; ii < h->n_inst; ii++) {
            if (!shine_on[ii])
                continue;
            shine_on[ii] = 1, shine_t[ii] += dt;
            float dx = shine_inst[ii].pos[0] - eye.x, dy = shine_inst[ii].pos[1] - eye.y, dz = shine_inst[ii].pos[2] - eye.z;
            float d = dx * dx + dy * dy + dz * dz;
            if (nb == SHINE_ACTIVE && d >= best[nb - 1])
                continue;
            int k = nb < SHINE_ACTIVE ? nb++ : nb - 1;  /* (full: replaces the farthest) */
            for (; k > 0 && best[k - 1] > d; k--)  /* best[] ascending */
                best[k] = best[k - 1], bi[k] = bi[k - 1];
            best[k] = d, bi[k] = ii;
        }
        for (int k = 0; k < nb; k++)
            shine_on[bi[k]] = 2;
    }
    for (int k = 0; k < FX_NSETS; k++) {
        if (!fset[k].on)
            continue;
        bind(k);
    for (u32 ii = 0; ii < hdr->n_inst; ii++) {
        float dx = inst[ii].pos[0] - eye.x, dy = inst[ii].pos[1] - eye.y, dz = inst[ii].pos[2] - eye.z;
        int on = dx * dx + dy * dy + dz * dz < FX_RANGE * FX_RANGE && inst_state(ii);
        if (on && !inst_on[ii] && !(inst[ii].flags & FXI_BURST)) {  /* prewarm: one life of the longest system in 8 steps */
            inst_on[ii] = 1;
            const FxEff *e = &eff[inst[ii].eff];
            float warm = 0;
            for (int r = 0; r < e->n_ref; r++) {
                float l = sys[ref[e->first_ref + r].sys].life;
                warm = l < 30 && l > warm ? l : warm;
            }
            for (int n = 0; n < 8; n++)
                step(warm / 8, ii);
        }
        inst_on[ii] = on;
        active += on;
    }
    }
    bind(0);
    for (int b = 0; b < FX_BURSTS; b++)
        bursts[b].t -= dt;
    step(dt, -1);
    fx_stats.active = active;
    fx_stats.particles = n_alive;
    unsigned t1 = ticks();
    fx_stats.ms = (t1 - t0) / 294912.0f;
}

typedef struct { float z; int i; } Order;

/* sin / cos of a (any range), polynomial per quadrant, |error| < 0.0012: enough for a sprite's roll */
static void fast_sincos(float a, float *sn, float *cs)
{
    float q = a * 0.63661977f;  /* quarter turns */
    int k = (int)(q < 0 ? q - 1 : q);
    float x = (q - k) * 1.5707963f, x2 = x * x;
    float s0 = x * (1 - x2 * (0.16605f - x2 * 0.00761f)), c0 = 1 - x2 * (0.49670f - x2 * 0.03705f);
    switch (k & 3) {
    case 0: *sn = s0, *cs = c0; break;
    case 1: *sn = c0, *cs = -s0; break;
    case 2: *sn = -s0, *cs = -c0; break;
    default: *sn = -c0, *cs = s0; break;
    }
}

static int by_depth(const void *a, const void *b)
{
    float d = ((const Order *)b)->z - ((const Order *)a)->z;
    return d > 0 ? 1 : d < 0 ? -1 : 0;
}

/* FX_VU1: the VU1 batch being collected (one texture, mode and quad frame, <= VU1_FX_SYS curve tables) and the fog
 * terms */
static struct {
    GSTEXTURE *gt;
    const FxTex *tx;
    int mode, n, nsys, chain, orient;
    const float *tab[VU1_FX_SYS];
    float axes[8] __attribute__((aligned(16)));  /* oriented: the quad's world x / y axes */
    float fog[5];
    u64 fogcol, fogbase;
    float part[VU1_FX_N][4 * VU1_FX_PQW] __attribute__((aligned(16)));
} vb;
static int vu_drawn, vu_batches, vu_breaks[3], model_drawn;  /* breaks: texture / mode / quad frame, full, tables */

static void vu_flush(void)
{
    if (!vb.n)
        return;
    if (vb.n & 1) {  /* the program takes particles in pairs: a zero-size copy of the last one draws nothing */
        memcpy(vb.part[vb.n], vb.part[vb.n - 1], sizeof vb.part[0]);
        vb.part[vb.n][4] = vb.part[vb.n][5] = 0;
        vb.n++;
    }
    if (!vb.chain) {  /* the particle chain: camera constants, the main fog row, the program's layout */
        ot_open(OT_FX, OT_FX);
        vu1_map_fog(vb.fog[0], vb.fog[1], vb.fog[2], vb.fog[3]);
        vu1_fx_begin();
        vb.chain = 1;
    }
    float *pt, *b = vu1_fx_add(vb.gt, vb.mode, vb.fogcol, vb.n, vb.nsys, vb.tab, vb.orient ? vb.axes : NULL, &pt);
    if (b) {
        const FxTex *tx = vb.tx;
        int nf = tx->nframes ? tx->nframes : 1, fpr = tx->fpr ? tx->fpr : 1, rows = (nf + fpr - 1) / fpr;
        float cw = 1.0f / fpr, ch = 1.0f / rows, mu = 0.5f / vb.gt->Width, mv = 0.5f / vb.gt->Height;
        float du = cw - 2 * mu, dv = ch - 2 * mv;
        const float h[28] = {0, 0, 0, 0, cw, ch, 0.5f, 1.0f / fpr, mu - cw * 0.5f, mv, 0, (float)fpr,
                             du, dv, 0, vb.fog[4], du, 0, 0, 0, 0, dv, 0, 0, vb.fog[2], vb.fog[3], 0, 2048};
        memcpy(b, h, sizeof h);
        ((u32 *)b)[0] = vb.n, ((u32 *)b)[1] = vb.orient;
        memcpy(pt, vb.part, vb.n * sizeof vb.part[0]);
        vu_batches++;
    }
    vb.n = vb.nsys = 0;
}

/* p (system s of the bound set) to the VU1 batch. w = NULL: VU1 moves it from its spawn state (its instance is clear
 * of the near plane and the guard band); else w is where the EE moved it and c its view position, and 0 = not
 * VU1-safe (near plane / guard band, or a quad fixed in the effect frame), drawn by the EE path */
static int vu_add(const Particle *p, const FxSys *s, const float *w, V3 c, int mode)
{
    if (w) {
        float rad = (p->sx > p->sy ? p->sx : p->sy) * kmax[p->sys];  /* the largest half size its curves reach */
        V3 ext = v3(fabsf(c.x) + 1.42f * rad, fabsf(c.y) + 1.42f * rad, c.z - rad);  /* rolled corner <= sqrt 2 */
        if (s->orient || ext.z <= R_NEAR + 0.05f || !r_point_inside(&ext))
            return 0;
    }
    float t = p->age / p->life * (FX_CURVE - 1), rot = p->rot + (FX_CLOSED ? p->spin * p->age : 0);
    t = t < FX_CURVE - 1.0001f ? t : FX_CURVE - 1.0001f;
    int k0 = (int)t;
    if (s->rgba[k0][3] + (s->rgba[k0 + 1][3] - s->rgba[k0][3]) * (t - k0) < 1)
        return 1;  /* invisible at this age (as the EE path) */
    GSTEXTURE *gt = &gtex[s->tex];
    const float *tab = &vtab[VU1_FX_TABF * p->sys];
    float ax[8];
    if (s->orient) {  /* the instance frame (columns) times the system's quad axes, as the EE path */
        const float *F = inst[p->inst].frame;
        for (int k = 0; k < 3; k++) {
            ax[k] = F[k] * s->qx[0] + F[3 + k] * s->qx[1] + F[6 + k] * s->qx[2];
            ax[4 + k] = F[k] * s->qy[0] + F[3 + k] * s->qy[1] + F[6 + k] * s->qy[2];
        }
        ax[3] = ax[7] = 0;
    }
    int k = 0;
    while (k < vb.nsys && vb.tab[k] != tab)
        k++;
    int frame = s->orient != vb.orient || (s->orient && memcmp(ax, vb.axes, sizeof ax));
    if (vb.n && (gt != vb.gt || mode != vb.mode || frame || vb.n >= VU1_FX_N || k == VU1_FX_SYS)) {
        vu_breaks[gt != vb.gt || mode != vb.mode || frame ? 0 : vb.n >= VU1_FX_N ? 1 : 2]++;
        vu_flush(), k = 0;
    }
    if (k == vb.nsys)
        vb.tab[vb.nsys++] = tab;
    vb.gt = gt, vb.tx = &tex[s->tex], vb.mode = mode, vb.orient = s->orient != 0;
    if (s->orient)
        memcpy(vb.axes, ax, sizeof ax);
    const FxTex *tx = vb.tx;
    int nf = tx->nframes ? tx->nframes : 1;
    int fr = (int)(p->f0 + s->rate * p->age) % nf;
    fr = fr < 0 ? fr + nf : fr;
    rot -= 6.2831853f * (int)(rot * 0.15915494f);  /* the program's sin / cos take -pi..pi */
    rot = rot > 3.1415927f ? rot - 6.2831853f : rot < -3.1415927f ? rot + 6.2831853f : rot;
    float *q = vb.part[vb.n++];
    if (w) {  /* moved already: velocity and age 0 leave it where it is */
        q[0] = w[0], q[1] = w[1], q[2] = w[2];
        q[8] = q[9] = q[10] = q[11] = 0;
    } else {
        q[0] = p->p[0], q[1] = p->p[1], q[2] = p->p[2];
        q[8] = p->v[0], q[9] = p->v[1], q[10] = p->v[2], q[11] = p->age;
    }
    q[3] = 8 * k + t;
    q[4] = p->sx, q[5] = p->sy, q[6] = rot, q[7] = fr + 0.5f;
    vu_drawn++, model_drawn += s->model;
    return 1;
}

/* Instance classes for a frame (fx_draw): the sphere of irad around the instance's origin, in view space */
#define FXC_CULL 1  /* outside the view frustum: none of its particles can show */
#define FXC_VU 2    /* in front of the near plane and inside the guard band: VU1 moves and draws them */
#define FXC_NEAR 3  /* the rest: each particle moved and tested on the EE */
static float cull_tx, cull_ty, cull_kx, cull_ky;  /* half screen / focal, sqrt(1 + that^2) (fx_draw) */

static int inst_class(int ii)
{
    const FxInst *in = &inst[ii];
    float r = irad[ii];
    V3 c = r_view(v3(in->pos[0], in->pos[1], in->pos[2]));
    if (FX_CULL && (c.z + r < R_NEAR || fabsf(c.x) - cull_tx * c.z > r * cull_kx ||
                    fabsf(c.y) - cull_ty * c.z > r * cull_ky))
        return FXC_CULL;
    V3 ext = v3(fabsf(c.x) + r, fabsf(c.y) + r, c.z - r);  /* the bound's worst corner for the guard band */
    return FX_VU1 && ext.z > R_NEAR + 0.05f && r_point_inside(&ext) ? FXC_VU : FXC_NEAR;
}

void fx_kick(void)
{
    if (!vb.chain)
        return;
    /* gsKit draws after this chain with its own ALPHA / ZBUF / FOGCOL (as tri_list leaves them) */
    u64 zbuf = gs_zbuf(fx_gs, 0);
    const u64 r[6] = {fx_gs->PrimAlpha, GSR_ALPHA, zbuf, GSR_ZBUF, vb.fogbase, GSR_FOGCOL};
    vu1_gs_regs(3, r);
    ot_close();  /* frame.c sends it (src/ot.h) */
    vb.chain = 0;
}

static void drop_draw(void);
void fx_draw(void)
{
    bind(0);
    fx_frame++;
    if (!n_alive) {
        fx_stats.drawn = fx_stats.batches = fx_stats.vu1 = fx_stats.culled = fx_stats.model = 0;
        return;
    }
    unsigned t0 = ticks();
    static Order ord[FX_MAX];
    static V3 cen[FX_MAX];
    static float wpos[FX_MAX][3];  /* EE-moved particles: world position */
    static u8 moved[FX_MAX];       /* 1: VU1 moves it (FXC_VU), 0: moved on the EE (wpos, cen) */
    /* alpha blended: sorted far to near; additive (order-free) after them, bucketed by texture: few GS packets */
    static int head[FX_TEX_BUCKETS], next[FX_MAX];
    V3 eye, rt, up, fw;
    float focal_px, focal_y, zs;
    r_camera_basis(&eye, &rt, &up, &fw, &focal_px, &focal_y, &zs);
    cull_tx = R_SCREEN_W * 0.5f / focal_px, cull_ty = R_SCREEN_H * 0.5f / focal_y;
    cull_kx = sqrtf(1 + cull_tx * cull_tx), cull_ky = sqrtf(1 + cull_ty * cull_ty);
    for (int k = 0; k < FX_NSETS; k++)
        if (fset[k].on && fset[k].icls)
            memset(fset[k].icls, 0, fset[k].hdr->n_inst);
    int n = 0, culled = 0, nb = !hdr ? 0 : hdr->n_tex < FX_TEX_BUCKETS ? hdr->n_tex : FX_TEX_BUCKETS;  /* set 0's textures */
    for (int t = 0; t < nb; t++)
        head[t] = -1;
    for (int i = 0; i < n_alive; i++) {
        Particle *p = &pool[i];
        if (fset[p->set].gone)  /* its textures reclaimed (fx_vram_reclaim): not drawn until restore0 */
            continue;
        fset[p->set].drawn = fx_frame;  /* (culled ones too: one behind the camera is a turn away from drawing) */
        if (p->set != cur_set)
            bind(p->set);
        u8 *cl = &icls[p->inst];
        if (!*cl)
            *cl = inst_class(p->inst);
        if (*cl == FXC_CULL) {
            culled++;
            continue;
        }
        const FxSys *s = &sys[p->sys];
        float z = 0;
        if (*cl == FXC_VU && srad[p->sys] >= 0) {
            moved[i] = 1;
            if (s->blend) {  /* the sort key: its view depth (additive ones need no position at all) */
                float w[3];
                ppos(p, s, w);
                z = (w[0] - eye.x) * fw.x + (w[1] - eye.y) * fw.y + (w[2] - eye.z) * fw.z;
            }
        } else {
            moved[i] = 0;
            ppos(p, s, wpos[i]);
            V3 c = r_view(v3(wpos[i][0], wpos[i][1], wpos[i][2]));
            float rad = (p->sx > p->sy ? p->sx : p->sy) * kmax[p->sys] * 1.42f;
            if (c.z < R_NEAR - rad)
                continue;
            cen[i] = c, z = c.z;
        }
        int t = s->tex;
        if (s->blend || t >= nb || p->set)  /* other sets' additive ones: sorted by set and texture */
            ord[n].z = s->blend ? z : -1e6f - t - 256.0f * p->set, ord[n].i = i, n++;
        else
            next[i] = head[t], head[t] = i;
    }
    bind(0);
    qsort(ord, n, sizeof *ord, by_depth);
    for (int t = 0; t < nb; t++)
        for (int i = head[t]; i >= 0; i = next[i])
            ord[n].z = -1e6f - t, ord[n].i = i, n++;
    vu_drawn = vu_batches = model_drawn = 0;
    memset(vu_breaks, 0, sizeof vu_breaks);
    if (FX_VU1)
        r_get_fog(vb.fog, &vb.fogcol, &vb.fogbase);
    static ClipVert cv[FX_BATCH * 6];
    static float sc[FX_BATCH * 6][3];
    int nv = 0, cur_mode = 0, drawn = 0, batches = 0;
    GSTEXTURE *cur_gt = NULL;
    for (int o = 0; o <= n; o++) {
        int i = o < n ? ord[o].i : 0;
        const Particle *p = o < n ? &pool[i] : 0;
        if (p && p->set != cur_set)
            bind(p->set);
        const FxSys *s = p ? &sys[p->sys] : 0;
        int mode = s ? (R_BLEND | (s->blend ? R_FOG : R_ADD)) : 0;
        /* (flushed while there is no room for one more quad: FX_QCLIP polygons add 3 vertices a triangle) */
        if (nv && (!p || &gtex[s->tex] != cur_gt || mode != cur_mode || nv > FX_BATCH * 6 - 6)) {
            r_tri_list(cur_gt, cur_mode, nv, cv, (const float (*)[3])sc);
            nv = 0, batches++;
        }
        if (!p)
            break;
        int vmode = s->blend ? VU1_FX_FOG : VU1_FX_ADD;
        if (FX_VU1 && vu_add(p, s, moved[i] ? NULL : wpos[i], moved[i] ? v3(0, 0, 0) : cen[i], vmode))
            continue;
        cur_mode = mode, cur_gt = &gtex[s->tex];
        /* curves at the particle's age */
        float t = p->age / p->life * (FX_CURVE - 1);
        int k0 = (int)t;
        k0 = k0 > FX_CURVE - 2 ? FX_CURVE - 2 : k0;
        float f = t - k0;
        float kx = s->kx[k0] + (s->kx[k0 + 1] - s->kx[k0]) * f, ky = s->ky[k0] + (s->ky[k0 + 1] - s->ky[k0]) * f;
        float col[4];
        for (int c = 0; c < 4; c++)
            col[c] = s->rgba[k0][c] + (s->rgba[k0 + 1][c] - s->rgba[k0][c]) * f;
        if (col[3] < 1)
            continue;
        float hx = p->sx * kx, hy = p->sy * ky, cr = 1, sr = 0;
        if ((hx > hy ? hx : hy) * focal_px > 1.5f * cen[i].z)  /* roll only matters above ~1.5 px */
            fast_sincos(p->rot + (FX_CLOSED ? p->spin * p->age : 0), &sr, &cr);
        /* flipbook cell */
        const FxTex *tx = &tex[s->tex];
        int nf = tx->nframes ? tx->nframes : 1, fpr = tx->fpr ? tx->fpr : 1, rows = (nf + fpr - 1) / fpr;
        int fr = (int)(p->f0 + s->rate * p->age) % nf;
        fr = fr < 0 ? fr + nf : fr;
        float cw = (float)tx->w / fpr, ch = (float)tx->h / rows;
        float u0 = (fr % fpr) * cw, v0 = (fr / fpr) * ch;
        const float qx[4] = {-1, 1, 1, -1}, qy[4] = {1, 1, -1, -1};
        ClipVert q[4];
        float qs[4][3], s0[3], s1[3];
        V3 c = cen[i];
        /* pulled toward the camera by its own half size, same screen size, so the quad is not cut by the surface it
         * rises from (bonfire ash). ASSUMED stand-in for DSR's per-pixel depth handling, TECH_DEBT fx-5 */
        float bias = hx > hy ? hx : hy, kz = c.z - bias > R_NEAR + 0.05f ? (c.z - bias) / c.z : 1;
        c = v3scale(c, kz), hx *= kz, hy *= kz;
        /* the corners share the centre's view depth: screen = centre + offset x pixels per metre */
        V3 ext = v3(fabsf(c.x) + 1.42f * hx, fabsf(c.y) + 1.42f * hy, c.z);  /* rolled unit corner <= sqrt 2 */
        int inside = r_point_inside(&ext);
        if (inside) {
            V3 c1 = v3(c.x + 1, c.y + 1, c.z);
            r_view_to_screen(&c, s0);
            r_view_to_screen(&c1, s1);
            s1[0] -= s0[0], s1[1] -= s0[1];
        }
        for (int j = 0; j < 4; j++) {
            /* roll first, then the size: corner = diag(hx, hy) x Rot(roll) x unit corner, as DSR's
             * FRPG_Sfx_SimpleSprite*_Particle.vpo with cb0 c38.x = 0 (every captured fire draw, Firelink + Burg
             * RenderDoc): a rolled tall flame stays tall (a sheared quad). Size-then-roll laid rolled flames on
             * their side (the "horizontal fires") */
            float ox = (qx[j] * cr - qy[j] * sr) * hx, oy = (qx[j] * sr + qy[j] * cr) * hy;
            q[j] = (ClipVert){c.x + ox, c.y + oy, c.z, u0 + (qx[j] > 0 ? cw - 0.5f : 0.5f),
                              v0 + (qy[j] > 0 ? 0.5f : ch - 0.5f), col[0], col[1], col[2], col[3]};
            if (inside)
                qs[j][0] = s0[0] + ox * s1[0], qs[j][1] = s0[1] + oy * s1[1], qs[j][2] = s0[2];
        }
        if (s->orient) {
            /* fixed in the effect frame (FFX Orientation 2: the fog-wall sheets, FUN_1411848b0): each corner at
             * its own world point, the instance frame (columns) times the system's quad axes */
            const float *F = inst[p->inst].frame, *pw = wpos[i];
            float ax[3], ay[3];
            for (int k = 0; k < 3; k++) {
                ax[k] = F[k] * s->qx[0] + F[3 + k] * s->qx[1] + F[6 + k] * s->qx[2];
                ay[k] = F[k] * s->qy[0] + F[3 + k] * s->qy[1] + F[6 + k] * s->qy[2];
            }
            hx = p->sx * kx, hy = p->sy * ky;
            inside = 1;
            for (int j = 0; j < 4; j++) {
                float ox = (qx[j] * cr - qy[j] * sr) * hx, oy = (qx[j] * sr + qy[j] * cr) * hy;
                V3 w = v3(pw[0] + ox * ax[0] + oy * ay[0], pw[1] + ox * ax[1] + oy * ay[1],
                          pw[2] + ox * ax[2] + oy * ay[2]);
                V3 v = r_view(w);
                q[j].x = v.x, q[j].y = v.y, q[j].z = v.z;
                if (v.z <= R_NEAR + 0.05f || !r_point_inside(&v))
                    inside = 0;
                else
                    r_view_to_screen(&v, qs[j]);
            }
        }
        drawn++, model_drawn += s->model;
        if (!inside && FX_QCLIP && !s->orient && c.z >= R_NEAR) {
            /* FX_QCLIP: past the guard band only. The corners share one view depth (camera-facing quads; the
             * orient-2 sheets have their own), so the guard planes cut the quad as a flat polygon: clipped once (not
             * as two triangles), projected per vertex, and drawn in this batch instead of its own GS packets */
            ClipVert pb[2][12];
            int pn = 4, cur = 0;
            memcpy(pb[0], q, sizeof q);
            float lim = r_guard_k() * 0.98f * c.z;
            for (int pl = 0; pl < 4 && pn >= 3; pl++) {
                ClipVert *in = pb[cur], *out = pb[cur ^ 1];
                int m = 0;
                for (int k = 0; k < pn; k++) {
                    const ClipVert *a = &in[k], *b = &in[(k + 1) % pn];
                    float da = pl == 0 ? lim - a->x : pl == 1 ? lim + a->x : pl == 2 ? lim - a->y : lim + a->y;
                    float db = pl == 0 ? lim - b->x : pl == 1 ? lim + b->x : pl == 2 ? lim - b->y : lim + b->y;
                    if (da >= 0 && m < 12)
                        out[m++] = *a;
                    if ((da >= 0) != (db >= 0) && m < 12) {
                        float w = da / (da - db);
                        const float *fa = &a->x, *fb = &b->x;
                        float *fo = &out[m].x;
                        for (int e = 0; e < 9; e++)
                            fo[e] = fa[e] + (fb[e] - fa[e]) * w;
                        m++;
                    }
                }
                pn = m, cur ^= 1;
            }
            if (pn < 3)
                continue;
            if (nv + 3 * (pn - 2) > FX_BATCH * 6) {
                r_tri_list(cur_gt, cur_mode, nv, cv, (const float (*)[3])sc);
                nv = 0, batches++;
            }
            float ps[12][3];
            for (int k = 0; k < pn; k++) {
                V3 v = v3(pb[cur][k].x, pb[cur][k].y, pb[cur][k].z);
                r_view_to_screen(&v, ps[k]);
            }
            for (int k = 1; k + 1 < pn; k++) {
                const int t3[3] = {0, k, k + 1};
                for (int j = 0; j < 3; j++) {
                    cv[nv] = pb[cur][t3[j]];
                    memcpy(sc[nv], ps[t3[j]], sizeof sc[nv]);
                    nv++;
                }
            }
            continue;
        }
        if (!inside) {  /* near the camera: clipped triangles, own packets */
            r_tri_clip(&gtex[s->tex], &q[0], &q[1], &q[2], 0, mode);
            r_tri_clip(&gtex[s->tex], &q[0], &q[2], &q[3], 0, mode);
            continue;
        }
        static const int tri[6] = {0, 1, 2, 0, 2, 3};
        for (int j = 0; j < 6; j++) {
            cv[nv] = q[tri[j]];
            memcpy(sc[nv], qs[tri[j]], sizeof sc[nv]);
            nv++;
        }
    }
    bind(0);
    vu_flush();
    if (shine_on && drops.n)
        drop_draw();
    fx_stats.drawn = drawn + vu_drawn;
    fx_stats.batches = batches + vu_batches;
    fx_stats.vu1 = vu_drawn;
    fx_stats.culled = culled;
    fx_stats.model = model_drawn;
    for (int k = 0; k < 3; k++)
        fx_stats.vu1_breaks[k] = vu_breaks[k];
    unsigned t1 = ticks();
    fx_stats.ms_draw = (t1 - t0) / 294912.0f;
    fx_stats.ms += fx_stats.ms_draw;
}

/* The dropped items' models (live DSR 2026-12-29, effects 99040 .. 99044): additive, turning once every 3 s, rising
 * 0.1 m and sinking back in the same time, in a faint glow. The way round is ASSUMED */
static void drop_draw(void)
{
    static V3 vw[DROP_VERTS];
    static float vs[DROP_VERTS][3];
    static u8 in[DROP_VERTS];
    static u8 uv[FX_BATCH * 6][2];
    static float sc[FX_BATCH * 6][3];
    const FxSet *f = &fset[FX_SHINE];
    GSTEXTURE *t = f->gtex ? &f->gtex[f->hdr->n_tex - 1] : NULL;
    for (u32 ii = 0; t && ii < f->hdr->n_inst; ii++) {
        const int k = (int)shine_inst[ii].eff - DROP_EFF;
        if (shine_on[ii] != 2 || k < 0 || k >= (int)drops.n || drops.m[k].nv > DROP_VERTS)
            continue;
        const DropModel *m = &drops.m[k];
        const float *p = shine_inst[ii].pos, ph = fmodf(shine_t[ii], 3.0f) / 3.0f;
        const float a = ph * 2 * (float)M_PI, cs = cosf(a) / 4096, sn = sinf(a) / 4096;
        const float up = p[1] + 0.1f * (ph < 0.5f ? 2 * ph : 2 - 2 * ph);
        V3 mid = r_view(v3(p[0], p[1] + 0.25f, p[2]));
        if (mid.z < R_NEAR - 1 || mid.z > FX_RANGE)
            continue;
        /* the glow: 0.75 .. 1 of its light, every 0.2 s */
        const float g = 128 * (0.753f + 0.247f * (1 - fabsf(fmodf(shine_t[ii], 0.2f) / 0.1f - 1))), h = m->glow;
        ClipVert q[4];
        for (int j = 0; j < 4; j++) {
            const int r = j == 1 || j == 2, b = j >= 2;
            q[j] = (ClipVert){mid.x + (r ? h : -h), mid.y + (b ? -h : h), mid.z, 64.5f + (r ? 31 : 0), 96.5f + (b ? 31 : 0),
                              g, g, g, 128};
        }
        r_tri_clip(t, &q[0], &q[1], &q[2], 0, R_BLEND | R_ADD);
        r_tri_clip(t, &q[0], &q[2], &q[3], 0, R_BLEND | R_ADD);
        const DropVert *v = drops.v + m->v0;
        for (int j = 0; j < m->nv; j++) {
            vw[j] = r_view(v3(p[0] + v[j].x * cs + v[j].z * sn, up + v[j].y / 4096.0f, p[2] - v[j].x * sn + v[j].z * cs));
            if ((in[j] = vw[j].z > R_NEAR + 0.05f && r_point_inside(&vw[j])))
                r_view_to_screen(&vw[j], vs[j]);
        }
        int nv = 0;
        for (const u16 *i = drops.i + m->i0, *e = i + m->ni; i < e; i += 3) {
            /* a corner nearer than the near plane or past the guard band (far outside the screen): not worth clipping */
            if (!in[i[0]] || !in[i[1]] || !in[i[2]] || r_backface(vs[i[0]], vs[i[1]], vs[i[2]]))
                continue;
            for (int j = 0; j < 3; j++, nv++)
                uv[nv][0] = v[i[j]].u, uv[nv][1] = v[i[j]].v, memcpy(sc[nv], vs[i[j]], sizeof sc[nv]);
            if (nv == FX_BATCH * 6)
                r_tri_add(t, nv, (const u8 (*)[2])uv, (const float (*)[3])sc), nv = 0;
        }
        if (nv)
            r_tri_add(t, nv, (const u8 (*)[2])uv, (const float (*)[3])sc);
    }
}

void fx_char_light(V3 pos, float amb[3])
{
    for (int k = 0; k < FX_NSETS; k++) {
        if (!fset[k].on)
            continue;
        bind(k);
    for (u32 ii = 0; ii < hdr->n_inst; ii++) {
        const FxEff *e = &eff[inst[ii].eff];
        if (e->n_light && !inst_state(ii))  /* an unlit bonfire's light, a burst that is over */
            continue;
        for (int l = 0; l < e->n_light; l++) {
            const FxLight *L = &light[e->first_light + l];
            float w[3];
            frame_apply(&inst[ii], L->off, w);
            float dx = inst[ii].pos[0] + w[0] - pos.x, dy = inst[ii].pos[1] + w[1] - pos.y - 1.0f,
                  dz = inst[ii].pos[2] + w[2] - pos.z;  /* character centre ~1 m above the feet */
            float d = sqrtf(dx * dx + dy * dy + dz * dz);
            if (d >= L->radius)
                continue;
            float a = (L->radius - d) / (L->radius - L->begin);
            a = a > 1 ? 1 : a * a * a;  /* DSR: saturate(((end - d) / (end - begin))^3) */
            float ph = fmodf(clock / (L->period > 0 ? L->period : 1), 1.0f) * FX_CURVE;
            int k0 = (int)ph % FX_CURVE, k1 = (k0 + 1) % FX_CURVE;
            float f = ph - (int)ph;
            for (int c = 0; c < 3; c++)
                amb[c] += a * (L->amb[k0][c] + (L->amb[k1][c] - L->amb[k0][c]) * f);  /* map_char_light units */
        }
    }
    }
    bind(0);
}

int fx_lights(FxLightOut *out, int max)
{
    int n = 0;
    for (int k = 0; k < FX_NSETS; k++) {
        if (!fset[k].on)
            continue;
        bind(k);
    for (u32 ii = 0; ii < hdr->n_inst && n < max; ii++) {
        const FxEff *e = &eff[inst[ii].eff];
        if (!e->n_light || !inst_state(ii))  /* an unlit bonfire's light, a burst that is over */
            continue;
        for (int l = 0; l < e->n_light && n < max; l++) {
            const FxLight *L = &light[e->first_light + l];
            float w[3];
            frame_apply(&inst[ii], L->off, w);
            if (!(L->radius > L->begin))
                continue;
            FxLightOut *o = &out[n++];
            for (int c = 0; c < 3; c++)
                o->pos[c] = inst[ii].pos[c] + w[c];
            o->begin = L->begin, o->end = L->radius;
            float ph = fmodf(clock / (L->period > 0 ? L->period : 1), 1.0f) * FX_CURVE;
            int k0 = (int)ph % FX_CURVE, k1 = (k0 + 1) % FX_CURVE;
            float f = ph - (int)ph;
            for (int c = 0; c < 3; c++)
                o->rgb[c] = L->amb[k0][c] + (L->amb[k1][c] - L->amb[k0][c]) * f;
        }
    }
    }
    bind(0);
    return n;
}

/* Treasure shine (exe FUN_1403f89b0): set FX_SHINE from menu.pak shine.bin (tools/export_effects.py --shine), its
 * textures resident (~54 KB VRAM), its instances placed by src/pickup.c */
int fx_shine_init(GSGLOBAL *gs, const void *blob, unsigned size)
{
    int was = cur_set, r;
    fx_gs = gs;
    bind(FX_SHINE);
    r = load_set(gs, blob, 1);
    if (r) {  /* keep the tables (everything before the pixels) in a writable copy: the blob can go */
        u32 keep = size;
        for (u32 i = 0; i < hdr->n_tex; i++)
            keep = tex[i].clut < keep ? tex[i].clut : keep, keep = tex[i].pix < keep ? tex[i].pix : keep;
        u8 *t = memalign(16, keep);
        shine_on = calloc(hdr->n_inst ? hdr->n_inst : 1, 1);
        shine_t = calloc(hdr->n_inst ? hdr->n_inst : 1, sizeof *shine_t);
        if (!t || !shine_on || !shine_t) {
            free(t), free(shine_on), free(shine_t), shine_on = NULL, shine_t = NULL;
            free_tex();
            r = 0;
        } else {
            memcpy(t, blob, keep);
            hdr = (const FxHeader *)t;
            tex = (const FxTex *)(t + hdr->off_tex), sys = (const FxSys *)(t + hdr->off_sys);
            eff = (const FxEff *)(t + hdr->off_eff), ref = (const FxRef *)(t + hdr->off_ref);
            shine_inst = (FxInst *)(t + hdr->off_inst), inst = shine_inst;
            light = (const FxLight *)(t + hdr->off_light);
            if (hdr->off_model) {
                drops.n = *(const u32 *)(t + hdr->off_model);
                drops.m = (const DropModel *)(t + hdr->off_model + 4);
                drops.v = (const DropVert *)(drops.m + drops.n);
                const DropModel *l = &drops.m[drops.n - 1];
                drops.i = (const u16 *)(drops.v + l->v0 + l->nv);
            }
        }
    }
    if (!r)
        hdr = 0;
    fset[FX_SHINE].on = r;
    bind(was);
    printf("DSRPROTO fx: shine %s\n", r ? "on" : "off");
    return r;
}

int fx_shine_add(int effect, const float pos[3])
{
    const FxHeader *h = fset[FX_SHINE].hdr;
    for (u32 ii = 0; shine_on && ii < h->n_inst; ii++)
        if (!shine_on[ii] && shine_inst[ii].eff == effect) {
            memcpy(shine_inst[ii].pos, pos, sizeof shine_inst[ii].pos);
            shine_on[ii] = 1, shine_t[ii] = 0;
            return ii;
        }
    return -1;
}

void fx_shine_del(int h)
{
    if (!shine_on || h < 0 || h >= (int)fset[FX_SHINE].hdr->n_inst || !shine_on[h])
        return;
    shine_on[h] = 0;
    for (int i = 0; i < n_alive;)  /* its particles go now (DSR deletes the slot's SFX on pickup) */
        if (pool[i].set == FX_SHINE && pool[i].inst == h)
            pool[i] = pool[--n_alive];
        else
            i++;
    FxSet *c = &fset[FX_SHINE];
    if (cur_set == FX_SHINE)
        c->emit = emit, c->emit_first = emit_first, c->inst_on = inst_on;
    memset(&c->emit[c->emit_first[h]], 0, (c->emit_first[h + 1] - c->emit_first[h]) * sizeof *c->emit);
    c->inst_on[h] = 0;
}

int fx_shine_count(void)
{
    int n = 0;
    for (u32 ii = 0; shine_on && ii < fset[FX_SHINE].hdr->n_inst; ii++)
        n += shine_on[ii] != 0;
    return n;
}
