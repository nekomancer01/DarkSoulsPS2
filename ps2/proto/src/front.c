/* The title, the saved games and character creation (front.h) on menu.drb's T00, T01, T02 and T03. LIVE = measured in DSR
 * offline, 2026-12-30 (notes/MENUS.md, The title). */
#include <libpad.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "front.h"
#include "bonfire.h"
#include "chrstat.h"
#include "drb.h"
#include "flags.h"
#include "hud.h"
#include "itempage.h"
#include "loading.h"
#include "menu_i.h"
#include "model.h"
#include "portrait.h"
#include "progress.h"
#include "progress_data.h"
#include "save.h"
#include "testscript.h"
#include "weapres.h"

enum { F_OFF, F_PRESS, F_OFFLINE, F_LIST,            /* T00 */
       F_DATA, F_DELETE,                             /* T01 */
       F_PAGE, F_MAKE, F_CHOICE, F_SEX, F_NAME, F_KEYS, F_ACCEPT, F_CANCEL,  /* T02 */
       F_FACE, F_PARTS, F_SLIDERS };                 /* T03 */
static const char *const MODES[] = {"off", "press", "offline", "list", "data", "delete", "page", "make", "choice", "sex",
                                    "name", "keys", "accept", "cancel", "face", "parts", "sliders"};
static const char *const SCREEN[] = {"", "T00", "T00", "T00", "T01", "T01", "T02", "T02", "T02", "T02", "T02", "T02",
                                     "T02", "T02", "T03", "T03", "T03"};
static int mode, box;     /* box: its cursor, 0 OK, 1 CANCEL */
static int by_test;       /* a script opened it */
static float since;       /* the title came up */
static Player *pl;
static float turn;        /* the figure's, by the right stick */

/* ---- the title's list ---- */
enum { L_CONTINUE, L_LOAD, L_NEW, L_SYSTEM, L_LOGIN, L_QUIT };
static const char *const ROW[] = {"Continue", "Load Game", "New Game", "System", "Log In", "Quit Game"};
static int row[6], rows, sel, win;  /* win: the first of the three rows that show bright, when not all fit */

/* ---- the saved games ---- */
#define DATA_ROWS 4
static SaveInfo info[SAVE_GAMES];
static int data_sel, data_top;
/* The game whose world stands behind the title as it was left, -1 none: entering it needs no loading. NOT_SAVED: one that
 * is in no file as it stands. Its character waits in behind while another is shown or made in prog */
#define NOT_SAVED SAVE_GAMES
static int kept = -1;
static Progress behind;

static int last_game(void)  /* the one played last, -1 none */
{
    int k = -1;
    for (int i = 0; i < SAVE_GAMES; i++)
        if (info[i].used > 0 && (k < 0 || info[i].seq > info[k].seq))
            k = i;
    return k;
}

static void read_game_info(int k)  /* (a game that was there and does not answer now stays in the list) */
{
    SaveInfo now;
    save_info(k, &now);
    if (now.used >= 0 || info[k].used <= 0)
        info[k] = now;
    if (k == kept && now.used > 0 && !now.damaged && (now.seq != save_kept() || strcmp(now.name, behind.name)))
        kept = -1;  /* another card's game has that place: it is not the one in memory, which is on the card it was saved to */
}

static void read_info(void)
{
    for (int k = 0; k < SAVE_GAMES; k++)
        read_game_info(k);
}

/* before game k is entered or deleted: 0 when the card was changed and it is not the one the list shows, which is made
 * anew then. One that does not answer may be the one */
static int same_game(int k)
{
    const int in_memory = k == kept;
    const u32 seq = info[k].seq;
    read_game_info(k);
    if (in_memory ? kept == k : info[k].used > 0 && info[k].seq == seq)
        return 1;
    read_info();
    return 0;
}

/* the first one not used, SAVE_GAMES none. The files are read again: what the title found when it came up may be a card
 * that was out, and a game made then would be written over one that is on it */
static int free_game(void)
{
    int k = 0;
    read_info();
    while (k < SAVE_GAMES && info[k].used)
        k++;
    return k;
}

static void list_build(void)
{
    const int any = last_game() >= 0;
    rows = sel = win = 0;
    if (any || kept >= 0)
        row[rows++] = L_CONTINUE;
    if (any)
        row[rows++] = L_LOAD;
    for (int k = L_NEW; k <= L_QUIT; k++)
        row[rows++] = k;
}

/* ---- creation ---- */
/* the fields by T02-02's cursor numbers */
enum { C_NAME, C_SEX, C_CLASS, C_GIFT, C_PHYSIQUE, C_FACE, C_HAIR, C_COLOR, C_CUSTOM, C_ACCEPT, C_N };
#define LK(field) ((field) - C_SEX + LK_SEX)
static int field, pick, was;  /* pick: the row of its list; was: what it held before */
static char typed[CHR_NAME + 1];
static int key_x, key_y;
static int face_sel, face_edited;
static int part_sel, face_page, slider_sel;  /* the pages of sliders: the part, its page (face_pages), the row: 0 the page's */

/* T03-00's sliders: like the face type, by how much, age, femininity, features, of FACE_MAX steps. Where they stand on an
 * unedited face: the Commoner's (LIVE; ASSUMED for the other types, TECH_DEBT menu-5) */
#define FACE_MAX 50
static const u8 FACE_START[4] = {0, 10, 4, 24};

static void face_reset(void)
{
    u8 *f = prog.face;
    memset(f, 0, sizeof prog.face);
    memcpy(f, FACE_START, sizeof FACE_START);
    f += sizeof FACE_START;
    for (int p = 0; p < FACE_PAGES; p++)
        for (int k = 0; k < face_pages[p].n && f < prog.face + FACE_N; k++)
            *f++ = face_pages[p].rows[k].start;
    face_edited = 0;
}

