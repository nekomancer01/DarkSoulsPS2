/* Bullets: see bullet.h. The rows' meanings are the game's paramdef descriptions (BULLET_PARAM_ST); how DSR's bullet
 * module (BulletIns / BulletManImpl / BulletEmitter, 0x14041xxxx-0x14042xxxx: its Wait / Fly / Explosion states each
 * take a row along the HitBulletID chain, the Explosion slot's being the bullet launched at the end) uses them is
 * READ from the exe where marked (shelf fidelity/arts/exe). */
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "bullet.h"
#include "combat_data.h"
#include "collision.h"
#include "testscript.h"
#include "speffect.h"
#include "render.h"
#include "model.h"
#include "weapres.h"

const AtkRow *combat_atk_row(int variation, int id);        /* combat.c */
const BulletRow *combat_bullet_row(int variation, int id);  /* combat.c */

#define DEG 0.017453293f
#define LISTS 16  /* hit lists: a chain (isUseSharedHitList) shares its launcher's */
#define TRAIL_N 16         /* tracer samples a bullet keeps (TrailMaxTime 0.5 s at 30 fps) */
#define BULLET_TRAIL_W 0.011f  /* m: the tracer's Scale1Y / Scale2Y unit (ASSUMED from live DSR: the Longbow's streak
                                * 3 px of 1050 at 5 m, 1.1 cm, at its head) */
/* half a strip TRAIL_MIN_PX pixels wide per metre of depth, in the follow camera's 43 deg view of 448 lines */
#define TRAIL_MIN_PX 1.3f
#define TRAIL_PX (TRAIL_MIN_PX * 0.5f * 2 * 0.39391f / 448)  /* (tan 21.5 deg) */
#define SURFACE_GAP 0.02f  /* m off the map a bullet stops at (ASSUMED: DSR's casts ignore a start in contact) */

enum { END_LIFE, END_CHR, END_MAP };

typedef struct {
    unsigned mask;            /* combat slots hit (combat_sweep_list) */
    float when[32];           /* clock_s when each was hit (dmgHitRecordLifeTime lets it be hit again after) */
    int users;
} HitList;

typedef struct {
    int live;
    BulletRow row;            /* a copy: the variation's entry may be replaced while it flies */
    BulletOwner o;
    float pos[3], dir[3];     /* dir: unit, along the shot (pitch included) */
    float speed, fall;        /* speed along dir; vertical speed from gravity (m/s, + up) */
    float age, flown;         /* s, m along its path */
    float follow[3];          /* FollowType: its offset from the shooter's feet */
    int list;                 /* its hit list */
    int stuck;                /* an arrow in the map: drawn, no longer flying, until its life ends */
    float trail[TRAIL_N][4];  /* its tracer's samples: position and bullet time, newest at trail_head - 1 */
    int trail_head, trail_n;
} Bullet;

static Bullet pool[BULLET_MAX];
static float clock_s;  /* bullet time for the hit lists (a chain's bullets share a list: one clock, not each one's age) */
static HitList lists[LISTS];
BulletStats bullet_stats;

static int new_list(void)
{
    for (int i = 0; i < LISTS; i++)
        if (!lists[i].users) {
            memset(&lists[i], 0, sizeof lists[i]);
            return i;
        }
    return -1;
}

static void drop(Bullet *b)
{
    if (b->list >= 0 && lists[b->list].users > 0)
        lists[b->list].users--;
    b->live = 0;
}

