"""Export DSR's HUD / menu assets for the PS2 prototype (src/hud.c, src/menu.c).

Layout: menu/menu.drb (the game's dialog layout, 1280x720 coordinates) -> 640x448. Sprites: the DRB's sprite shapes
(texture index into the DRB's texture list, texel rectangle) cut from the menu TPFs (menu/menu_N.tpf), each resampled
to exactly its on-screen size on the PS2, packed into one PSMT8 atlas with the font. Font: font/english/DSFont24
(.ccm glyph table + .tpf pages), ASCII 32-126 scaled to FONT_H pixels per line. Icons: the Warrior's starting items
(CharaInitParam row 3000, Estus Flask added) from the IconNN sheets: 160x180 cells, 12 per row, 132 per sheet (their
rectangles are the DRB sprites on each sheet, taken in row-major order); icon id -> sheet
"Icon<id // 1000><(id % 1000) // 132>", cell (id % 1000) % 132; scaled to ICON px in a second atlas. Text: English
FMGs.

DRB (DS1 PC, little-endian): "DRB\\0", then chunks {char[4] name, u32 size, u32 count, 4 pad, data padded to 16}: STR
(UTF-16 strings, other chunks point at byte offsets into it), TEXI {u32 name, u32 path, ...} 16 B, SHPR (shape
parameters), SHAP {u32 type name, u32 SHPR offset}, DLGO {u32 name, u32 SHAP offset, u32 CTRL offset, ...} 32 B,
DLG {u32 name, u32 shape, u32 ctrl, ..., u32 element count at +32, u32 DLGO offset at +36} 64 B. Shape parameters
start with s16 left, top, right, bottom (relative to the parent dialog's left/top); Sprite: +16 s16 texel left, top,
right, bottom, +24 s16 texture index; Dialog: +16 u8 child DLG index; MonoRect: +24 colour a, b, g, r; GouraudRect:
+20 four such corner colours, top left, top right, bottom right, bottom left (SoulsFormats DRB.GouraudRect order).

Output menu.bin: a chunk file (tools/chunkfile.py, file id 'MENU'; src/hud.c reads it in place), little-endian:
  MHDR v1 u32 atlases, sprites, glyphs, layout entries, strings, gradients; u16 font line height, first icon sprite
  ATLS v1 {u32 w, h, clut offset, pixel offset} per atlas, offsets into TEXL (PSMT8 pixels, CSM1 CLUT of RGBA, alpha
          0..0x80)
  TEXL v1 (128-byte aligned in the file) the atlases' CLUTs and pixels, each 128-byte aligned
  SPRT v1 {u16 atlas, u, v, w, h, pad}           (texels)
  GLYP v1 {u16 u, v, w, h; s16 pre-space, advance} for ASCII 32..126 (atlas 0)
  LAYT v1 {s16 sprite (-1: solid rect, -2 - k: gradient rect k), x, y, w, h (640x448 pixels); u8 r, g, b, a (solid
          rects: their colour; sprites: 255, 255, 255, 0x80 or a TINT colour)}  in the order of LAYOUT (a gradient's
          r, g, b, a are its corners' average)
  STAT v1 {u16 SpEffect icon id, sprite}, ids rising
  GRAD v1 {u8 r, g, b, a} x 4 corners: top left, top right, bottom right, bottom left (a 0..0x80)
  STRS v1 u32 offset per string (into this payload), then NUL-terminated ASCII, in the order of STRINGS
  (before Polaris 3.3: one 'DSMN' version 2 blob of the same tables behind a 64-byte header, offsets from its start)
Output names.bin (src/placename.c): the place names, menu.drb F23_MapName's sprites mapname_AA_BB_n on the language's own
sheets (menu/ENGLISH/menu_local.tpf), cut to their ink. A chunk file 'PNAM', stored raw in menu.pak and read a name at a
time into menu.bin's "name_text" sprite, whose texels are kept for it:
  NHDR v1 u32 names; u16 widest, tallest (texels)
  NREC v1 {u32 id; s16 x, y (640x448 pixels); u16 w, h (texels = pixels; w a multiple of 16); u32 offset into NPIX} per
          name, by id: AABBn as an integer (m10_01's 1 = 1011), the place's id in dg.bin's CNAM and in Place_name_.fmg
  NPIX v1 (64-byte aligned, each name too) PSMT8 texels in menu.bin's atlas 1 colours
Usage: export_menu.py <game dir> <out.bin> <names.bin> [preview.png]"""
import math, os, re, struct, sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import souls
import chunkfile
import resample  # Image.resize with a fixed pass order (TECH_DEBT build-7)