static u8 *slider_of(int page, int k)  /* the page's row k in prog.face */
{
    int at = sizeof FACE_START + k;
    while (page-- > 0)
        at += face_pages[page].n;
    return &prog.face[at < FACE_N ? at : FACE_N - 1];
}

/* the first page of part k (its pages follow one another), -1 past the last */
static int part_page(int k)
{
    int p = 0;
    for (; k > 0 && p < FACE_PAGES; k--)
        do
            p++;
        while (p < FACE_PAGES && !strcmp(face_pages[p].part, face_pages[p - 1].part));
    return p < FACE_PAGES ? p : -1;
}

static int look_rows(int k) { return look_lists[look_list(prog.look, k)].n; }

/* the character as chosen so far: until a class is, the Warrior's values show (LIVE) */
static void make(void)
{
    char name[sizeof prog.name];
    u8 look[LK_N], face[sizeof prog.face];
    memcpy(name, prog.name, sizeof name), memcpy(look, prog.look, sizeof look), memcpy(face, prog.face, sizeof face);
    progress_new_game(look[LK_CLASS] ? look[LK_CLASS] - 1 : 0, look[LK_GIFT] ? look[LK_GIFT] - 1 : 0);
    memcpy(prog.name, name, sizeof name), memcpy(prog.look, look, sizeof look), memcpy(prog.face, face, sizeof face);
}

static int complete(void)
{
    int n = prog.name[0] != 0;
    for (int k = 0; k < LK_N; k++)
        n += prog.look[k] != 0;
    return n == 1 + LK_N;
}

/* ---- on and off ---- */
static void go(int m)
{
    mode = m;
    if (strcmp(drb_screen(), SCREEN[m]))
        drb_open(SCREEN[m]);
}

static void title(void) { list_build(), go(F_LIST); }

void front_open(int saved)
{
    kept = save_off() || !saved ? pl ? NOT_SAVED : -1 : save_kept() ? save_game() : -1;  /* (pl: not at boot) */
    behind = prog;
    memset(info, 0, sizeof info);
    read_info();
    by_test = test_active(), since = 0;
    go(F_PRESS);
}

int front_on(void) { return mode != F_OFF; }

/* from a character's pages: the world's own again */
static void put_back(void)
{
    if (mode < F_PAGE)
        return;
    prog = behind;
    chrstat_boot();
}

static void leave(void)
{
    mode = F_OFF;
    model_helmet(1);
    drb_close();
}

/* into game k; fresh: the one just made */
static void enter(int k, int fresh)
{
    if (!fresh && k != NOT_SAVED && !same_game(k)) {
        if (mode == F_LIST)
            title();
        return;
    }
    const int load = !fresh && k != kept;
    if (load && !save_enter(k)) {  /* (it was there when the list was made: the card was pulled) */
        printf("front: game %d did not load\n", k);
        read_game_info(k);
        if (mode == F_LIST)
            title();
        return;
    }
    leave();
    loading_hold();
    if (fresh)
        save_use(k), flags_init(), save_request();
    if (fresh || load)
        game_enter(pl, fresh);
}

/* ---- input ---- */
static void list_input(u16 hit)
{
    if ((hit & PAD_UP) && sel > 0)  /* (no wrap: LIVE) */
        sel--;
    if ((hit & PAD_DOWN) && sel < rows - 1)
        sel++;
    win = sel < win ? sel : sel > win + 2 ? sel - 2 : win;
    if (!(hit & PAD_CROSS))
        return;
    switch (row[sel]) {
    case L_CONTINUE: enter(kept >= 0 ? kept : last_game(), 0);  /* (kept: the last one played) */ break;
    case L_LOAD:
        data_sel = last_game(), data_top = data_sel < DATA_ROWS ? 0 : data_sel - DATA_ROWS + 1;
        go(F_DATA);
        break;
    case L_NEW:
        if (free_game() == SAVE_GAMES) {  /* ASSUMED: all ten taken, or no card, nothing happens (TECH_DEBT menu-5) */
            list_build();  /* (what was just read may have brought Continue and Load Game) */
            while (row[sel] != L_NEW)
                sel++;
            win = sel > 2 ? sel - 2 : 0;
            break;
        }
        prog.name[0] = 0, memset(prog.look, 0, sizeof prog.look);
        face_reset();
        field = C_NAME, turn = 0;
        make();
        go(F_MAKE);
        break;
    }  /* System, Log In and Quit Game lead nowhere here (TECH_DEBT menu-12) */
}

static void data_input(u16 hit)
{
    if (hit & PAD_CIRCLE) {
        title();
        return;
    }
    menu_row_move(&data_sel, &data_top, SAVE_GAMES, DATA_ROWS, hit);
    if (info[data_sel].used <= 0)
        return;
    if (hit & PAD_CROSS)
        enter(data_sel, 0);
    else if (hit & PAD_SQUARE)
        box = 1, go(F_DELETE);
    else if ((hit & PAD_TRIANGLE) && save_look(data_sel))
        turn = 0, go(F_PAGE);
}

/* 1 OK, -1 CANCEL, 0 not yet */
static int box_input(u16 hit)
{
    if (hit & (PAD_LEFT | PAD_RIGHT))
        box ^= 1;
    return hit & PAD_CIRCLE ? -1 : hit & PAD_CROSS ? box ? -1 : 1 : 0;
}

