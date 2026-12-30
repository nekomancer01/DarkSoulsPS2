/* A shop, Frampt's Feed and Attune Magic (shopmenu.h) */
#include <libpad.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "shopmenu.h"
#include "restmenu.h"
#include "restmenu_i.h"
#include "menu_i.h"
#include "hud.h"
#include "items.h"
#include "itempage.h"
#include "flags.h"
#include "progress.h"
#include "save.h"

#define ROWS 4  /* a list shows */

static int what;               /* REST_SHOP, REST_FEED, REST_ATTUNE */
static u16 list[INV_MAX];      /* menu_entry's */
static int n, sel, top, page, tab, tab_top[TAB_COUNT];
static u8 has[TAB_COUNT];
static const ShopRow *wares;
static int nwares, bought;
static const s32 *values;      /* SELL: how many, the values, then which one each item has */
static int slot, picking, column;  /* Attune: the slot under the cursor, choosing its spell, the character column */

void shop_stock(const ShopRow *rows, int count)
{
    wares = rows, nwares = count;
    if (nwares > SHELF_MAX) {
        printf("TEST error: shop: %d wares, room for %d\n", nwares, SHELF_MAX);
        nwares = SHELF_MAX;
    }
}
int shop_bought(void) { return bought; }
void shop_feed(const s32 *v) { values = v; }

static u32 cur(void) { return sel < n ? menu_entry(list[sel])->id : 0; }

/* ---- what is on the list ---- */

/* How many of a ware are left, -1 any number. The flag counts what was sold, in as many bits as that takes (the rows that
 * have a stock leave ten flags to each; ASSUMED: a number over several flags, as DSR's other counters) */
static int bits_of(int stock)
{
    int b = 0;
    while (stock >> b)
        b++;
    return b;
}
static int left_of(const ShopRow *w)
{
    return w->stock < 0 ? -1 : w->flag <= 0 ? w->stock : w->stock - (int)flag_value_get(w->flag, bits_of(w->stock));
}

/* what Frampt gives for it, -1 he does not take it (it is not listed then: live DSR) */
static int feed_value(u32 id)
{
    const int k = item_index(id);
    return values && k >= 0 ? values[1 + ((const u8 *)(values + 1 + values[0]))[k]] : -1;
}

static int attuned(u32 id)
{
    int c = 0;
    for (int k = 0; k < ATTUNE_MAX; k++)
        c += prog.attuned[k] == id;
    return c;
}

/* entry i's tab if it belongs on the screen, -1 not */
static int tab_of(int i)
{
    const u32 id = menu_entry(i)->id;
    const int t = item_tab(id);
    if (what == REST_FEED && feed_value(id) < 0)
        return -1;
    return what == REST_ATTUNE ? t == TAB_SPELL ? tab : -1 : t;
}

static void build(void)
{
    n = 0;
    memset(has, 0, sizeof has);
    const int first = what == REST_SHOP ? SHELF : 0, count = what == REST_SHOP ? nwares : prog.inv_count;
    /* wares are in the order of their rows, but the first of eight or fewer comes last (live DSR: Petrus's 7, the Burg
     * merchant's 34; it is what the C library's sort leaves of equal entries). ASSUMED: sold-out rows count too */
    const int turn = what == REST_SHOP && count <= 8;
    for (int r = 0; r < count; r++) {
        const int k = turn ? (r + 1) % count : r;
        if (what == REST_SHOP) {
            menu_shelf[k] = (InvItem){wares[k].item, 1, 0};
            if (!left_of(&wares[k]))
                continue;
        }
        const int t = tab_of(first + k);
        if (t < 0)
            continue;
        has[t] = 1;
        if (t == tab)
            list[n++] = first + k;
    }
    if (what != REST_SHOP)
        qsort(list, n, sizeof list[0], menu_by_order);
    menu_list_fit(&sel, &top, n, ROWS);
}

