/* In-ELF test runner: script parser + interpreter, per-frame stats mailbox (testscript.h has the script syntax). */
#define NEWLIB_PORT_AWARE  /* fio calls, as pack.c (same host: device) */
#include <kernel.h>
#include <libpad.h>
#include <fileio.h>
#include <malloc.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "testscript.h"
#include "frame_budget.h"
#include "governor.h"
#include "frame.h"
#include "cvar.h"
#include "fx.h"  /* TEST fx line per shot */
#include "collision.h"
#include "objects.h"
#include "map.h"
#include "vu1.h"
#include "enemy.h"
#include "save.h"
#include "event.h"
#include "menu.h"
#include "gesture.h"
#include "placename.h"
#include "restmenu.h"
#include "rng.h"
#include "loading.h"
#include "combat.h"
#include "hitch.h"
#include "pack.h"
#include "dsrsnd_rpc.h"
#include "sound.h"
#include "ticks.h"
#include "weapres.h"
#include "world.h"

volatile TestMailbox test_mb __attribute__((aligned(64))) = {.magic = 0x4D545354, .version = 2};
int test_god;

enum { C_SPAWN, C_CAM, C_CAMOFF, C_STICK, C_RSTICK, C_CIRCLE, C_R1, C_L1, C_R2, C_L2, C_HIT, C_HITLV, C_HITEL, C_BEHIND, C_FRONT, C_LOCK, C_FX, C_SQUARE, C_DPAD, C_TRIANGLE, C_WAIT, C_FRAMES, C_APPROACH, C_FREEZE, C_STATS, C_PITCH,
       C_SHOT, C_LOG, C_LOOP, C_END, C_GAME, C_EV, C_KILL, C_PAD, C_PADHOLD, C_LOADSCR, C_PARK, C_PICKUP, C_MENU, C_REST, C_GESTURE, C_PLACE, C_LOADED, C_SND, C_TAPE, C_AI,
       C_CHRWARP, C_CHRDROP, C_CHRKILL, C_CHRHP, C_CHRACT, C_CHRY, C_CHRREQ, C_CHRIS, C_CHRAI, C_CHRDICE, C_SETTLE };

#define DICE_MAX 8
static struct { int n; unsigned a, b; } dice[DICE_MAX];  /* chrdice */
static int ndice, dice_t;

/* "spawn x y z" without a yaw keeps the facing: a finite sentinel marks it, not NaN. The EE FPU has no NaN (its bits
 * read as a huge finite value), so a NaN marker would pass for the yaw, and wrap() (vmath.h) never ends on it */
#define SPAWN_KEEP_YAW 1e30f
#define SETTLE_FRAMES 10  /* in a row: a block that has just come in places its enemies a frame later */
#define SETTLE_MAX 1800

typedef struct {
    unsigned short op, line;
    float a[4];
    char *text;  /* shot name / log text / "obj" for approach */
} Cmd;

/* The idle demo (was DEMO[] in main.c): walk, run, R1 combo, roll, dash, backstep. A Circle tap released with the
 * stick centred is a backstep (ESD slot 10), with the stick held a roll (slot 15). */
static const char demo_script[] =
    "wait 1\nstick 0 0.4\nwait 2\nstick 0.3 1\nwait 2\nstick 0 0\nr1\nwait 0.95\nr1\nwait 0.85\nr1\nwait 1.65\n"
    "stick 0 1\ncircle 1\nwait 0.15\nstick 0 0\ncircle 0\nwait 1.5\nstick -0.5 1\ncircle 1\nwait 2.5\n"
    "stick 0 0\ncircle 0\nrstick 0.6 0\nwait 1\nrstick 0 0\nstick 1 0\ncircle 1\nwait 0.15\ncircle 0\nwait 0.1\n"
    "stick 0 0\nwait 0.9\nr1\nwait 2.05\nloop\n";

typedef struct {
    Cmd *cmd;
    int n, pc;
    float t;        /* time in the current wait / approach */
    int frames;     /* frames in the current frames-wait */
    int settled;    /* frames in a row that everything was in (settle) */
    Input held;     /* sticks / Circle held between commands */
    int cam_on;
    float cam_yaw, cam_pitch;
    int done;
} Prog;

static Prog script, demo;
static int frozen, shot_wait, skipmiss;


static char *dupstr(const char *s, int n)
{
    char *d = malloc(n + 1);
    memcpy(d, s, n);
    d[n] = 0;
    return d;
}

static unsigned short pad_pending;  /* "pad" presses for main.c's next frame */
static unsigned short pad_down;     /* "padhold" */

/* "pad" button names -> libpad bits */
static int pad_mask(const char *s, int line)
{
    static const struct { const char *name; int bit; } names[] = {
        {"start", PAD_START}, {"select", PAD_SELECT}, {"cross", PAD_CROSS}, {"circle", PAD_CIRCLE},
        {"square", PAD_SQUARE}, {"triangle", PAD_TRIANGLE}, {"up", PAD_UP}, {"down", PAD_DOWN}, {"left", PAD_LEFT},
        {"right", PAD_RIGHT}, {"l1", PAD_L1}, {"r1", PAD_R1}, {"l2", PAD_L2}, {"r2", PAD_R2},
        {"l3", PAD_L3}, {"r3", PAD_R3},
    };
    int mask = 0, n;
    char w[16];
    while (sscanf(s, " %15s%n", w, &n) == 1) {
        unsigned k;
        for (k = 0; k < sizeof names / sizeof names[0] && strcmp(w, names[k].name); k++)
            ;
        if (k == sizeof names / sizeof names[0])
            printf("TEST error line %d: unknown pad button '%s'\n", line, w);
        else
            mask |= names[k].bit;
        s += n;
    }
    return mask;
}