static void delete_input(u16 hit)
{
    const int r = box_input(hit);
    if (r > 0 && same_game(data_sel)) {
        save_delete(data_sel);
        read_game_info(data_sel);
        kept = data_sel == kept && !info[data_sel].used ? -1 : kept;
    }
    if (r)
        mode = F_DATA;
}

/* the field next to it (LIVE) */
static int field_move(int f, u16 hit)
{
    static const s8 up[C_N] = {C_PHYSIQUE, C_NAME, C_SEX, C_CLASS, C_GIFT, C_ACCEPT, C_FACE, C_HAIR, C_COLOR, C_COLOR},
                    down[C_N] = {C_SEX, C_CLASS, C_GIFT, C_PHYSIQUE, C_NAME, C_HAIR, C_COLOR, C_ACCEPT, C_FACE, C_FACE},
                    left[C_N] = {C_FACE, C_HAIR, C_COLOR, C_CUSTOM, C_CUSTOM, C_NAME, C_SEX, C_CLASS, C_ACCEPT, C_PHYSIQUE},
                    right[C_N] = {C_FACE, C_HAIR, C_COLOR, C_ACCEPT, C_ACCEPT, C_NAME, C_SEX, C_CLASS, C_PHYSIQUE, C_CUSTOM};
    return hit & PAD_UP ? up[f] : hit & PAD_DOWN ? down[f] : hit & PAD_LEFT ? left[f] : hit & PAD_RIGHT ? right[f] : f;
}

static void next_field(void) { mode = F_MAKE, field = field == C_COLOR ? C_ACCEPT : field + 1; }

static void make_input(u16 hit)
{
    field = field_move(field, hit);
    if (hit & PAD_CIRCLE)
        mode = F_CANCEL, box = 1;
    else if (!(hit & PAD_CROSS))
        return;
    else if (field == C_NAME)
        mode = F_NAME;
    else if (field == C_CUSTOM) {
        static const u8 set[] = {LK_SEX, LK_FACE, LK_HAIR, LK_COLOR};
        for (unsigned k = 0; k < sizeof set; k++)  /* what it shows counts as chosen from here on (LIVE) */
            prog.look[set[k]] += !prog.look[set[k]];
        face_sel = 0, go(F_FACE);
    }
    else if (field == C_ACCEPT)
        mode = complete() ? F_ACCEPT : F_MAKE, box = 1;
    else
        mode = F_CHOICE, was = prog.look[LK(field)], pick = was ? was - 1 : 0;
}

static void choose(int v)
{
    prog.look[LK(field)] = v;
    if (field == C_CLASS || field == C_GIFT)
        make();
}

static void choice_input(u16 hit)
{
    pick = menu_move(pick, look_rows(LK(field)), (hit & PAD_DOWN) != 0 ? 1 : hit & PAD_UP ? -1 : 0);
    choose(hit & PAD_CIRCLE ? was : 1 + pick);  /* (shown at once, put back when left: LIVE) */
    if (hit & PAD_CIRCLE)
        mode = F_MAKE;
    else if ((hit & PAD_CROSS) && field == C_SEX && face_edited && was != 1 + pick)
        mode = F_SEX, box = 1;
    else if (hit & PAD_CROSS)
        next_field();
}

/* ---- the name: DSR takes the PC's keyboard, so the letters are laid out on the lists' scroll (TECH_DEBT menu-5) ---- */
#define KEY_COLS 10
static const char KEYS[][KEY_COLS + 1] = {"abcdefghij", "klmnopqrst", "uvwxyz.,-'", "ABCDEFGHIJ", "KLMNOPQRST",
                                          "UVWXYZ!?&:", "0123456789"};
#define KEY_ROWS (int)(sizeof KEYS / sizeof KEYS[0])  /* and one more: */
enum { K_SPACE, K_DELETE, K_OK, K_N };
static const char *const KEY_WORD[] = {"Space", "Delete", "OK"};

static void keys_input(u16 hit)
{
    const int cols = key_y < KEY_ROWS ? KEY_COLS : K_N, n = strlen(typed);
    if (hit & PAD_CIRCLE) {
        mode = F_MAKE;
        return;
    }
    key_x = menu_move(key_x, cols, hit & PAD_RIGHT ? 1 : hit & PAD_LEFT ? -1 : 0);
    if (hit & (PAD_UP | PAD_DOWN)) {
        const int at = key_y;
        key_y = menu_move(key_y, KEY_ROWS + 1, hit & PAD_DOWN ? 1 : -1);
        if (at < KEY_ROWS && key_y == KEY_ROWS)
            key_x = key_x * K_N / KEY_COLS;
        else if (at == KEY_ROWS && key_y < KEY_ROWS)
            key_x = key_x * KEY_COLS / K_N + 1;
    }
    const int word = key_y == KEY_ROWS ? key_x : -1;
    if ((hit & PAD_START) || (hit & PAD_CROSS && word == K_OK)) {
        snprintf(prog.name, sizeof prog.name, "%s", typed);
        if (typed[strspn(typed, " ")])
            next_field();
        else
            prog.name[0] = 0, mode = F_MAKE;
    } else if ((hit & PAD_SQUARE) || (hit & PAD_CROSS && word == K_DELETE)) {
        typed[n ? n - 1 : 0] = 0;
    } else if ((hit & PAD_CROSS) && n < CHR_NAME) {
        typed[n] = word == K_SPACE ? ' ' : KEYS[key_y][key_x], typed[n + 1] = 0;
    }
}

/* ---- Customize: T03-00 ---- */
enum { A_TYPE, A_RANDOM, A_SIMILAR, A_AGE, A_SEX, A_FEATURES, A_HAIR, A_COLOR, A_DEFAULTS, A_PARTS };

