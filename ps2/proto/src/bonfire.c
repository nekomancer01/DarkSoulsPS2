/* Bonfire rest and the death loop (bonfire.h) */
#include <math.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

#include <libpad.h>

#include "bonfire.h"
#include "drb.h"
#include "lpass.h" /* lpass_now */
#include "enemy.h"
#include "ev_misc.h"
#include "event.h"
#include "flags.h"
#include "fx.h"
#include "hud.h"
#include "progress.h"
#include "progress_data.h"
#include "loading.h"
#include "map.h"
#include "menu.h"
#include "bullet.h"
#include "npc.h"
#include "objects.h"
#include "world.h"
#include "restmenu.h"
#include "rng.h"
#include "save.h"

/* The respawn point a rest sets: the bonfire object's entity id + 1000 (exe FUN_1404ccf20 -> FUN_1402c9bf0(entity +
 * 1000)), its MSB SpawnPoint event 復活イベントNN (Firelink 1021960 -> 1022960, Burg 1011961 -> 1012961;
 * tools/export_emevd.py exports the spawn points) */
#define SPAWN_OFFSET 1000
/* The bloodstain's reach, any direction (live DSR 2026-12-29: from 1.12-1.16 m, not from 1.20-1.24 m); its height ASSUMED */
#define STAIN_R 1.18f
#define STAIN_DY 2.0f

static u32 area_id;
static V3 ground;      /* last spot the player stood on (alive): the bloodstain's place on a death */
static int ground_ok;
static Player *pl;     /* bonfire_update's player, for a rest from the action button */

/* ---- bonfire use: eventCommon global_event.lua + the bonfire talk ESD (t1xx1xx / t1xx2xx) + exe FUN_1404ccf20 ----
 * Light: Lua_BonfireFirstInjectAnim plays a00 7698; its TAE 231 message 30 (OnEvent_BonfireFirstLvUp) lights the
 *   bonfire (Util_RequestLevelUpFirst: 10 kindle points) and 0.6 s later SetTextEffect(TEXT_TYPE_Bonfire) shows BONFIRE
 *   LIT. Lighting does not sit the player (the talk ESD goes back to its prompt state).
 * Rest: the talk ESD's StartBonfireAnimLoop -> Lua_BonfireLoopAnimBegin: a00 7700 + 10 x GetRandom(0, 2) (sit down),
 *   its message 20 (OnEvent_BonfireRespawn) = Util_RequestRegene + Util_RequestRespawn: HP and Estus (to the bonfire's
 *   CalcCorrectGraph 150 count) now, SFX 90010 / 90011, and 1.333 s later (exe timer 0x3faaaaab) the world respawn and
 *   respawn point = bonfire + 1000 (FUN_1402c9bf0). The list is up from the press on, and works while the character
 *   still sits down (live DSR). Then the sit loop (+1); leaving plays the stand-up (+2: Lua_BonfireLoopAnimEnd).
 * Kindle (menu): Lua_BonfireInjectAnim a00 7699, message 10 (OnEvent_BonfireLvUp): Util_RequestLevelUp = 1 humanity
 *   -> 10 points (FUN_1404ccf20) and Regene (the Estus of the new count), then the sit loop again.
 * Reverse Hollowing plays a00 7697, the character human and the humanity gone after REVERSE_T (live DSR).
 * Warp (menu): a00 7725, the smoke of a rest at 2.533 s (its TAE's SFX 90016), message 40 at 4 s: the loading screen,
 *   then the character stands up at the other bonfire's spawn point. HP and the respawn point stay as they were: a death
 *   goes back to the last bonfire rested at (live DSR). */
enum { BF_IDLE, BF_LIGHT, BF_SIT, BF_LOOP, BF_KINDLE, BF_STAND, BF_WARP };
#define ANIM_LIGHT 7698
#define ANIM_KINDLE 7699
#define ANIM_REVERSE 7697
#define ANIM_SIT 7700      /* + 10 x variant; loop + 1, stand + 2 */
#define ANIM_WARP 7725
#define MSG_LIGHT 30       /* OnCheckEzStateMessage(4080, ..., 30) */
#define MSG_KINDLE 10      /* (4081, 10) */
#define MSG_REST 20        /* (4082, 20) */
#define MSG_WARP 40
#define REVERSE_T 3.5f        /* 7697 has no message: live DSR, 211 frames of 60 */
#define KINDLE_LIST 0.33f     /* Kindle's list comes this long after its motion, Reverse Hollowing's at once (live DSR: 426 and
                               * 407 frames after YES, the same clip) */
