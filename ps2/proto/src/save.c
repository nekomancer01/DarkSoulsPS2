/* Save / load (save.h) */
#define NEWLIB_PORT_AWARE  /* fio calls, as pack.c */
#include <fileio.h>
#include <math.h>
#include <stddef.h>
#include <libmc.h>
#include <loadfile.h>
#include <sifrpc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "save.h"
#include "chrstat.h"
#include "drb.h"
#include "items.h"
#include "flags.h"
#include "pack.h"
#include "progress.h"
#include "ticks.h"
#include "world.h"

#define SAVE_MAGIC 0x53525344u  /* 'DSRS' */
#define HDR 32
#define SAVE_BUF (HDR + sizeof(Progress) + 4 + FLAG_PAGES * (4 + 128))
#define MC_DIR "mc0:/DSRPS2"  /* ASSUMED (TECH_DEBT save-7): not a product-code folder name */

static u8 buf[SAVE_BUF] __attribute__((aligned(64)));
static int device = -1, mc_loaded, mc_lib, loaded, request;
static int game, half = 1;  /* the game in use, which of its two files is written next */
static u32 kept;        /* the sequence it has in them, 0: it is in none */
static int pulled;      /* test scripts ("card 0"): nothing can be read or written, as with the card out */
static char host_name[32] = "dsrsave";
static u32 seq;
static const char *area;
static unsigned seen_flags, seen_prog;
static float since, play_acc;


static u32 crc32(const u8 *p, int n)
{
    u32 c = 0xFFFFFFFFu;
    while (n--) {
        c ^= *p++;
        for (int k = 0; k < 8; k++)
            c = c >> 1 ^ (0xEDB88320u & -(c & 1));
    }
    return ~c;
}

#define FILE_OF(k, h) (2 * (k) + (h))
static void slot_path(char *out, int n, int slot)
{
    if (device == SAVE_MC)
        snprintf(out, n, MC_DIR "/SAVE%d.BIN", slot);
    else
        snprintf(out, n, "host:save/%s%d.bin", host_name, slot);  /* build/save/: writable (pcsx2-run.sh) */
}

/* The card browser's view of the save folder: icon.sys (title, background, lights) and a 3D icon (one textured quad).
 * Both made here, nothing from the game: a dark square with an ember-coloured flame. Layouts are the BIOS browser's
 * documented ones; the icon's model scale and its one-frame animation block are ASSUMED (TECH_DEBT save-7). */
#define ICON_TEX 128
_Static_assert(SAVE_BUF >= 20 + 6 * 24 + 44 + ICON_TEX * ICON_TEX * 2, "icon.ico is built in buf");
static int open_write(const char *path);
static void mc_flush(void);
static int sjis_put(u8 *d, const char *s)  /* ASCII -> full-width Shift-JIS (the browser shows titles in SJIS) */
{
    int n = 0;
    for (; *s; s++) {
        unsigned c = (u8)*s, w;
        if (c >= 'A' && c <= 'Z') w = 0x8260 + c - 'A';
        else if (c >= 'a' && c <= 'z') w = 0x8281 + c - 'a';
        else if (c >= '0' && c <= '9') w = 0x824F + c - '0';
        else if (c == ':') w = 0x8146;
        else if (c == '-') w = 0x817C;
        else w = 0x8140;  /* space and the rest */
        d[n++] = w >> 8, d[n++] = w & 0xFF;
    }
    return n;
}

static int write_file(const char *path, const void *p, int n)
{
    int fd = open_write(path);
    int w = fd >= 0 ? fioWrite(fd, p, n) : -1;
    if (fd >= 0)
        fioClose(fd);
    return w == n;
}

/* icon.sys (964 bytes) into buf */
static int icon_sys(void)
{
    u8 *d = buf;
    memset(d, 0, 964);
    memcpy(d, "PS2D", 4);
    u32 u;
    float f;
    int l1 = sjis_put(d + 192, "DARK SOULS");
    sjis_put(d + 192 + l1, "PS2 prototype");
    d[6] = l1;  /* second title line: byte offset in the title */
    u = 0x80, memcpy(d + 12, &u, 4);  /* background opacity */
    static const u32 bg[4][4] = {{8, 6, 6, 0}, {8, 6, 6, 0}, {40, 18, 6, 0}, {40, 18, 6, 0}};
    memcpy(d + 16, bg, sizeof bg);    /* corner colours: top left, top right, bottom left, bottom right */
    static const float light[3][4] = {{0, 0, 1, 0}, {0.5f, -0.5f, 0.5f, 0}, {-0.5f, -0.5f, 0.5f, 0}};
    static const float lcol[3][4] = {{0.5f, 0.5f, 0.5f, 0}, {0.2f, 0.2f, 0.2f, 0}, {0.2f, 0.2f, 0.2f, 0}};
    memcpy(d + 80, light, sizeof light), memcpy(d + 128, lcol, sizeof lcol);
    f = 0.7f;
    for (int k = 0; k < 3; k++)
        memcpy(d + 176 + k * 4, &f, 4);  /* ambient */
    for (int k = 0; k < 3; k++)
        strcpy((char *)d + 260 + k * 64, "icon.ico");  /* list / copy / delete icons */
    return 964;
}

