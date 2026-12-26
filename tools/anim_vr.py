"""VR anim encoder: one clip -> bytes, every track inside an error budget measured in the model:

  per bone, rotation: static (one value) or keyed every s frames (+ the last frame) at b bits per component inside the
  track's own range; translation alike; twist bones as one angle about x against their sibling bone. Rotations are
  stored relative to the bone's bind pose (q = ref x q', w' >= 0 rebuilt), so w' stays near 1; keys are rebuilt and
  nlerped the short way. A bone held far from its bind (w' near 0: about 180 deg, where rebuilding w from quantised
  xyz is unstable) whose track misses its budget so is stored against its own reference rotation instead (kind 3). Tolerance per bone: eps / reach (reach: how far the bone's subtree extends in the bind pose,
  + LEVER_M if it holds a weapon / shield bone); each track is checked at the integer frames and at the half frames
  (DSR's spline between them); a track 30 fps keys cannot follow between two frames gets keys at every half frame.

Clip entry (src/model.c mdl_sample_clip; also a model.bin anim entry): u32 id, u32 frames | 1 << 30, u32 bytes, then
(bytes, padded to 4):
  head 12 B    u32 id, u16 frames, u8 fps (30), u8 pad, u16 tracks, u16 statics
  tracks 16 B  u8 bone, u8 kind | shift << 4, u8 step (0: every half frame), u8 bits, s16 lo[3], u16 span[3]
               kind 0 rotation xyz vs bind (/ 32767), 1 translation (/ (4096 >> shift) m: shift lets a root travel
               past +-8 m), 2 twist angle (/ 8192 rad: lo[0]; lo[1] the sibling bone, decoded before it), 3 rotation
               xyz (/ 32767) vs the bone's kind 3 static (its reference)
  statics 8 B  u8 bone, u8 kind | shift << 4, s16 v[3]  (rotation xyz vs bind, w rebuilt; translation / (4096 >> shift);
               kind 3: a reference rotation, absolute, smallest three: v = the other three components / 32767 in
               order, the high nibble the index of the dropped one, rebuilt >= 0)
  data         per track from a byte boundary, in blocks of CHORD (8) keys (nb = ceil((keys - 1) / 8); none for a
               one-key track): u24 offsets, one per group of 8 blocks after the first and a last one, the total
               (the bit position of the group's residuals / their end, from the residuals' start); then bits,
               LSB first: the keys at the block ends (keys 0, 8, 16, ..., keys - 1; x comps, at the track's bits),
               u5 widths (block x comp), the residuals (per block, per comp, its keys inside the block at its
               width, + 1 << (width - 1)): a key inside a block is (the chord between its end keys, rounded half
               away from zero, + the residual) & the track's mask
Bones / channels not listed hold the bind pose (the sampler starts from it). Reproducible: ranges are rounded with a
guard against values a few ulps off an integer: hosts whose libm rounds differently would otherwise pick other
ranges."""
import struct
import numpy as np

STEPS = [1, 2, 3, 4, 5, 6, 8, 10, 12, 16, 20, 24, 32]
BITS = list(range(3, 17))
SCALE = {0: 32767.0, 1: 4096.0, 2: 8192.0}
TWIST = [("LUpArmTwist", "L_UpperArm"), ("RUpArmTwist", "R_UpperArm"), ("L_ForeTwist", "L_Forearm"),
         ("R_ForeTwist", "R_Forearm"), ("LCalfTwist", "L_Calf"), ("RCalfTwist", "R_Calf")]
LEVER = ("R_Weapon", "L_Weapon", "L_Shield")
STATIC_K = 0.25
LEVER_M = 2.0  # the weapon / shield lever on the bones that hold one (long weapons reach ~2 m)
CHORD = 8  # keys per block of the track data (8: the residuals' bits barely grow, the lookup stays short)
GUARD = 1e-6  # (in quantisation units: a range a few ulps off an integer rounds the same on every host)


def qmul(a, b):
    ax, ay, az, aw = np.moveaxis(a, -1, 0)
    bx, by, bz, bw = np.moveaxis(b, -1, 0)
    return np.stack([aw * bx + ax * bw + ay * bz - az * by, aw * by - ax * bz + ay * bw + az * bx,
                     aw * bz + ax * by - ay * bx + az * bw, aw * bw - ax * bx - ay * by - az * bz], -1)


def qrot(q, v):
    u, w = q[..., :3], q[..., 3:]
    t = 2 * np.cross(u, v)
    return v + w * t + np.cross(u, t)


def qconj(q):
    return q * np.array([-1, -1, -1, 1.0])


