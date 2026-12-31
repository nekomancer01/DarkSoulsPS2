"""Export DSR's menu screens (menu/menu.drb dialogs) for the PS2 prototype's menus (src/drb.c, src/menu.c).

Each screen is a list of root dialogs from menu.drb (the screen itself plus the templates the code places: cursors,
item buttons, popups), flattened depth first with every nested dialog, at DSR's own coordinates scaled from 1280x720
to 640x448. They come in groups (GROUPS): the Start menu's, opened on its icon bar (R00), and the bonfire's, opened on
its list (F04). A group's art is in two PSMT8 textures in VRAM borrowed from the map (src/texcache.c tc_pin): a small
one of its first screen (in scr_R00.bin), all that needs while the whole world shows around it, and one for the others
together (scr_art.bin, scr_artb.bin), so going from one to another loads and uploads nothing. A screen's sprites may be
in either. The item get dialog (F25) has only a texture of its own. Crops of the same picture that lie in one another are
stored once (clusters); each piece at its largest on-screen size or less (the largest are shrunk until the texture
fits: the parchments have no fine detail). Item icons are not in them (tools/export_items.py cards.bin) and neither
is the font (the HUD atlas, src/hud.c).

DRB element types used (shape parameters after the s16 left, top, right, bottom rectangle relative to the parent
dialog, see tools/export_menu.py): Dialog +16 u16 child DLG index; Sprite +16 s16 texel left, top, right, bottom,
+24 s16 texture index, +32 tint a, b, g, r; MonoRect +24 colour a, b, g, r; GouraudRect +20 four corner colours (TL, TR, BR, BL); Text and
ScrollText +24 colour a, b, g, r, +28 u8 font size class, +30 u8 alignment (1 right, 2 centre, 8 middle,
4 bottom: inferred from where labels and values sit), +36 u32 msgbnd file id, +40 u32 FMG text id (the text, which
for most elements is a <?tag?> the game fills in).

Output scr_<name>.bin: a chunk file (tools/chunkfile.py, file id 'SCRN'; src/drb.c keeps it and reads it in place),
little-endian:
  SHDR v2 u32 nodes, roots, strings, sprites, gradients; u16 w, h of its own texture (0: none)
  NODE v1 per node   {s16 x0, y0, x1, y1 (640x448, absolute); u8 type; u8 align; u16 end (index after its subtree);
           s16 sprite (Text: string index; GouraudRect: gradient index; -1 none); u8 font; u8 flags (1: hidden by default: a "bk_"
           backup or "mg_" (the cut MP stat) element, or wholly off screen = a template the code moves);
           u32 colour (r, g, b, a with a 0..0x80);
           u32 name hash (FNV-1a 32 of the element name)}  24 B
          types: 0 Null, 1 Dialog, 2 Sprite, 3 Rect (MonoRect / GouraudRect), 4 Text (also ScrollText)
  ROOT v1 u32 node index (the root's node is a Dialog named after the DRB dialog)
  STRS v1 u32 offset per string (into this payload), then NUL-terminated ASCII (FMG text, <?tags?> kept)
  SPRT v2 {u16 u, v, w, h (1/16 texel); u16 texture (0 its group's first screen's, 1 the shared one), 0}  12 B
  GRAD v1 {u8 r, g, b, a} x 4: top left, top right, bottom right, bottom left (a 0..0x80); the node's colour is
          their average
  HELP v1 {u16 node, string; u8 column, flags; u16 y (menu.drb's own)}: the numbers Select explains (HELP), a layout's in the order
          Down goes through them, the attack type of the inventory's pages (flags 1) last
  with a texture of its own: CLUT v1 (128-byte aligned) 256 x RGBA, CSM1, alpha 0..0x80; PIXL v1 (128-byte aligned)
          its PSMT8 pixels
scr_art.bin, scr_artb.bin (file id 'SART'): AHDR v1 u16 w, h; CLUT v1, PIXL v1 as above
Usage: export_screens.py <game dir> <out dir> [preview dir]"""
import os, struct, sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import souls
import export_menu as em
import export_items
import palette
import resample
import chunkfile

