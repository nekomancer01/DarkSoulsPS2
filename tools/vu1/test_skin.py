"""Compare ref/vu1skin.vsm (the old in-place skin program, kept only as this test's reference) with vu1skin2.vsm
(pipelined, indexed batches) on random batches in the emulator: the reference reads each triangle's corners in a row,
vu1skin2 the same vertices once each through the batch's triangle qwords (layout.py SKIN_VB)."""
import math, os, random, sys
import gen
from vuemu import VU1, U, vertices

SRC = os.path.join(os.path.dirname(os.path.abspath(__file__)), '../../ps2/proto/src/')
REF = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'ref/')
FOC, FOCY, ZS, NEAR, G = 554.0, 500.0, 65535 * 0.25 * 16, 0.25, 1700.0
FOG = (-30.0, 300.0, 40.0, 255.0)  # a, b, fmin, fmax
CX, CY = 2048.0, 2048.0


def gif_tag(nloop, eop, pre, prim, flg, nreg):
    lo = nloop | (eop << 15) | (pre << 46) | (prim << 47) | (flg << 58) | (nreg << 60)
    return [lo & 0xFFFFFFFF, lo >> 32]


def rot(rng):
    a, b, c = (rng.uniform(0, 2 * math.pi) for _ in range(3))
    ca, sa, cb, sb, cc, sc = math.cos(a), math.sin(a), math.cos(b), math.sin(b), math.cos(c), math.sin(c)
    Rz = [[ca, -sa, 0], [sa, ca, 0], [0, 0, 1]]
    Ry = [[cb, 0, sb], [0, 1, 0], [-sb, 0, cb]]
    Rx = [[1, 0, 0], [0, cc, -sc], [0, sc, cc]]
    mm = lambda A, B: [[sum(A[i][k] * B[k][j] for k in range(3)) for j in range(3)] for i in range(3)]
    return mm(mm(Rz, Ry), Rx)


def unit(v):
    n = math.sqrt(sum(x * x for x in v))
    return [x / n for x in v]


def put_lights(vu, lights):
    """the LIGHT block (layout.py) for lights = [(view-space direction towards the light, colour)] (<= 3)"""
    lights = (list(lights) + [([0, 0, 1], [0, 0, 0])] * 3)[:3]
    for k in range(3):
        vu.wq(gen.LIGHT + k, [lights[0][0][k], lights[1][0][k], lights[2][0][k], 1 / 255 if k == 0 else 0], True)
        vu.wq(gen.LIGHT + 3 + k, list(lights[k][1]) + [0], True)
    vu.lights = lights


