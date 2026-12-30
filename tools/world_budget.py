#!/usr/bin/env python3
"""World budget check across blocks (world streaming v2, TECH_DEBT world-10).

export_map.py's spot budget solve (solve_budget) sizes each block on its own: near level within WS_R0 of a navmesh
point under WS_B0, coarse level within WS_R1_IN..WS_R1 under WS_B1. At runtime the arena holds every block's items at
once, so near a seam two or three blocks' levels add up, and nothing checked the sum. This tool reads each block's
map.bin.cells.json (export_map.py: per cell its box and its bytes by level, the navmesh spots) and measures, at every
spot of every block, what all blocks together ask of the arena:

  near    near parts of cells within NEAR_R (mapstream.c MS_R0_DRAW: map.c draws them there), measured to the cell's
          box clipped to its cube (NEAR_CUBE, mapstream.h cell_near_d2)
  coarse  coarse level of cells from NEAR_R to PIN_R (MS_R1_PIN, pinned), and of nearer cells without a near level
          (MS_ONE_LOD: a cell whose near parts are in leaves its coarse level to them)
  kept    kept meshes (resident, not coarse) of cells within PIN_R
  far     the backdrop and sky of the spot's own block (pinned)

The sum is checked against ROOM (KB): with the arena's pools (mapstream.c MS_POOLS, the Burg plan's step B2) the visual
room is the arena's build-constant size (world_i.h WORLD_ARENA_KB) less the structural pool (wplan.c world_struct_bytes, computed here the
same way from world.bin's links and the blocks' lite-set entries: "structural_kb") and the misc pool (largest relief +
largest texture buffer + WORLD_MISC_EXTRA), x MS_FILL_PCT 92 %; without world.bin, the old ROOM_KB (one neighbour's
lite set of up to 2064 KB out). The per-block budgets the per-block budgets are summed across blocks (near within WS_R0 against WS_B0,
coarse within WS_R1_IN..WS_R1 against WS_B1) to show what the seams add. Writes <out>.json and prints one line each.

  world_budget.py <out.json> <gen dir> [<gen dir> ...] [--room KB] [--strict]

--strict: exit 1 when a spot is over ROOM (the build only warns: the solve's error caps leave dense spots over).
Numbers are box distances, as mapstream.c ranks items."""
import json
import os
import struct
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import residency  # noqa: E402 (ps2/proto/src/residency.h: the radii, the arena, the per-block budgets)

RES = residency.RES
NEAR_R = float(RES["RES_NEAR_R"])  # mapstream.c MS_R0_DRAW
PIN_R = 64.0    # the soft tier's outer edge (coarse HARD_R..PIN_R); the runtime pins the coarse level to RES_PIN_R (HARD_R)
                # (= HARD_R) and wants the ring beyond at a lower class out to MS_R_HZN 48 m; 64 m keeps the soft-tier log
                # comparable with the numbers before the Burg plan's B3
WS_R0, WS_R1_IN, WS_R1 = 30.0, 16.0, 96.0  # export_map.py
ROOM_KB = 10240 * 92 // 100 - 2064  # the budget's 10 MB arena (without world.bin)
ARENA_KB = RES["RES_ARENA_KB"]  # world.c WORLD_ARENA_KB: the arena's build-constant size
FILL_PCT = RES["RES_FILL_PCT"]  # mapstream.c MS_FILL_PCT
WORLD_SLOTS = 4      # world_i.h: lite sets on at once
POOL_SLOTS = 3       # world_i.h WORLD_POOL_SLOTS: the structural pool is sized for this many per link
MISC_EXTRA_KB = 640  # world.c WORLD_MISC_EXTRA
KEPT_HZN = True  # world.c: a kept-only block keeps its horizon
DG_LITE = os.environ.get("WORLD_DG_LITE", "1") != "0"  # world.c WORLD_DG_LITE (default 1)
NAV_LITE = os.environ.get("WORLD_NAV_LITE", "1") != "0"  # world_i.h WORLD_NAV_LITE (default 1): E_ENM
CHR_LITE = os.environ.get("WORLD_CHR_LITE", "1") != "0"  # world_i.h WORLD_CHR_LITE (default 1): E_ENM too, E_AI
AI_UNLOAD = os.environ.get("WORLD_AI_UNLOAD", "1") != "0"  # world_i.h WORLD_AI_UNLOAD (default 1, with CHR_LITE): E_AI
HEAD_TEX = os.environ.get("WORLD_HEAD_TEX", "1") != "0"  # world_i.h WORLD_HEAD_TEX: E_AI / E_OBJH in the texture buffer
FX_LITE = os.environ.get("WORLD_FX_LITE", "1") != "0"  # world_i.h WORLD_FX_LITE (default 1): E_FXH
OBJ_LITE = os.environ.get("WORLD_OBJ_LITE", "1") != "0"  # world_i.h WORLD_OBJ_LITE (default 1): E_OBJH
STRUCT_WHOLE = int(os.environ.get("WORLD_STRUCT_WHOLE", 2))  # world.c WORLD_STRUCT_WHOLE
LITE_DIET = os.environ.get("WORLD_LITE_DIET", "1") != "0"  # world.c WORLD_LITE_DIET


def r128(n):
    return (n + 127) & ~127


# MAP_LZ4 (Makefile MAP_LZ4, default 0; only then does anything below change): the streamed items are LZ4 frames decoded in
# place in the arena, so a compressed item's slot is raw + LZ_SLACK(packed) (src/mslz.h; tools/lz4items.py), counted in
# the hard tier with the items; the block's lzidx.bin comes with its tables (world.c E_LZIDX, kept while the block is on:
# the lean set keeps it too); the disc rows are the packed sizes. Frames are cut so a slot stays <= one arena page
# (LZ_GRP_CAP: bigger ones are stored raw, no slack); the per-frame slack is summed from the block's lzidx.bin and applied
# as a ratio to the cells.json byte columns (the near column by the near parts' ratio, coarse + kept by the res frames')
MAP_LZ4 = os.environ.get("MAP_LZ4", "0") == "1"
LZ_SCALE = {}  # block -> dict(near, res (slack / raw), slack_kb, lzidx_kb, disc_raw_kb, disc_kb) from lz_info
MS_PAGE_KB, MS_GRAN_B, MS_SMALL_KB = 64.0, 256, 8.0  # msarena.h MS_PAGE / MS_GRAN, mapstream_i.h MS_SMALL_KB