static int slide(int v, int d) { return v + d < 0 ? 0 : v + d > FACE_MAX ? FACE_MAX : v + d; }

static void face_input(u16 hit)
{
    const int d = hit & PAD_RIGHT ? 1 : hit & PAD_LEFT ? -1 : 0;
    if (hit & PAD_CIRCLE) {
        field = C_CUSTOM, go(F_MAKE);
        return;
    }
    if (hit & (PAD_UP | PAD_DOWN))
        face_sel = menu_move(face_sel, A_PARTS + 1, hit & PAD_DOWN ? 1 : -1);
    switch (face_sel) {
    case A_TYPE: case A_HAIR: case A_COLOR: {
        const int k = face_sel == A_TYPE ? LK_FACE : face_sel == A_HAIR ? LK_HAIR : LK_COLOR, n = look_rows(k);
        if (d)
            prog.look[k] = 1 + (prog.look[k] - 1 + n + d) % n;
        break;
    }
    case A_RANDOM: case A_SIMILAR:
        if (face_sel == A_SIMILAR && d)
            prog.face[0] = slide(prog.face[0], d);
        if (hit & PAD_CROSS) {
            for (int k = 1; k < 4; k++) {
                const int r = face_sel == A_RANDOM ? FACE_MAX : prog.face[0];
                prog.face[k] = slide(face_sel == A_RANDOM ? 0 : prog.face[k] - r / 2, rand() % (r + 1));
            }
            face_edited = 1;
        }
        break;
    case A_AGE: case A_SEX: case A_FEATURES:
        if (d)
            prog.face[face_sel - A_AGE + 1] = slide(prog.face[face_sel - A_AGE + 1], d), face_edited = 1;
        break;
    case A_DEFAULTS:
        if (hit & PAD_CROSS)
            face_reset();
        /* fall through */
    default:
        if (face_sel == A_PARTS && (hit & PAD_CROSS))
            mode = F_PARTS, part_sel = 0;
        if (d)
            face_sel ^= A_DEFAULTS ^ A_PARTS;
    }
}

/* T03-02: the parts of the face; T03-03: a part's pages, each up to seven sliders */
static void parts_input(u16 hit)
{
    int n = 0;
    while (part_page(n) >= 0)
        n++;
    if (hit & (PAD_UP | PAD_DOWN))
        part_sel = menu_move(part_sel, n, hit & PAD_DOWN ? 1 : -1);
    if (hit & PAD_CIRCLE)
        mode = F_FACE;
    else if (hit & PAD_CROSS)
        mode = F_SLIDERS, face_page = part_page(part_sel), slider_sel = 0;
}

static void sliders_input(u16 hit)
{
    const int d = hit & PAD_RIGHT ? 1 : hit & PAD_LEFT ? -1 : 0, first = part_page(part_sel), next = part_page(part_sel + 1),
              n = (next < 0 ? FACE_PAGES : next) - first;
    if (hit & (PAD_UP | PAD_DOWN))
        slider_sel = menu_move(slider_sel, 1 + face_pages[face_page].n, hit & PAD_DOWN ? 1 : -1);
    if (d && !slider_sel)
        face_page = first + (face_page - first + n + d) % n;  /* (round the end: LIVE) */
    else if (d) {
        u8 *v = slider_of(face_page, slider_sel - 1);
        *v = slide(*v, d), face_edited = 1;
    }
    if (hit & PAD_CIRCLE)
        mode = F_PARTS;
}

int front_update(unsigned short pressed, unsigned short held, const Input *in, float dt, Player *p)
{
    pl = p;
    if (mode != F_OFF && test_active() && !by_test)
        put_back(), leave();
    if (mode == F_OFF)
        return 0;
    ui_set_pos((const float[3]){pl->pos.x, pl->pos.y, pl->pos.z});
    since += dt;
    turn += in->cx * 3 * dt;  /* ASSUMED: rad/s */
    const u16 hit = menu_repeat(pressed, held, 0, dt);
    const int st = drb_step();
    if (st < 0) {  /* no title in menu.pak (logged): the game itself */
        put_back(), leave();
        return 0;
    }
    if (mode >= F_PAGE) {  /* the figure holds what the character does */
        chrstat_recalc();
        weapres_update(pl);
    }
    if (!st)
        return 1;
    int r, k;
    switch (mode) {
    case F_PRESS: if (pressed) mode = F_OFFLINE; break;
    case F_OFFLINE: if (hit & (PAD_CROSS | PAD_CIRCLE)) title(); break;
    case F_LIST: list_input(hit); break;
    case F_DATA: data_input(hit); break;
    case F_DELETE: delete_input(hit); break;
    case F_PAGE: if (hit & (PAD_TRIANGLE | PAD_CIRCLE)) put_back(), go(F_DATA); break;
    case F_MAKE: make_input(hit); break;
    case F_CHOICE: choice_input(hit); break;
    case F_SEX:
        if ((r = box_input(hit)) > 0) face_reset(), next_field();  /* (the other sex's faces are other ones) */
        else if (r) choose(was), mode = F_MAKE;
        break;
    case F_NAME:
        if (hit & (PAD_CROSS | PAD_CIRCLE))
            mode = F_KEYS, key_x = key_y = 0, snprintf(typed, sizeof typed, "%s", prog.name);
        break;
    case F_KEYS: keys_input(hit); break;
    case F_ACCEPT:
        r = box_input(hit);
        if (r > 0 && (k = free_game()) < SAVE_GAMES) enter(k, 1);
        else if (r) mode = F_MAKE;  /* (OK too: the card is out. ASSUMED) */
        break;
    case F_CANCEL:
        if ((r = box_input(hit)) > 0) put_back(), title();
        else if (r) mode = F_MAKE;
        break;
    case F_FACE: face_input(hit); break;
    case F_PARTS: parts_input(hit); break;
    case F_SLIDERS: sliders_input(hit); break;
    }
    return 1;
}