/* Parses text (modified in place) into p; returns option bits */
static int parse(Prog *p, char *text)
{
    static const struct { const char *name; int op, args; } ops[] = {
        {"spawn", C_SPAWN, 4}, {"cam", C_CAM, 2},   {"stick", C_STICK, 2}, {"rstick", C_RSTICK, 2},
        {"circle", C_CIRCLE, 1}, {"r1", C_R1, 0}, {"l1", C_L1, 1}, {"r2", C_R2, 0}, {"l2", C_L2, 0},
        {"lock", C_LOCK, 0},
        {"square", C_SQUARE, 0},
        {"triangle", C_TRIANGLE, 0},  /* one Triangle press: two-hand toggle */
        {"dpad", C_DPAD, 1},  /* dpad <1 up, 2 down, 4 left, 8 right>: one press */  /* one Square press: use the quick item */
        /* fx <0 the player, 1 the nearest enemy> <row, -row off, 0 list>: a SpEffect; fx 3 <row, 0 none>: what a `hit` brings */
        {"fx", C_FX, 2},
        {"behind", C_BEHIND, 1},  /* behind <m>: the player that far behind the nearest living enemy, same facing */
        {"front", C_FRONT, 1},  /* front <m> [DEG]: the player that far in front of the nearest living enemy, facing it, or DEG off it */
        {"hit", C_HIT, 2},  /* hit <physical attack> <stamina damage>: an enemy hit from 1 m in front that no guard repels */
        {"hitel", C_HITEL, 3},  /* hitel <magic> <fire> <lightning attack>: the same, elemental damage alone */
        {"hitlv", C_HITLV, 3},  /* hitlv <physical attack> <stamina damage> <AtkParam dmgLevel>: the same at that level */   {"wait", C_WAIT, 1},   {"frames", C_FRAMES, 1},
        {"ai", C_AI, 1},  /* ai 0: every character's logic off (enemy_ai_all_off, DSR's ChrDbg AllNoUpdateAI) */
        {"approach", C_APPROACH, 3}, {"freeze", C_FREEZE, 1}, {"pitch", C_PITCH, 1}, {"stats", C_STATS, 0}, {"shot", C_SHOT, 0},
        {"log", C_LOG, 0}, {"loop", C_LOOP, 0}, {"end", C_END, 0},
        {"park", C_PARK, 0},  /* warm start (tools/warmstate.py): wait here for the next script from the host */
        {"kill", C_KILL, 0},
        {"chrwarp", C_CHRWARP, 0},  /* chrwarp X0 Y0 Z0 X Y Z [YAW]: the enemy nearest (X0, Y0, Z0), within 6 m, moved to X Y Z */
        {"chrdrop", C_CHRDROP, 0},  /* chrdrop X0 Y0 Z0 X Y Z [YAW]: as chrwarp, left in the air at X Y Z to fall */
        {"chrkill", C_CHRKILL, 3},  /* chrkill X Y Z: the living enemy nearest it dies (within 0.5 m across) */
        {"chrhp", C_CHRHP, 4},  /* chrhp X Y Z HP: the living enemy nearest it gets HP (damage tests: many hits) */
        {"chry", C_CHRY, 4},  /* chry X Z MIN MAX: the living enemy nearest (X, MIN, Z), within 0.5 m across, stands in [MIN, MAX] */
        {"chract", C_CHRACT, 4},  /* chract X Y Z ANIM: the living enemy there starts action ANIM (a DSR take's attack) */
        /* chrreq X Y Z ANIM: the AI of the living enemy there asks for ANIM (with "ai 0"): 9910 its guard, held until the
         * next chrreq (-1: nothing); an attack, once. Its animation, place and stamina are logged every frame from then on */
        {"chrreq", C_CHRREQ, 4},
        {"chris", C_CHRIS, 4},  /* chris X Y Z ANIM: the living enemy there plays ANIM */
        /* chrai X Y Z A B (after "ai 0"): the living enemy there thinks, it alone, from nothing and on the random
         * generator's state A B (hex), as a live DSR take starts; every frame and every number drawn logged. Then "away": its
         * home is left where the map has it, not moved along */
        {"chrai", C_CHRAI, 0},
        /* chrdice N A B, after chrai: N frames on the generator's state is A B, as DSR's was (checked when it comes) */
        {"chrdice", C_CHRDICE, 0},
        {"loadscreen", C_LOADSCR, 1},  /* the loading screen held open for n s (src/loading.c), for screenshots */
        {"padhold", C_PADHOLD, 0},
        {"pad", C_PAD, 0},  /* one press of the named buttons (menus, bonfire): test_pad() */  /* player HP below 0, as EMEVD's kill of the player (event.c OP_KILL): ESD death, respawn */
        /* game state (save.c save_test_cmd): event flags, souls, items, stats, equipment, checks, save / load */
        {"flag", C_GAME, 0}, {"flags", C_GAME, 0}, {"souls", C_GAME, 0}, {"humanity", C_GAME, 0}, {"item", C_GAME, 0}, {"check", C_GAME, 0},
        {"save", C_GAME, 0}, {"load", C_GAME, 0}, {"wipe", C_GAME, 0}, {"stat", C_GAME, 0}, {"equip", C_GAME, 0},
        {"dur", C_GAME, 0},  /* dur ID n: the held weapon id at durability n (save.c) */
        /* EMEVD runtime (event.c event_test_cmd): action, expect flag / obj / hit / treasure / x / y / z, warp, trace */
        {"ev", C_EV, 0},
        /* world items (pickup.c pickup_test_cmd): drop NPC X Y Z, expect drops / dialog / shines N, summary */
        {"pickup", C_PICKUP, 0},
        /* menus (menu.c menu_test_cmd): go ITEM, at MODE ITEM ROW, qty N, ask N, ok N, row N, can OPTION N */
        {"menu", C_MENU, 0},
        {"rest", C_REST, 0},  /* the bonfire's (restmenu.c restmenu_test_cmd) */
        {"gesture", C_GESTURE, 0},  /* the gesture bar's (gesture.c gesture_test_cmd) */
        {"settle", C_SETTLE, 0},  /* settle [R]: until the map, the enemies within R m (10) and the held weapons are in */
        {"loaded", C_LOADED, 0},  /* until no loading screen, nor the black it leaves in, is before the game */
        {"place", C_PLACE, 0},  /* place ID: the place name on the screen, 0 none (placename.c) */
        {"snd", C_SND, 0},  /* TEST snd line: sound.c counters (events started / not found / dropped), for muted runs */
        {"tape", C_TAPE, 0},  /* tape FILE [cam]: a recorded Input per frame (frame.c record format), below */
    };
    int opts = 0, cap = 0, line = 0;
    memset(p, 0, sizeof *p);
    enemy_ai_all(1), player_lock_auto = 0;  /* ("ai 0" and "option autolock" hold for their own script only) */
    for (char *s = text; *s;) {
        char *e = s;
        while (*e && *e != '\n')
            e++;
        char *next = *e ? e + 1 : e;
        *e = 0;
        line++;
        char *h = strchr(s, '#');
        if (h)
            *h = 0;
        char word[16];
        int used = 0;
        if (sscanf(s, " %15s%n", word, &used) == 1) {
            char *rest = s + used;
            while (*rest == ' ' || *rest == '\t')
                rest++;
            int len = strlen(rest);
            while (len && (rest[len - 1] == '\r' || rest[len - 1] == ' '))
                rest[--len] = 0;
            if (!strcmp(word, "option")) {
                opts |= !strcmp(rest, "noenemies") ? TEST_NOENEMIES : !strcmp(rest, "hud") ? TEST_HUD
                      : !strcmp(rest, "holes") ? TEST_HOLES : !strcmp(rest, "demo") ? TEST_DEMO
                      : !strcmp(rest, "objafterfx") ? TEST_OBJ_AFTER_FX : 0;
                skipmiss |= !strcmp(rest, "skipmiss");
                if (!strncmp(rest, "autolock ", 9))
                    player_lock_auto = atoi(rest + 9) != 0;  /* DSR's auto lock-on option (player.c) */
                test_god |= !strcmp(rest, "god");
                if (!strncmp(rest, "save ", 5))
                    save_select(rest + 5);  /* "option save mc|host [name]": saves on in this run (save.h) */
                /* determinism (frame.h, Polaris 1.7a): "option fixeddt MS", "option seed N", "option record PATH" */
                if (!strncmp(rest, "fixeddt ", 8))
                    frame_det_dt = (float)atof(rest + 8) / 1000.0f, frame_det_buffers();  /* (frame.h) */
                if (!strncmp(rest, "seed ", 5))
                    frame_det_seed = (unsigned)atoi(rest + 5), frame_det_seeded = 1, srand(frame_det_seed);
                if (!strncmp(rest, "record ", 7))
                    frame_det_record(rest + 7);
                if (!strncmp(rest, "set ", 4)) {  /* "option set NAME VALUE": a runtime switch (cvar.h) */
                    char nm[32];
                    int v;
                    if (sscanf(rest + 4, "%31s %d", nm, &v) == 2 && cvar_set(nm, v))
                        printf("TEST cvar %s %d\n", nm, v);
                    else
                        printf("TEST error line %d: option %s: not a runtime switch (src/cvar.h)\n", line, rest);
                }
            } else {
                unsigned k;
                for (k = 0; k < sizeof ops / sizeof ops[0] && strcmp(word, ops[k].name); k++)
                    ;
                if (k == sizeof ops / sizeof ops[0]) {
                    printf("TEST error line %d: unknown command '%s'\n", line, word);
                } else {
                    if (p->n == cap) {
                        cap = cap ? cap * 2 : 64;
                        p->cmd = realloc(p->cmd, cap * sizeof *p->cmd);
                    }
                    Cmd *c = &p->cmd[p->n++];
                    memset(c, 0, sizeof *c);
                    c->op = ops[k].op;
                    c->line = line;
                    c->a[3] = c->op == C_SPAWN ? SPAWN_KEEP_YAW : NAN;  /* spawn without yaw keeps the facing */
                    if (c->op == C_CAM && !strcmp(rest, "off"))
                        c->op = C_CAMOFF;
                    else if (c->op == C_SHOT || c->op == C_LOG || c->op == C_EV || c->op == C_PICKUP || c->op == C_MENU || c->op == C_REST || c->op == C_GESTURE || c->op == C_PLACE || c->op == C_TAPE
                             || c->op == C_CHRWARP || c->op == C_CHRDROP || c->op == C_CHRAI
                             || c->op == C_CHRDICE)
                        c->text = dupstr(rest, len);
                    else if (c->op == C_GAME)  /* the whole line: 8-digit flag ids do not fit a float */
                        c->text = dupstr(s + used - strlen(word), rest + len - (s + used - strlen(word)));
                    else if (c->op == C_PAD || c->op == C_PADHOLD)
                        c->a[0] = pad_mask(rest, line);
                    else if (c->op == C_APPROACH && !strncmp(rest, "obj", 3)) {
                        c->text = "obj";
                        sscanf(rest + 3, "%f %f", &c->a[2], &c->a[3]);
                    } else {
                        int got = sscanf(rest, "%f%*[ ,]%f%*[ ,]%f%*[ ,]%f", &c->a[0], &c->a[1], &c->a[2], &c->a[3]);
                        if (ops[k].args && got < (ops[k].args > 3 ? 3 : ops[k].args))
                            printf("TEST error line %d: '%s' needs %d numbers\n", line, word, ops[k].args);
                    }
                }
            }
        }
        s = next;
    }
    return opts;
}

