#!/usr/bin/env python3
"""Map chunk packets through tools/vifsim.py (a model of the VIF1) against tools/mapstreams.decode_streams, and the
8-bit texture coordinates of MAP_ST8 (tools/mapchunks.py st_narrow / st8_round), on synthetic chunks
(tools/ci/offline.sh step 15).

  1 every stream form (V3-16 / V3-8 positions, V2-16 / V2-8 st, V4-8 / V4-5 colour, V4-8 / V3-8 triangles; list and
    indexed): what the VIF writes to VU1 memory = what decode_streams reads (st of V2-8 as (ROW + u8) = st >> e);
    the VIF ends every packet in normal mode (STMOD 0)
  2 st_narrow: exact forms only (all equal, a common step, the 255-step span and the ST8_EMAX cap, 65535, too small
    to pay), and MAP_ST8_ROUND_ONLY / MAP_ST8=0 never narrow
  3 V2-8 packets: the st code region {NOP, STMOD 1, STROW, ROW0}{ROW1, e, 0, UNPACK}, colour code word STMOD 0, and only
    the st unpack runs in offset mode
  4 st8_round on synthetic chunks sharing corners (one with a near level, one relief, one in 1/1024 units, one a whole
    repeat away, one foliage): every value within MAP_ST8_TEXEL texels of its finest level, every shared corner one
    place in the repeat, foliage untouched, a second pass changes nothing, MAP_ST8=0 / MAP_ST8_TEXEL 0 return the
    chunks as they were; the rounded packets go V2-8
Exit code = number of failed checks."""
import os
import struct
import sys

import numpy as np

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import mapchunks  # noqa: E402
import mapstreams  # noqa: E402
import vifsim  # noqa: E402
from vu1layout import L as VU1L  # noqa: E402

FAILS = []


def check(ok, what):
    print(("ok   " if ok else "FAIL ") + what)
    if not ok:
        FAILS.append(what)


def flags(**kw):
    """set mapchunks switches (NARROW, COL5, ST8, ...) -> their old values"""
    old = {k: getattr(mapchunks, k) for k in kw}
    for k, v in kw.items():
        setattr(mapchunks, k, v)
    return old


def packet_vs_decoder(b, offs, ntri, nv):
    """(VU1 memory of the packet = decode_streams' values, STMOD 0 at the end) for one chunk_streams packet"""
    rec = (0, 0, ntri | nv << 16, *offs, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1.0)
    rec = struct.unpack(mapstreams.REC_FMT, struct.pack(mapstreams.REC_FMT, *rec))
    p, s, c, i = mapstreams.decode_streams(bytes(b), rec)
    vif = vifsim.run(bytes(b))
    a = mapchunks.MAPI_HDR if nv else VU1L.MAP_HDR
    n = nv or 3 * ntri
    e = 0
    if mapstreams._code(b, offs[1])[1] == 0x6:
        e = mapstreams.st8_row(b, offs[1])[2]
    sx = lambda x: x - (1 << 32) if x >> 31 else x
    ok = True
    for k in range(n):
        q = vif.mem.get(a + 3 * k), vif.mem.get(a + 3 * k + 1), vif.mem.get(a + 3 * k + 2)
        if None in q:
            return False, vif
        ok &= [sx(x) for x in q[0][:3]] == p[k].tolist()
        ok &= q[1][:2] == (s[k].astype(np.int64) >> e).tolist()
        ok &= q[2] == c[k].tolist()
    if nv:
        for t in range(ntri):
            ok &= vif.mem.get(a + 3 * nv + t, [None] * 3)[:3] == i[t].tolist()
    return ok and vif.mode == 0, vif


def test_forms():
    rng = np.random.default_rng(3)
    ntri, nv = 5, 9
    for narrow in (False, True):
        for col5 in (False, True):
            old = flags(NARROW=narrow, COL5=col5)
            try:
                for lim in (3000, 100):
                    for indexed in (False, True):
                        n = nv if indexed else 3 * ntri
                        P = rng.integers(-lim, lim + 1, (n, 3)).astype("<i2")
                        S = rng.integers(0, 65536, (n, 2)).astype("<u2")
                        C = rng.integers(0, 256, (n, 4)).astype(np.uint8)
                        idx = np.zeros((ntri, 4), np.uint8)
                        idx[:, :3] = rng.integers(0, nv, (ntri, 3))
                        b, offs = mapchunks.chunk_streams(ntri, P.tobytes(), S.tobytes(), C.tobytes(),
                                                          nv if indexed else 0, idx.tobytes() if indexed else None,
                                                          opaque=True)
                        ok, _ = packet_vs_decoder(b, offs, ntri, nv if indexed else 0)
                        check(ok, f"VIF model = decoder: narrow={int(narrow)} col5={int(col5)} lim={lim} "
                                  f"indexed={int(indexed)}")
            finally:
                flags(**old)