def qnorm(q):
    return q / np.linalg.norm(q, axis=-1, keepdims=True)


def qangle(a, b):
    a, b = qnorm(a), qnorm(b)
    s = np.where(np.sum(a * b, -1, keepdims=True) < 0, -1.0, 1.0)
    return 4 * np.arctan2(np.linalg.norm(a - s * b, axis=-1), np.linalg.norm(a + s * b, axis=-1))


def qfrom3(x):
    w = np.sqrt(np.clip(1 - np.sum(x * x, -1, keepdims=True), 0, 1))
    return np.concatenate([x, w], -1)


class Skeleton:
    def __init__(self, names, parents, ref):
        """ref: [(t xyz, q xyzw, s)] (havok_anim.skeleton)"""
        self.names, self.parents = list(names), list(parents)
        self.B = len(names)
        self.ref_t = np.array([r[0] for r in ref], float)
        self.ref_q = qnorm(np.array([r[1] for r in ref], float))
        idx = {n: i for i, n in enumerate(self.names)}
        # (a twist decodes after its sibling: the sampler goes through the tracks in bone order)
        self.sib = {idx[a]: idx[b] for a, b in TWIST if a in idx and b in idx and idx[b] < idx[a]}
        wq, wt = [None] * self.B, [None] * self.B
        for b in range(self.B):
            p = self.parents[b]
            if p < 0:
                wq[b], wt[b] = self.ref_q[b], self.ref_t[b]
            else:
                wq[b], wt[b] = qmul(wq[p], self.ref_q[b]), wt[p] + qrot(wq[p], self.ref_t[b])
        desc = {b: {b} for b in range(self.B)}
        for b in reversed(range(self.B)):
            if self.parents[b] >= 0:
                desc[self.parents[b]] |= desc[b]
        lever = {idx[n] for n in LEVER if n in idx}
        self.reach = np.array([max(max(np.linalg.norm(wt[c] - wt[b]) for c in desc[b]) +
                                   (LEVER_M if desc[b] & lever else 0), 0.05) for b in range(self.B)])


def _keys(nf, s):
    k = list(range(0, nf, s))
    if k[-1] != nf - 1:
        k.append(nf - 1)
    return np.array(k)


def _at(kidx, fr):
    if len(kidx) == 1:
        return np.zeros(len(fr), int), np.zeros(len(fr))
    j = np.clip(np.searchsorted(kidx, fr, side="right") - 1, 0, len(kidx) - 2)
    return j, np.clip((fr - kidx[j]) / (kidx[j + 1] - kidx[j]), 0, 1)


def _lin(kv, kidx, fr):
    j, a = _at(kidx, fr)
    return kv[j] * (1 - a)[:, None] + kv[np.minimum(j + 1, len(kv) - 1)] * a[:, None]


def _rot(kv, kidx, fr, refq):
    """bind-relative xyz keys -> quaternions at float frames: keys rebuilt (w >= 0), nlerped along the shortest path,
    on the bind rotation"""
    k = qnorm(qfrom3(np.clip(kv, -1, 1)))
    j, a = _at(kidx, fr)
    q0, q1 = k[j], k[np.minimum(j + 1, len(k) - 1)]
    q1 = np.where(np.sum(q0 * q1, -1, keepdims=True) < 0, -q1, q1)
    r = qnorm(q0 * (1 - a)[:, None] + q1 * a[:, None])
    return qnorm(qmul(np.broadcast_to(refq, r.shape), r))


def _ref3(qs):
    """a kind 3 reference for rotations qs [n, 4]: their sign-aligned mean, smallest three -> (index of the dropped
    component, the three kept as s16, the reference as the sampler rebuilds it)"""
    a = qs * np.where(np.sum(qs * qs[:1], -1, keepdims=True) < 0, -1.0, 1.0)
    m = qnorm(a.mean(0))
    i = int(np.argmax(np.abs(m)))
    m = -m if m[i] < 0 else m
    keep = [c for c in range(4) if c != i]
    v = np.round(m[keep] * 32767).astype(int)
    r = np.zeros(4)
    r[keep] = v / 32767.0
    r[i] = np.sqrt(max(0.0, 1 - float(np.sum(r * r))))
    return i, v, qnorm(r)


def _twist(kv, kidx, fr, sib):
    h = _lin(kv, kidx, fr)[:, 0] / 2
    return qnorm(qmul(sib, np.stack([np.sin(h), 0 * h, 0 * h, np.cos(h)], 1)))


