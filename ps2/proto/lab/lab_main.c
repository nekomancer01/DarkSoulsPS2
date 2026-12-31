/* lab_main.c: the Lab (Polaris 1.7b-c): the simulate phase on the host, driven over stdin / stdout.
 *
 * One command a line, test-script names where one exists (src/testscript.c), answers one line each:
 *   boot ROOT AREA          load from ROOT/data as main.c does: c0000 (gamedata, the player's model and ESD), the world
 *                           table, AREA.pak's collision, objects and events, the other blocks' types (world_systems)
 *   spawn X Y Z YAW         place the player (as the test command, without the streaming wait)
 *   cam YAW PITCH           the camera's yaw and pitch (they steer movement)
 *   stick MX MY             the left stick for the next steps (as the test command)
 *   input MX MY CX CY BITS  a whole Input for the next steps (BITS: the trace's button word, frame.c record_frame)
 *   fixeddt MS              dt of a step (default 33.333)
 *   step N                  run N frames of the simulate phase: the player (phase_sim_a), the world update (phase_world,
 *                           settled: lab_main.c world_step), objects, events, world items, the bonfire (phase_sim_b)
 *   replay TRACE            run every frame of a recorded trace (option record), printing a state line per frame
 *   read                    "state FRAME X Y Z YAW STATE" (the format of option record's .state log)
 *   stubs                   the stub calls so far, "stub presentation|readback N NAME" (lab.h: readback = a layer
 *                           violation the simulation depends on)
 *   quit
 * `lab ROOT AREA noenemies` boots as a script with "option noenemies" would (a replay of such a trace: its header flag).
 * Script mode (Polaris 1.7c): `lab ROOT AREA SCRIPT [MAX_FRAMES]` boots as main.c does with a test script (test_init,
 * save_boot, save_apply_player), runs the script through src/testscript.c's own interpreter frame by frame (input,
 * camera, then the simulate phase unless frozen, test_frame_end, save_tick) until it ends, prints the stub
 * report and "ok"; its output is the console's TEST lines. tools/lab.py run reads them. `lab ROOT AREA SCRIPT 0 states`
 * also prints each frame's state line (the format of option record's .state log).
 * The camera follow and its collision ray are not simulated (the trace carries the camera's yaw / pitch per frame;
 * nothing in simulate reads the camera's position except through r_camera_basis, a read-back stub). Enemies: 1.7c-3. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "lab.h"
#include "pack.h"
#include "player.h"
#include "player_i.h"  /* player_draw_bones */
#include "player_data.h"  /* the row's anim key and length */
#include "gamedata.h"
#include "items.h"
#include "chrstat.h"
#include "model.h"
#include "weapres.h"
#include "player_anims.h"
#include "collision.h"
#include "combat.h"
#include "event.h"
#include "flags.h"
#include "progress.h"
#include "frame.h"
#include "save.h"
#include "map.h"
#include "world.h"
#include "objects.h"
#include "enemy.h"
#include "render.h"
#include "drawgrp.h"
#include "pickup.h"
#include "bonfire.h"
#include "testscript.h"
#include <libpad.h>

const char *lab_root = ".", *lab_area = "m10_02_00_00";
int lab_noenemies;
static Player pl;
static Input in;
static float yaw, pitch, dt = 1.0f / 30;
static float cam_y = -1e9f, cam_dist = 4.0f;  /* (frame.c's camera follow state) */
static V3 eye, target;
static unsigned frame;

#define NSTUB 128
static struct { const char *name; unsigned n; int readback; } stub[NSTUB];
void lab_count(const char *name, int readback)
{
    int i;
    for (i = 0; i < NSTUB && stub[i].name && strcmp(stub[i].name, name); i++)
        ;
    if (i < NSTUB)
        stub[i].name = name, stub[i].n++, stub[i].readback = readback;
}

static void world_step(void);
static void lab_dg_step(void);
/* replay: the console's world_hold held the player this frame (trace flag 4: a block or collision tile still loading
 * there). The Lab never waits for data, so it takes the hold from the trace (link option --wrap=world_hold). */
static int lab_held;
static const float *lab_cam;  /* replay (trace version 3): the frame's eye and target, else NULL */
/* replay (trace version 3 with NAME.enemies): the enemy types the console had loaded per frame ("FRAME T NAME..."
 * lines); enemy_load_gate lets a type load only on a frame the console had it (its loads also wait for RAM room) */
