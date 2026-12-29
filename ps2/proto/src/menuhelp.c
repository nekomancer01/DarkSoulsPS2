/* What a menu's numbers mean (menuhelp.h) */
#include <libpad.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "menuhelp.h"
#include "menu_i.h"
#include "hud.h"
#include "items.h"
#include "itempage.h"
#include "portrait.h"

static const DrbHelp *rows;
static int n;       /* rows, column by column; */
static int extra;   /* 1: and rows[n], the attack type beside the first row */
static int at;

const char *help_layout(int where, u32 id)
{
    static const char *const wep[4][3] = {{"I01-04", "I01-05", "I01-06"}, {"I02-03", "I02-04", "I02-07"},
                                          {"S02-10", "S02-11", "S02-12"}, {"C01-06", "C01-07", "C01-08"}};
    static const char *const armour[4] = {"I01-07", "I02-05", "S02-13", NULL}, *const ammo[4] = {"I01-09", "I02-06"};
    switch (item_tab(id)) {
    case TAB_WEAPON: return wep[where][itempage_set(id)];
    case TAB_ARMOR: return armour[where];
    case TAB_AMMO: return ammo[where];
    case TAB_SPELL: return where == HELP_INV ? "I01-08" : NULL;
    default: return NULL;
    }
}

void help_open(const char *layout)
{
    n = layout ? drb_help(layout, &rows) : 0;
    extra = n && rows[n - 1].apart;
    n -= extra, at = 0;
}

void help_close(void) { n = 0; }
int help_on(void) { return n > 0; }
const char *help_text(void) { return n ? drb_string(rows[at].str) : ""; }

static int top(int k) { return !k || rows[k].col != rows[k - 1].col; }

/* the row beside the one under the cursor: the nearest one of the next column, the upper of two. The attack type is a
 * column of its own, for the top rows only */
static int beside(int d)
{
    const int cols = (extra && rows[n].col > rows[n - 1].col ? rows[n].col : rows[n - 1].col) + 1;
    int c = menu_move(rows[at].col, cols, d), best = at, bd = 1 << 16;
    if (extra && c == rows[n].col && at < n && !top(at))
        c = menu_move(c, cols, d);
    for (int k = 0; k < n + extra; k++)
        if (rows[k].col == c && (k < n || at == n || top(at)) && abs(rows[k].y - rows[at].y) < bd)
            bd = abs(rows[k].y - rows[at].y), best = k;
    return best;
}

/* the row below or above: on through the next column, from the last to the first; a repeat stops at the column's end. The
 * attack type is only on the way where there is no second column */
static int along(int d)
{
    const int lone = extra && !rows[n - 1].col;
    if (at == n)
        return d > 0 ? 1 : n - 1;
    if (menu_again() && (d < 0 ? top(at) : at == n - 1 || top(at + 1)))
        return at;
    if (d < 0 ? !at : at == n - 1)
        return lone ? n : d < 0 ? n - 1 : 0;
    return at + d;
}

void help_input(u16 hit)
{
    if (hit & PAD_UP) at = along(-1);
    if (hit & PAD_DOWN) at = along(1);
    if (hit & PAD_LEFT) at = beside(-1);
    if (hit & PAD_RIGHT) at = beside(1);
    if (hit & PAD_CIRCLE) help_close();
}

/* DSR shows what is behind at 0.215 of its brightness, the row as it was under the list cursors' ink (0x762a06, a fifth of
 * it) in a frame */
#define DARK 0x65
#define EDGE_X 1.5f
#define EDGE_Y 2
#define MARGIN 8  /* the texts end this far from the screen's edge (ASSUMED: DSR's narrower font needs no squeezing) */
void help_draw(void)
{
    const DrbNode *r = n ? drb_node(rows[at].node) : NULL;
    if (!r)
        return;
    const float x0 = r->x0, x1 = r->x1, y0 = r->y0, y1 = r->y1, w = x1 - x0;
    hud_fill(0, 0, 640, y0, 0, 0, 0, DARK);
    hud_fill(0, y1, 640, 448 - y1, 0, 0, 0, DARK);
    hud_fill(0, y0, x0, y1 - y0, 0, 0, 0, DARK);
    hud_fill(x1, y0, 640 - x1, y1 - y0, 0, 0, 0, DARK);
    hud_fill(x0, y0, w, y1 - y0, 0x76, 0x2A, 0x06, 0x19);
    hud_fill(x0, y0, w, EDGE_Y, 0x55, 0x23, 0x0B, 0x80);
    hud_fill(x0, y1 - EDGE_Y, w, EDGE_Y, 0x55, 0x23, 0x0B, 0x80);
    hud_fill(x0, y0, EDGE_X, y1 - y0, 0x44, 0x1D, 0x0A, 0x80);
    hud_fill(x1 - EDGE_X, y0, EDGE_X, y1 - y0, 0x44, 0x1D, 0x0A, 0x80);
    portrait_hole();
    /* the text below: from the row's left edge, about its middle or to its right edge, by the third of the screen the row's
     * middle is in; its lines start in one place */
    const float mid = (x0 + x1) / 2;
    char line[128];
    float wide = 0;
    int len;
    for (const char *s = help_text(); *s; s += len + (s[len] != 0)) {
        len = strcspn(s, "\n");
        snprintf(line, sizeof line, "%.*s", len, s);
        wide = hud_text_width(line) > wide ? hud_text_width(line) : wide;
    }
    const float room = mid < 640 / 3.0f ? 640 - MARGIN - x0 : mid < 1280 / 3.0f ? 640 - 2 * MARGIN : x1 - MARGIN;
    const float k = wide > room ? room / wide : 1;
    float x = mid < 640 / 3.0f ? x0 : mid < 1280 / 3.0f ? mid - wide * k / 2 : x1 - wide * k, y = y1;
    x = x < MARGIN ? MARGIN : x + wide * k > 640 - MARGIN ? 640 - MARGIN - wide * k : x;
    hud_solid_depth(1);
    for (const char *s = help_text(); *s; s += len + (s[len] != 0), y += hud_line_height()) {
        len = strcspn(s, "\n");
        snprintf(line, sizeof line, "%.*s", len, s);
        hud_text_ex(x, y, line, 0x80, 0x80, 0x80, 0x80, 0, k, 1);
    }
    hud_solid_depth(0);
}