SX, SY = 640 / 1280, 448 / 720
T_NULL, T_DIALOG, T_SPRITE, T_RECT, T_TEXT = range(5)
MENU_COLORS = {}  # MenuColorTableParam row -> (r, g, b, a), set in main
# DRB text colours are not what DSR shows: its menus draw their text neutral white (reference capture 2026-11-03,
# 1920x1080: brightest glyph pixels 254-255 on the I01 title, key guide and covenant, 202-213 only where thin small
# glyphs are antialiased), also where the DRB says ff9cb9ca / ff8cb4d2 (965 + 467 of menu.drb's 1894 text elements,
# beige / tan read as a, b, g, r) or ff000016 (the "Inventory" title, near black). MenuColorTableParam 1 / 3 / 7
# "normal text" is 240, 240, 240; the code picks the colour, so every menu text is white here, its DRB alpha kept
# (ASSUMED for texts not seen in the capture, TECH_DEBT menu-3). But for character creation's lists, which are dark on
# their parchment (live DSR 2026-12-30): MenuColorTableParam 53, "normal text, black"
DARK_TEXT = {"T02-01"}

# A group's screens -> roots: the screen's own dialog first; templates after it (the code places them). The first screen
# has the small texture, the art file the one of the others. Textures: 512 wide, their height a multiple of 64 (whole GS
# pages)
FIRST_H, ART_H = {"F15": 128, "T00": 256}, 448  # (64 but for the gesture bar's and the title's)
GROUPS = [
    ("art", {                                                  # the Start menu (src/menu.c)
        "R00": ["R00", "cursor02", "cursor03"],                # its icon bar (top right, the game keeps running)
        "I02": ["I02", "cursor00", "cursor01", "C07", "list_item", "list_arms", "list_armor", "I01-01", "R03-02"],
        "I01": ["I01", "cursor00", "cursor01", "cursor07", "button_item_select", "I01-01", "R03-02", "R03-03", "C07"],
        "R02": ["R02"],                                        # status: DSR's three R02 columns
        "I06": ["I06", "R03-02"]}),                            # System
    ("artb", {                                                 # the bonfire (src/restmenu.c)
        "F04": ["F04-01", "R03-01", "R03-02", "R03-21", "R03-22"],  # its lists (Warp's looks the same: F09-06), the boxes
        "C01": ["C01", "R03-02"],                              # Level Up
        "S02": ["S02", "R03-01", "R03-02"],                    # Reinforce Weapon / Armor
        "S01": ["S01", "R03-01", "R03-02"],                    # Repair
        "C07": ["C07"]}),                                      # the Bottomless Box
    (None, {"F25": ["F25", "R03-21", "R03-22"]}),                        # item get dialog (src/pickup.c; FrpgMenuDlgItemGet), an
                                                               # item's YES / NO (src/itemuse.c)
    (None, {"F15": ["F15"]}),                                  # the gesture bar (src/gesture.c)
    ("artt", {                                                 # before the game (src/front.c)
        "T00": ["T00", "R03-01"],                              # the title and its list
        "T01": ["T01", "R03-02"],                              # the saved games
        "T02": ["T02", "R03-01", "R03-02"],                    # a character: made, or a saved one's
        "T03": ["T03"]}),                                      # Customize
]
# Left out: what a screen has but does not show, and would need texture for. T00: the logo of other languages (Title02, the
# Japanese one's (R)), an older one, the network test's. T01: its own copy of T02's page. T02: the menus' dark plates, off as
# on the status screen (live DSR). T03: the tabs for a look at one's own save
LEFT_OUT = {"T00": ("Title00", "Title02", "title_nt", "copyright", "copyright1", "copyright2"),
            "T01": ("T02-00", "T01_pleat_face_1_0", "T01_pleat_face_1_1", "T01_pleat_face_1_2", "T01_pleat_face_1_3"),
            "T02": ("black_plate_model", "T02_cover_body", "T02_cover_face"),
            "T03": ("T02_cover_face", "T03-04", "T03-05", "T03-06", "T03-07", "T03-08", "R04")}


