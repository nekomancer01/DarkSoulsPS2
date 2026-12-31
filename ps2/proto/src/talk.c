/* People's talk scripts and what they open (talk.h). The commands' and functions' meaning: read off how the scripts use
 * them and checked on live DSR 2026-12-30 (notes/MENUS.md section 13) */
#include <kernel.h>
#include <libpad.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "talk.h"
#include "chunk.h"
#include "drb.h"
#include "enemy.h"
#include "esd.h"
#include "event.h"
#include "flags.h"
#include "gesture.h"
#include "hud.h"
#include "items.h"
#include "itemuse.h"
#include "menu.h"
#include "pack.h"
#include "pickup.h"
#include "progress.h"
#include "restmenu.h"
#include "save.h"
#include "shopmenu.h"
#include "world.h"

#define HEAD 4096          /* talk.bin up to its BLOB chunk */
#define PART (29 << 10)    /* the largest script with its texts (export_talk.py prints it: 28 KB) */
#define NEAR 15.0f         /* whose script runs (theirs ask for up to 10 m; ASSUMED) */
#define ROWS_MAX 16
#define PRAY_FLAGS 840     /* .. 859: "the motion is under way", put back off by the event that plays it in DSR */
#define MENU_ITEM_GOT 63   /* function 25's number for the item get dialog; the others: restmenu_screen */
#define SOUL_KEEPER 390    /* .. 399: a fire keeper's soul, kept: what it pays for (c1_59, a stronger Estus Flask) is not here */
#define PRAY_T 2.5f        /* a covenant's motion, c1_68's own number: no event ends it here */

typedef struct { u32 talk; s32 entity; u32 map; float pos[3]; } Who;
typedef struct { u32 talk, off, size; } Dir;
typedef struct { u32 row, text, ms; } Line;
typedef struct { u32 id, text; } Text;

static u8 head[HEAD] __attribute__((aligned(64)));
static u8 part[PART] __attribute__((aligned(64)));
static const Who *who;
static const Dir *dir;
static int nwho, ndir;
static unsigned blob_off;

/* the one near: who[at], its script loaded (st 2), being read (1) */
static int at = -1, st, ticket, reads;
static EsdProgram prog_;
static EsdCtx ctx;
static const s32 *big;
static const Line *lines;
static const Text *texts;
static const ShopRow *shop;
static const char *strs;
static const struct { u32 from, to, soul; } *made;  /* SOUL: the weapons a boss's soul makes, by a smith */
static const s32 *sell;       /* SELL: what Frampt gives */
static int nbig, nlines, ntexts, nshop, nmade;

static Player *pl;
static float dist, angle;     /* to it; between where the player looks and it, degrees */
static int prompt, asked;     /* its prompt's text id (-1 none), Cross on it */
static int line = -1;         /* being said */
static float line_t;
static const char *rows[ROWS_MAX];
static int row_id[ROWS_MAX], nrow, list_up;  /* list_up: asked for, once the state's rows are all there */
static int list_res;          /* f23: the row chosen, 0 closed, -1 not yet */
static int box_res;           /* f22: 1 OK / YES, 2 NO, 0 closed */
static int box_up;            /* f21 */
static float idle_t;          /* since the last menu went: the next one often follows at once */
static float pray_t;          /* > 0: until its flag goes off again */
static int pray_flag;

/* ---- the file ---- */

void talk_init(void)
{
    unsigned off, size, n1, n2;
    ChunkFile f;
    if (!items_raw("talk.bin", &off, &size) || !items_raw_read(off, head, sizeof head) ||
        !chunk_open_part(&f, head, sizeof head, size, CHUNK_ID('T', 'L', 'K', 'S'), "talk.bin")) {
        printf("talk: no talk.bin: nobody speaks\n");
        return;
    }
    who = chunk_get(&f, CHUNK_ID('W', 'H', 'O', ' '), 1, &n1);
    dir = chunk_get(&f, CHUNK_ID('T', 'D', 'I', 'R'), 1, &n2);
    const void *b = chunk_get(&f, CHUNK_ID('B', 'L', 'O', 'B'), 1, NULL);
    if (!who || !dir || !b)
        return;
    nwho = n1 / sizeof(Who), ndir = n2 / sizeof(Dir), blob_off = off + chunk_offset(&f, b);
    printf("talk: %d people\n", nwho);
}