/* One bullet of row r leaving pos along (yaw, pitch); list: the hit list it joins (-1 a new one) */
static int spawn(const BulletOwner *o, const BulletRow *r, const float pos[3], float yaw, float pitch, int list)
{
    Bullet *b = 0;
    for (int i = 0; i < BULLET_MAX && !b; i++)
        if (!pool[i].live)
            b = &pool[i];
    if (!b)
        return 0;
    if (list < 0 && (list = new_list()) < 0)
        return 0;
    memset(b, 0, sizeof *b);
    b->live = 1, b->row = *r, b->o = *o, b->list = list;
    lists[list].users++;
    memcpy(b->pos, pos, 12);
    const float cp = cosf(pitch);
    b->dir[0] = sinf(yaw) * cp, b->dir[1] = sinf(pitch), b->dir[2] = cosf(yaw) * cp;
    b->speed = r->v0;
    if (o->pos)
        for (int k = 0; k < 3; k++)
            b->follow[k] = pos[k] - o->pos[k];
    bullet_stats.launched++, bullet_stats.last_id = r->id;
    if (test_active())
        printf("bullet: launch %d at %.3f %.3f %.3f yaw %.1f pitch %.1f list %d\n", r->id, pos[0], pos[1], pos[2],
               yaw / DEG, pitch / DEG, list);
    return 1;
}

/* numShoot bullets, shot i turned (shootAngle + i x shootAngleInterval) about the base yaw and pitched by shootAngleXZ
 * (deg above the horizontal: the Drake Sword's -30 dives into the ground) (READ: the emitter FUN_140421810) */
static int launch_row(const BulletOwner *o, const BulletRow *r, const float pos[3], float yaw, float pitch_aim,
                      int list)
{
    const int n = r->num > 0 ? r->num : 1;
    if (r->sp_shooter > 0 && o->src)  /* spEffectIDForShooter: once a volley (READ: FUN_140422a70; Havel's buffs) */
        sp_apply(o->src, o->variation, r->sp_shooter, SP_SELF);
    int got = 0;
    for (int i = 0; i < n; i++) {
        const float y = yaw + (r->ang + i * r->ang_iv) * DEG;
        got += spawn(o, r, pos, y, pitch_aim + r->pitch * DEG, list);
    }
    return got;
}

int bullet_launch(const BulletOwner *o, int id, const float pos[3], float yaw, float pitch, const float *aim)
{
    const BulletRow *r = combat_bullet_row(o->variation, id);
    if (!r)
        return 0;
    if (aim && r->lock_ang > 0) {
        /* toward the lock target within lockShootLimitAng (ASSUMED: the limit is on the yaw and the pitch alike) */
        const float dx = aim[0] - pos[0], dy = aim[1] - pos[1], dz = aim[2] - pos[2];
        const float h = sqrtf(dx * dx + dz * dz), lim = r->lock_ang * DEG;
        float dyaw = atan2f(dx, dz) - yaw;
        while (dyaw > 3.14159265f)
            dyaw -= 6.2831853f;
        while (dyaw < -3.14159265f)
            dyaw += 6.2831853f;
        yaw += dyaw > lim ? lim : dyaw < -lim ? -lim : dyaw;
        pitch = atan2f(dy, h > 1e-3f ? h : 1e-3f);
        pitch = pitch > lim ? lim : pitch < -lim ? -lim : pitch;
    }
    return launch_row(o, r, pos, yaw, pitch, -1);
}

/* Does the end launch the row's HitBulletID: its launchConditionType (READ, FUN_140427380 on the ending bullet's own
 * row: 0 always, 254 at the end of its life only, 255 on a hit only - the Drake Sword's hops go on while each meets the
 * ground; 1 / 2 on hit codes 0x14-0x15 / 0x14-0x17, whose meaning was not found: GUESS ordinary hits, the Dragonslayer
 * Spear's bolt bursting where it strikes) */
static int launches(int cond, int why)
{
    if (cond == 254)
        return why == END_LIFE;
    if (cond == 255 || cond == 1 || cond == 2)
        return why != END_LIFE;
    return 1;
}