def test_narrow_forms():
    old = flags(ST8=True, ST8_ROUND_ONLY=False)
    try:
        sn = lambda S: mapchunks.st_narrow(np.asarray(S, "<u2").tobytes(), len(S))
        r = sn([[500, 9000]] * 30)
        check(r is not None and r[1:] == (500, 9000, 0), "st_narrow: all equal -> span 0 at e 0 (the smallest that "
              f"fits) {None if r is None else r[1:]}")
        S = np.stack([np.arange(30) * 64 + 4096, np.arange(30) * 8], 1)  # multiples of 8; s spans 1856 = 232 x 8: e 3
        r = sn(S)
        ok = r is not None and r[3] == 3 and np.array_equal(
            (np.frombuffer(r[0], np.uint8).reshape(-1, 2) + np.array(r[1:3])) << r[3], S)
        check(ok, "st_narrow: a common step 8: e 3, (ROW + u8) << e = the values")
        S = np.stack([np.arange(30) * 2 ** 7 * 9, np.zeros(30)], 1)  # span 29 x 9 x 128 needs e 10 > ST8_EMAX
        check(sn(S) is None, "st_narrow: a span past 255 steps at ST8_EMAX stays V2-16")
        check(sn([[65535, 65535]] * 9 + [[65280, 65535]] * 9) is not None, "st_narrow: values up to 65535")
        check(sn([[0, 0], [1, 255]] * 4) is None, "st_narrow: 8 corners: V2-8 + 16 bytes of code is no smaller")
        flags(ST8_ROUND_ONLY=True)
        check(sn([[8, 8]] * 30) is None, "st_narrow: MAP_ST8_ROUND_ONLY never narrows")
        flags(ST8_ROUND_ONLY=False, ST8=False)
        check(sn([[8, 8]] * 30) is None, "st_narrow: MAP_ST8=0 never narrows")
    finally:
        flags(**old)


def test_packets():
    rng = np.random.default_rng(5)
    old = flags(ST8=True, ST8_ROUND_ONLY=False)
    ok_mem = ok_code = ok_mode = True
    n8 = 0
    try:
        for narrow in (False, True):
            for col5 in (False, True):
                flags(NARROW=narrow, COL5=col5)
                for indexed in (False, True):
                    for it in range(6):
                        ntri, nv = 20, 30
                        n = nv if indexed else 3 * ntri
                        P = rng.integers(-3000, 3000, (n, 3)).astype("<i2")
                        e = int(rng.integers(0, 8))
                        base = rng.integers(0, 60000 >> e, 2)
                        S = ((base + rng.integers(0, 256, (n, 2))) << e).clip(0, 65535).astype("<u2")
                        C = rng.integers(0, 256, (n, 4)).astype(np.uint8)
                        idx = np.zeros((ntri, 4), np.uint8)
                        idx[:, :3] = rng.integers(0, nv, (ntri, 3))
                        mapchunks.reset_narrow()
                        b, offs = mapchunks.chunk_streams(ntri, P.tobytes(), S.tobytes(), C.tobytes(),
                                                          nv if indexed else 0, idx.tobytes() if indexed else None,
                                                          opaque=True, st8=True)
                        ok, vif = packet_vs_decoder(b, offs, ntri, nv if indexed else 0)
                        ok_mem &= ok
                        w = struct.unpack_from("<8I", b, offs[1] - 32)
                        if w[7] >> 24 == 0x66:
                            n8 += 1
                            ok_code &= w[:3] == (0, 0x05000001, 0x30000000) and w[6] == 0 and \
                                struct.unpack_from("<I", b, offs[2] - 16)[0] == 0x05000000 and mapchunks.NARROW_USED
                        ok_mode &= all(m == 0 or c == 0x66 for c, _, _, m in vif.unpacks)
    finally:
        flags(**old)
    check(ok_mem, "V2-8 packets: VU1 memory = decoder, STMOD 0 at the end (list / indexed, narrow / COL5)")
    check(ok_code and n8 > 30, f"V2-8 packets: st code region, colour STMOD 0, NARROW_USED ({n8} V2-8 of 48)")
    check(ok_mode, "V2-8 packets: only the st unpack runs in offset mode")