def group_kb(kb):
    """KB of what the arena takes for items of `kb` KB (an array): a group over a page takes whole pages
    (ceil(bytes / 65536) * 65536, msread.c msa_alloc_range), one of a page or less whole granules (msa_alloc_k packs
    those side by side in a page; rounding them to pages failed 38565 spots on the 26-block world, 2026-11-28). The cells
    sidecar has one size per cell and level, so this rounds that sum: a level of several groups may take a little more."""
    b = np.asarray(kb, np.float64) * 1024
    pg = np.ceil(b / (MS_PAGE_KB * 1024)) * MS_PAGE_KB
    gr = np.ceil(b / MS_GRAN_B) * MS_GRAN_B / 1024
    return np.where(b > MS_PAGE_KB * 1024, pg, gr)


def spot_hard_want(near_kb, coarse_kb, kept_kb):
    """a spot's hard tier in KB, page-rounded: the sum of group_kb over each in-range (cell, level) item's sizes, the
    arrays being the sizes of the items in range of the spot (tools/world_budget.py --strict gates it against the room)"""
    return float(group_kb(near_kb).sum() + group_kb(coarse_kb).sum() + group_kb(kept_kb).sum())


COL_TILES = os.environ.get("COL_TILES", "1") != "0"  # world.c / coltile.c (Makefile COL_TILES)
CT_WANT_R, CT_WANT_Y, CT_BUDGET_M = 48.0, 16.0, 4.0  # coltile.c
CT_PAGE_G = (64 << 10) // 256  # granules per arena page (msarena.h MS_PAGE / MS_GRAN)


def col_pages(d):
    """a block's paged collision.bin (export_collision.py COL_TILE) -> (index bytes, [(lo, hi, bytes)]) or None"""
    import struct
    p = os.path.join(d, "collision.bin")
    if not COL_TILES or not os.path.exists(p):
        return None
    b = open(p, "rb").read()
    if b[:4] != b"DCOL" or struct.unpack_from("<I", b, 4)[0] != 2:
        return None
    ntris = struct.unpack_from("<I", b, 12)[0]
    org, sc = struct.unpack_from("<3f", b, 16), struct.unpack_from("<f", b, 28)[0]
    pat_off, npat, gid_off = struct.unpack_from("<3I", b, 72)
    for at, mg in (((pat_off + 2 * npat + 15) & ~15, b"CTP2"), ((gid_off + 2 * ntris + 15) & ~15, b"CTP1")):
        if b[at:at + 4] == mg:
            break
    else:
        return None
    npg, lo_b = struct.unpack_from("<2I", b, at + 4)
    pages = []
    for i in range(npg):
        r = struct.unpack_from("<3hHIII3h3h", b, at + 16 + 32 * i)
        pages.append(([org[k] + r[7 + k] * sc for k in range(3)], [org[k] + r[10 + k] * sc for k in range(3)], r[6]))
    return lo_b, pages