/* ---- drawing ---- */
static int in_node(int n, int parent) { return parent >= 0 && n > parent && n < drb_node(parent)->end; }

static const char *title_text(int node, const char *tag, void *ctx)
{
    static u32 h[4], hb[5];
    static const char *const of[4] = {"Offline", "App ver. 1.03.1", "Regulation ver. 1.04", NULL};
    char nm[16];
    (void)ctx;
    if (tag)
        return !strcmp(tag, "sysmsg@101000") ? "PRESS ANY BUTTON" : NULL;
    for (int k = 0; k < 5 && !hb[4]; k++)
        snprintf(nm, sizeof nm, "button%d_0", 3 + k), hb[k] = drb_hash(nm);
    if (!h[0])
        h[0] = drb_hash("info_online"), h[1] = drb_hash("info_versionApp"), h[2] = drb_hash("info_versionReg"),
        h[3] = drb_hash("bk__text_copyright1");
    const u32 is = drb_node(node)->hash;
    if (is == h[3])  /* Menu_others_ 401001 */
        return "Dark Souls(TM): Remastered & (C)2012 BANDAI NAMCO Entertainment Inc. / (C)2011-2018 FromSoftware, Inc.";
    for (int k = 0; k < 3 && mode == F_LIST; k++)
        if (is == h[k])
            return of[k];
    for (int k = 0; k < 5 && mode == F_LIST; k++) {
        const int i = rows <= 5 ? k : win + k - 1;
        if (is == hb[k] && i >= 0 && i < rows)
            return ROW[row[i]];
    }
    return NULL;
}

/* The logo comes up over LOGO_IN s, then the word under it (LIVE) */
#define LOGO_IN 4.75f
#define WORD_IN 1.25f
static int come_in(float t, float len) { return t <= 0 ? 0 : t >= len ? 0x80 : (int)(0x80 * t / len); }

static void draw_title(void)
{
    const int root = drb_find(-1, "T00/T00-00"), logo = drb_find(root, "Title03");
    const int many = mode == F_LIST && rows > 5, up = many && win > 0, down = many && win + 3 < rows;
    char nm[16];
    drb_show(logo, 0);
    menu_show(root, "text_press_start_button", mode == F_PRESS);
    menu_show(root, "bk__text_copyright1", 1);
    menu_show(root, "arrow_up", up), menu_show(root, "hide_top", up);
    menu_show(root, "arrow_down", down), menu_show(root, "hide_bottom", down);
    snprintf(nm, sizeof nm, "cursor%d_0", rows <= 5 ? sel : sel - win + 1);
    drb_place(drb_find(root, "cursor"), mode == F_LIST ? drb_child(root, nm) : -1);
    drb_draw(root, 0, 0, 0x80, title_text, 0);
    drb_draw(drb_child(logo, "title02"), 0, 0, come_in(since, LOGO_IN), NULL, 0);
    drb_draw(drb_child(logo, "title1"), 0, 0, come_in(since - LOGO_IN, WORD_IN), NULL, 0);
    if (mode == F_OFFLINE)
        menu_box("Game will start in offline mode.", 0, -1);
}

static const char *data_text(int node, const char *tag, void *ctx)
{
    static char b[8];
    static u32 h[8];
    static const char *const NM[8] = {"text_param_player", "text_param_level", "text_param_block", "text_param_time",
                                      "text_param_minute", "text_param_second", "text_colon0", "text_colon1"};
    (void)ctx;
    if (tag)
        return !strcmp(tag, "lineHelp") ? "Select data to load" : !strcmp(tag, "keyGuide") ?
            "D-pad:Select " HUD_S_CROSS ":Enter " HUD_S_CIRCLE ":Back " HUD_S_TRIANGLE ":Toggle Display " HUD_S_SQUARE
            ":Delete" : NULL;
    for (int k = 0; k < 8 && !h[7]; k++)
        h[k] = drb_hash(NM[k]);
    const int root = drb_find(-1, "T01/T01-00");
    for (int r = 0; r < DATA_ROWS; r++) {
        char nm[12];
        snprintf(nm, sizeof nm, "button%d_0", r);
        if (!in_node(node, drb_child(root, nm)))
            continue;
        const SaveInfo *s = &info[data_top + r];
        const u32 is = drb_node(node)->hash;
        int k = 0;
        while (k < 8 && h[k] != is)
            k++;
        switch (k) {
        case 0: return s->name;
        case 1: snprintf(b, sizeof b, "%d", s->level); return b;
        case 2: return place_name(s->place);
        case 3: snprintf(b, sizeof b, "%u", (unsigned)(s->play_time / 3600)); return b;
        case 4: snprintf(b, sizeof b, "%02u", (unsigned)(s->play_time / 60 % 60)); return b;
        case 5: snprintf(b, sizeof b, "%02u", (unsigned)(s->play_time % 60)); return b;
        case 6: case 7: return ":";
        }
    }
    return NULL;
}

