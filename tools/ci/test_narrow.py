#!/usr/bin/env python3
"""tools/mapchunks.py narrow chunk streams (MAP_NARROW / MAP_COL5) and the cell table's CELLS_NARROW bit
(tools/mapcells.py write_cells) on synthetic chunks (run by tools/ci/offline.sh).

  1 both switches off: chunk_packet / chunk_streams give the same bytes as tools/mapchunks.py before the narrow forms
    (git show 10b1ebd; skipped when the checkout has no such commit) on random chunks, indexed and not
  2 MAP_NARROW: indexed chunks carry V3-8 unsigned triangles (u8 x3), chunks whose positions all fit -127..127 V3-8
    signed positions (the same values), others stay V3-16
  3 MAP_COL5: V4-5 colour (min(31, (c + 4) >> 3), alpha bit 1) only on chunks without CHUNK_BLEND / CHUNK_ADD
  5 lz4items.chunk_range (port of mapblock.c chunk_range) on a laid-out resident block of narrow and wide chunks:
    each chunk's end = the exact end of its packet, the last one's too (cut to the chunk table's offset)
  4 CELLS_NARROW: set when only a near-level chunk is narrow, clear for a second block of the same process that has
    none, the rest of word 1 unchanged
Exit code = number of failed checks."""
import os
import struct
import subprocess
import sys
import types

import numpy as np

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import mapcfg  # noqa: E402
import mapchunks  # noqa: E402
import mapcells  # noqa: E402

REF_COMMIT = "10b1ebd"  # main before the narrow forms
FAILS = []


def check(ok, what):
    print(("ok   " if ok else "FAIL ") + what)
    if not ok:
        FAILS.append(what)


def chunk(rng, ntri, pmax, shared):
    """A chunk tuple's (pos, st, col) corner streams (unpadded): positions within +-pmax, corners drawn from a pool of
    `shared` distinct corners (0 = every corner its own)"""
    n = 3 * ntri
    k = shared or n
    P = rng.integers(-pmax, pmax + 1, (k, 3)).astype("<i2")
    S = rng.integers(0, 65536, (k, 2)).astype("<u2")
    C = rng.integers(0, 256, (k, 4)).astype(np.uint8)
    pick = rng.integers(0, k, n) if shared else np.arange(n)
    return P[pick].tobytes(), S[pick].tobytes(), C[pick].tobytes()


def code(pk, off):
    return struct.unpack_from("<I", pk, off - 4)[0]


def set_flags(narrow, col5):
    """the switches these tests are about; MAP_ST8 off (tools/ci/test_st8.py tests it)"""
    mapchunks.NARROW, mapchunks.COL5, mapchunks.ST8, mapchunks.FOLD = narrow, col5, False, False


def ref_module():
    try:
        src = subprocess.run(["git", "-C", ROOT, "show", f"{REF_COMMIT}:tools/mapchunks.py"], capture_output=True,
                             check=True).stdout
    except (OSError, subprocess.CalledProcessError):
        return None
    m = types.ModuleType("mapchunks_ref")
    m.__file__ = os.path.join(ROOT, "tools", "mapchunks.py")
    exec(compile(src, "mapchunks_ref", "exec"), m.__dict__)
    return m


def test_identity(rng):
    ref = ref_module()
    if ref is None:
        print(f"skip default byte identity: no commit {REF_COMMIT} in this checkout")
        return
    set_flags(False, False)
    mapchunks.reset_narrow()
    same, nidx = True, 0
    for it in range(400):
        ntri = int(rng.integers(1, 81))
        fl = int(rng.choice([0, 1, mapcfg.CHUNK_BLEND, mapcfg.CHUNK_BLEND | mapcfg.CHUNK_ADD, mapchunks.CHUNK_GRASS]))
        pos, st, col = chunk(rng, ntri, int(rng.choice([100, 30000])), int(rng.choice([0, 4, 12, 40])))
        a, b = mapchunks.chunk_packet(0, fl, ntri, pos, st, col), ref.chunk_packet(0, fl, ntri, pos, st, col)
        same &= (bytes(a[0]), a[1], a[2]) == (bytes(b[0]), b[1], b[2])
        same &= bytes(mapchunks.chunk_streams(ntri, pos, st, col, opaque=True)[0]) == \
            bytes(ref.chunk_streams(ntri, pos, st, col)[0])
        nidx += a[2] >> 16 != 0
    check(same and nidx > 50, f"switches off: chunk_packet / chunk_streams byte-identical to {REF_COMMIT} "
          f"(400 chunks, {nidx} indexed)")
    check(not mapchunks.NARROW_USED, "switches off: NARROW_USED stays clear")


