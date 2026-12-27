"""Lossless packing of map chunk packets (tools/mapchunks.py MAP_FOLD / MAP_A24 / MAP_IPAD), on synthetic chunks.

  1 every form (lists / indexed, positions V3-16 / V3-8, st V2-16 / V2-8, colour with alpha all 0x80 / not, with and
    without padding vertices) through tools/vifsim.py as the runtime sends a packed packet (the DMA tag's STCYCL + pos
    UNPACK in front, the map's mask 0x40404040 and ROW.w 0x80): what lands in VU1 memory = the same chunk's unpacked
    packet, field for field, for every stored vertex and triangle; STMOD 0, ROW.w 0x80, the mask unchanged after it;
    mapstreams.decode_streams reads the same arrays from both
  2 the layout: every stream after pos starts 16-byte aligned with its UNPACK the word before it; the triangle stream
    where map_i.h chunk_idx_off_fold puts it; the record's layout byte (chunk_packet: fold, positions V3-8, colour
    V3-8, padding vertices) as the stream codes say
  3 the stream-by-stream path (vu1.c sref): a packed stream cut where its vectors end on a qword, the rest as a second
    UNPACK at its address, gives the same VU1 memory as the packet
  4 MAP_FOLD=0 (and A24 / IPAD 0): chunk_packet's bytes and count word are the unpacked ones; foliage stays unpacked"""
import os
import struct
import sys

import numpy as np

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import mapchunks  # noqa: E402
import mapstreams  # noqa: E402
import vifsim  # noqa: E402