/* icon.ico into buf; returns its size */
static int icon_ico(void)
{
    /* icon.ico: header, 6 vertices (one shape), animation, 128x128 RGB5A1 texture */
    u8 *d = buf;
    int nv = 6, off = 0;
    u32 hdr[5] = {0x00010000, 1, 0x07, 0x3F800000, nv};  /* version, shapes, texture uncompressed, ?, vertices */
    memcpy(d, hdr, 20), off = 20;
    static const s16 xy[6][2] = {{-1, -2}, {1, -2}, {-1, 0}, {1, -2}, {1, 0}, {-1, 0}};  /* quad, y up is negative */
    for (int v = 0; v < nv; v++) {
        s16 vert[12] = {xy[v][0] * 4096, (s16)(xy[v][1] * 4096), 0, 0,  /* position, 4.12 fixed */
                        0, 0, -4096, 0,                                 /* normal, towards the viewer */
                        (xy[v][0] + 1) * 2048, (s16)((xy[v][1] + 2) * 2048), 0x8080, 0x8080};  /* uv 4.12, rgba */
        memcpy(d + off, vert, 24), off += 24;
    }
    u32 anim[5] = {0x01, 1, 0x3F800000, 0, 1};  /* id, frame length, speed 1.0, offset, frames */
    memcpy(d + off, anim, 20), off += 20;
    u32 frame[4] = {0, 1, 1, 0};                /* shape 0, one key */
    memcpy(d + off, frame, 16), off += 16;
    float key[2] = {1, 1};
    memcpy(d + off, key, 8), off += 8;
    u16 *t = (u16 *)(d + off);
    for (int y = 0; y < ICON_TEX; y++)
        for (int x = 0; x < ICON_TEX; x++) {
            /* flame: a teardrop over a glowing base; distance field in texels */
            float fx = (x - 64) / 64.0f, fy = (y - 64) / 64.0f;
            float w = 0.55f * (fy + 1) * (fy < 0.4f ? 1 : (1 - fy) / 0.6f);  /* half width at this height */
            float in = w > 0 ? 1 - (fx < 0 ? -fx : fx) / w : -1;
            int r = 10, g = 8, b = 8;
            if (in > 0) {
                float h = in * (0.6f + 0.4f * fy);
                r = 120 + (int)(135 * h), g = 40 + (int)(170 * h * h), b = (int)(60 * h * h * h);
            }
            if (r > 255) r = 255;
            if (g > 255) g = 255;
            t[y * ICON_TEX + x] = r >> 3 | (g >> 3) << 5 | (b >> 3) << 10 | 0x8000;
        }
    return off + ICON_TEX * ICON_TEX * 2;
}

/* fio fallback (no libmc): both files now, once per boot */
static void mc_icon(void)
{
    static int done;
    if (done)
        return;
    /* done only when both files are there and icon.ico is whole: a write that failed in an earlier boot is redone */
    int fd = fioOpen(MC_DIR "/icon.sys", FIO_O_RDONLY);
    if (fd >= 0) {
        fioClose(fd);
        int fi = fioOpen(MC_DIR "/icon.ico", FIO_O_RDONLY);
        int sz = fi >= 0 ? fioLseek(fi, 0, SEEK_END) : -1;
        if (fi >= 0)
            fioClose(fi);
        if (sz == 20 + 6 * 24 + 20 + 16 + 8 + ICON_TEX * ICON_TEX * 2) {  /* icon_ico() size */
            done = 1;
            return;
        }
    }
    pack_async_wait();
    int ok = write_file(MC_DIR "/icon.sys", buf, icon_sys());
    int n = icon_ico();
    ok &= write_file(MC_DIR "/icon.ico", buf, n);
    printf("save: wrote icon.sys + icon.ico (%d B)%s\n", n, ok ? "" : " FAILED");
    done = ok;
}

void save_select(const char *dev)
{
    if (!strncmp(dev, "mc", 2))
        device = SAVE_MC;
    else if (!strncmp(dev, "host", 4)) {
        device = SAVE_HOST;
        if (dev[4] == ' ' && dev[5])
            snprintf(host_name, sizeof host_name, "%s", dev + 5);
    } else
        device = SAVE_OFF;
}