# Select explains the numbers of a screen or page: a layout of cursor places (Null elements help_cursor<row>_<column>) and
# the text of each, Menu_general_text_ (FMG 76) by the row beside it, a list for each column from the top (live DSR
# 2026-12-29)
HELP_FMG = 76
_STATS = [301003, 301004, 301005, 301006, 301007, 301008, 301009, 301010]
_BODY = [301030, 301032, 301040, 301042, 301043, 301044, 301045, 301046, 301047, 301048, 301049, 301050, 301051, 301052]
_REST = [301053, 302210, 302211, 302213, 301037, 301060]
_LEVEL = [301000, 301013, 301041, 305001, *_STATS, 301011]
_ATK = [302101, 302102, 302103, 302104, 302105]
_BONUS = [302130, 302131]
_CUT = [302120, 302121, 302122, 302123, 302124, 302125, 302132, 302001, 302000]
_DEF = [302200, 302201, 302202, 302203, 302204, 302205, 302206]
_BEAR = [302207, 302210, 302211, 302213, 302001, 302000]
_KINDS = [[302100, *_ATK, *_BONUS], [302100, 302108, *_ATK, *_BONUS], [302100, 302106, *_ATK, *_BONUS]]  # weapon, bow, caster
ATTACK_TYPE = 302160  # a column of its own on the inventory's and Reinforce's pages: beside ATK, not on Down's way
HELP = {"R02-06": [[301000, 301002, 301013, 301041, *_STATS, 301012], _BODY, _REST], "R02-05": [[301013, *_STATS, 301012]],
        "I01-07": [_DEF, _BEAR], "I02-05": [_DEF, _BEAR], "S02-13": [_DEF, _BEAR],
        "I01-08": [[303001, 303002], [303000, 303003]], "I01-09": [[302100, *_ATK, 302131], [ATTACK_TYPE]],
        "I02-06": [[ATTACK_TYPE, 302100, *_ATK, 302131], [302170]], "C01-05": [_LEVEL, _BODY, _REST]}
for _k, (_inv, _eq, _forge, _up) in enumerate((("I01-04", "I02-03", "S02-10", "C01-06"), ("I01-05", "I02-04", "S02-11", "C01-07"),
                                               ("I01-06", "I02-07", "S02-12", "C01-08"))):
    HELP[_inv] = [_KINDS[_k], [ATTACK_TYPE], _CUT]
    HELP[_forge] = [_KINDS[_k], [ATTACK_TYPE], [302170, *_CUT]]
    HELP[_eq] = [[ATTACK_TYPE, *_KINDS[_k]], [302170, *_CUT]]
    HELP[_up] = [_LEVEL, *HELP[_eq]]


def help_rows(nodes):
    """-> [(node, text id, column, attack type apart)] of the screen's HELP layouts, in the order Down goes"""
    out = []
    for k, n in enumerate(nodes):
        if n[1] != "Dialog" or n[0] not in HELP:
            continue
        cols = []
        for j in sorted((j for j in range(k + 1, n[8]) if nodes[j][0].startswith("help_cursor") and nodes[j][4] > 0),
                        key=lambda j: nodes[j][3]):
            if not cols or nodes[j][3] - nodes[cols[-1][0]][3] > 60:
                cols.append([])
            cols[-1].append(j)
        if not cols:  # (the icon bar's own I02-03)
            continue
        texts = HELP[n[0]]
        if [len(c) for c in cols] != [len(t) for t in texts]:
            raise ValueError(f"{n[0]}: {[len(c) for c in cols]} explained rows, {[len(t) for t in texts]} texts")
        rows = [(j, t, c, len(col) == 1 and t == ATTACK_TYPE) for c, (col, ts) in enumerate(zip(cols, texts))
                for j, t in zip(sorted(col, key=lambda j: nodes[j][4]), ts)]
        out += sorted(rows, key=lambda r: r[3])
    return out


def fnv(s):
    h = 0x811C9DC5
    for c in s.encode("utf-8"):
        h = ((h ^ c) * 0x01000193) & 0xFFFFFFFF
    return h


def ascii_text(s):
    return export_items.ascii_text(s).decode("ascii")


# The boxes R03-02 / -03 take their parchment and rules from an Icon sheet (R03_bg_normal_new, the dialog R03_note_line),
# large pictures much like the ones every other panel is made of: those stand in, the texture has no room for both
# (TECH_DEBT menu-3). The rules: Menu07_5's, as many as the box has.
STAND_IN = {"R03_bg_normal_new": "R03_bg_normal"}
RULES = (4, 320, 1192, 740)
RULE_MIN = 12  # mean alpha of a row of texels that is part of a line


def rules_sprite(dlgs, raw):
    s = bytearray(dlgs["R03-12"]["R03_note_line"][1])
    s[:8] = raw[:8]
    struct.pack_into("<4h", s, 16, *RULES)
    return bytes(s)


