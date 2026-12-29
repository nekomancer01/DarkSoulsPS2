/* The gesture bar (gesture.h) */
#include <libpad.h>
#include <stdio.h>
#include <string.h>
#include "gesture.h"
#include "menu.h"
#include "menu_i.h"
#include "restmenu.h"
#include "hud.h"
#include "items.h"
#include "player.h"
#include "progress.h"
#include "weapres.h"

enum { G_CLOSED, G_BAR, G_LIST };
#define ROWS 4
#define FIRST_SLOT 3      /* where the bar's cursor starts */
#define TEXT_IN 0.25f     /* the texts come in over this, */
#define TEXT_FROM 0x4C    /* from this alpha; all else is there at once */
#define WAIT 2.0f         /* a chosen gesture whose animation does not come by then is dropped */

/* By gesture number - 1, the order of the list: its goods row, which has its name and picture */
static const u16 GOODS[GESTURE_N] = {9001, 9008, 9009, 9000, 9006, 9003, 9013, 9002, 9004, 9005, 9010, 9011, 9012, 9014, 9007};
/* By goods row - 9000: the a00 animation of its ESD state; the request that leads there is row - 9000 + REQ_GESTURE */
static const u16 ANIM[GESTURE_N] = {6800, 6805, 6820, 6810, 6825, 6830, 6815, 6801, 6802, 6803, 6804, 6806, 6807, 6808, 6809};
/* F15's places from left to right */
static const char *const PLACE[GESTURE_SLOTS] = {"1_0", "1_1", "2_2", "1_2", "0_2", "1_3", "1_4"};

static int mode, slot, sel, top;
static u8 list[GESTURE_N];  /* the known ones' numbers */
static int list_n;
static float shown;         /* s since it opened */
static int chosen;          /* number of the gesture to play, 0 none, */
static float waited;        /* s since */

static u32 item(int g) { return ITEM_GOODS | GOODS[g - 1]; }
static int anim(int g) { return ANIM[GOODS[g - 1] - 9000]; }
static int at_slot(int k) { return prog.gesture_slot[k] <= GESTURE_N ? prog.gesture_slot[k] : 0; }

int gesture_open(void) { return mode != G_CLOSED; }

static void close(void)
{
    mode = G_CLOSED;
    drb_close();
}

static void list_open(void)
{
    list_n = sel = top = 0;
    for (int g = 1; g <= GESTURE_N; g++)
        if (prog.gestures >> (g - 1) & 1)
            list[list_n++] = g;
    if (list_n)
        mode = G_LIST;
}

/* the gesture into the bar's place under the cursor; one that is on the bar already changes places with it */
static void assign(int g)
{
    for (int k = 0; k < GESTURE_SLOTS; k++)
        if (at_slot(k) == g)
            prog.gesture_slot[k] = prog.gesture_slot[slot];
    prog.gesture_slot[slot] = g;
    progress_touch();
}

static void input(u16 hit)
{
    if (mode == G_BAR) {
        if (hit & PAD_LEFT) slot = menu_move(slot, GESTURE_SLOTS, -1);
        if (hit & PAD_RIGHT) slot = menu_move(slot, GESTURE_SLOTS, 1);
        if (hit & PAD_CIRCLE)
            close();
        else if ((hit & PAD_CROSS) && at_slot(slot)) {
            chosen = at_slot(slot), waited = 0;
            close();
        } else if (hit & PAD_TRIANGLE)
            list_open();
        return;
    }
    if (hit & PAD_UP) sel = menu_move(sel, list_n, -1);
    if (hit & PAD_DOWN) sel = menu_move(sel, list_n, 1);
    if ((hit & PAD_L2) && sel) sel--;  /* (one row, no further than the ends) */
    if ((hit & PAD_R2) && sel < list_n - 1) sel++;
    if (sel < top) top = sel;
    if (sel > top + ROWS - 1) top = sel - ROWS + 1;
    if (hit & PAD_CROSS)
        assign(list[sel]);
    if (hit & (PAD_CROSS | PAD_CIRCLE))
        mode = G_BAR;
}

int gesture_update(unsigned short pressed, unsigned short held, float dt, const Player *p)
{
    if (chosen && (waited += dt) > WAIT)
        chosen = 0;
    if (mode == G_CLOSED) {
        weapres_anim_want(chosen ? anim(chosen) : 0);
        for (int k = 0; k < GESTURE_SLOTS; k++)  /* (their cards kept here: the bar is complete at once) */
            if (at_slot(k))
                item_want(item(at_slot(k)));
        if (!(pressed & PAD_SELECT) || menu_open() || restmenu_open() || !p || p->hp <= 0)
            return 0;
        mode = G_BAR, slot = FIRST_SLOT, shown = 0;
        ui_set_pos((const float[3]){p->pos.x, p->pos.y, p->pos.z});
        drb_open("F15");
        return 1;
    }
    ui_set_pos((const float[3]){p->pos.x, p->pos.y, p->pos.z});
    if (drb_step() < 0 || p->hp <= 0 || (pressed & PAD_START)) {  /* Start closes it and opens nothing (live DSR) */
        close();
        return 1;
    }
    shown += dt;
    input(menu_repeat(pressed, held, 0, dt));
    for (int k = 0; k < GESTURE_SLOTS; k++)
        if (at_slot(k))
            item_want(item(at_slot(k)));
    for (int k = top - 1; mode == G_LIST && k <= top + ROWS; k++)
        if (k >= 0 && k < list_n)
            item_want(item(list[k]));
    const int g = chosen ? chosen : at_slot(slot);
    weapres_anim_want(g ? anim(g) : 0);
    return 1;
}