/* Reads and parses a script file into `script`; returns its option bits, or -1 (error printed) */
static int load_script(const char *full)
{
    int fd = fioOpen(full, O_RDONLY);
    if (fd < 0) {
        printf("TEST error: cannot open %s\n", full);
        return -1;
    }
    int size = fioLseek(fd, 0, SEEK_END);
    fioLseek(fd, 0, SEEK_SET);
    char *text = malloc(size + 1);
    int got = text ? fioRead(fd, text, size) : -1;
    fioClose(fd);
    if (got != size) {
        printf("TEST error: read %s\n", full);
        free(text);
        return -1;
    }
    text[size] = 0;
    free(script.cmd);  /* a warm start's second script (the parked one's shot / log strings stay: a few bytes) */
    int opts = parse(&script, text);  /* shot / log strings are copies; text is only scanned */
    free(text);
    printf("TEST script %s: %d commands, options 0x%x\n", full, script.n, opts);
    return opts;
}

int test_init(int argc, char **argv)
{
    char tmp[sizeof demo_script];
    memcpy(tmp, demo_script, sizeof tmp);
    parse(&demo, tmp);  /* demo has no strings that outlive tmp (no shot / log) */
    printf("TEST mailbox 0x%08x size %d\n", (unsigned)&test_mb, (int)sizeof test_mb);
    const char *path = 0;
    for (int i = 1; i < argc; i++)
        if (!strncmp(argv[i], "test=", 5))
            path = argv[i] + 5;
    if (!path)
        return 0;
    char full[128];
    snprintf(full, sizeof full, "%s%s", strchr(path, ':') ? "" : "host:", path);
    int opts = load_script(full);
    if (opts < 0)
        return 0;
    test_mb.state = script.n ? 1 : 0;
    cvar_log();
    return opts;
}

int test_active(void) { return script.n && !script.done; }
int test_frozen(void) { return frozen || shot_wait; }
int test_cam_held(void) { return test_active() && script.cam_on; }

/* Returns 0 when there is no collision floor under the point */
static int teleport(Player *pl, float x, float y, float z, float yaw)
{
    ColHit h;
    /* a given height the player's ground sweep holds (its 0.32 m sphere, pxproxy.c, on an edge with the centre past
     * it: DSR's own position from a recording) stands; else the floor under the point */
    int ok = col_sphere_floor(x, z, y + 0.1f, y - 0.1f, COL_PLAYER_R * 0.8f, COL_SOLID, &h) ||
             col_floor(x, z, y + 3, y - 10, COL_SOLID, &h);
    pl->pos = v3(x, ok ? h.y : y, z);
    if (yaw != SPAWN_KEEP_YAW)
        pl->yaw = yaw;
    player_stand(pl);  /* a new leg: nothing of the last one (a dash, its stop, a fall) carries over */
    pl->fall_y0 = pl->pos.y;
    printf("TEST spawn %.2f %.2f %.2f floor %s %.2f\n", x, y, z, ok ? "hit" : "MISS", pl->pos.y);
    return ok;
}

/* frame times (dt_real) in 2 ms bins, the last bin = 126 ms and over: this segment and the whole run, for the
 * "TEST frames" lines (median, p90, share over 34 ms = below 30 fps) */
#define FT_BINS 64
static unsigned ft_seg[FT_BINS], ft_all[FT_BINS];
static void ft_print(const char *name, const unsigned *h)
{
    unsigned n = 0, over = 0, acc = 0;
    int p50 = -1, p90 = -1;
    for (int i = 0; i < FT_BINS; i++)
        n += h[i], over += i >= 17 ? h[i] : 0;  /* bin 17 = 34..36 ms */
    for (int i = 0; i < FT_BINS && n; i++) {
        acc += h[i];
        if (p50 < 0 && 2 * acc >= n)
            p50 = 2 * i + 1;
        if (p90 < 0 && 10 * acc >= 9 * n)
            p90 = 2 * i + 1;
    }
    printf("TEST frames %s n %u p50 %d p90 %d over34 %u pct %u\n", name, n, p50, p90, over, n ? over * 100 / n : 0);
}

/* Budget passes per shot (budget doc "Frame time budget (final)", tools/budget.py): each frame's section times from
 * hitch_acc in PB_BIN ms bins, p50 / p90 per pass and the frame's p99 on the "TEST passes" line, with the drive's
 * counters over the segment (ISO runs; dsrsnd_rpc.h SndDiscStat) */
enum { PB_MAP, PB_CHR, PB_FX, PB_LOGIC, PB_WORLD, PB_VUW, PB_FRAME, PB_N };
static const char *const pb_name[PB_N] = {"map", "chr", "fxhud", "logic", "world", "vuw", "frame"};
#define PB_BINS 256
#define PB_BIN 0.25f  /* ms: up to 64 ms, the last bin above */
static unsigned short pb_hist[PB_N][PB_BINS];
static unsigned short pb_busy[PB_BINS];  /* the frame's EE busy time (hitch_busy_ms: the frame minus its vsync waits) */
static unsigned pb_run, pb_run_max;  /* frames in a row at or over FB_OVER_MS (missed vsyncs), now and the longest */
static float pb_frame_max;  /* the segment's worst frame (the histogram tops out at 64 ms) */
static unsigned pb_gov[4];  /* frames at each governor level (governor.c) */
static float pb_secs;
static SndDiscStat pb_disc0;

static float pb_pct(const unsigned short *h, unsigned n, unsigned pct)
{
    unsigned acc = 0;
    for (int i = 0; i < PB_BINS; i++)
        if (100 * (acc += h[i]) >= pct * n)
            return (i + 1) * PB_BIN;  /* the bin's upper edge */
    return PB_BINS * PB_BIN;
}