SX, SY = 640 / 1280, 448 / 720
FONT_H = 17  # pixels per line on the PS2 (DSFont24 glyph cells are 58 px tall for the game's 720p UI)
ICON = 64
ATLAS_W, ATLAS_H = 512, 256
# DSR shows every UI colour (menu textures, sprite tints, rects, the HUD) as 255 * (v / 255) ** 0.75 of its stored
# value: reference capture 2026-11-03 (tools/dsr-ref.sh, 1920x1080), opaque texels against the screen: I01 parchment
# 1.7 / 11.7 / 32 / 52 -> 9 / 26 / 51 / 73 (curve 4 / 25 / 54 / 77), R00 bag icon red 29 / 84 / 143 / 197 / 238 ->
# 59 / 114 / 165 / 209 / 241 (50 / 111 / 165 / 210 / 241), HUD soul plate 49 / 75 / 114 -> 83 / 100 / 137
# (74 / 102 / 139). A power law is multiplicative, so texture and tint convert separately. Alpha is not converted.
UI_GAMMA = 0.75
UI_LUT = [round(255 * (v / 255) ** UI_GAMMA) for v in range(256)]


def ui_rgb(r, g, b):
    """a stored UI colour as DSR shows it (UI_GAMMA)"""
    return UI_LUT[r], UI_LUT[g], UI_LUT[b]

# (layout name, dialog, element, offset dialogs to add): HUD elements in draw order. hud.h's HUD_* enum follows it.
LAYOUT = [
    ("bar_bg_hp", "F20-00", "bar_BG_0"), ("bar_bg_sp", "F20-00", "bar_BG_1"),
    ("plate_hp", "F20-00", "plate_hp"), ("plate_sp", "F20-00", "plate_sp"),
    ("fill_hp", "F20-00", "bar_0_hp"), ("fill_sp", "F20-00", "bar_0_sp"),
    ("frame_hp", "F20-00", "bar_2_hp"), ("frame_sp", "F20-00", "bar_2_sp"),
    ("end_hp", "F20-00", "HP_endbar"), ("end_sp", "F20-00", "SP_endbar"),
    ("bar_start", "F20-00", "bar_start"), ("bar_start1", "F20-00", "bar_start1"),
    ("slot_l_plate", "F20-00/F20-00_arms_l", "icon_plate_0"), ("slot_l_icon", "F20-00/F20-00_arms_l", "icon"),
    ("slot_r_plate", "F20-00/F20-00_arms_ｒ", "icon_plate_0"), ("slot_r_icon", "F20-00/F20-00_arms_ｒ", "icon"),
    ("slot_i_frame", "F20-00/F20-00_item", "FE_lineframe_item"), ("slot_i_plate", "F20-00/F20-00_item", "icon_plate_0"),
    ("slot_i_icon", "F20-00/F20-00_item", "icon"), ("slot_i_count", "F20-00/F20-00_item", "text"),
    ("item_name", "F20-00", "text_item_name"),
    ("soul_plate", "F20-00/soul_param", "bg_parchment_0"), ("soul_line", "F20-00/soul_param", "Option_line_0"),
    ("soul_text", "F20-00/soul_param", "text_param_soul"),
    ("died_bg", "F23_YouDied", "BG"), ("died_grad0", "F23_YouDied", "BG_grad00"),
    ("died_grad1", "F23_YouDied", "BG_grad01"), ("died_bar", "F23_YouDied", "BG_bar"),
    ("died_text", "F23_YouDied", "main_text_youdied"),
    # BONFIRE LIT (global_event.lua SetTextEffect(TEXT_TYPE_Bonfire = 13)): the same backdrop pieces as YOU DIED
    ("lit_bg", "F23_Bonfire", "BG"), ("lit_grad0", "F23_Bonfire", "BG_grad00"),
    ("lit_grad1", "F23_Bonfire", "BG_grad01"), ("lit_bar", "F23_Bonfire", "BG_bar"),
    ("lit_text", "F23_Bonfire", "main_text_revive"),
    # HUMANITY RESTORED (Reverse Hollowing: DisplayBanner(3) -> FUN_140709d40's F23 table entry 3, F23_YouRevived): the
    # BONFIRE LIT backdrop pieces with this text
    ("rev_text", "F23_YouRevived", "main_text_revive"),
    # RETRIEVAL (the bloodstain taken), on the same backdrop
    ("regain_text", "F23_YouRegained", "main_text_regain"),
    # humanity counter (F20-02, FUN_1406751d0 / FUN_140675760): disc, black and white rings, the units digits
    # humanNum_00..09 and the tens digits humanNum_10..19 (one sprite per digit at each place), the curse skull
] + [("hum_bg", "F20-00/F20-02", "ring_BG"), ("hum_ring1", "F20-00/F20-02", "icon_ring_1"),
     ("hum_ring0", "F20-00/F20-02", "icon_ring_0")] + [
    (f"hum_num{k:02d}", "F20-00/F20-02", f"humanNum_{k:02d}") for k in range(20)] + [
    ("hum_stone", "F20-00/F20-02", "icon_stone"),
    # the lock-on marker (F20_LockCursor's one sprite; additive: DRB sprite flag 0x200), placed at run time on the lock
    # point (hud.c lock_marker)
    ("lock", "F20-00/F20_LockCursor", "lock"),
    # an area's name on entering it (src/placename.c): the line under it, and the room one name is read into (NAME)
    ("name_line", "F23/F23_MapName", "line_white"), ("name_text", "F23/F23_MapName", "mapname_10_01_0"),
] + [
    # the effect icons under the bars, 19 places; which icon each shows is the run time's (hud.c effect_icons)
    (f"state{k:02d}", "F20-00", f"icon_state{k:02d}") for k in range(19)] + [
    # a build-up bar (poison, toxic, bleed, curse), the first of its four places, then the second's icon: the step down
    ("ab_icon", "F20-00/F20_state_abnormal_bar_0", "icon"), ("ab_plate", "F20-00/F20_state_abnormal_bar_0", "plate_ab"),
    ("ab_left", "F20-00/F20_state_abnormal_bar_0", "bar_0_ab"), ("ab_built", "F20-00/F20_state_abnormal_bar_0", "bar_1_ab"),
    ("ab_frame", "F20-00/F20_state_abnormal_bar_0", "bar_memori"),
    ("ab_start", "F20-00/F20_state_abnormal_bar_0", "ab_startbar"),
    ("ab_end", "F20-00/F20_state_abnormal_bar_0", "ab_endbar"), ("ab_icon1", "F20-00/F20_state_abnormal_bar_1", "icon"),
]
# SpEffectParam.iconId and the gauges' own (6000 bleed, 6001 toxic, 6002 poison, 6003 curse: FUN_14072bb10), drawn at the
# size of the places above
STATE_ICONS = list(range(5000, 5019)) + list(range(6000, 6004))
NAME = (336, 46)  # texels: the widest and the tallest name's ink is 333 x 45
NAME_WHITES = 32  # colours kept for the names' soft edges
NAME_AT = (ICON, ICON)  # in the icons' atlas, right of the kit's last icon
# MenuColorTableParam rows put into a sprite entry's r, g, b, a (a tint the runtime may apply; sprites are otherwise
# drawn untinted): the humanity digits' FrpgMenuDlgObjFeColorPlate colour while Hollow (row 60 "FE人間性数値 亡者時グレーアウト用")
TINT = {f"hum_num{k:02d}": 60 for k in range(20)}
# a build-up bar's colours: while it fills, its DRB sprite's own (+32: a, b, g, r); while the effect runs, the one the
# game puts on it (read off a picture of live DSR, 2026-12-30: 0.36 of it shows, as of the other)
AB_BUILT, AB_LEFT = "ab_built", ("ab_left", (221, 207, 47))
# stored size factors (x, y) for long / large sprites that are drawn stretched (fits the atlas in 512x256)
STORE = {"frame_hp": (0.5, 1), "frame_sp": (0.5, 1), "fill_hp": (0.5, 1), "fill_sp": (0.5, 1), "died_text": (0.5, 0.5),
         "lit_text": (0.5, 0.5), "rev_text": (0.5, 0.5), "regain_text": (0.5, 0.5), "name_line": (0.5, 1)}