/* a script's integer; one over 2^24 is a place in BIGN (export_esd.py) */
static s32 whole(float v)
{
    const int k = -1000000 - (int)v;
    return k >= 0 && k < nbig ? big[k] : (s32)v;
}

static const char *text_of(s32 id)
{
    for (int i = 0; i < ntexts; i++)
        if ((s32)texts[i].id == id)
            return strs + texts[i].text;
    return "";
}

static int line_at(u32 row)
{
    for (int i = 0; i < nlines; i++)
        if (lines[i].row == row)
            return i;
    return -1;
}

/* ---- the script's view ---- */

static void menus_away(void)
{
    if (restmenu_peoples())
        restmenu_blank();
    list_res = 0, box_up = 0;
}

int talk_soul_weapon(u32 id, int j, int undo, u32 *to, u32 *soul)
{
    for (int i = 0; st == 2 && i < nmade; i++)
        if ((undo ? ITEM_BASE(id) == made[i].to : id == made[i].from) && !j--)
            return *to = undo ? made[i].from : made[i].to, *soul = undo ? 0 : ITEM_GOODS | made[i].soul, 1;
    return 0;
}

static int env(EsdCtx *c, int id, const float *a, int n, float *out)
{
    (void)c;
    float v = 0;  /* the ones not here: nobody attacks, nobody hits them (enemy-14) */
    switch (id) {
    case 1: v = dist; break;
    case 2: v = line < 0; break;
    case 4: v = asked; break;
    case 6: case 8: v = angle; break;  /* (6: seen from them, ASSUMED the same) */
    case 14: v = prompt >= 0; break;
    case 15: v = n > 0 && flag_get(whole(a[0])); break;
    case 16: v = n > 1 && inv_count((u32)(a[0] == 3 ? 4 : a[0]) << 28 | (u32)whole(a[1])) > 0; break;  /* 3: goods */
    case 21: v = box_up; break;
    case 22: v = box_res; break;
    case 23: v = list_res; break;
    case 25: v = n > 0 && (a[0] == MENU_ITEM_GOT ? pickup_stats.dialog_rows > 0 : restmenu_screen() == (int)a[0]); break;
    case 28: v = shop_bought(); break;
    case 31: v = !pl || pl->hp <= 0; break;
    case 32: v = !restmenu_open(); break;
    case 45: v = n > 2 && a[0] == 11 && prog.covenant == (int)a[2]; break;  /* a value of the player's: 11 the covenant */
    default: return 0;
    }
    *out = v;
    return 1;
}

static void say(u32 row)
{
    line = line_at(row), line_t = 0;
}

static void dialog(int type, s32 text)
{
    const char *s = text_of(text);
    restmenu_people();
    box_up = 1, box_res = 0;
    if (type == 7)
        restmenu_say(s);
    else if (type == 1)
        restmenu_note(s);
    else
        restmenu_ask(s);
}

/* given (what does not fit lies on the ground, as with any award) or, n < 0, taken */
static void goods(u32 id, int n)
{
    if (n < 0) {
        inv_add(id, n);
        equip_check();
        return;
    }
    const PickItem it = {.item = id, .num = n - inv_give(id, n, 0)};
    if (it.num > 0)
        pickup_rest(&it, 1);
}

static void screen(int what)
{
    restmenu_people();
    restmenu_go(what);
}