def test_narrow(rng):
    set_flags(True, False)
    ok_idx = ok_p8 = ok_p16 = ok_col = True
    n8 = n16 = 0
    for it in range(200):
        ntri = int(rng.integers(1, 81))
        pmax = int(rng.choice([127, 128, 30000]))
        pos, st, col = chunk(rng, ntri, pmax, int(rng.choice([4, 12, 40])))
        mapchunks.reset_narrow()
        pk, offs, nw = mapchunks.chunk_packet(0, 0, ntri, pos, st, col)
        nv = nw >> 16
        n = nv or 3 * ntri
        if nv:
            _, p2, _, c2, idx, _ = mapchunks.index_chunk(ntri, pos, st, col, True)
            pos, col = p2, c2
        P = np.frombuffer(pos[:6 * n], "<i2")
        fits = int(np.abs(P.astype(np.int32)).max()) <= 127
        pc = code(pk, offs[0])
        if fits:
            n8 += 1
            ok_p8 &= pc >> 24 == 0x6A and pc & 0xC000 == 0x8000 and \
                np.array_equal(np.frombuffer(pk, np.int8, 3 * n, offs[0]), P)
        else:
            n16 += 1
            ok_p16 &= pc >> 24 == 0x69 and bytes(pk[offs[0]:offs[0] + 6 * n]) == bytes(pos[:6 * n])
        ok_col &= code(pk, offs[2]) >> 24 == 0x6E
        if nv:
            io = offs[2] + -(-4 * n // 16) * 16 + 16
            ic = code(pk, io)
            tri = np.frombuffer(idx, np.uint8).reshape(ntri, 4)[:, :3]
            ok_idx &= ic == 0x6A00C000 | (mapchunks.MAPI_HDR + 3 * nv) | ntri << 16 and \
                bytes(pk[io:io + 3 * ntri]) == tri.tobytes() and len(pk) == io + -(-3 * ntri // 16) * 16
        if bool(nv or fits) != mapchunks.NARROW_USED:
            ok_idx = False
    check(ok_idx, "MAP_NARROW: indexed chunks carry V3-8 USN triangles (u8 x3), NARROW_USED set")
    check(ok_p8 and n8 > 20, f"MAP_NARROW: positions within -127..127 as V3-8 signed, same values ({n8} chunks)")
    check(ok_p16 and n16 > 20, f"MAP_NARROW: positions beyond as V3-16, unchanged ({n16} chunks)")
    check(ok_col, "MAP_NARROW alone: colour stays V4-8")
    set_flags(True, False)
    mapchunks.reset_narrow()
    pos, st, col = chunk(rng, 10, 30000, 0)  # distinct corners: unindexed, wide positions
    pk, offs, nw = mapchunks.chunk_packet(0, 0, 10, pos, st, col)
    check(nw >> 16 == 0 and not mapchunks.NARROW_USED, "MAP_NARROW: an unindexed chunk with wide positions stays wide")


def test_col5(rng):
    set_flags(False, True)
    for fl, name in ((0, "opaque"), (1, "opaque, culled"), (mapcfg.CHUNK_BLEND, "blended"),
                     (mapcfg.CHUNK_BLEND | mapcfg.CHUNK_ADD, "additive"), (mapcfg.CHUNK_ADD, "CHUNK_ADD alone")):
        mapchunks.reset_narrow()
        pos, st, col = chunk(rng, 20, 30000, 0)
        pk, offs, nw = mapchunks.chunk_packet(0, fl, 20, pos, st, col)
        cc = code(pk, offs[2])
        if fl & (mapcfg.CHUNK_BLEND | mapcfg.CHUNK_ADD):
            check(cc >> 24 == 0x6E and bytes(pk[offs[2]:offs[2] + 240]) == col and not mapchunks.NARROW_USED,
                  f"MAP_COL5: {name} chunk keeps V4-8 colour")
        else:
            C = np.frombuffer(col, np.uint8).reshape(60, 4).astype(np.int32)
            c = np.minimum(31, (C[:, :3] + 4) >> 3)
            want = (c[:, 0] | c[:, 1] << 5 | c[:, 2] << 10 | 0x8000).astype("<u2")
            check(cc == 0x6F008000 | (mapchunks.VU1L.MAP_HDR + 2) | 60 << 16 and np.array_equal(np.frombuffer(pk, "<u2", 60, offs[2]), want) and mapchunks.NARROW_USED,
                  f"MAP_COL5: {name} chunk gets V4-5 colour (rounded, alpha bit 1), NARROW_USED set")
    pk, offs = mapchunks.chunk_streams(1, b"\0" * 18, b"\0" * 12, bytes([0x80, 0xFF, 0x03, 0]) * 3, opaque=True)
    check(struct.unpack_from("<H", pk, offs[2])[0] == 16 | 31 << 5 | 0 << 10 | 0x8000,
          "MAP_COL5: 0x80 -> 16 (x8 = 0x80), 0xFF -> 31, 0x03 -> 0")


def block(rng, near_narrow):
    """A one-cell block: one resident chunk (wide: distinct corners, wide positions) and one near chunk (positions
    within +-100 when near_narrow) -> (cells, res, all_chunks, nres) for write_cells, resident packets made first as
    export_map does"""
    ch = []
    for pmax in (30000, 100 if near_narrow else 30000):
        pos, st, col = chunk(rng, 12, pmax, 0)
        ch.append((0, 0, 12, pos, st, col, [0.0, 0.0, 0.0], [1.0, 1.0, 1.0], [0.0, 0.0, 0.0], 1.0, 4096))
    mapchunks.reset_narrow()
    mapchunks.chunk_packet(*ch[0][:6])  # export_map's resident chunk loop
    return [((0, 0, 0), [0], [1])], ch[:1], ch, 1


def test_cells(rng):
    set_flags(True, False)
    mapcells.RES_SIZE[:] = [0]
    w1 = lambda tab: struct.unpack_from("<I", tab, 4)[0]
    cells, res, allc, nres = block(rng, True)
    used_res = mapchunks.NARROW_USED
    t1, _ = mapcells.write_cells(cells, res, allc, nres)
    cells, res, allc, nres = block(rng, False)
    t2, _ = mapcells.write_cells(cells, res, allc, nres)
    check(not used_res and w1(t1) & mapcells.CELLS_NARROW, "CELLS_NARROW: set when only a near-level chunk is narrow")
    check(not w1(t2) & mapcells.CELLS_NARROW, "CELLS_NARROW: clear for the next block in the same process without one")
    check(w1(t1) & ~mapcells.CELLS_NARROW == w1(t2), "CELLS_NARROW: the rest of cell table word 1 unchanged")


def test_chunk_range(rng):
    """export_map.py's layout: align 16, packet, chunk after chunk, the chunk table (offset `end`) right after the last"""
    import lz4items
    for flags, name in ((True, "MAP_NARROW"), (False, "wide")):
        set_flags(flags, flags)
        mapchunks.reset_narrow()
        blob, rows, exact = bytearray(), [], []
        for ntri, pmax, shared in ((12, 30000, 0), (20, 100, 0), (30, 100, 7), (15, 30000, 5), (18, 90, 4), (9, 90, 3)):
            blob += b"\0" * (-(len(blob) + lz4items.HDR) % 16)
            pk, offs, nw = mapchunks.chunk_packet(0, 0, ntri, *chunk(rng, ntri, pmax, shared))
            base = len(blob) + lz4items.HDR
            rows.append((0, 0, nw & 0xFFFF, nw >> 16, *(base + o for o in offs)))
            blob += pk
            exact.append(base + len(pk))
        end = len(blob) + lz4items.HDR
        ok = all(lz4items.chunk_range(rows, end, j, j + 1)[1] >= exact[j] for j in range(len(rows)))
        if flags:  # narrow: exact, the last chunk's too (it overshoots without the cut to `end`)
            got = [lz4items.chunk_range(rows, end, j, j + 1)[1] for j in range(len(rows))]
            check(got == exact and exact[-1] == end, f"chunk_range {name}: every chunk's end is its packet's end ({got == exact})")
            wide = lz4items.chunk_range(rows, 1 << 30, len(rows) - 1, len(rows))[1]
            check(wide > end, "chunk_range narrow: without the cut the last chunk would run past the streams area")
        else:
            check(ok, f"chunk_range {name}: no chunk's end before its packet's end")


def main():
    rng = np.random.default_rng(7)
    test_identity(rng)
    test_narrow(rng)
    test_col5(rng)
    test_cells(rng)
    test_chunk_range(rng)
    set_flags(False, False)
    print(f"test_narrow: {len(FAILS)} failed")
    return len(FAILS)


if __name__ == "__main__":
    sys.exit(main())
