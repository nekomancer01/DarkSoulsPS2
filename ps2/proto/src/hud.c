#include <kernel.h>
#include <math.h>
#include <string.h>
#include <stdio.h>
#include "enemy.h"
#include "g2d.h"
#include "hud.h"
#include "bonfire.h"
#include "render.h"
#include "progress.h"
#include "event.h"
#include "chrstat.h"
#include "drb.h"
#include "items.h"
#include "menu.h"
#include "chunk.h"
#include "combat.h"
#include "placename.h"

static void slots_init(void);  /* the HUD slots' icon textures (below) */

/* menu.bin: a chunk file 'MENU' (tools/export_menu.py), read in place */
typedef struct {
    unsigned atlases, sprites, glyphs, layout, strings, grads;  /* grads: GouraudRect corners (layout sprite -2 - k) */
    unsigned short font_h, icon0;
} MenuHeader;  /* MHDR v1 */
typedef struct { unsigned w, h, clut, pix; } AtlasEntry;  /* ATLS v1: clut / pix offsets into TEXL */
typedef struct { unsigned short atlas, u, v, w, h, pad; } Sprite;
typedef struct { unsigned short u, v, w, h; short pre, adv; } Glyph;
typedef struct { short sprite, x, y, w, h; unsigned char r, g, b, a; } LayoutEntry;

/* Bar length grows with the maximum like DSR's; the DRB frame is the length at these caps (DS1 limits) */
#define HP_CAP 1900.0f
#define SP_CAP 160.0f
/* HUD sprites write the nearest Z (Z test off): main.c's far depth of field blurs pixels by their Z and must leave
 * the HUD sharp wherever it lies over the distance */
#define HUD_Z 0xFFFF

static GSGLOBAL *gs;
static const MenuHeader *hdr;
static const unsigned char *strs;  /* STRS: u32 offset per string into itself, then the strings */
static const Sprite *spr;
static const Glyph *gly;
static const unsigned char *grad;  /* 16 B per gradient: r, g, b, a of the top left, top right, bottom right, bottom left */
static HudRect lay[HUD_LAYOUT_COUNT];
static const unsigned short (*state_pic)[2];  /* STAT: SpEffect icon id, its sprite */
static unsigned nstate_pic;
static GSTEXTURE atlas[2];
static int ok;
static const char *fail = "MENU.PAK MISSING";  /* why hud_init failed, shown instead of the HUD */
static float died_t;

int hud_init(GSGLOBAL *g, const void *menu_bin, unsigned size)
{
    gs = g;
    if (!menu_bin)
        return -1;
    fail = "MENU.BIN BAD";
    ChunkFile f;
    unsigned n[9];
    if (!chunk_open(&f, menu_bin, size, CHUNK_ID('M', 'E', 'N', 'U'), "menu.bin"))
        return -1;
    hdr = chunk_get(&f, CHUNK_ID('M', 'H', 'D', 'R'), 1, &n[0]);
    const AtlasEntry *ae = chunk_get(&f, CHUNK_ID('A', 'T', 'L', 'S'), 1, &n[1]);
    const unsigned char *texl = chunk_get(&f, CHUNK_ID('T', 'E', 'X', 'L'), 1, &n[2]);
    spr = chunk_get(&f, CHUNK_ID('S', 'P', 'R', 'T'), 1, &n[3]);
    gly = chunk_get(&f, CHUNK_ID('G', 'L', 'Y', 'P'), 1, &n[4]);
    const LayoutEntry *le = chunk_get(&f, CHUNK_ID('L', 'A', 'Y', 'T'), 1, &n[5]);
    grad = chunk_get(&f, CHUNK_ID('G', 'R', 'A', 'D'), 1, &n[6]);
    strs = chunk_get(&f, CHUNK_ID('S', 'T', 'R', 'S'), 1, &n[7]);
    state_pic = chunk_get(&f, CHUNK_ID('S', 'T', 'A', 'T'), 1, &n[8]), nstate_pic = n[8] / sizeof *state_pic;
    if (!state_pic || !hdr || !ae || !texl || !spr || !gly || !le || !grad || !strs || n[0] != sizeof *hdr || hdr->atlases != 2 ||
        hdr->glyphs < 95 || n[4] != hdr->glyphs * sizeof *gly || hdr->layout != HUD_LAYOUT_COUNT || hdr->strings != STR_COUNT || n[1] != 2 * sizeof *ae ||
        n[3] != hdr->sprites * sizeof *spr || n[5] != hdr->layout * sizeof *le || n[6] != 16 * hdr->grads ||
        n[7] < 4 * hdr->strings) {
        hdr = NULL;
        return -1;
    }
    fail = "HUD VRAM FULL";
    for (int i = 0; i < HUD_LAYOUT_COUNT; i++)
        lay[i] = (HudRect){le[i].sprite, le[i].x, le[i].y, le[i].w, le[i].h, le[i].r, le[i].g, le[i].b, le[i].a};
    FlushCache(0);
    for (int i = 0; i < 2; i++) {
        GSTEXTURE *t = &atlas[i];
        memset(t, 0, sizeof *t);
        t->Width = ae[i].w;
        t->Height = ae[i].h;
        t->PSM = GS_PSM_T8;
        t->ClutPSM = GS_PSM_CT32;
        t->ClutStorageMode = GS_CLUT_STORAGE_CSM1;
        t->Mem = (u32 *)(texl + ae[i].pix);
        t->Clut = (u32 *)(texl + ae[i].clut);
        t->Filter = GS_FILTER_LINEAR;
        /* V6 block allocator; the CLUTs stay CT32 (V5 does not apply: HUD sprites and glyphs blend with soft alpha) */
        t->Vram = r_vram_tex(gs, t->Width, t->Height, t->PSM, GSO_UI);
        t->VramClut = r_vram_clut(gs, t->ClutPSM, GSO_UI);
        if (t->Vram == GSKIT_ALLOC_ERROR || t->VramClut == GSKIT_ALLOC_ERROR)
            return -1;
        g2d_tex_upload(gs, t);
    }
    ok = 1;
    slots_init();
    placename_init();
    return 0;
}