/* rom0:MCMAN gives fio the mc0: device; 1 if a formatted card is in slot 1 */
static int mc_ready(void)
{
    if (!mc_loaded) {
        mc_loaded = SifLoadModule("rom0:MCMAN", 0, NULL) >= 0 && SifLoadModule("rom0:MCSERV", 0, NULL) >= 0 ? 1 : -1;
        if (mc_loaded < 0)
            printf("save: rom0:MCMAN / MCSERV failed to load\n");
        else if (!(mc_lib = mcInit(MC_TYPE_MC) >= 0))
            printf("save: mcInit failed, card writes stay synchronous (fio)\n");
    }
    if (mc_loaded < 0)
        return 0;
    pack_async_wait();
    int d = fioDopen("mc0:/");
    if (d < 0)
        return 0;
    fioDclose(d);
    return 1;
}

/* host: saves need a host file system: booted from a disc, there is none (PCSX2 HostFs off, a real console) */
static int host_ready(void) { return pack_cdrom <= 0; }

/* No fioRemove: the boot ROM's FILEIO (rom0, which this build talks to) creates a directory of that name instead,
 * on host: and mc0: alike (seen 2026-11-01). Saves are overwritten in place; a longer old file keeps its tail, which
 * read_slot ignores (the header has the size). */
static int open_write(const char *path)
{
    int fd = fioOpen(path, FIO_O_WRONLY | FIO_O_CREAT | FIO_O_TRUNC);
    return fd >= 0 ? fd : fioOpen(path, FIO_O_WRONLY | FIO_O_CREAT);
}

/* Reads one slot into buf; returns its size if the header, size and CRC are valid, -1 if it is there and cannot be read,
 * -2 if it is damaged, 0 if there is none */
static int read_slot(int slot)
{
    char path[64];
    slot_path(path, sizeof path, slot);
    mc_flush();
    pack_async_wait();
    int fd = pulled ? -1 : fioOpen(path, FIO_O_RDONLY);
    if (fd < 0)
        return 0;
    int n = fioRead(fd, buf, SAVE_BUF);
    fioClose(fd);
    if (n < 0)
        return -1;
    u32 h[8];
    if (n < HDR)
        return 0;
    memcpy(h, buf, HDR);
    if (h[0] != SAVE_MAGIC || (h[1] & 0xFFFF) > SAVE_VERSION || h[2] > (u32)n || h[2] < HDR ||
        h[3] != crc32(buf + HDR, h[2] - HDR) || HDR + h[5] + h[6] != h[2]) {
        if (!h[0])
            return 0;  /* (save_delete's) */
        printf("save: %s invalid (size %d)\n", path, n);
        return -2;
    }
    return h[2];
}

/* The newer valid file of game k into buf: its number, -1 none */
static int read_game(int k)
{
    u32 best = 0;
    int best_slot = -1;
    for (int s = FILE_OF(k, 0); s <= FILE_OF(k, 1) && device > SAVE_OFF; s++)
        if (read_slot(s) > 0) {
            u32 q;
            memcpy(&q, buf + 16, 4);
            if (best_slot < 0 || q > best)
                best = q, best_slot = s;
        }
    return best_slot >= 0 && read_slot(best_slot) > 0 ? best_slot : -1;  /* (buf may hold the other one) */
}

/* buf's Progress into prog. Older / newer layouts: fields present in both are kept, the rest stay at their new-game
 * values */
static void take_progress(void)
{
    u32 h[8];
    memcpy(h, buf, HDR);
    progress_new_game(0, 0);
    memcpy(&prog, buf + HDR, h[5] < sizeof prog ? h[5] : sizeof prog);
    if (prog.inv_count < 0 || prog.inv_count > INV_MAX)
        prog.inv_count = 0;
    if (prog.box_count < 0 || prog.box_count > BOX_MAX)
        prog.box_count = 0;
    if (h[5] < offsetof(Progress, inv_order) + sizeof prog.inv_order)
        inv_order_reset();  /* (from before the lists had an order of their own) */
    prog.name[CHR_NAME] = 0;
}

int save_look(int k)
{
    if (read_game(k) < 0)
        return 0;
    take_progress();
    return 1;
}