int shop_open(int kind)
{
    what = kind;
    sel = top = page = tab = slot = picking = column = 0;
    memset(tab_top, 0, sizeof tab_top);
    build();
    if (kind == REST_SHOP)
        bought = 0;
    if (kind != REST_ATTUNE)  /* on the first tab that holds something (live DSR) */
        while (!has[tab] && tab < TAB_COUNT - 1)
            tab++;
    build();
    if (!n) {
        rest_note(kind == REST_SHOP ? "No items to purchase" : kind == REST_FEED ? "No items to feed" :
                  "No magic to attune");  /* Dialogue_ 30006, 30102, 22003 */
        return 0;
    }
    rest_screen(kind == REST_SHOP ? "S00" : kind == REST_FEED ? "S06" : "C05");
    return 1;
}

/* a shop's next tab that holds something, any of Frampt's; the cursor's row kept (live DSR) */
static void tab_go(int d)
{
    const int row = sel - top;
    int t = tab;
    do {
        const int u = menu_move(t, TAB_COUNT, d);
        if (u == t)
            return;
        t = u;
    } while (what == REST_SHOP && !has[t] && t != tab);
    tab_top[tab] = top, tab = t, top = tab_top[t], sel = top + row;
    if (page >= menu_pages(tab))
        page = menu_pages(tab) - 1;
    build();
}

/* ---- buying ---- */

static const ShopRow *ware(void) { return &wares[list[sel] - SHELF]; }
static int counted(u32 id) { return ITEM_CAT(id) == ITEM_GOODS || item_tab(id) == TAB_AMMO; }  /* asks how many */

static void price_text(int count)
{
    char t[64];
    snprintf(t, sizeof t, "Purchase for %d souls?", (int)ware()->price * count);  /* Dialogue_ 30000, 30001 */
    rest_ask_text(t);
}

static void buy_ask(void)
{
    const ShopRow *w = ware();
    const int many = counted(w->item), room = many ? item_max(w->item) - inv_count(w->item) : 1, left = left_of(w);
    if (prog.souls < w->price)
        rest_say("Insufficient souls");  /* 30002 */
    else if (room <= 0)
        rest_say("Your stock of this\nitem is at maximum");  /* 30003 */
    else if (!many && prog.inv_count == INV_MAX)
        rest_say("Cannot hold additional items");  /* 30007 */
    else {
        int most = w->price > 0 ? prog.souls / w->price : room;
        most = most > room ? room : most;
        most = left >= 0 && most > left ? left : most;
        rest_ask("", many ? most : 0);
        price_text(1);
    }
}

static void buy(int count)
{
    const ShopRow *w = ware();
    count = count ? count : 1;
    if (inv_add(w->item, count) < 0) {
        rest_say("Cannot hold additional items");
        return;
    }
    if (w->stock >= 0 && w->flag > 0)
        flag_value_set(w->flag, bits_of(w->stock), flag_value_get(w->flag, bits_of(w->stock)) + count);
    progress_add_souls(-(int)w->price * count);
    bought = 1;
    save_request();
    build();
}

/* ---- feeding ---- */

static void feed_text(int count)
{
    char t[80];
    snprintf(t, sizeof t, "Specify quantity to feed.\nSouls gained: %d", feed_value(cur()) * count);  /* 30100 */
    rest_ask_text(t);
}

static void feed_ask(void)
{
    if (inv_worn(list[sel])) {
        rest_say("Cannot feed this item");  /* 30101 */
        return;
    }
    const int many = counted(cur());
    rest_ask("Feed this item?", many ? menu_entry(list[sel])->num : 0);  /* 30103 */
    if (many)
        feed_text(1);
}

static void feed(int count)
{
    count = count ? count : 1;
    progress_add_souls(feed_value(cur()) * count);
    inv_take(list[sel], count);
    save_request();
    build();
}

/* ---- Attune Magic ---- */

static int slots(void) { const int k = menu_attunement(); return k < ATTUNE_MAX ? k : ATTUNE_MAX; }

/* it does not fit into the slot under the cursor next to what is in the others. (More can be attuned than there are
 * slots: a ring taken off leaves the spells there, live DSR with the attribute lowered) */
static int no_room(u32 id)
{
    const ItemRow *r = item_row(id);
    int used = r ? r->st[GST_SLOTS] : 0;
    for (int k = 0; k < ATTUNE_MAX; k++) {
        const ItemRow *o = prog.attuned[k] && k != slot ? item_row(prog.attuned[k]) : 0;
        used += o ? o->st[GST_SLOTS] : 0;
    }
    return used > slots();
}