static void pb_frame(float frame_ms)
{
    const float k = 1.0f / 294912.0f;
    unsigned chr = hitch_acc[HS_CHR] - hitch_acc[HS_FX] - hitch_acc[HS_HUD];  /* (the debug overlay counts nowhere) */
    float v[PB_N] = {hitch_acc[HS_MAP] * k, chr * k, (hitch_acc[HS_FX] + hitch_acc[HS_HUD] - hitch_acc[HS_DBG]) * k,
                     (hitch_acc[HS_PRE] + hitch_acc[HS_LOGIC]) * k, (hitch_acc[HS_WORLD] + hitch_acc[HS_SND]) * k,
                     hitch_acc[HS_WAIT] * k, frame_ms};
    for (int i = 0; i < PB_N; i++) {
        int b = v[i] < 0 ? 0 : (int)(v[i] / PB_BIN);
        b = b >= PB_BINS ? PB_BINS - 1 : b;
        if (pb_hist[i][b] < 0xFFFF)
            pb_hist[i][b]++;
    }
    int b = hitch_busy_ms < 0 ? 0 : (int)(hitch_busy_ms / PB_BIN);
    b = b >= PB_BINS ? PB_BINS - 1 : b;
    if (pb_busy[b] < 0xFFFF)
        pb_busy[b]++;
    pb_secs += frame_ms * 0.001f;
    if (hitch_load_frame) {  /* a loading screen (hold, warp): a settle, not a stutter (FB_FRAME_MAX_MS) */
        pb_run = 0;
    } else {
        pb_run = frame_ms >= FB_OVER_MS ? pb_run + 1 : 0;
        pb_run_max = pb_run > pb_run_max ? pb_run : pb_run_max;
        pb_frame_max = frame_ms > pb_frame_max ? frame_ms : pb_frame_max;
    }
    pb_gov[gov_level & 3]++;
}

static void pb_print(const char *name)
{
    unsigned n = 0, over = 0;
    for (int b = 0; b < PB_BINS; b++)
        n += pb_hist[PB_FRAME][b], over += b * PB_BIN >= FB_OVER_MS ? pb_hist[PB_FRAME][b] : 0;
    printf("TEST passes %s n %u", name, n);
    for (int i = 0; i < PB_N && n; i++)
        printf(" %s_p50 %.2f %s_p90 %.2f", pb_name[i], pb_pct(pb_hist[i], n, 50), pb_name[i], pb_pct(pb_hist[i], n, 90));
    /* (over34 keeps its name: a stable log key, whatever FB_OVER_MS says) */
    printf(" frame_p99 %.2f over34 %u miss_run %u frame_max %.2f", n ? pb_pct(pb_hist[PB_FRAME], n, 99) : 0, over,
           pb_run_max, (double)pb_frame_max);
    if (n)
        printf(" busy_p50 %.2f busy_p90 %.2f busy_p99 %.2f", pb_pct(pb_busy, n, 50), pb_pct(pb_busy, n, 90),
               pb_pct(pb_busy, n, 99));
    printf(" gov1 %u gov2 %u gov3 %u", n ? pb_gov[1] * 100 / n : 0, n ? pb_gov[2] * 100 / n : 0,
           n ? pb_gov[3] * 100 / n : 0);  /* % of the frames at each governor level */
    printf(" secs %.2f", pb_secs);
    SndDiscStat d;
    if (pack_disc_stats(&d)) {
        const SndDiscStat *a = &pb_disc0;
        unsigned rn = d.lat_n - a->lat_n;
        printf(" media %u disc_kb %u seeks %u far_seeks %u layer_changes %u ee_reads %u wait_avg %u wait_max %u "
               "stream_wait_max %u cache_kb %u cache_hits %u cache_miss %u cache_direct %u drive_ms %u iop_free %u",
               d.media, d.drive_kb - a->drive_kb, d.seeks - a->seeks, d.far_seeks - a->far_seeks,
               d.layer_changes - a->layer_changes, rn, rn ? (d.lat_ms - a->lat_ms) / rn : 0, d.lat_max, d.wait_max_ms,
               d.cache_kb, d.cache_hits - a->cache_hits, d.cache_miss - a->cache_miss,
               d.cache_direct - a->cache_direct, d.drive_ms - a->drive_ms,
               d.iop_free >> 10);
    }
    printf("\n");
}

static void seg_reset(void)
{
    memset(pb_hist, 0, sizeof pb_hist);
    memset(pb_busy, 0, sizeof pb_busy);
    pb_secs = 0;
    pb_run = pb_run_max = 0, pb_frame_max = 0;
    memset(pb_gov, 0, sizeof pb_gov);
    pack_disc_stats(&pb_disc0);
    pack_disc_poll();
    memset(ft_seg, 0, sizeof ft_seg);
    test_mb.seg_frames = 0;
    test_mb.seg_ms_avg = test_mb.seg_ms_max = test_mb.seg_map_max = 0;
    test_mb.seg_ram_min = 0x7FFFFFFF;
    test_mb.seg_chain_map_max = test_mb.seg_chain_chr_max = 0;
}

/* "tape FILE [cam]": one recorded Input per frame from FILE, a trace in option record's format (frame.c
 * record_frame: header DSRT version 2 / 3, then a record a frame: word 2-5 sticks, 6 the Input bits, 7 d-pad presses,
 * 8-9 camera yaw / pitch; words 4-5, the right stick, as read since the follow camera scales it: earlier console
 * recordings hold it through the old 0.18 axis dead zone), resolved as the script's own path (host: unless it names a
 * device). Word 6 bits 9-11 (not written by the recorder) are Cross / Start / Select presses: Cross is DSR's action
 * button (event_action, as main.c's pad read), Start / Select go to main.c's pressed mask as "pad" does. With "cam" the
 * camera takes each frame's yaw / pitch from the tape and the right stick is ignored (a recording of DSR: its own
 * camera, not the port's, turned the stick into movement); without, the right stick turns the port's own camera. The
 * script waits on the tape, one record a frame, and goes on in the frame after the last. The tape gives input only: the
 * recorded dt and flags (frozen frames, a spawn or warp) are not replayed (option fixeddt for the recording's step),
 * the script's held input is replaced by the tape's, and with cam the camera stays where the tape left it. Tapes come
 * from option record (record NAME.trace: host:save/NAME.trace) or from a converter writing the same format. */
typedef struct {
    unsigned char *data;
    unsigned rec, n, i;
} Tape;
static Tape tape;

static int tape_load(const char *name)
{
    char full[160];
    snprintf(full, sizeof full, "%s%s", strchr(name, ':') ? "" : "host:", name);
    int fd = fioOpen(full, O_RDONLY);
    if (fd < 0) {
        printf("TEST error: tape: cannot open %s\n", full);
        return 0;
    }
    int size = fioLseek(fd, 0, SEEK_END);
    fioLseek(fd, 0, SEEK_SET);
    tape.data = size > 24 ? malloc(size) : 0;
    int got = tape.data ? fioRead(fd, tape.data, size) : -1;
    fioClose(fd);
    if (!tape.data || got != size) {  /* (also a failed seek: size -1) */
        printf("TEST error: tape: %s could not be read\n", full);
        free(tape.data);
        tape.data = 0;
        return 0;
    }
    const unsigned *h = (const unsigned *)tape.data;
    unsigned head = got > 24 && h[1] >= 3 ? 24 : 20;
    if (h[0] != 0x54525344 || (h[1] != 2 && h[1] != 3) || h[4] < 64 || h[4] > 256) {
        printf("TEST error: tape: %s is not a trace (DSRT version 2 / 3)\n", full);
        free(tape.data);
        tape.data = 0;
        return 0;
    }
    tape.rec = h[4], tape.n = (unsigned)(size - head) / h[4], tape.i = 0;
    memmove(tape.data, tape.data + head, (size_t)tape.n * tape.rec);
    printf("TEST tape %s: %u frames\n", full, tape.n);
    return 1;
}