static int cmd(EsdCtx *c, int bank, int id, const float *a, int n)
{
    (void)c;
    const s32 k = n ? whole(a[0]) : 0;
    if (bank != 1)
        return 0;
    switch (id) {
    case 1: say(k); break;
    case 6: prompt = k; break;
    case 9: line = -1; break;
    case 10: list_up = 1, list_res = -1; break;  /* (rows still follow it) */
    case 11:
        flag_set(k, a[1] != 0);
        if (a[1] != 0 && pray_t < 0 && k >= PRAY_FLAGS && k < PRAY_FLAGS + 20)
            pray_flag = k, pray_t = PRAY_T;
        break;
    case 12: case 18: menus_away(); break;
    case 17: dialog(k, whole(a[1])); break;
    case 19:
        if (nrow < ROWS_MAX && (whole(a[2]) < 0 || flag_get(whole(a[2]))))
            row_id[nrow] = k, rows[nrow++] = text_of(whole(a[1]));
        break;
    case 20: nrow = 0; break;
    case 22: {
        int i = 0, m;
        while (i < nshop && (s32)shop[i].row < k)
            i++;
        for (m = i; m < nshop && (s32)shop[m].row <= whole(a[1]); m++)
            ;
        shop_stock(shop + i, m - i);
        screen(REST_SHOP);
        break;
    }
    case 23: screen(REST_REPAIR); break;
    case 24: screen(k ? REST_ARMOR : REST_WEAPON); break;
    case 28: screen(REST_ATTUNE); break;
    case 30: screen(REST_BOX); break;
    case 32: case 35: menus_away(); break;
    case 46: shop_feed(sell), screen(REST_FEED); break;
    case 47:
        if (k == 11)
            progress_covenant((int)a[2]);
        break;
    case 48: screen(REST_MODIFY); break;
    case 49: restmenu_way(k, whole(a[1])); break;
    case 52:
        if (k == 3 && !(a[2] < 0 && a[1] >= SOUL_KEEPER && a[1] < SOUL_KEEPER + 10))
            goods(ITEM_GOODS | (u32)whole(a[1]), (int)a[2]);
        break;
    case 60: case 68: pray_t = -1; break;  /* the next flag set is the event's that ends it */
    case 65:  /* shown as an item is: the gesture's goods row */
        if (k == 3)
            pickup_got(ITEM_GOODS | (u32)whole(a[1]), (int)a[2]);
        break;
    case 66: progress_gesture_learn(k); break;
    default: return 0;
    }
    return 1;
}

/* ---- who is near ---- */

static int place(const Who *w, V3 *p)
{
    int dead = 0, active = 1;
    *p = v3(w->pos[0], w->pos[1], w->pos[2]);
    if (!world_has_map(w->map))
        return 0;
    if (w->entity > 0 && (enemy_entity(w->entity, p, &dead, NULL, &active) < 0 || dead || !active))
        return 0;
    return 1;
}

static void prayed(void)  /* the motion's flag goes off again */
{
    if (pray_t > 0)
        flag_set(pray_flag, 0);
    pray_t = 0;
}

static void leave(void)
{
    prayed();
    if (restmenu_peoples())
        restmenu_close();
    at = -1, st = 0, line = -1, prompt = -1, asked = nrow = box_up = 0;
}