GSGLOBAL *hud_gs(void) { return gs; }

const char *hud_string(int s)
{
    if (!ok || s < 0 || s >= STR_COUNT)
        return "";
    return (const char *)(strs + ((const unsigned *)strs)[s]);
}

int hud_icon(int kit) { return hdr ? hdr->icon0 + kit : -1; }
int hud_line_height(void) { return ok ? hdr->font_h : 8; }

static u64 rgba(int r, int g, int b, int a) { return GS_SETREG_RGBAQ(r, g, b, a, 0); }

void hud_sprite(int s, float x, float y, float w, float h, int r, int g, int b, int a)
{
    if (!ok || s < 0 || (unsigned)s >= hdr->sprites)
        return;
    const Sprite *p = &spr[s];
    /* half-texel inset: bilinear filtering must not pull in the 1-texel gap around each atlas piece */
    g2d_prim_sprite_texture(gs, &atlas[p->atlas], R_HX(x), y, p->u + 0.5f, p->v + 0.5f, R_HX(x + w), y + h,
                              p->u + p->w - 0.5f, p->v + p->h - 0.5f, HUD_Z, rgba(r, g, b, a));
}

void hud_fill(float x, float y, float w, float h, int r, int g, int b, int a)
{
    g2d_prim_sprite(gs, R_HX(x), y, R_HX(x + w), y + h, HUD_Z, rgba(r, g, b, a));
}

void hud_hole(float x, float y, float w, float h)
{
    g2d_prim_sprite(gs, R_HX(x), y, R_HX(x + w), y + h, 0, rgba(0, 0, 0, 0));
}

void hud_solid_depth(int on)
{
    gs->Test->AFAIL = on;  /* (a failed alpha test: the colour alone) */
    gs_test(gs, on ? GS_ATEST_ON : GS_ATEST_OFF);
}

void hud_gradient(float x, float y, float w, float h, const unsigned char c[16], int a)
{
    /* DRB GouraudRect: corners TL, TR, BR, BL; the strip runs TL, TR, BL, BR */
    u64 k[4];
    for (int i = 0; i < 4; i++)
        k[i] = rgba(c[4 * i], c[4 * i + 1], c[4 * i + 2], c[4 * i + 3] * a >> 7);
    g2d_prim_quad_gouraud(gs, R_HX(x), y, R_HX(x + w), y, R_HX(x), y + h, R_HX(x + w), y + h, HUD_Z,
                            k[0], k[1], k[3], k[2]);
}

static void draw_layout(int i, int a)
{
    const HudRect *e = &lay[i];
    if (e->sprite >= 0)
        hud_sprite(e->sprite, e->x, e->y, e->w, e->h, 0x80, 0x80, 0x80, a);
    else if (e->sprite <= -2 && (unsigned)(-2 - e->sprite) < hdr->grads)
        hud_gradient(e->x, e->y, e->w, e->h, grad + 16 * (-2 - e->sprite), a);
    else
        hud_fill(e->x, e->y, e->w, e->h, e->r, e->g, e->b, e->a * a / 0x80);
}

void hud_layout(int i, int a) { draw_layout(i, a); }

void hud_name_send(const void *pix, int w, int h)
{
    const Sprite *p = &spr[lay[HUD_NAME_TEXT].sprite];
    if (ok && w <= p->w && h <= p->h)
        drb_tex_send(pix, p->u, p->v, w, h, atlas[p->atlas].Vram, GS_PSM_T8, atlas[p->atlas].TBW);
}

void hud_name(float x, float y, int w, int h, int a)
{
    const Sprite *p = &spr[lay[HUD_NAME_TEXT].sprite];
    if (ok)
        g2d_prim_sprite_texture(gs, &atlas[p->atlas], R_HX(x), y, p->u + 0.5f, p->v + 0.5f, R_HX(x + w), y + h,
                                p->u + w - 0.5f, p->v + h - 0.5f, HUD_Z, rgba(0x80, 0x80, 0x80, a));
}

/* PS2 face buttons for prompts and key guides (hud.h HUD_BTN_*): DSR's PC files carry keyboard / pad prompts in
 * neither menu.tpf nor the fonts, so the symbols are drawn: a dark round plate with the symbol in its usual colour
 * (Triangle green, Circle red, Cross blue, Square pink). Size = the text line height, a small gap after. */