static void end(Bullet *b, int why)
{
    if (b->o.ammo && why == END_MAP && b->row.child <= 0 && b->row.life >= 0 && b->age < b->row.life) {
        b->stuck = 1;  /* an arrow / bolt stays in the map (ASSUMED: for the rest of its life) */
        if (b->list >= 0 && lists[b->list].users > 0)  /* (it hits nothing more: its hit list goes) */
            lists[b->list].users--;
        b->list = -1;
        bullet_stats.ended++, bullet_stats.last_reason = why;
        memcpy(bullet_stats.last_pos, b->pos, 12);
        if (test_active())
            printf("bullet: %d stuck at %.2f %.2f %.2f after %.3f s, %.2f m\n", b->row.id, b->pos[0], b->pos[1],
                   b->pos[2], b->age, b->flown);
        return;
    }
    bullet_stats.ended++, bullet_stats.last_reason = why;
    memcpy(bullet_stats.last_pos, b->pos, 12);
    if (test_active())
        printf("bullet: end %d %s at %.2f %.2f %.2f after %.3f s, %.2f m\n", b->row.id,
               why == END_LIFE ? "life" : why == END_CHR ? "chr" : "map", b->pos[0], b->pos[1], b->pos[2], b->age,
               b->flown);
    const BulletRow *c = b->row.child > 0 && launches(b->row.launch, why) ? combat_bullet_row(b->o.variation, b->row.child)
                                                                         : 0;
    if (c) {
        /* from where it ended (the hit point, or where its life ran out) with its heading, the orientation the
         * ballistic update gives it along its velocity; EmittePosType 2 (the Drake Sword's hops) 1 m higher on that
         * heading made level (READ: FUN_140427380, the emitter's (0, 1.0, 0)); the chain's hit list when both share it
         * (isUseSharedHitList) */
        float vx = b->dir[0] * b->speed, vz = b->dir[2] * b->speed, vy = b->dir[1] * b->speed + b->fall;
        if (vx * vx + vz * vz + vy * vy < 1e-6f)  /* a bullet that never moved (Havel's buffs): its shot's heading */
            vx = b->dir[0], vz = b->dir[2], vy = b->dir[1];
        const float yaw = atan2f(vx, vz);
        float pitch = atan2f(vy, sqrtf(vx * vx + vz * vz)), at[3] = {b->pos[0], b->pos[1], b->pos[2]};
        if (c->emit == 2)
            pitch = 0, at[1] += 1.0f;
        const int list = c->shared && b->row.shared ? b->list : -1;
        Bullet keep = *b;
        drop(b);
        if (list >= 0)
            lists[list].users++;  /* (held across the launch) */
        launch_row(&keep.o, c, at, yaw, pitch, list);
        if (list >= 0)
            lists[list].users--;
        return;
    }
    drop(b);
}

/* The hit of a bullet's AtkParam_Pc row on the shooter's attack rating. ASSUMED: each element is the row's own attack
 * (atkPhys .. atkThun: the Dragonslayer Spear's lightning 270) plus the shooter's rating x its correction / 100 (the
 * Drake Sword's 135 %); the poise damage the weapon's x atkSuperArmorCorrection / 100 */
static int attack(const Bullet *b, CombatAttack *atk)
{
    const AtkRow *ar = b->row.atk > 0 ? combat_atk_row(b->o.variation, b->row.atk) : 0;
    if (!ar)
        return 0;
    memset(atk, 0, sizeof *atk);
    atk->team = b->o.team, atk->atk_param = ar->id;
    atk->phys = ar->base[0] + b->o.ar[0] * ar->phys_corr / 100.0f, atk->atk_phys_rate = 1;
    const int corr[3] = {ar->mag_corr, ar->fire_corr, ar->thun_corr};
    for (int e = 0; e < 3; e++)
        atk->el[e] = ar->base[1 + e] + b->o.ar[1 + e] * corr[e] / 100.0f, atk->el_rate[e] = 1;
    if (atk->phys <= 0 && atk->el[0] <= 0 && atk->el[1] <= 0 && atk->el[2] <= 0)
        return 0;  /* no damage (the rows of the specials that only carry an effect: touch() instead) */
    atk->poise_dmg = b->o.poise_dmg * ar->sa_corr / 100.0f;
    atk->damage_level = ar->dmg_level, atk->attr = ar->attr, atk->knock = ar->knock;
    atk->stam_dmg = ar->stam;
    atk->src = b->o.src;
    memcpy(atk->src_pos, b->pos, 12);
    atk->window = -1;  /* (combat_sweep_list keeps the bullet's own hit list) */
    return 1;
}

