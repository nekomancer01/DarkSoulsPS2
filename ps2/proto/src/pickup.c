/* World items: treasure shines, enemy drops, the pickup anim and the item get dialog (see pickup.h) */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "drb.h"
#include "ui_req.h"
#include "event.h"
#include "fx.h"
#include "hud.h"
#include "items.h"
#include "itemuse.h"
#include "bonfire.h"
#include "menu.h"
#include "restmenu.h"
#include "model.h"
#include "pickup.h"
#include "talk.h"
#include "progress.h"

PickupStats pickup_stats;

/* ---- enemy drops (exe MapItemManImpl) ---- */
/* FUN_1403f9050: a 31st record removes the oldest (count kept <= 0x1d + 1) */
#define DROP_MAX 30
/* Shine above the corpse: ChrShineTreasureSlot sits at the corpse's dummy poly 90 (FUN_1403bf520), which the port
 * does not export; ASSUMED 0.3 m above the feet (the corpse lies on the ground), TECH_DEBT item-1 */
#define DROP_UP 0.3f
/* From OK in the menu's drop box to the item lying there, wherever the player has got to by then (live DSR 2026-12-29:
 * 0.4-0.5 s, a runner 1.9 m on) */
#define DROP_DELAY 0.45f
typedef struct {
    float pos[3];
    PickItem it[PICK_ITEMS];
    int n, shine;
    unsigned seq;
} Drop;
static Drop drops[DROP_MAX];
static int ndrops;
static unsigned drop_seq;

static void drop_remove(int i)
{
    pickup_shine_del(drops[i].shine);
    drops[i] = drops[--ndrops];
}

int pickup_shine_add(const float pos[3]) { return fx_shine_add(0, pos); }
void pickup_shine_del(int h)
{
    if (h >= 0)
        fx_shine_del(h);
}

static void drop_lot(s32 npc, s32 lot, const float pos[3]);
void pickup_enemy_drop(s32 npc, const float pos[3])
{
    s32 lot = event_npc_lot(npc);
    if (lot > 0)
        drop_lot(npc, lot, pos);
}

static void drop_add(Drop d, int look, const float pos[3])
{
    if (ndrops == DROP_MAX) {  /* the oldest goes */
        int o = 0;
        for (int i = 1; i < ndrops; i++)
            o = drops[i].seq < drops[o].seq ? i : o;
        drop_remove(o);
    }
    memcpy(d.pos, pos, sizeof d.pos);
    float sp[3] = {pos[0], pos[1] + (look < 2 ? DROP_UP : 0), pos[2]};  /* (the models stand on the ground) */
    d.shine = fx_shine_add(look, sp);
    d.seq = ++drop_seq;
    drops[ndrops++] = d;
}

static void drop_lot(s32 npc, s32 lot, const float pos[3])
{
    Drop d;
    memset(&d, 0, sizeof d);
    d.n = event_lot_roll(lot, d.it, PICK_ITEMS);
    pickup_stats.rolled++;
    if (d.n <= 0) {
        printf("pickup: npc %d lot %d dropped nothing\n", (int)npc, (int)lot);
        return;
    }
    drop_add(d, 0, pos);
    printf("pickup: npc %d lot %d dropped %d item(s), first %08x x%d, at %.1f %.1f %.1f\n", (int)npc, (int)lot, d.n,
           (unsigned)d.it[0].item, d.it[0].num, pos[0], pos[1], pos[2]);
}

static Player *prompt_pl;

void pickup_leave(const PickItem *it, int n)
{
    if (n <= 0 || !prompt_pl)
        return;
    Drop d;
    memset(&d, 0, sizeof d);
    d.n = n < PICK_ITEMS ? n : PICK_ITEMS;
    memcpy(d.it, it, d.n * sizeof *it);
    const float at[3] = {prompt_pl->pos.x, prompt_pl->pos.y, prompt_pl->pos.z};
    const u32 cat = ITEM_CAT(it->item);
    drop_add(d, cat == ITEM_WEAPON ? 2 : cat == ITEM_PROTECTOR ? 3 : cat == ITEM_ACCESSORY ? 4 : 5, at);
    printf("pickup: %08x x%d on the ground at %.1f %.1f %.1f\n", (unsigned)it->item, it->num, at[0], at[1], at[2]);
}

static struct { u32 item; int n, wear; float t; } falling;  /* the player's, not on the ground yet */

static void player_drop(void)
{
    pickup_leave(&(PickItem){.item = falling.item, .num = falling.n, .wear = falling.wear}, 1);
    falling.n = 0;
}

static struct { PickItem it[PICK_ITEMS]; int n; } rest;