int save_enter(int k)
{
    const int slot = read_game(k);
    if (slot < 0)
        return 0;
    u32 h[8];
    memcpy(h, buf, HDR);
    game = k, half = !(slot & 1), kept = h[4], request = 0;
    take_progress();
    if (flags_load(buf + HDR + h[5], h[6]) < 0)
        printf("save: flag pages invalid\n");
    if (h[4] > seq)
        seq = h[4];
    seen_flags = flags_changes(), seen_prog = progress_changes(), loaded = 1;
    char path[64];
    slot_path(path, sizeof path, slot);
    printf("save: loaded %s (%d B, seq %u, v%u): souls %d, level %d, %d items, %d flag pages\n", path, (int)h[2],
           (unsigned)seq, (unsigned)(h[1] & 0xFFFF), (int)prog.souls, (int)prog.level, (int)prog.inv_count,
           flags_pages_used());
    return 1;
}

int save_load(void) { return save_enter(game); }

/* the game with the highest sequence into use; the headers alone, so ten games cost no more than a few reads */
static void last_played(void)
{
    u32 best = 0;
    game = 0;
    for (int s = 0; s < 2 * SAVE_GAMES && device > SAVE_OFF; s++) {
        char path[64];
        u32 h[8] = {0};
        slot_path(path, sizeof path, s);
        pack_async_wait();
        const int fd = fioOpen(path, FIO_O_RDONLY);
        if (fd < 0)
            continue;
        const int n = fioRead(fd, buf, HDR);
        fioClose(fd);
        memcpy(h, buf, HDR);
        if (n == HDR && h[0] == SAVE_MAGIC && h[4] > best)
            best = h[4], game = s / 2;
    }
    seq = best;
}

static int answers(void) { return !pulled && (device != SAVE_MC || mc_ready()); }

void save_info(int k, SaveInfo *out)
{
    int damaged = 0, lost = !answers();  /* before and after: no file and no card look the same to fioOpen, and it may go in meanwhile */
    memset(out, 0, sizeof *out);
    for (int s = FILE_OF(k, 0); s <= FILE_OF(k, 1) && device > SAVE_OFF; s++) {
        u32 h[8];
        const int n = read_slot(s);
        lost |= n == -1, damaged |= n < 0;
        if (n <= 0)
            continue;
        memcpy(h, buf, HDR);
        if (out->used > 0 && h[4] < out->seq)
            continue;
        const Progress *p = (const Progress *)(buf + HDR);
        *out = (SaveInfo){.used = 1, .level = p->level, .play_time = p->play_time, .seq = h[4]};
        if (h[5] >= offsetof(Progress, face))  /* (else from before a game had a name) */
            snprintf(out->name, sizeof out->name, "%.*s", CHR_NAME, p->name), out->place = p->place;
    }
    if (!out->used && (lost || !answers()))
        out->used = -1;
    out->damaged = damaged;
}

void save_use(int k)
{
    mc_flush();
    game = k, half = 1, request = 0, kept = 0;
}

int save_game(void) { return game; }
int save_off(void) { return device <= SAVE_OFF; }
u32 save_kept(void) { return kept; }

/* a zeroed header reads as no save (no fioRemove, see open_write) */
void save_delete(int k)
{
    mc_flush();
    if (!answers())
        return;
    for (int s = FILE_OF(k, 0); s <= FILE_OF(k, 1) && device > SAVE_OFF; s++) {
        char path[64];
        slot_path(path, sizeof path, s);
        pack_async_wait();
        const int fd = fioOpen(path, FIO_O_WRONLY);  /* (not made when it is not there) */
        if (fd >= 0) {
            memset(buf, 0, HDR);
            fioWrite(fd, buf, HDR);
            fioClose(fd);
        }
    }
    kept = k == game ? 0 : kept;
}

int save_boot(int argc, char **argv, const char *boot_area)
{
    area = boot_area;
    for (int i = 1; i < argc; i++)
        if (!strncmp(argv[i], "save=", 5))
            save_select(argv[i] + 5);
    if (device < 0) {
        int test = 0;
        for (int i = 1; i < argc; i++)
            test |= !strncmp(argv[i], "test=", 5);
        /* host: only where a host file system answers (PCSX2 HostFs, ps2link): booted from a disc without a card,
         * every save was a write error every SAVE_INTERVAL (fd -5, ISO play report 2026-11-10) */
        device = test ? SAVE_OFF : mc_ready() ? SAVE_MC : host_ready() ? SAVE_HOST : SAVE_OFF;
        if (device == SAVE_OFF && !test)
            printf("save: no formatted memory card in slot 1 and no host:, saves off\n");
    } else if (device == SAVE_MC && !mc_ready()) {
        printf("save: no formatted memory card in slot 1, saves off\n");
        device = SAVE_OFF;
    }
    flags_init();
    progress_new_game(0, 0);
    last_played();
    loaded = save_load();
#if START_ALL_WEAPONS
    if (loaded)  /* (a save from before: its inventory gets the test loadout too) */
        progress_test_loadout();
#endif
    if (!loaded)
        seen_flags = flags_changes(), seen_prog = progress_changes();
    printf("save: device %s, %s; resident %d B (flags %d, progress %d, buffer %d)\n",
           device == SAVE_MC ? "mc0:" : device == SAVE_HOST ? "host:" : "off", loaded ? "loaded" : "new game",
           save_resident_bytes(), flags_resident_bytes(), (int)sizeof prog, (int)sizeof buf);
    return loaded;
}