/* this frame's record into the script's held input (levels) and mv (one-frame presses); 0 when the tape has ended */
static int tape_frame(Prog *p, Input *mv, int cam)
{
    if (tape.i >= tape.n) {
        free(tape.data);
        tape.data = 0;
        return 0;
    }
    const unsigned *u = (const unsigned *)(tape.data + (size_t)tape.i * tape.rec);
    const float *f = (const float *)u;
    const unsigned b = u[6];
    tape.i++;
    p->held = (Input){0};
    p->held.raw_x = f[2], p->held.raw_y = f[3];  /* the left stick as read, through the pad's dead zone as main.c's */
    input_move(f[2], f[3], &p->held.mx, &p->held.my);
    p->held.circle = b >> 1 & 1, p->held.l1_held = b >> 4 & 1;
    mv->r1 = b & 1, mv->r1_held = b >> 2 & 1, mv->r2_held = b >> 3 & 1, mv->l2_held = b >> 5 & 1;
    mv->r3 = b >> 6 & 1, mv->square = b >> 7 & 1, mv->triangle = b >> 8 & 1, mv->dpad = (int)u[7];
    if (b >> 9 & 1)
        event_action();
    if (b >> 10 & 1)
        pad_pending |= PAD_START;
    if (b >> 11 & 1)
        pad_pending |= PAD_SELECT;
    if (cam)
        p->cam_on = 1, p->cam_yaw = f[8], p->cam_pitch = f[9];
    else  /* (the right stick as read: the camera applies DSR's radial dead zone, cam_input.c) */
        p->held.cx = f[4], p->held.cy = f[5];
    return 1;
}

/* Runs commands until one waits; returns 0 when the program has ended */
static void print_effect(void *user, int id, float left, float tick, int flags)
{
    (void)user;
    printf(" [%d left %.2f tick %.2f%s]", id, left, tick, flags & (SP_NEW | SP_COND | SP_HELD) ? " waits" : "");
}

/* fx: a SpEffect on (row), off (-row) or the list (0) of the player (0) or the nearest live enemy (1) */
static int hit_fx;  /* fx 3 */

static void test_effect(const Player *pl, int who, int row)
{
    CombatChr *c = combat_player();
    float best = 1e9f;
    if (who == 3) {
        hit_fx = row;
        return;
    }
    for (int i = 0; who && i < COMBAT_MAX_CHRS; i++) {
        CombatChr *o = combat_chr(i);
        const float dx = o ? o->pos[0] - pl->pos.x : 0, dz = o ? o->pos[2] - pl->pos.z : 0, d = dx * dx + dz * dz;
        if (o && o != combat_player() && !o->dead && d < best)
            best = d, c = o;
    }
    const int r = row > 0 ? sp_put(c, row, who ? combat_player() : c) : row < 0 ? sp_off(c, -row) : 0;
    printf("TEST fx %d %d: %d; HP %d / %d, gauges %d %d %d %d:", who, row, r, c->hp, c->hp_max,
           c->fx.resist[0] - c->fx.spent[0], c->fx.resist[1] - c->fx.spent[1], c->fx.resist[2] - c->fx.spent[2],
           c->fx.resist[3] - c->fx.spent[3]);
    sp_each(c, print_effect, 0);
    printf("\n");
}