def rule_rects(nodes, root_idx, tex_names, texs):
    """The ruled sheets (Menu07_5's thin brown lines, several to a crop) as one-pixel rectangles instead of a picture:
    shrunk into the texture the lines were gone, and these cost no texels. A sheet's node stays, its lines under it"""
    import numpy as np
    out, at = [], []
    for el, t, raw, x0, y0, x1, y1, h, end in nodes:
        at.append(len(out))
        out.append([el, t, raw, x0, y0, x1, y1, h, end])
        if t != "Sprite":
            continue
        l, tp, r, b, ti = struct.unpack_from("<5h", raw, 16)
        if not (0 <= ti < len(tex_names)) or tex_names[ti] != "Menu07_5" or r > 1192 or tp < 300 or b - tp < 80 or l > r:
            continue
        px = np.asarray(texs["Menu07_5"].crop((max(0, l), tp, r, b)).convert("RGBA")).astype(np.float64)
        row = px[..., 3].mean(1)
        out[-1][1] = "Dialog"
        lines, y = [], 0
        while y < len(row):
            e = y
            while e < len(row) and row[e] > RULE_MIN:
                e += 1
            if e > y:
                lines.append((y, e))
            y = e + 1
        for y, e in lines:
            a = px[y:e, :, 3]
            mid = (row[y:e] * np.arange(y, e)).sum() / row[y:e].sum() + 0.5
            col = [round((px[y:e, :, c] * a).sum() / a.sum()) for c in range(3)]
            solid = np.nonzero(a.max(0) > a.max() / 4)[0]  # the ends fade
            kx, ky = (x1 - x0) / (r - l), (y1 - y0) / (b - tp)
            cover = min(255, row[y:e].sum() * ky * SY)  # the light of a line thinner than a pixel, in one
            top = round((y0 + mid * ky) * SY - 0.5) / SY
            out.append([f"rule{y}", "Rule", (*col, round(cover)), x0 + solid[0] * kx, top, x0 + solid[-1] * kx, top + 1 / SY,
                        h, len(out) + 1])
    at.append(len(out))
    for k, n in enumerate(nodes):
        out[at[k]][8] = at[n[8]]
    return out, [at[k] for k in root_idx]


def trim(nodes, tex_names, img, tex):
    """tex's sprites cut to their light (the title's lines are 1920 texels wide, REMASTERED 800 of them)"""
    for n in nodes:
        if n[1] != "Sprite":
            continue
        l, t, r, b, ti = struct.unpack_from("<5h", n[2], 16)
        if not (0 <= ti < len(tex_names)) or tex_names[ti] != tex:
            continue
        x0, y0, x1, y1 = img.crop((l, t, r, b)).split()[3].point(lambda a: 255 * (a > 8)).getbbox()
        kx, ky, raw = (n[5] - n[3]) / (r - l), (n[6] - n[4]) / (b - t), bytearray(n[2])
        struct.pack_into("<4h", raw, 16, l + x0, t + y0, l + x1, t + y1)
        n[2:7] = [bytes(raw), n[3] + x0 * kx, n[4] + y0 * ky, n[3] + x1 * kx, n[4] + y1 * ky]


def flatten(dlgs, sizes, names, roots):
    """-> nodes [(name, type, raw, x0, y0, x1, y1, hidden)], root indices; DFS, end filled in"""
    nodes, root_idx = [], []
    left_out = LEFT_OUT.get(roots[0], ())

    def walk(dname, ox, oy, hidden, depth, kx=1.0, ky=1.0):
        if depth > 12:
            return
        for el, (t, raw) in dlgs[dname].items():
            if el in left_out:
                continue
            l, tp, r, bt = struct.unpack_from("<4h", raw)
            if t == "Dialog" and names[struct.unpack_from("<H", raw, 16)[0]:][:1] == ["R03_note_line"]:
                t, raw = "Sprite", rules_sprite(dlgs, raw)
            x0, y0, x1, y1 = ox + l * kx, oy + tp * ky, ox + r * kx, oy + bt * ky
            h = hidden or el.startswith(("bk_", "mg_")) or x1 <= 0 or y1 <= 0 or x0 >= 1280 or y0 >= 720
            k = len(nodes)
            nodes.append([el, t, raw, x0, y0, x1, y1, h, k + 1])
            if t == "Dialog":
                ci = struct.unpack_from("<H", raw, 16)[0]
                if ci < len(names):
                    child = STAND_IN.get(names[ci], names[ci])
                    # a dialog is stretched from its own size (its DLG entry) to the box it is placed in. Live DSR
                    # 2026-12-29: Level Up's columns, 385 wide in boxes of 399 and 401, meet in one line; a row
                    # (list_set 94 high in 80, its list_arms 80 in 94) comes out at its own height
                    w, d = sizes[child]
                    walk(child, x0, y0, h, depth + 1, (x1 - x0) / w if w else 1.0, (y1 - y0) / d if d else 1.0)
            nodes[k][8] = len(nodes)

    for r in roots:
        k = len(nodes)
        root_idx.append(k)
        nodes.append([r, "Dialog", b"\0" * 48, 0, 0, 1280, 720, False, k + 1])
        walk(r, 0, 0, False, 0)
        nodes[k][8] = len(nodes)
    return nodes, root_idx