#define YES_T 0.4f            /* from YES to the motion of either (live DSR: 24-25 frames) */
#define WARP_SMOKE_T (76 / 30.0f)
#define LIT_TEXT_DELAY 0.6f   /* OnEvent_BonfireFirstLvUp: OnKeyTime2(..., 0.6) */
#define RESPAWN_DELAY 1.3333334f  /* FUN_1404ccf20: param_1 + 0x88 = 0x3faaaaab after the respawn request */
/* The banners: fade in, held until, fade out. Live DSR 2026-12-29, to a tenth of a second */
#define LIT_IN 0.8f
#define LIT_HOLD 2.3f
#define LIT_OUT 0.5f
#define REV_DELAY 0.18f  /* (8 to 14 frames of 60 after the humanity is gone) */
#define REV_IN 0.8f
#define REV_HOLD 1.3f
#define REV_OUT 0.8f
#define REGAIN_DELAY 0.33f  /* RETRIEVAL, live DSR 2026-12-29 */
#define REGAIN_IN 0.8f
#define REGAIN_HOLD 1.9f
#define REGAIN_OUT 0.5f
#define FLAG_WARP 706
#define FLAG_RITE 257      /* the talk ESD's Kindle gate past stage 2 (Rite of Kindling) */

static int bf_state;
static s32 bf_entity;
static int bf_variant;
static float bf_t;          /* time in the current anim */
static int bf_msg_done;     /* this anim's message handled */
static int bf_next;         /* chosen while still sitting down, done once sat: BF_KINDLE, BF_STAND, BF_WARP; 0 none */
static int bf_reverse;      /* BF_KINDLE: Reverse Hollowing's offer */
static s32 warp_to;         /* BF_WARP: the bonfire */
static float yes_t;         /* > 0: YES chosen, the motion to come */
static float list_t;        /* > 0: seated again after Kindle, the list to come */
static int warp_due;        /* its loading screen comes next frame */
static int homeward;        /* an effect takes the player back this frame */
static float respawn_t;     /* > 0: world respawn pending */
static float lit_t;         /* BONFIRE LIT banner clock (starts at -LIT_TEXT_DELAY) */
static int lit_on;
static int lit_text = HUD_LIT_TEXT;  /* the banner's text: BONFIRE LIT, HUMANITY RESTORED or RETRIEVAL */
static unsigned short test_pressed;  /* "ev bf pad ..." */

/* rest menu: AddTalkListData(menu index, text, required flag) of the talk ESD's state 4, in call order, which is the
 * order shown (live DSR) */
static const struct { int index, str; s32 flag; } MENU[] = {
    {9, STR_BF_LEAVE, -1}, {1, STR_BF_LEVEL_UP, 11810000}, {2, STR_BF_REINFORCE_WEP, 250}, {3, STR_BF_REINFORCE_ARMOR, 251},
    {4, STR_BF_REPAIR, 252}, {5, STR_BF_ATTUNE, 719}, {10, STR_BF_BOX, 258}, {7, STR_BF_WARP, 710},
    {12, STR_BF_WARP, 717}, {6, STR_BF_COVENANT, 69696969}, {8, STR_BF_KINDLE, 11810000},
    {11, STR_BF_REVERSE_HOLLOWING, 11810000}};
#define MENU_N ((int)(sizeof MENU / sizeof MENU[0]))
static int menu_rows[MENU_N], menu_n;
static const char *menu_text[MENU_N];

static const char *warp_names[32];
static s32 warp_ids[32];

/* The bonfires a warp goes to: rested at, in this build, not the one the player sits at; the exe's order */
static void warp_list(void)
{
    int n = 0;
    for (int i = 0; i < WARP_POINTS && n < 32; i++) {
        const WarpPoint *w = &warp_points[i];
        u32 map;
        float p[3], yaw;
        if (w->entity == bf_entity || !flag_get(w->flag) || !progress_spawn(w->entity + SPAWN_OFFSET, &map, p, &yaw) ||
            (map != area_id && !world_has_map(map)))
            continue;
        warp_ids[n] = w->entity, warp_names[n++] = w->name;
    }
    restmenu_warps(warp_names, n);
}