static int step(Prog *p, Input *in, Player *pl, float dt, int is_script)
{
    in->r1 = 0;
    for (int guard = 0; p->pc < p->n && guard < 64; guard++) {
        if (is_script && save_test_busy())  /* stat / equip: wait for the derived values */
            return 1;
        Cmd *c = &p->cmd[p->pc];
        if (is_script)
            test_mb.line = c->line;
        switch (c->op) {
        case C_SPAWN:
            if (!teleport(pl, c->a[0], c->a[1], c->a[2], c->a[3]) && skipmiss) {
                /* "option skipmiss" (autotest): a point outside the build's collision -> on to the next spawn */
                while (p->pc + 1 < p->n && p->cmd[p->pc + 1].op != C_SPAWN && p->cmd[p->pc + 1].op != C_END)
                    p->pc++;
                printf("TEST skip line %d\n", c->line);
            }
            break;
        case C_CAM: p->cam_on = 1, p->cam_yaw = c->a[0], p->cam_pitch = c->a[1]; break;
        case C_CAMOFF: p->cam_on = 0; break;
        case C_PITCH: p->cam_on = 1, p->cam_pitch = c->a[0]; break;  /* yaw as last set (cam / approach) */
        case C_STICK:  /* the pad's stick: through the dead zone as main.c's */
            p->held.raw_x = c->a[0], p->held.raw_y = c->a[1];
            input_move(c->a[0], c->a[1], &p->held.mx, &p->held.my);
            break;
        case C_RSTICK: p->held.cx = c->a[0], p->held.cy = c->a[1]; break;
        case C_CIRCLE: p->held.circle = c->a[0] != 0; break;
        case C_R1: in->r1 = 1, in->r1_held = 1; break;
        case C_L1: p->held.l1_held = c->a[0] != 0; break;  /* l1 1 = hold (guard), l1 0 = release */
        case C_R2: in->r2_held = 1; break;
        case C_LOCK: in->r3 = 1; break;
        case C_SQUARE: in->square = 1; break;
        case C_TRIANGLE: in->triangle = 1; break;
        case C_DPAD: in->dpad = in->dpad_held = (int)c->a[0]; break;
        case C_FX: test_effect(pl, (int)c->a[0], (int)c->a[1]); break;
        case C_L2: in->l2_held = 1; break;
        case C_BEHIND:
        case C_FRONT: {
            float by = 0, pp[3] = {pl->pos.x, pl->pos.y, pl->pos.z};
            V3 bp;
            const float d = c->op == C_FRONT ? -c->a[0] : c->a[0];
            if (enemy_nearest_live(pp, &bp, &by)) {
                pl->pos = v3(bp.x - sinf(by) * d, bp.y, bp.z - cosf(by) * d);
                pl->yaw = c->op == C_FRONT ? by + 3.14159265f + c->a[1] * 0.01745329f : by;
                printf("TEST %s enemy at %.1f %.1f %.1f yaw %.2f\n", c->op == C_FRONT ? "front of" : "behind", bp.x,
                       bp.y, bp.z, by);
            } else {
                printf("TEST error %s: no placed living enemy\n", c->op == C_FRONT ? "front" : "behind");
            }
            break;
        }
        case C_HIT:
        case C_HITLV:
        case C_HITEL: {
            static int win = 0x7F000000;
            CombatAttack atk = {.team = TEAM_ENEMY, .phys = c->a[0], .atk_phys_rate = 1,
                                .damage_level = c->op == C_HITLV ? (int)c->a[2] : 1,
                                .poise_dmg = c->op == C_HITLV ? 1000.0f : 0.0f,  /* (hitlv: through any poise) */
                                .window = win++, .stam_dmg = c->a[1], .repel = 9999, .knock = 0.7f, .fx = {hit_fx}};
            if (c->op == C_HITEL) {
                atk.phys = 0, atk.stam_dmg = 0;
                for (int k = 0; k < 3; k++)
                    atk.el[k] = c->a[k], atk.el_rate[k] = 1;
            }
            atk.src_pos[0] = pl->pos.x + sinf(pl->yaw), atk.src_pos[1] = pl->pos.y, atk.src_pos[2] = pl->pos.z + cosf(pl->yaw);
            combat_apply(combat_player(), &atk);
            break;
        }
        case C_FREEZE: frozen = c->a[0] != 0; break;
        case C_AI: enemy_ai_all(c->a[0] != 0); break;
        case C_STATS: seg_reset(); break;
        case C_LOG: printf("TEST log %s\n", c->text); break;
        case C_SND:
            printf("TEST snd played %u missing %u dropped %u voices %d [%s]\n", snd_stats.played, snd_stats.missing,
                   snd_stats.dropped, snd_stats.voices, player_state_name(pl));
            break;
        case C_GAME: save_test_cmd(c->text, pl); break;
        case C_EV: event_test_cmd(c->text); break;
        case C_PICKUP: pickup_test_cmd(c->text); break;
        case C_MENU: menu_test_cmd(c->text); break;
        case C_REST: restmenu_test_cmd(c->text); break;
        case C_GESTURE: gesture_test_cmd(c->text); break;
        case C_PLACE: placename_test_cmd(c->text); break;
        case C_LOADED:
            if (++p->frames < 4 || loading_covers())  /* (a spawn's screen opens in the frames after it) */
                return 1;
            p->frames = 0;
            break;
        case C_KILL: pl->hp = -1; break;
        case C_CHRWARP:
        case C_CHRDROP: {
            float v[7];
            const int got = sscanf(c->text, "%f %f %f %f %f %f %f", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6]);
            if (got < 6 || !enemy_warp_near(v, v + 3, got == 7, got == 7 ? v[6] : 0, c->op == C_CHRDROP))
                printf("TEST error %s: %s\n", c->op == C_CHRDROP ? "chrdrop" : "chrwarp", c->text);
            break;
        }
        case C_CHRKILL: {  /* the enemy nearest across: moved there by chrwarp, its feet on the floor */
            const float at[3] = {c->a[0], c->a[1], c->a[2]};
            V3 e;
            float ey;
            if (!enemy_nearest_live(at, &e, &ey) || (e.x - at[0]) * (e.x - at[0]) + (e.z - at[2]) * (e.z - at[2]) > 0.25f ||
                !enemy_kill_near(e, 0.1f))
                printf("TEST error chrkill: none near %.2f %.2f %.2f\n", (double)at[0], (double)at[1], (double)at[2]);
            break;
        }
        case C_CHRHP: {
            const float at[3] = {c->a[0], c->a[1], c->a[2]};
            V3 e;
            float ey;
            if (!enemy_nearest_live(at, &e, &ey) || (e.x - at[0]) * (e.x - at[0]) + (e.z - at[2]) * (e.z - at[2]) > 0.25f ||
                !enemy_set_hp_near(e, 0.1f, (int)c->a[3]))
                printf("TEST error chrhp: none near %.2f %.2f %.2f\n", (double)at[0], (double)at[1], (double)at[2]);
            break;
        }
        case C_CHRY: {
            const float at[3] = {c->a[0], c->a[2], c->a[1]};
            V3 e;
            float ey;
            const int found = enemy_nearest_live(at, &e, &ey) &&
                              (e.x - at[0]) * (e.x - at[0]) + (e.z - at[2]) * (e.z - at[2]) <= 0.25f;
            const int ok = found && e.y >= c->a[2] && e.y <= c->a[3];
            printf("TEST chr expect y %.4f %.4f in %.4f .. %.4f: %.4f %s\n", (double)at[0], (double)at[2],
                   (double)c->a[2], (double)c->a[3], found ? (double)e.y : -999.0, ok ? "PASS" : "FAIL");
            break;
        }
        case C_CHRACT: {
            const V3 at = v3(c->a[0], c->a[1], c->a[2]);
            if (!enemy_act_near(at, 0.5f, (int)c->a[3]))
                printf("TEST error chract: none near %.2f %.2f %.2f\n", (double)at.x, (double)at.y, (double)at.z);
            break;
        }
        case C_CHRREQ:
        case C_CHRIS: {
            const V3 at = v3(c->a[0], c->a[1], c->a[2]);
            const int is = enemy_req_near(at, 4.0f, (int)c->a[3], c->op == C_CHRREQ);
            if (is < 0)
                printf("TEST error chrreq: none near %.2f %.2f %.2f\n", (double)at.x, (double)at.y, (double)at.z);
            else if (c->op == C_CHRIS)
                printf("TEST chr expect anim %d: %d %s\n", (int)c->a[3], is, is == (int)c->a[3] ? "PASS" : "FAIL");
            break;
        }
        case C_CHRAI: {
            float v[3];
            unsigned sa, sb;
            if (sscanf(c->text, "%f %f %f %x %x", &v[0], &v[1], &v[2], &sa, &sb) != 5
                || !enemy_think_near(v3(v[0], v[1], v[2]), 4.0f, sa, sb, strstr(c->text, "away") != NULL))
                printf("TEST error chrai: %s\n", c->text);
            pl->idle_t = 1 / 60.0f;  /* (its breathing decides which frame of a near miss hits) */
            dice_t = 0, ndice = 0;
            break;
        }
        case C_CHRDICE:
            if (ndice == DICE_MAX || sscanf(c->text, "%d %x %x", &dice[ndice].n, &dice[ndice].a, &dice[ndice].b) != 3)
                printf("TEST error chrdice: %s\n", c->text);
            else
                ndice++;
            break;
        case C_LOADSCR: loading_show(c->a[0]); break;
        case C_TAPE: {
            char name[128] = "";
            const int cam = sscanf(c->text, "%127s", name) == 1 && strstr(c->text + strlen(name), "cam") != 0;
            if (!tape.data && !tape.i && !tape_load(name))
                break;  /* (error printed) */
            if (tape_frame(p, in, cam))
                return 1;
            tape.i = 0;  /* ended: the next tape command loads again */
            p->held = (Input){0};
            break;
        }
        case C_PAD: pad_pending |= (unsigned short)c->a[0]; break;
        case C_PADHOLD:
            pad_pending |= (unsigned short)c->a[0] & ~pad_down;
            pad_down = (unsigned short)c->a[0];
            break;
        case C_LOOP: p->pc = -1; break;
        case C_PARK:  /* warm start: test_input loads the host's next script (mailbox next / next_seq) */
            if (test_mb.state != 4) {
                test_mb.state = 4;
                printf("TEST parked frame %u\n", test_mb.frame);
            }
            return 1;
        case C_END:
            p->pc = p->n;
            continue;
        case C_WAIT:
            if ((p->t += dt) < c->a[0] - 0.0001f)
                return 1;
            p->t = 0;
            break;
        case C_SETTLE:
            if (!world_settled(&pl->pos.x) || !weapres_held_ready() || !enemy_near_loaded(pl->pos, c->a[0] > 0 ? c->a[0] : 10))
                p->settled = 0;
            else
                p->settled++;
            if (p->settled < SETTLE_FRAMES && ++p->frames < SETTLE_MAX)
                return 1;
            if (p->settled < SETTLE_FRAMES)
                printf("TEST error settle: after %d frames the %s not in\n", p->frames,
                       !world_settled(&pl->pos.x) ? "map is" : !weapres_held_ready() ? "held weapons are" : "enemies are");
            p->frames = p->settled = 0;
            break;
        case C_FRAMES:
            if (++p->frames < (int)c->a[0])
                return 1;
            p->frames = 0;
            break;
        case C_APPROACH: {
            float tgt[3] = {c->a[0], pl->pos.y, c->a[1]}, f[3] = {pl->pos.x, pl->pos.y, pl->pos.z};
            int have = c->text ? objects_nearest(f, tgt) >= 0 : 1;
            float dx = tgt[0] - f[0], dz = tgt[2] - f[2];
            if (have && dx * dx + dz * dz > c->a[2] * c->a[2] && (p->t += dt) < 10) {
                p->cam_on = 1;
                p->cam_yaw = atan2f(dx, dz);
                in->raw_x = 0, in->raw_y = c->a[3];  /* the stick pushed: through the dead zone as a pad's */
                input_move(in->raw_x, in->raw_y, &in->mx, &in->my);
                return 1;
            }
            p->t = 0;
            break;
        }
        case C_SHOT:
            if (!shot_wait) {
                strncpy((char *)test_mb.shot_name, c->text, sizeof test_mb.shot_name - 1);
                test_mb.shot_seq++;
                shot_wait = 1;
                p->t = 0;
                printf("TEST shot %s seq %u frames %u fps %.1f ms_avg %.2f ms_max %.2f map_max %.2f ram_min %d vram %d "
                       "chain_map %d chain_chr %d tris %d vu1 %d ee %d pos %.2f %.2f %.2f\n",
                       c->text, test_mb.shot_seq, test_mb.seg_frames, test_mb.seg_ms_avg > 0 ? 1000 / test_mb.seg_ms_avg : 0,
                       test_mb.seg_ms_avg, test_mb.seg_ms_max, test_mb.seg_map_max, test_mb.seg_ram_min,
                       test_mb.vram_free, test_mb.seg_chain_map_max, test_mb.seg_chain_chr_max, test_mb.tris,
                       test_mb.vu1_batches, test_mb.ee_tris, pl->pos.x, pl->pos.y, pl->pos.z);
                ft_print(c->text, ft_seg);
                pb_print(c->text);
                static int mpg_shot;  /* VU1 program uploads (R8 reloads) over the shot's segment */
                printf("TEST fx %s particles %d drawn %d vu1 %d model %d batches %d ms %.3f draw %.3f breaks %d %d %d culled %d "
                       "mpg %d\n",
                       c->text, fx_stats.particles, fx_stats.drawn, fx_stats.vu1, fx_stats.model, fx_stats.batches, fx_stats.ms,
                       fx_stats.ms_draw, fx_stats.vu1_breaks[0], fx_stats.vu1_breaks[1], fx_stats.vu1_breaks[2],
                       fx_stats.culled, vu1_stats.mpg_loads - mpg_shot);
                mpg_shot = vu1_stats.mpg_loads;
            }
            /* hold until the host acks (PINE): 3 s without a host, 60 s once the host has written shot_seq | 0x80000000
             * (capturing: screenshot + GS dump); frame time, as COP0 Count wraps every 14.6 s */
            if (test_mb.shot_ack != test_mb.shot_seq &&
                (p->t += dt) < (test_mb.shot_ack == (test_mb.shot_seq | 0x80000000u) ? 60 : 3)) {
                test_mb.state = 3;
                return 1;
            }
            shot_wait = 0;
            p->t = 0;
            test_mb.state = 1;
            seg_reset();
            break;
        }
        p->pc++;
    }
    return p->pc < p->n;
}