void save_apply_player(Player *pl)
{
    if (!loaded)
        return;
    if (prog.map_id && prog.map_id == progress_map_id(area)) {
        pl->pos = v3(prog.pos[0], prog.pos[1], prog.pos[2]);
        pl->yaw = prog.yaw;
        pl->fall_y0 = pl->pos.y;
    }
    if (prog.hp > 0)
        pl->hp = prog.hp < pl->hp_max ? prog.hp : pl->hp_max;
    pl->deaths = prog.deaths;
}

/* The save file into buf (seq + 1): returns its size, or -1 */
static int snapshot(const Player *pl)
{
    if (pl) {
        prog.map_id = progress_map_id(area);
        const u32 m = progress_map_id(world_current() >= 0 ? world_map(world_current()) : area);
        prog.place = (m >> 24) * 100 + (m >> 16 & 0xFF) * 10;  /* the map's own name (TECH_DEBT menu-12) */
        prog.pos[0] = pl->pos.x, prog.pos[1] = pl->pos.y, prog.pos[2] = pl->pos.z, prog.yaw = pl->yaw;
        prog.hp = pl->hp, prog.deaths = pl->deaths;
    }
    int nf = flags_save(buf + HDR + sizeof prog, SAVE_BUF - HDR - sizeof prog);
    if (nf < 0)
        return -1;
    memcpy(buf + HDR, &prog, sizeof prog);
    int n = HDR + sizeof prog + nf;
    u32 h[8] = {SAVE_MAGIC, SAVE_VERSION | HDR << 16, n, 0, ++seq, sizeof prog, nf, 0};
    h[3] = crc32(buf + HDR, n - HDR);
    memcpy(buf, h, HDR);
    return n;
}

/* Background card write (TECH_DEBT save-3): each step is one libmc call sent without waiting (MCSERV runs it on the
 * IOP) and polled once a frame by save_tick: folder, then the slot file (open, write, close), then on the first save
 * of a boot icon.sys / icon.ico unless the folder has them. buf holds the file being written until the write ends, so
 * everything else that uses buf waits for it (mc_flush). */
enum { W_IDLE, W_MKDIR, W_OPEN, W_WRITE, W_CLOSE, W_PROBE, W_PROBE_CLOSE };
enum { F_SAVE, F_ICON_SYS, F_ICON_ICO };
static int w_state, w_file, w_fd, w_n, w_wrote, w_result, mc_dir_ok, mc_icon_ok;
static unsigned w_t0, w_frames, w_flags, w_prog;
static char w_path[64];

static void w_open(int file, int n)
{
    static const char *const icon[2] = {"/DSRPS2/icon.sys", "/DSRPS2/icon.ico"};
    w_file = file, w_n = n;
    if (file == F_SAVE)
        snprintf(w_path, sizeof w_path, "/DSRPS2/SAVE%d.BIN", FILE_OF(game, half));
    else
        snprintf(w_path, sizeof w_path, "%s", icon[file - F_ICON_SYS]);
    mcOpen(0, 0, w_path, FIO_O_WRONLY | FIO_O_CREAT);  /* no O_TRUNC: a longer old file keeps its tail (open_write) */
    w_state = W_OPEN;
}