int gesture_request(void)
{
    if (!chosen || !weapres_anim_ready(anim(chosen)))
        return 0;
    const int req = GOODS[chosen - 1] - 9000 + REQ_GESTURE;
    chosen = 0;  /* (what plays keeps its animation: weapres.c) */
    return req;
}

/* ---- drawing ---- */

static const char *text(int node, const char *tag, void *ctx)
{
    static char name[48];
    (void)node, (void)ctx;
    if (!tag)
        return NULL;
    if (!strcmp(tag, "selectGesture"))
        return at_slot(slot) ? item_name(item(at_slot(slot)), name, sizeof name) : "";
    if (!strcmp(tag, "lineHelp"))
        return mode == G_LIST ? "Select gesture to assign" : "Select gesture to use";
    if (!strcmp(tag, "keyGuide"))
        return mode == G_LIST ? "D-pad:Select " HUD_S_CROSS ":Enter " HUD_S_CIRCLE ":Close" :
               "D-pad:Select " HUD_S_CROSS ":Confirm " HUD_S_TRIANGLE ":Switch " HUD_S_CIRCLE ":Close";
    return NULL;
}

static void picture(int b, int g, int seal)
{
    if (!g)
        return;
    drb_draw(drb_child(b, "icon_plate_0"), 0, 0, 0x80, NULL, 0);
    menu_icon_at(item(g), drb_child(b, "icon"));
    if (seal)
        drb_draw(drb_child(b, "icon_owner0"), 0, 0, 0x80, NULL, 0);
}

static int worn(int g)
{
    for (int k = 0; k < GESTURE_SLOTS; k++)
        if (at_slot(k) == g)
            return 1;
    return 0;
}

static void draw_list(int panel)
{
    char nm[20], name[48];
    snprintf(nm, sizeof nm, "list_cursor%d_0", sel - top);
    drb_place(drb_child(panel, "list_cursor"), drb_child(panel, nm));
    for (int r = 0; r < ROWS; r++) {
        snprintf(nm, sizeof nm, "button%d_0", r);
        menu_show(panel, nm, 0);
    }
    const int sb = menu_scroll_hide(panel);
    drb_draw(panel, 0, 0, 0x80, text, 0);
    menu_scroll_draw(sb, top, ROWS, list_n, 0x80);
    for (int r = 0; r < ROWS && top + r < list_n; r++) {
        const int g = list[top + r];
        snprintf(nm, sizeof nm, "button%d_0", r);
        picture(drb_child(panel, nm), g, worn(g));
        snprintf(nm, sizeof nm, "list%d", r);
        drb_text(drb_child(drb_child(panel, nm), "text_gesture0"), 0, 0, item_name(item(g), name, sizeof name), 0x80);
    }
}

void gesture_draw(void)
{
    if (mode == G_CLOSED || !drb_ready())
        return;
    const int root = drb_find(-1, "F15"), bar = drb_child(root, "gesture_select"), panel = drb_child(root, "data_list");
    char nm[20];
    hud_begin();
    drb_show(panel, 0);
    for (int k = 0; k < GESTURE_SLOTS; k++) {
        snprintf(nm, sizeof nm, "button%s", PLACE[k]);
        menu_show(bar, nm, 0);
    }
    snprintf(nm, sizeof nm, "cursor%s", PLACE[slot]);
    drb_place(drb_child(bar, "cursor"), drb_child(bar, nm));
    drb_text_alpha(shown < TEXT_IN ? TEXT_FROM + (int)((0x80 - TEXT_FROM) * shown / TEXT_IN) : 0x80);
    drb_draw(root, 0, 0, 0x80, text, 0);
    drb_text_alpha(0x80);
    for (int k = 0; k < GESTURE_SLOTS; k++) {
        snprintf(nm, sizeof nm, "button%s", PLACE[k]);
        picture(drb_child(bar, nm), at_slot(k), 0);
    }
    if (mode == G_LIST)
        draw_list(panel);
    hud_end();
}

/* ---- tests ---- */

void gesture_test_cmd(const char *cmd)
{
    static const char *const NAMES[] = {"closed", "bar", "list"};
    char w[12];
    int n, k = 0, used = 0;
    if (sscanf(cmd, "at %11s %d", w, &n) == 2) {
        const int row = mode == G_LIST ? sel : slot;
        printf("TEST gesture %s: %s (%s %d)\n", cmd, !strcmp(w, NAMES[mode]) && row == n ? "PASS" : "FAIL", NAMES[mode], row);
    } else if (sscanf(cmd, "at %11s", w) == 1) {
        printf("TEST gesture %s: %s (%s)\n", cmd, !strcmp(w, NAMES[mode]) ? "PASS" : "FAIL", NAMES[mode]);
    } else if (!strncmp(cmd, "slots", 5)) {  /* the seven places' gesture numbers */
        for (const char *s = cmd + 5; k < GESTURE_SLOTS && sscanf(s, "%d%n", &n, &used) == 1 && n == at_slot(k); k++)
            s += used;
        printf("TEST gesture %s: %s (%d %d %d %d %d %d %d)\n", cmd, k == GESTURE_SLOTS ? "PASS" : "FAIL", at_slot(0),
               at_slot(1), at_slot(2), at_slot(3), at_slot(4), at_slot(5), at_slot(6));
    } else if (sscanf(cmd, "learn %d", &n) == 1) {  /* 0: all */
        for (int g = 1; g <= GESTURE_N; g++)
            if (!n || g == n)
                progress_gesture_learn(g);
    } else
        printf("TEST gesture: FAIL, unknown command '%s'\n", cmd);
}