unsigned short test_pad(void)
{
    unsigned short m = pad_pending;
    pad_pending = 0;
    return m;
}

unsigned short test_pad_held(void) { return pad_down; }

/* Warm start (tools/warmstate.py): the host saved a state while this ELF was parked, loads it later and names the
 * test's own script in the mailbox (next, relative to host: like argv's test=); it replaces the parked script. Boot
 * options of the new script (noenemies / hud / holes) took effect at the parked boot: warmstate keys the state on them. */
static unsigned park_seq;

static void unpark(void)
{
    if (test_mb.state != 4 || test_mb.next_seq == park_seq)
        return;
    park_seq = test_mb.next_seq;
    char name[sizeof test_mb.next + 1], full[128];
    memcpy(name, (const char *)test_mb.next, sizeof test_mb.next);
    name[sizeof test_mb.next] = 0;
    snprintf(full, sizeof full, "%s%s", strchr(name, ':') ? "" : "host:", name);
    if (load_script(full) < 0) {
        test_mb.state = 2;
        script.done = 1;
        refusals_print();
        printf("TEST DONE frames %u\n", test_mb.frame);
        return;
    }
    frozen = shot_wait = 0;
    memset(ft_all, 0, sizeof ft_all);
    seg_reset();
    test_mb.state = script.n ? 1 : 2;
}

int test_input(Input *in, Player *pl, float *cam_yaw, float *cam_pitch, float dt, int demo_on)
{
    unpark();
    Prog *p = script.n && !script.done ? &script : demo_on && !script.n ? &demo : 0;
    if (!p)
        return 0;
    Input mv = {0};
    if (!step(p, &mv, pl, dt, p == &script) && !(p == &script && save_test_busy())) {
        p->done = 1;
        frozen = 0;
        test_mb.state = 2;
        ft_print("all", ft_all);
        refusals_print();
        printf("TEST DONE frames %u\n", test_mb.frame);
    }
    *in = p->held;
    in->r1 = mv.r1, in->r1_held = mv.r1_held;
    in->r2_held |= mv.r2_held, in->l2_held |= mv.l2_held, in->r3 |= mv.r3, in->square |= mv.square, in->dpad |= mv.dpad, in->triangle |= mv.triangle;  /* one-frame presses (r2 / l2 commands) */
    in->dpad_held |= mv.dpad_held;
    if (mv.my)  /* approach drives the stick itself */
        in->mx = mv.mx, in->my = mv.my, in->raw_x = mv.raw_x, in->raw_y = mv.raw_y;
    if (p->cam_on)
        *cam_yaw = p->cam_yaw, *cam_pitch = p->cam_pitch;
    if (test_frozen())
        *in = (Input){0};
    return 1;
}

/* chrdice: has the generator DSR's state on its frame? */
static void dice_check(void)
{
    unsigned a, b;
    rng_state(&a, &b);
    dice_t++;
    for (int i = 0; i < ndice; i++)
        if (dice[i].n == dice_t)
            printf("TEST chr expect dice frame %d: %08x %08x, DSR %08x %08x %s\n", dice_t, a, b, dice[i].a, dice[i].b,
                   a == dice[i].a && b == dice[i].b ? "PASS" : "FAIL");
}

extern char _stack_size[];

void test_frame_end(const Player *pl, float avg_dt, float dt_real, float map_ms, float chr_ms, float vuw_ms, int tris,
                    int vram_free)
{
    volatile TestMailbox *m = &test_mb;
    m->frame++;
    if (ndice)
        dice_check();
    m->pos[0] = pl->pos.x, m->pos[1] = pl->pos.y, m->pos[2] = pl->pos.z, m->yaw = pl->yaw;
    m->fps = 1 / avg_dt, m->frame_ms = avg_dt * 1000, m->map_ms = map_ms, m->chr_ms = chr_ms, m->vuw_ms = vuw_ms;
    if ((m->frame & 15) == 1) {  /* mallinfo walks the free list: every 16 frames */
        struct mallinfo mi = mallinfo();
        m->ram_free = 32 * 1024 * 1024 - (int)_stack_size - (int)sbrk(0) + mi.fordblks;
    }
    m->vram_free = vram_free;
    m->chain_map = vu1_stats.last[0], m->chain_map_peak = vu1_stats.peak[0];
    m->chain_chr = vu1_stats.last[1], m->chain_chr_peak = vu1_stats.peak[1], m->segments = vu1_stats.segments;
    m->tris = tris, m->vu1_batches = map_vu1_batches, m->ee_tris = map_ee_tris;
    m->enemies_active = enemy_active, m->enemies_drawn = enemy_drawn;
    m->hp = pl->hp, m->deaths = pl->deaths;
    if (shot_wait)
        return;  /* the frozen frames waiting for the host are not part of any segment */
    if (!m->seg_frames)
        seg_reset();
    float ms = dt_real * 1000;
    if (++m->seg_frames <= 2)  /* the first frames after a teleport / unfreeze carry its hitch */
        return;
    m->seg_ms_avg += (ms - m->seg_ms_avg) / (float)(m->seg_frames - 2);
    int bin = ms < 0 ? 0 : ms >= 2 * (FT_BINS - 1) ? FT_BINS - 1 : (int)(ms * 0.5f);
    ft_seg[bin]++, ft_all[bin]++;
    pb_frame(ms);
    if (ms > m->seg_ms_max)
        m->seg_ms_max = ms;
    if (map_ms > m->seg_map_max)
        m->seg_map_max = map_ms;
    if (m->ram_free < m->seg_ram_min)
        m->seg_ram_min = m->ram_free;
    if (vu1_stats.last[0] > m->seg_chain_map_max)
        m->seg_chain_map_max = vu1_stats.last[0];
    if (vu1_stats.last[1] > m->seg_chain_chr_max)
        m->seg_chain_chr_max = vu1_stats.last[1];
}