def _shift(v):
    """a translation's scale shift: 4096 >> shift units a metre, the smallest that keeps |v| inside s16"""
    m = float(np.abs(v).max()) if v.size else 0.0
    s = 0
    while m * (4096 >> s) > 32767 * 0.999 and s < 12:
        s += 1
    return s


def _range(v, sc):
    lo = np.clip(np.floor(v.min(0) * sc + GUARD).astype(int), -32768, 32767)
    span = np.clip(np.ceil(v.max(0) * sc - GUARD).astype(int) - lo, 0, 65535)
    return lo, span


def _qkeys(v, lo, span, bits, sc):
    n = (1 << bits) - 1
    k = np.clip(np.round((v - lo / sc) / (np.maximum(span, 1) / sc) * n), 0, n).astype(int)
    k = np.where(span == 0, 0, k)
    return k, lo / sc + k / n * (span / sc)


def _track(x, sc, nf, errf, tol, xh=None):
    """x [nf, c] key-space values (xh: at the half frames, or None); errf(keyvals, kidx) -> errors at every checked
    time; the cheapest (step, bits) inside tol; when even every frame cannot be (30 fps keys cannot follow the spline
    between two frames): keys at every half frame (step 0) when xh is given, else every frame at the fewest bits that
    keep the unquantised floor (+ 10 % of tol). Returns (step, bits, lo, span, key ints, key values, key times, met)"""
    lo, span = _range(np.concatenate([x, xh]) if xh is not None and len(xh) else x, sc)
    best = None
    for s in reversed(STEPS):
        if s >= nf and s != 1:
            continue
        k = _keys(nf, s)
        if (errf(x[k], k) > tol * 0.8).any():
            continue
        for b in BITS:
            nb = (len(k) * x.shape[1] * b + 7) // 8
            if best and nb >= best[0]:
                break
            ki, kv = _qkeys(x[k], lo, span, b, sc)
            if (errf(kv, k) <= tol).all():
                best = (nb, s, b, ki, kv, k, True)
                break
    if best is None and xh is not None and len(xh):
        k = np.arange(2 * nf - 1) / 2.0
        xx = np.empty((2 * nf - 1, x.shape[1]))
        xx[0::2], xx[1::2] = x, xh
        met = False
        for b in BITS:
            ki, kv = _qkeys(xx, lo, span, b, sc)
            if (errf(kv, k) <= tol).all():
                met = True
                break
        best = (0, 0, b, ki, kv, k, met)
    if best is None:
        k = _keys(nf, 1)
        target = np.maximum(tol, errf(x[k], k) + 0.1 * tol)
        met = False
        for b in BITS:
            ki, kv = _qkeys(x[k], lo, span, b, sc)
            if (errf(kv, k) <= target).all():
                met = True
                break
        best = (0, 1, b, ki, kv, k, met)
    _, s, b, ki, kv, k, met = best
    return s, b, lo, span, ki, kv, k, met


def _pack(fields):
    """[(value, bits)] -> bytes, LSB first"""
    acc, n, out = 0, 0, bytearray()
    for v, bits in fields:
        acc |= int(v) << n
        n += bits
        while n >= 8:
            out.append(acc & 255)
            acc >>= 8
            n -= 8
    if n:
        out.append(acc & 255)
    return bytes(out)