# sub-dialogs DSR draws fitted into their parent's element box: the lock-on marker's dialog F20_LockCursor (102 x 102)
# into F20-00's F20_LockCursor element (46 x 46). Layout name -> (parent dialog, element)
FIT = {"lock": ("F20-00", "F20_LockCursor")}
# drawn round: a 640 x 448 logical pixel on a 4:3 screen is (3 / 448) / (4 / 640) = 1.0714 times as tall as it is wide
# (the rest of the HUD maps 1280 x 720 onto 640 x 448 as it is, 16:9 squeezed to 4:3)
ROUND_X = (3 / 448) / (4 / 640)
# the Warrior's starting kit (CharaInitParam 3000) + Estus: (string name, FMG, item id, icon id source)
KIT = [("wep_r", "Weapon_name_.fmg", 201000, "w"), ("wep_l", "Weapon_name_.fmg", 1450000, "w"),
       ("helm", "Armor_name_.fmg", 210000, "a"), ("armor", "Armor_name_.fmg", 211000, "a"),
       ("gaunt", "Armor_name_.fmg", 212000, "a"), ("leg", "Armor_name_.fmg", 213000, "a"),
       ("estus", "Item_name_.fmg", 201, "g"), ("darksign", "Item_name_.fmg", 117, "g"),
       ("crystal", "Item_name_.fmg", 103, "g")]