/* A step ended with result r: start the next one */
static void w_step(int r)
{
    unsigned ms;
    switch (w_state) {
    case W_MKDIR:  /* 0, or -4 when it exists; any other error is tried again next save */
        mc_dir_ok = r >= 0 || r == -4;
        w_open(F_SAVE, w_n);
        return;
    case W_OPEN:
        if (r < 0) {
            w_wrote = -1;
            break;
        }
        w_fd = r;
        mcWrite(w_fd, buf, w_n);
        w_state = W_WRITE;
        return;
    case W_WRITE:
        w_wrote = r;
        mcClose(w_fd);
        w_state = W_CLOSE;
        return;
    case W_CLOSE:
        break;
    case W_PROBE:
        if (r >= 0) {
            mcClose(r);
            w_state = W_PROBE_CLOSE;
        } else {
            w_open(F_ICON_SYS, icon_sys());
        }
        return;
    case W_PROBE_CLOSE:
        mc_icon_ok = 1;
        w_state = W_IDLE;
        return;
    }
    /* a file ended (written, or its open failed) */
    ms = (ticks() - w_t0) / 294912;
    if (w_file == F_SAVE) {
        if (w_wrote != w_n) {
            printf("save: WRITE ERROR mc0:%s (%d of %d B)\n", w_path, w_wrote, w_n);
            seq--, w_result = -1;
            w_state = W_IDLE;
            return;
        }
        seen_flags = w_flags, seen_prog = w_prog, w_result = 0, half ^= 1, kept = seq;
        printf("save: wrote mc0:%s %d B (seq %u, %d flag pages) in %u ms over %u frames\n", w_path, w_n,
               (unsigned)seq, flags_pages_used(), ms, w_frames);
        if (mc_icon_ok > 0) {
            w_state = W_IDLE;
        } else if (mc_icon_ok < 0) {  /* an icon write failed this boot: icon.sys alone proves nothing, write both */
            w_open(F_ICON_SYS, icon_sys());
        } else {
            mcOpen(0, 0, "/DSRPS2/icon.sys", FIO_O_RDONLY);
            w_state = W_PROBE;
        }
        return;
    }
    if (w_wrote != w_n) {
        printf("save: icon write FAILED mc0:%s (%d of %d B)\n", w_path, w_wrote, w_n);  /* tried again next save */
        mc_icon_ok = -1;
        w_state = W_IDLE;
    } else if (w_file == F_ICON_SYS) {
        w_open(F_ICON_ICO, icon_ico());
    } else {
        mc_icon_ok = 1;
        printf("save: wrote icon.sys + icon.ico (%d B) in %u ms\n", w_n, ms);
        w_state = W_IDLE;
    }
}

/* Advance the background write: every step that has ended, without waiting (wait = 0) or until it is done */
static void mc_pump(int wait)
{
    while (w_state != W_IDLE) {
        int cmd, r;
        int st = mcSync(wait ? MC_WAIT : MC_NOWAIT, &cmd, &r);
        if (st == 0)
            return;
        if (st < 0)  /* nothing in flight: the call before was refused */
            r = -1;
        w_step(r);
    }
}

static void mc_flush(void) { mc_pump(1); }

/* Start writing the save in the background (card with libmc); -1 if the snapshot failed */
static int mc_start(const Player *pl)
{
    int n = snapshot(pl);
    if (n < 0)
        return -1;
    w_flags = flags_changes(), w_prog = progress_changes();  /* what this save holds, marked seen once it is written */
    w_t0 = ticks(), w_frames = 0, w_n = n, w_result = 1;
    if (mc_dir_ok) {
        w_open(F_SAVE, n);
    } else {
        mcMkDir(0, 0, "/DSRPS2");
        w_state = W_MKDIR;
    }
    return 0;
}

int save_write(const Player *pl)
{
    if (device <= SAVE_OFF || pulled)
        return -1;
    if (device == SAVE_MC && mc_lib) {  /* now: start the background write and wait for it */
        mc_flush();
        if (mc_start(pl) < 0)
            return -1;
        mc_flush();
        return w_result;
    }
    unsigned t0 = ticks();
    if (device == SAVE_MC) {  /* the folder and its browser icon first: mc_icon uses buf as scratch */
        pack_async_wait();
        fioMkdir(MC_DIR);  /* fails harmlessly when it exists */
        mc_icon();
    }
    int n = snapshot(pl);
    if (n < 0)
        return -1;
    char path[64];
    slot_path(path, sizeof path, FILE_OF(game, half));
    pack_async_wait();
    int fd = open_write(path);
    int w = fd >= 0 ? fioWrite(fd, buf, n) : -1;
    if (fd >= 0)
        fioClose(fd);
    unsigned ms = (ticks() - t0) / 294912;
    if (w != n) {
        printf("save: WRITE ERROR %s (fd %d, %d of %d B)\n", path, fd, w, n);
        seq--;
        return -1;
    }
    seen_flags = flags_changes(), seen_prog = progress_changes(), half ^= 1, kept = seq;
    since = 0;
    printf("save: wrote %s %d B (seq %u, %d flag pages) in %u ms\n", path, n, (unsigned)seq, flags_pages_used(), ms);
    return 0;
}

void save_request(void) { request = 1; }

int save_busy(void) { return w_state != W_IDLE; }