class Skyline:
    """Bottom-left skyline packer (tighter than export_menu.Packer's shelves when tall thin pieces mix with wide ones)"""
    def __init__(self, w, h):
        self.w, self.h, self.sky = w, h, [0] * w

    def add(self, w, h):
        w1, h1 = w + 1, h + 1  # 1-texel gap: bilinear filtering must not pull in a neighbour
        best = None
        x = 0
        while x + w1 <= self.w:
            y = max(self.sky[x:x + w1])
            if y + h1 <= self.h + 1 and (best is None or y < best[1]):
                best = (x, y)
            x += 1 if best is None or y >= best[1] else 1
        if best is None:
            raise ValueError(f"atlas full at {w}x{h}")
        x, y = best
        for i in range(x, x + w1):
            self.sky[i] = y + h1
        return x, y

    def used(self):
        return max(self.sky)


def fit_sizes(want, budget, aw, ah):
    """{key: (w, h)} -> stored sizes: none larger than the texture, then the largest pieces made smaller a step at a
    time until their area fits budget px"""
    size = {k: (min(w, aw - 1), min(h, ah)) for k, (w, h) in want.items()}
    area = sum((w + 1) * (h + 1) for w, h in size.values())
    while area > budget:
        k = max(size, key=lambda k: (size[k][0] * size[k][1], k))
        w, h = size[k]
        if w * h <= 64:
            raise ValueError("screen atlas cannot fit")
        size[k] = (max(2, int(w * 0.9)), max(2, int(h * 0.9)))
        area += (size[k][0] + 1) * (size[k][1] + 1) - (w + 1) * (h + 1)
    return size


def turned(orient, w, h):
    return (h, w) if orient & 1 else (w, h)


def clusters(want):
    """want {(texture, l, t, r, b, orient): (w, h) drawn} -> {(texture, L, T, R, B, orient): [w, h]}, {want key: its
    cluster}: a crop that lies in a larger one of the same picture (or misses it by a few texels: DSR's crops of one
    parchment start at x 0 or 4) uses that one's texels"""
    out, of = {}, {}
    area = lambda k: (k[3] - k[1]) * (k[4] - k[2])
    for k in sorted(want, key=lambda k: (-area(k), k)):
        for c in out:
            u = (c[0], min(c[1], k[1]), min(c[2], k[2]), max(c[3], k[3]), max(c[4], k[4]), c[5])
            if (c[0], c[5]) == (k[0], k[5]) and area(u) <= area(c) * 1.02:
                break
        else:
            c = u = k
            out[c] = [0, 0]
        if u != c:
            out[u] = out.pop(c)
            of.update({a: u for a, b in of.items() if b == c})
        of[k] = u
    for k, c in of.items():
        cw, ch = turned(c[5], c[3] - c[1], c[4] - c[2])
        kw, kh = turned(k[5], k[3] - k[1], k[4] - k[2])
        out[c][0] = max(out[c][0], min(cw, round(want[k][0] * cw / kw)))
        out[c][1] = max(out[c][1], min(ch, round(want[k][1] * ch / kh)))
    return out, of


def place_in(k, c, x, y, w, h):
    """the part of cluster c (stored at x, y, w x h) that crop k shows, 1/16 texels"""
    img = lambda q: (q[1] - c[1], q[2] - c[2], q[3] - c[1], q[4] - c[2])
    l, t, r, b = img(k)
    cw, ch = c[3] - c[1], c[4] - c[2]
    for _ in range(c[5] & 3):  # orient_sprite's quarter turns clockwise, then its mirrors
        l, t, r, b = ch - b, l, ch - t, r
        cw, ch = ch, cw
    if c[5] & 8:
        l, r = cw - r, cw - l
    if c[5] & 4:
        t, b = ch - b, ch - t
    return [round(16 * v) for v in (x + l * w / cw, y + t * h / ch, (r - l) * w / cw, (b - t) * h / ch)]