/* A bullet that carries spEffectId0 but no damage (the Stone Greatsword's aura, the Channeler's Trident's dance):
 * what it touches (its hit list as a damaging one's; isHitBothTeam: its own side too, never the shooter) gets the
 * effect, as the row's target flags allow */
static int touch(Bullet *b, const float a[3], const float c[3], float rad, unsigned *got)
{
    CombatAttack t;
    memset(&t, 0, sizeof t);
    t.team = b->row.both ? -1 : -2 - b->o.team, t.src = b->o.src;
    const int n = combat_sweep_list(a, c, rad, &t, &lists[b->list].mask, got);
    for (int i = 0; i < 32 && n; i++)
        if (*got >> i & 1) {
            CombatChr *ch = combat_chr(i);
            sp_apply(ch, b->o.variation, b->row.sp, ch && ch->team == b->o.team ? SP_FRIEND : SP_ENEMY);
        }
    return n;
}

static void step(Bullet *b, float dt)
{
    const BulletRow *r = &b->row;
    b->age += dt;
    if (b->stuck) {
        if (r->life >= 0 && b->age >= r->life)
            drop(b);
        return;
    }
    const int in_range = b->flown < r->dist * (100 + b->o.dist_rate) / 100.0f;
    if (b->age >= r->acc_time)
        b->speed += (in_range ? r->acc_in : r->acc_out) * dt;
    if (r->vmax > 0 && b->speed > r->vmax)
        b->speed = r->vmax;
    if (b->speed < r->vmin)
        b->speed = r->vmin;
    b->fall -= (in_range ? r->grav_in : r->grav_out) * dt;
    float prev[3], to[3];
    memcpy(prev, b->pos, 12);
    const int riding = (r->follow == 1 || r->follow == 2) && b->o.pos;
    if (riding) {
        /* FollowType 1 / 2 (Wait state): on the shooter, 2 snapped to its root each frame (READ: FUN_140424c50; the
         * root anchor INFERRED; the Stone Greatsword's ring); 1's eased fan offset is not modelled (no weapon uses it) */
        for (int k = 0; k < 3; k++)
            to[k] = b->o.pos[k];
    } else {
        for (int k = 0; k < 3; k++)
            to[k] = prev[k] + b->dir[k] * b->speed * dt;
        to[1] += b->fall * dt;
    }
    b->flown += b->speed * dt;
    const float rad = r->r1 > r->r0 && r->spread > 0 ? r->r0 + (r->r1 - r->r0) * fminf(1, b->age / r->spread) : r->r0;
    /* the map: the segment flown (its centre line); not for the rows that pass through it */
    ColHit h;
    /* (not a bullet riding its shooter: its path is the shooter's, from the dummy poly down to the feet on the floor
     * on its first frame, then along the floor) */
    if (!r->pen_map && !riding && col_ray(prev, to, COL_SOLID, &h)) {
        /* it stops just off the surface (the normal faces the ray's start): a bullet it launches from there does not
         * meet the same face at once (col_ray is two-sided; a shot leaving the face would end where it starts) */
        for (int k = 0; k < 3; k++)
            b->pos[k] = prev[k] + (to[k] - prev[k]) * h.t + h.n[k] * SURFACE_GAP;
        CombatAttack atk;
        if (attack(b, &atk)) {
            unsigned got;
            bullet_stats.hits += combat_sweep_list(prev, b->pos, rad, &atk, &lists[b->list].mask, &got);
        }
        end(b, END_MAP);
        return;
    }
    memcpy(b->pos, to, 12);
    if (r->tr_time > 0) {  /* the tracer's sample this frame */
        float *s = b->trail[b->trail_head];
        s[0] = b->pos[0], s[1] = b->pos[1], s[2] = b->pos[2], s[3] = b->age;
        b->trail_head = (b->trail_head + 1) % TRAIL_N;
        b->trail_n += b->trail_n < TRAIL_N;
    }
    /* characters: the swept sphere; a target leaves the hit list after dmgHitRecordLifeTime (> 0) */
    HitList *L = &lists[b->list];
    if (r->rehit > 0)
        for (int i = 0; i < 32; i++)
            if ((L->mask >> i & 1) && clock_s - L->when[i] >= r->rehit)
                L->mask &= ~(1u << i);
    CombatAttack atk;
    unsigned got = 0;
    if (!attack(b, &atk)) {
        if (r->sp > 0)
            touch(b, prev, b->pos, rad, &got);
        for (int i = 0; i < 32; i++)
            if (got >> i & 1)
                L->when[i] = clock_s;
    } else {
        const int n = combat_sweep_list(prev, b->pos, rad, &atk, &L->mask, &got);
        for (int i = 0; i < 32; i++)
            if (got >> i & 1) {
                L->when[i] = clock_s;
                if (r->sp > 0)  /* spEffectId0 with the damage */
                    sp_apply(combat_chr(i), b->o.variation, r->sp, SP_ENEMY);
            }
        bullet_stats.hits += n;
        if (n && !r->pen) {
            end(b, END_CHR);
            return;
        }
    }
    if (r->life >= 0 && b->age >= r->life)
        end(b, END_LIFE);
}

