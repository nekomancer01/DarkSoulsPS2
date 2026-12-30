/* Item options and the start of a use (itemuse.h). LIVE = measured in DSR offline, 2026-12-28 / 29. */
#include <libpad.h>
#include <stdio.h>
#include "itemuse.h"
#include "chrstat.h"
#include "drb.h"
#include "hud.h"
#include "items.h"
#include "player_i.h"
#include "progress.h"

/* After a question was answered NO or closed another one opens only so much later (LIVE: not after 0.7 s, after 0.8 s) */
#define ASK_AGAIN 0.75f
/* How long a request waits for the player to be free (ASSUMED) */
#define USE_WAIT 1.0f

static const Player *pl;
static u32 ask_id;           /* the question up: the item, 0 none */
static int ask_n, ask_sel;   /* how many; 0 YES, 1 NO */
static float since = 9;      /* since the last question closed */
static u32 use_id;           /* a use not of the quick slot: asked for (use_on 1), playing (2) */
static int use_n, use_on, use_anim;
static float use_t, use_at;

int item_usable(u32 id)
{
    if (id == (ITEM_GOODS | ESTUS_ID) && prog.estus > 0)
        id++;  /* (the filled flask is a row of its own) */
    const int r = item_goods_rules(id);
    if (!(r & GR_USE) || (r & (GR_ONLINE | GR_VOW | GR_WORLD)))  /* no covenants or other worlds here */
        return 0;
    if (!(r & (prog.chr_type == CHR_HUMAN ? GR_LIVE : GR_GRAY)))
        return 0;
    if ((r & GR_HAND) && !equip_item(chr_hand_slot[HAND_R] & 1 ? EQ_WEP_R2 : EQ_WEP_R1))
        return 0;
    return !pl || item_place(id, (const float[3]){pl->pos.x, pl->pos.y, pl->pos.z}) != 0;
}

int item_droppable(int i)
{
    const u32 id = prog.inv[i].id;
    return ITEM_CAT(id) == ITEM_GOODS ? (item_goods_flags(id) & IF_DROP) != 0 : !inv_worn(i);
}

static void ask(u32 id, int n) { ask_id = id, ask_n = n, ask_sel = 0; }  /* on YES, also from a quick slot (LIVE) */
static void want(u32 id, int n) { use_id = id, use_n = n, use_on = 1, use_t = 0, use_anim = -1; }

void itemuse_menu(u32 id, int n)
{
    if (item_goods_ask(id))
        ask(id, n);
    else
        want(id, n);
}

int itemuse_asking(void) { return ask_id != 0; }
void itemuse_cancel(void) { ask_id = 0, since = 0; }

void itemuse_input(u16 pressed)
{
    if (pl && pl->hp <= 0) {
        itemuse_cancel();
        return;
    }
    if (pressed & (PAD_LEFT | PAD_RIGHT))
        ask_sel ^= 1;
    if (pressed & (PAD_CROSS | PAD_CIRCLE)) {
        if ((pressed & PAD_CROSS) && !ask_sel)
            want(ask_id, ask_n);
        itemuse_cancel();
    }
}

int itemuse_request(Player *p, int square, float dt)
{
    const int act = esd_action(p);
    pl = p;
    since += dt;
    if (square) {
        const u32 id = chr_stats.quick[chr_quick % 5].id;
        use_id = 0, use_on = 0;
        chrstat_use_item(0, 1);
        if (!id || !item_goods_ask(id) || !item_usable(id))
            return 1;
        if (since >= ASK_AGAIN && !act && !p->airborne && !ask_id)  /* (ASSUMED: only while free to act) */
            ask(id, 1);
        return 0;
    }
    if (use_on == 1) {
        if (use_anim < 0) {  /* its card may have left the memory while the question was up: next frames */
            if (chrstat_use_item(use_id, use_n)) {
                use_anim = p->anim, use_at = p->t;
                return 1;
            }
        } else if (act && (p->anim != use_anim || p->t < use_at))
            use_on = 2;
        else
            use_at = p->t;
        if ((use_t += dt) > USE_WAIT)
            use_on = 0;
    } else if (use_on == 2 && !act)
        use_on = 0;
    if (!use_on && use_id)
        use_id = 0, chrstat_use_item(0, 1);  /* the quick slot's again */
    return 0;
}

/* ---- the box: menu.drb R03-22 over the bottom of the screen, as wide as its question needs (LIVE) ---- */
#define BOX_Y (562 * 448 / 720.0f)
static float box_x, box_k;

static void piece(int node, int at)
{
    const DrbNode *n = drb_node(at);
    if (n && node >= 0)
        drb_draw_at(node, box_x + n->x0 * box_k, BOX_Y + n->y0, (n->x1 - n->x0) * box_k, n->y1 - n->y0, 0x80);
}

static void centred(int at, const char *s)
{
    const DrbNode *n = drb_node(at);
    if (n)
        hud_text_ex(box_x + (n->x0 + n->x1) * box_k / 2 - hud_text_width(s) / 2,
                    BOX_Y + (n->y0 + n->y1 - hud_line_height()) / 2.0f, s, 0x80, 0x80, 0x80, 0x80, 0, 1, 1);
}

void itemuse_draw(void)
{
    const int f = ask_id && drb_ready() ? drb_find(-1, "R03-22") : -1;
    if (f < 0)
        return;
    const char *q = hud_help(item_goods_ask(ask_id));
    const int bg = drb_child(f, "R03_BG_0"), msg = drb_child(f, "text_message"), lines = drb_child(f, "R03_note_line");
    const DrbNode *b = drb_node(bg), *m = drb_node(msg);
    if (!b || !m)
        return;
    q = q ? q : "";
    const float need = hud_text_width(q) / (m->x1 - m->x0);
    box_k = need > 1 ? need : 1;
    box_x = 320 - (b->x0 + b->x1) * box_k / 2;
    hud_begin();
    piece(bg, bg);
    for (int k = lines + 1; lines >= 0 && k < drb_node(lines)->end; k++)
        piece(k, k);
    piece(drb_child(f, "cursor_ink_0_0"), drb_child(f, ask_sel ? "cursor_button0_1" : "cursor_button0_0"));
    centred(msg, q);
    centred(drb_child(f, "text_button0_0"), "YES");  /* Menu_general_text 3002 / 3003 */
    centred(drb_child(f, "text_button0_1"), "NO");
    hud_end();
}