static char **lab_types;
static unsigned lab_ntypes;
static int lab_type_gate(const char *key)
{
    const char *l = frame < lab_ntypes ? lab_types[frame] : NULL;
    size_t n = strlen(key);
    for (const char *p = l; p && (p = strchr(p, ' ')) != NULL; p++)
        if (!strncmp(p + 1, key, n) && (p[1 + n] == ' ' || p[1 + n] == 0))
            return 1;
    return 0;
}
static void load_types(const char *trace)
{
    char path[600], line[1 << 12];
    snprintf(path, sizeof path, "%s.enemies", trace);
    FILE *f = fopen(path, "r");
    if (!f)
        return;
    while (fgets(line, sizeof line, f)) {
        unsigned fr;
        int k;
        if (sscanf(line, "%u T%n", &fr, &k) != 1 || line[k - 1] != 'T')
            continue;
        if (fr >= lab_ntypes) {
            unsigned n = fr + 1024;
            lab_types = realloc(lab_types, n * sizeof *lab_types);
            memset(lab_types + lab_ntypes, 0, (n - lab_ntypes) * sizeof *lab_types);
            lab_ntypes = n;
        }
        line[strcspn(line, "\n")] = 0;
        lab_types[fr] = strdup(line + k);  /* " NAME NAME ..." */
    }
    fclose(f);
    enemy_load_gate = lab_type_gate;
}
int __real_world_hold(const float *feet);
int __wrap_world_hold(const float *feet) { return __real_world_hold(feet) || lab_held; }
/* frame.h frame_clock: the simulation clock in EE ticks, by frames (option fixeddt's clock on the console) */
static unsigned lab_clock;
unsigned frame_clock(void) { return lab_clock; }
/* frame.h frame_budget_clock / frame_det_work with fixeddt: the frame's clock plus the work reported this frame */
static unsigned lab_work;
unsigned frame_budget_clock(void) { return lab_clock + lab_work; }
void frame_det_work(unsigned t) { lab_work += t; }

static int boot(const char *root, const char *area, const char *script)
{
    lab_root = strdup(root);
    lab_area = strdup(area);
    char test_arg[600];
    char *argv[3] = {"lab", "save=off", NULL};
    if (script) {  /* main.c's order: the script first (its options pick the save device), then the save */
        snprintf(test_arg, sizeof test_arg, "test=%s", script);
        argv[1] = test_arg;
        lab_noenemies = (test_init(2, argv) & TEST_NOENEMIES) != 0;
        if (!test_active())
            return printf("error script %s\n", script), 0;
    }
    if (!gamedata_init())
        return printf("error gamedata\n"), 0;
    items_init();
    save_boot(2, argv, area);  /* flags + progress: a new game unless the script's "option save host" finds one */
    chrstat_boot();
    Pack pk;
    unsigned msize = 0;
    void *model_blob = pack_open(&pk, PACK_ROOT "c0000.pak") ? pack_load(&pk, "model.bin", &msize) : NULL;
    pack_close(&pk);
    if (!model_init(model_blob))
        return printf("error model\n"), 0;
    weapres_init(NULL);  /* the equipped weapons: their hit dummies (src/weapres.c) */
    /* main.c's boot of the area: the world table, the boot block's collision, breakables, events, world items, the
     * other blocks' types */
    int world = world_init(area);
    char path[128];
    snprintf(path, sizeof path, PACK_ROOT "%s.pak", area);
    void *col = NULL, *obj = NULL, *ev = NULL, *evc = NULL, *enemy_blob = NULL, *lua = NULL, *dgb = NULL;
    unsigned lua_size = 0, enemy_size = 0, obj_size = 0, dg_size = 0;
    if (pack_open(&pk, path)) {
        col = pack_load(&pk, "collision.bin", NULL);
        dgb = pack_load(&pk, "dg.bin", &dg_size);
        enemy_blob = pack_load(&pk, "enemies.bin", &enemy_size);
        lua = pack_load(&pk, "ai.lua0", &lua_size);
        obj = pack_load(&pk, "objects.bin", &obj_size);
        ev = pack_load(&pk, "events.bin", NULL);
        evc = pack_load(&pk, "evcommon.bin", NULL);
    }
    pack_close(&pk);
    if (world)
        world_boot_map(), world_stream_open();
    if (!col || !col_init(col))
        return printf("error collision %s\n", area), 0;
    /* LAB_FEET_H=FILE: a feet-only collision.bin for col_floor_feet (h*: DSR's foot placement rays read it, the port's
     * l*: TECH_DEBT char-23 / combat-15; tools/export_collision.py GAME FILE MAP h with AREA_BLOCK) */
    if (getenv("LAB_FEET_H") && *getenv("LAB_FEET_H")) {
        FILE *f = fopen(getenv("LAB_FEET_H"), "rb");
        long n = f && !fseek(f, 0, SEEK_END) ? ftell(f) : -1;
        void *b = n > 0 ? malloc(n) : NULL;
        if (!b || fseek(f, 0, SEEK_SET) || fread(b, 1, n, f) != (size_t)n || !col_feet_load(b))
            return printf("error feet collision %s\n", getenv("LAB_FEET_H")), 0;
        fclose(f);
    }
    dg_init(dgb, dg_size, map_chunk_count(), (unsigned)col_tris());  /* (main.c: the boot block's draw groups) */
    if (!lab_noenemies)  /* (main.c: "option noenemies" places no enemy roster) */
        enemy_init(NULL, enemy_blob, enemy_size, lua, (int)lua_size);
    objects_init(NULL, obj, obj_size);
    if (ev && event_init(evc))
        event_block_on(0, ev);
    pickup_init(NULL, NULL, 0);
    world_systems(NULL);
    combat_sweep_hook = objects_sweep_hook;
    combat_throw_hook = enemy_throw_try;
    pickup_prompt_player(&pl);  /* (main.c: the Pick up item prompt and "pickup droplot ... here" follow this player) */
    player_init(&pl);
    map_spawn(&pl.pos, &pl.yaw);  /* main.c's boot order: the area's spawn, the saved position, the script */
    pl.on_map = 1;
    save_apply_player(&pl);
    bonfire_init(area);
    world_step();  /* the boot position's blocks (main.c: the first frame's world update, a warp, settles them) */
    return 1;
}