#define BTN_GAP 4.0f
static float btn_size(void) { return ok ? gly['A' - 32].h : 20; }

static void thick_line(float x0, float y0, float x1, float y1, float t, u64 c)
{
    float dx = x1 - x0, dy = y1 - y0, l = sqrtf(dx * dx + dy * dy);
    if (l <= 0)
        return;
    float nx = -dy / l * t * 0.5f, ny = dx / l * t * 0.5f;
    g2d_prim_quad(gs, R_HX(x0 + nx), y0 + ny, R_HX(x1 + nx), y1 + ny, R_HX(x0 - nx), y0 - ny, R_HX(x1 - nx), y1 - ny,
                    HUD_Z, c);
}

void hud_button(float x, float y, float h, int btn, int a)
{
    if (!gs)
        return;
    float r = h * 0.5f, cx = x + r, cy = y + r, t = h * 0.11f;
    u64 plate = rgba(0x10, 0x10, 0x10, a * 3 / 4), ring = rgba(0x60, 0x60, 0x60, a);
    enum { SEG = 16 };
    for (int i = 0; i < SEG; i++) {  /* plate: a 16-sided disc and a thin rim */
        float a0 = i * 6.2831853f / SEG, a1 = (i + 1) * 6.2831853f / SEG;
        g2d_prim_triangle(gs, R_HX(cx), cy, R_HX(cx + r * cosf(a0)), cy + r * sinf(a0), R_HX(cx + r * cosf(a1)),
                            cy + r * sinf(a1), HUD_Z, plate);
        thick_line(cx + r * cosf(a0), cy + r * sinf(a0), cx + r * cosf(a1), cy + r * sinf(a1), 1.0f, ring);
    }
    float k = r * 0.52f;  /* symbol half size */
    switch (btn) {
    case HUD_BTN_CROSS: {
        u64 c = rgba(0x48, 0x70, 0x80, a);
        thick_line(cx - k, cy - k, cx + k, cy + k, t, c);
        thick_line(cx - k, cy + k, cx + k, cy - k, t, c);
        break;
    }
    case HUD_BTN_CIRCLE: {
        u64 c = rgba(0x80, 0x38, 0x38, a);
        for (int i = 0; i < SEG; i++) {
            float a0 = i * 6.2831853f / SEG, a1 = (i + 1) * 6.2831853f / SEG;
            thick_line(cx + k * cosf(a0), cy + k * sinf(a0), cx + k * cosf(a1), cy + k * sinf(a1), t, c);
        }
        break;
    }
    case HUD_BTN_TRIANGLE: {
        u64 c = rgba(0x38, 0x78, 0x58, a);
        float y0 = cy - k * 1.05f, y1 = cy + k * 0.75f, hx = k * 1.05f;
        thick_line(cx, y0, cx + hx, y1, t, c);
        thick_line(cx + hx, y1, cx - hx, y1, t, c);
        thick_line(cx - hx, y1, cx, y0, t, c);
        break;
    }
    case HUD_BTN_SQUARE: {
        u64 c = rgba(0x80, 0x50, 0x70, a);
        float q = k * 0.85f;
        thick_line(cx - q, cy - q, cx + q, cy - q, t, c);
        thick_line(cx + q, cy - q, cx + q, cy + q, t, c);
        thick_line(cx + q, cy + q, cx - q, cy + q, t, c);
        thick_line(cx - q, cy + q, cx - q, cy - q, t, c);
        break;
    }
    }
}

float hud_text_width(const char *s)
{
    float w = 0;
    for (; ok && *s; s++)
        if (*s >= 32 && *s < 127)
            w += gly[*s - 32].adv;
        else if (*s >= HUD_BTN_CROSS && *s <= HUD_BTN_SQUARE)
            w += btn_size() + BTN_GAP;
    return w;
}

float hud_text_ex(float x, float y, const char *s, int r, int g, int b, int a, int align, float sx, float sy)
{
    if (!ok)
        return 0;
    float w = hud_text_width(s) * sx;
    const u64 plain = rgba(r, g, b, a);
    u64 ink = plain;
    if (align)
        x -= w;
    for (; *s; s++) {
        if (*s >= HUD_BTN_CROSS && *s <= HUD_BTN_SQUARE) {  /* a button symbol in the text (hud.h) */
            float bh = btn_size() * sy;
            hud_button(x, y + (gly['A' - 32].h * sy - bh) * 0.5f, bh, *s, a);
            x += (btn_size() + BTN_GAP) * sx;
            continue;
        }
        if (*s >= HUD_S_BLUE[0] && *s <= HUD_S_PLAIN[0])
            ink = *s == HUD_S_BLUE[0] ? rgba(0, 75 >> 1, 0x80, a) : *s == HUD_S_RED[0] ? rgba(180 >> 1, 0, 0, a) : plain;
        if (*s < 32 || *s >= 127)
            continue;
        const Glyph *gl = &gly[*s - 32];
        if (*s != ' ')
            g2d_prim_sprite_texture(gs, &atlas[0], R_HX(x + gl->pre * sx), y, gl->u, gl->v,
                                      R_HX(x + (gl->pre + gl->w) * sx), y + gl->h * sy, gl->u + gl->w, gl->v + gl->h, HUD_Z,
                                      ink);
        x += gl->adv * sx;
    }
    return w;
}

