/* Item options and the start of a use (itemuse.h). LIVE = measured in DSR offline, 2026-12-28 / 29. */
#include <libpad.h>
#include <stdio.h>
#include "itemuse.h"
#include "chrstat.h"
#include "combat.h"
#include "drb.h"
#include "hud.h"
#include "items.h"
#include "menu.h"
#include "menu_i.h"
#include "pickup.h"
#include "player_i.h"
#include "progress.h"

/* After a question was answered NO or closed another one opens only so much later (LIVE: not after 0.7 s, after 0.8 s) */
#define ASK_AGAIN 0.75f
/* How long a use from the menu, or its question, waits for the player to be free, then nothing happens (LIVE: 35 frames
 * of 60 yes, 38 no) */
#define USE_WAIT 0.6f

#define SP_GROUP 9999  /* + useLimitCategory: the spCategory of the effects of a group's items (LIVE) */

static const Player *pl;
static u32 ask_id;           /* the question up: the item, 0 none */
static int ask_n, ask_sel;   /* how many; 0 YES, 1 NO */
static float since = 9;      /* since the last question closed */
static u32 later_id;         /* a question waiting for the player to be free */
static int later_n;
static float later_t;
static u32 use_id;           /* a use: asked for (use_on 1), its motion (use_anim) playing (2) */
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
    if (GR_GROUP(r) && sp_group(combat_player(), SP_GROUP + GR_GROUP(r)))
        return 0;
    return !pl || item_place(id, (const float[3]){pl->pos.x, pl->pos.y, pl->pos.z}) != 0;
}

/* In the air and as long as an item's motion plays nothing can be used or dropped (LIVE) */
int item_busy(void)
{
    if (!pl || pl->airborne)
        return pl != NULL;
    const AnimData *a = &anims[pl->anim];
    for (int w = 0; esd_action(pl) && !player_event_anim_playing(pl) && w < a->nwin; w++)
        if (a->win[w].type == ITEM_USE)
            return 1;
    return 0;
}

int item_droppable(int i)
{
    const u32 id = prog.inv[i].id;  /* (worn: a good in a quick slot too, LIVE) */
    return (ITEM_CAT(id) != ITEM_GOODS || (item_goods_flags(id) & IF_DROP)) && !inv_worn(i);
}

static void ask(u32 id, int n) { ask_id = id, ask_n = n, ask_sel = 0; }  /* on YES, also from a quick slot (LIVE) */
static void want(u32 id, int n) { use_id = id, use_n = n, use_on = 1, use_t = 0, use_anim = -1; }

void itemuse_menu(u32 id, int n)
{
    if (item_goods_ask(id))
        later_id = id, later_n = n, later_t = 0;
    else
        want(id, n);
}

/* Event texts: say_id with OK, line_id by itself. Live DSR 2026-12-29: a locked door's box is up at once; the next prompt
 * comes 0.85 s after the press that closes it; a key's line goes about 2 s after it came, fading */
#define SAY_PROMPT_T 0.85f
#define LINE_T 2.1f
#define LINE_FADE 0.15f
static int say_id, line_id;
static float line_t;

void itemuse_say(int text) { say_id = text > 0 && hud_help(text) ? text : 0; }
void itemuse_line(int text) { line_id = text, line_t = 0; }
void itemuse_update(float dt)
{
    if (line_id && (line_t += dt) >= LINE_T)
        line_id = 0;
}

int itemuse_asking(void) { return ask_id != 0 || say_id != 0; }
void itemuse_cancel(void) { ask_id = 0, say_id = 0, since = 0; }

void itemuse_input(u16 pressed)
{
    if (pl && pl->hp <= 0) {
        itemuse_cancel();
        return;
    }
    if (say_id) {
        if (pressed & (PAD_CROSS | PAD_CIRCLE))
            itemuse_cancel(), pickup_prompt_after(SAY_PROMPT_T);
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
    if (use_on == 2 && p->anim != use_anim && !item_busy())  /* rolled or knocked out of it */
        use_on = 0;
    if (square) {
        const u32 id = chr_stats.quick[chr_quick % 5].id;
        if (use_on == 2 && act && !p->item_used)
            return id == use_id;  /* (Estus: the next sip; another item only once this one has done its work) */
        use_id = 0, use_on = 0;
        chrstat_use_item(0, 1);
        if (!id)
            return 1;
        if (!item_goods_ask(id) || !item_usable(id)) {  /* this one, whatever the d-pad selects from now on (LIVE) */
            want(id, 1), use_on = chrstat_use_item(id, 1), use_anim = p->anim, use_at = p->t;
            return 1;
        }
        if (since >= ASK_AGAIN && !ask_id)
            later_id = id, later_n = 1, later_t = 0;
    }
    if (menu_open())  /* opened while the question waited: it does not come (ASSUMED) */
        later_id = 0;
    if (later_id && !act && !p->airborne)
        ask(later_id, later_n), later_id = 0;
    else if (later_id && (later_t += dt) > USE_WAIT)
        later_id = 0;
    if (use_on == 1) {
        if (use_anim < 0) {  /* its card may have left the memory while the question was up: next frames */
            if (chrstat_use_item(use_id, use_n)) {
                use_anim = p->anim, use_at = p->t;
                return 1;
            }
        } else if (act && (p->anim != use_anim || p->t < use_at))
            use_on = 2, use_anim = p->anim;
        else
            use_at = p->t;
        if (use_on == 1 && (use_t += dt) > USE_WAIT)
            use_on = 0, p->latch[REQ_ITEM] = 0;
    } else if (use_on == 2 && !act)
        use_on = 0;
    if (!use_on && use_id)
        use_id = 0, chrstat_use_item(0, 1);  /* the quick slot's again */
    return 0;
}

void itemuse_draw(void)
{
    const char *l = line_id ? hud_help(line_id) : NULL;
    if (l) {
        const float in = line_t / LINE_FADE, out = (LINE_T - line_t) / LINE_FADE, k = in < out ? in : out;
        hud_begin();
        hud_note(l, k < 1 ? (int)(0x80 * k) : 0x80);
        hud_end();
    }
    if (!itemuse_asking() || !drb_ready())
        return;
    const char *q = hud_help(say_id ? say_id : (int)item_goods_ask(ask_id));
    hud_begin();
    menu_line_box(q ? q : "", say_id ? LINE_OK_LOW : ask_sel, 0x80);
    hud_end();
}