void bullet_update(float dt)
{
    if (dt <= 0)
        return;
    clock_s += dt;
    /* (a bullet launched by an end this frame first moves next frame: it starts where its launcher ended) */
    int n = 0, idx[BULLET_MAX];
    for (int i = 0; i < BULLET_MAX; i++)
        if (pool[i].live)
            idx[n++] = i;
    for (int k = 0; k < n; k++)
        if (pool[idx[k]].live)
            step(&pool[idx[k]], dt);
}

int bullet_live(void)
{
    int n = 0;
    for (int i = 0; i < BULLET_MAX; i++)
        n += pool[i].live;
    return n;
}

int bullet_uses_variation(int variation)
{
    for (int i = 0; i < BULLET_MAX; i++)
        if (pool[i].live && pool[i].o.variation == variation)
            return 1;
    return 0;
}

void bullet_forget(const CombatChr *c)
{
    for (int i = 0; c && i < BULLET_MAX; i++)
        if (pool[i].live && pool[i].o.src == c)
            drop(&pool[i]);
}

void bullet_clear(void)
{
    memset(pool, 0, sizeof pool);
    memset(lists, 0, sizeof lists);
}

/* The tracer (its sfxId_Bullet effect's action 40): the samples younger than TrailMaxTime as a strip facing the
 * camera, its width Scale1Y at the head to Scale2Y at the tail, additive, each sample's alpha fading with its age
 * (ASSUMED as the weapon trail, trail.c: untextured; live DSR's streak: a faint grey, as the colour's 0.1 alpha) */
