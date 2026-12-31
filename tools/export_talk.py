"""What people say and sell, for src/talk.c: DSR's talk scripts (script/talk/mXX.talkesdbnd.dcx, an EzState per person)
with the lines, list texts and shop rows each one names.
Usage: export_talk.py <game dir> <items.bin> <out talk.bin>

talk.bin (chunk file 'TLKS', stored raw in menu.pak; a person's part is read when the player comes near):
  WHO  v1  per placement in a map (24 B): u32 talk id, i32 entity (-1 none), u32 map (progress_map_id), f32 pos[3]
  TDIR v1  per talk id, ascending (12 B): u32 talk id, u32 offset into BLOB (a multiple of 64), u32 size
  BLOB v1  the parts, each a chunk file 'TALK':
    ESD  v1  the script (export_esd.py). Integers over 2^24 are in BIGN: -1000000 - k stands for the k-th
    BIGN v1  i32 each
    LINE v1  what is said (12 B), by TalkParam row: u32 row, u32 text (into TEXT), u32 ms it lasts (the voice's length). A
             speech is a row and the ones that follow it without a gap
    EVTX v1  the texts of lists and questions (8 B), by Event_text id: u32 id, u32 text
    SHOP v1  what is sold (20 B), by ShopLineupParam row: u32 row, u32 item id, i32 souls, i32 the event flags that count
             what was sold (-1 none), i32 how many there are (-1 any number)
    TEXT v1  NUL-terminated ASCII
    SOUL v1  a blacksmith's: the weapons made of another one with a boss's soul (12 B), by the item made: u32 from, u32 to
             (item ids), u32 the soul (goods id)
    SELL v1  Frampt's, what each item gives in souls: u32 how many values, i32 each (-1: he does not take it), then u8 per
             row of items.bin's IDX: which value
Bonfires talk too (their rows are src/bonfire.c's MENU) and are left out.
"""
import os, re, struct, sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import chunkfile
import souls
from esd import ESD
from export_esd import pack
from export_items import ascii_text, ascensions
from fsb4 import FSB4

BONFIRE_CMD = 31     # Level Up: only a bonfire's script has it
MODIFY_CMD, FEED_CMD = 48, 46
NO_VOICE_MS = 2500   # ASSUMED, for the few lines without a sample
ITEM_CAT = {0: 0, 1: 0x10000000, 2: 0x20000000, 3: 0x40000000, 4: 0x40000000}  # equipType -> progress.h's category


def commands(e):
    for s in e.states.values():
        for k in ("entry", "exit", "while"):
            yield from s[k]
    for c in e.conds.values():
        yield from c["pass"]


def voices(game):
    """voice id -> ms, of every speech sample"""
    out, d = {}, os.path.join(game, "sound")
    for n in sorted(os.listdir(d)):
        if re.fullmatch(r"(frpg|fdlc)_sm\w+\.fsb", n):
            for s in FSB4(os.path.join(d, n)).samples:
                m = re.fullmatch(r"v(\d{9})(\.wav)?", s.name)
                if m and s.freq:
                    out[int(m[1])] = s.length * 1000 // s.freq
    return out


def sell_values(P, items_bin):
    tables = {0: "EquipParamWeapon", 1: "EquipParamProtector", 2: "EquipParamAccessory", 4: "EquipParamGoods"}
    _, idx = chunkfile.read(items_bin, b"ITEM").chunks[b"IDX "]
    rows = [P[tables[i >> 28]][i & 0xFFFFFFF][1]["sellValue"] for i, _ in struct.iter_unpack("<2I", idx)]
    values = sorted(set(rows))
    return struct.pack(f"<I{len(values)}i", len(values), *values) + bytes(values.index(v) for v in rows)