# fixed strings: (FMG file, id) from msg/ENGLISH/menu.msgbnd
UI_STRINGS = [("Ingame_menu_.fmg", 110000), ("Ingame_menu_.fmg", 110001), ("Ingame_menu_.fmg", 110003),
              ("Ingame_menu_.fmg", 112010), ("Ingame_menu_.fmg", 112000), ("Menu_general_text_.fmg", 101013),
              ("Menu_general_text_.fmg", 101030), ("Menu_general_text_.fmg", 101032),
              ("Menu_general_text_.fmg", 101041)] + [
    # bonfire (src/bonfire.c; ids from the bonfire talk ESDs t1xx1xx / t1xx2xx): prompts, menu entries, dialogs
    ("Event_text_.fmg", i) for i in (10010182, 10010183, 15000100, 15000111, 15000112, 15000120, 15000130, 15000220,
                                     15000150, 10010744, 15000170, 15000270, 15000005, 10010741, 10010722, 10010723,
                                     10010724, 10010725, 10010730, 10010731, 10010732, 10010103, 10010712,
                                     10010101, 50000200, 10010107)]  # + treasure / drop prompt, no warp from here


def drb(b):
    """menu.drb -> (string at offset, chunk table {name: (data offset, size, count)})"""
    sec, p = {}, 0x10
    while True:
        name = b[p:p + 4].rstrip(b"\0").decode()
        size, count = struct.unpack_from("<II", b, p + 4)
        sec[name] = (p + 16, size, count)
        if name == "END":
            break
        p = (p + 16 + size + 15) & ~15

    def s(off):
        a = e = sec["STR"][0] + off
        while b[e:e + 2] != b"\0\0":
            e += 2
        return b[a:e].decode("utf-16le")
    return s, sec


def icon_cells(b):
    """{icon sheet name: [texel rect]} from every DRB sprite on an IconNN texture, row-major"""
    s, sec = drb(b)
    tex = [s(struct.unpack_from("<I", b, sec["TEXI"][0] + 16 * i)[0]) for i in range(sec["TEXI"][2])]
    cells = {}
    for k in range(sec["SHAP"][2]):
        t, sp = struct.unpack_from("<2I", b, sec["SHAP"][0] + 8 * k)
        if s(t) != "Sprite":
            continue
        tl, tt, tr, tb, ti = struct.unpack_from("<5h", b, sec["SHPR"][0] + sp + 16)
        if 0 <= ti < len(tex) and tex[ti].startswith("Icon") and tr > tl:
            cells.setdefault(tex[ti], set()).add((tl, tt, tr, tb))
    return {n: sorted(v, key=lambda r: (r[1], r[0])) for n, v in cells.items()}


def drb_elements(b):
    """{dialog name: {element name: (shape type, SHPR bytes)}}, texture names"""
    s, sec = drb(b)
    tex = [s(struct.unpack_from("<I", b, sec["TEXI"][0] + 16 * i)[0]) for i in range(sec["TEXI"][2])]
    out = {}
    for i in range(sec["DLG"][2]):
        v = struct.unpack_from("<16I", b, sec["DLG"][0] + 64 * i)
        els = {}
        for k in range(v[8]):
            o = struct.unpack_from("<3I", b, sec["DLGO"][0] + v[9] + 32 * k)
            t, sp = struct.unpack_from("<2I", b, sec["SHAP"][0] + o[1])
            els[s(o[0])] = (s(t), b[sec["SHPR"][0] + sp:sec["SHPR"][0] + sp + 48])
        out[s(v[0])] = els
    return out, tex


def dlg_sizes(b):
    """{dialog name: (w, h)}: DLG +0x2C u16 width, u16 height (F20-00: 1280 x 720)"""
    s, sec = drb(b)
    out = {}
    for i in range(sec["DLG"][2]):
        v = struct.unpack_from("<16I", b, sec["DLG"][0] + 64 * i)
        out[s(v[0])] = (v[11] & 0xFFFF, v[11] >> 16)
    return out


def find(dlgs, path, elem):
    """element in 'dialog/sub/sub' -> (type, SHPR, x0, y0, x1, y1 in 1280x720): sub-dialog origins are added"""
    parts = path.split("/")
    ox = oy = 0
    for a, c in zip(parts, parts[1:]):
        t, raw = dlgs[a][c]
        l, tp = struct.unpack_from("<2h", raw)
        ox, oy = ox + l, oy + tp
    t, raw = dlgs[parts[-1]][elem]
    l, tp, r, bt = struct.unpack_from("<4h", raw)
    return t, raw, ox + l, oy + tp, ox + r, oy + bt


def load_textures(game, names):
    """menu TPF texture name -> PIL RGBA image"""
    from PIL import Image
    out = {}
    for f in sorted(os.listdir(os.path.join(game, "menu"))):
        if not (f.startswith("menu_") and f.endswith(".tpf.dcx")):
            continue
        for n, d in souls.tpf(souls.read(os.path.join(game, "menu", f))).items():
            if n in names and n not in out:
                w, h, px = souls.dds_decode_rgba(d, 4096)
                r, g, b, a = Image.frombytes("RGBA", (w, h), px).split()
                out[n] = Image.merge("RGBA", (r.point(UI_LUT), g.point(UI_LUT), b.point(UI_LUT), a))
    return out