def _pred(k0, k1, i, n):
    """key i of a block of n between its end keys k0, k1: the chord, rounded half away from zero (model.c vr_pred)"""
    d = (k1 - k0) * i
    return k0 + ((2 * d + n) // (2 * n) if d >= 0 else -((-2 * d + n) // (2 * n)))


def _chord(ki, bits):
    """a track's key ints [keys, comps] -> its data (layout: the module docstring): blocks of CHORD keys, the keys at
    the block ends at the track's bits, the keys inside each block as the residual from the chord between them, at
    the fewest bits that block needs per component"""
    ki = np.asarray(ki).reshape(len(ki), -1)
    nk, nc = ki.shape
    nb = (nk - 1 + CHORD - 1) // CHORD
    ends = [min(b * CHORD, nk - 1) for b in range(nb + 1)]
    mask, half = (1 << bits) - 1, 1 << (bits - 1)
    head = [(ki[a, c], bits) for a in ends for c in range(nc)]
    widths, res, offs, at = [], [], [], 0
    for b in range(nb):
        if b and b % 8 == 0:
            offs.append(at)
        a0, a1 = ends[b], ends[b + 1]
        for c in range(nc):
            k0, k1 = int(ki[a0, c]), int(ki[a1, c])
            r = [((int(ki[j, c]) - _pred(k0, k1, j - a0, a1 - a0) + half) & mask) - half for j in range(a0 + 1, a1)]
            lo, hi, w = min(r, default=0), max(r, default=0), 0
            while lo < -(1 << w >> 1) or hi > (1 << w >> 1) - (w > 0):  # (w: [-2^(w-1), 2^(w-1) - 1]; 0: all 0)
                w += 1
            widths.append((w, 5))
            res += [(v + (1 << (w - 1)), w) for v in r] if w else []
            at += (a1 - a0 - 1) * w
    if nb:
        offs.append(at)
    return b"".join(struct.pack("<I", o)[:3] for o in offs) + _pack(head + widths + res)


def _unchord(data, nk, nc, bits):
    """_chord's inverse, as model.c's vr_sample reads it -> key ints [keys, comps] (the tests' reference)"""
    nb = (nk - 1 + CHORD - 1) // CHORD
    ng = (nb + 7) // 8
    bs = int.from_bytes(data[3 * ng:], "little")

    def rd(pos, n):
        return (bs >> pos) & ((1 << n) - 1)

    na, mask = nb + 1, (1 << bits) - 1
    ends = [min(b * CHORD, nk - 1) for b in range(na)]
    wbase = na * nc * bits
    pos = wbase + nb * nc * 5
    out = np.zeros((nk, nc), int)
    for a in range(na):
        for c in range(nc):
            out[ends[a], c] = rd((a * nc + c) * bits, bits)
    for b in range(nb):
        a0, a1 = ends[b], ends[b + 1]
        for c in range(nc):
            w = rd(wbase + (b * nc + c) * 5, 5)
            for j in range(a0 + 1, a1):
                r = rd(pos, w) - (1 << (w - 1)) if w else 0
                pos += w
                out[j, c] = (_pred(int(out[a0, c]), int(out[a1, c]), j - a0, a1 - a0) + r) & mask
    return out


def _twist_fits(q, qh, dq, sk, b, nf, FA, tq, tol):
    """twist bone b as one angle about x on its sibling's decoded rotation: 1 when that track meets its budget (the
    track in _twist_fits.last), 0 when the bone also turns about other axes (then it is a rotation track)"""
    sib = dq[:, sk.sib[b]]
    r = qmul(qconj(sib[:nf]), q[:, b])
    r[r[:, 3] < 0] *= -1
    phi = (2 * np.arctan2(r[:, 0], r[:, 3]))[:, None]
    phih = None
    if qh is not None:
        rh = qmul(qconj(sib[nf:]), qh[:, b])
        rh[rh[:, 3] < 0] *= -1
        phih = (2 * np.arctan2(rh[:, 0], rh[:, 3]))[:, None]
    _twist_fits.last = _track(phi, SCALE[2], nf, lambda kv, k: qangle(_twist(kv, k, FA, sib), tq), tol, phih)
    return _twist_fits.last[-1]


def encode(aid, baked, sk, eps_mm=2.5, half=None, report=None):
    """baked: [frames][bones] (q xyzw, t xyz); half: the same at the half frames (the spline between frames; checked
    too when given) -> clip entry bytes. report: a list that gets (bone, kind) of every track that could not meet its
    budget (its 16-bit best is stored)"""
    q = np.array([[p[b][0] for b in range(sk.B)] for p in baked], float)
    t = np.array([[p[b][1] for b in range(sk.B)] for p in baked], float)
    nf = len(q)
    eps = eps_mm / 1000
    q = qnorm(q)
    q[q[:, :, 3] < 0] *= -1
    FA = np.arange(nf, dtype=float)
    TQ, TT = q, t
    qh = th = None
    if half and nf > 1:
        qh = qnorm(np.array([[p[b][0] for b in range(sk.B)] for p in half], float))
        th = np.array([[p[b][1] for b in range(sk.B)] for p in half], float)
        FA = np.concatenate([FA, np.arange(nf - 1) + 0.5])
        TQ, TT = np.concatenate([q, qh]), np.concatenate([t, th])
    dq = np.tile(sk.ref_q, (len(FA), 1, 1))
    tracks, statics, data = [], [], []
    for b in range(sk.B):
        tol = eps / sk.reach[b]
        qb, tq = q[:, b], TQ[:, b]
        if qangle(tq, qb[:1]).max() <= tol * STATIC_K:
            if qangle(qb[:1], sk.ref_q[b:b + 1])[0] > tol * STATIC_K:
                rel = qmul(qconj(sk.ref_q[b]), qb[0])
                rel = -rel if rel[3] < 0 else rel
                v = np.round(rel[:3] * 32767).astype(int)
                statics.append(struct.pack("<BB3h", b, 0, *v))
                dq[:, b] = _rot(np.array([v / 32767.0]), np.array([0]), FA, sk.ref_q[b])
        elif b in sk.sib and _twist_fits(q, qh, dq, sk, b, nf, FA, tq, tol):
            sib = dq[:, sk.sib[b]]
            s, bits, lo, span, ki, kv, k, met = _twist_fits.last
            tracks.append(struct.pack("<4B3h3H", b, 2, s, bits, lo[0], sk.sib[b], 0, span[0], 0, 0))
            data.append(_chord(ki, bits))
            dq[:, b] = _twist(kv, k, FA, sib)
        else:  # (a twist bone whose motion is not a pure twist about x on its sibling: a rotation track)
            rel = qmul(np.broadcast_to(qconj(sk.ref_q[b]), qb.shape), qb)
            rel[rel[:, 3] < 0] *= -1
            relh = None
            if qh is not None:
                relh = qmul(np.broadcast_to(qconj(sk.ref_q[b]), qh[:, b].shape), qh[:, b])
                relh[relh[:, 3] < 0] *= -1
                relh = relh[:, :3]
            s, bits, lo, span, ki, kv, k, met = _track(
                rel[:, :3], SCALE[0], nf, lambda kv, k: qangle(_rot(kv, k, FA, sk.ref_q[b]), tq), tol, relh)
            kind, base, ref3 = 0, sk.ref_q[b], None
            if not met:  # (far from the bind: against the track's own mean rotation, kind 3, when that fits better)
                i3, v3, r3 = _ref3(np.concatenate([qb, qh[:, b]]) if qh is not None else qb)
                rel3 = qmul(np.broadcast_to(qconj(r3), qb.shape), qb)
                rel3[rel3[:, 3] < 0] *= -1
                relh3 = None
                if qh is not None:
                    relh3 = qmul(np.broadcast_to(qconj(r3), qh[:, b].shape), qh[:, b])
                    relh3[relh3[:, 3] < 0] *= -1
                    relh3 = relh3[:, :3]
                c3 = _track(rel3[:, :3], SCALE[0], nf, lambda kv, k: qangle(_rot(kv, k, FA, r3), tq), tol, relh3)
                e0 = qangle(_rot(kv, k, FA, sk.ref_q[b]), tq).max()
                e3 = qangle(_rot(c3[5], c3[6], FA, r3), tq).max()
                if c3[-1] or e3 < e0:
                    s, bits, lo, span, ki, kv, k, met = c3
                    kind, base, ref3 = 3, r3, (i3, v3)
            if ref3:
                statics.append(struct.pack("<BB3h", b, 3 | ref3[0] << 4, *ref3[1]))
            tracks.append(struct.pack("<4B3h3H", b, kind, s, bits, *lo, *span))
            data.append(_chord(ki, bits))
            dq[:, b] = _rot(kv, k, FA, base)
            if not met and report is not None:
                report.append((b, 0))
        tb, tt, ttol = t[:, b], TT[:, b], eps / 2
        sh = _shift(np.concatenate([tb, th[:, b]]) if th is not None else tb)
        sc = 4096.0 / (1 << sh)
        if np.linalg.norm(tt - tb[:1], axis=1).max() <= ttol * STATIC_K:
            if np.linalg.norm(tb[0] - sk.ref_t[b]) > ttol * STATIC_K:
                v = np.clip(np.round(tb[0] * sc), -32768, 32767).astype(int)
                statics.append(struct.pack("<BB3h", b, 1 | sh << 4, *v))
        else:
            s, bits, lo, span, ki, kv, k, met = _track(
                tb, sc, nf, lambda kv, k: np.linalg.norm(_lin(kv, k, FA) - tt, axis=1), ttol,
                th[:, b] if th is not None else None)
            tracks.append(struct.pack("<4B3h3H", b, 1 | sh << 4, s, bits, *lo, *span))
            data.append(_chord(ki, bits))
            if not met and report is not None:
                report.append((b, 1))
    if len(tracks) > 65535 or len(statics) > 65535 or sk.B > 256 or nf > 65535:
        raise ValueError(f"anim {aid}: {len(tracks)} tracks / {len(statics)} statics / {sk.B} bones / {nf} frames")
    body = struct.pack("<IHBxHH", aid, nf, 30, len(tracks), len(statics)) + b"".join(tracks) + \
        b"".join(statics) + b"".join(data) + b"\0\0\0"  # (+3: the sampler reads 3 bytes at a key)
    body += b"\0" * (-len(body) % 4)
    return struct.pack("<III", aid, nf | 1 << 30, len(body)) + body