static int start(void)
{
    ChunkFile f;
    unsigned n[5], ns = 0;
    const Dir *d = dir;
    while (d->talk != who[at].talk)
        d++;
    if (!chunk_open(&f, part, d->size, CHUNK_ID('T', 'A', 'L', 'K'), "talk.bin part"))
        return 0;
    const void *e = chunk_get(&f, CHUNK_ID('E', 'S', 'D', ' '), 1, NULL);
    big = chunk_get(&f, CHUNK_ID('B', 'I', 'G', 'N'), 1, &n[0]);
    lines = chunk_get(&f, CHUNK_ID('L', 'I', 'N', 'E'), 1, &n[1]);
    texts = chunk_get(&f, CHUNK_ID('E', 'V', 'T', 'X'), 1, &n[2]);
    shop = chunk_get(&f, CHUNK_ID('S', 'H', 'O', 'P'), 1, &n[3]);
    strs = chunk_get(&f, CHUNK_ID('T', 'E', 'X', 'T'), 1, &n[4]);
    made = chunk_opt(&f, CHUNK_ID('S', 'O', 'U', 'L'), 1, &ns);
    sell = chunk_opt(&f, CHUNK_ID('S', 'E', 'L', 'L'), 1, NULL);
    nmade = ns / sizeof *made;
    if (!e || !big || !lines || !texts || !shop || !strs || !esd_load(&prog_, e))
        return 0;
    nbig = n[0] / 4, nlines = n[1] / sizeof(Line), ntexts = n[2] / sizeof(Text), nshop = n[3] / sizeof(ShopRow);
    esd_ctx_init(&ctx, &prog_, ESD_TALK, NULL, env, cmd);
    prompt = -1, line = -1, nrow = 0, list_res = box_res = box_up = asked = list_up = 0, pray_t = 0;
    esd_start(&ctx);
    return 1;
}

static void choose(void)
{
    int best = -1;
    float bd = NEAR;
    V3 p;
    for (int i = 0; i < nwho; i++) {
        const float dx = who[i].pos[0] - pl->pos.x, dz = who[i].pos[2] - pl->pos.z;
        if (dx * dx + dz * dz > (NEAR + 30) * (NEAR + 30) || !place(&who[i], &p))
            continue;
        const float d = v3len(v3sub(p, pl->pos));
        if (d < bd)
            bd = d, best = i;
    }
    if (ticket || best == at)
        return;
    if (at >= 0 && best >= 0 && (line >= 0 || restmenu_peoples()))
        return;  /* (not in the middle of a word) */
    leave();
    if (best < 0)
        return;
    const Dir *d = dir;
    while (d < dir + ndir && d->talk != who[best].talk)
        d++;
    if (d == dir + ndir || d->size > PART) {
        static int told;
        if (!told++)
            printf("TEST error: talk: %u: no script of at most %d B\n", (unsigned)who[best].talk, PART);
        return;
    }
    if ((ticket = items_raw_start(blob_off + d->off, part, d->size)) > 0)
        at = best, st = 1, reads++;
    else
        ticket = 0;  /* every request slot taken: next frame */
}

void talk_update(Player *p, float dt)
{
    pl = p;
    if (!nwho)
        return;
    int got;
    if (ticket && pack_req_done(ticket, &got)) {
        ticket = 0;
        InvalidDCache(part, part + PART - 1);
        st = at >= 0 && got > 0 && start() ? 2 : 0;
        if (!st)
            at = -1;
    }
    if (p->hp > 0)
        choose();
    else if (st == 2)  /* a death ends it (their script starts anew after the respawn) */
        leave();
    drb_near_people(st == 2 && dist < 5);
    if (st != 2 || menu_open())  /* (the Start menu is up: their script waits. ASSUMED) */
        return;
    V3 q;
    if (!place(&who[at], &q)) {
        leave();
        return;
    }
    const float dx = q.x - p->pos.x, dz = q.z - p->pos.z;
    float a = atan2f(dx, dz) - p->yaw;
    a = fabsf(atan2f(sinf(a), cosf(a)));
    /* (on the plan: live DSR, Frampt, 1 m lower, whose script asks for 3.5 m, answers from 3.4 and not from 3.7) */
    dist = sqrtf(dx * dx + dz * dz), angle = a * 57.29578f;
    if (line >= 0 && (line_t += dt) * 1000 >= lines[line].ms) {
        const u32 next = lines[line].row + 1;
        line = line_at(next), line_t = 0;
    }
    if (pray_t > 0 && pray_t <= dt)
        prayed();
    else if (pray_t > 0)
        pray_t -= dt;
    ctx.dt = dt;
    esd_update(&ctx);
    if (list_up) {
        restmenu_people();
        restmenu_list(rows, nrow);
        list_up = 0;
    }
    asked = 0;
    /* a menu that nothing followed gives the screen back */
    idle_t = restmenu_idle() ? idle_t + dt : 0;
    if (idle_t > 0.5f)
        restmenu_close();
}