def part(e, T, S, talk, evt, ms, souls_, sell):
    text, at = bytearray(), {}

    def put(s):
        b = ascii_text(s) + b"\0"
        if b not in at:
            at[b] = len(text)
            text.extend(b)
        return at[b]

    lines, evtx, shop = {}, {}, {}
    for _, cid, a in commands(e):
        if cid == 1:
            r = int(a[0])
            while r in T and r not in lines:
                f = T[r][1]
                lines[r] = (put(talk.get(f["msgId"])), ms.get(f["voiceId"], NO_VOICE_MS))
                r += 1
        elif cid in (17, 19):
            k = int(a[1])
            evtx[k] = put(evt.get(k))
        elif cid == 22:
            assert sum(int(a[0]) <= r <= int(a[1]) for r in S) <= 64, "more wares than shopmenu.c's SHELF_MAX"
            for r, (_, f) in S.items():
                if int(a[0]) <= r <= int(a[1]):
                    shop[r] = (ITEM_CAT[f["equipType"]] | f["equipId"], f["value"], f["eventFlag"], f["sellQuantity"])
    big = []
    blob, _ = pack(e, big)
    cmds = {c[1] for c in commands(e)}
    return chunkfile.pack(b"TALK", [
        (b"ESD ", 1, blob), (b"BIGN", 1, struct.pack(f"<{len(big)}i", *big)),
        (b"LINE", 1, b"".join(struct.pack("<3I", r, *v) for r, v in sorted(lines.items()))),
        (b"EVTX", 1, b"".join(struct.pack("<2I", k, v) for k, v in sorted(evtx.items()))),
        (b"SHOP", 1, b"".join(struct.pack("<2I3i", r, *v) for r, v in sorted(shop.items()))),
        (b"TEXT", 1, bytes(text)),
        *([(b"SOUL", 1, souls_)] if MODIFY_CMD in cmds else []), *([(b"SELL", 1, sell)] if FEED_CMD in cmds else [])])


def main():
    game, items_bin, out = sys.argv[1:4]
    msg = lambda f: {i: d for i, _, d in souls.bnd3(souls.read(os.path.join(game, "msg", "ENGLISH", f)))}
    menu, item = msg("menu.msgbnd.dcx"), msg("item.msgbnd.dcx")
    talk, evt, goods = souls.fmg(menu[1]), souls.fmg(menu[30]), souls.fmg(item[10])
    evt = {k: re.sub(r"<\?gdsparam@(\d+)\?>", lambda m: goods.get(int(m[1])) or "", v or "") for k, v in evt.items()}
    P = souls.game_params(game)
    ms = voices(game)
    souls_ = b"".join(struct.pack("<3I", *s) for s in ascensions(P)[1])
    sell = sell_values(P, items_bin)
    parts, who = {}, []
    d = os.path.join(game, "script", "talk")
    for n in sorted(os.listdir(d)):
        m = re.fullmatch(r"(m\d\d_\d\d_\d\d_\d\d)\.talkesdbnd\.dcx", n)
        msb = os.path.join(game, "map", "MapStudio", m[1] + ".msb") if m else ""
        if not os.path.exists(msb):  # (some name maps the game does not have)
            continue
        here = {}
        for _, name, b in souls.bnd3(souls.read(os.path.join(d, n))):
            e = ESD(b)
            if not any(c[1] == BONFIRE_CMD for c in commands(e)):
                here[int(re.search(r"t(\d+)", souls.basename(name))[1])] = e
        a, b, c, v = (int(x) for x in m[1][1:].split("_"))
        for p in souls.msb1(souls.read(msb))["parts"]:
            t = p.get("talk_id", -1)
            if p["type_name"] == "Enemy" and t in here:
                who.append(struct.pack("<IiI3f", t, p["entity_id"], a << 24 | b << 16 | c << 8 | v, *p["pos"]))
                if t not in parts:
                    parts[t] = part(here[t], P["TalkParam"], P["ShopLineupParam"], talk, evt, ms, souls_, sell)
    tdir, blob = b"", bytearray()
    for t, b in sorted(parts.items()):
        blob += bytes(-len(blob) % 64)
        tdir += struct.pack("<3I", t, len(blob), len(b))
        blob += b
    n = chunkfile.write(out, b"TLKS", [(b"WHO ", 1, b"".join(who)), (b"TDIR", 1, tdir), (b"BLOB", 1, bytes(blob), 64)])
    # src/talk.c's and shopmenu.c's room (PART, HEAD, SHELF_MAX)
    over = [t for t, b in parts.items() if len(b) > 29 << 10]
    assert not over and n - len(blob) <= 4096, f"talk.bin: scripts {over} or its tables ({n - len(blob)} B) do not fit"
    big = max(parts.items(), key=lambda kv: len(kv[1]))
    print(f"{out}: {len(who)} people, {len(parts)} scripts, {n} B; largest {big[0]}: {len(big[1])} B")


if __name__ == "__main__":
    main()