static void draw_data(void)
{
    const int root = drb_find(-1, "T01"), list = drb_find(root, "T01-00");
    char nm[24];
    for (int r = 0; r < DATA_ROWS; r++) {
        snprintf(nm, sizeof nm, "button%d_0", r);
        drb_show(drb_child(list, nm), info[data_top + r].used > 0);
        snprintf(nm, sizeof nm, "SYSTEX_MENU_PROF0%d", r);  /* the characters' pictures (TECH_DEBT menu-5) */
        drb_show(drb_child(list, nm), 0);
    }
    menu_show(root, "T02-00", 0), menu_show(root, "T02-02", 0);
    snprintf(nm, sizeof nm, "cursor%d_0", data_sel - data_top);
    drb_place(drb_find(list, "cursor"), drb_child(list, nm));
    const int sb = menu_scroll_hide(list);
    drb_draw(root, 0, 0, 0x80, data_text, 0);
    menu_scroll_draw(sb, data_top, DATA_ROWS, SAVE_GAMES, 0x80);
    if (mode == F_DELETE)
        menu_box("This will delete selected save data.\nIs this OK?", 0, box);
}

static const char *help_line(void)
{
    /* Single_line_help_ 42100 .. 42109, 43001 .. 43013 */
    static const char *const MAKE[C_N] = {"Enter name", "Select sex", "Select class", "Select gift", "Select physique",
                                          "Select face", "Select hair", "Select hair and eye color", "Customize face",
                                          "Confirm character"},
                      *const FACE[] = {"Select general type", "Generate random face based on general type",
                                       "Generate random face similar to general type", "Adjust age",
                                       "Adjust femininity/masculinity", "Adjust features", "Select a hairstyle",
                                       "Select hair and eye color", "Restore edited face to default settings",
                                       "Customize face further"};
    return mode == F_SLIDERS ? slider_sel ? "Adjust values" : "Select item to configure" :
           mode == F_PARTS ? face_pages[part_page(part_sel)].help : mode == F_FACE ? FACE[face_sel] : mode == F_DATA || mode == F_DELETE || mode == F_PAGE ? "Select data to load" :
           mode >= F_MAKE ? MAKE[field] : "";
}

static const char *key_guide(void)
{
    /* Key_guide_ 42100 .. 42110, 43001 .. 43013 */
    if (mode == F_KEYS)
        return "D-pad:Select " HUD_S_CROSS ":Enter " HUD_S_SQUARE ":Delete START:Confirm " HUD_S_CIRCLE ":Cancel";
    if (mode == F_PARTS)
        return "Up/Down:Select " HUD_S_CROSS ":Enter " HUD_S_CIRCLE ":Back R stick:Rotate Face";
    if (mode == F_SLIDERS && !slider_sel)
        return "Left/Right:Change Categories " HUD_S_CIRCLE ":Back R stick:Rotate Face";
    if (mode == F_FACE || mode == F_SLIDERS)
        switch (mode == F_SLIDERS ? A_AGE : face_sel) {
        case A_TYPE: case A_HAIR: case A_COLOR:
            return "Up/Down:Select Left/Right:Change Item " HUD_S_CIRCLE ":Back R stick:Rotate Face";
        case A_SIMILAR:
            return "Up/Down:Select Left/Right:Change Value " HUD_S_CROSS ":Select " HUD_S_CIRCLE ":Back R stick:Rotate Face";
        case A_RANDOM: case A_DEFAULTS:
            return "Up/Down:Select " HUD_S_CROSS ":Execute " HUD_S_CIRCLE ":Back R stick:Rotate Face";
        case A_PARTS: return "Up/Down:Select " HUD_S_CROSS ":Select " HUD_S_CIRCLE ":Back R stick:Rotate Face";
        default: return "Up/Down:Select Left/Right:Change Value " HUD_S_CIRCLE ":Back R stick:Rotate Face";
        }
    return mode == F_PAGE ? "" : field == C_ACCEPT || field == C_CUSTOM ?
        "D-pad:Select " HUD_S_CROSS ":Confirm " HUD_S_CIRCLE ":Back R stick:Rotate" :
        "D-pad:Select " HUD_S_CROSS ":Edit " HUD_S_CIRCLE ":Back R stick:Rotate";
}

static const char *char_text(int node, const char *tag, void *ctx)
{
    (void)node, (void)ctx;
    if (!tag)
        return NULL;
    if (!strcmp(tag, "lineHelp"))
        return help_line();
    if (!strcmp(tag, "keyGuide"))
        return key_guide();
    if (!strncmp(tag, "pmOptions", 9)) {  /* T02-01: the rows of the field's list, then what is said of the row */
        const LookList *l = &look_lists[look_list(prog.look, LK(field))];
        const int k = tag[9] == 'T' ? pick : atoi(tag + 9) - 1;
        return k < 0 || k >= l->n ? "" : tag[9] == 'T' ? l->rows[k].text : l->rows[k].name;
    }
    if (!strcmp(tag, "pcName") && mode == F_KEYS)
        return typed;
    return menu_value(tag, NULL, NULL);
}

/* the player standing on that plate, or the head alone while a face or its hair is chosen (LIVE) */
static void figure(const DrbNode *plate, int head)
{
    if (!plate)
        return;
    model_helmet(!head);
    portrait_show(plate->x0, plate->y0, plate->x1, plate->y1, 1);
    portrait_view(turn, head);
    portrait_hole();
}

/* the lists' rows, on for a list and off for the letters */
static void show_rows(int scroll, int on)
{
    static const char *const part[] = {"cursor", "caption", "F25_note_2", "note_outline1_0", "note_outline1_1"},
                      *const row_part[] = {"icon_%d", "T02_text_frame_short%d", "text_param-name%d"};
    char nm[24];
    for (unsigned k = 0; k < sizeof part / sizeof part[0]; k++)
        menu_show(scroll, part[k], on);
    for (int k = 0; k < 3 * 12; k++) {  /* (the icons are 1 .. 11) */
        snprintf(nm, sizeof nm, row_part[k % 3], k / 3);
        menu_show(scroll, nm, on);
    }
}