/* A spawn point's place; its block need not be loaded (the move there loads it: world.h WORLD_WARP) */
static int spawn_at(s32 entity, float p[3], float *yaw)
{
    u32 map;
    return event_entity(entity, p, yaw) || progress_spawn(entity, &map, p, yaw);
}

void bonfire_init(const char *area)
{
    area_id = progress_map_id(area);
}

/* Util_RequestRegene: HP, the ailments (effects of their own) and the Estus count of the bonfire (thunk_FUN_14287b723 with FUN_1407a41b0's count) */
static void regene(s32 entity)
{
    prog.estus = prog.estus_max = ev_bonfire_estus(entity);
    combat_player_rest();
    progress_touch();
}

/* the world part of a rest, 1.333 s after the request: respawn point, enemies, events, autosave */
static void rest_world(s32 entity)
{
    float p[3], yaw;
    prog.bonfire = entity;
    for (int i = 0; i < WARP_POINTS; i++)  /* it can be warped to from now on (live DSR) */
        if (warp_points[i].entity == entity)
            flag_set(warp_points[i].flag, 1);
    if (spawn_at(entity + SPAWN_OFFSET, p, &yaw))
        prog.respawn = entity + SPAWN_OFFSET;
    else
        printf("bonfire %d: no spawn point %d, respawn point stays %d\n", (int)entity, (int)(entity + SPAWN_OFFSET),
               (int)prog.respawn);
    progress_touch();
    unsigned t0 = lpass_now();
    enemy_respawn();
    unsigned t1 = lpass_now();
    event_rest();  /* temporary flags, Restart / End on rest */
    unsigned t2 = lpass_now();
    save_request();
    printf("bonfire %d rest: respawn %d, HP %d, Estus %d; EE ms enemies %.2f events %.2f\n", (int)entity,
           (int)prog.respawn, pl ? pl->hp : -1, (int)prog.estus, (double)((t1 - t0) / 294912.0f),
           (double)((t2 - t1) / 294912.0f));
}

void bonfire_rest(s32 entity)
{
    regene(entity);
    rest_world(entity);
}

void bonfire_death(const Player *p)
{
    V3 at = ground_ok ? ground : p->pos;
    /* DSR: the souls and humanity held go into a bloodstain where the player last stood; an older stain is lost */
    prog.stain_map = 0;
    if (prog.souls > 0 || prog.humanity > 0) {
        prog.stain_map = area_id;
        prog.stain_pos[0] = at.x, prog.stain_pos[1] = at.y, prog.stain_pos[2] = at.z;
        prog.stain_souls = prog.souls, prog.stain_humanity = prog.humanity;
    }
    printf("bonfire: death, bloodstain %d souls %d humanity at (%.2f %.2f %.2f)\n", (int)prog.souls,
           (int)prog.humanity, at.x, at.y, at.z);
    prog.souls = prog.humanity = 0;
    prog.chr_type = CHR_HOLLOW;  /* DSR: a death in human form makes the player Hollow */
    progress_touch();
}

int bonfire_spawn(V3 *pos, float *yaw)
{
    float p[3];
    if (!prog.respawn || !spawn_at(prog.respawn, p, yaw))
        return 0;
    *pos = v3(p[0], p[1], p[2]);  /* the spawn point regions sit on the floor (Firelink 復活ポイント00 = c0000_0000) */
    return 1;
}

static void talk_end(void)
{
    bf_state = BF_IDLE, bf_next = 0, yes_t = list_t = 0;
    restmenu_close();
}

/* DSR loads every map again behind its loading screen when the player dies, uses a Homeward Bone or a Darksign, or warps
 * at a bonfire: one reset for all of them (live, 2026-12-31: the same flags cleared, breakables whole, the effects a save
 * keeps left on). What each of them costs or heals is its caller's. The player is at the new place already, whose blocks
 * load this frame if they are not on (world.c settle); here the areas in memory go back to how they load, from their
 * data in memory. A rest is less: rest_world */