static const u32 *help;      /* help.bin 'HELP' (tools/export_menu.py export_help): HIDX (id, offset into HTXT) */
static const char *help_txt;
static unsigned help_n;
void hud_help_init(const void *blob, unsigned size)
{
    ChunkFile f;
    unsigned n = 0, nt = 0;
    help = NULL;
    if (chunk_open(&f, blob, size, CHUNK_ID('H', 'E', 'L', 'P'), "help.bin") &&
        (help = chunk_get(&f, CHUNK_ID('H', 'I', 'D', 'X'), 1, &n)) &&
        !(help_txt = chunk_get(&f, CHUNK_ID('H', 'T', 'X', 'T'), 1, &nt)))
        help = NULL;
    help_n = n / 8;
}

const char *hud_help(int id)
{
    if (!help)
        return NULL;
    int lo = 0, hi = (int)help_n - 1;  /* rows sorted by id */
    while (lo <= hi) {
        int m = (lo + hi) / 2;
        u32 k = help[2 * m];
        if (k == (u32)id)
            return help_txt + help[2 * m + 1];
        if (k < (u32)id)
            lo = m + 1;
        else
            hi = m - 1;
    }
    return NULL;
}

/* DSR's place for it (live, 4:3): 300 of 640 wide, its top at 569 of 720 */
void hud_prompt(const char *a, const char *b)
{
    const int lh = hud_line_height();
    const float y = 569 * 448 / 720.0f, wa = hud_text_width(a), wb = b ? hud_text_width(b) : 0;
    const float w = fmaxf(300, fmaxf(wa, wb) + 40);
    hud_fill(320 - w / 2, y, w, lh * (b ? 2 : 1) + 12, 0, 0, 0, 0x60);  /* bonfire.c's prompt box */
    hud_text(320 - wa / 2, y + 6, a, 0x80, 0x80, 0x80, 0);
    if (b)
        hud_text(320 - wb / 2, y + 6 + lh, b, 0x80, 0x80, 0x80, 0);
}

void hud_note(const char *s, int alpha)  /* (live DSR, "Used Basement Key": the box 322-350, the text at 334 of 448) */
{
    const float wa = hud_text_width(s), w = fmaxf(300, wa + 40);
    hud_fill(320 - w / 2, 322, w, 28, 0, 0, 0, 0x60 * alpha / 0x80);
    hud_text_ex(320 - wa / 2, 335 - hud_line_height() / 2.0f, s, 0x80, 0x80, 0x80, alpha, 0, 1, 1);
}

float hud_text(float x, float y, const char *s, int r, int g, int b, int align)
{
    return hud_text_ex(x, y, s, r, g, b, 0x80, align, 1, 1);
}

void hud_begin(void)
{
    gs->PrimAlphaEnable = GS_SETTING_ON;
    gs_primalpha(gs, GS_ALPHA_MIX);
    gs_test(gs, GS_ATEST_OFF);
    gs_test(gs, GS_ZTEST_OFF);
}

void hud_end(void)
{
    gs->PrimAlphaEnable = GS_SETTING_OFF;
    gs_test(gs, GS_ZTEST_ON);
    gs_test(gs, GS_ATEST_ON);
}

/* One bar: frame and plate sized by max / cap, fill by cur / max, tinted */
static void bar(int bg, int plate, int fill, int frame, int end, int cur, int max, float cap, int r, int g, int b)
{
    const HudRect *fr = &lay[frame];
    float k = max / cap;
    k = k < 0.25f ? 0.25f : k > 1 ? 1 : k;
    float len = fr->w * k;
    draw_layout(bg, 0x80);
    const HudRect *pl = &lay[plate];
    hud_fill(pl->x, pl->y, len, pl->h, pl->r, pl->g, pl->b, pl->a);
    const HudRect *fi = &lay[fill];
    float f = max > 0 ? (cur > 0 ? cur : 0) / (float)max : 0;
    hud_sprite(fi->sprite, fi->x, fi->y, len * (f > 1 ? 1 : f), fi->h, r, g, b, 0x80);
    hud_sprite(fr->sprite, fr->x, fr->y, len, fr->h, 0x80, 0x80, 0x80, 0x80);
    const HudRect *en = &lay[end];
    hud_sprite(en->sprite, fr->x + len, en->y, en->w, en->h, 0x80, 0x80, 0x80, 0x80);
}

/* Slot icons of what is equipped / selected (right weapon, left weapon, quick item): from the item's card (items.h),
 * in one small VRAM texture per slot.
 * Until a slot's card arrived (or with no cards.bin) it shows the starting kit's icon from menu.bin as before. */
enum { SL_R, SL_L, SL_I, SL_N };
static struct { GSTEXTURE t; u32 want, have; int ok; } slot[SL_N];  /* item ids, 0 none */