def col_pack_pages(g):
    """coltile.c pack_pages: arena pages tiles of g granules take, first fit largest first (one over a page: whole
    pages of its own)"""
    big, fr = 0, []
    for q in sorted(g, reverse=True):
        if q > CT_PAGE_G:
            big += -(-q // CT_PAGE_G)
            continue
        for k, f in enumerate(fr):
            if f >= q:
                fr[k] -= q
                break
        else:
            fr.append(CT_PAGE_G - q)
    return big + len(fr)


def col_budget(blocks):
    """coltile.c coltile_budget: over every page's box centre, the pages of all blocks within the want window + a
    margin, packed into the tiles' region (MS_POOL_TILE) page by page: bytes, whole 64 KB pages"""
    allp = [pg for pages in blocks for pg in pages]
    if not allp:
        return 0
    lo = np.array([p[0] for p in allp]); hi = np.array([p[1] for p in allp])
    ng = (np.array([p[2] for p in allp]) + 255) // 256
    C = (lo + hi) / 2
    R, Y = CT_WANT_R + CT_BUDGET_M, CT_WANT_Y + CT_BUDGET_M
    best = 0  # pages
    for c in C:
        dx = np.maximum(0, np.maximum(lo[:, 0] - c[0], c[0] - hi[:, 0]))
        dz = np.maximum(0, np.maximum(lo[:, 2] - c[2], c[2] - hi[:, 2]))
        dy = np.maximum(0, np.maximum(lo[:, 1] - c[1], c[1] - hi[:, 1]))
        g = ng[(dx * dx + dz * dz <= R * R) & (dy <= Y)]
        big = g > CT_PAGE_G
        # first fit leaves at most one page half empty or less: a window under that bound cannot beat best (coltile.c)
        if int((-(-g[big] // CT_PAGE_G)).sum()) + 2 * int(g[~big].sum()) // CT_PAGE_G + 1 <= best:
            continue
        best = max(best, col_pack_pages([int(q) for q in g]))
    return best * CT_PAGE_G * 256


EV_SHARED = True  # world.c: one events.bin per map


def ev_parts(d):
    """world.c ev_split: (bytes of the block's own events part, the whole events.bin) or (whole, 0) when not split"""
    from export_emevd import VERSION
    p = os.path.join(d, "events.bin")
    if not os.path.exists(p):
        return 0, 0
    b = open(p, "rb").read()
    if not EV_SHARED or len(b) < 96 or b[:4] != b"EVB1" or struct.unpack_from("<I", b, 4)[0] != VERSION:
        return len(b), 0
    m0, m1 = struct.unpack_from("<I", b, 16 + 8 * 3)[0], struct.unpack_from("<I", b, 16 + 8 * 6)[0]
    return (m1 - m0, len(b)) if 96 <= m0 <= m1 <= len(b) else (len(b), 0)


def lz_info(d):
    """MAP_LZ4: a block's gen dir -> dict(near, res, slack_kb, lzidx_kb, disc_raw_kb, disc_kb) from its lzidx.bin and the
    packed / raw files next to it, or None without MAP_LZ4 (a block without an lzidx.bin has no slack: its disc rows equal)"""
    if not MAP_LZ4:
        return None
    import lz4items
    sz = lambda f: os.path.getsize(os.path.join(d, f)) if os.path.exists(os.path.join(d, f)) else 0
    raw = sz("cells.disc.bin") + sz("mapres.bin")
    p = os.path.join(d, "lzidx.bin")
    if not os.path.exists(p):
        return dict(near=0.0, res=0.0, slack_kb=0, lzidx_kb=0, disc_raw_kb=raw >> 10, disc_kb=raw >> 10)
    ix = lz4items.read_index(open(p, "rb").read())
    rows, _ = lz4items.cell_table(open(os.path.join(d, "maptab.bin"), "rb").read())
    near_raw = near_slack = 0
    for (_, pk, st), r in zip(ix["celi"], rows):
        near_raw += r[1]
        if r[1] and not st:
            near_slack += lz4items.LZ_SLACK(pk)
    res_raw = res_slack = 0
    fr = ix["resf"]
    for i, (rel, dd, st) in enumerate(fr):
        rend = fr[i + 1][0] if i + 1 < len(fr) else ix["res_raw"]
        dend = fr[i + 1][1] if i + 1 < len(fr) else ix["res_lz"]
        res_raw += rend - rel
        if not st:
            res_slack += lz4items.LZ_SLACK(dend - dd)
    packed = sz("cells.lz.bin") + sz("mapres.lz.bin") if sz("cells.lz.bin") else raw
    return dict(near=near_slack / near_raw if near_raw else 0.0, res=res_slack / res_raw if res_raw else 0.0,
                slack_kb=(near_slack + res_slack + 1023) >> 10, lzidx_kb=(sz("lzidx.bin") + 1023) >> 10,
                disc_raw_kb=raw >> 10, disc_kb=packed >> 10)


def lite_entries(d):
    """a block's gen dir -> (lite set bytes as world.c counts them, its map tables' bytes, relief, texture buffer)"""
    import struct
    sz = lambda f: os.path.getsize(os.path.join(d, f)) if os.path.exists(os.path.join(d, f)) else 0
    tab = open(os.path.join(d, "maptab.bin"), "rb").read()
    full = len(tab)
    chunk_off, tex_off = struct.unpack_from("<2I", tab, 36)
    cell_off = struct.unpack_from("<I", tab, 76)[0]
    tex, cell = tex_off - chunk_off + 80, cell_off - chunk_off + 80
    b0, c0 = tex & ~127, cell & ~127  # world.c tab_split
    tabs = r128(tex) + r128(cell - b0) + r128(full - c0)
    cp = col_pages(d)
    total = r128(cp[0] if cp else sz("collision.bin")) + tabs + r128(ev_parts(d)[0])
    if MAP_LZ4:  # world.c E_LZIDX: lzidx.bin with the tables, kept while the block is on (a lean set keeps it: not in tabs)
        total += r128(sz("lzidx.bin"))
    if DG_LITE:  # world.c WORLD_DG_LITE: dg.bin and pvs.bin come with the lite set; a lean block lets go of pvs.bin
        total += r128(sz("dg.bin")) + r128(sz("pvs.bin"))
    if NAV_LITE or CHR_LITE:  # world_i.h WORLD_NAV_LITE / WORLD_CHR_LITE: E_ENM, the whole enemies.bin (not lean)
        total += r128(sz("enemies.bin"))
    ai = r128(sz("ai_map.lua0")) if AI_UNLOAD and CHR_LITE else 0  # world_i.h WORLD_AI_UNLOAD: E_AI (its map AI)
    if not HEAD_TEX:
        total += ai
    if FX_LITE:  # world_i.h WORLD_FX_LITE: E_FXH, fx.bin before its first pixel / CLUT (world.c fx_head_size)
        total += r128(fx_head_bytes(d))
    objh = r128(obj_head_bytes(d)) if OBJ_LITE else 0  # world_i.h WORLD_OBJ_LITE: E_OBJH (world.c obj_tail)
    if not HEAD_TEX:
        total += objh
    if KEPT_HZN:  # world.c WORLD_KEPT_HZN: a lean block keeps the cell table + horizon piece
        tabs -= r128(full - c0)
    if DG_LITE:  # (world.c LEAN_ENT)
        tabs += r128(sz("pvs.bin"))
    # the texture buffer (world.c tex_total): objects.bin's tail (with its head: WORLD_HEAD_TEX), fx.bin, the map AI
    texbuf = max(r128(obj_tex_bytes(d)) + (objh if HEAD_TEX else 0), r128(sz("fx.bin")), ai if HEAD_TEX else 0)
    return total, tabs, r128(sz("bump.bin")), texbuf


def fx_head_bytes(d):
    """bytes of a block's fx.bin before its first pixel / CLUT (fx.c fx_head_bytes; the whole file when it has no
    textures; 0 without an fx.bin of this version)"""
    from export_effects import FX_VERSION
    p = os.path.join(d, "fx.bin")
    if not os.path.exists(p):
        return 0
    b = open(p, "rb").read()
    if len(b) < 64 or b[:4] != b"DSFX" or struct.unpack_from("<I", b, 4)[0] != FX_VERSION:
        return 0
    n_tex, off_tex = struct.unpack_from("<I", b, 8)[0], struct.unpack_from("<I", b, 32)[0]
    if not n_tex:
        return len(b)
    keep = len(b)
    for i in range(n_tex):
        pix, clut = struct.unpack_from("<2I", b, off_tex + 16 * i + 8)
        keep = min(keep, pix, clut)
    return keep


def obj_head_bytes(d):
    """bytes of a block's objects.bin before MODL's chunk header (OHDR v2 word 7 - 16) when it has a BTEX tail, as
    world.c obj_tail sizes E_OBJH; else 0 (its types are made at boot)"""
    import chunkfile
    p = os.path.join(d, "objects.bin")
    if not os.path.exists(p):
        return 0
    try:
        f = chunkfile.read(p, b"OBJS")
        oh = f.get(b"OHDR", 2)
    except chunkfile.ChunkError:
        return 0
    at = struct.unpack_from("<I", oh, 28)[0]
    return at - 16 if f.opt(b"BTEX", 1) is not None and at > 16 else 0


def obj_tex_bytes(d):
    """bytes of objects.bin world.c reads when the block turns on: only the breakable texture tail (BTEX, world.c
    obj_tail) when the file has one, else the whole file"""
    import chunkfile
    p = os.path.join(d, "objects.bin")
    if not os.path.exists(p):
        return 0
    try:
        b = chunkfile.read(p, b"OBJS").opt(b"BTEX", 1)
    except chunkfile.ChunkError:
        b = None
    return len(b) if b is not None else os.path.getsize(p)


def spot_spill(gen, spill, names, P, own):
    """per spot the KB of lite sets its floor's link keeps past the structural pool (0 where none): the floor
    triangle under the spot (as worldlinks.floor_tris, on the block's collision.bin) and its link record"""
    import mapshot
    out = np.zeros(len(P))
    for k, name in enumerate(names):
        if name not in spill:
            continue
        col = mapshot.collision(os.path.join(gen if k == 0 else os.path.join(gen, name), "collision.bin"))
        S = np.nonzero(own == k)[0]
        if col is None or not len(S):
            continue
        T, ids = col
        kb = np.zeros(len(T))
        for first, cnt, s in spill[name]:
            kb[(ids >= first) & (ids < first + cnt)] = s
        sel = np.nonzero(kb > 0)[0]
        if not len(sel):
            continue
        T, kb = T[sel], kb[sel]
        G = 4.0
        lo = np.floor(T[:, :, [0, 2]].min(1) / G).astype(np.int64)
        hi = np.floor(T[:, :, [0, 2]].max(1) / G).astype(np.int64)
        grid = {}
        for t in np.nonzero(((hi - lo) <= 64).all(1))[0]:
            for gx in range(lo[t, 0], hi[t, 0] + 1):
                for gz in range(lo[t, 1], hi[t, 1] + 1):
                    grid.setdefault((gx, gz), []).append(t)
        a, e1, e2 = T[:, 0], T[:, 1] - T[:, 0], T[:, 2] - T[:, 0]
        for s in S:
            p = P[s]
            cand = grid.get((int(np.floor(p[0] / G)), int(np.floor(p[2] / G))))
            if not cand:
                continue
            cand = np.asarray(cand)
            d = p[[0, 2]] - a[cand][:, [0, 2]]
            u1, u2 = e1[cand][:, [0, 2]], e2[cand][:, [0, 2]]
            den = u1[:, 0] * u2[:, 1] - u1[:, 1] * u2[:, 0]
            ok = np.abs(den) > 1e-9
            if not ok.any():
                continue
            cand, d, u1, u2, den = cand[ok], d[ok], u1[ok], u2[ok], den[ok]
            w1 = (d[:, 0] * u2[:, 1] - d[:, 1] * u2[:, 0]) / den
            w2 = (u1[:, 0] * d[:, 1] - u1[:, 1] * d[:, 0]) / den
            y = a[cand, 1] + w1 * e1[cand, 1] + w2 * e2[cand, 1]
            dy = p[1] - y  # (worldlinks.floor_tris' window: the spot up to 4 m above its floor, 1.5 m below)
            hit = (w1 >= -1e-6) & (w2 >= -1e-6) & (w1 + w2 <= 1 + 1e-6) & (dy >= -1.5) & (dy <= 4.0)
            if hit.any():
                out[s] = kb[cand[hit]].max()
    return out


def structural(gen):
    """world.bin (gen dir) -> dict(structural_kb, misc_kb, worst link) as world.c world_struct_bytes / world_init, or None"""
    import struct
    p = os.path.join(gen, "world.bin")
    if not os.path.exists(p):
        return None
    import chunkfile as chunk
    try:
        w = chunk.read(p, b"WRLD")  # tools/export_world.py
        bl, lr, lk = w.get(b"BLKS", 2), w.get(b"LRNL", 1), w.get(b"LNKL", 1)  # local masks: bit k = NBRS nbr[k]
        ns = w.get(b"NBRS", 1)
    except chunk.ChunkError:
        return None
    n = len(bl) // 64
    names = [bl[64 * i:16 + 64 * i].split(b"\0")[0].decode() for i in range(n)]
    maps = [bl[16 + 64 * i:32 + 64 * i].split(b"\0")[0].decode() for i in range(n)]
    lr = struct.unpack_from(f"<{2 * n}I", lr, 0)
    nbrs = [list(ns[16 * i + 1:16 * i + 1 + ns[16 * i]]) for i in range(n)]
    glob = lambda m, i: sum(1 << nbrs[i][k] for k in range(len(nbrs[i])) if m >> k & 1)  # noqa: E731
    ent, evfull, mtxfull = {}, {}, {}
    for i, nm in enumerate(names[1:], 1):
        d = os.path.join(gen, nm)
        if os.path.exists(os.path.join(d, "maptab.bin")):
            ent[i] = lite_entries(d)
            evfull[i] = ev_parts(d)[1]
            mp = os.path.join(d, "maptex.bin")
            mtxfull[i] = os.path.getsize(mp) if os.path.exists(mp) else 0
    best, at = 0, None
    link_need = []  # (block, lite sets of every block the link keeps, up to WORLD_SLOTS): the spill past the pool
    for blk in range(n):
        for l in range(lr[2 * blk + 1]):
            first, cnt, load, keep, _ = struct.unpack_from("<IHHHH", lk, 12 * (lr[2 * blk] + l))  # (LNKL v1)
            load, keep = glob(load, blk), glob(keep, blk)
            load |= (1 << blk) if blk else 0
            keep |= load
            on = [i for i in ent if keep >> i & 1]
            lean_of = {i: ent[i][0] - ent[i][1] if LITE_DIET else ent[i][0] for i in on}
            whole = sorted((i for i in on if (load >> i & 1) or not LITE_DIET), key=lambda i: -ent[i][0])
            v_all = sorted([ent[i][0] for i in whole[:STRUCT_WHOLE]] + [lean_of[i] for i in on if i not in whole[:STRUCT_WHOLE]],
                           reverse=True)
            v, v4 = v_all[:POOL_SLOTS], v_all[:WORLD_SLOTS]
            evm = {}  # WORLD_EV_SHARED: one whole events.bin per map of the blocks on
            mtx = {}  # one maptex.bin per map (mapsplit.py TEX_PEERS, world.c mtx[])
            for i in on:
                full = evfull.get(i, 0)
                if full:
                    evm[maps[i]] = max(evm.get(maps[i], 0), r128(full))
                if mtxfull.get(i):
                    mtx[maps[i]] = max(mtx.get(maps[i], 0), r128(mtxfull[i]))
            v = v + list(evm.values()) + list(mtx.values())
            link_need.append((blk, first, cnt, sum(v4) + sum(evm.values()) + sum(mtx.values())))
            if sum(v) > best:
                best, at = sum(v), (names[blk], first, load, keep)
    # spots of a block whose links keep more than the pool holds (WORLD_SLOTS > WORLD_POOL_SLOTS): the last lite set
    # spills into the item pages there (world.c lite_alloc), so their room is smaller by it (pages, as the arena takes it)
    spill = {}  # block -> [(first triangle, triangles, KB)] of its links that spill
    for blk, first, cnt, need in link_need:
        s = need - best
        if s > 0:
            spill.setdefault(names[blk], []).append((first, cnt, -(-s // (64 << 10)) * 64))
    misc = max((e[3] for e in ent.values()), default=0) + (MISC_EXTRA_KB << 10)
    cb = col_budget([cp[1] for cp in (col_pages(os.path.join(gen, names[i])) for i in ent) if cp])
    best += cb
    return dict(structural_kb=best >> 10, col_tiles_kb=cb >> 10, spill_kb=spill, boot_pack=names[0], misc_kb=misc >> 10, worst_link=dict(block=at[0], tri=at[1], load=at[2], keep=at[3]) if at else None,
                lite_kb={names[i]: dict(whole=e[0] >> 10, lean=(e[0] - e[1]) >> 10) for i, e in ent.items()})
NEAR_CUBE = os.environ.get("NEAR_CUBE", "1") == "1"  # export_map.py NEAR_CUBE (the runtime measures near by cube when the cells carry keys)
# LINKS (Burg plan B3, default on; WORLD_BUDGET_LINKS=0 = every block whose cells are in range, as before): at a spot of
# block i, another block j of the same MSB counts only while the spot's links load it: tools/export_world.py loads j
# from a triangle within LOAD_CELLS cells (xz) of j's cells (tools/area.py BLOCKS), so a block behind a cliff or past
# the next street is not in the arena there. Blocks of other MSBs (Firelink, the Asylum) count by range as before.
LINKS = os.environ.get("WORLD_BUDGET_LINKS", "1") == "1"
# Tiers (Burg plan B3, 2026-11-08): the hard tier is what the horizon cannot stand in for (map.c HZN_R 40): near parts
# within HARD_NEAR_R, the coarse level and kept meshes within HARD_R (coarse of cells without a near level from 0 m);
# --strict fails on any spot of a STRICT_BLOCKS block (every block by default) over the room, or on a block whose solve took the seam allowance at
# more than ALLOW_PCT % of its spots (export_map.py WS_ALLOW_PX, map.bin.budget.json). The soft tier (coarse HARD_R to
# PIN_R, the spot's backdrop and sky) is logged. Until Polaris 4.8 step 2 only the Burg blocks were gated.
HARD_NEAR_R, HARD_R = float(RES["RES_NEAR_R"]), float(RES["RES_PIN_R"])
ALLOW_PCT = float(RES["RES_ALLOW_PCT"])  # over + allowance spots of all gated blocks together, % of their spots
ALLOW_BLOCK_PCT = float(RES["RES_ALLOW_BLOCK_PCT"])  # ... of one block's own spots: above it the build fails anyway
# every block since Polaris 4.8 step 2 (the per-block budget fit, tools/budgetfit.py); WORLD_BUDGET_STRICT=m10_01_00_00_
# = the Burg blocks only, as before
STRICT_BLOCKS = os.environ.get("WORLD_BUDGET_STRICT", "all").split(",")


def gated_block(name):
    return "all" in STRICT_BLOCKS or any(name.startswith(s) for s in STRICT_BLOCKS if s)
PG_LINES = 20  # page-rounded over-room spots printed (the rest are counted)
LOAD_CELLS = 1.0  # export_world.py


def block_rects(name):
    """tools/area.py BLOCKS cells of a block as [(x0, z0, x1, z1)] in metres, and its MSB; ([], None) if none"""
    try:
        sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
        import area
    except ImportError:
        return [], None
    b = area.BLOCKS.get(name)
    if not b or not b.get("cells"):
        return [], b.get("map") if b else None
    c = b["cells"]
    rs = [tuple(c)] if isinstance(c[0], (int, float)) else [tuple(x) for x in c]
    return [(x0 * area.CELL, z0 * area.CELL, (x1 + 1) * area.CELL, (z1 + 1) * area.CELL) for x0, z0, x1, z1 in rs], b["map"]


def rect_dist(rs, P):
    """xz distance of each spot to the nearest rectangle of rs"""
    d = np.full(len(P), np.inf)
    for x0, z0, x1, z1 in rs:
        dx = np.maximum(0, np.maximum(x0 - P[:, 0], P[:, 0] - x1))
        dz = np.maximum(0, np.maximum(z0 - P[:, 2], P[:, 2] - z1))
        d = np.minimum(d, np.hypot(dx, dz))
    return d


def load(d):
    """gen dir -> (name, cells array (n, 10), sky bytes, spots (m, 3)) or None without a cells sidecar"""
    p = os.path.join(d, "map.bin.cells.json")
    if not os.path.exists(p):
        return None
    j = json.load(open(p))
    c = np.asarray(j["cells"], np.float64).reshape(len(j["cells"]), -1)
    name = os.path.basename(os.path.normpath(d))
    LINK_SIDE[name] = (j["world"], np.asarray(j["links"], np.int64)) if "links" in j else None
    LZ_SCALE[name] = lz_info(d)
    return name, c, float(j.get("sky", 0)), np.asarray(j["spots"], np.float64).reshape(-1, 3)


LINK_SIDE = {}  # block -> (world names, per spot the other MSBs' blocks its links load) from map.bin.cells.json


def box_d(lo, hi, P):
    """(m spots) x (n boxes) box distances"""
    return np.sqrt((np.maximum(0, np.maximum(lo[None] - P[:, None], P[:, None] - hi[None])) ** 2).sum(2))


# the last main() run's per-spot arrays (spots P, owning block index own, per-tier totals tot, total, gated, room), for
# tools/lodview.py's spot heat map; main() itself only writes the percentiles
LAST = {}


def pct(x):
    return dict(p50=round(float(np.percentile(x, 50))), p90=round(float(np.percentile(x, 90))),
                p99=round(float(np.percentile(x, 99))), max=round(float(x.max())))


def main(argv):
    room = ROOM_KB
    strict = "--strict" in argv
    args = [a for a in argv if a != "--strict"]
    if "--room" in args:
        i = args.index("--room")
        room = float(args[i + 1])
        del args[i:i + 2]
    out, dirs = args[0], args[1:]
    pools = structural(os.path.dirname(os.path.abspath(out)))
    if pools and "--room" not in argv:
        # (the pools in whole pages, as mapstream.c ensure_arena splits the arena: without the rounding this printed
        # 4403 KB where the ISO's arena had 4239 KB, 2026-11-12)
        room = residency.room_kb(pools["structural_kb"], pools["misc_kb"], ARENA_KB)
    env = {}
    for d in dirs:
        try:
            env.update(dict(kv.split("=", 1) for kv in open(os.path.join(d, "mapenv")).read().split() if "=" in kv))
        except OSError:
            pass
    b0 = float(os.environ.get("WS_B0", env.get("WS_B0", 2560)))
    b1 = float(os.environ.get("WS_B1", env.get("WS_B1", 2048)))
    blocks = [b for b in (load(d) for d in dirs) if b]
    if not blocks:
        print("world budget: no map.bin.cells.json (no streamed block)")
        json.dump(dict(blocks=[]), open(out, "w"))
        return 0
    P = np.concatenate([s for _, _, _, s in blocks])
    own = np.concatenate([np.full(len(s), k) for k, (_, _, _, s) in enumerate(blocks)])
    tot = {k: np.zeros(len(P)) for k in ("near", "coarse", "kept", "far", "near_ws", "coarse_ws", "hard", "soft", "hard_pg")}
    per_block, hard_by = [], []  # hard_by: each block's share of every spot's hard tier (tools/budgetfit.py)
    rects = [block_rects(name) for name, *_ in blocks]
    for k, (name, c, sky, _) in enumerate(blocks):
        # LINKS: the spots whose links load this block (its own, and those of its MSB's blocks within LOAD_CELLS)
        on = np.ones(len(P), bool)
        if LINKS and rects[k][0]:
            near_k = rect_dist(rects[k][0], P) <= LOAD_CELLS * 32.0
            for j in range(len(blocks)):
                if j != k and rects[j][1] == rects[k][1] and rects[j][0]:
                    on[own == j] = near_k[own == j]
        if LINKS:  # another MSB's block (Firelink, the Asylum: ConnectCollision links): only at spots within
            # LOAD_CELLS cells of its own navmesh (its links sit on its walkable floors), never across a height range
            # (world-10: by the links of the floor under each spot, from the export's sidecar; without one by distance)
            mine = P[own == k]
            for j in range(len(blocks)):
                if j == k or (rects[j][1] is not None and rects[j][1] == rects[k][1]) or not len(mine):
                    continue
                ls = LINK_SIDE.get(blocks[j][0])
                kn = os.environ.get("MAP", "m10_02_00_00") if blocks[k][0] == "gen" else blocks[k][0]  # (gen: the boot block)
                if ls is not None and kn in ls[0] and len(ls[1]) == int((own == j).sum()):
                    on[own == j] = (ls[1] >> ls[0].index(kn)) & 1 == 1
                    continue
                Q = P[own == j]
                dmin = np.full(len(Q), np.inf)
                for a in range(0, len(mine), 512):
                    dmin = np.minimum(dmin, np.sqrt(((Q[:, None, :] - mine[None, a:a + 512, :]) ** 2).sum(2)).min(1))
                on[own == j] = dmin <= LOAD_CELLS * 32.0
        lo, hi = c[:, 3:6], c[:, 6:9]
        near, coarse, kept, back = (c[:, 9 + i] / 1024 for i in range(4))
        lz = LZ_SCALE.get(name)
        if lz:  # MAP_LZ4: the slots carry the decode slack (hard tier included: near parts cannot be refused for it)
            near, coarse, kept = near * (1 + lz["near"]), coarse * (1 + lz["res"]), kept * (1 + lz["res"])
        if NEAR_CUBE:  # the near level by the box clipped to the cell's cube (mapstream.h cell_near_d2)
            k0 = c[:, 0:3] * 32.0
            nlo = np.maximum(lo, k0)
            nhi = np.maximum(np.minimum(hi, k0 + 32.0), nlo)
        has_near = near > 0
        far = np.where(own == k, back.sum() + sky / 1024, 0.0)
        n, co, ke, hard, soft, nws, cws, hpg = (np.zeros(len(P)) for _ in range(8))
        near_g, coarse_g, kept_g = group_kb(near), group_kb(coarse), group_kb(kept)  # (spot_hard_want's items, per cell)
        # spots in slices: the (spots x cells x 3) distance arrays of all spots at once took GBs (swapping: 60 CPU-s,
        # 300 s wall, 2026-11-17); every spot's row is the same sum either way
        step = max(1, int(os.environ.get("WB_SLICE", "2048")))

        def one(s0):
            sl = slice(s0, s0 + step)
            d = box_d(lo, hi, P[sl])
            dn = box_d(nlo, nhi, P[sl]) if NEAR_CUBE else d
            n[sl] = ((dn < NEAR_R).astype(np.float64) @ near) * on[sl]
            co[sl] = ((((dn >= NEAR_R) | ~has_near[None]) & (d < PIN_R)).astype(np.float64) @ coarse) * on[sl]
            ke[sl] = ((d < PIN_R).astype(np.float64) @ kept) * on[sl]
            hard[sl] = (((dn < HARD_NEAR_R).astype(np.float64) @ near) +
                        (((dn >= HARD_NEAR_R) | ~has_near[None]) & (d < HARD_R)).astype(np.float64) @ coarse +
                        (d < HARD_R).astype(np.float64) @ kept) * on[sl]
            hpg[sl] = (((dn < HARD_NEAR_R).astype(np.float64) @ near_g) +
                       (((dn >= HARD_NEAR_R) | ~has_near[None]) & (d < HARD_R)).astype(np.float64) @ coarse_g +
                       (d < HARD_R).astype(np.float64) @ kept_g) * on[sl]
            soft[sl] = ((((d >= HARD_R) & (d < PIN_R)) | ((dn < HARD_NEAR_R) & has_near[None])).astype(np.float64) @ coarse) * on[sl] + far[sl]
            nws[sl] = (dn < WS_R0).astype(np.float64) @ near
            cws[sl] = ((d >= WS_R1_IN) & (d < WS_R1)).astype(np.float64) @ coarse
        # the slices on threads (numpy lets go of the GIL in these array passes): every spot's row is its own sum, and
        # the sizes are whole KB / 1024 so any order adds them exactly (2026-11-24: one thread, 46 s at the build's end,
        # and blockreport.py runs this main() again). WB_THREADS=1: one slice after another
        nth = max(1, int(os.environ.get("WB_THREADS", min(8, os.cpu_count() or 1))))
        if nth == 1:
            for s0 in range(0, len(P), step):
                one(s0)
        else:
            from concurrent.futures import ThreadPoolExecutor
            with ThreadPoolExecutor(nth) as ex:
                list(ex.map(one, range(0, len(P), step)))
        for key, v in (("near", n), ("coarse", co), ("kept", ke), ("far", far), ("near_ws", nws), ("coarse_ws", cws),
                       ("hard", hard), ("soft", soft), ("hard_pg", hpg)):
            tot[key] += v
        hard_by.append(hard)
        per_block.append(dict(block=name, cells=len(c), near_kb=round(float(near.sum())),
                              coarse_kb=round(float(coarse.sum())), kept_kb=round(float(kept.sum())),
                              backdrop_kb=round(float(back.sum() + sky / 1024)), spots=int((own == k).sum()),
                              **({"lz": {k2: lz[k2] for k2 in ("slack_kb", "lzidx_kb", "disc_raw_kb", "disc_kb")}} if lz else {})))
    total = tot["near"] + tot["coarse"] + tot["kept"] + tot["far"]
    gated = np.isin(own, [k for k, (name, *_) in enumerate(blocks) if gated_block(name)])
    LAST.clear()
    LAST.update(hard_by=hard_by, P=P, own=own, tot=tot, total=total, gated=gated, room=room, names=[b[0] for b in blocks])
    # room per spot: less where the floor's link keeps a lite set past the structural pool (spill_kb)
    sp = (pools or {}).get("spill_kb", {})
    bnames = [pools["boot_pack"] if k == 0 else b[0] for k, b in enumerate(blocks)] if sp else None  # (block 0's dir is gen)
    spill_spot = spot_spill(os.path.dirname(os.path.abspath(out)), sp, bnames, P, own) if sp else None
    room_spot = room - spill_spot * FILL_PCT / 100 if sp else room
    if sp:
        hit = spill_spot > 0
        print(f"world budget: lite sets past the structural pool (WORLD_SLOTS > WORLD_POOL_SLOTS) spill into the item "
              f"pages at {int(hit.sum())} of {len(P)} spots (" + ", ".join(
                  f"{k} {int((hit & (own == i)).sum())}" for i, k in enumerate(b[0] for b in blocks) if k in sp) +
              f"), up to {int(spill_spot.max())} KB")
    LAST.update(room_spot=room_spot)  # (tools/budgetfit.py: the room per spot)
    hard_over = (tot["hard"] > room_spot) & gated
    allow, allow_spots = {}, []  # per block and level its own spots' allowance %; the spots (x, y, z, block, level, KB)
    for d in dirs:
        try:
            for r in json.load(open(os.path.join(d, "map.bin.budget.json"))):
                if r.get("allow_pct"):
                    allow[os.path.basename(os.path.normpath(d)) + " " + r["level"]] = r["allow_pct"]
                for s in r.get("allow_spots", []):
                    allow_spots.append(s[:3] + [os.path.basename(os.path.normpath(d)), r["level"], s[3]])
        except (OSError, ValueError, TypeError):
            pass
    w = int(total.argmax())
    over = float((total > room_spot).mean() * 100)
    res = dict(room_kb=room, pools=pools, near_r=NEAR_R, pin_r=PIN_R, blocks=per_block, spots=len(P),
               total=pct(total), near=pct(tot["near"]), coarse=pct(tot["coarse"]), kept=pct(tot["kept"]),
               far=pct(tot["far"]), spots_over_room_pct=round(over, 1),
               hard=dict(gated_spots=int(gated.sum()), over_pct=round(float(hard_over.sum() / max(gated.sum(), 1) * 100), 2),
                         over_spots=[[round(float(v), 1) for v in P[i]] + [blocks[own[i]][0], round(float(tot["hard"][i]))]
                                     for i in np.flatnonzero(hard_over)[:200].tolist()], allowance_pct=allow,
                         **pct(tot["hard"][gated] if gated.any() else tot["hard"])),
               soft=pct(tot["soft"]),
               worst=dict(pos=[round(float(v), 1) for v in P[w]], block=blocks[own[w]][0],
                          **{k: round(float(v[w])) for k, v in tot.items()}),
               near_ws=dict(budget_kb=b0, over_pct=round(float((tot["near_ws"] > b0).mean() * 100), 1), **pct(tot["near_ws"])),
               coarse_ws=dict(budget_kb=b1, over_pct=round(float((tot["coarse_ws"] > b1).mean() * 100), 1),
                              **pct(tot["coarse_ws"])))
    with open(out, "w") as f:
        json.dump(res, f, indent=1)
    t = res["total"]
    if pools:
        print(f"world budget: structural pool {pools['structural_kb']} KB (link {pools['worst_link']}), misc "
              f"{pools['misc_kb']} KB: visual room {room} KB of the {ARENA_KB} KB arena at {FILL_PCT} %; lite sets "
              + ", ".join(f"{k} {v['whole']}/{v['lean']}" for k, v in pools["lite_kb"].items()) + " KB whole / lean")
    print(f"world budget: {len(blocks)} blocks, {len(P)} spots: arena wants p50 {t['p50']} / p90 {t['p90']} / max "
          f"{t['max']} KB (near within {NEAR_R:.0f} m p90 {res['near']['p90']}, coarse to {PIN_R:.0f} m p90 "
          f"{res['coarse']['p90']}, kept p90 {res['kept']['p90']}, backdrop + sky p90 {res['far']['p90']}) against "
          f"{room:.0f} KB room: {over:.1f} % of the spots over (worst {res['worst']['block']} {res['worst']['pos']})")
    for b in per_block:  # MAP_LZ4 only: per block the decode slack in the items' slots, its lzidx.bin, the disc rows
        if "lz" in b:
            z = b["lz"]
            print(f"world budget: {b['block']}  lz slack {z['slack_kb']} KB  lzidx {z['lzidx_kb']} KB  "
                  f"disc {z['disc_raw_kb']} -> {z['disc_kb']} KB")
    print(f"world budget: blocks summed, near within {WS_R0:.0f} m p90 {res['near_ws']['p90']} / max "
          f"{res['near_ws']['max']} KB ({res['near_ws']['over_pct']} % over WS_B0 {b0:.0f}), coarse "
          f"{WS_R1_IN:.0f}-{WS_R1:.0f} m p90 {res['coarse_ws']['p90']} / max {res['coarse_ws']['max']} KB "
          f"({res['coarse_ws']['over_pct']} % over WS_B1 {b1:.0f})")
    hd = res["hard"]
    # the gate (Burg plan B3): spots over the room or on the seam allowance, all gated blocks together, at most
    # ALLOW_PCT % of their spots; no block above ALLOW_BLOCK_PCT % of its own
    gnames = [b[0] for b in blocks if gated_block(b[0])]
    keys = {(round(float(P[i][0]), 1), round(float(P[i][1]), 1), round(float(P[i][2]), 1)) for i in np.flatnonzero(hard_over)}
    keys |= {tuple(s[:3]) for s in allow_spots if s[3] in gnames}
    uniq = len({tuple(np.round(P[i], 1)) for i in np.flatnonzero(gated)}) or 1
    world_pct = round(100.0 * len(keys) / uniq, 2)
    bad_allow = {k: v for k, v in allow.items() if v > ALLOW_BLOCK_PCT and gated_block(k)}
    res["hard"].update(world_over_or_allowance_pct=world_pct, allowance_spots=allow_spots[:500])
    json.dump(res, open(out, "w"), indent=1)
    print(f"world budget: hard tier (near < {HARD_NEAR_R:.0f} m, coarse + kept < {HARD_R:.0f} m) of {hd['gated_spots']} "
          f"gated spots ({','.join(STRICT_BLOCKS)}): p50 {hd['p50']} / p90 {hd['p90']} / max {hd['max']} KB, "
          f"{hd['over_pct']} % over {room:.0f} KB; seam allowance {allow or 'none'}; soft tier (coarse {HARD_R:.0f}-"
          f"{PIN_R:.0f} m, backdrop, sky) p90 {res['soft']['p90']} KB")
    seen = set()
    for s in hd["over_spots"]:
        if tuple(s[:3]) not in seen:
            seen.add(tuple(s[:3]))
            print(f"world budget: hard tier over at ({s[0]}, {s[1]}, {s[2]}) (spot of {s[3]}): {s[4]} KB")
    for s in allow_spots:
        print(f"world budget: seam allowance at ({s[0]}, {s[1]}, {s[2]}): {s[3]} {s[4]}, {s[5]} KB")
    print(f"world budget: hard tier gate: {len(keys)} of {uniq} spots over or on the allowance ({world_pct} %, at most "
          f"{ALLOW_PCT} %); per block and level " + (", ".join(f"{k} {v} %" for k, v in allow.items()) or "none")
          + f" (at most {ALLOW_BLOCK_PCT} % each)")
    # the per-block budgets (residency.h RES_BLOCK) the exports were solved against: none may promise more than the
    # visual room this world leaves (the room shrinks when a lite set, the relief or a texture buffer grows)
    contract = {}
    for name, *_ in blocks:
        blk = os.environ.get("MAP", "default") if name == "gen" else name
        broom, bnear, own_row = residency.block_budget(blk)
        contract[name] = dict(row=blk if own_row else "default", room_kb=broom, near_kb=bnear)
    bad_room = {k: v["room_kb"] for k, v in contract.items() if v["room_kb"] > room}
    res["contract"] = dict(room_kb=room, blocks=contract, over=bad_room)
    print(f"world budget: per-block budgets (residency.h) " + ", ".join(f"{k} {v['room_kb']} KB" for k, v in contract.items())
          + f" against the visual room {room:.0f} KB" + (f": OVER in {bad_room}" if bad_room else ": all fit"))
    json.dump(res, open(out, "w"), indent=1)
    # the page-rounded hard tier (spot_hard_want): what the arena takes for the hard tier's groups must fit the room
    # where the raw sum does; spots over raw are the hard tier gate's above (its seam allowance), not counted twice
    pg_over = np.flatnonzero((tot["hard_pg"] > room_spot) & (tot["hard"] <= room_spot) & gated)
    res["hard"].update(page_over_spots=int(len(pg_over)))
    json.dump(res, open(out, "w"), indent=1)
    for i in pg_over[:PG_LINES].tolist():
        r_i = float(room_spot[i]) if np.ndim(room_spot) else float(room_spot)
        print(f"world_budget: spot {blocks[own[i]][0]} ({P[i][0]:.1f},{P[i][2]:.1f}) hard want "
              f"{tot['hard_pg'][i]:.0f} KB (page-rounded) > room {r_i:.0f} KB")
    if len(pg_over) > PG_LINES:
        print(f"world_budget: ... and {len(pg_over) - PG_LINES} more spots over the room page-rounded")
    # (the page-rounded check reports only: the cells sidecar has one size per (cell, level), and a level of several
    # groups of a page or less is rounded here as one group over a page, which over-counts; gate it once map.bin.cells.json
    # carries per-group sizes. 2026-11-28, 26-block world: boot block spots 4862-4888 KB against the 4769 KB room)
    fail = world_pct > ALLOW_PCT or bool(bad_allow) or bool(bad_room)
    if fail and strict:
        print(f"world budget: FAIL (--strict): hard tier {world_pct} % of the spots over or on the allowance"
              + (f"; over {ALLOW_BLOCK_PCT} % in {bad_allow}" if bad_allow else "")
              + (f"; block budgets over the {room:.0f} KB room: {bad_room} (lower RES_BLOCK in residency.h)" if bad_room else ""))
    return 1 if strict and fail else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