/* frame.c phase_world: the world update, then the same again until everything the feet want is in: the Lab's reads
 * complete at once (lab_stubs.c), so no block, collision or event set is ever "still loading" when simulate runs */
static void world_step(void)
{
    frame_phase = FP_WORLD;
    world_update(&pl.pos.x, dt);
    for (int g = 0; g < 64 && !world_settled(&pl.pos.x); g++) {
        WorldStats w = world_stats;
        world_update(&pl.pos.x, 0);
        if (w.loads == world_stats.loads && w.unloads == world_stats.unloads && w.reading == world_stats.reading &&
            w.loaded == world_stats.loaded)
            break;  /* a wanted block waits for something only time or the player's moving frees (a slot): the
                     * console's own rule, not a read in flight */
    }
    event_reload_end();  /* (as phase_world: a respawn nearby settles no block) */
}

/* frame.c phase_world's draw-group calls (its last ones, every frame from the first): which groups show, so which
 * characters update (drawgrp.c dg_step, dg_player) */
static void lab_dg_step(void)
{
    ColHit h;
    dg_step();
    dg_player(pl.pos, &h);
}

/* frame.c phase_sim_a's enemy_stream, then again until no type the player is near waits for its load (each call does one
 * part of a load: enemy.c job_poll): enemies never arrive late in the Lab */
static void enemy_step(void)
{
    enemy_stream(&pl);
    for (int g = 0; g < 256 && !enemy_stream_settled(); g++)
        enemy_stream(&pl);
}

/* One frame of simulate in frame.c's order: phase_sim_a's player, phase_world's world update, phase_sim_b's objects,
 * events, world items and bonfire (enemies: 1.7c-3) */
static void step(void)
{
    lab_clock += (unsigned)(dt * 294912000.0f);
    lab_work = 0;
    frame_phase = FP_SIM_A;
    player_update(&pl, &in, yaw, dt);
    combat_player_frame(&pl, player_attack_anim(&pl), pl.t, dt);
    event_push_player((float *)&pl.pos, COL_PLAYER_R, COL_PLAYER_H);
    enemy_step();
    cam_follow(&pl, yaw, pitch, dt, 1, &cam_y, &cam_dist, &eye, &target);  /* (the enemies' pose updates read it) */
    if (lab_cam)
        eye = v3(lab_cam[0], lab_cam[1], lab_cam[2]), target = v3(lab_cam[3], lab_cam[4], lab_cam[5]), r_camera(eye, target);
    world_step();
    lab_dg_step();
    frame_phase = FP_SIM_B;
    enemy_update(&pl, dt);
    objects_update(&pl, dt);
    event_update(&pl, dt);
    pickup_update(dt);
    bonfire_update(&pl, dt);
    frame++;
}