static void slots_init(void)
{
    for (int i = 0; i < SL_N; i++) {
        GSTEXTURE *t = &slot[i].t;
        t->Width = t->Height = ITEM_ICON, t->TBW = 1, t->PSM = GS_PSM_T4, t->ClutPSM = GS_PSM_CT16;
        t->ClutStorageMode = GS_CLUT_STORAGE_CSM1, t->Filter = GS_FILTER_LINEAR;
        t->Vram = r_vram_tex(gs, ITEM_ICON, ITEM_ICON, GS_PSM_T4, GSO_UI);  /* 512 B + one block for the colours */
        t->VramClut = r_vram_lin(gs, 1, GSO_UI);
        slot[i].ok = t->Vram != GSKIT_ALLOC_ERROR && t->VramClut != GSKIT_ALLOC_ERROR;
    }
}

static void slots_step(void)
{
    for (int i = 0; i < SL_N; i++) {
        unsigned gen;
        const ItemCard *c = slot[i].ok && slot[i].want != slot[i].have ? item_cell_card(item_cell(slot[i].want), &gen) : 0;
        if (!c)
            continue;
        drb_icon_send(c, slot[i].t.Vram, 1, 0, 0, slot[i].t.VramClut);
        slot[i].have = slot[i].want;
        printf("hud: slot %d item %08x up\n", i, (unsigned)slot[i].have);
    }
}

static u32 slot_item(int i)
{
    if (i == SL_I) {
        u32 id = chr_stats.quick[chr_quick % 5].id;
        if (id == (ITEM_GOODS | ESTUS_ID) && prog.estus > 0)
            id = ITEM_GOODS | (ESTUS_ID + 1);  /* the filled flask's icon, as menu.c row_of */
        return id;
    }
    int h = i == SL_R ? HAND_R : HAND_L;
    return chr_stats.wep[h][chr_hand_slot[h] & 1].id;
}

static void slot_icon(int layout, int kit, int si)
{
    const HudRect *e = &lay[layout];
    /* the slot's icon box is portrait (DSR's 160x180 cells): square icon centred at the box's width */
    float s = e->w < e->h ? e->w : e->h;
    u32 id = slot_item(si);
    slot[si].want = id;
    if (!id)
        return;  /* empty slot: no icon */
    if (slot[si].have == slot[si].want) {
        const float px = ITEM_ICON;
        g2d_prim_icon(gs, &slot[si].t, R_HX(e->x + (e->w - s) / 2), e->y + (e->h - s) / 2, 0.5f, 0.5f,
                                  R_HX(e->x + (e->w - s) / 2 + s), e->y + (e->h - s) / 2 + s, px - 0.5f, px - 0.5f,
                                  HUD_Z, rgba(0x80, 0x80, 0x80, 0x80));
        return;
    }
    hud_sprite(hud_icon(kit), e->x + (e->w - s) / 2, e->y + (e->h - s) / 2, s, s, 0x80, 0x80, 0x80, 0x80);
}

/* Humanity counter (F20-02): FUN_1406753f0 updates it every frame. The number is min(humanity, 99) as two digits, the
 * tens always shown ("07"; FUN_140675760 shows humanNum_1<n / 10> and humanNum_0<n % 10>); while Hollow (chrType 8:
 * the exe's table 0x141a2b1e0 is 1 only there) the digits take MenuColorTableParam 60's grey (the TINT export_menu.py
 * stored in the digit entries). Not drawn (TECH_DEBT hud-3): the flame (Null elements icon_fire_0..9 swapped by the
 * F20_icon_fire_<min(humanity, 9)> animation, FUN_140675530). The skull icon_stone lies over it while the player is
 * cursed (PlayerGameData +0x117). */
#define HUM_RING_FADE 70  /* FUN_1406753f0: icon_ring_0's FrpgMenuDlgObjFadePlate value 0x1bee = 70 by default, taken as
                           * alpha percent (ASSUMED, TECH_DEBT hud-3) */
static void humanity_counter(void)
{
    int n = prog.humanity < 0 ? 0 : prog.humanity > 99 ? 99 : prog.humanity;
    draw_layout(HUD_HUM_BG, 0x80);
    draw_layout(HUD_HUM_RING1, 0x80);
    draw_layout(HUD_HUM_RING0, 0x80 * HUM_RING_FADE / 100);
    for (int k = 0; k < 2; k++) {
        const HudRect *e = &lay[HUD_HUM_NUM + (k ? 10 + n / 10 : n % 10)];
        int c = prog.chr_type == CHR_HOLLOW ? 0x80 * e->r / 255 : 0x80;  /* r = g = b in row 60 */
        hud_sprite(e->sprite, e->x, e->y, e->w, e->h, c, c, c, 0x80);
    }
    if (sp_curses(combat_player()))
        draw_layout(HUD_HUM_STONE, 0x80);
}

/* ---- boss bars (EMEVD 2003[11]) ---- */
static int boss_ent[2] = {-1, -1}, boss_name[2];

void hud_boss_bar(int slot, int entity, int name)
{
    for (int i = 0; i < 2; i++)
        if (slot < 0 || slot == i)
            boss_ent[i] = entity, boss_name[i] = name;
}

int hud_boss_bar_entity(int slot) { return slot >= 0 && slot < 2 ? boss_ent[slot] : -1; }