void save_tick(const Player *pl, float dt)
{
    if ((play_acc += dt) >= 1)
        play_acc -= 1, prog.play_time++;
    if (device <= SAVE_OFF || pulled)
        return;
    if (w_state != W_IDLE) {
        w_frames++;
        mc_pump(0);
        if (w_state != W_IDLE)
            return;  /* a request made meanwhile starts once this write is over */
    }
    since += dt;
    int dirty = flags_changes() != seen_flags || progress_changes() != seen_prog;
    if (request || (dirty && since >= SAVE_INTERVAL)) {
        request = 0;
        since = 0;  /* also after a failed write (card full or pulled): retry in SAVE_INTERVAL, not every frame */
        if (device == SAVE_MC && mc_lib)
            mc_start(pl);
        else
            save_write(pl);
    }
}

int save_resident_bytes(void) { return (int)(sizeof buf + sizeof prog) + flags_resident_bytes(); }

static int check(const char *what, long long got, long long want)
{
    if (got == want) {
        printf("TEST check %s = %lld ok\n", what, got);
        return 0;
    }
    printf("TEST error check %s = %lld, expected %lld\n", what, got, want);
    return -1;
}

/* stat / equip: chrstat_recalc needs the cards of what is worn (items.h), a read or two after an equip */
static int stat_recalc;

int save_test_busy(void)
{
    if (!stat_recalc)
        return 0;
    if (!chrstat_recalc())
        return 1;
    stat_recalc = 0;
    printf("TEST stat HP %d stamina %d load %.1f/%.0f\n", chr_stats.hp_max, chr_stats.stamina_max,
           chr_stats.equip_weight, chr_stats.equip_max);
    return 0;
}