static void state_line(void)
{
    printf("state %u %.4f %.4f %.4f %.4f %s\n", frame, pl.pos.x, pl.pos.y, pl.pos.z, pl.yaw, player_state_name(&pl));
    /* LAB_FID=1: one row per frame of the values a recording of the original game (DSR) holds, for comparing the port
     * with such a recording ("rowcols" names the columns once, so a tool binds them by name; the state line itself
     * stays as lab.py compare reads it).
     *   anim / src   the playing action's anim key (-1 none) and who started it: 1 the ESD (what DSR's ChrCtrl+0x400
     *                shows), 2 the engine (events, throws, the large turn, the dash stop), 0 none; its time and length
     *   loco         the locomotion loop's key while moving (-1 standing); moveset: the MoveParam row of the load class
     *   regen        the TAE 225 percent in force (DSR ctx+0x9C)
     *   load         equipment load %, hold: hold style (1 one-handed, 3 two-handed right), lock: locked on,
     *                turning: the large turn on the spot (a00 620) playing
     *   cond         the ESD request layer: the slots set in manipulator +0x84 (T: a slot is set while its button is
     *                down: the press edges and held buttons together), ctx+0x468 (L, buffered), ctx+0xF2 (E, Anim
     *                Cancel), ctx+0x1A0 (B, Key Input), then ctx+0xA0 / +0xA4 / +0x1DC; last, as it holds spaces */
    static int fid = -1, cols;
    if (fid < 0)
        fid = getenv("LAB_FID") && *getenv("LAB_FID") == '1';
    if (!fid)
        return;
    if (!cols++)
        printf("rowcols frame x y z yaw esd0 esd1 anim src anim_t anim_len loco st st_max hp hp_max regen moveset load "
               "hold lock turning cond\n");
    int action = !(pl.state == ST_IDLE || pl.state == ST_MOVE) && pl.anim >= 0;
    const AnimData *an = action ? &anim_tab[pl.anim] : 0;
    int load = chr_stats.valid && chr_stats.equip_max > 0
                   ? (int)(100 * chr_stats.equip_weight / chr_stats.equip_max + 0.5f)
                   : -1;
    /* (move_set's index as its MoveParam row: 16 0 5 10 15 in the first group, 20 more in each next) */
    const int ms = move_set(), set_row = ms / MOVE_CLASSES * 20 + (ms % MOVE_CLASSES ? (ms % MOVE_CLASSES - 1) * 5 : 16);
    printf("row %u %.4f %.4f %.4f %.4f %d %d %d %d %.4f %.4f %d %d %d %d %d %d %d %d %d %d %d", frame, pl.pos.x,
           pl.pos.y, pl.pos.z, pl.yaw, player_esd_state(0), player_esd_state(1), an ? an->key : -1,
           action ? pl.anim_src : 0, an ? pl.t : 0.0f, an ? an->length : 0.0f,
           pl.state == ST_MOVE ? anim_tab[pl.loco].key : -1, pl.stamina, pl.stamina_max, pl.hp, pl.hp_max,
           player_regen_pct(&pl), set_row, load, pl.hold_style, pl.lock != 0, pl.turning);
    static const char tag[4] = {'T', 'L', 'E', 'B'};
    unsigned char t[REQ_SLOTS];
    for (int i = 0; i < REQ_SLOTS; i++)
        t[i] = pl.trig[i] | pl.pad_held[i];
    const unsigned char *arr[4] = {t, pl.latch, pl.req_enable, pl.req_buffer};
    for (int k = 0; k < 4; k++) {
        printf(" %c:", tag[k]);
        int any = 0;
        for (int i = 0; i < REQ_SLOTS; i++)
            if (arr[k][i])
                printf(any++ ? ",%d" : "%d", i);
        if (!any)
            printf("-");
    }
    printf(" a0:%x a4:%x 1dc:%x\n", pl.ctx_a0, pl.ctx_a4, pl.ctx_1dc);
}