/* The lock-on marker: menu.drb dialog F20_LockCursor, its one sprite drawn additively (flag 0x200) on the lock point,
 * the target's dummy 220 (player_lock_target). Its DRB animations, keys in DRB frames (1/60 s), linear between keys
 * (ASSUMED: the keys' INTP curves read as straight lines): F20_lockon when a lock starts, scale 80 / 250 / 50 / 100 %
 * at frames 0 / 15 / 25 / 30 and alpha 0 / 0xB4 / 0xFF / 0xFF; F20_lockout when it ends, scale 100 -> 20 % and alpha
 * 0xFF -> 0 over 11 frames, on the target it left. Live DSR (2026-12-10, a Firelink hollow at 6 m, the screen grabbed
 * every 3 frames): the marker swells to its largest about 15 frames after the lock, is smallest about 10 frames later
 * and steady from about 30; after R3 it shrinks away within about 11 frames; a switch moves it to the new target at
 * its steady size (no F20_lockon); steady, it is as bright as the texture (the animation's alpha replaces the
 * sprite's own 0xB4) and 41-42 px across in a 945 px tall 16:9 UI (the exported size: 46 / 102 of the sprite). The
 * alpha keys are blended as key^(1/2.2) (DSR blends the UI in linear light: YOU DIED below) */
typedef struct { float t, v; } LockKey;
static const LockKey lk_on_s[] = {{0, 80}, {15, 250}, {25, 50}, {30, 100}};
static const LockKey lk_on_a[] = {{0, 0}, {15, 0xB4}, {25, 0xFF}, {30, 0xFF}};
static const LockKey lk_out_s[] = {{0, 100}, {11, 20}};
static const LockKey lk_out_a[] = {{0, 0xFF}, {11, 0}};

static float lock_key(const LockKey *k, int n, float t)
{
    if (t <= k[0].t)
        return k[0].v;
    for (int i = 1; i < n; i++)
        if (t < k[i].t)
            return k[i - 1].v + (k[i].v - k[i - 1].v) * (t - k[i - 1].t) / (k[i].t - k[i - 1].t);
    return k[n - 1].v;
}

static struct {
    int mode;              /* 0 none, 1 locked (F20_lockon, then steady), 2 F20_lockout */
    float t;               /* DRB frames into the animation */
    const CombatChr *tgt;  /* the target (lock-out: the one it left) */
    int pt;
    float at[3];           /* its lock point, last seen */
} lkm;

static void lock_marker(const Player *p, float dt)
{
    if (p->lock) {
        if (lkm.mode != 1)
            lkm.mode = 1, lkm.t = 0;  /* a new lock (a switch keeps the animation going) */
        lkm.tgt = p->lock, lkm.pt = p->lock_pt;
        player_lock_target(p, lkm.at);
    } else if (lkm.mode == 1) {
        lkm.mode = 2, lkm.t = 0;
    }
    if (lkm.mode == 2 && combat_lock_alive(lkm.tgt) && !combat_lock_point(lkm.tgt, lkm.pt, lkm.at))
        lkm.at[0] = lkm.tgt->pos[0], lkm.at[1] = lkm.tgt->pos[1] + COMBAT_LOCK_Y, lkm.at[2] = lkm.tgt->pos[2];
    if (!lkm.mode)
        return;
    const float s = (lkm.mode == 1 ? lock_key(lk_on_s, 4, lkm.t) : lock_key(lk_out_s, 2, lkm.t)) / 100;
    const float a = (lkm.mode == 1 ? lock_key(lk_on_a, 4, lkm.t) : lock_key(lk_out_a, 2, lkm.t)) / 255;
    lkm.t += dt * 60;
    if (lkm.mode == 2 && lkm.t > 11)
        lkm.mode = 0;
    const V3 v = r_view(v3(lkm.at[0], lkm.at[1], lkm.at[2]));
    if (v.z < 0.1f || a <= 0)
        return;
    float sc[3];
    r_view_to_screen(&v, sc);
    const HudRect *e = &lay[HUD_LOCK];
    const float cx = sc[0] * 640 / R_SCREEN_W, w = e->w * s, h = e->h * s;
    gs_primalpha(gs, GS_ALPHA_ADD);
    hud_sprite(e->sprite, cx - w / 2, sc[1] - h / 2, w, h, 0x80, 0x80, 0x80, (int)(0x80 * powf(a, 1 / 2.2f)));
    gs_primalpha(gs, GS_ALPHA_MIX);
}

/* ASSUMED layout (TECH_DEBT event-18): DSR's FrpgMenuDlgBossGauge sprites are not exported, so a plain bar centred
 * near the bottom, slot 1 above slot 0, the name id over it */
static void boss_bars(void)
{
    for (int i = 0; i < 2; i++) {
        float r = 0;
        int dead = 0;
        if (boss_ent[i] < 0 || enemy_entity(boss_ent[i], NULL, &dead, &r, NULL) < 0)
            continue;
        float x = 140, y = 392 - i * 30, w = 360, h = 6;
        hud_fill(x - 1, y - 1, w + 2, h + 2, 0x10, 0x10, 0x10, 0x60);
        hud_fill(x, y, w * (r < 0 ? 0 : r > 1 ? 1 : r), h, 0xA0, 0x20, 0x18, 0x80);
        char buf[16];
        snprintf(buf, sizeof buf, "%d", boss_name[i]);
        hud_text(x, y - 22, buf, 0x80, 0x80, 0x80, 0);
    }
}

