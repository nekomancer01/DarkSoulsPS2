"""256 colours for pictures with fine dark or faint tones (the menu parchments, the dropped items' glow): octree.quantize,
then its colours moved to where the picture has them (k-means). The octree's cubes are 16 levels wide, and dark tones,
all in one or two of them, came out as flat patches.

    quantize(img, rounds=6) -> PIL "P" image with an RGBA palette, as octree.quantize's
"""
import numpy as np

import octree


def _seen(c):
    """what shows of colours c (n, 4): colour x alpha on a scale where a dark step counts as much as it looks (square
    root), and alpha"""
    return np.concatenate([np.sqrt(c[:, :3] * c[:, 3:] / 255) * 16, c[:, 3:] / 2], 1)


def quantize(img, rounds=6):
    from PIL import Image
    a = np.asarray(img).astype(np.int64)
    a[a[..., 3] == 0] = 0
    pal = np.array((list(octree.quantize(img, 256).getpalette("RGBA")) + [0] * 1024)[:1024], np.float64).reshape(256, 4)
    pal[0] = 0
    px = a.reshape(-1, 4)
    uk, inv, n = np.unique(px[:, 0] << 24 | px[:, 1] << 16 | px[:, 2] << 8 | px[:, 3], return_inverse=True, return_counts=True)
    u = np.stack([uk >> 24, uk >> 16 & 255, uk >> 8 & 255, uk & 255], 1).astype(np.float64)
    su, d = _seen(u), np.empty(len(u), np.int64)
    for k in range(rounds + 1):
        sp = _seen(pal)
        for i in range(0, len(u), 8192):
            d[i:i + 8192] = ((su[i:i + 8192, None] - sp[None]) ** 2).sum(2).argmin(1)
        if k == rounds:
            break
        w, aw = np.bincount(d, n, 256), np.bincount(d, n * u[:, 3], 256)
        for c in range(3):
            s = np.bincount(d, n * u[:, 3] * u[:, c], 256)
            pal[:, c] = np.where(aw > 0, s / np.maximum(aw, 1), pal[:, c])
        pal[:, 3] = np.where(w > 0, aw / np.maximum(w, 1), pal[:, 3])
        pal = np.floor(pal + 0.5)
    q = Image.fromarray(d[inv.reshape(-1)].reshape(a.shape[:2]).astype(np.uint8), "P")
    q.putpalette(pal.astype(np.uint8).tobytes(), "RGBA")
    return q