/* LAB_POSEDUMP=1: the drawn pose every frame (player_draw run in the Lab: the blend, the guard layer, the twist, the
 * torso aim, the foot placement), for a bone-by-bone diff against the original game's drawn skeleton:
 * "skel FRAME KEY T X Y Z YAW DROP N" (the playing action's anim key and time, -1 / 0 none; the placement with the drop,
 * the drawn yaw, the drop; N bones) then each bone's model-space matrix, 12 floats (player_draw_bones: the position
 * last) */
static void skel_line(void)
{
    static int on = -1;
    if (on < 0)
        on = getenv("LAB_POSEDUMP") && *getenv("LAB_POSEDUMP") == '1';
    /* the drawn pose every frame, as frame.c's: the hits and the bullet launch take its foot placement offset
     * (player_draw_drop) */
    player_draw(&pl);
    if (!on)
        return;
    static float w[MAX_BONES][12];
    float at[4];
    const int n = player_draw_bones(w, at);
    const int action = !(pl.state == ST_IDLE || pl.state == ST_MOVE) && pl.anim >= 0;
    printf("skel %u %d %.4f %.4f %.4f %.4f %.4f %.4f %d", frame, action ? anim_tab[pl.anim].key : -1,
           action ? pl.t : 0.0f, at[0], at[1], at[2], at[3], at[1] - pl.pos.y, n);
    for (int i = 0; i < n; i++)
        for (int j = 0; j < 12; j++)
            printf(" %.4f", w[i][j]);
    printf("\n");
    /* what it blended: the state, the stand / stop clips, the upper-body layer, the locomotion clips (kind:key:t:w) */
    printf("skelx %u state %d idle_t %.3f stand_stop %d stop_anim %d stand_t %.3f ovl %d %.3f blend %.3f nlb %d", frame,
           (int)pl.state, pl.idle_t, pl.stand_stop, pl.stop_anim, pl.stand_t,
           pl.ovl_anim >= 0 ? anim_tab[pl.ovl_anim].key : -1, pl.ovl_t, pl.pose_blend, pl.nlb);
    for (int i = 0; i < pl.nlb; i++)
        printf(" %d:%d:%.3f:%.3f", pl.lb[i].kind, pl.lb[i].kind ? anim_tab[pl.lb[i].anim].key : 0, pl.lb[i].t, pl.lb[i].w);
    printf("\n");
    /* the fade: "skelf FRAME W" then the from pose's and the target's bone positions (model space, 3 floats each) */
    static float fr[MAX_BONES][12], tg[MAX_BONES][12];
    printf("skelf %u %.4f", frame, player_draw_fade(fr, tg));
    for (int i = 0; i < n; i++)
        printf(" %.4f %.4f %.4f", fr[i][9], fr[i][10], fr[i][11]);
    for (int i = 0; i < n; i++)
        printf(" %.4f %.4f %.4f", tg[i][9], tg[i][10], tg[i][11]);
    printf("\n");
}

static void stubs(void)
{
    for (int i = 0; i < NSTUB && stub[i].name; i++)
        printf("stub %s %u %s\n", stub[i].readback ? "readback" : "presentation", stub[i].n, stub[i].name);
}

/* Script mode: frame.c's order for the parts the Lab has (phase_input's script and camera, phase_sim_a's player, the
 * frame's end) */