/* ---- what works on the player ---- */

static void state_icon(int id, const HudRect *e)
{
    for (unsigned k = 0; k < nstate_pic; k++)
        if (state_pic[k][0] == id)
            hud_sprite(state_pic[k][1], e->x, e->y, e->w, e->h, 0x80, 0x80, 0x80, 0x80);
}

typedef struct { int n, id[19]; float left[SPG_COUNT]; } Shown;

/* one of the player's effects: its icon (FUN_140408b90: a working row's, each icon once, in the order they came), and
 * the share of its time a poison, toxic, bleed or curse has left */
static void shown(void *user, int id, float left, float tick, int flags)
{
    static const unsigned char state_of[SPG_COUNT] = {2, 5, 6, 116};  /* stateInfo */
    Shown *s = user;
    const SpRow *r = sp_row(id);
    (void)tick;
    if (!r || (flags & (SP_NEW | SP_COND | SP_HELD)))
        return;
    for (int g = 0; g < SPG_COUNT; g++)
        if (r->state == state_of[g] && r->time > 0 && left > 0)
            s->left[g] = left / r->time;
    if (r->icon < 0 || s->n == 19)
        return;
    for (int k = 0; k < s->n; k++)
        if (s->id[k] == r->icon)
            return;
    s->id[s->n++] = r->icon;
}

/* The effect icons and the build-up bars (FUN_14072bb10, FUN_14072b130): a bar for each gauge that is not full, filling
 * with what hits took off it, then emptying with the effect's time; its length by the resistance; in the order they
 * began. Not done (TECH_DEBT hud-3): the bars' glide to a new value and to a new place */
static void effects(void)
{
    static const unsigned short icon[SPG_COUNT] = {6002, 6001, 6000, 6003};
    static const float size[3][2] = {{20, 0.2f}, {100, 0.5f}, {500, 1}};  /* 0x141A33178: a resistance, the length */
    static signed char at[SPG_COUNT] = {-1, -1, -1, -1};  /* the gauge of each place */
    const CombatChr *c = combat_player();
    Shown s = {0};
    sp_each(c, shown, &s);
    for (int k = 0; k < s.n; k++)
        state_icon(s.id[k], &lay[HUD_STATE + k]);
    int n = 0;
    for (int k = 0; k < SPG_COUNT; k++)  /* (the ended ones out) */
        if (at[k] >= 0 && (s.left[at[k]] > 0 || c->fx.spent[at[k]] > 0))
            at[n++] = at[k];
    while (n < SPG_COUNT)
        at[n++] = -1;
    for (int g = 0; g < SPG_COUNT; g++) {
        int k = 0;
        while (k < SPG_COUNT && at[k] >= 0 && at[k] != g)
            k++;
        if (k < SPG_COUNT && (s.left[g] > 0 || c->fx.spent[g] > 0))
            at[k] = g;
    }
    for (int k = 0; k < SPG_COUNT && at[k] >= 0; k++) {
        const int g = at[k], max = c->fx.resist[g], runs = s.left[g] > 0;
        const float y = (lay[HUD_AB_ICON1].y - lay[HUD_AB_ICON].y) * k;
        const float *a = size[max >= size[1][0]], *b = a + 2;
        const float len = max < size[0][0] ? size[0][1] : max >= size[2][0] ? 1 : a[1] + (b[1] - a[1]) * (max - a[0]) / (b[0] - a[0]);
        const float f = runs ? s.left[g] : max > 0 ? (float)c->fx.spent[g] / max : 0;
        HudRect i = lay[HUD_AB_ICON];
        i.y += y;
        state_icon(icon[g], &i);
        const HudRect *p = &lay[HUD_AB_PLATE], *b0 = &lay[runs ? HUD_AB_LEFT : HUD_AB_BUILT], *fr = &lay[HUD_AB_FRAME];
        const HudRect *st = &lay[HUD_AB_START], *en = &lay[HUD_AB_END];
        hud_fill(p->x, p->y + y, p->w * len, p->h, p->r, p->g, p->b, p->a);
        hud_sprite(b0->sprite, b0->x, b0->y + y, b0->w * len * (f > 1 ? 1 : f), b0->h, b0->r, b0->g, b0->b, b0->a);
        hud_sprite(fr->sprite, fr->x, fr->y + y, fr->w * len, fr->h, 0x80, 0x80, 0x80, 0x80);
        hud_sprite(st->sprite, st->x, st->y + y, st->w, st->h, 0x80, 0x80, 0x80, 0x80);
        hud_sprite(en->sprite, fr->x + fr->w * len, en->y + y, en->w, en->h, 0x80, 0x80, 0x80, 0x80);
    }
}

