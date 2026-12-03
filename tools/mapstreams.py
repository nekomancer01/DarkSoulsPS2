"""Decoder of one map chunk's vertex streams (map.bin / cells.bin / hzn.bin / far.bin chunk records), shared by the
offline viewers so a stream format change cannot leave one of them misreading.

The format of each stream is the low nibble of the top byte of the VIF code word in front of it (the u32 at stream
offset - 4), as the EE reads it (vu1.h chunk_fmt); the writer is mapchunks.chunk_streams:
  0x9 V3-16 s16 x3 (positions)   0xA V3-8 s8 x3 (positions; unsigned u8 x3 when the code's USN bit 14 is set: triangles)
  0x5 V2-16 u16 x2 (st)          0xE V4-8 u8 x4 (colour, triangles)    0xF V4-5 u16 (colour: 5 bits r, g, b, alpha bit 15)
  0x6 V2-8 u8 x2 (st, MAP_ST8): unpacked in VIF offset mode, so st = (ROW + u8) << e. Its code region is two qwords
      {NOP, STMOD 1, STROW, ROW0}{ROW1, e, 0, UNPACK}: ROW0 / ROW1 at stream offset - 20 / - 16, e at - 12
      (mapchunks.st_narrow); decode_streams returns st in the record's units (1/4096 or 1/1024 of a repeat), as V2-16
  0xA with the mask bit (code 0x7A..., MAP_A24): colour u8 x3, the VIF fills alpha from ROW.w = 0x80
An indexed chunk (nv > 0 in the record's count word: tris | nv << 16) has nv distinct corners in the three streams and
its triangle stream behind the colours' padding and one more code qword. pano.bin chunks carry no code words: not for
this decoder.
MAP_FOLD (count word bit 31, LAY_FOLD; mapchunks.chunk_streams): no code qwords. pos has no code word (V3-16, or V3-8
with bit 30, LAY_P8); each other stream's code words end right before it, inside the previous stream's padding (an
extra qword only when they do not fit), so the triangle stream starts at the colours' end padded to 16, plus 16 when
fewer than two words were free there (MAP_TIGHT, bit 28: every stream 4-byte aligned, its code words straight after
the stream before it; the triangle stream 8 bytes after the colours' data). MAP_IPAD: the streams hold m <= nv
vertices (the colour UNPACK's count); the decoder repeats the last one up to nv, as the exporter's padding did.
"""
import struct

import numpy as np

# record: tex, flags, tris | nv << 16, pos, st, col offsets, box (6 f), origin (3 f), step (f)
REC_FMT = "<iII3I6f4f"

_POS, _ST, _COL, _TRI = {0x9: ("<i2", 3), 0xA: ("i1", 3)}, {0x5: ("<u2", 2), 0x6: ("u1", 2)}, \
    {0xE: ("u1", 4), 0xF: ("<u2", 1), 0xA: ("u1", 3)}, {0xA: ("u1", 3), 0xE: ("u1", 4)}
LAY_FOLD, LAY_P8, LAY_TIGHT = 1 << 31, 1 << 30, 1 << 28  # count word layout bits (mapchunks.LAY_*)


def st8_row(buf, so):
    """(ROW0, ROW1, e) of a V2-8 st stream at so (the STROW data in its code region)"""
    return struct.unpack_from("<3I", buf, so - 20)


def _code(buf, off):
    """the VIF code word of the stream starting at off, as its (format nibble, unsigned flag)"""
    c = struct.unpack_from("<I", buf, off - 4)[0]
    return c, c >> 24 & 0xF, bool(c & 0x4000)


def _pad16(k):
    return -(-k // 16) * 16


def _read(buf, off, table, n):
    """the stream at off as (array (n, items) of its format, bytes it takes, format nibble)"""
    code, f, _ = _code(buf, off)
    if f not in table:
        raise ValueError(f"unknown unpack 0x{code:x}")
    dt, k = table[f]
    return np.frombuffer(buf, dt, n * k, off).reshape(n, k), f, np.dtype(dt).itemsize * k


def decode_streams(buf, rec, st=True):
    """one chunk record (struct.unpack of REC_FMT) with stream offsets into buf -> (pos int (n,3), st int (n,2),
    col uint8 (n,4), idx int (ntri,3) or None). n = 3 * tris for a list chunk (corner order), nv vertices for an
    indexed one (index with idx). st False leaves the st stream unread (hzn.bin / far.bin point its offset at
    another stream) and returns zeros."""
    _ti, _fl, nw, po, so, co = rec[:6]
    t, nv, fold = nw & 0xFFFF, nw >> 16 & 0xFF, bool(nw & LAY_FOLD)
    n = nv or 3 * t
    m = (struct.unpack_from("<I", buf, co - 4)[0] >> 16 & 0xFF or 256) if fold else n  # MAP_IPAD: vertices stored
    if fold:
        dt = "i1" if nw & LAY_P8 else "<i2"
        pos = np.frombuffer(buf, dt, m * 3, po).reshape(m, 3).astype(np.int16)
    else:
        pos = _read(buf, po, _POS, m)[0].astype(np.int16)
    if st:
        sv, sf, _ = _read(buf, so, _ST, m)
        if sf == 0x6:  # V2-8 in offset mode: (ROW + u8) << e, the values a V2-16 stream would hold
            r0, r1, e = st8_row(buf, so)
            sv = ((sv.astype(np.int64) + np.array([r0, r1])) << e).astype(np.uint16)
    else:
        sv = np.zeros((m, 2), np.uint16)
    c, f, cb = _read(buf, co, _COL, m)
    if f == 0xF:  # V4-5: the VIF expands a channel c to c << 3, bit 15 to alpha 0x80
        v = c[:, 0]
        col = np.stack([(v & 31) << 3, (v >> 5 & 31) << 3, (v >> 10 & 31) << 3, np.where(v & 0x8000, 0x80, 0)], 1)
        col = col.astype(np.uint8)
    elif f == 0xA:  # MAP_A24: alpha from ROW.w
        col = np.concatenate([c, np.full((m, 1), 0x80, np.uint8)], 1)
    else:
        col = c
    idx = None
    if nv:
        if fold:
            if nw & LAY_TIGHT:  # MAP_TIGHT: STCYCL + UNPACK right after the colours' data (4-byte aligned)
                tri = co + -(-cb * m // 4) * 4 + 8
            else:
                free = (_pad16(cb * m) - -(-cb * m // 4) * 4) // 4
                tri = co + _pad16(cb * m) + (0 if free >= 2 else 16)
        else:
            tri = co + _pad16(cb * nv) + 16
        idx = _read(buf, tri, _TRI, t)[0][:, :3].astype(np.int32)
    if m < n:  # MAP_IPAD: the exporter's padding vertices were copies of the last
        rep = lambda a: np.concatenate([a, np.repeat(a[-1:], n - m, 0)])
        pos, sv, col = rep(pos), rep(sv), rep(col)
    return pos, sv, col, idx