def orient_sprite(img, o):
    """Sprite +26 flags >> 4: bits 0-1 quarter turns clockwise, then bit 3 (0x80) mirrors left-right, bit 2 (0x40)
    top-bottom. 0x80 alone: the Bottomless Box's lower arrow points left where the upper one, the same crop, points right
    (live DSR 2026-12-29). The status frame (R02_status_frame_r, T02_frame_chara_profil) draws its top and bottom edges
    from upright strips with flags 0x1b0, its sides from flat ones with 0x110: turned first, the lines are the frame's
    outer edge and the corners curl in from them, as DSR shows them (live 2026-12-30). 0x40 is ASSUMED (no exported screen has it), TECH_DEBT menu-7"""
    from PIL import Image
    for _ in range(o & 3):
        img = img.transpose(Image.ROTATE_270)  # PIL: 270 degrees counter-clockwise = a quarter turn clockwise
    if o & 8:
        img = img.transpose(Image.FLIP_LEFT_RIGHT)
    if o & 4:
        img = img.transpose(Image.FLIP_TOP_BOTTOM)
    return img


def wanted(nodes, tex_names):
    """the crops a screen draws -> {(texture, l, t, r, b, orient): (w, h) the largest size drawn}, {node: its crop}. Of
    the IconNN sheets only 30's are pictures (the lists' scroll arrows, Repair's title), the others placeholders"""
    want, spr_key = {}, {}
    for k, (el, t, raw, x0, y0, x1, y1, h, end) in enumerate(nodes):
        if t != "Sprite":
            continue
        tl, tt, tr, tb, ti = struct.unpack_from("<5h", raw, 16)
        if not (0 <= ti < len(tex_names)) or tr <= tl or tb <= tt or \
                tex_names[ti].startswith(("Icon", "SYSTEX")) and tex_names[ti] != "Icon30":
            continue
        orient = struct.unpack_from("<H", raw, 26)[0] >> 4 & 15  # Sprite +26 flags 0x10-0x80 (orient_sprite)
        key = (tex_names[ti], max(0, tl), max(0, tt), tr, tb, orient)
        tw, th = turned(orient, key[3] - key[1], key[4] - key[2])
        ow, oh = want.get(key, (0, 0))
        want[key] = (max(ow, min(tw, max(1, round((x1 - x0) * SX)))), max(oh, min(th, max(1, round((y1 - y0) * SY)))))
        spr_key[k] = key
    return want, spr_key


def texture(want, texs, ah, png=None):
    """the crops in one 512 x ah PSMT8 texture -> clut, pixels, {crop: its u, v, w, h in 1/16 texels}"""
    from PIL import Image
    aw = 512
    cl, of = clusters(want)
    budget = aw * ah
    while True:  # the packer wastes space: shrink the budget until everything packs
        size = fit_sizes({k: tuple(v) for k, v in cl.items()}, budget, aw, ah)
        pk = Skyline(aw, ah)
        try:
            at = {k: pk.add(*size[k]) for k in sorted(size, key=lambda k: (-size[k][1], -size[k][0], k))}
            break
        except ValueError:
            budget = int(budget * 0.97)
    atlas = Image.new("RGBA", (aw, ah), (0, 0, 0, 0))
    for c, (x, y) in at.items():
        img = orient_sprite(texs[c[0]].crop(c[1:5]), c[5])
        atlas.alpha_composite(resample.resize(img, size[c], Image.LANCZOS), (x, y))
    q = palette.quantize(atlas)
    clut, pix = em.clut_bytes(q.getpalette("RGBA")), q.tobytes()
    if png:
        atlas.save(png)
    print(f"  texture {aw}x{ah}: {len(want)} crops in {len(cl)} pieces, {sum(w * h for w, h in cl.values()) // 1024} KB "
          f"at full size, {sum(w * h for w, h in size.values()) // 1024} KB kept")
    return clut, pix, {k: place_in(k, c, *at[c], *size[c]) for k, c in of.items()}