static void run_script(unsigned max_frames, int states)
{
    dt = frame_det_dt > 0 ? frame_det_dt : 1.0f / 30;  /* (no fixeddt: the console's 30 fps frame) */
    for (frame = 0; test_active() && frame < max_frames; frame++) {
        in = (Input){0};
        unsigned short pressed = test_pad();
        /* "pad" presses go to the UI only (frame.c phase_input: bonfire_input / menu_update), never to the player
         * (the script's input replaces the frame's). The bonfire's menu is game logic (bonfire.c) and runs here; the
         * Start menu does not: Start outside the bonfire fails the script. Select is the debug overlay. */
        int ui = bonfire_input(pressed, pressed, dt);  /* the bonfire's own menu and dialogs (frame.c: before the Start menu) */
        if (!ui && (pressed & PAD_START))
            lab_unsupported("pad start", "the Start menu (UI)");
        else if (!ui && pressed)
            LAB_COUNT("pad (no menu open: no effect)");
        items_step();
        test_input(&in, &pl, &yaw, &pitch, dt, 0);
        cam_input(&pl, &in, &yaw, &pitch, dt);
        {   /* LAB_CAM=1: the camera's yaw / pitch each frame (comparing the port's own camera with a recording's) */
            static int cam = -1;
            if (cam < 0)
                cam = getenv("LAB_CAM") && *getenv("LAB_CAM") == '1';
            if (cam)
                printf("camrow %u %.4f %.4f\n", frame, yaw, pitch);
        }
        test_mb.shot_ack = test_mb.shot_seq;  /* shots: nothing to capture, the host answers at once */
        if (!test_frozen()) {
            unsigned f = frame;
            step();
            frame = f;
            if (getenv("LAB_CAM") && *getenv("LAB_CAM") == '1') {  /* (the camera this frame's follow placed) */
                const V3 c = cam_shown();
                printf("cameye %u %.4f %.4f %.4f\n", frame, c.x, c.y, c.z);
                float lp[3];
                if (pl.lock && player_lock_target(&pl, lp))  /* the lock target's lock point (DSR's lock byte) */
                    printf("locktgt %u %.3f %.3f %.3f\n", frame, lp[0], lp[1], lp[2]);
                float lc[6];
                printf("lockcam %u row %d range %.3f\n", frame, player_lockcam(lc), pl.lock_range);
            }
        } else {
            world_step(), lab_dg_step();  /* (frame.c: the world phase runs on frozen frames too) */
        }
        test_frame_end(&pl, dt, dt, 0, 0, 0, 0, 0);
        save_tick(&pl, dt);
        skel_line();
        if (states) {  /* the frame's state line, as option record's .state log (lab.py run --state), and enemy rows */
            static char eb[1 << 16];
            state_line();
            int en = enemy_trace_lines(eb, sizeof eb, frame);
            for (char *l = eb, *e; l < eb + en; l = e + 1)
                e = strchr(l, '\n'), printf("enemy %.*s\n", (int)(e - l), l);
        }
    }
    if (test_active())
        printf("TEST error lab: still running after %u frames\n", max_frames);
    weapres_report();
    printf("lab frames %u pos %.4f %.4f %.4f yaw %.4f state %s\n", frame, pl.pos.x, pl.pos.y, pl.pos.z, pl.yaw,
           player_state_name(&pl));
    stubs();
    printf("ok\n");
}


static void set_bits(unsigned b)
{
    in.r1 = b & 1, in.circle = b >> 1 & 1, in.r1_held = b >> 2 & 1, in.r2_held = b >> 3 & 1, in.l1_held = b >> 4 & 1;
    in.l2_held = b >> 5 & 1, in.r3 = b >> 6 & 1, in.square = b >> 7 & 1, in.triangle = b >> 8 & 1;
}

static void replay(const char *path)
{
    FILE *f = fopen(path, "rb");
    unsigned h[6] = {0};
    if (!f || fread(h, 4, 5, f) != 5 || h[0] != 0x54525344 || (h[1] != 2 && h[1] != 3) || h[4] > 256 || h[4] < 64 ||
        (h[1] >= 3 && fread(h + 5, 4, 1, f) != 1)) {
        printf("error trace %s\n", path);
        if (f)
            fclose(f);
        return;
    }
    unsigned char r[256];
    int first = 1;
    if (h[1] >= 3)
        load_types(path);
    static char ebuf[1 << 16];
    while (fread(r, h[4], 1, f) == 1) {
        const unsigned *u = (const unsigned *)r;
        const float *x = (const float *)r;
        frame = u[0], dt = x[1];
        in = (Input){0};
        in.raw_x = x[2], in.raw_y = x[3], in.cx = x[4], in.cy = x[5];  /* the left stick as read: the pad's dead zone */
        input_move(in.raw_x, in.raw_y, &in.mx, &in.my);                 /* as on the console */
        set_bits(u[6]);
        in.dpad = (int)u[7];
        yaw = x[8], pitch = x[9];
        if (u[10] & 1 || first)  /* moved since the last frame (a test spawn, a warp), or the start: as recorded */
            pl.pos = v3(x[11], x[12], x[13]), pl.yaw = x[14], pl.stand_serial++;  /* (the console's player_stand) */
        lab_held = (u[10] & 4) != 0;  /* the console's world held the player (streaming): the Lab holds it the same */
        /* version 3: the camera as the console's simulate read it (cam_follow's own result is replaced) */
        lab_cam = h[1] >= 3 ? x + 15 : NULL;
        if (!(u[10] & 2))  /* (frozen frames run no simulate; frame.c's world phase runs on them all the same) */
            step();
        else
            world_step(), lab_dg_step();
        player_draw(&pl);  /* (frame.c draws every frame: the hits take its foot placement offset, player_draw_drop) */
        lab_held = 0;
        first = 0;
        frame = u[0];  /* (the .state log names the frame the input belongs to) */
        state_line();
        if (h[1] >= 3)  /* the draw-group state as the frame left it (record word 21: lab.py compares) */
            printf("dg %u %u\n", frame, dg_state_hash());
        int en = enemy_trace_lines(ebuf, sizeof ebuf, frame);  /* (the format of option record's NAME.enemies) */
        for (char *l = ebuf, *e; l < ebuf + en; l = e + 1) {
            e = strchr(l, '\n');
            printf("enemy %.*s\n", (int)(e - l), l);
        }
    }
    fclose(f);
}