static void map_reload(Player *p)
{
    loading_hold();
    menu_loaded();   /* nothing lies on the ground any more */
    bullet_clear();  /* no bullet flies on */
    player_stand(p);
    event_reload();  /* first: the characters and objects below come without what events did to them */
    objects_reset();
    enemy_respawn();
    npc_respawn();
    ground = p->pos, ground_ok = 1;
    talk_end();
    respawn_t = 0;
    player_event_anim(p, STAND_UP_ID);
    save_request();
}

void bonfire_return(Player *p)
{
    menu_shut();
    if (!bonfire_spawn(&p->pos, &p->yaw))
        map_spawn(&p->pos, &p->yaw);
    /* a respawn at a lit bonfire refills Estus to its count (exe FUN_1404de720); else the last maximum */
    prog.estus = prog.bonfire && ev_bonfire_points(prog.bonfire) ? ev_bonfire_estus(prog.bonfire) : prog.estus_max;
    progress_touch();
    combat_player_respawn(p);
    map_reload(p);
}

void bonfire_homeward(void) { homeward = 1; }

void bonfire_homeward_update(Player *p)
{
    const int back = homeward && p->hp > 0;
    homeward = 0;
    if (back) {
        printf("bonfire: homeward\n");
        bonfire_return(p);
    }
}

void bonfire_forfeit(void)
{
    prog.souls = 0;
    prog.stain_map = 0, prog.stain_souls = prog.stain_humanity = 0;
    progress_touch();
}

static void warp(void)
{
    float p[3], yaw;
    warp_due = 0;
    if (!spawn_at(warp_to + SPAWN_OFFSET, p, &yaw)) {
        talk_end();
        return;
    }
    printf("bonfire %d: warp to %d at %.1f %.1f %.1f\n", (int)bf_entity, (int)warp_to, p[0], p[1], p[2]);
    if (respawn_t > 0)  /* (chosen before the rest was through) */
        rest_world(bf_entity);
    pl->pos = v3(p[0], p[1], p[2]), pl->yaw = yaw;
    fx_smoke(0);
    combat_player_load();  /* (HP stays: no rest) */
    map_reload(pl);
}

static int anim_sit(int k) { return ANIM_SIT + 10 * bf_variant + k; }

static void face_bonfire(s32 entity)
{
    float b[3];
    if (pl && ev_bonfire_pos(entity, b))  /* NoAnimeTurnCharactor: turned at once */
        pl->yaw = atan2f(b[0] - pl->pos.x, b[2] - pl->pos.z);
}

static void play(int id)
{
    bf_t = 0, bf_msg_done = 0;
    if (pl && player_event_anim(pl, id) <= 0)
        printf("bonfire: anim %d not in this build\n", id);
}

static void menu_build(void)
{
    int warp = 0;
    menu_n = 0;
    for (int i = 0; i < MENU_N; i++) {
        if (MENU[i].flag >= 0 && !flag_get(MENU[i].flag))
            continue;
        if (MENU[i].str == STR_BF_WARP && warp++)  /* entries 7 / 12 share the text: one Warp */
            continue;
        menu_text[menu_n] = hud_string(MENU[i].str);
        menu_rows[menu_n++] = i;
    }
    restmenu_list(menu_text, menu_n);
}

int bonfire_busy(void) { return bf_state != BF_IDLE; }

int bonfire_use(s32 entity)
{
    if (!pl || bf_state != BF_IDLE || pl->hp <= 0 || pl->airborne || (pl->state != ST_IDLE && pl->state != ST_MOVE))
        return 0;
    bf_entity = entity;
    face_bonfire(entity);
    if (ev_bonfire_level(entity) == 0) {  /* the talk ESD's state 25: unlit -> light it */
        bf_state = BF_LIGHT;
        play(ANIM_LIGHT);
    } else {
        bf_variant = rng_mod("bonfire", 0, 2);  /* GetRandom(0, 2) */
        bf_state = BF_SIT, bf_next = 0;
        play(anim_sit(0));
        menu_build();
    }
    printf("bonfire %d: %s\n", (int)entity, bf_state == BF_LIGHT ? "light" : "sit");
    return 1;
}