def synth_chunks(rng):
    """chunks sharing corners: (chunk tuples, textures, CHUNK_BUMP). A strip of quads cut into 4 chunks of one 128 x 128
    texture (chunk 2 relief, chunk 3 in 1/1024 units), the copy of chunk 1 a whole repeat (4096) further on (another
    chunk, as ST_ALIGN can make), a near-level texture chunk and a foliage chunk on their own."""
    def quads(x0, nq, st0, sc, ti, fl, sts, step=2.0 ** -8):
        tris, sts_ = [], []
        for q in range(nq):
            x = x0 + q
            c = [(x, 0, 0), (x + 1, 0, 0), (x + 1, 0, 1), (x, 0, 1)]
            u = [(st0[0] + (cx - x0) * sc, st0[1] + cz * sc) for cx, _, cz in c]
            for t in ((0, 1, 2), (0, 2, 3)):
                tris += [c[k] for k in t]
                sts_ += [u[k] for k in t]
        org = (x0 + nq / 2, 0.0, 0.5)
        P = np.rint((np.array(tris, np.float64) - org) / step).astype("<i2")
        S = (np.array(sts_, np.float64) * (sts / 4096)).round().astype("<u2")
        n = len(P)
        pad = lambda b: b + b"\0" * (-len(b) % 16)
        return (ti, fl, n // 3, pad(P.tobytes()), pad(S.tobytes()), pad(np.full((n, 4), 0x80, np.uint8).tobytes()),
                [0, 0, 0], [0, 0, 0], org, step, sts)
    sc = 307  # 1 m = 0.075 repeats (9.6 texels of 128): odd values; a 10 m chunk spans ~190 steps of 1/2 texel
    ch = [quads(0, 10, (1001, 77), sc, 0, 1, 4096), quads(10, 10, (1001 + 10 * sc, 77), sc, 0, 1, 4096),
          quads(20, 10, (1001 + 20 * sc, 77), sc, 0, 1, 4096), quads(30, 10, (1001 + 30 * sc, 77), sc, 0, 1, 1024),
          quads(10, 10, (1001 + 10 * sc + 4096, 77), sc, 0, 0, 4096),
          quads(50, 10, (333, 999), sc, 1, 1, 4096), quads(70, 10, (333, 999), sc, 0, mapchunks.CHUNK_GRASS, 4096)]
    tex = [{"w": 128, "h": 128}, {"w": 128, "h": 64, "near": b"x"}]
    bump = [None, None, ("k", [1]), None, None, None, None]
    return ch, tex, bump


def test_round():
    rng = np.random.default_rng(9)
    ch, tex, bump = synth_chunks(rng)
    old = flags(ST8=True, ST8_TEXEL=0.25, ST8_ROUND_ONLY=False)
    import export_normal
    oldb = list(export_normal.CHUNK_BUMP)
    export_normal.CHUNK_BUMP[:] = bump
    try:
        out = mapchunks.st8_round(ch, tex)
        U = lambda c: np.frombuffer(bytes(c[4][:12 * c[2]]), "<u2").reshape(-1, 2).astype(np.int64) * (4096 // c[10])
        W = lambda c: tuple(map(tuple, np.asarray(c[8]) + c[9] * np.frombuffer(bytes(c[3][:18 * c[2]]), "<i2").reshape(-1, 3)))
        lim_ok = True
        before, after = {}, {}  # (texture, position) -> {chunk: places in the repeat}
        for i, (a, b) in enumerate(zip(ch, out)):
            t = tex[a[0]]
            eff = max(t["w"], t["h"]) * (2 if t.get("near") else 1)
            eff = max(eff, mapchunks.BUMP_TEX) if bump[i] else eff
            d = np.abs(U(b) - U(a)).max() / 4096 * eff
            lim_ok &= d <= 0.25 + 1e-9
            if a[1] & mapchunks.CHUNK_GRASS:
                check(bytes(a[4]) == bytes(b[4]), "st8_round: foliage untouched")
            for m, c in ((before, a), (after, b)):
                for w, u in zip(W(c), U(c).tolist()):
                    m.setdefault((c[0], w), {}).setdefault(i, set()).add((u[0] % 4096, u[1] % 4096))
        check(lim_ok, "st8_round: every value within 0.25 texel of its finest level (near level, relief)")
        one = lambda g: len(set().union(*g.values())) == 1
        shared = [k for k, g in before.items() if len(g) > 1 and one(g)]  # corners chunks agreed on before
        seam = sum(not one(after[k]) for k in shared)
        check(seam == 0 and len(shared) > 20, f"st8_round: corners shared by chunks keep one place in the repeat "
              f"({len(shared)} shared, {seam} differ after)")
        moved = sum(int((U(a) != U(b)).any(1).sum()) for a, b in zip(ch, out))
        again = mapchunks.st8_round(out, tex)
        check(moved > 100 and all(bytes(a[4]) == bytes(b[4]) for a, b in zip(out, again)),
              f"st8_round: {moved} corners moved, a second pass changes nothing")
        n8 = sum(mapchunks.st_narrow(c[4], 3 * c[2]) is not None for c in out)
        n8a = sum(mapchunks.st_narrow(c[4], 3 * c[2]) is not None for c in ch)
        check(n8 >= 5 and n8a == 0, f"st8_round: {n8} of {len(out)} chunks then fit V2-8 ({n8a} before)")
        for k, v in (("ST8", False), ("ST8_TEXEL", 0.0)):
            flags(**{k: v})
            same = mapchunks.st8_round(ch, tex)
            check(all(bytes(a[4]) == bytes(b[4]) for a, b in zip(ch, same)), f"st8_round: {k}={v} changes nothing")
            flags(ST8=True, ST8_TEXEL=0.25)
    finally:
        flags(**old)
        export_normal.CHUNK_BUMP[:] = oldb


def main():
    test_forms()
    test_narrow_forms()
    test_packets()
    test_round()
    print(f"{len(FAILS)} failed")
    return len(FAILS)


if __name__ == "__main__":
    sys.exit(main())
