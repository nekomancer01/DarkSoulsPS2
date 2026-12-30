/* portrait.c: the player standing on a menu screen's plate (portrait.h).
 *
 * DSR shows the character on the Status screen's second page with what is worn and in the hands, standing and facing the
 * viewer in a light of its own (live 2026-12-29). The menus' panel is opaque and drawn last, so the figure comes after
 * it: the menu clears the plate's part of the depth buffer (portrait_hole; a text it draws over the plate afterwards stays
 * in front), the player's model is drawn into it with a camera of its own, its middle moved to the plate's with XYOFFSET,
 * and the plate's depth set to the nearest again, which keeps the far depth of field off it (main.c dof_regs). */
#include <math.h>
#include <stddef.h>
#include "portrait.h"
#include "render.h"
#include "gs.h"
#include "hud.h"
#include "vu1.h"
#include "model.h"
#include "player_i.h"

/* The camera: level, VIEW_D m in front, at EYE_H over the feet. In DSR the figure and its weapons fill 0.78 of the
 * plate's width; the port's plate is as wide and a third taller (the menus fill the 4:3 screen, section 1), so the
 * figure is drawn larger, up to the width: FILL px of the 448 lines a metre. FEET: where they stand, of the plate's
 * height from its top. */
#define VIEW_D 4.0f
#define EYE_H 1.0f
#define FILL 132.0f
#define FEET 0.92f
/* A face to choose, DSR's picture: the shoulders as wide as the plate, the eyes' height over the feet at that of the plate */
#define HEAD_FILL 510.0f
#define HEAD_Y 1.55f
#define HEAD_AT 0.52f
/* The light, 0x80 = 1.0: EMPIRICAL, by eye against DSR's picture */
#define AMB 0x48
#define KEY 0x70
#define ENV_UP 0x60
#define ENV_DOWN 0x28
#define SPEC 0x60

static struct { int on, head; float x0, y0, x1, y1, light, yaw; } want;
static float idle_t;

void portrait_show(float x0, float y0, float x1, float y1, float light)
{
    want.on = 1, want.x0 = x0, want.y0 = y0, want.x1 = x1, want.y1 = y1, want.light = light;
    want.yaw = 0, want.head = 0;
}

void portrait_view(float yaw, int head) { want.yaw = yaw, want.head = head; }

void portrait_hole(void)
{
    if (want.on)
        hud_hole(want.x0, want.y0, want.x1 - want.x0, want.y1 - want.y0);
}

int portrait_on(void) { return want.on; }

void portrait_draw(GSGLOBAL *gs, const Player *p, float dt)
{
    const int x0 = (int)R_HX(want.x0), x1 = (int)R_HX(want.x1), y0 = (int)want.y0, y1 = (int)want.y1;
    const float fill = want.head ? HEAD_FILL : FILL, eye_h = want.head ? HEAD_Y : EYE_H;
    const int cx = (x0 + x1) / 2, cy = (int)(want.head ? y0 + (y1 - y0) * HEAD_AT : y0 + (y1 - y0) * FEET - EYE_H * FILL);
    want.on = 0, idle_t += dt;
    u64 r[2 * 12];
    int n = 0;
#define REG(v, a) (r[2 * n] = (v), r[2 * n + 1] = (a), n++)
    const u64 frame = gs_frame(gs->ScreenBuffer[gs->ActiveBuffer & 1], gs->Width, gs->PSM, 0);
    vu1_path3_wait();  /* (the menus' own chain is through) */
    REG(frame, GSR_FRAME);
    REG(gs_zbuf(gs, 0), GSR_ZBUF);
    REG(GS_TEST_CUTOUT, GSR_TEST);
    REG(GS_CLAMP_REPEAT, GSR_CLAMP);
    REG(GS_ALPHA_MIX, GSR_ALPHA);
    REG(GS_SETREG_SCISSOR(x0, x1 - 1, y0, y1 - 1), GSR_SCISSOR);
    REG(GS_SETREG_XYOFFSET(gs->OffsetX + (R_SCREEN_W / 2 - cx) * 16, gs->OffsetY + (R_SCREEN_H / 2 - cy) * 16),
        GSR_XYOFFSET);
    vu1_gs_regs(n, r);

    /* the figure at the origin faces +z; the camera looks back at it, its right on the figure's left */
    const float sn = sinf(want.yaw), cs = cosf(want.yaw);  /* turned: the camera and the light go round it */
    const V3 eye[4] = {v3(sn * VIEW_D, eye_h, cs * VIEW_D), v3(-cs, 0, sn), v3(0, 1, 0), v3(-sn, 0, -cs)};
    const float fy = fill * VIEW_D;
    r_camera_override(eye, fy * (R_SCREEN_W / (float)R_SCREEN_H) * 0.75f, fy);
    const float l = want.light, a = AMB * l, k = KEY * l, u = ENV_UP * l, d = ENV_DOWN * l, s = SPEC * l;
    const MdlLight light = {{a, a, a}, {k, k, k}, {-0.35f * cs + 0.79f * sn, 0.5f, 0.35f * sn + 0.79f * cs}, {u, u, u}, {d, d, d}, {s, s, s}};
    mdl_light_fixed(&light);
    vu1_skin_fog_off(1);
    player_draw_standing(p, idle_t);
    vu1_skin_fog_off(0);
    mdl_light_fixed(NULL);
    r_camera_override(NULL, 0, 0);

    n = 0;
    REG(GS_SETREG_SCISSOR(0, gs->Width - 1, 0, gs->Height - 1), GSR_SCISSOR);
    REG(GS_SETREG_XYOFFSET(gs->OffsetX, gs->OffsetY), GSR_XYOFFSET);
    REG(frame | 0xFFFFFFFFull << 32, GSR_FRAME);
    REG(gs_zbuf(gs, 0), GSR_ZBUF);
    REG(GS_TEST_ZALWAYS, GSR_TEST);
    REG(GS_PRIM_SPRITE_FLAT, GSR_PRIM);
    REG(GS_SETREG_XYZ2((x0 << 4) + gs->OffsetX, (y0 << 4) + gs->OffsetY, 0xFFFF), GSR_XYZ2);
    REG(GS_SETREG_XYZ2((x1 << 4) + gs->OffsetX, (y1 << 4) + gs->OffsetY, 0xFFFF), GSR_XYZ2);
    REG(frame, GSR_FRAME);
    REG(GS_TEST_CUTOUT, GSR_TEST);
#undef REG
    vu1_gs_regs(n, r);
}