static int kindle_anim(void) { return bf_reverse ? ANIM_REVERSE : ANIM_KINDLE; }

/* a choice of the menu that moves the character: at once, or when it has sat down (ASSUMED) */
static void begin(int state)
{
    if (bf_state == BF_SIT) {
        bf_next = state;
        return;
    }
    bf_state = state, bf_next = 0, list_t = 0;
    if (state == BF_WARP)
        face_bonfire(bf_entity);
    play(state == BF_KINDLE ? kindle_anim() : state == BF_WARP ? ANIM_WARP : anim_sit(2));
}

static void dialog(int str, int ask)
{
    if (ask)
        restmenu_ask(hud_string(str));
    else
        restmenu_say(hud_string(str));
}

/* talk ESD state 32 (Kindle) / 51 (Reverse Hollowing) */
static void menu_pick(int index)
{
    int lv = ev_bonfire_level(bf_entity);
    switch (index) {
    case 9:
        restmenu_close();
        begin(BF_STAND);
        break;
    case 1: restmenu_go(REST_LEVEL); break;
    case 2: restmenu_go(REST_WEAPON); break;
    case 3: restmenu_go(REST_ARMOR); break;
    case 4: restmenu_go(REST_REPAIR); break;
    case 8:
        bf_reverse = 0;
        if (prog.chr_type == CHR_HOLLOW)
            dialog(STR_BF_KINDLE_HOLLOW, 0);
        else if (prog.humanity < 1)  /* (the last one will do: live DSR) */
            dialog(STR_BF_NO_HUMANITY, 0);
        else if (lv >= 4)
            dialog(STR_BF_KINDLE_MAX, 0);
        else if (lv >= 2 && !flag_get(FLAG_RITE))
            dialog(STR_BF_KINDLE_RITE, 0);
        else
            dialog(STR_BF_ASK_KINDLE, 1);
        break;
    case 11:
        bf_reverse = 1;
        if (prog.chr_type == CHR_HUMAN)
            dialog(STR_BF_NOT_HOLLOW, 0);
        else if (prog.humanity < 1)
            dialog(STR_BF_NO_HUMANITY2, 0);
        else
            dialog(STR_BF_ASK_REVERSE, 1);
        break;
    case 10: restmenu_go(REST_BOX); break;
    case 7:  /* 706: event 706 takes it away in the Painted World and as Seath's captive */
        if (!flag_get(FLAG_WARP)) {
            dialog(STR_BF_CUT_OFF, 0);
            break;
        }  /* fall through */
    case 12: warp_list(); break;
    default:  /* Attune Magic, Covenant: nothing yet (TECH_DEBT menu-11) */
        printf("bonfire: menu %d not in this build\n", index);
    }
}

int bonfire_input(unsigned short pressed, unsigned short held, float dt)
{
    pressed |= test_pressed;
    test_pressed = 0;
    if (bf_state == BF_IDLE)
        return 0;
    if (pl)
        ui_set_pos((const float[3]){pl->pos.x, pl->pos.y, pl->pos.z});
    if (warp_due && pl) {
        warp();
        return 1;
    }
    switch (restmenu_update(pressed, held, dt)) {
    case REST_PICK: menu_pick(MENU[menu_rows[restmenu_row()]].index); break;
    case REST_BACK: begin(BF_STAND); break;
    case REST_YES: yes_t = YES_T; break;
    case REST_WARP: warp_to = warp_ids[restmenu_row()]; begin(BF_WARP); break;
    }
    return 1;
}