int main(int argc, char **argv)
{
    char line[512];
    setvbuf(stdout, NULL, _IOLBF, 0);
    int script = argc >= 4 && strcmp(argv[3], "noenemies");
    lab_noenemies = argc >= 4 && !script;  /* `lab ROOT AREA noenemies`: a replay of a trace recorded without enemies */
    if (argc >= 3 && !boot(argv[1], argv[2], script ? argv[3] : NULL))
        return 1;
    if (script) {
        run_script(argc >= 5 && atoi(argv[4]) > 0 ? (unsigned)atoi(argv[4]) : 30 * 60 * 30,
                   argc >= 6 && !strcmp(argv[5], "states"));
        return 0;
    }
    while (fgets(line, sizeof line, stdin)) {
        char cmd[32], a[256];
        float v[6];
        if (sscanf(line, "%31s", cmd) != 1)
            continue;
        const char *rest = line + strlen(cmd) + (line[strlen(cmd)] ? 1 : 0);
        if (!strcmp(cmd, "boot") && sscanf(rest, "%255s %31s", a, cmd) == 2)
            printf(boot(a, cmd, NULL) ? "ok\n" : "");
        else if (!strcmp(cmd, "spawn") && sscanf(rest, "%f %f %f %f", v, v + 1, v + 2, v + 3) == 4)
            pl.pos = v3(v[0], v[1], v[2]), pl.yaw = v[3], pl.stand_serial++, printf("ok\n");  /* (feet afresh) */
        else if (!strcmp(cmd, "cam") && sscanf(rest, "%f %f", v, v + 1) == 2)
            yaw = v[0], pitch = v[1], printf("ok\n");
        else if (!strcmp(cmd, "stick") && sscanf(rest, "%f %f", v, v + 1) == 2)
            in.raw_x = v[0], in.raw_y = v[1], input_move(v[0], v[1], &in.mx, &in.my), printf("ok\n");
        else if (!strcmp(cmd, "input") && sscanf(rest, "%f %f %f %f %f", v, v + 1, v + 2, v + 3, v + 4) == 5)
            in.raw_x = v[0], in.raw_y = v[1], input_move(v[0], v[1], &in.mx, &in.my), in.cx = v[2], in.cy = v[3],
            set_bits((unsigned)v[4]), printf("ok\n");
        else if (!strcmp(cmd, "fixeddt") && sscanf(rest, "%f", v) == 1)
            dt = v[0] / 1000.0f, printf("ok\n");
        else if (!strcmp(cmd, "step")) {
            int n = atoi(rest);
            for (int i = 0; i < (n > 0 ? n : 1); i++)
                step(), player_draw(&pl);  /* (as frame.c: the drawn pose after the simulate, every frame) */
            state_line();
        } else if (!strcmp(cmd, "replay") && sscanf(rest, "%255s", a) == 1)
            replay(a), printf("ok\n");
        else if (!strcmp(cmd, "read"))
            state_line();
        else if (!strcmp(cmd, "stubs")) {
            for (int i = 0; i < NSTUB && stub[i].name; i++)
                printf("stub %s %u %s\n", stub[i].readback ? "readback" : "presentation", stub[i].n, stub[i].name);
            printf("ok\n");
        } else if (!strcmp(cmd, "quit"))
            break;
        else
            printf("error unknown %s\n", cmd);
    }
    return 0;
}