def setup(vu, new, tris, rng, flat, cull, bones=20, zrange=(0.1, 12), split=False, indexed=None, corners=None):
    """split: the batch header as a prebuilt model packet holds it (K1 / K2 without the per-draw terms, no PRIM
    template) and the per-draw terms in the SKIN_DRAW block (vu1.c vu1_skin_begin); else everything in the header and
    the SKIN_DRAW adds zero. indexed (default: new): the batch's vertices once each at SKIN_VB and one triangle qword
    per triangle at 9 (u8 4 x vertex number); else every corner's vertex in a row at 9 (the reference program's
    input). The vertices are a pool of about half as many as corners (<= SKIN_VERTS), each corner one of them
    (corners: that list, else drawn from rng); vu.corner[i] = the address of corner i's vertex"""
    indexed = new if indexed is None else indexed
    w = lambda a, v: vu.wq(a, v, True)
    if new:
        w(4, [FOC, -FOCY, ZS, FOG[0]]); w(5, [CX, CY, 0, FOG[1]])
        w(6, [FOC / G, FOCY / G, 2 * NEAR, FOG[2]]); w(7, [0, 0, -1, FOG[3]])
    else:
        w(4, [FOC, -FOCY, ZS, FOG[0]]); w(5, [CX, CY, 0, FOG[1]])
        w(6, [FOC / G, FOCY / G, 1, FOG[2]]); w(7, [0, 0, -2 * NEAR, FOG[3]])
    Lv = unit([0.4 + 0.1 * (tris % 3), 0.8, -0.45])  # one view-space light for the draw (as model.c; not from rng)
    for b in range(bones):
        R = rot(rng)
        t = [rng.uniform(-3, 3), rng.uniform(-2, 2), rng.uniform(*zrange)]
        [rng.uniform(-1, 1) for _ in range(3)]  # (was a random light per bone: keeps the random sequence)
        L = [sum(R[i][j] * Lv[i] for i in range(3)) for j in range(3)]  # bone space: R^T Lv
        for j in range(3):
            w(8 + 4 * b + j, [R[0][j], R[1][j], R[2][j], L[j]])
        w(8 + 4 * b + 3, t + [0])
    vu.Lv = Lv
    if new:  # textured batches light from LIGHT (Polaris 2.2 PR 3): the same light as the old K2 term
        put_lights(vu, [(Lv, [96, 96, 96])])
    top = gen.SKIN_IN
    vu.top = top
    tint = [rng.choice([0, 70, 90]), rng.choice([0, 45]), 0]
    vu.wq(top, [tris, 0x22 if cull else 0, 0, 0])
    if new:
        d = gen.SKIN_DRAW
        for i in range(3):
            w(d + i, [0, 0, 0, 0])
        if not flat and split:
            w(top + 1, [0, 0, 0, 128]); w(top + 2, [0, 0, 0, 0])
            w(d, [tint[0] + 64, tint[1] + 64, tint[2] + 64, 0]); w(d + 1, [96, 96, 96, 0])
        elif not flat:
            w(top + 1, [tint[0] + 64, tint[1] + 64, tint[2] + 64, 128]); w(top + 2, [96, 96, 96, 0])
        elif split:
            w(top + 1, [0, 0, 0, 128]); w(top + 2, [0.5, 0.75, 0, 0]); w(d + 2, tint + [0])
        else:
            w(top + 1, tint + [128]); w(top + 2, [0.5, 0.75, 0, 0])
        w(top + 3, [255, 255, 255, 128])
        vu.wq(top + 4, gif_tag(3, 1, 0, 0, 0, 1) + [0xE, 0])
    else:
        w(top + 1, tint + [128]); w(top + 2, [0.5, 0.75, 0, 255]); w(top + 3, [128, 128, 128, 0])
        vu.wq(top + 4, gif_tag(3, 0, 0, 0, 0, 1) + [0xE, 0])
    for k in range(3):
        vu.wq(top + 5 + k, [0x1234 + k, 0, 0x06 + k, 0])
    n = tris * 3
    if new:
        prim = gif_tag(0, 0, 1, 0x0B if flat else 0x1B, 0, 3) + [0x412, 0]
        vu.wq(top + 8, [0, 0, 0, 0] if split else prim)
        vu.wq(gen.SKIN_DRAW + 3, gif_tag(0, 0, 1, 0x1B, 0, 3) + [0x412, 0])
        vu.wq(gen.SKIN_DRAW + 4, gif_tag(0, 0, 1, 0x0B, 0, 3) + [0x412, 0])
    else:
        vu.wq(top + 8, gif_tag(n, 1, 1, 0x1B, 0, 4) + [0xF412, 0])
    s16 = lambda v: max(-32768, min(32767, int(round(v * 4096)))) & 0xFFFFFFFF
    nv = min(gen.SKIN_VERTS, max(3, (n + 1) // 2))
    if corners is None:  # three different vertices a triangle (meshes have no degenerate ones: souls.triangles)
        corners = [c for _ in range(tris) for c in rng.sample(range(nv), 3)]
    nv = max(corners) + 1
    assert nv <= gen.SKIN_VERTS and (not indexed or tris <= gen.SKIN_TRIS)  # (SKIN_VERTS: a multiple of 3)
    vu.corners = corners
    vu.corner = [top + gen.SKIN_VB + 4 * c if indexed else top + 9 + 4 * i for i, c in enumerate(corners)]
    if indexed:
        for t in range(tris):
            vu.wq(top + 9 + t, [4 * c for c in corners[3 * t:3 * t + 3]] + [0])
    pool = []
    for i in range(nv):
        ba, bb = rng.randrange(bones), rng.randrange(bones)
        q = [[s16(rng.uniform(-1, 1)) for _ in range(3)] + [4 * ba],
             [s16(rng.uniform(-1, 1)) for _ in range(3)] + [4 * bb]]
        nm = [rng.uniform(-1, 1) for _ in range(3)]
        nn = math.sqrt(sum(x * x for x in nm)); nm = [x / nn for x in nm]
        wa = rng.choice([1.0, 1.0, rng.random()])
        q.append([s16(x) for x in nm] + [s16(wa)])
        if flat:
            q.append([rng.randrange(256), rng.randrange(256), rng.randrange(256), 0x80])
        else:
            q.append([U(rng.random()), U(rng.random()), 0, 0])
        pool.append(q)
    if indexed:  # vu1_skin_packet: the vertices padded to a multiple of 3 with the last one, ITOP = their count / 3
        pool += [pool[-1]] * (-nv % 3)
        vu.itop = len(pool) // 3
    for i, c in enumerate(corners if not indexed else range(len(pool))):
        a = top + 9 + 4 * i if not indexed else top + gen.SKIN_VB + 4 * c
        for k in range(4):
            vu.wq(a + k, list(pool[c][k]))


def run(path, entry, new, tris, seed, flat, cull, zrange, split=False, indexed=None, corners=None):
    vu = VU1(open(path).read())
    rng = random.Random(seed)
    setup(vu, new, tris, rng, flat, cull, zrange=zrange, split=split, indexed=indexed, corners=corners)
    cyc = vu.run(entry)
    return vertices(vu.kicks), cyc, vu


def compare(seeds=20, tris=24):
    bad = tot = adc_mis = split_mis = 0
    worst = 0
    cyc_o = cyc_n = 0
    for seed in range(seeds):
        flat, cull = seed % 2, (seed // 2) % 2
        zr = (0.1, 12) if seed % 3 else (2, 30)
        vo, co, _ = run(REF + 'vu1skin.vsm', 'VU1Skin_Flat' if flat else 'VU1Skin_Tex', 0, tris, seed, flat, cull, zr)
        vn, cn, _ = run(SRC + 'vu1skin2.vsm', 'VU1Skin2_Flat' if flat else 'VU1Skin2_Tex', 1, tris, seed, flat, cull, zr)
        cyc_o += co; cyc_n += cn
        # Polaris 2.2: a static header + the per-draw block draws exactly what the whole header drew
        _, _, vs = run(SRC + 'vu1skin2.vsm', 'VU1Skin2_Flat' if flat else 'VU1Skin2_Tex', 1, tris, seed, flat, cull, zr, True)
        _, _, vw = run(SRC + 'vu1skin2.vsm', 'VU1Skin2_Flat' if flat else 'VU1Skin2_Tex', 1, tris, seed, flat, cull, zr)
        if vs.kicks != vw.kicks:
            split_mis += 1
            print('seed %d: static header + per-draw block kicks differ from the whole header' % seed)
        assert len(vo) == len(vn) == tris * 3, (len(vo), len(vn))
        for i, (a, b) in enumerate(zip(vo, vn)):
            tot += 1
            if i % 3 == 2 and a['adc'] != b['adc']:
                adc_mis += 1
            tri_drawn = not a['adc'] if i % 3 == 2 else True
            d = max(abs(a['x'] - b['x']), abs(a['y'] - b['y']), abs(a['z'] - b['z']) >> 4, abs(a['f'] - b['f']),
                    max(abs(p - q) for p, q in zip(a['rgba'], b['rgba'])))
            if not flat:
                d = max(d, max(abs(p - q) * 1000 for p, q in zip(a['stq'], b['stq'])))
            if d > 2:
                bad += 1
                if bad <= 5:
                    print('seed %d v %d: old %s\n            new %s' % (seed, i, a, b))
    print('vertices %d, differing (>2 units) %d, triangle ADC mismatches %d, split-header mismatches %d; '
          'cycles old %d new %d (%.2fx)' % (tot, bad, adc_mis, split_mis, cyc_o, cyc_n, cyc_o / cyc_n))
    return bad + adc_mis + split_mis

def lights_check(seeds=8, tris=24):
    """Polaris 2.2 PR 3: textured colour = min(K1 + sum_k colour_k max(n . L_k, 0), clamp) for three lights (the sun and
    two point lights) on the view-space normal (bone A rotation), against a Python reference"""
    from vuemu import F
    s16 = lambda u: (u - (1 << 32) if u & 0x80000000 else u) / 4096.0
    bad = n = 0
    for seed in range(seeds):
        rng = random.Random(100 + seed)
        vu = VU1(open(SRC + 'vu1skin2.vsm').read())
        setup(vu, 1, tris, rng, 0, 0, zrange=(2, 12))
        lights = [(unit([rng.uniform(-1, 1) for _ in range(3)]), [rng.uniform(0, 120) for _ in range(3)]) for _ in range(3)]
        put_lights(vu, lights)
        top = gen.SKIN_IN
        k1 = [F(x) for x in vu.mem[top + 1]]
        mem = [list(q) for q in vu.mem]
        vu.run('VU1Skin2_Tex')
        got = vertices(vu.kicks)
        for i, g in enumerate(got):
            a = vu.corner[i]
            pa, nm = mem[a], mem[a + 2]
            A = [[F(x) for x in mem[8 + pa[3] + k]] for k in range(3)]
            nv = [sum(A[k][j] * s16(nm[k]) for k in range(3)) for j in range(3)]
            ref = [min(k1[c] + sum(col[c] * max(0.0, sum(L[j] * nv[j] for j in range(3))) for L, col in lights), 255)
                   for c in range(3)]
            n += 1
            if max(abs(int(r) - x) for r, x in zip(ref, g['rgba'][:3])) > 2 or g['rgba'][3] != 128:
                bad += 1
                if bad <= 3:
                    print('lights seed %d v %d: got %s ref %s' % (seed, i, g['rgba'], [int(r) for r in ref]))
    print('three lights: %d of %d vertices off by > 2' % (bad, n))
    return bad


def full_batch(seeds=4):
    """A full indexed batch (SKIN_TRIS triangles over SKIN_VERTS vertices; the reference program cannot hold it) draws
    exactly what its triangles draw in batches of 24 over the same vertices"""
    bad = 0
    for seed in range(seeds):
        flat, cull = seed % 2, (seed // 2) % 2
        entry = 'VU1Skin2_Flat' if flat else 'VU1Skin2_Tex'
        n = 3 * gen.SKIN_TRIS
        rng = random.Random(500 + seed)
        corners = list(range(gen.SKIN_VERTS)) + [rng.randrange(gen.SKIN_VERTS) for _ in range(n - gen.SKIN_VERTS)]
        rng.shuffle(corners)
        whole, _, _ = run(SRC + 'vu1skin2.vsm', entry, 1, gen.SKIN_TRIS, seed, flat, cull, (0.1, 12), corners=corners)
        parts = []
        P = 24 - (24 - gen.SKIN_TRIS) % 3  # parts of P triangles: the same light (setup: tris % 3)
        for t0 in range(0, gen.SKIN_TRIS, P - 1):
            k = min(P - 1, gen.SKIN_TRIS - t0)
            # the same vertices (the pool depends only on the seed and the pool size): pad the part to P triangles
            # on the last vertex (pins the pool size), then keep only this part's triangles' kicks
            pad = corners[3 * t0:3 * (t0 + k)] + [gen.SKIN_VERTS - 1] * (3 * (P - k))
            got, _, _ = run(SRC + 'vu1skin2.vsm', entry, 1, P, seed, flat, cull, (0.1, 12), corners=pad)
            parts += got[:3 * k]
        if whole != parts:
            bad += 1
            print('full batch seed %d: %d of %d vertices differ from the batches of 24' %
                  (seed, sum(a != b for a, b in zip(whole, parts)) + abs(len(whole) - len(parts)), len(whole)))
    print('full indexed batches (%d triangles, %d vertices): %d of %d differ' % (gen.SKIN_TRIS, gen.SKIN_VERTS, bad, seeds))
    return bad


if __name__ == '__main__':
    sys.exit(1 if compare(int(sys.argv[1]) if len(sys.argv) > 1 else 12) + lights_check() + full_batch() else 0)