void hud_draw(const Player *p, float dt)
{
    if (!ok) {
        r_text_outlined(30, 30, 2, fail);
        return;
    }
#ifdef NO_HUD  /* cost check build: everything loaded and uploaded, nothing drawn */
    return;
#endif
    hud_begin();
    lock_marker(p, dt);
    bar(HUD_BAR_BG_HP, HUD_PLATE_HP, HUD_FILL_HP, HUD_FRAME_HP, HUD_END_HP, p->hp, p->hp_max, HP_CAP,
        0xC0, 0x28, 0x20);
    bar(HUD_BAR_BG_SP, HUD_PLATE_SP, HUD_FILL_SP, HUD_FRAME_SP, HUD_END_SP, p->stamina, p->stamina_max, SP_CAP,
        0x48, 0xA8, 0x40);
    draw_layout(HUD_BAR_START1, 0x80);
    draw_layout(HUD_BAR_START, 0x80);
    humanity_counter();
    effects();
    /* quick slots: left hand (shield), right hand (sword), item (Estus Flask) */
    draw_layout(HUD_SLOT_L_PLATE, 0x80);
    slots_step();
    slot_icon(HUD_SLOT_L_ICON, STR_WEP_L - STR_WEP_R, SL_L);
    draw_layout(HUD_SLOT_R_PLATE, 0x80);
    slot_icon(HUD_SLOT_R_ICON, 0, SL_R);
    draw_layout(HUD_SLOT_I_FRAME, 0x80);
    draw_layout(HUD_SLOT_I_PLATE, 0x80);
    slot_icon(HUD_SLOT_I_ICON, STR_ESTUS - STR_WEP_R, SL_I);
    char buf[16];
    const HudRect *c = &lay[HUD_SLOT_I_COUNT];
    u32 qid = chr_stats.quick[chr_quick % 5].id;
    int estus = !qid || ITEM_ROW(qid) == ESTUS_ID || ITEM_ROW(qid) == ESTUS_ID + 1;
    snprintf(buf, sizeof buf, "%d", estus ? (int)prog.estus : inv_count(qid));  /* progress.c (A3) */
    hud_text(c->x + c->w / 2.0f + hud_text_width(buf) / 2, c->y, buf, 0x80, 0x80, 0x80, 1);
    const HudRect *n = &lay[HUD_ITEM_NAME];
    /* the name: Estus's from menu.bin, any other from the item's card */
    char nb[48];
    const char *nm = estus ? hud_string(STR_ESTUS) : item_name(qid, nb, sizeof nb);
    hud_text(n->x, n->y, nm, 0x80, 0x80, 0x80, 0);
    /* souls */
    draw_layout(HUD_SOUL_PLATE, 0x80);
    draw_layout(HUD_SOUL_LINE, 0x80);
    const HudRect *st = &lay[HUD_SOUL_TEXT];
    snprintf(buf, sizeof buf, "%d", (int)prog.souls);
    hud_text(st->x + st->w, st->y, buf, 0x80, 0x80, 0x80, 1);
    boss_bars();
    placename_draw(dt);
    /* YOU DIED while the player is dead, gone after the respawn. menu.drb scene F23_open_YouDied (90 frames): BG, the
     * gradients and the band run ANIM F23_fead (alpha key 0 -> 255 at frame 30), main_text_youdied runs
     * F23_Died_main_text (alpha keys 0, 20 at frame 30, 255 at 90; scale 85 % -> 100 % over 90 frames about its SHPR
     * scaling origin 640, 360). DRB frames are 1/60 s: DSR's text grows 0.10 / s (reference capture, 2026-11-03).
     * DSR blends the UI in linear light: its text read 0.32 / 0.59 / 0.72 of full at frames 34 / 42 / 47, which the
     * keys match as key^(1/2.2) (0.41 / 0.54 / 0.61), not as they are (0.14 / 0.26 / 0.34); the PS2 blends the
     * framebuffer values, so the keys are converted (TECH_DEBT hud-7). */
#ifdef DIED_TEST  /* screenshot build (make EE_DBGINFOFLAGS=-DDIED_TEST): banner after 3 s */
    static float tt;
    died_t = (tt += dt) > 3 ? died_t + dt : 0;
#else
    died_t = combat_death_time();
#endif
    if (died_t > 0) {
        float f = died_t * 60;
        /* (and away again: SoloPlayDeath_2 2.5 s in, 0.5 s; live DSR) */
        const float out = f > 150 ? f < 180 ? powf((180 - f) / 30, 1 / 2.2f) : 0 : 1;
        int ba = f >= 30 ? 0x80 : (int)(0x80 * powf(f / 30, 1 / 2.2f));
        for (int i = HUD_DIED_BG; i < HUD_DIED_TEXT; i++)
            draw_layout(i, (int)(ba * out));
        float ta = f >= 90 ? 1 : f < 30 ? 20 / 255.0f * f / 30 : (20 + 235 * (f - 30) / 60) / 255;
        float s = f >= 90 ? 1 : 0.85f + 0.15f * f / 90, cx = 640 * 640 / 1280.0f, cy = 360 * 448 / 720.0f;
        const HudRect *e = &lay[HUD_DIED_TEXT];
        hud_sprite(e->sprite, cx + (e->x - cx) * s, cy + (e->y - cy) * s, e->w * s, e->h * s, 0x80, 0x80, 0x80,
                   (int)(0x80 * powf(ta, 1 / 2.2f) * out));
    }
    bonfire_hud(dt);  /* BONFIRE LIT, HUMANITY RESTORED (src/bonfire.c) */
    hud_end();
}