void pickup_rest(const PickItem *it, int n)
{
    for (int i = 0; i < n; i++) {  /* (a treasure's lots come one by one) */
        if (rest.n == PICK_ITEMS)
            pickup_leave(rest.it, rest.n), rest.n = 0;
        rest.it[rest.n++] = it[i];
    }
}

void pickup_clear(void)
{
    while (ndrops)
        drop_remove(ndrops - 1);
    falling.n = rest.n = 0;
}

void pickup_player_drop(u32 item, int n, int wear)
{
    if (falling.n)
        player_drop();
    falling.item = item, falling.n = n, falling.wear = wear, falling.t = DROP_DELAY;
}

/* the oldest in reach, however near the others are (live DSR 2026-12-30) */
static int drop_near(const Player *p)
{
    int best = -1;
    for (int i = 0; i < ndrops; i++) {
        const float dx = drops[i].pos[0] - p->pos.x, dz = drops[i].pos[2] - p->pos.z, d = dx * dx + dz * dz;
        if (fabsf(drops[i].pos[1] - p->pos.y) > 2 || d > PICKUP_REACH * PICKUP_REACH)
            continue;
        if (best < 0 || drops[i].seq < drops[best].seq)
            best = i;
    }
    return best;
}

int pickup_action(Player *p)
{
    const int best = drop_near(p);
    if (best < 0)
        return 0;
    printf("pickup: drop at %.1f %.1f %.1f picked up\n", drops[best].pos[0], drops[best].pos[1], drops[best].pos[2]);
    /* flags set now: a one-off drop does not come again. What does not fit stays where it lies (live DSR) */
    drops[best].n = event_lot_give(drops[best].it, drops[best].n);
    if (!drops[best].n)
        drop_remove(best);
    pickup_anim(p, 0);
    pickup_stats.taken++;
    return 1;
}

/* ---- pickup anim ---- */
/* a00 7520: the ground pickup (TECH_DEBT item-2). The exe never names it (the ESD plays it through the special-request
 * states 216-218, c1_3(3, f251() ...)), but the c0000 TAE does: 7520 and 7522 are the only a00 anims with the item
 * acquisition flags (ChrActionFlag 81 close-button disable 0-0.53 s, 80 cancel queue from 0.43 s, 75 cancel possible
 * from 0.53 s; DSAnimStudio's DS1 template). 7520 stays upright (pelvis 0.82 m), the right hand goes forward then up
 * with the item, 1.83 s (DSR cancels it from 0.43 s: a standing swipe, the user's playthrough). 7522 is the kneeling
 * reach into an open chest (live DSR 2026-12-29).
 * Until 2026-11-30 this was 7503, a kneel to the floor: the Orange Guidance Soapstone's use anim (goodsUseAnim 8). */
#define PICKUP_ANIM 7520
#define CHEST_ANIM 7522
#define PROMPT_T 0.6f  /* the next prompt, and the item box's OK, come this long into it (live DSR: 36 to 42 frames of 60) */
static float prompt_wait;
static int picking(const Player *p)
{
    const int id = player_event_anim_id(p);
    return id == PICKUP_ANIM || id == CHEST_ANIM;
}

void pickup_anim(Player *p, int chest)
{
    const int id = chest ? CHEST_ANIM : PICKUP_ANIM;
    if (!p || (player_event_anim_playing(p) && !picking(p)))
        return;
    prompt_wait = PROMPT_T;
    if (player_event_anim(p, id) <= 0)
        printf("pickup: anim %d not in this build\n", id);
    else if (model_anim(id) < 0)  /* in player.gd but not loaded (model.c MAX_ANIMS): bind pose */
        printf("pickup: anim %d has no model clip (model.c drops anims past MAX_ANIMS)\n", id);
}

/* ---- item get dialog (menu.drb F25: rows F25_item0 at the bottom, then up; each row's F25_text_line_02 holds
 * text_name, text_num and icon) ----
 * Live DSR 2026-12-29: it stays until its OK (Cross), the player free to walk and roll meanwhile; another item picked
 * up, the same one too, comes in at the bottom, the others move up; opening the Start menu does not close it */
#define ROWS 4  /* F25_item0..3 */
static struct { u32 item; int num; } rows[ROWS];
static int nrows;

void pickup_got(u32 item, int num)
{
    if (nrows == ROWS) {  /* a fifth item: the oldest row scrolls out (ASSUMED) */
        memmove(rows, rows + 1, (ROWS - 1) * sizeof rows[0]);
        nrows--;
    }
    rows[nrows].item = item, rows[nrows].num = num, nrows++;
    pickup_stats.dialog_rows = nrows;
}

static void dialog_close(void) { nrows = 0, pickup_stats.dialog_rows = 0; }