static void draw_trail(const Bullet *u)
{
    const BulletRow *r = &u->row;
    ClipVert v[4];
    for (int k = 0; k + 1 < u->trail_n; k++) {
        const float *a = u->trail[(u->trail_head + TRAIL_N - 1 - k) % TRAIL_N];
        const float *c = u->trail[(u->trail_head + TRAIL_N - 2 - k) % TRAIL_N];
        const float ka = (u->age - a[3]) / r->tr_time, kc = (u->age - c[3]) / r->tr_time;
        if (kc >= 1)
            break;
        V3 pa = r_view(v3(a[0], a[1], a[2])), pc = r_view(v3(c[0], c[1], c[2]));
        float dx = pc.x - pa.x, dy = pc.y - pa.y, l = sqrtf(dx * dx + dy * dy);
        if (l < 1e-5f)
            continue;
        const float nx = -dy / l, ny = dx / l;  /* (across the strip in the view plane) */
        /* (never under TRAIL_MIN_PX of the 448-line frame: DSR's 1.1 cm streak is 3 px of its 1050 lines at 5 m, 1.3
         * px of 448; thinner, the GS's unsmoothed triangles miss the pixel centres and the streak is gone) */
        float wa = BULLET_TRAIL_W * (r->tr_w[0] + (r->tr_w[1] - r->tr_w[0]) * ka) * 0.5f;
        float wc = BULLET_TRAIL_W * (r->tr_w[0] + (r->tr_w[1] - r->tr_w[0]) * kc) * 0.5f;
        wa = wa < pa.z * TRAIL_PX ? pa.z * TRAIL_PX : wa, wc = wc < pc.z * TRAIL_PX ? pc.z * TRAIL_PX : wc;
        const float aa = r->tr_rgba[3] * (1 - ka), ac = r->tr_rgba[3] * (1 - kc);
        const float rr = r->tr_rgba[0], gg = r->tr_rgba[1], bb = r->tr_rgba[2];
        v[0] = (ClipVert){pa.x + nx * wa, pa.y + ny * wa, pa.z, 0, 0, rr, gg, bb, aa};
        v[1] = (ClipVert){pa.x - nx * wa, pa.y - ny * wa, pa.z, 0, 0, rr, gg, bb, aa};
        v[2] = (ClipVert){pc.x - nx * wc, pc.y - ny * wc, pc.z, 0, 0, rr, gg, bb, ac};
        v[3] = (ClipVert){pc.x + nx * wc, pc.y + ny * wc, pc.z, 0, 0, rr, gg, bb, ac};
        r_tri_clip(NULL, &v[0], &v[1], &v[2], 0, R_BLEND | R_ADD);
        r_tri_clip(NULL, &v[0], &v[2], &v[3], 0, R_BLEND | R_ADD);
    }
}

void bullet_draw(void)
{
    for (int i = 0; i < BULLET_MAX; i++) {
        const Bullet *u = &pool[i];
        if (!u->live || !u->o.ammo)
            continue;
        if (u->row.tr_time > 0 && u->trail_n > 1)
            draw_trail(u);
        float d[3] = {u->dir[0] * u->speed, u->dir[1] * u->speed + u->fall, u->dir[2] * u->speed};
        float n = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
        if (n <= 0)
            d[0] = u->dir[0], d[1] = u->dir[1], d[2] = u->dir[2], n = 1;
        const Model *wm = u->row.model > 0 ? weapres_mesh(u->row.model) : 0;
        if (wm) {
            /* the model its sfxId_Bullet effect draws (FFX action 61: the arrow s01600 / the bolt s01700, the tip at
             * the origin, the shaft along -Z) with +Z along the flight, at the action's scale */
            float z[3] = {d[0] / n, d[1] / n, d[2] / n}, x[3] = {z[2], 0, -z[0]};
            float xl = sqrtf(x[0] * x[0] + x[2] * x[2]);
            if (xl < 1e-4f)
                x[0] = 1, x[2] = 0, xl = 1;
            x[0] /= xl, x[2] /= xl;
            const float y[3] = {z[1] * x[2] - z[2] * x[1], z[2] * x[0] - z[0] * x[2], z[0] * x[1] - z[1] * x[0]};
            const float *s = u->row.model_scale;
            /* (weapons.pak's meshes are flipped 180 deg about Z as DS1 holds weapons: x and y negated back) */
            float w[1][12] = {{-x[0] * s[0], -y[0] * s[1], z[0] * s[2], -x[1] * s[0], -y[1] * s[1], z[1] * s[2],
                               -x[2] * s[0], -y[2] * s[1], z[2] * s[2], u->pos[0], u->pos[1], u->pos[2]}};
            mdl_draw_world(wm, (const float (*)[12])w, v3(u->pos[0], u->pos[1], u->pos[2]), 0);
        }
        /* (its model not resident yet: nothing; live DSR's arrow is a speck, its streak the tracer above) */
    }
}