/* the bonfire use, once a frame after the player moved */
static void use_update(float dt)
{
    ev_bonfires_update();
    if (respawn_t > 0 && (respawn_t -= dt) <= 0)
        rest_world(bf_entity);
    if (lit_on)
        lit_t += dt;
    if (bf_state == BF_IDLE || !pl)
        return;
    if (pl->hp <= 0) {  /* IsPlayerDead: the talk ends */
        warp_due = 0;
        talk_end();
        return;
    }
    /* A hostile came near: the fire goes out and the rest ends by itself, whatever screen is up (points not yet
     * accepted in Level Up are lost); the sit-down motion plays out first (live DSR 2026-12-29). ASSUMED: Kindle's motion
     * plays out as well, a warp goes on */
    if (ev_bonfire_out(bf_entity) && ((bf_state == BF_SIT && bf_next != BF_STAND) || bf_state == BF_LOOP)) {
        printf("bonfire %d: the rest ends\n", (int)bf_entity);
        restmenu_close();
        yes_t = 0;
        begin(BF_STAND);
    }
    if (yes_t > 0 && (yes_t -= dt) <= 0)
        begin(BF_KINDLE);
    bf_t += dt;
    int id = player_event_anim_id(pl);
    switch (bf_state) {
    case BF_LIGHT: {
        float m = player_anim_message(ANIM_LIGHT, MSG_LIGHT);
        if (!bf_msg_done && bf_t >= m) {
            bf_msg_done = 1;
            ev_bonfire_light(bf_entity);
            lit_t = -LIT_TEXT_DELAY, lit_on = 1, lit_text = HUD_LIT_TEXT;
        }
        if (id != ANIM_LIGHT)
            bf_state = BF_IDLE;
        break;
    }
    case BF_SIT: {
        float m = player_anim_message(anim_sit(0), MSG_REST);
        if (!bf_msg_done && bf_t >= m) {  /* OnEvent_BonfireRespawn */
            bf_msg_done = 1;
            regene(bf_entity);
            fx_smoke(1);
            respawn_t = RESPAWN_DELAY;
        }
        if (id != anim_sit(0)) {  /* OnChrAnimEnd -> Lua_BonfireLoopAnimBegin_1: the loop */
            bf_state = BF_LOOP;
            if (bf_next)
                begin(bf_next);
            else
                play(anim_sit(1));
        }
        break;
    }
    case BF_KINDLE: {
        float m = bf_reverse ? REVERSE_T : player_anim_message(ANIM_KINDLE, MSG_KINDLE);
        if (!bf_msg_done && bf_t >= m && bf_reverse) {  /* PlayerRespawn, DisplayBanner(3), SpEffect 25, humanity - 1 */
            bf_msg_done = 1;
            prog.humanity--;
            sp_put(combat_player(), 25, combat_player());
            prog.chr_type = CHR_HUMAN;
            progress_touch();
            lit_t = -REV_DELAY, lit_on = 1, lit_text = HUD_REV_TEXT;  /* DisplayBanner(3) = F23_YouRevived */
            printf("bonfire: hollowing reversed, humanity %d\n", (int)prog.humanity);
        } else if (!bf_msg_done && bf_t >= m) {  /* OnEvent_BonfireLvUp: 1 humanity -> 10 points, and Regene */
            bf_msg_done = 1;
            if (prog.humanity > 0) {
                prog.humanity--;
                ev_bonfire_add_points(bf_entity, 10);
            }
            regene(bf_entity);
            printf("bonfire %d kindled: points %d, Estus %d\n", (int)bf_entity, ev_bonfire_points(bf_entity),
                   (int)prog.estus);
        }
        if (id != kindle_anim()) {
            bf_state = BF_LOOP;
            play(anim_sit(1));
            list_t = bf_reverse ? 1e-3f : KINDLE_LIST;  /* (next frame: not if an enemy ends the rest) */
        }
        break;
    }
    case BF_LOOP:
        if (id != anim_sit(1))  /* something else took the player (a hit): the talk ends */
            talk_end();
        else if (list_t > 0 && (list_t -= dt) <= 0)
            menu_build();
        break;
    case BF_STAND:
        if (id != anim_sit(2))
            bf_state = BF_IDLE;
        break;
    case BF_WARP:
        if (!bf_msg_done && bf_t >= WARP_SMOKE_T)
            bf_msg_done = 1, fx_smoke(1);
        if (bf_t >= player_anim_message(ANIM_WARP, MSG_WARP))
            warp_due = 1;
        else if (id != ANIM_WARP)  /* (a hit) */
            talk_end();
        break;
    }
}

const char *bonfire_prompt(void)
{
    if (bf_state != BF_IDLE || !pl || pl->hp <= 0)
        return NULL;
    const s32 e = ev_bonfire_near((const float[3]){pl->pos.x, pl->pos.y, pl->pos.z}, pl->yaw);
    return e ? hud_string(ev_bonfire_level(e) ? STR_BF_REST : STR_BF_LIGHT) : NULL;  /* DisplayOneLineHelp 10010182 / 3 */
}