static int attune_grey(u32 id) { return attuned(id) >= inv_count(id) || no_room(id); }

static void attune(void)
{
    const u32 id = cur();
    const ItemRow *r = item_row(id);
    if (!r || attune_grey(id))  /* (Cross does nothing, and says nothing: live DSR) */
        return;
    int k = slot;
    while (k && !prog.attuned[k - 1])  /* no gaps: it goes to the first free one (live DSR) */
        k--;
    prog.attuned[k] = id;
    progress_touch();
    save_request();
    picking = page = 0;
    if (r->st[GST_REQ] > prog.stats[ST_INT] || r->st[GST_REQ + 1] > prog.stats[ST_FAI])
        rest_say("Insufficient stats to use this magic");  /* 22004: attuned all the same */
}

static void attune_input(u16 hit)
{
    if (hit & PAD_TRIANGLE)
        column = (column + 1) % 3;
    if (picking) {
        menu_list_move(&sel, &top, n, ROWS, hit);
        if (hit & PAD_SQUARE)
            page ^= 1;
        if (hit & PAD_CIRCLE)
            picking = page = 0;
        else if (hit & PAD_CROSS)
            attune();
        return;
    }
    if (hit & PAD_LEFT) slot = menu_move(slot, slots(), -1);
    if (hit & PAD_RIGHT) slot = menu_move(slot, slots(), 1);
    if ((hit & PAD_SQUARE) && prog.attuned[slot]) {
        for (int k = slot; k < ATTUNE_MAX; k++)  /* the ones after it move up (live DSR) */
            prog.attuned[k] = k + 1 < ATTUNE_MAX ? prog.attuned[k + 1] : 0;
        progress_touch();
        save_request();
    }
    if (hit & PAD_CIRCLE)
        rest_done();
    else if ((hit & PAD_CROSS) && slots())
        picking = 1;
}

/* ---- input ---- */

void shop_input(u16 hit)
{
    if (what == REST_ATTUNE) {
        attune_input(hit);
        return;
    }
    if (hit & (PAD_LEFT | PAD_RIGHT))
        tab_go(hit & PAD_RIGHT ? 1 : -1);
    if (hit & PAD_SQUARE)
        page = (page + 1) % menu_pages(tab);
    menu_list_move(&sel, &top, n, ROWS, hit);
    if (hit & PAD_CIRCLE)
        rest_done();
    else if ((hit & PAD_CROSS) && n)
        what == REST_SHOP ? buy_ask() : feed_ask();
}

void shop_answer(int count) { what == REST_SHOP ? buy(count) : feed(count); }
void shop_count(int count) { what == REST_SHOP ? price_text(count) : feed_text(count); }

void shop_want(void)
{
    menu_list_want(list, n, top, ROWS);
    if (page && cur())
        item_text(cur());
    for (int k = 0; what == REST_ATTUNE && k < ATTUNE_MAX; k++)
        if (prog.attuned[k])
            item_want(prog.attuned[k]);
}

/* ---- drawing ---- */

static const char *text(int node, const char *tag, void *ctx)
{
    (void)ctx;
    if (rest_is(node, "text_soul"))
        return rest_num("", prog.souls);
    if (rest_is(node, "text_weight"))
        return menu_value("equipWeight", NULL, NULL);
    return what == REST_SHOP ? rest_text(node, tag, "Select item to purchase", "D-pad:Select " HUD_S_CROSS ":Purchase "
                                         HUD_S_CIRCLE ":Close " HUD_S_SQUARE ":Toggle Display") :
                               rest_text(node, tag, "Select item to feed", "D-pad:Select " HUD_S_CROSS ":Feed "
                                         HUD_S_CIRCLE ":Close " HUD_S_SQUARE ":Toggle Display");
}