static int box_up(void) { return !strcmp(drb_screen(), "F25"); }

/* What Cross can do here, one entry a kind, in DSR's order (live 2026-12-29 and 30: the bloodstain first, a chest to open
 * or a lever and a corpse's treasure before a drop however near, a bonfire or someone to talk to before a drop too;
 * ASSUMED: where an event's action stands, someone against the others, and an object against the bloodstain, a corpse or a
 * bonfire), then the dialog's OK. The first one shows; Triangle goes round. */
static int treasure;       /* the one in reach: 1 a corpse's, 2 a chest's */
static int chosen, shown, nkinds;  /* Triangle's choice, 0 the first; what the prompt says; of how many */
static int kinds(int k[ACT_OK])
{
    const Player *p = prompt_pl;
    int n = 0;
    if (prompt_wait > 0)
        return 0;
    if (p && p->hp > 0 && (player_free(p) || picking(p))) {
        if (bonfire_stain_near())
            k[n++] = ACT_STAIN;
        if (hud_help(event_objact_prompt()))
            k[n++] = ACT_OBJECT;
        if ((treasure = event_treasure_near((const float[3]){p->pos.x, p->pos.y, p->pos.z})))
            k[n++] = ACT_TREASURE;
        if (event_stats.prompt >= 0 && hud_help(event_stats.prompt))
            k[n++] = ACT_EVENT;
        if (bonfire_prompt())
            k[n++] = ACT_BONFIRE;
        if (talk_prompt())
            k[n++] = ACT_TALK;
        if (drop_near(p) >= 0)
            k[n++] = ACT_DROP;
    }
    if (nrows && drb_ready() && box_up())  /* (not before it shows) */
        k[n++] = ACT_OK;
    return n;
}

/* once a frame: what the prompt shows is what Cross does */
static void choose(void)
{
    int k[ACT_OK], i = 0;
    shown = nkinds = 0;
    if (menu_open() || restmenu_open() || itemuse_asking())
        return;
    nkinds = kinds(k);
    while (i < nkinds && k[i] != chosen)
        i++;
    if (i == nkinds || nkinds < 2)
        i = 0, chosen = 0;
    shown = nkinds ? k[i] : 0;
}

static const char *act_text(int act)
{
    switch (act) {
    case ACT_STAIN: return hud_string(STR_STAIN);
    case ACT_OBJECT: return hud_help(event_objact_prompt());
    case ACT_TREASURE: return hud_string(treasure == 2 ? STR_CHEST : STR_PILLAGE);
    case ACT_EVENT: return hud_help(event_stats.prompt);
    case ACT_BONFIRE: return bonfire_prompt();
    case ACT_TALK: return talk_prompt();
    case ACT_DROP: return hud_string(STR_PICKUP);
    }
    return "OK";  /* Event_text 10010110 */
}

void pickup_prompt_after(float t) { prompt_wait = t; }

int pickup_choice(void) { return shown; }
void pickup_ok(void) { dialog_close(); }

int pickup_toggle(void)
{
    int k[ACT_OK], i = 0;
    const int n = kinds(k);
    if (n < 2)
        return 0;
    while (i < n && k[i] != shown)
        i++;
    chosen = k[(i + 1) % n];
    return 1;
}

void pickup_update(float dt)
{
    itemuse_update(dt);
    if (prompt_wait > 0)
        prompt_wait -= dt;
    if (falling.n && (falling.t -= dt) <= 0)
        player_drop();
    if (rest.n > 0 && prompt_pl && !player_event_anim_playing(prompt_pl))
        pickup_leave(rest.it, rest.n), rest.n = 0;
    pickup_stats.drops = ndrops;
    pickup_stats.shines = fx_shine_count();
    choose();
    if (menu_open() || restmenu_open())  /* a menu has the screen (drb holds one at a time): back when it closes */
        return;
    const int up = box_up();
    if (!nrows && !itemuse_asking()) {
        if (up)
            ui_req_dialog_close();
        return;
    }
    if (!up)
        ui_req_dialog_open("F25");
    if (ui_req_dialog_step() < 0) {
        printf("pickup: item get dialog failed to load\n");
        dialog_close();
        itemuse_cancel();
        ui_req_dialog_close();
    }
}

static int f25_name, f25_num;  /* text nodes of the row being drawn */
static const char *row_text(int node, const char *tag, void *ctx)
{
    (void)tag;
    const int *k = ctx;
    static char buf[48];
    if (node == f25_name)
        return item_name(rows[*k].item, buf, sizeof buf);
    if (node == f25_num)
        return snprintf(buf, sizeof buf, "%d", rows[*k].num), buf;
    return NULL;
}