void bonfire_hud(float dt)
{
    (void)dt;
    const int rev = lit_text == HUD_REV_TEXT, reg = lit_text == HUD_REGAIN_TEXT;
    const float in = rev ? REV_IN : reg ? REGAIN_IN : LIT_IN, hold = rev ? REV_HOLD : reg ? REGAIN_HOLD : LIT_HOLD,
                out = rev ? REV_OUT : reg ? REGAIN_OUT : LIT_OUT;
    if (lit_on && lit_t > 0) {  /* BONFIRE LIT: F23_Bonfire; HUMANITY RESTORED: F23_YouRevived (same backdrop) */
        float a = lit_t < in ? lit_t / in : lit_t < hold ? 1 : 1 - (lit_t - hold) / out;
        if (a <= 0)
            lit_on = 0;
        else {
            for (int i = HUD_LIT_BG; i < HUD_LIT_TEXT; i++)
                hud_layout(i, (int)(0x80 * a));
            hud_layout(lit_text, (int)(0x80 * a));
        }
    }
}

void bonfire_update(Player *p, float dt)
{
    pl = p;
    use_update(dt);
    drb_near(bf_state != BF_IDLE || bonfire_prompt() != NULL);  /* (the list shows in the frame of the press) */
    if (p->hp > 0 && !p->airborne && p->state != ST_DEAD)
        ground = p->pos, ground_ok = 1;
}

int bonfire_stain_near(void)
{
    if (!pl || !prog.stain_map || prog.stain_map != area_id || pl->hp <= 0 || bf_state != BF_IDLE)
        return 0;
    const float dx = pl->pos.x - prog.stain_pos[0], dz = pl->pos.z - prog.stain_pos[2];
    return dx * dx + dz * dz <= STAIN_R * STAIN_R && fabsf(pl->pos.y - prog.stain_pos[1]) <= STAIN_DY;
}

void bonfire_stain_take(void)
{
    progress_add_souls(prog.stain_souls);
    progress_add_humanity(prog.stain_humanity);
    printf("bonfire: bloodstain picked up: %d souls, %d humanity\n", (int)prog.stain_souls, (int)prog.stain_humanity);
    prog.stain_map = 0, prog.stain_souls = prog.stain_humanity = 0;
    lit_t = -REGAIN_DELAY, lit_on = 1, lit_text = HUD_REGAIN_TEXT;
    progress_touch();
}

void bonfire_draw(void)
{
    if (!prog.stain_map || prog.stain_map != area_id)
        return;
    /* ASSUMED stand-in (TECH_DEBT a4-2): a flat green box for DSR's bloodstain SFX */
    r_box(v3(prog.stain_pos[0], prog.stain_pos[1], prog.stain_pos[2]), m3_rot_y(0), v3(0, 0.1f, 0),
          v3(0.35f, 0.1f, 0.35f), 0x30, 0xC0, 0x50);
}