static int prices(int k, int r)  /* the column on the right; returns whether the row is grey */
{
    const u32 id = menu_entry(list[k])->id;
    const int shop = what == REST_SHOP, v = shop ? (int)wares[list[k] - SHELF].price : feed_value(id);
    const int no = shop && prog.souls < v;
    char nm[12];
    snprintf(nm, sizeof nm, "button%d_0", r);
    const int c = drb_child(drb_child(drb_find(-1, shop ? "S00" : "S06"), "shop_data_list"), nm);
    drb_text(drb_child(c, "text_param_price"), 0, 0, rest_num(no ? HUD_S_RED : "", v), 0x80);
    if (shop)
        drb_text(drb_child(c, "text_param_item"), 0, 0, rest_num("", inv_count(id)), 0x80);
    return no || (!shop && inv_worn(list[k]));
}

static void draw_trade(void)
{
    const int root = drb_find(-1, what == REST_SHOP ? "S00" : "S06"), shop = drb_child(root, "shop_data_list");
    const int lst = drb_child(root, what == REST_SHOP ? "I02-02" : "I01_03");
    char nm[12];
    unsigned dark = 0;
    for (int r = 0; r < ROWS; r++) {
        snprintf(nm, sizeof nm, "button%d_0", r);
        const int b = drb_child(shop, nm);
        menu_show(b, "text_repair", 0), menu_show(b, what == REST_SHOP ? "text_sell" : "text_price", 0);
        menu_show(b, "text_item", what == REST_SHOP);
    }
    menu_show(shop, "scrollbar", 0);
    for (int t = 0; what == REST_SHOP && t < TAB_COUNT; t++)
        dark |= !has[t] << t;
    menu_tabs_draw(lst, "tab_select", TAB_COUNT, tab, dark);
    menu_list_draw(&(MenuList){.root = root, .panel = lst, .items = list, .n = n, .sel = sel, .top = top, .rows = ROWS,
                               .page = menu_page_of(tab, page), .with = what == REST_SHOP ? 0 : BTN_COUNT | BTN_SEAL,
                               .text = text, .row = prices});
}

static const char *spell_text(int node, const char *tag, void *ctx)
{
    (void)ctx;
    static char out[16];
    const char *s = drb_node(node) ? itempage_text(drb_node(node)->hash) : NULL;
    const int need_int = rest_is(node, "text_param_proper_magic");
    if (s && (need_int || rest_is(node, "text_param_proper_faith"))) {
        snprintf(out, sizeof out, "%s%s", atoi(s) > prog.stats[need_int ? ST_INT : ST_FAI] ? HUD_S_RED : "", s);
        return out;
    }
    return s ? s : rest_text(node, tag, picking ? "Select magic to attune" : "Select slots to attune magic",  /* 22011, 22010 */
                             picking ? "D-pad:Select " HUD_S_CROSS ":Enter " HUD_S_CIRCLE ":Close " HUD_S_SQUARE
                                       ":Toggle Display " HUD_S_TRIANGLE ":Toggle Status" :
                                       "D-pad:Select " HUD_S_CROSS ":Enter " HUD_S_CIRCLE ":Close " HUD_S_SQUARE
                                       ":Remove " HUD_S_TRIANGLE ":Toggle Status");
}

/* what the spell under the cursor gives in all */
static const char *uses(void)
{
    const u32 id = picking ? cur() : prog.attuned[slot];
    const ItemRow *r = id ? item_row(id) : 0;
    if (r && picking && !attuned(id) && no_room(id))
        return "0";
    return r ? rest_num("", r->st[GST_USES] * (picking || attuned(id) < 1 ? 1 : attuned(id))) : NULL;
}

/* A row's own grey-out (on), or keep that and its blackout off the screen. (Its icon has a "grayout" too) */
static void shade(int row, int on)
{
    for (int k = row + 1; k < drb_node(row)->end; k++)
        if (drb_node(k)->type == DRB_RECT && (rest_is(k, "grayout") || rest_is(k, "blackout"))) {
            if (!on)
                drb_show(k, 0);
            else if (rest_is(k, "grayout"))
                drb_draw(k, 0, 0, 0x80, NULL, 0);
        }
}

