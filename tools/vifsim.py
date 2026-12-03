"""A minimal model of the VIF1 for map chunk packets (tools/mapchunks.chunk_streams): runs the VIF codes of a packet
and returns what lands in VU1 data memory, so the offline tests can check a stream form end to end (format, address,
the write cycle, sign / zero extension and the offset mode of MAP_ST8) without PCSX2.

Modelled (EE User's Manual, VIF chapter): NOP, STCYCL (CL / WL), STMOD (0 normal, 1 offset: each written field gets
ROW of that field added), STROW (4 data words), STMASK (1 data word: per write-cycle row 0-3 and field, 0 data, 1 ROW,
3 write protect; 2 COL is not modelled; applies to UNPACKs with the m bit, 0x10),
MARK, and UNPACK S / V2 / V3 / V4 of 32 / 16 / 8 bits and V4-5, with USN (zero extension) and FLG (address + TOPS).
A V2 / V3 unpack writes only its own fields; the rest of the qword keeps what was there (the hardware leaves them
undefined, and no map program reads them). Write cycle CL >= WL: element i goes to addr + (i // WL) * CL + i % WL.
Not modelled: difference mode (STMOD 2), MPG, DIRECT, interrupts, the double buffer (TOPS is a parameter).

    run(packet bytes, tops=0) -> Vif with .mem {qword: [x, y, z, w] u32}, .mode, .row, .cl, .wl"""
import struct


class Vif:
    def __init__(self, tops=0):
        self.mem, self.mode, self.row, self.cl, self.wl, self.mask, self.tops = {}, 0, [0, 0, 0, 0], 1, 1, 0, tops
        self.unpacks = []  # (format byte, address, count, mode) of each UNPACK, in order


def _elements(data, vn, vl, n, usn):
    """n elements of the stream -> lists of field values (32-bit, as the VIF expands them)"""
    if vl == 3:  # V4-5 (only with vn = 3): 5 bits r, g, b << 3, alpha bit 15 -> 0x80
        out = []
        for (v,) in struct.iter_unpack("<H", data[:2 * n]):
            out.append([(v & 31) << 3, (v >> 5 & 31) << 3, (v >> 10 & 31) << 3, 0x80 if v & 0x8000 else 0])
        return out
    k, size = vn + 1, (4, 2, 1)[vl]
    fmt = {4: "<i", 2: "<H" if usn else "<h", 1: "B" if usn else "b"}[size]
    vals = [struct.unpack_from(fmt, data, i * size)[0] for i in range(n * k)]
    return [[v & 0xFFFFFFFF for v in vals[i * k:(i + 1) * k]] for i in range(n)]


def run(packet, tops=0, vif=None):
    """runs the VIF codes in packet (bytes) -> the Vif state after it"""
    v = vif or Vif(tops)
    o, end = 0, len(packet)
    while o + 4 <= end:
        code = struct.unpack_from("<I", packet, o)[0]
        o += 4
        cmd, num, imm = code >> 24 & 0x7F, code >> 16 & 0xFF, code & 0xFFFF
        if cmd == 0x00 or cmd == 0x07 or cmd == 0x10 or cmd == 0x11 or cmd == 0x13:  # NOP, MARK, FLUSHE, FLUSH, FLUSHA
            continue
        if cmd == 0x01:
            v.cl, v.wl = imm & 0xFF, imm >> 8 & 0xFF
        elif cmd == 0x05:
            if imm & 3 not in (0, 1):
                raise ValueError(f"STMOD {imm & 3}: only normal and offset mode are modelled")
            v.mode = imm & 3
        elif cmd == 0x20:
            v.mask = struct.unpack_from("<I", packet, o)[0]
            o += 4
        elif cmd == 0x30:
            v.row = list(struct.unpack_from("<4I", packet, o))
            o += 16
        elif cmd & 0x60 == 0x60:
            vn, vl, n = cmd >> 2 & 3, cmd & 3, num or 256
            usn, flg, addr = bool(imm & 0x4000), bool(imm & 0x8000), imm & 0x3FF
            if flg:
                addr += v.tops
            if vl == 3 and vn != 3:
                raise ValueError(f"unpack 0x{cmd:x}: 5-bit only as V4-5")
            nbytes = n * (2 if vl == 3 else (vn + 1) * (4, 2, 1)[vl])
            data = packet[o:o + nbytes]
            if len(data) < nbytes:
                raise ValueError(f"unpack 0x{cmd:x} n {n} at {o}: packet ends")
            o += -(-nbytes // 4) * 4  # the data is padded to a word
            v.unpacks.append((cmd, addr, n, v.mode))
            cl, wl = v.cl, v.wl
            if wl > cl:
                raise ValueError("filling write (WL > CL) is not modelled")
            for i, f in enumerate(_elements(data, vn, vl, n, usn)):
                q = addr + (i // wl) * cl + i % wl
                cur = v.mem.setdefault(q, [0, 0, 0, 0])
                r = min(i % wl, 3)  # the mask row of this write cycle
                for j in range(4 if cmd & 0x10 else len(f)):
                    mk = (v.mask >> (8 * r + 2 * j)) & 3 if cmd & 0x10 else 0
                    if mk == 3:  # write protected
                        continue
                    if mk == 1:  # ROW (a V3 unpack's w included: the MAP_A24 colour)
                        cur[j] = v.row[j]
                        continue
                    if mk == 2:
                        raise ValueError("COL masks are not modelled")
                    if j >= len(f):  # a field the format does not have, unmasked: left as it was
                        continue
                    x = f[j]
                    cur[j] = (x + v.row[j]) & 0xFFFFFFFF if v.mode == 1 else x
        else:
            raise ValueError(f"VIF command 0x{cmd:02x} at byte {o - 4}: not in a map chunk packet")
    return v
