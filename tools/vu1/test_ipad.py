"""MAP_IPAD (tools/mapchunks.py): an indexed chunk stores only its distinct vertices; the header's vertex count stays
padded to a multiple of 3, so vu1mapi's last three-vertex pass (and vu1clip's indexed entry) also reads the lanes past
them, which now hold whatever the buffer had (the exporter used to fill them with copies of the last vertex). No
triangle names those lanes, so the kicked GIF packets must not depend on them: each batch is run with the lanes as
copies and again with random words there (any bit pattern: huge, denormal and NaN floats, big integers), and the
kicks must be identical."""
import random, struct, sys
from vuemu import VU1, U
import gen
import test_clip as tc
from test_mapi import index

SRC = tc.SRC


def junk(rng):
    k = rng.randrange(4)
    if k == 0:
        return rng.getrandbits(32)
    if k == 1:  # NaN / infinity patterns
        return 0x7F800000 | rng.getrandbits(23) | rng.getrandbits(1) << 31
    if k == 2:  # denormals
        return rng.getrandbits(23) | rng.getrandbits(1) << 31
    return struct.unpack('<I', struct.pack('<f', rng.uniform(-1e30, 1e30)))[0]


def run(prog, entry, args, cull, edge, idx, real, rng=None):
    vu = VU1(open(SRC + prog).read())
    tc.setup(vu, 'clip', args, cull)
    for k in range(4):
        q = vu.mem[k]; q[3] = q[2]
    top = gen.MAP_IN
    if edge:
        vu.mem[top][3] = U(-0.004) | 1
    verts, tris = idx
    H = gen.MAPI_HDR
    start = H + 3 * len(verts)
    vu.wq(top + 7, [len(verts) // 3, start, 0, 0])
    for i, (q, st, col) in enumerate(verts):
        a = top + H + 3 * i
        if i >= real and rng:  # a lane MAP_IPAD no longer writes: stale words
            for j in range(3):
                vu.wq(a + j, [junk(rng) for _ in range(4)])
            continue
        vu.wq(a, [x & 0xFFFFFFFF for x in q] + [0])
        vu.wq(a + 1, st + [0, 0])
        vu.wq(a + 2, col)
    for t, (a, b, c) in enumerate(tris):
        vu.wq(top + start + t, [a, b, c, 0])
    vu.run(entry)
    return vu.kicks


def main(seeds=24):
    bad = lanes = 0
    for seed in range(seeds):
        rng = random.Random(700 + seed)
        clip = seed % 3 == 2
        tris = gen.CLIP_TRIS if clip else gen.CHUNK_TRIS
        args = tc.make(rng, tris, 0.5 if clip else 0.3)
        org, step, K, vs = args
        vs = list(vs)
        for t in range(1, tris):
            for k in range(rng.randrange(1, 3)):
                vs[3 * t + k] = vs[rng.randrange(3 * t)]
        args = (org, step, K, vs)
        idx = index(vs, rng)
        real = len({(tuple(q), tuple(s), tuple(c)) for q, s, c in idx[0]})
        if real == len(idx[0]):  # nothing padded: make the count one short of a multiple of 3
            continue
        lanes += len(idx[0]) - real
        prog, entry = ('vu1clip.vsm', 'VU1Clip_Idx') if clip else ('vu1mapi.vsm', 'VU1MapI_CodeStart')
        cull, edge = seed % 2, (not clip) and seed % 4 == 1
        k0 = run(prog, entry, args, cull, edge, idx, real)
        for rep in range(3):
            k1 = run(prog, entry, args, cull, edge, idx, real, random.Random(seed * 10 + rep))
            if k0 != k1:
                bad += 1
                print('seed %d (%s) rep %d: kicks differ with stale padding lanes' % (seed, entry, rep))
                break
    print('MAP_IPAD: %d batches x 3 stale fills, %d padding lanes, bad %d' % (seeds, lanes, bad))
    return bad + main_spec(seeds // 2)


def main_spec(seeds):
    """vu1mapspec.vsm's indexed entry: the positions of the padding lanes are stale too (the normal / F0 stream is
    tools/mapspec.py's own, written for the padded count)"""
    import test_mapspec as ts
    from test_mapi import index as idx_of
    bad = 0
    for seed in range(seeds):
        rng = random.Random(900 + seed)
        args = tc.make(rng, gen.CHUNK_TRIS, 0.3)
        org, step, K, vs = args
        vs = list(vs)
        for t in range(1, gen.CHUNK_TRIS):
            for k in range(rng.randrange(1, 3)):
                vs[3 * t + k] = vs[rng.randrange(3 * t)]
        args = (org, step, K, vs)
        hd = ts.spec_header(rng)
        key = {}
        for q, st, col in vs:
            k = (tuple(q), tuple(st), tuple(col))
            if k not in key:
                n = ts.norm([rng.uniform(-1, 1) for _ in range(3)])
                key[k] = ([int(round(127 * x)) for x in n], rng.randrange(128))
        nrm = [key[(tuple(q), tuple(st), tuple(col))] for q, st, col in vs]
        verts, tris_i = idx_of(vs, rng)
        real = len({(tuple(q), tuple(s), tuple(c)) for q, s, c in verts})
        vn = [key[(tuple(q), tuple(st), tuple(col))] for q, st, col in verts]
        cull = seed % 2
        outs = []
        for rep in range(4):
            vu = VU1(open(SRC + 'vu1mapspec.vsm').read())
            ts.setup(vu, args, cull, hd, nrm, (verts, tris_i, vn))
            if rep:
                r2 = random.Random(seed * 10 + rep)
                for i in range(real, len(verts)):
                    vu.wq(gen.MAP_IN + gen.MAPI_HDR + 3 * i, [junk(r2) for _ in range(4)])
            vu.run('VU1MapSpec_Idx')
            outs.append(vu.kicks)
        if any(o != outs[0] for o in outs[1:]):
            bad += 1
            print('spec seed %d: kicks differ with stale position lanes' % seed)
    print('MAP_IPAD spec: %d batches x 3 stale fills, bad %d' % (seeds, bad))
    return bad


if __name__ == '__main__':
    sys.exit(1 if main(int(sys.argv[1]) if len(sys.argv) > 1 else 24) else 0)