static void draw_attune(void)
{
    static const char *const columns[3] = {"R02-03", "R02-04", "R02-00"};
    const int root = drb_find(-1, "C05"), body = drb_child(root, "C05-00"), bar = drb_child(body, "slot_data");
    const int rows = drb_child(body, "data_list"), pn = drb_child(body, "data_simple_magic"), count = slots();
    char nm[24];
    for (int k = 0; k < 3; k++)
        menu_show(root, columns[k], k == column);
    menu_slot_rings(drb_child(root, "R02-00"), count);
    for (int k = 0; k < 16; k++) {
        snprintf(nm, sizeof nm, "slot_frame%d", k), menu_show(bar, nm, k < count);
        snprintf(nm, sizeof nm, "button%d_0", k), menu_show(bar, nm, 0);
        snprintf(nm, sizeof nm, "cursor04_%d", k), menu_show(bar, nm, 0);
    }
    for (int r = 0; r < ROWS; r++)
        snprintf(nm, sizeof nm, "list%d", r), menu_show(rows, nm, 0);
    drb_show(pn, 0);
    snprintf(nm, sizeof nm, "cursor%d_0", slot);
    drb_place(drb_child(bar, "cursor"), count ? drb_child(bar, nm) : -1);
    snprintf(nm, sizeof nm, "list_cursor%d_0", sel - top);
    drb_place(drb_child(body, "list_cursor"), picking && !page ? drb_child(body, nm) : -1);
    itempage_item(0, 0, 0);
    const int sb = menu_scroll_hide(rows);
    drb_draw(root, 0, 0, 0x80, spell_text, 0);
    menu_scroll_draw(sb, top, ROWS, n, 0x80);
    const char *u = uses();
    if (u)
        drb_text(drb_child(bar, "text_slot_param"), 0, 0, u, 0x80);
    if (column == 2)
        menu_slot_spells(drb_child(root, "R02-00"));
    for (int k = 0; k < ATTUNE_MAX; k++)
        if (prog.attuned[k]) {
            snprintf(nm, sizeof nm, "button%d_0", k);
            drb_draw(drb_child(drb_child(bar, nm), "icon_plate_0"), 0, 0, 0x80, NULL, 0);
            menu_icon_at(prog.attuned[k], drb_child(drb_child(bar, nm), "icon"));
        }
    for (int r = 0; r < ROWS && top + r < n; r++) {
        snprintf(nm, sizeof nm, "list%d", r);
        const int row = drb_child(rows, nm), b = drb_child(row, "icon"), i = list[top + r];
        const u32 id = menu_entry(i)->id;
        const int grey = attune_grey(id);
        menu_item_button(b, i, BTN_COUNT);
        if (grey)
            drb_draw(drb_child(b, "grayout"), 0, 0, 0x80, NULL, 0);
        if (page)
            continue;
        drb_show(b, 0), shade(row, 0);
        itempage_item(id, 0, PAGE_LIST);
        drb_draw(row, 0, 0, 0x80, spell_text, 0);
        if (grey)
            shade(row, 1);
    }
    if (page && n)
        menu_page_draw(body, list[sel], PAGE_STATS, NULL);
}

void shop_draw(void) { what == REST_ATTUNE ? draw_attune() : draw_trade(); }

/* ---- tests ---- */

int shop_test_find(u32 id)
{
    for (int k = 0; k < n; k++)
        if (menu_entry(list[k])->id == id)
            return sel = k, top = k < ROWS ? 0 : k - ROWS + 1, 1;
    return 0;
}

int shop_test_row(void) { return what == REST_ATTUNE && !picking ? 100 + slot : sel; }

/* held, price of the row under the cursor; tab; slotN: the row of what is attuned there; or a text of the screen */
const char *shop_test_text(const char *name)
{
    int k;
    if (!strcmp(name, "held"))
        return rest_num("", inv_count(cur()));
    if (!strcmp(name, "price") && n)
        return rest_num("", what == REST_SHOP ? (int)ware()->price : feed_value(cur()));
    if (!strcmp(name, "tab"))
        return rest_num("", tab);
    if (!strcmp(name, "item"))
        return rest_num("", ITEM_ROW(cur()));
    if (!strcmp(name, "uses"))
        return uses();
    if (sscanf(name, "slot%d", &k) == 1 && k >= 0 && k < ATTUNE_MAX)
        return rest_num("", ITEM_ROW(prog.attuned[k]));
    return what == REST_ATTUNE ? spell_text(-1, name, 0) : text(-1, name, 0);
}