/* ---- compile-time check builds (testscript.h), moved out of main.c's frame loop as they were */

void test_build_spawn(Player *pl, int col_ok)
{
    (void)pl, (void)col_ok;
#ifdef TEST_SPAWN
    /* test start (make DEFS='-DTEST_SPAWN=x,y,z,yaw'), e.g. in front of the graveyard skeletons */
    {
        const float ts[4] = {TEST_SPAWN};
        ColHit th;
        pl->pos = v3(ts[0], ts[1], ts[2]), pl->yaw = ts[3];
        if (col_ok && col_floor(ts[0], ts[2], ts[1] + 3, ts[1] - 10, COL_SOLID, &th))
            pl->pos.y = th.y;  /* onto the collision floor under the point */
    }
#endif
#ifdef COMBAT_DUMMY
    /* debug target (make EE_DBGINFOFLAGS=-DCOMBAT_DUMMY): NpcParam 206000's hurtbox 2.5 m in front of the spawn */
    {
        float d[3] = {pl->pos.x + sinf(pl->yaw) * 2.5f, pl->pos.y, pl->pos.z + cosf(pl->yaw) * 2.5f};
        ColHit fh;
        if (col_ok && col_floor(d[0], d[2], d[1] + 1, d[1] - 2, COL_SOLID, &fh))
            d[1] = fh.y;
        combat_dummy_place(d, pl->yaw + 3.14159265f);
    }
#endif
}

void test_build_input(Input *in, const Player *pl, float *cam_yaw, float *cam_pitch, float dt)
{
    (void)in, (void)pl, (void)cam_yaw, (void)cam_pitch, (void)dt;
#ifdef COL_TEST
    /* collision / movement check builds (make EE_DBGINFOFLAGS=-DCOL_TEST=n), from the spawn after 0.5 s:
     * 1 run at 0.6 rad into the wall north of the bonfire and slide along it; 2 run at 4.8 rad off the west ledge
     * (5 m drop, landing); 3 run + dash at 5.1 rad, release Circle and press it again (running jump), then off the
     * ledge; 4 walk up the stairs at 0.61 rad; 5 run off the east cliff at 2.0 rad (lethal fall, ESD fall death, respawn) */
    {
        static float tt;
        tt += dt;
        *in = (Input){0};
        in->my = tt > 0.5f ? (COL_TEST == 4 ? 0.5f : 1) : 0;
        in->circle = COL_TEST == 3 && ((tt > 1.0f && tt < 2.3f) || (tt > 2.4f && tt < 2.6f));
        if (COL_TEST == 7) {  /* 7: run off the west ledge (as 2) and press R1 in the air: plunging attack. R1 on
                               * the first airborne frames is dropped as in DSR (14 -> 19 needs ChrActionFlag 84,
                               * from 0.133 s into a00_1550; the 5 m drop is over before the fall loop 15), so
                               * press once 0.3 s into the fall */
            static int pressed;
            static float air_t;
            *cam_yaw = 4.8f;
            air_t = pl->airborne ? air_t + dt : 0;
            in->r1 = air_t > 0.3f && !pressed;
            pressed |= in->r1;
        } else if (COL_TEST == 6) {  /* 6: stand at the spawn (dummy in front) and press R1 at 1.0 s and 4.0 s */
            static int pressed;
            in->my = 0;
            in->r1 = (tt > 1.0f && !(pressed & 1)) || (tt > 4.0f && !(pressed & 2));
            pressed |= (tt > 1.0f) | (tt > 4.0f) << 1;
        } else {
            *cam_yaw = COL_TEST == 1 ? 0.6f : COL_TEST == 2 ? 4.8f : COL_TEST == 3 ? 5.1f : COL_TEST == 5 ? 2.0f : 0.61f;
        }
        *cam_pitch = 0.25f;
    }
#endif
#ifdef CHAR_CLOSEUP
    /* character close-up build (make EE_DBGINFOFLAGS='-DCHAR_CLOSEUP=yaw,dist,pitch'): no demo, the camera at
     * dist m and yaw rad from the player's facing (0 = in front), e.g. 0.6,1.6,0.1 for the arms and neck */
    {
        const float cc[3] = {CHAR_CLOSEUP};
        *in = (Input){0};
        *cam_yaw = pl->yaw + 3.14159265f + cc[0];
        *cam_pitch = cc[2];
    }
#endif
#ifdef ENEMY_VIEW
    *in = (Input){0};  /* enemy check build: no demo input (camera: test_build_camera) */
#endif
#ifdef ESD_TEST
    /* ESD action check build (make EE_DBGINFOFLAGS=-DESD_TEST): from the spawn, 0.5 s idle; backstep (Circle tap,
     * stick centred) at 1.0 s and R1 at 1.4 s (backstep attack, state 59); 3.0-5.4 s run + dash at 5.1 rad with
     * R1 at 5.2 s while dashing (dash attack, 59); 7.0-9.4 s run back; 10.0 s run + dash, release, press again (running jump, 36) */
    {
        static float tt;
        tt += dt;
        *in = (Input){0};
        in->circle = (tt > 1.0f && tt < 1.1f) || (tt > 3.4f && tt < 5.3f) || (tt > 10.4f && tt < 11.7f) ||
                     (tt > 11.8f && tt < 12.0f);
        in->my = (tt > 3.0f && tt < 5.4f) || (tt > 7.0f && tt < 9.4f) || (tt > 10.0f && tt < 13.0f);
        static int fired;
        in->r1 = (tt > 1.4f && !(fired & 1)) || (tt > 5.2f && !(fired & 2));
        fired |= (tt > 1.4f) | (tt > 5.2f) << 1;
        *cam_yaw = tt > 7.0f && tt < 9.4f ? 5.1f + 3.14159f : 5.1f;
        *cam_pitch = 0.25f;
    }
#endif
}

int test_build_cam(void)
{
#if defined(COL_TEST) || defined(CHAR_CLOSEUP) || defined(ESD_TEST)
    return 1;
#else
    return 0;
#endif
}

float test_build_cam_dist(float d)
{
#ifdef CHAR_CLOSEUP
    d = ((const float[3]){CHAR_CLOSEUP})[1];
#endif
    return d;
}

void test_build_camera(V3 *eye, V3 *target)
{
    (void)eye, (void)target;
#ifdef ENEMY_VIEW
    /* enemy check build (make DEFS='-DTEST_SPAWN=... -DENEMY_VIEW=index,yaw,dist', notes/enemy/test.sh): the
     * camera orbits MSB placement `index` at yaw (rad, 0 = in front of it) and dist m, ignoring walls */
    {
        const float ev[3] = {ENEMY_VIEW};
        V3 ep;
        float eh, eyaw;
        if (enemy_view((int)ev[0], &ep, &eh, &eyaw)) {
            *target = v3(ep.x, ep.y + eh * 0.55f, ep.z);
            *eye = v3add(*target, v3(sinf(eyaw + ev[1]) * ev[2], eh * 0.25f + 0.3f, cosf(eyaw + ev[1]) * ev[2]));
        }
    }
#endif
}
