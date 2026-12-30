/* DSR menu screens from menu.drb (tools/export_screens.py scr_<name>.bin in menu.pak): one shown at a time, its dialog
 * tree at DSR's own layout (640x448). The Start menu's screens share their art, in VRAM lent by the map texture pool
 * while the menu is open (texcache.c tc_pin), with a sheet of item icons; they are read behind the icon bar, so that
 * going to any of them takes no wait. The bonfire's do the same behind its list. Memory from the near-cell arena
 * (mapstream_alloc), the bar's kept for good. menu.c and restmenu.c drive the screens; this file loads, uploads and draws
 * them. Text uses the HUD font (hud.c). */
#ifndef DRB_H
#define DRB_H

#include <tamtypes.h>

enum { DRB_NULL, DRB_DIALOG, DRB_SPRITE, DRB_RECT, DRB_TEXT };
/* text alignment bits (DRB Text +30) */
#define DRB_RIGHT 1
#define DRB_CENTER 2
#define DRB_BOTTOM 4
#define DRB_MIDDLE 8

typedef struct {
    s16 x0, y0, x1, y1;  /* 640x448 */
    u8 type, align;
    u16 end;             /* index after its subtree */
    s16 spr;             /* sprite (DRB_SPRITE) or string (DRB_TEXT), -1 none */
    u8 font, flags;      /* flags 1: hidden by default (a template the code places, or a "bk_" backup) */
    u8 r, g, b, a;       /* a 0..0x80 */
    u32 hash;
} DrbNode;

/* Memory for menus: the near-cell arena when it exists (far map cells give way), else the heap */
void ui_set_pos(const float pos[3]);
void *ui_alloc(unsigned n);
void ui_free(void *p, unsigned n);

/* Show screen `name` ("I02") in place of the open one, this frame if it is here. The screens of a group (the Start
 * menu's R00, I01, I02, R02, I06; the bonfire's F04, C01, S02, S01, C07 and people's S00, S06, C05) stay in memory once read, until drb_close or a
 * screen of another; everything on a screen is at its default again. */
void drb_open(const char *name);
void drb_near(int on);  /* a bonfire is in reach (each frame it changes): have its list's file here */
void drb_near_people(int on);  /* the same for someone to talk to */
/* Once a frame in the update phase (before map_draw), open or not (closed it only fetches the bar, once): read, borrow
 * VRAM, upload. 1 when the screen can be drawn, 0 not yet (or none open), -1 failed (logged). */
int drb_step(void);
void drb_close(void);  /* gives everything back but the bar's file */
int drb_ready(void);
const char *drb_screen(void);  /* name of the open screen, "" none */

/* Node by path of element names under root (-1: the screen's root dialogs, path starting with the root's name), e.g.
 * drb_find(-1, "I02/I02-00/button0_0"); -1 if missing */
int drb_find(int root, const char *path);
int drb_child(int parent, const char *name);  /* direct or nested: the first node of that name in parent's subtree */
const DrbNode *drb_node(int i);
unsigned drb_hash(const char *name);  /* DrbNode.hash of an element's name */
const char *drb_string(int s);
/* The rows of numbers that a layout of cursor places (a dialog of help_cursor... elements) explains: HELP of the screen's
 * file, in the order Down goes; returns how many */
typedef struct { u16 node, str; u8 col, apart; u16 y; } DrbHelp;  /* str: drb_string; apart: beside the first row, last here */
int drb_help(const char *dialog, const DrbHelp **rows);
/* Runtime visibility: 1 show (also a default-hidden template), 0 hide, -1 back to its default */
void drb_show(int node, int on);

/* Text of a <?tag?> element: return NULL to leave it empty */
typedef const char *(*DrbTextFn)(int node, const char *tag, void *ctx);
/* Draw node's subtree moved by dx, dy (alpha 0x80 = as exported). Default-hidden nodes are skipped unless shown, the
 * node itself is drawn even when hidden (draw a template at a place: dx, dy = place - template origin). */
void drb_draw(int node, float dx, float dy, int alpha, DrbTextFn fn, void *ctx);
/* Stretch node (a cursor template) onto node at's box, and show it; it is then drawn in place by drb_draw in
 * the DRB's order (under the texts that follow it). at < 0 hides it. Kept until changed or the screen closes. */
void drb_place(int node, int at);
/* One node's sprite / rect stretched over x, y, w, h */
void drb_draw_at(int node, float x, float y, float w, float h, int alpha);
/* Text in a node's box with its colour / alignment (or override r, g, b >= 0) */
void drb_text(int node, float dx, float dy, const char *s, int alpha);
void drb_text_alpha(int a);  /* every text from here on at a / 0x80 of its alpha */
/* Item id's icon over x, y, w, h, from its card (items.h); 0 when that is not in memory yet: drawn once it is */
int drb_icon(u32 id, float x, float y, float w, float h, int alpha);

/* Button names for the key guide tags (<?conclusion?> ...) */
const char *drb_button_tag(const char *tag);
/* a card's icon to texel (x, y) of the T4 texture at vram, its 16 colours to the block clut: PATH3, channel idle */
struct ItemCard;
void drb_icon_send(const struct ItemCard *c, u32 vram, int tbw, int x, int y, u32 clut);
/* PATH3 upload of a T8 / CT32 image to VRAM (the fixed chain above drb_tex_send) */
void drb_tex_send(const void *mem, int w, int h, u32 vram, int psm, int tbw);

typedef struct { int vram_kb, ram_kb, icon_misses; } DrbStats;  /* misses: an icon not drawn, once a frame */
extern DrbStats drb_stats;

#endif