FAILS = []
MASK, ROWW = 0x40404040, 0x80
p16 = lambda k: -(-k // 16) * 16


def check(ok, what):
    print(("ok   " if ok else "FAIL ") + what)
    if not ok:
        FAILS.append(what)


def flags(**kw):
    old = {k: getattr(mapchunks, k) for k in kw}
    for k, v in kw.items():
        setattr(mapchunks, k, v)
    return old


def run(pk, pre=b""):
    v = vifsim.Vif(0)
    v.mask, v.row = MASK, [0, 0, 0, ROWW]
    return vifsim.run(pre + bytes(pk), 0, v)


def vu_fields(v, nv, n, ntri):
    a0 = 8 if nv else 7
    g = lambda q, f: v.mem.get(q, [None] * 4)[:f]
    out = [(g(a0 + 3 * i, 3), g(a0 + 3 * i + 1, 2), g(a0 + 3 * i + 2, 4)) for i in range(n)]
    out += [g(a0 + 3 * nv + t, 3) for t in range(ntri if nv else 0)]
    return out


def chunk(rng, ntri, nv, lim, alpha80, st_small):
    n = nv or 3 * ntri
    P = rng.integers(-lim, lim + 1, (n, 3)).astype("<i2")
    S = (rng.integers(100, 300, (n, 2)) * 64 if st_small else rng.integers(0, 65536, (n, 2))).astype("<u2")
    C = rng.integers(0, 256, (n, 4)).astype(np.uint8)
    if alpha80:
        C[:, 3] = 0x80
    idx = np.zeros((ntri, 4), np.uint8)
    if nv:
        idx[:, :3] = rng.integers(0, nv - 2 if nv > 3 else nv, (ntri, 3))  # the last two may be padding
    return P, S, C, idx


def test_forms(tight):
    rng = np.random.default_rng(11)
    sends = dict(parts=0, head=0)
    nforms = 0
    for indexed in (False, True):
        for lim in (3000, 100):
            for alpha80 in (True, False):
                for st_small in (False, True):
                    for pad in ((0, 1, 2) if indexed else (0,)):
                        ntri, nv = 7, (24 if indexed else 0)
                        P, S, C, idx = chunk(rng, ntri, nv, lim, alpha80, st_small)
                        n = nv or 3 * ntri
                        nreal = n - pad if indexed else 0
                        if pad:  # the exporter's padding: copies of the last real vertex
                            for arr in (P, S, C):
                                arr[n - pad:] = arr[n - pad - 1]
                        args = (ntri, P.tobytes(), S.tobytes(), C.tobytes(), nv, idx.tobytes() if nv else None, True, True)
                        old = flags(ST8=True, ST8_ROUND_ONLY=False, NARROW=True, COL5=False, A24=True, IPAD=True,
                                    TIGHT=tight)
                        try:
                            b0, o0 = mapchunks.chunk_streams(*args)
                            b1, o1 = mapchunks.chunk_streams(*args, True, nreal)
                            lay = mapchunks.LAST_LAY
                        finally:
                            flags(**old)
                        m = nreal or n
                        f = mapstreams._code
                        pfmt = 0xA if lay & mapchunks.LAY_P8 else 0x9
                        a0 = 8 if nv else 7
                        pre = struct.pack("<2I", 0x01000103, (0x60 | pfmt) << 24 | m << 16 | 0x8000 | a0)
                        v0 = vifsim.run(bytes(b0), 0, vifsim.Vif(0))
                        v1 = run(b1, pre)
                        same = vu_fields(v0, nv, m, ntri) == vu_fields(v1, nv, m, ntri)
                        state = v1.mode == 0 and v1.row[3] == ROWW and v1.mask == MASK
                        al = all(o % (4 if tight else 16) == 0 for o in o1) and o1[0] == 0 and len(b1) % 16 == 0
                        al &= bool(lay & mapchunks.LAY_TIGHT) == tight
                        cw = f(b1, o1[1])[1] in (0x5, 0x6) and f(b1, o1[2])[1] in (0xA, 0xE)
                        lay_ok = (bool(lay & mapchunks.LAY_A24) == (f(b1, o1[2])[0] >> 24 == 0x7A) and
                                  bool(lay & mapchunks.LAY_P8) == (pfmt == 0xA) and (lay >> 24 & 3) == n - m and
                                  bool(lay & mapchunks.LAY_FOLD))
                        rec0 = struct.unpack(mapstreams.REC_FMT, struct.pack(mapstreams.REC_FMT, 0, 0, ntri | nv << 16,
                                             *o0, *([0.0] * 9), 1.0))
                        rec1 = struct.unpack(mapstreams.REC_FMT, struct.pack(mapstreams.REC_FMT, 0, 0,
                                             ntri | nv << 16 | lay, *o1, *([0.0] * 9), 1.0))
                        d0, d1 = mapstreams.decode_streams(bytes(b0), rec0), mapstreams.decode_streams(bytes(b1), rec1)
                        dec = all((x is None and y is None) or np.array_equal(x, y) for x, y in zip(d0, d1))
                        tri_ok = True
                        if nv:  # map_i.h chunk_idx_off_fold
                            cb = 3 if lay & mapchunks.LAY_A24 else 4
                            e = p16(cb * m)
                            to = o1[2] + e + (0 if e - -(-cb * m // 4) * 4 >= 8 else 16)
                            if tight:
                                to = o1[2] + -(-cb * m // 4) * 4 + 8
                            tri_ok = f(b1, to)[1] == 0xA and bytes(b1[to:to + 3 * ntri]) == idx[:, :3].tobytes()
                        nforms += 1
                        tag = (f"tight={int(tight)} indexed={int(indexed)} lim={lim} alpha80={int(alpha80)} "
                               f"st8={int(st_small)} pad={pad} "
                               f"({len(b0)} -> {len(b1)} B)")
                        check(same and state and al and cw and lay_ok and dec and tri_ok,
                              f"packed = unpacked in VU1 memory, layout, record byte, decoder: {tag}"
                              + ("" if same else " [VU1 memory]") + ("" if state else " [state]") + ("" if al else " [align]")
                              + ("" if cw else " [codes]") + ("" if lay_ok else " [lay]") + ("" if dec else " [decode]")
                              + ("" if tri_ok else " [triangles]"))
                        # 3 stream by stream: each stream cut at its last whole-qword run of vectors, rest re-sent
                        if nv:
                            parts = [(o1[0], m, 6 if pfmt == 0x9 else 3, (0x60 | pfmt), a0, 3),
                                     (o1[1], m, 2 if f(b1, o1[1])[1] == 0x6 else 4, f(b1, o1[1])[0] >> 24, a0 + 1, 3),
                                     (o1[2], m, 3 if lay & mapchunks.LAY_A24 else 4, f(b1, o1[2])[0] >> 24, a0 + 2, 3)]
                            v2 = vifsim.Vif(0)
                            v2.mask, v2.row = MASK, [0, 0, 0, ROWW]
                            for so, cnt, vb, cmd, addr, stride in parts:
                                if cmd & 0xF == 0x6:  # V2-8: offset mode with the stream's ROW (st_put)
                                    r0, r1, e = mapstreams.st8_row(b1, so)
                                    vifsim.run(struct.pack("<6I", 0x05000001, 0x30000000, r0, r1, e, ROWW), 0, v2)
                                g = 16 if vb & 1 else 8 if vb & 2 else 4
                                h = 0  # vu1.c sref: a head copied until a vector starts on a qword
                                while h < cnt and h < g and (so + h * vb) % 16:
                                    h += 1
                                if (so + h * vb) % 16:
                                    h = cnt
                                k = (cnt - h) - (cnt - h) % g
                                usn = 0x4000 if cmd & 0xF != 0x9 and not (cmd & 0xF == 0xA and so == o1[0]) else 0
                                code = lambda c, num, ad: c << 24 | num << 16 | 0x8000 | usn | ad
                                pk = b""
                                for a, b_ in ((0, h), (h, h + k), (h + k, cnt)):
                                    if b_ > a:
                                        part = bytes(b1[so + a * vb:so + b_ * vb])
                                        pk += struct.pack("<I", code(cmd, b_ - a, addr + a * stride)) + part + \
                                            b"\0" * (-len(part) % 4)
                                sends["parts"] += sum(1 for a, b_ in ((0, h), (h, h + k), (h + k, cnt)) if b_ > a)
                                sends["head"] += h > 0
                                if cmd & 0xF == 0x9 or (cmd & 0xF == 0xA and so == o1[0]):
                                    pk = struct.pack("<I", 0x01000103) + pk
                                vifsim.run(pk + (struct.pack("<I", 0x05000000) if cmd & 0xF == 0x6 else b""), 0, v2)
                            check(vu_fields(v2, nv, m, 0) == vu_fields(v1, nv, m, 0),
                                  f"stream by stream (sref's split) = the packet: {tag}")
    check(nforms == 32, f"forms covered: {nforms} (tight={int(tight)}); stream-by-stream parts {sends['parts']}, "
                        f"with a head copy {sends['head']}")


def test_off():
    rng = np.random.default_rng(5)
    for nv in (0, 12):  # list corners: all distinct, or 21 corners over 12 shared vertices (index_chunk indexes them)
        P, S, C, idx = chunk(rng, 7, 0, 3000, True, True)
        if nv:
            pick = np.concatenate([np.arange(12), rng.integers(0, 12, 9)])
            P, S, C = P[pick % 12], S[pick % 12], C[pick % 12]
        args = (7, P.tobytes(), S.tobytes(), C.tobytes())
        old = flags(FOLD=False, A24=False, IPAD=False, INDEXED=True)
        try:
            a = mapchunks.chunk_packet(0, 0, *args)
            ref = mapchunks.chunk_streams(7, *args[1:], opaque=True, st8=True)
            ix = mapchunks.index_chunk(7, *args[1:], True, True)
            if ix is not None:
                ref = mapchunks.chunk_streams(7, *ix[1:4], ix[0], ix[4], True, True)
        finally:
            flags(**old)
        check(bytes(a[0]) == bytes(ref[0]) and a[2] >> 24 == 0, f"MAP_FOLD=0: the unpacked packet, no layout byte (nv={nv})")
    # foliage: tufts of 2 triangles sharing an edge (4 vertices), 10 tufts: MAP_GRASS_IDX=0 keeps lists with code qwords;
    # =1 packs and indexes them, vertices in first-use order (every triangle's new vertices are the next numbers), so
    # the first n triangles name vertices 0..k only (mapchunk.c's density prefix)
    P, S, C, idx = chunk(rng, 20, 0, 3000, True, True)
    quad = [0, 1, 2, 2, 1, 3]
    pick = np.array([4 * (t // 6) + quad[t % 6] for t in range(60)])
    P, S, C = P[pick % 40], S[pick % 40], C[pick % 40]
    for gi in (False, True):
        old = flags(FOLD=True, GRASS_IDX=gi, COL5=False)  # (MAP_COL5 is lossy)
        try:
            g = mapchunks.chunk_packet(0, mapchunks.CHUNK_GRASS, 20, P.tobytes(), S.tobytes(), C.tobytes())
        finally:
            flags(**old)
        nw = g[2]
        if not gi:
            check(nw >> 24 == 0 and g[1][0] == 16, "MAP_GRASS_IDX=0: foliage stays as lists with code qwords")
            continue
        rec = struct.unpack(mapstreams.REC_FMT, struct.pack(mapstreams.REC_FMT, 0, mapchunks.CHUNK_GRASS, nw, *g[1],
                                                             *([0.0] * 9), 1.0))
        p, s, c, i = mapstreams.decode_streams(bytes(g[0]), rec)
        first_use, hi = True, -1
        for v in i.ravel():
            first_use &= v <= hi + 1
            hi = max(hi, v)
        same = i is not None and np.array_equal(p[i].reshape(-1, 3), P.astype(np.int16)) and \
            np.array_equal(c[i].reshape(-1, 4), C)
        check(bool(nw >> 31) and nw >> 16 & 0xFF == 42 and nw >> 24 & 3 == 2 and first_use and same,
              f"MAP_GRASS_IDX=1: foliage packed and indexed (40 vertices for 60 corners, count 42, 2 not stored), "
              f"first-use order, "
              f"the same corners")


if __name__ == "__main__":
    test_forms(False)
    test_forms(True)
    test_off()
    print(f"\n{len(FAILS)} failed")
    sys.exit(1 if FAILS else 0)
