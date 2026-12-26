#!/usr/bin/env python3
"""VR clip track data (tools/anim_vr.py _chord, model.c vr_sample) without game data (tools/ci/offline.sh):

  1 _chord / _unchord round trip the key ints exactly: one key, a block end on the last key, partial last blocks,
    more than 8 blocks (the u24 group offsets), 1 and 3 components, 3 .. 16 bits, smooth and random tracks, and
    residuals that wrap (keys at both ends of the range inside one block)
  2 a smooth track costs fewer bytes than the fixed-width layout it replaced (keys x comps x bits)
Exit code = number of failed checks."""
import os
import sys

import numpy as np

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import anim_vr  # noqa: E402

FAILS = []


def check(ok, what):
    print(("ok   " if ok else "FAIL ") + what)
    if not ok:
        FAILS.append(what)


rng = np.random.default_rng(7)
bad = []
for nk in (1, 2, 3, 8, 9, 17, 64, 65, 66, 73, 129, 600):
    for nc in (1, 3):
        for bits in (3, 7, 12, 16):
            n = (1 << bits) - 1
            t = np.linspace(0, 6, nk)[:, None] + np.arange(nc)
            for name, k in (("smooth", np.round((np.sin(t) * 0.5 + 0.5) * n)),
                            ("random", rng.integers(0, n + 1, (nk, nc))),
                            ("wrap", np.where(np.arange(nk)[:, None] % 3 == 1, n, 0) + 0 * t)):
                k = k.astype(int)
                out = anim_vr._unchord(anim_vr._chord(k, bits), nk, nc, bits)
                if out.shape != k.shape or (out != k).any():
                    bad.append(f"{name} keys {nk} comps {nc} bits {bits}")
check(not bad, "chord round trip" + (": " + ", ".join(bad[:5]) if bad else ""))

k = np.round((np.sin(np.linspace(0, 3, 150))[:, None] * 0.5 + 0.5) * 1023).astype(int).repeat(3, 1)
size, fixed = len(anim_vr._chord(k, 10)), (150 * 3 * 10 + 7) // 8
check(size < fixed * 0.8, f"smooth track: {size} B chorded vs {fixed} B fixed width")
sys.exit(len(FAILS))