def export(name, nodes, root_idx, spr_key, places, own, fmgs, out_dir):
    """places: {crop: (texture 0 / 1, [u, v, w, h])}; own: (clut, pixels, h) of the screen's own texture or None"""
    keys = sorted(set(spr_key.values()))
    sprite_of = {k: i for i, k in enumerate(keys)}
    sprites = [places[k] for k in keys]
    strings, string_of = [], {}

    def string(s):
        if s not in string_of:
            string_of[s] = len(strings)
            strings.append(s)
        return string_of[s]

    body, grads = bytearray(), []
    dark = {j for k, n in enumerate(nodes) if n[1] == "Dialog" and n[0] in DARK_TEXT for j in range(k, n[8])}
    for k, (el, t, raw, x0, y0, x1, y1, h, end) in enumerate(nodes):
        typ = {"Dialog": T_DIALOG, "Sprite": T_SPRITE, "MonoRect": T_RECT, "GouraudRect": T_RECT,
               "Text": T_TEXT, "ScrollText": T_TEXT, "Rule": T_RECT}.get(t, T_NULL)
        spr, font, align, col = -1, 0, 0, (0x80, 0x80, 0x80, 0x80)
        if typ == T_SPRITE:
            if k in spr_key:
                spr = sprite_of[spr_key[k]]
                # Sprite +32: tint a, b, g, r as MonoRect's (ffffffff on most sprites; c8ffffff translucent rules,
                # dc282828 the tab blackouts, ff000000 black panels, 96062a76 the list cursors' ink: r 0x76, g 0x2a,
                # b 0x06, the orange-brown DSR shows under the selected row (reference capture 2026-11-03; read as
                # a, r, g, b it was blue). ff0000ff F20 text_intrusion is red that way, as DSR's invasion text)
                a, b, g, r = raw[32:36]
                # Sprite +28: u32 MenuColorTableParam row that replaces the tint (0: none): 2 "inventory selected
                # icon colour" on the I01 tab highlights, 16 "scroll bar" on the list thumbs (DSR's are orange-brown,
                # the tint ff0000a4 is red), 20 "blackout", 1 "normal text" on I02's count rules (ASSUMED meaning,
                # from those names and the capture)
                row = MENU_COLORS.get(struct.unpack_from("<I", raw, 28)[0])
                if row:
                    r, g, b, a = row
                col = em.ui_rgb(r, g, b) + ((a * 0x80 + 127) // 255,)
            else:
                typ = T_NULL  # an icon placeholder (no texture, or a sheet of item icons): filled in by the code
        elif t == "Rule":
            col = raw[:3] + ((raw[3] * 0x80 + 127) // 255,)
        elif typ == T_RECT:
            at = 20 if t == "GouraudRect" else 24
            cs = [raw[at + 4 * j:at + 4 + 4 * j] for j in range(4 if t == "GouraudRect" else 1)]
            a, b, g, r = (sum(c[j] for c in cs) // len(cs) for j in range(4))
            row = t == "MonoRect" and MENU_COLORS.get(struct.unpack_from("<I", raw, 20)[0])  # 20 / 21 the grey-outs
            if row:
                r, g, b, a = row
            col = em.ui_rgb(r, g, b) + ((a * 0x80 + 127) // 255,)
            if len({bytes(c) for c in cs}) > 1:
                spr = len(grads)
                grads.append(b"".join(bytes(em.ui_rgb(c[3], c[2], c[1]) + ((c[0] * 0x80 + 127) // 255,)) for c in cs))
        elif typ == T_TEXT:
            a = raw[24]  # a, b, g, r as the shapes'; r, g, b: white or black (above)
            col = (em.ui_rgb(*MENU_COLORS[53][:3]) if k in dark else (255, 255, 255)) + ((a * 0x80 + 127) // 255,)
            font, align = raw[28], raw[30]
            fid, tid = struct.unpack_from("<2I", raw, 36)
            s = fmgs.get(fid, {}).get(tid)
            spr = string(ascii_text(s)) if s else -1
        flags = 1 if h else 0
        body += struct.pack("<4hBBHhBB4BI", round(x0 * SX), round(y0 * SY), round(x1 * SX), round(y1 * SY), typ,
                            align, end, spr, font, flags, *col, fnv(el))
    assert len(body) == 24 * len(nodes)

    help_ = b"".join(struct.pack("<2H2BH", k, string(ascii_text(fmgs[HELP_FMG][t])), c, apart, round(nodes[k][4]))
                     for k, t, c, apart in help_rows(nodes))
    sb, so = bytearray(), []
    for s in strings:
        so.append(len(sb))
        sb += s.encode("ascii", "replace") + b"\0"
    chunks = [
        (b"SHDR", 2, struct.pack("<5I2H", len(nodes), len(root_idx), len(strings), len(sprites), len(grads),
                                 512 if own else 0, own[2] if own else 0)),
        (b"NODE", 1, body),
        (b"ROOT", 1, struct.pack(f"<{len(root_idx)}I", *root_idx)),
        (b"STRS", 1, struct.pack(f"<{len(so)}I", *[4 * len(so) + o for o in so]) + sb),
        (b"SPRT", 2, b"".join(struct.pack("<6H", *at, t, 0) for t, at in sprites)),
        (b"GRAD", 1, b"".join(grads)),
        (b"HELP", 1, help_)]
    if own:
        chunks += [(b"CLUT", 1, own[0], 128), (b"PIXL", 1, own[1], 128)]
    size = chunkfile.write(os.path.join(out_dir, f"scr_{name}.bin"), b"SCRN", chunks)
    print(f"scr_{name}: {len(nodes)} nodes, {len(sprites)} sprites, {len(grads)} gradients, {len(strings)} strings, {size} B")


def title(game):
    """the title's sheet (its own language's TPF): white on black, which would be drawn as a black box: the light is the
    alpha"""
    from PIL import Image
    for n, d in souls.tpf(souls.read(os.path.join(game, "menu", "ENGLISH", "menu_local.tpf.dcx"))).items():
        if n == "Title":
            w, h, px = souls.dds_decode_rgba(d, 4096)
            light = Image.frombytes("RGBA", (w, h), px).convert("L")
            return {n: Image.merge("RGBA", (*[Image.new("L", (w, h), 255)] * 3, light))}
    raise ValueError("menu_local.tpf: no Title")


def main():
    game, out = sys.argv[1], sys.argv[2]
    preview = sys.argv[3] if len(sys.argv) > 3 else None
    os.makedirs(out, exist_ok=True)
    drb_bytes = souls.read(os.path.join(game, "menu", "menu.drb.dcx"))
    dlgs, tex_names = em.drb_elements(drb_bytes)
    names, sizes = list(dlgs), em.dlg_sizes(drb_bytes)
    scr = {name: flatten(dlgs, sizes, names, roots) for _, screens in GROUPS for name, roots in screens.items()}
    texs = em.load_textures(game, {k[0] for nodes, _ in scr.values() for k in wanted(nodes, tex_names)[0]})
    texs.update(title(game))
    trim(scr["T00"][0], tex_names, texs["Title"], "Title")
    for name, s in scr.items():
        nodes, root_idx = rule_rects(*s, tex_names, texs)
        scr[name] = (nodes, root_idx) + wanted(nodes, tex_names)
    MENU_COLORS.update({k: (v["r"], v["g"], v["b"], v["a"]) for k, (_, v) in
                        souls.game_params(game)["MenuColorTableParam"].items() if k})
    fmgs = {}
    for i, n, d in souls.bnd3(souls.read(os.path.join(game, "msg", "ENGLISH", "menu.msgbnd.dcx"))):
        fmgs[i] = souls.fmg(d)
    png = lambda n: os.path.join(preview, f"scr_{n}_atlas.png") if preview else None
    for art_name, screens in GROUPS:
        first, *others = screens
        h = FIRST_H.get(first, 64)
        clut, pix, at = texture(scr[first][2], texs, h, png(first))
        own, places = (clut, pix, h), {k: (0, v) for k, v in at.items()}
        art = {}
        for name in others:
            for k, (w, h) in scr[name][2].items():
                if k not in places:
                    ow, oh = art.get(k, (0, 0))
                    art[k] = (max(ow, w), max(oh, h))
        if art:
            clut, pix, at = texture(art, texs, ART_H, png(art_name))
            size = chunkfile.write(os.path.join(out, f"scr_{art_name}.bin"), b"SART", [
                (b"AHDR", 1, struct.pack("<2H", 512, ART_H)), (b"CLUT", 1, clut, 128), (b"PIXL", 1, pix, 128)])
            print(f"scr_{art_name}: {size} B")
            places.update({k: (1, v) for k, v in at.items()})
        for name in screens:
            nodes, root_idx, _, spr_key = scr[name]
            export(name, nodes, root_idx, spr_key, places, own if name == first else None, fmgs, out)


if __name__ == "__main__":
    main()