int bonfire_test_cmd(const char *cmd, int *pass, int *fail)
{
    char what[16];
    int v, e;
    if (sscanf(cmd, "hurt %d", &v) == 1) {  /* damage to the player (an enemy hit without the sweep; below 0 heals) */
        if (pl && pl->hp > 0) {
            pl->hp = pl->hp - v > pl->hp_max ? pl->hp_max : pl->hp - v;
            if (pl->hp <= 0)
                pl->hp = -1;  /* the ESD death branches test f1000() < 0 */
        }
        printf("TEST ev hurt %d: HP %d\n", v, pl ? pl->hp : -999);
        return 1;
    }
    char word[16];
    if (sscanf(cmd, "bf pad %15s", word) == 1) {
        static const struct { const char *n; unsigned short b; } B[] = {{"up", PAD_UP}, {"down", PAD_DOWN},
            {"left", PAD_LEFT}, {"right", PAD_RIGHT}, {"cross", PAD_CROSS}, {"circle", PAD_CIRCLE}};
        for (int i = 0; i < 6; i++)
            if (!strcmp(word, B[i].n))
                test_pressed |= B[i].b;
        printf("TEST ev bf pad %s\n", word);
        return 1;
    }
    if (sscanf(cmd, "bf pick %d", &v) == 1) {
        for (int i = 0; i < menu_n; i++)
            if (MENU[menu_rows[i]].index == v)
                restmenu_row_set(i);
        printf("TEST ev bf pick %d: row %d of %d\n", v, restmenu_row(), menu_n);
        return 1;
    }
    if (sscanf(cmd, "humanity %d", &v) == 1) {
        prog.humanity = v;
        progress_touch();
        return 1;
    }
    int k3;
    if (sscanf(cmd, "killed %d %d %d", &v, &e, &k3) == 3) {  /* an enemy death's award: souls, humanity points, zone */
        printf("TEST ev killed %d %d %d: +%d humanity\n", v, e, k3, progress_enemy_killed(v, e, k3));
        return 1;
    }
    if (sscanf(cmd, "hollow %d", &v) == 1) {
        prog.chr_type = v ? CHR_HOLLOW : CHR_HUMAN;
        progress_touch();
        return 1;
    }
    if (sscanf(cmd, "expect %15s %d %d", what, &v, &e) == 3 && (!strcmp(what, "points") || !strcmp(what, "level") || !strcmp(what, "fire"))) {
        int got = what[0] == 'p' ? ev_bonfire_points(v) : what[0] == 'f' ? ev_bonfire_fire(v) : ev_bonfire_level(v);
        int ok = got == e;
        *pass += ok, *fail += !ok;
        printf("TEST ev expect %s %d %d: %d %s\n", what, v, e, got, ok ? "PASS" : "FAIL");
        return 1;
    }
    float off;
    if (sscanf(cmd, "stain go %f", &off) == 1) {  /* onto the bloodstain, or `off` m east of it facing it */
        if (pl && prog.stain_map)
            pl->pos = v3(prog.stain_pos[0] + off, prog.stain_pos[1], prog.stain_pos[2]), pl->yaw = -1.5707963f,
            pl->vel = v3(0, 0, 0), pl->fall_y0 = pl->pos.y;
        printf("TEST ev stain go %.1f: %s\n", off, prog.stain_map ? "ok" : "no stain");
        return 1;
    }
    if (sscanf(cmd, "expect %15s %d", what, &v) != 2)
        return 0;
    int got;
    if (!strcmp(what, "estus"))
        got = prog.estus;
    else if (!strcmp(what, "hp"))  /* -1 dead, else HP */
        got = pl ? pl->hp : -999;
    else if (!strcmp(what, "stain"))  /* souls in the bloodstain of this area, -1 none */
        got = prog.stain_map == area_id ? prog.stain_souls : -1;
    else if (!strcmp(what, "stainx") || !strcmp(what, "stainz"))  /* its position, whole metres */
        got = (int)floorf(prog.stain_pos[what[5] == 'x' ? 0 : 2]);
    else if (!strcmp(what, "souls"))
        got = prog.souls;
    else if (!strcmp(what, "humanity"))
        got = prog.humanity;
    else if (!strcmp(what, "lastbonfire"))
        got = (int)prog.bonfire;
    else if (!strcmp(what, "estusmax"))
        got = prog.estus_max;
    else if (!strcmp(what, "hollow"))
        got = prog.chr_type == CHR_HOLLOW;
    else if (!strcmp(what, "bfstate"))  /* 0 idle 1 light 2 sit 3 loop (menu) 4 kindle 5 stand 6 warp */
        got = bf_state;
    else if (!strcmp(what, "menu"))  /* rest menu rows shown, 0 closed */
        got = restmenu_open() ? menu_n : 0;
    else if (!strcmp(what, "banner"))  /* on screen: 0 none, 1 BONFIRE LIT, 2 HUMANITY RESTORED, 3 RETRIEVAL */
        got = lit_on && lit_t > 0 ? 1 + (lit_text == HUD_REV_TEXT) + 2 * (lit_text == HUD_REGAIN_TEXT) : 0;
    else
        return 0;
    int ok = got == v;
    *pass += ok, *fail += !ok;
    printf("TEST ev expect %s %d: %d %s\n", what, v, got, ok ? "PASS" : "FAIL");
    return 1;
}