static void draw_keys(int scroll)
{
    const DrbNode *a = drb_node(drb_child(scroll, "cursor0_0")), *z = drb_node(drb_child(scroll, "cursor9_0")),
                  *t = drb_node(drb_child(scroll, "text_param-name0"));
    show_rows(scroll, 0);
    drb_draw(scroll, 0, 0, 0x80, NULL, 0);
    if (!a || !z || !t)
        return;
    const float x0 = a->x0 - 14, w = a->x1 - x0 + 4, y0 = a->y0, h = (float)(z->y0 - a->y0) / 9;
    const int ink = drb_child(drb_find(scroll, "cursor"), "cursor_ink_0_0"), lh = hud_line_height();
    for (int y = 0; y <= KEY_ROWS; y++) {
        const int n = y < KEY_ROWS ? KEY_COLS : K_N;
        for (int x = 0; x < n; x++) {
            const char one[2] = {y < KEY_ROWS ? KEYS[y][x] : 0, 0}, *s = y < KEY_ROWS ? one : KEY_WORD[x];
            const float cx = x0 + w * x / n, cy = y0 + h * (y + (y == KEY_ROWS)), sx = hud_text_width(s) > w / n ? 0.8f : 1;
            if (x == key_x && y == key_y)
                drb_draw_at(ink, cx, cy, w / n, h, 0x80);
            hud_text_ex(cx + (w / n - hud_text_width(s) * sx) / 2, cy + (h - lh) / 2, s, t->r >> 1, t->g >> 1, t->b >> 1,
                        t->a, 0, sx, 1);
        }
    }
}

static void draw_char(void)
{
    const int root = drb_find(-1, "T02"), page = drb_find(root, "T02-00"), look = drb_find(root, "T02-02"),
              scroll = drb_find(root, "T02-01"), list = drb_child(page, "T02_equip_list"), saved = mode == F_PAGE;
    static const char *const made[] = {"metalplate_0", "metalplate_1", "text_apply", "text_custom"};
    char nm[16];
    drb_show(scroll, 0);
    menu_worn(list, 0);
    for (int k = 0; k < 4; k++)
        menu_show(look, made[k], !saved);
    menu_show(look, "grayout9_0", !saved && !complete());
    const int head = drb_child(drb_find(root, "BG"), "text_param_title");
    drb_show(head, !saved);
    snprintf(nm, sizeof nm, "cursor%d_0", field);
    drb_place(drb_find(look, "cursor"), saved ? -1 : drb_child(look, nm));
    itempage_item(0, 0, 0);
    drb_draw(root, 0, 0, 0x80, char_text, 0);
    if (saved)
        drb_text(head, 0, 0, "Data List", 0x80);
    menu_worn(list, 1);
    figure(drb_node(drb_child(page, "model_plate")), !saved && field >= C_FACE && field <= C_COLOR);
    if (mode == F_CHOICE || mode == F_SEX) {
        snprintf(nm, sizeof nm, "cursor%d_0", pick);
        show_rows(scroll, 1);
        drb_place(drb_find(scroll, "cursor"), drb_child(scroll, nm));
        drb_draw(scroll, 0, 0, 0x80, char_text, 0);
    } else if (mode == F_KEYS)
        draw_keys(scroll);
    if (mode == F_NAME)
        menu_box("Enter character name", 0, -1);
    else if (mode == F_ACCEPT)
        menu_box("OK to start game with this character?", 0, box);
    else if (mode == F_CANCEL)
        menu_box("Cancel character creation and return to title screen?", 0, box);
    else if (mode == F_SEX)
        menu_box("Changing gender will cause\nedited face data to be lost.\nChange gender?", 0, box);
}

/* the ends of a slider's track this far inside its "move" box (LIVE: at 256 and 350 of 640, the box from 252 to 356) */
#define TICK 5

static const char *face_text(int node, const char *tag, void *ctx)
{
    static const struct { const char *node; u8 k; } OF[] = {{"text_base0", LK_FACE}, {"text_base1", LK_HAIR}, {"text_base2", LK_COLOR}};
    (void)ctx;
    for (int k = 0; k < 3 && !tag; k++)
        if (drb_node(node)->hash == drb_hash(OF[k].node))
            return look_name(prog.look, OF[k].k);
    return NULL;
}

/* a T03_slider: its knob hidden before the page is drawn (v < 0), drawn at v after it */
static void slider(int s, int v)
{
    const int knob = drb_child(s, "slider");
    const DrbNode *m = drb_node(drb_child(s, "move")), *b = drb_node(knob);
    if (v < 0)
        drb_show(knob, 0);
    else if (m && b)
        drb_draw_at(knob, m->x0 + TICK + (m->x1 - m->x0 - 2 * TICK) * v / FACE_MAX - (b->x1 - b->x0) / 2.0f, b->y0,
                    b->x1 - b->x0, b->y1 - b->y0, 0x80);
}