/* ---- the pad ---- */

const char *talk_prompt(void) { return st == 2 && prompt > 0 && line < 0 ? hud_help(prompt) : NULL; }
int talk_action(void) { return asked = talk_prompt() != NULL; }

int talk_input(u16 pressed, u16 held, float dt)
{
    if (st != 2)
        return 0;
    if (!restmenu_peoples()) {
        if (menu_open() || gesture_open() || itemuse_asking())
            return 0;
        if (line >= 0 && (pressed & PAD_CROSS) && !pickup_choice()) {  /* to the next line (live DSR) */
            line_t = 1e6f;
            return 2;
        }
        return 0;
    }
    switch (restmenu_update(pressed, held, dt)) {
    case REST_PICK: list_res = row_id[restmenu_row()]; break;
    case REST_BACK: list_res = 0, box_up = 0; break;
    case REST_YES: case REST_OK: box_up = 0, box_res = 1; break;
    case REST_NO: box_up = 0, box_res = 2; break;
    }
    return 1;
}

/* ---- the line ---- */

#define LINE_Y 404.0f  /* live DSR: 0.925 of the height, in the middle */
void talk_draw(void)
{
    if (st != 2 || line < 0 || menu_open())
        return;
    const char *s = strs + lines[line].text;
    float y = LINE_Y;
    char b[128];
    hud_begin();
    while (*s) {  /* (a text with a line break in it) */
        const int n = strcspn(s, "\n");
        snprintf(b, sizeof b, "%.*s", n, s);
        hud_text(320 - hud_text_width(b) / 2, y, b, 0x80, 0x80, 0x80, 0);
        y += hud_line_height(), s += n + (s[n] != 0);
    }
    hud_end();
}

/* ---- tests ---- */

int talk_test_cmd(const char *cmd, float t, u16 *pad)
{
    static float quiet, press;
    int n;
    if (sscanf(cmd, "meet %d", &n) == 1) {
        const int is = st == 2 ? (int)who[at].talk : 0;
        if (is != n && t < 30)
            return 1;
        printf("TEST talk meet %d: %d after %.1f s %s\n", n, is, t, is == n ? "PASS" : "FAIL");
    } else if (!strcmp(cmd, "on")) {
        if (t < 0.1f)
            quiet = press = 0;
        quiet = line >= 0 ? 0 : quiet + ctx.dt;
        if (line >= 0 && (press += ctx.dt) > 0.3f)
            *pad |= PAD_CROSS, press = 0;
        if (quiet < 0.8f && t < 90)
            return 1;
        printf("TEST talk on: %.1f s %s\n", t, t < 90 ? "PASS" : "FAIL");
    } else if (sscanf(cmd, "state %d", &n) == 1) {
        const int is = st == 2 ? esd_state(&ctx, 0) : -1;
        printf("TEST talk state %d: %d %s\n", n, is, is == n ? "PASS" : "FAIL");
    } else if (sscanf(cmd, "reads %d", &n) == 1)
        printf("TEST talk reads %d: %d %s\n", n, reads, reads <= n ? "PASS" : "FAIL");
    else if (sscanf(cmd, "menu %d", &n) == 1)
        printf("TEST talk menu %d: %d %s\n", n, restmenu_peoples(), restmenu_peoples() == n ? "PASS" : "FAIL");
    else if (!strncmp(cmd, "says ", 5)) {
        const char *s = st == 2 && line >= 0 ? strs + lines[line].text : "";
        const int same = cmd[5] == '-' ? !*s : !strncmp(s, cmd + 5, strlen(cmd + 5));
        printf("TEST talk says \"%s\": \"%s\" %s\n", cmd + 5, s, same ? "PASS" : "FAIL");
    } else
        printf("TEST error: talk %s\n", cmd);
    return 0;
}