int save_test_cmd(const char *line, const Player *pl)
{
    char w[16], what[16];
    unsigned long a = 0, b = 0, c = 0;
    int k = 0;
    if (sscanf(line, " %15s%n", w, &k) != 1)
        return -1;
    const char *r = line + k;
    if (!strcmp(w, "flag") && sscanf(r, "%lu %lu", &a, &b) == 2)
        flag_set(a, b);
    else if (!strcmp(w, "flags") && sscanf(r, "%lu %lu %lu", &a, &b, &c) == 3)
        flag_range_set(a, b, c);
    else if (!strcmp(w, "souls") && sscanf(r, "%lu", &a) == 1)
        prog.souls = a, progress_touch();
    else if (!strcmp(w, "humanity") && sscanf(r, "%lu", &a) == 1)  /* (the chaos weapons' attack scales with it) */
        prog.humanity = a, progress_touch(), stat_recalc = 1;
    else if (!strcmp(w, "item") && sscanf(r, "%li %li", (long *)&a, (long *)&b) == 2)
        inv_add(a, (long)b);
    else if (!strcmp(w, "stat") && sscanf(r, "%15s %lu", what, &a) == 2) {
        /* stat NAME n: set a stat (e.g. the character of a recorded run of the original game), then the derived
         * HP / stamina / defence / equip load as a level-up does (player.c takes the new maxima on its next frame) */
        if (!strcmp(what, "level"))  /* (the level alone: the Level Up menu's price) */
            return prog.level = (s32)a, progress_touch(), 0;
        static const char *const names[ST_COUNT] = {"vit", "att", "end", "str", "dex", "res", "int", "fai"};
        int i = 0;
        while (i < ST_COUNT && strcmp(what, names[i]))
            i++;
        if (i == ST_COUNT || a < 1 || a > 99)
            return printf("TEST error stat %s %lu: names vit att end str dex res int fai, 1..99\n", what, a), -1;
        prog.stats[i] = (u8)a, progress_touch();
        stat_recalc = 1;  /* save_test_busy: the derived values once the cards are here */
    } else if (!strcmp(w, "equip") && sscanf(r, "%lu %li", &a, (long *)&b) == 2) {
        /* equip SLOT id: Progress.equip[SLOT] = param row id (-1 empty), slots in CharaInitParam order (progress.h
         * EQ_*: 0 L1, 1 R1, 2 L2, 3 R2, 4-7 ammo, 8 helm, 9 armour, 10 gauntlets, 11 legs, 12-13 rings, 14-18 quick) */
        if (a >= EQ_SLOTS)
            return printf("TEST error equip slot %lu (0..%d)\n", a, EQ_SLOTS - 1), -1;
        prog.equip[a] = (s32)(long)b, prog.equip_inv[a] = 0, progress_touch();
        stat_recalc = 1;
    } else if (!strcmp(w, "dur") && sscanf(r, "%lu %lu", &a, &b) == 2) {
        /* dur ID n: the first held entry of weapon (or worn armour) id at durability n (its wear = durabilityMax - n) */
        const int mx = item_dur_max(a);
        int i = 0;
        while (i < prog.inv_count && prog.inv[i].id != a)
            i++;
        if (!mx || i == prog.inv_count || (int)b > mx)
            return printf("TEST error dur %lu %lu: no such item held, or over its durabilityMax\n", a, b), -1;
        prog.inv[i].wear = (u16)(mx - b), progress_touch();
        stat_recalc = 1;
    } else if (!strcmp(w, "save"))
        return save_write(pl) ? (printf("TEST error save failed (device %d)\n", device), -1) : 0;
    else if (!strcmp(w, "load"))
        return save_load() ? 0 : (printf("TEST error load: no valid save\n"), -1);
    else if (!strcmp(w, "card") && sscanf(r, "%15s", what) == 1) {  /* 0 out, 1 in, NAME another one (host:) */
        pulled = !strcmp(what, "0");
        if (!pulled && strcmp(what, "1"))
            snprintf(host_name, sizeof host_name, "%s", what);
    }
    else if (!strcmp(w, "wipe")) {
        for (int k = 0; k < SAVE_GAMES; k++)
            save_delete(k);
        seq = 0, game = 0, half = 1, kept = 0;
    } else if (!strcmp(w, "check") && sscanf(r, " %15s%n", what, &k) == 1) {
        r += k;
        if (!strcmp(what, "flag") && sscanf(r, "%lu %lu", &a, &b) == 2) {
            char t[24];
            snprintf(t, sizeof t, "flag %lu", a);
            return check(t, flag_get(a), b);
        }
        if (!strcmp(what, "flags") && sscanf(r, "%lu %lu %lu", &a, &b, &c) == 3) {
            char t[32];
            snprintf(t, sizeof t, "flags %lu-%lu", a, b);
            return check(t, flag_range_count(a, b), c);
        }
        if (!strcmp(what, "souls") && sscanf(r, "%lu", &a) == 1)
            return check("souls", prog.souls, a);
        if (!strcmp(what, "dur") && sscanf(r, "%lu %lu", &a, &b) == 2) {  /* check dur ID n */
            const int mx = item_dur_max(a);
            int i = 0;
            while (i < prog.inv_count && prog.inv[i].id != a)
                i++;
            return check("dur", mx && i < prog.inv_count ? mx - prog.inv[i].wear : -1, b);
        }
        if (!strcmp(what, "item") && sscanf(r, "%li %lu", (long *)&a, &b) == 2)
            return check("item", inv_count(a), b);
        if (!strcmp(what, "estus") && sscanf(r, "%lu", &a) == 1)
            return check("estus", prog.estus, a);
        if (!strcmp(what, "loaded") && sscanf(r, "%lu", &a) == 1)
            return check("loaded", loaded, a);
        if (!strcmp(what, "deaths") && pl && sscanf(r, "%lu", &a) == 1)
            return check("deaths", pl->deaths, a);
        long hp, st, def;  /* derived stats from the save's stats / equipment (chrstat.c) */
        if (!strcmp(what, "chrstat") && sscanf(r, "%ld %ld %ld", &hp, &st, &def) == 3) {
            int ok = chr_stats.valid && chr_stats.hp_max == hp && chr_stats.stamina_max == st &&
                     (int)chr_stats.def[EL_PHYS] == def;
            printf("TEST %scheck chrstat %ld %ld %ld: hp %d stamina %d def %d%s\n", ok ? "" : "error ", hp, st, def,
                   chr_stats.hp_max, chr_stats.stamina_max, (int)chr_stats.def[EL_PHYS], ok ? " ok" : "");
            return ok ? 0 : -1;
        }
        if (!strcmp(what, "seq") && sscanf(r, "%lu", &a) == 1)  /* sequence of the last save written or loaded, 0 after wipe */
            return check("seq", seq, a);
        float px, py, pz, pr;  /* the player within r m of (x, y, z): a walked route really got there */
        if (!strcmp(what, "near") && pl && sscanf(r, "%f %f %f %f", &px, &py, &pz, &pr) == 4) {
            float dx = pl->pos.x - px, dy = pl->pos.y - py, dz = pl->pos.z - pz, d = sqrtf(dx * dx + dy * dy + dz * dz);
            printf("TEST %scheck near %.2f %.2f %.2f %.1f: at %.2f %.2f %.2f (%.2f m)%s\n", d <= pr ? "" : "error ",
                   px, py, pz, pr, pl->pos.x, pl->pos.y, pl->pos.z, d, d <= pr ? " ok" : "");
            return d <= pr ? 0 : -1;
        }
        printf("TEST error check: bad '%s'\n", line);
        return -1;
    } else {
        printf("TEST error bad command '%s'\n", line);
        return -1;
    }
    return 0;
}