static void draw_face(void)
{
    const int root = drb_find(-1, "T03"), type = drb_find(root, "T03-00"), parts = drb_find(root, "T03-02"),
              pages = drb_find(root, "T03-03"), page = mode == F_FACE ? type : mode == F_PARTS ? parts : pages;
    const FacePage *f = mode == F_SLIDERS ? &face_pages[face_page] : NULL;
    char nm[16];
    drb_show(type, page == type), drb_show(parts, page == parts), drb_show(pages, page == pages);
    snprintf(nm, sizeof nm, "cursor%d_0", mode == F_FACE ? face_sel : mode == F_PARTS ? part_sel : slider_sel);
    drb_place(drb_find(page, "cursor"), drb_child(page, nm));
    int bar[7], n = f ? 7 : mode == F_FACE ? 4 : 0;
    for (int k = 0; k < n; k++) {
        snprintf(nm, sizeof nm, f ? "list%d" : "T03_slider0%d", k);
        bar[k] = drb_child(page, nm);
        if (f) {
            drb_show(bar[k], k < f->n);
            snprintf(nm, sizeof nm, "arrow%d_0", k + 1);
            menu_show(page, nm, k < f->n);
        }
        slider(bar[k], -1);
    }
    drb_draw(root, 0, 0, 0x80, face_text, 0);
    if (f) {
        n = f->n;
        drb_text(drb_child(page, "text_caption"), 0, 0, f->part, 0x80);
        drb_text(drb_child(page, "text_tab"), 0, 0, f->name, 0x80);
    }
    for (int k = 0; k < n; k++) {
        slider(bar[k], f ? *slider_of(face_page, k) : prog.face[k]);
        if (f) {
            drb_text(drb_child(bar[k], "text"), 0, 0, f->rows[k].name, 0x80);
            drb_text(drb_child(bar[k], "text_min"), 0, 0, f->rows[k].low, 0x80);
            drb_text(drb_child(bar[k], "text_max"), 0, 0, f->rows[k].high, 0x80);
        }
    }
    /* where T02 has them (T03's are a dialog of their own there) */
    hud_text_ex(90, 57, help_line(), 0x80, 0x80, 0x80, 0x80, 0, 1, 1);
    hud_text_ex(49, 402, key_guide(), 0x80, 0x80, 0x80, 0x80, 0, 1, 1);
    static const DrbNode plate = {.x0 = 412, .y0 = 95, .x1 = 598, .y1 = 388};  /* T02-00's model_plate */
    figure(&plate, 1);
}

void front_draw(void)
{
    if (mode == F_OFF)
        return;
    hud_begin();
    hud_fill(0, 0, 640, R_SCREEN_H, 0, 0, 0, 0x80);
    if (drb_ready() && !strcmp(drb_screen(), SCREEN[mode])) {
        if (mode <= F_LIST)
            draw_title();
        else if (mode <= F_DELETE)
            draw_data();
        else if (mode < F_FACE)
            draw_char();
        else
            draw_face();
    }
    hud_end();
}

/* ---- tests ---- */
void front_test_cmd(const char *cmd)
{
    char w[16], text[64];
    int n, max, hold;
    const int cur = mode == F_LIST ? sel : mode == F_DATA || mode == F_DELETE ? data_sel : mode == F_FACE ? face_sel :
                    mode == F_PARTS ? part_sel : mode == F_SLIDERS ? slider_sel :
                    mode == F_CHOICE ? pick : field;
    if (!strcmp(cmd, "open")) {
        front_open(1);
    } else if (sscanf(cmd, "at %15s %d", w, &n) == 2) {
        printf("TEST title %s: %s (%s %d)\n", cmd, !strcmp(w, MODES[mode]) && cur == n ? "PASS" : "FAIL", MODES[mode], cur);
    } else if (sscanf(cmd, "at %15s", w) == 1) {
        printf("TEST title %s: %s (%s)\n", cmd, !strcmp(w, MODES[mode]) ? "PASS" : "FAIL", MODES[mode]);
    } else if (sscanf(cmd, "row %63[^\n]", text) == 1) {  /* the title's row under the cursor */
        const char *s = mode == F_LIST ? ROW[row[sel]] : "-";
        printf("TEST title %s: %s (%s)\n", cmd, !strcmp(s, text) ? "PASS" : "FAIL", s);
    } else if (sscanf(cmd, "says %15s %63[^\n]", w, text) == 2) {  /* "-": nothing */
        const char *s = char_text(-1, w, 0);
        s = s && *s ? s : "-";
        printf("TEST title %s: %s (%s)\n", cmd, !strcmp(s, text) ? "PASS" : "FAIL", s);
    } else if (sscanf(cmd, "used %d %15s", &n, w) == 2 && n >= 0 && n < SAVE_GAMES) {  /* game N's name, "-" none */
        const char *s = info[n].used > 0 ? info[n].name : "-";
        printf("TEST title %s: %s (%s, level %d)\n", cmd, !strcmp(s, w) ? "PASS" : "FAIL", s, info[n].level);
    } else if (sscanf(cmd, "ok %d", &n) == 1) {
        printf("TEST title %s: %s (%d)\n", cmd, box == n ? "PASS" : "FAIL", box);
    } else if (sscanf(cmd, "name %16[^\n]", text) == 1 && mode == F_KEYS) {
        snprintf(typed, sizeof typed, "%.16s", text);
    } else if (sscanf(cmd, "fill %16s %d", text, &n) == 2 && mode == F_MAKE) {
        snprintf(prog.name, sizeof prog.name, "%.16s", text);
        memset(prog.look, 1, sizeof prog.look);
        prog.look[LK_CLASS] = 1 + n, field = C_ACCEPT;
        make();
    } else if (sscanf(cmd, "body %d %d %d", &n, &max, &hold) == 3 && pl) {
        printf("TEST title %s: %s (%d of %d, held %d, stamina %d of %d)\n", cmd,
               pl->hp == n && pl->hp_max == max && pl->hold_style == hold ? "PASS" : "FAIL", (int)pl->hp, (int)pl->hp_max,
               (int)pl->hold_style, (int)pl->stamina, (int)pl->stamina_max);
    } else {
        printf("TEST title: FAIL, unknown command '%s'\n", cmd);
    }
}