def place_names(game, dlgs, tex_names):
    """[(id, x, y in 640x448, alpha image cut to its ink)] of F23_MapName's names, by Place_name_.fmg id"""
    from PIL import Image
    sheets = {}
    for n, d in souls.tpf(souls.read(os.path.join(game, "menu", "ENGLISH", "menu_local.tpf.dcx"))).items():
        if n in ("Menu20", "Menu21", "Menu30"):
            w, h, px = souls.dds_decode_rgba(d, 4096)
            sheets[n] = Image.frombytes("RGBA", (w, h), px).split()[3]  # (all white: the alpha is the name)
    out = []
    for el in dlgs["F23_MapName"]:
        m = re.fullmatch(r"mapname_(\d\d)_(\d\d)_(\d)", el)
        if not m:
            continue
        _, raw, x0, y0, x1, y1 = find(dlgs, "F23/F23_MapName", el)
        tl, tt, tr, tb, ti = struct.unpack_from("<5h", raw, 16)
        x, y = round(x0 * SX), round(y0 * SY)
        img = resample.resize(sheets[tex_names[ti]].crop((tl, tt, tr, tb)).convert("RGBA"),
                              (round(x1 * SX) - x, round(y1 * SY) - y), Image.LANCZOS).split()[0]
        l, t, r, b = img.point(lambda a: 255 * (a > 4)).getbbox()
        aa, bb, n = map(int, m.groups())
        out.append((aa * 100 + bb * 10 + n, x + l, y + t, img.crop((l, t, r, b))))
    return sorted(out, key=lambda e: e[0])