void pickup_prompt_player(Player *p) { prompt_pl = p; }

static void dialog_draw(void)
{
    hud_begin();
    for (int k = 0; k < nrows; k++) {
        char path[32];
        snprintf(path, sizeof path, "F25/F25-00/F25_item%d", nrows - 1 - k);
        int r = drb_find(-1, path);
        if (r < 0)
            continue;
        drb_show(drb_child(r, "F25_text_line_00"), 0);  /* the message-only line layouts */
        drb_show(drb_child(r, "F25_text_line_01"), 0);
        int line = drb_child(r, "F25_text_line_02");
        f25_name = drb_child(line, "text_name"), f25_num = drb_child(line, "text_num");
        drb_draw(r, 0, 0, 0x80, row_text, &k);
        int ic = drb_child(line, "icon");
        static int logged;
        int shown = 0;
        if (ic >= 0) {
            const DrbNode *n = drb_node(ic);
            shown = drb_icon(rows[k].item, n->x0, n->y0, n->x1 - n->x0, n->y1 - n->y0, 0x80);
        }
        if (logged != (int)rows[k].item + shown) {  /* once per item and state */
            logged = (int)rows[k].item + shown;
            printf("pickup: dialog row %d item %08x node %d %s\n", k, (unsigned)rows[k].item, ic,
                   shown ? "drawn" : "not drawn yet");
        }
    }
    hud_end();
}

void pickup_draw(void)
{
    if (menu_open() || restmenu_open())
        return;
    if (nrows && drb_ready() && box_up())
        dialog_draw();
    itemuse_draw();
    if (shown && !itemuse_asking()) {
        char line[96];
        snprintf(line, sizeof line, HUD_S_CROSS ":%s", act_text(shown));
        hud_begin();
        hud_prompt(line, nkinds > 1 ? HUD_S_TRIANGLE ":Toggle" : NULL);
        hud_end();
    }
}

/* ---- boot / tests ---- */
void pickup_init(GSGLOBAL *gs, void *blob, unsigned size)
{
    if (blob && !fx_shine_init(gs, blob, size))
        printf("pickup: no shine (VRAM / RAM), items still picked up\n");
    free(blob);
}

void pickup_test_cmd(const char *cmd)
{
    int npc, n;
    unsigned long id;
    float x, y, z;
    if (sscanf(cmd, "drop %d %f %f %f", &npc, &x, &y, &z) == 4) {
        pickup_enemy_drop(npc, (const float[3]){x, y, z});
    } else if (sscanf(cmd, "droplot %d %f %f %f", &npc, &x, &y, &z) == 4) {  /* a drop of lot npc (any exported lot) */
        drop_lot(-1, npc, (const float[3]){x, y, z});
    } else if (sscanf(cmd, "droplot %d here", &npc) == 1 && prompt_pl) {  /* ... 0.5 m in front of the player */
        const Player *p = prompt_pl;
        drop_lot(-1, npc, (const float[3]){p->pos.x + 0.5f * sinf(p->yaw), p->pos.y, p->pos.z + 0.5f * cosf(p->yaw)});
    } else if (sscanf(cmd, "item %li %d", (long *)&id, &n) == 2) {  /* as dropped from the inventory (not taken from it) */
        pickup_player_drop(id, n, 0);
    } else if (sscanf(cmd, "expect drops %d", &n) == 1) {
        printf("TEST pickup expect drops %d: %s (%d)\n", n, ndrops == n ? "PASS" : "FAIL", ndrops);
    } else if (sscanf(cmd, "expect dialog %d", &n) == 1) {
        printf("TEST pickup expect dialog %d: %s (%d)\n", n, nrows == n ? "PASS" : "FAIL", nrows);
    } else if (sscanf(cmd, "expect shines %d", &n) == 1) {
        int s = fx_shine_count();
        printf("TEST pickup expect shines %d: %s (%d)\n", n, s == n ? "PASS" : "FAIL", s);
    } else if (sscanf(cmd, "expect act %d", &n) == 1) {  /* what the prompt offers: pickup.h ACT_*, 0 nothing */
        printf("TEST pickup expect act %d: %s (%d)\n", n, shown == n ? "PASS" : "FAIL", shown);
    } else if (!strcmp(cmd, "clear")) {
        pickup_clear();
    } else if (!strcmp(cmd, "summary")) {
        printf("TEST pickup summary: drops %d, shines %d, dialog rows %d, taken %d, rolled %d\n", ndrops,
               fx_shine_count(), nrows, pickup_stats.taken, pickup_stats.rolled);
    } else {
        printf("TEST pickup: unknown command '%s'\n", cmd);
    }
}