def write_names(path, names, clut_img):
    """names.bin; clut_img: the icons' atlas quantized (its palette takes the names' white by the nearest alpha)"""
    pal = list(clut_img.getpalette("RGBA"))[:1024]
    white = [(pal[4 * i + 3], i) for i in range(len(pal) // 4) if min(pal[4 * i:4 * i + 3]) >= 250 or not pal[4 * i + 3]]
    near = bytes(min(white, key=lambda e: (abs(e[0] - a), e[1]))[1] for a in range(256))
    recs, pix = b"", bytearray()
    for i, x, y, img in names:
        w, h = (img.size[0] + 15) & ~15, img.size[1]
        assert w <= NAME[0] and h <= NAME[1], f"place name {i}: {w} x {h}"
        row = img.tobytes()
        recs += struct.pack("<I2h2HI", i, x, y, w, h, len(pix))
        for k in range(h):
            pix += row[k * img.size[0]:(k + 1) * img.size[0]].translate(near) + near[:1] * (w - img.size[0])
        pix += b"\0" * (-len(pix) % 64)
    n = chunkfile.write(path, b"PNAM", [(b"NHDR", 1, struct.pack("<I2H", len(names), *NAME)), (b"NREC", 1, recs),
                                        (b"NPIX", 1, pix, 64)])
    print(f"names.bin: {len(names)} place names, {len(white)} of the atlas's colours are theirs, {n} bytes")


class Packer:
    """Shelf packer for one atlas: add() places at once; defer() collects images and place_all() packs them tallest
    first (much denser than insertion order)"""
    def __init__(self, w, h):
        self.w, self.h, self.x, self.y, self.row = w, h, 0, 0, 0
        self.pending = []

    def defer(self, img, done):
        """queue img; done(x, y) is called with its place"""
        self.pending.append((img, done))

    def place_all(self, atlas):
        for img, done in sorted(self.pending, key=lambda p: (-p[0].size[1], -p[0].size[0])):
            x, y = self.add(*img.size)
            atlas.alpha_composite(img, (x, y))
            done(x, y)
        self.pending = []

    def add(self, w, h):
        if self.x + w > self.w:
            self.x, self.y, self.row = 0, self.y + self.row + 1, 0
        if self.y + h > self.h:
            raise ValueError(f"atlas full at {w}x{h}")
        p = (self.x, self.y)
        self.x += w + 1
        self.row = max(self.row, h)
        return p


def quantized(img, whites=0):
    """the image in 256 colours, the last `whites` of them white from clear to opaque"""
    import octree  # Pillow's FASTOCTREE, the same on every platform (TECH_DEBT build-7)
    q = octree.quantize(img, 256 - whites)
    if whites:
        pal = (list(q.getpalette("RGBA")) + [0] * 1024)[:4 * (256 - whites)]
        q.putpalette(pal + [c for k in range(whites) for c in (255, 255, 255, 255 * k // (whites - 1))], "RGBA")
    return q


def quantize(img, whites=0):
    """RGBA image -> (CSM1 CLUT bytes with alpha 0..0x80, PSMT8 pixels)"""
    q = quantized(img, whites)
    return clut_bytes(list(q.getpalette("RGBA") or [])[:1024]), q.tobytes()


def clut_bytes(pal):
    """[r, g, b, a, ...] -> the CSM1 CLUT"""
    pal = pal + [0] * (1024 - len(pal))
    clut = bytearray(1024)
    for i in range(256):
        j = (i & 0xE7) | ((i & 0x08) << 1) | ((i & 0x10) >> 1)
        r, g, b, a = pal[4 * i:4 * i + 4]
        clut[4 * j:4 * j + 4] = bytes([r, g, b, (a * 0x80 + 127) // 255])
    return bytes(clut)


def font(game, atlas, packer):
    """DSFont24 ASCII glyphs -> [(u, v, w, h, pre-space, advance)] scaled to FONT_H, drawn into atlas"""
    from PIL import Image
    ccm = souls.read(os.path.join(game, "font", "english", "DSFont24.ccm.dcx"))
    full_h, tw, th = struct.unpack_from("<3h", ccm, 8)
    groups = struct.unpack_from("<h", ccm, 0x10)[0]
    code_glyph = {}
    for g in range(groups):
        first, last, idx = struct.unpack_from("<3I", ccm, 0x20 + 12 * g)
        for c in range(first, last + 1):
            code_glyph.setdefault(c, idx + c - first)  # the first group wins (later ones repeat codes)
    glyph_off = 0x20 + 12 * groups
    pages = {n: d for n, d in souls.tpf(souls.read(os.path.join(game, "font", "english", "DSFont24.tpf.dcx"))).items()}
    page_img = {}
    k = FONT_H / full_h
    out = []
    for c in range(32, 127):
        u0, v0, u1, v1 = struct.unpack_from("<4f", ccm, glyph_off + 24 * code_glyph[c])
        pre, width, adv, page = struct.unpack_from("<4h", ccm, glyph_off + 24 * code_glyph[c] + 16)
        if page not in page_img:
            name = list(pages)[page]  # the glyph's page is an index into the TPF's texture order
            w, h, px = souls.dds_decode_rgba(pages[name], 4096)
            page_img[page] = Image.frombytes("RGBA", (w, h), px)
        src = page_img[page].crop((round(u0 * tw), round(v0 * th), round(u1 * tw), round(v1 * th)))
        gw = max(1, round(src.size[0] * k))
        g = resample.resize(src, (gw, FONT_H), Image.LANCZOS)
        out.append([0, 0, gw, FONT_H, round(pre * k), max(1, round(adv * k))])
        packer.defer(g, lambda x, y, e=out[-1]: e.__setitem__(slice(0, 2), [x, y]))
    return out


def icon_image(game, sheets, cells, icon_id):
    """icon id -> ICON x ICON image: the 160x180 cell, centred on a square"""
    from PIL import Image
    name = f"Icon{icon_id // 1000}{(icon_id % 1000) // 132}"
    if icon_id // 1000 == 7:  # the gestures: 15 figures on the spells' sheet, below them
        name = "Icon30"
        cells = {name: [c for c in cells[name] if c[1] in (1474, 1658)][:15]}
    if name not in sheets:
        sheets.update(load_textures(game, {name}))
    l, t, r, b = cells[name][(icon_id % 1000) % 132]
    cell = sheets[name].crop((l, t, r, b))
    sq = Image.new("RGBA", (b - t, b - t), (0, 0, 0, 0))
    sq.alpha_composite(cell, ((b - t - (r - l)) // 2, 0))
    return resample.resize(sq, (ICON, ICON), Image.LANCZOS)


def export_help(game, out):
    """help.bin for src/hud.c hud_help: the one-line action prompts (Event_text_.fmg 10010000-10010999: ActionButton
    help ids of the event scripts, "Open", "Examine", "Pick up item" ...) and the questions items ask before they are
    used (EquipParamGoods.yesNoDialogMessageId, the same table) as a chunk file 'HELP': HIDX v1 (u32 id, u32 offset
    into HTXT) per prompt sorted by id, HTXT v1 NUL-terminated ASCII (non-ASCII dropped)"""
    msg = {souls.basename(n): d for _, n, d in souls.bnd3(souls.read(os.path.join(game, "msg", "ENGLISH",
                                                                                   "menu.msgbnd.dcx")))}
    f = souls.fmg(msg["Event_text_.fmg"])
    ask = {g["yesNoDialogMessageId"] for _, g in souls.game_params(game)["EquipParamGoods"].values()}
    names = {souls.basename(n): d for _, n, d in souls.bnd3(souls.read(os.path.join(game, "msg", "ENGLISH",
                                                                                     "item.msgbnd.dcx")))}
    names = souls.fmg(names["Item_name_.fmg"])
    goods = lambda s: re.sub(r"<\?gdsparam@(\d+)\?>", lambda m: names.get(int(m[1])) or "", s)  # "Use <?gdsparam@700?>?"
    rows = sorted((k, goods(v)) for k, v in f.items() if v and (10010000 <= k < 10011000 or k in ask))
    body, tab = b"", b""
    for k, v in rows:
        tab += struct.pack("<II", k, len(body))
        body += v.encode("ascii", "ignore") + b"\0"
    chunkfile.write(out, b"HELP", [(b"HIDX", 1, tab), (b"HTXT", 1, body)])
    print(f"{out}: {len(rows)} prompts, {len(tab) + len(body)} bytes of tables")


def main():
    from PIL import Image
    if sys.argv[2] == "--help":  # export_menu.py <game> --help <out help.bin>
        export_help(sys.argv[1], sys.argv[3])
        return
    game, out, out_names = sys.argv[1:4]
    preview = sys.argv[4] if len(sys.argv) > 4 else None
    drb_bytes = souls.read(os.path.join(game, "menu", "menu.drb.dcx"))
    dlgs, tex_names = drb_elements(drb_bytes)
    for k in range(2):  # (the places' names; their dialog is one)
        dlgs[f"F20_state_abnormal_bar_{k}"] = dlgs["F20_state_abnormal_bar"]
    sizes = dlg_sizes(drb_bytes)
    cells = icon_cells(drb_bytes)
    want = []
    for name, path, elem in LAYOUT:
        t, raw, x0, y0, x1, y1 = find(dlgs, path, elem)
        want.append((name, t, raw, x0, y0, x1, y1))
    needed = {tex_names[struct.unpack_from("<h", raw, 24)[0]] for _, t, raw, *_ in want if t == "Sprite"
              and 0 <= struct.unpack_from("<h", raw, 24)[0] < len(tex_names)}
    needed |= {tex_names[struct.unpack_from("<h", dlgs["Icon"][f"EquIcon_{i}"][1], 24)[0]] for i in STATE_ICONS}
    texs = load_textures(game, needed)

    atlas = Image.new("RGBA", (ATLAS_W, ATLAS_H), (0, 0, 0, 0))
    pk = Packer(ATLAS_W, ATLAS_H)
    glyphs = font(game, atlas, pk)
    sprites, sprite_of = [], {}

    def add_sprite(img_name, src, dw, dh):
        key = (img_name, src, dw, dh)
        if key not in sprite_of:
            img = resample.resize(texs[img_name].crop(src), (dw, dh), Image.LANCZOS)
            sprite_of[key] = len(sprites)
            sprites.append([0, 0, 0, dw, dh])
            pk.defer(img, lambda x, y, e=sprites[-1]: e.__setitem__(slice(1, 3), [x, y]))
        return sprite_of[key]

    P = souls.game_params(game)
    layout, grads = [], []
    for name, t, raw, x0, y0, x1, y1 in want:
        x, y = round(x0 * SX), round(y0 * SY)
        w, h = max(1, round(x1 * SX) - x), max(1, round(y1 * SY) - y)
        if name in TINT:  # the two digit places share their ten sprites: one size for both
            w, h = max(1, round((x1 - x0) * SX)), max(1, round((y1 - y0) * SY))
        if name in FIT:  # scaled into the parent's box, drawn round, placed at run time (x, y = 0)
            par, el = FIT[name]
            _, _, bx0, by0, bx1, by1 = find(dlgs, par, el)
            dw, dh = sizes[el]
            fw, fh = (x1 - x0) * (bx1 - bx0) / dw, (y1 - y0) * (by1 - by0) / dh
            h = max(1, round(fh * SY))
            x, y, w = 0, 0, max(1, round(fh * SY * ROUND_X * fw / fh))
        spr, col = -1, (255, 255, 255, 0x80)
        if name == "name_text":  # a place kept for one of names.bin; its colours: NAME_WHITES
            spr, (w, h) = len(sprites), NAME
            sprites.append([1, *NAME_AT, w, h])
        elif t == "Sprite":
            tl, tt, tr, tb, ti = struct.unpack_from("<5h", raw, 16)
            if 0 <= ti < len(tex_names) and tr > tl:
                kx, ky = STORE.get(name, (1, 1))
                spr = add_sprite(tex_names[ti], (max(0, tl), max(0, tt), tr, tb), max(1, round(w * kx)),
                                 max(1, round(h * ky)))
            if name in TINT:
                c = P["MenuColorTableParam"][TINT[name]][1]
                col = ui_rgb(c["r"], c["g"], c["b"]) + ((c["a"] * 0x80 + 127) // 255,)
            if name == AB_BUILT:
                col = ui_rgb(raw[35], raw[34], raw[33]) + (0x80,)
            elif name == AB_LEFT[0]:
                col = ui_rgb(*AB_LEFT[1]) + (0x80,)
        elif t in ("MonoRect", "GouraudRect"):
            at = 20 if t == "GouraudRect" else 24
            cs = [raw[at + 4 * k:at + 4 + 4 * k] for k in range(4 if t == "GouraudRect" else 1)]
            a, b, g, r = (sum(c[j] for c in cs) // len(cs) for j in range(4))
            col = ui_rgb(r, g, b) + ((a * 0x80 + 127) // 255,)
            if len({bytes(c) for c in cs}) > 1:  # a real gradient (YOU DIED / BONFIRE LIT BG_grad00 / 01)
                spr = -2 - len(grads)
                grads.append(b"".join(bytes(ui_rgb(c[3], c[2], c[1]) + ((c[0] * 0x80 + 127) // 255,)) for c in cs))
        layout.append((spr, x, y, w, h) + col)
        if name == "ab_icon":
            icon_w, icon_h = w, h
    state = []
    for i in STATE_ICONS:
        raw = dlgs["Icon"][f"EquIcon_{i}"][1]
        l, tp, r, bt, ti = struct.unpack_from("<5h", raw, 16)
        if texs[tex_names[ti]].crop((l, tp, r, bt)).getchannel("A").getbbox():  # (a few places of the sheet are empty)
            state.append((i, add_sprite(tex_names[ti], (l, tp, r, bt), icon_w, icon_h)))
    pk.place_all(atlas)

    # icons
    msg = {souls.basename(n): d for _, n, d in souls.bnd3(souls.read(os.path.join(game, "msg", "ENGLISH", "item.msgbnd.dcx")))}
    menu_msg = {souls.basename(n): d for _, n, d in souls.bnd3(souls.read(os.path.join(game, "msg", "ENGLISH", "menu.msgbnd.dcx")))}
    icons = Image.new("RGBA", (ATLAS_W, 128), (0, 0, 0, 0))
    sheets, names = {}, []
    for k, (key, fmg, item, kind) in enumerate(KIT):
        if kind == "w":
            icon = P["EquipParamWeapon"][item][1]["iconId"]
        elif kind == "a":
            icon = P["EquipParamProtector"][item][1]["iconIdM"]
        else:
            icon = P["EquipParamGoods"][item][1]["iconId"]
        icons.alpha_composite(icon_image(game, sheets, cells, icon), ((k % 8) * ICON, (k // 8) * ICON))
        sprites.append((1, (k % 8) * ICON, (k // 8) * ICON, ICON, ICON))
        names.append(souls.fmg(msg[fmg]).get(item) or key)
    icon_sprite0 = len(sprites) - len(KIT)
    assert len(KIT) <= 8 + NAME_AT[0] // ICON
    strings = names + [souls.fmg(menu_msg[f]).get(i, "") for f, i in UI_STRINGS]

    atlases = [quantize(atlas), quantize(icons, NAME_WHITES)]
    write_names(out_names, place_names(game, dlgs, tex_names), quantized(icons, NAME_WHITES))
    texl, atls = bytearray(), b""
    for (clut, pix), img in zip(atlases, (atlas, icons)):
        texl += b"\0" * (-len(texl) % 128)
        c = len(texl)
        texl += clut
        texl += b"\0" * (-len(texl) % 128)
        p = len(texl)
        texl += pix
        atls += struct.pack("<4I", img.size[0], img.size[1], c, p)
    st, so = bytearray(), []
    for t in strings:
        so.append(len(st))
        st += t.encode("ascii", "replace") + b"\0"
    strs = struct.pack(f"<{len(so)}I", *[4 * len(so) + o for o in so]) + st
    size = chunkfile.write(out, b"MENU", [
        (b"MHDR", 1, struct.pack("<6I2H", len(atlases), len(sprites), len(glyphs), len(layout),
                                 len(strings), len(grads), FONT_H, icon_sprite0)),
        (b"ATLS", 1, atls),
        (b"TEXL", 1, texl, 128),
        (b"SPRT", 1, b"".join(struct.pack("<6H", *s_, 0) for s_ in sprites)),
        (b"GLYP", 1, b"".join(struct.pack("<4H2h", *g) for g in glyphs)),
        (b"LAYT", 1, b"".join(struct.pack("<5h4B", *e) for e in layout)),
        (b"GRAD", 1, b"".join(grads)),
        (b"STAT", 1, b"".join(struct.pack("<2H", *e) for e in state)),
        (b"STRS", 1, strs)])
    vram = sum(len(c) + len(p) for c, p in atlases)
    print(f"menu.bin: {len(sprites)} sprites ({pk.y + pk.row} of {ATLAS_H} atlas rows used), {len(glyphs)} glyphs, "
          f"{len(layout)} layout entries, {len(grads)} gradients, {len(strings)} strings, VRAM {vram // 1024} KB, "
          f"{size} bytes")
    if preview:
        prev_img = Image.new("RGBA", (640, 448), (60, 70, 80, 255))
        for spr, x, y, w, h, r, g, b, a in layout:
            if spr >= 0:
                at, u, v, sw, sh = sprites[spr]
                piece = resample.resize((atlas if at == 0 else icons).crop((u, v, u + sw, v + sh)), (w, h), Image.BILINEAR)
                prev_img.alpha_composite(piece, (x, y))
        prev_img.save(preview)
        atlas.save(preview.replace(".png", "_atlas.png"))
        icons.save(preview.replace(".png", "_icons.png"))


if __name__ == "__main__":
    main()
