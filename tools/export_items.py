"""Export DSR's item database for the PS2 prototype's inventory and menus (src/items.c, src/menu.c).

Sources: EquipParamWeapon / Protector / Accessory / Goods, Magic, ReinforceParamWeapon / Protector, EquipMtrlSetParam
(GameParam), item names and
descriptions (msg/ENGLISH/item.msgbnd), item icons (menu/menu_N.tpf IconNN sheets, cells as tools/export_menu.py).

Item ids are DSR's: category in the top nibble (progress.h ITEM_*), the param row below. A weapon id carries its
reinforcement level in the last two digits (Dagger 100000, Dagger+3 100003, Crystal Dagger 100100): the param row is
id - id % 100, ReinforceParamWeapon row reinforceTypeId + level. So does an armour piece's (ReinforceParamProtector).

Output: three chunk files (tools/chunkfile.py; src/items.c reads them in place), little-endian, that tools/pack.py puts
into menu.pak:
  items.bin   'ITEM', resident (src/items.c, boot): what the inventory needs on a pickup
      GOOD v2 {u32 row; u16 maxNum; u8 goodsType; u8 flags; u16 rules; u8 goodsUseAnim; u8 0; u32
              yesNoDialogMessageId (0 none)} sorted by row  (flags: 1 isConsume, 2 isDrop, 4 isDeposit, 8 isOnlyOne,
              16 isEquip; rules: goods_rules, when it can be used: notes/MENUS.md section 2)
      INVA v1 {u32 goods row; f32 x, y, z, radius; s32 event flag} per NPC invasion of the
              game's maps (MSB event type 12): where its item can be used
      AMMO v1 {u32 weapon row; u16 stack max; u16 0} sorted by row (weaponCategory 13 arrows / 14 bolts)
      IDX  v2 {u32 item id (category | row); u32 bits 0-10 card (its number in cards.bin), 11-21 place in the menus'
              lists (tab, sortId, id), 22-24 tab (TAB_*), 25-29 slots} sorted by id. slots: a weapon's x1 bits 1-16
              below, an armour piece's slot. Cards lie in list order too, but a tab's plain items first, then the
              infused weapons, then the game's nameless leftovers: rows next to each other in most lists are then
              next to each other on the disc
      REIN v2 {u32 row; u16 physicsAtkRate, magicAtkRate, fireAtkRate, thunderAtkRate, correctStrengthRate,
              correctAgilityRate, correctMagicRate, correctFaithRate, physicsGuardCutRate, magicGuardCutRate,
              fireGuardCutRate, thunderGuardCutRate, staminaGuardDefRate (all x1000); u16 0} sorted by row
      REIP v1 {u32 row; u16 physicsDefRate, magicDefRate, fireDefRate, thunderDefRate, blowDefRate, slashDefRate,
              thrustDefRate, resistPoisonRate, resistDiseaseRate, resistBloodRate, resistCurseRate (all x1000); u16 0}
              sorted by row: an armour piece's levels
      FORG v1 per way to reinforce {u16 material (goods id) for the step from level 0 .. 15, 0: no such step (the end, or
              a blacksmith's ascension); u8 how many of it x 16}: notes/MENUS.md section 8
      FKND v1 u8 per IDX row: 0 cannot be reinforced, else the number of its FORG entry + 1; + 128 disableRepair (the
              crystal weapons)
      ASCD v1 {u16 from, to (a weapon's row modulo 1000), material (goods id), how many} x 14: a blacksmith's ascensions in
              the order of their event flags, 331 .. 344. They hold for every weapon that is reinforced past +6 and has
              the row it would become (notes/MENUS.md section 13)
      WEPN v3 {u32 base weapon row; u8 wepmotionCategory, OneHandId, BothHandId, spAtkcategory; u16
              behaviorVariationId; u8 weaponCategory, flags (1 isDragonSlayer, 2 arrowSlotEquipable, 4
              boltSlotEquipable, 8 enableGuard, 16 enableParry, 32 any of enableMagic / Sorcery / Miracle /
              VowMagic); s8 bowDistRate; u8 guardmotionCategory; u16 equipModelId; u16 durabilityMax; u8
              isDurabilityDivergence (the hands whose special spends durability: ESD f312); u8 weaponWeightRate x 100;
              u8 throwAtkRate; 3 pad} sorted by row,
              base rows only (items.h ItemWeapon)
  cards.bin   'CARD', stored raw: everything a menu row shows of an item in one read (src/items.c keeps a few dozen)
      CHDR v1 {u32 cards; u32 bytes per card; u32 icon size (ICON); u32 0}
      CARD v3 (64-byte aligned in the file) CARD_BYTES per item (weapons at level 0), in list order:
        72 B: u32 id, u32 sortId, u32 text offset (into desc.bin's TEXT), u16 help line's place in the card's text, u16
              basicPrice (souls to reinforce it once), u16 fixPrice (to repair it from 0), u16 description bytes (with
              the NUL), u16 icon id, u8 tab (TAB_*), u8 sub, u16 weight x100,
              u16 durabilityMax, u16 x0, u16 x1, u16 x2, u16 x3, s16 st[16], u32 x4
        TEXT_BYTES: the name, then the help line, ASCII, NUL-terminated each
        8 B: u16 aux[4] (aux_effects): bleed, poison, the rates against demons and saints as the weapon pages show
             them, 0 none
        32 B: the icon's 16 colours, RGB5A1. The alpha bit is 1 for full; 0 is half (TEXA's TA0), or clear for colour 0
        512 B: ICON x ICON PSMT4 pixels
        weapon:     sub weaponCategory, x0 staminaGuardDef (stability), x1 slots (1 right, 2 left, 4 both,
                    8 arrow, 16 bolt, 32 magic, 64 sorcery, 128 miracle, 256 pyromancy flag spare), st: attackBase
                    physics / magic / fire / thunder, correctStrength / Agility / Magic / Faith, proper Strength /
                    Agility / Magic / Faith, phys / mag / fire / thun GuardCutRate; x2 reinforceTypeId, x3 correctType
                    (CalcCorrectGraph row of its stat scaling), x4 saWeaponDamage (poise damage) | atkAttribute
                    types << 16 (bit 0 normal, 1 slash, 2 blow, 3 thrust: isNormal/Slash/Blow/ThrustAttackType) |
                    guardLevel << 24 | isLuckCorrect << 28 (the attack scales with humanity: FUN_1402dae50)
        protector:  sub protectorCategory, x1 slot 0 head / 1 body / 2 arms / 3 legs, x2 reinforceTypeId, st: defense physics, blow
                    (strike), slash, thrust, magic, fire, thunder, resist poison, disease (toxic), blood, curse,
                    saDurability (poise)
        accessory:  x0 isEquipOutBrake (it breaks when taken off), st (ring_stats): what its SpEffect changes of the
                    wearer's values, in the protector's places
        goods:      sub goodsType, x1 flags as items.bin, st: consumeHeroPoint, goodsUseAnim, refId, opmeMenuType,
                    maxNum, [5..8] spells only: Magic slotLength, requirementIntellect, requirementFaith,
                    maxQuantity, ezStateBehaviorType (0 sorcery, 1 miracle, 2 pyromancy), [9, 10] souls given on use (SpEffectParam.soul of refId, low / high 16 bits),
                    [11] SpEffectParam.heroPointDamage of refId (humanity lost on use: -1 Humanity, -2 Twin
                    Humanities, -5 Fire Keeper Soul, 99 Darksign), [12] HP healed on use (-changeHpPoint of refId)
  desc.bin    'DESC', stored raw: the long descriptions, read a DESC_BLOCK at a time (src/items.c item_text)
      TEXT v2 (64-byte aligned in the file) each card's description in card order, ASCII, NUL-terminated, none across a
              DESC_BLOCK boundary

Tabs (the Inventory's eight, I01_tab_select order): 0 consumables, 1 materials, 2 key items, 3 spells, 4 weapons and
shields, 5 ammunition, 6 armor, 7 rings.
Usage: export_items.py <game dir> <out dir> [--icons-preview png]"""
import os, struct, sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import souls
import chunkfile
import resample  # Image.resize with a fixed pass order (TECH_DEBT build-7)

ICON = 32  # stored icon size: on screen DSR's 85 x 95 icon box is 42 x 59 PS2 pixels (I02 button_item_equip)
ICON_COLOURS = 16
ALPHA_HALF, ALPHA_FULL = 48, 176  # the least alpha (0..255) drawn half / full: RGB5A1 has those two and clear
TEXT_BYTES = 80                   # name + help line, NULs included (the longest: 80)
DESC_BLOCK = 2048                 # = src/items.c TEXT_BLOCK
CARD_BYTES = 72 + TEXT_BYTES + 8 + 2 * ICON_COLOURS + ICON * ICON // 2  # a multiple of 64: the EE's cache lines
TAB_CONSUME, TAB_MATERIAL, TAB_KEY, TAB_SPELL, TAB_WEAPON, TAB_AMMO, TAB_ARMOR, TAB_RING = range(8)
CAT_WEAPON, CAT_PROTECTOR, CAT_ACCESSORY, CAT_GOODS = 0x00000000, 0x10000000, 0x20000000, 0x40000000

# FMG text uses a few characters DSFont24's ASCII 32-126 set (tools/export_menu.py) does not have
ASCII = {"’": "'", "‘": "'", "“": '"', "”": '"', "—": "-", "–": "-", "…": "...",
         "　": " ", "é": "e", "è": "e", "ê": "e", "à": "a", "ö": "o", "ü": "u",
         "ï": "i", "â": "a", "ô": "o", "ç": "c", "É": "E", "·": "-", "•": "-"}


# the buttons descriptions name (System_specific_tags_win32 10002-10004: attackL, subAttackL, subAttackR), the bows' only
BUTTONS = {"<?platmsg@10002?>": "L1", "<?platmsg@10003?>": "L2", "<?platmsg@10004?>": "R2"}


def ascii_text(s):
    for tag, button in BUTTONS.items():
        s = (s or "").replace(tag, button)
    s = "".join(ASCII.get(c, c) for c in (s or ""))
    return s.encode("ascii", "replace").replace(b"\r", b"").rstrip(b"\n")


def i16(v):
    v = int(round(v))
    return max(-32768, min(32767, v))


def s16(v):
    """u16 bit pattern as s16 (split 32-bit values)"""
    return v - 0x10000 if v >= 0x8000 else v


def goods_flags(f):
    return (1 if f["isConsume"] else 0) | (2 if f["isDrop"] else 0) | (4 if f["isDeposit"] else 0) | \
           (8 if f["isOnlyOne"] else 0) | (16 if f["isEquip"] else 0)


# goods_rules bits (= src/items.h GR_*)
GR_USE, GR_ONLINE, GR_LIVE, GR_GRAY, GR_WHITE, GR_BLACK, GR_HAND, GR_VOW, GR_WORLD, GR_MANY = (1 << k for k in range(10))


def goods_rules(f):
    """when Use Item is allowed (notes/MENUS.md section 2: fitted to live DSR, every consumable of the game tried)"""
    use = f["goodsUseAnim"] != 254 and (f["refId"] not in (0, -1) or f["goodsUseAnim"] or f["opmeMenuType"])
    ask = f["yesNoDialogMessageId"] > 0
    bits = [(GR_USE, use), (GR_ONLINE, f["disable_offline"]), (GR_LIVE, f["enable_live"]), (GR_GRAY, f["enable_gray"]),
            (GR_WHITE, f["enable_white"]), (GR_BLACK, f["enable_black"]), (GR_HAND, f["isDisableHand"]),
            (GR_VOW, not all(f[f"vowType{k}"] for k in range(16))), (GR_WORLD, f["opmeMenuType"] == 4),
            (GR_MANY, f["goodsUseAnim"] == 9 and f["goodsType"] == 0 and not ask)]  # "Use item. Specify quantity."
    return sum(b for b, on in bits if on)


def ring_stats(sp, ref):
    """What a ring's SpEffect changes of the values the menus show (live DSR 2026-12-29, every ring over an empty slot):
    [0] physical defence, all types, [1..3] the rates of HP, stamina and equip load in %, [4..6] magic / fire /
    lightning defence, [7..10] the rates of the poison / toxic / bleed / curse resistance from the stats in %, [11]
    poise, [12] attunement slots. A conditional effect (the tearstones' conditionHp) is not in it: DSR shows none"""
    f = sp[ref][1] if ref in sp else None
    if not f or f["conditionHp"] > 0:
        return [0, 100, 100, 100, 0, 0, 0, 100, 100, 100, 100, 0, 0]
    pct = lambda k: round(f[k] * 100)
    return [f["physicsDiffence"], pct("maxHpRate"), pct("maxStaminaRate"), pct("equipWeightChangeRate"),
            f["magicDiffence"], f["fireDiffence"], f["thunderDiffence"], pct("registPoizonChangeRate"),
            pct("registIllnessChangeRate"), pct("registBloodChangeRate"), pct("registCurseChangeRate"),
            round(f["changeSuperArmorPoint"]), f["changeMagicSlot"]]


def aux_effects(f, sp):
    """the Aux Effects of a weapon's page (FUN_1402de860): bleed, poison (toxic too), the damage rates against
    demons and saints in %; 0 none. The levels add nothing: ReinforceParamWeapon's spEffectId1-3 are 0 on every row"""
    bleed = poison = 0.0
    for k in range(3):
        e = sp.get(f[f"spEffectBehaviorId{k}"]) if f[f"spEffectBehaviorId{k}"] >= 0 else None
        e = e and e[1]
        if not e or e["disableBlood"]:
            continue
        if e["registBlood"] > 0:
            bleed += e["changeHpRate"] * 10 if e["changeHpRate"] > 0 else e["changeHpPoint"]
        elif e["poizonAttackPower"] > 0 or e["registIllness"] > 0:
            poison += 60 / e["motionInterval"] * e["changeHpPoint"] if e["motionInterval"] > 0 else 0
    rate = lambda v: 0 if abs(v - 1) < 1e-4 else int(v * 100 + 0.5)
    return [int(max(0, bleed) + 0.5), int(max(0, poison) + 0.5), rate(f["antiDemonDamageRate"]), rate(f["antSaintDamageRate"])]


def ways(P):
    """How items are reinforced at a bonfire -> [(material goods ids, counts)] x 16 steps, {item id: its number}. A step is
    in when the item's origin stays the same row (originEquipWep<level>): it changes, or ends, where a blacksmith's
    ascension comes; live DSR 2026-12-29"""
    out, of = [], {}
    for cat, items, levels, origin in ((CAT_WEAPON, "EquipParamWeapon", "ReinforceParamWeapon", "originEquipWep"),
                                       (CAT_PROTECTOR, "EquipParamProtector", "ReinforceParamProtector", "originEquipPro")):
        for i, (_, f) in sorted(P[items].items()):
            chain = [f[origin]] + [f[f"{origin}{k}"] for k in range(1, 16)]
            way = []
            for k in range(16):
                r = P[levels].get(f["reinforceTypeId"] + k + 1) if k < 15 and chain[k] == chain[k + 1] != -1 else None
                m = P["EquipMtrlSetParam"].get(f["materialSetId"] + r[1]["materialSetId"]) if r else None
                if m and m[1]["materialId02"] != -1:
                    raise ValueError(f"item {i}: two materials for one step")
                way.append((m[1]["materialId01"], m[1]["itemNum01"]) if m else (0, 0))
            if any(g for g, _ in way):
                if way not in out:
                    out.append(way)
                of[cat | i] = out.index(way) + 1
    return out, of


# A blacksmith's ascensions by the event flag of its tab (talk scripts, command 49): from and to, as the last three digits
# of the weapon's row (hundreds: the kind, the rest: the level)
ASCENSIONS = {331: (5, 6), 332: (10, 11), 333: (10, 100), 334: (10, 200), 335: (5, 300), 336: (5, 400), 337: (405, 406),
              338: (405, 500), 339: (5, 600), 340: (605, 606), 341: (605, 700), 342: (5, 800), 343: (805, 806),
              344: (805, 900)}


def ascensions(P):
    """-> {(from, to): (material goods id, count)} for ASCENSIONS, [(from item, to item, material)] for the weapons made
    of another one with a boss's soul: every step where originEquipWep<level> changes"""
    out, souls_ = {}, []
    W = P["EquipParamWeapon"]
    for i, (_, f) in sorted(W.items()):
        was = i
        for k in range(16):
            now = f[f"originEquipWep{k or ''}"]
            if now in (was, -1):
                was = now if now != -1 else was
                continue
            was = now
            r = P["ReinforceParamWeapon"][f["reinforceTypeId"] + k][1]
            m = P["EquipMtrlSetParam"].get(f["materialSetId"] + r["materialSetId"])
            if not m or m[1]["materialId01"] <= 0:
                continue
            step, mat = (now % 1000, i % 1000 + k), (m[1]["materialId01"], m[1]["itemNum01"])
            if now // 1000 != i // 1000:
                souls_.append((now, i + k, mat[0]))
            elif step not in ASCENSIONS.values() or out.setdefault(step, mat) != mat:
                raise ValueError(f"weapon {now} -> {i + k}: not one of ASCENSIONS")
    return out, souls_


def invasions(game):
    """the maps' NPC invasion events (MSB type 12): the item works inside the event's region, a sphere in both"""
    out = []
    folder = os.path.join(game, "map", "MapStudio")
    for name in sorted(os.listdir(folder)):
        if not name.endswith(".msb") or name.startswith("m99"):  # (m99: the developers' test maps)
            continue
        msb = souls.msb1(souls.read(os.path.join(folder, name)))
        for e in msb["events"]:
            if e["type"] != 12 or e["activate_goods_id"] <= 0:
                continue
            r = next(r for r in msb["regions"] if r["name"] == e["region"])
            out.append((e["activate_goods_id"], *r["pos"], r["radius"], e["event_flag_id"]))
    return sorted(out)


def goods_tab(f):
    t = f["goodsType"]
    return {1: TAB_KEY, 2: TAB_MATERIAL, 5: TAB_SPELL}.get(t, TAB_CONSUME)


def build(game):
    P = souls.game_params(game)
    msg = {souls.basename(n): souls.fmg(d) for _, n, d in
           souls.bnd3(souls.read(os.path.join(game, "msg", "ENGLISH", "item.msgbnd.dcx")))}
    aux = {CAT_WEAPON | i: aux_effects(f, P["SpEffectParam"]) for i, (_, f) in P["EquipParamWeapon"].items()}
    price = {c | i: (f["basicPrice"], f["fixPrice"]) for c, t in ((CAT_WEAPON, "EquipParamWeapon"),
             (CAT_PROTECTOR, "EquipParamProtector")) for i, (_, f) in P[t].items()}
    rows = []  # (id, sort, name, help, desc, icon, tab, sub, weight, dur, x0, x1, st)

    def text(kind, i, base=None):
        n, h, d = (msg[f"{kind}_name_.fmg"], msg[f"{kind}_description_.fmg"], msg[f"{kind}_long_desc_.fmg"])
        def get(t):
            v = t.get(i)
            return v if v or base is None else t.get(base)
        return get(n) or "", get(h) or "", get(d) or ""

    for i, (_, f) in sorted(P["EquipParamWeapon"].items()):
        # ammunition is weaponCategory 13 (arrows) / 14 (bolts): arrowSlotEquipable / boltSlotEquipable are set on the
        # bows / crossbows (the weapons that use those slots), never on the arrows / bolts themselves
        ammo = {13: 8, 14: 16}.get(f["weaponCategory"], 0)
        slots = ammo or (1 if f["rightHandEquipable"] else 0) | (2 if f["leftHandEquipable"] else 0) | \
            (4 if f["bothHandEquipable"] else 0) | (32 if f["enableMagic"] else 0) | \
            (64 if f["enableSorcery"] else 0) | (128 if f["enableMiracle"] else 0)
        tab = TAB_AMMO if ammo else TAB_WEAPON
        st = [f["attackBasePhysics"], f["attackBaseMagic"], f["attackBaseFire"], f["attackBaseThunder"],
              f["correctStrength"], f["correctAgility"], f["correctMagic"], f["correctFaith"],
              f["properStrength"], f["properAgility"], f["properMagic"], f["properFaith"],
              f["physGuardCutRate"], f["magGuardCutRate"], f["fireGuardCutRate"], f["thunGuardCutRate"]]
        types = (1 if f["isNormalAttackType"] else 0) | (2 if f["isSlashAttackType"] else 0) | \
                (4 if f["isBlowAttackType"] else 0) | (8 if f["isThrustAttackType"] else 0)
        name, hlp, desc = text("Weapon", i, i - i % 1000)
        rows.append((CAT_WEAPON | i, f["sortId"], name, hlp, desc, f["iconId"], tab, f["weaponCategory"],
                     f["weight"], f["durabilityMax"], f["staminaGuardDef"], slots, st, f["reinforceTypeId"],
                     f["correctType"], (f["saWeaponDamage"] & 0xFFFF) | (types << 16) | ((f["guardLevel"] & 0xF) << 24) |
                     ((1 if f["isLuckCorrect"] else 0) << 28)))
    for i, (_, f) in sorted(P["EquipParamProtector"].items()):
        slot = 0 if f["headEquip"] else 1 if f["bodyEquip"] else 2 if f["armEquip"] else 3
        st = [f["defensePhysics"], f["defenseBlow"], f["defenseSlash"], f["defenseThrust"], f["defenseMagic"],
              f["defenseFire"], f["defenseThunder"], f["resistPoison"], f["resistDisease"], f["resistBlood"],
              f["resistCurse"], f["saDurability"]]
        name, hlp, desc = text("Armor", i, i - i % 1000)
        rows.append((CAT_PROTECTOR | i, f["sortId"], name, hlp, desc, f["iconIdM"], TAB_ARMOR,
                     f["protectorCategory"], f["weight"], f["durabilityMax"], 0, slot, st, f["reinforceTypeId"], 0, 0))
    for i, (_, f) in sorted(P["EquipParamAccessory"].items()):
        name, hlp, desc = text("Accessory", i)
        rows.append((CAT_ACCESSORY | i, f["sortId"], name, hlp, desc, f["iconId"], TAB_RING,
                     f["accessoryCategory"], f["weight"], 0, int(bool(f["isEquipOutBrake"])), 0,
                     ring_stats(P["SpEffectParam"], f["refId"]), 0, 0, 0))
    magic = P["Magic"]
    for i, (_, f) in sorted(P["EquipParamGoods"].items()):
        st = [f["consumeHeroPoint"], f["goodsUseAnim"], f["refId"], f["opmeMenuType"], f["maxNum"]]
        if f["goodsType"] == 5 and f["magicId"] in magic:
            m = magic[f["magicId"]][1]
            st += [m["slotLength"], m["requirementIntellect"], m["requirementFaith"], m["maxQuantity"],
                   m["ezStateBehaviorType"]]
        sp = P["SpEffectParam"].get(f["refId"]) if f["refCategory"] == 2 else None
        if sp and sp[1]["soul"] > 0:  # soul items: SpEffectParam.soul souls on use
            st = (st + [0] * 16)[:16]
            st[9], st[10] = s16(sp[1]["soul"] & 0xFFFF), s16(sp[1]["soul"] >> 16)
        if sp and sp[1]["changeHpPoint"] < 0:  # healing items: -changeHpPoint of refId (Estus 201: SpEffect 3020, 300)
            st = (st + [0] * 16)[:16]
            st[12] = min(-sp[1]["changeHpPoint"], 0x7FFF)
        if sp and sp[1]["heroPointDamage"]:  # humanity items: SpEffectParam.heroPointDamage (-1 Humanity, -2 Twin)
            st = (st + [0] * 16)[:16]
            st[11] = sp[1]["heroPointDamage"]
        name, hlp, desc = text("Item", i)
        if f["goodsType"] == 5 and msg["Magic_name_.fmg"].get(f["magicId"]):
            name, hlp, desc = text("Magic", f["magicId"])  # (the lists say "Force", not "Miracle: Force": live DSR)
        rows.append((CAT_GOODS | i, f["sortId"], name, hlp, desc, f["iconId"], goods_tab(f), f["goodsType"],
                     f["weight"], 0, 0, goods_flags(f), st, 0, 0, 0))
    rows.sort(key=lambda r: r[0])

    # items.bin
    goods = [(i, f) for i, (_, f) in sorted(P["EquipParamGoods"].items())]
    ammo = [(i, 999) for i, (_, f) in sorted(P["EquipParamWeapon"].items())
            if f["weaponCategory"] in (13, 14)]  # a stack holds 999 (live DSR 2026-12-29)
    # per base weapon (infusions / upgrades share these): the motion sets the anim resolver needs at run time
    # (FUN_140325f70: spAtkcategory set, else wepmotionCategory set; the locomotion set wepmotionOneHandId /
    # BothHandId), the variation (BehaviorParam_PC ids), weapon category, the bow / ammo flags (isDragonSlayer: a
    # greatbow takes only great arrows), bowDistRate, the guard set (ESD f278) and the weapon model (WP_A_<model>)
    wepn = []
    for i, (_, f) in sorted(P["EquipParamWeapon"].items()):
        if i % 1000:
            continue
        cast = f["enableMagic"] or f["enableSorcery"] or f["enableMiracle"] or f["enableVowMagic"]
        flags = (1 if f["isDragonSlayer"] else 0) | (2 if f["arrowSlotEquipable"] else 0) | \
            (4 if f["boltSlotEquipable"] else 0) | (8 if f["enableGuard"] else 0) | \
            (16 if f["enableParry"] else 0) | (32 if cast else 0)
        wepn.append(struct.pack("<I4BHBBbBHHBBBxxx", i, f["wepmotionCategory"] & 0xFF, f["wepmotionOneHandId"] & 0xFF,
                                f["wepmotionBothHandId"] & 0xFF, f["spAtkcategory"] & 0xFF,
                                f["behaviorVariationId"] & 0xFFFF, f["weaponCategory"] & 0xFF, flags,
                                max(-128, min(127, f["bowDistRate"])), f["guardmotionCategory"] & 0xFF,
                                f["equipModelId"] & 0xFFFF, max(0, f["durabilityMax"]) & 0xFFFF,
                                f["isDurabilityDivergence"] & 0xFF,
                                max(0, min(255, round(f["weaponWeightRate"] * 100))),
                                f["throwAtkRate"]))
    rein = []
    for i, (_, f) in sorted(P["ReinforceParamWeapon"].items()):
        k = lambda n: min(0xFFFF, max(0, int(round(f[n] * 1000))))
        rein.append(struct.pack("<I13Hxx", i, k("physicsAtkRate"), k("magicAtkRate"), k("fireAtkRate"),
                                k("thunderAtkRate"), k("correctStrengthRate"), k("correctAgilityRate"),
                                k("correctMagicRate"), k("correctFaithRate"), k("physicsGuardCutRate"),
                                k("magicGuardCutRate"), k("fireGuardCutRate"), k("thunderGuardCutRate"),
                                k("staminaGuardDefRate")))
    armour = [struct.pack("<I11Hxx", i, *(int(round(f[n] * 1000)) for n in (
        "physicsDefRate", "magicDefRate", "fireDefRate", "thunderDefRate", "blowDefRate", "slashDefRate", "thrustDefRate",
        "resistPoisonRate", "resistDiseaseRate", "resistBloodRate", "resistCurseRate")))
        for i, (_, f) in sorted(P["ReinforceParamProtector"].items())]
    forge, forge_of = ways(P)
    steps, _ = ascensions(P)
    no_repair = {CAT_WEAPON | i for i, (_, f) in P["EquipParamWeapon"].items() if f["disableRepair"]}
    order = sorted(rows, key=lambda r: (r[6], r[1] & 0xFFFFFFFF, r[0]))
    place_of = {r[0]: k for k, r in enumerate(order)}
    infused = lambda r: r[0] >> 28 == CAT_WEAPON >> 28 and r[0] % 1000 > 0
    order.sort(key=lambda r: (r[6], 2 if not r[2] else int(infused(r)), place_of[r[0]]))
    card_of = {r[0]: k for k, r in enumerate(order)}
    if len(order) > 2048:
        raise ValueError(f"{len(order)} items: IDX holds 2048")
    slots = lambda r: r[11] & 31 if r[0] >> 28 == CAT_WEAPON else r[11] if r[0] >> 28 == CAT_PROTECTOR >> 28 else 0
    items = chunkfile.pack(b"ITEM", [
        (b"GOOD", 2, b"".join(struct.pack("<IHBBHBxI", i, min(f["maxNum"], 0xFFFF), f["goodsType"], goods_flags(f),
                                          goods_rules(f), f["goodsUseAnim"], max(0, f["yesNoDialogMessageId"]))
                              for i, f in goods)),
        (b"INVA", 1, b"".join(struct.pack("<I4fi", *v) for v in invasions(game))),
        (b"AMMO", 1, b"".join(struct.pack("<IHH", i, m, 0) for i, m in ammo)),
        (b"IDX ", 2, b"".join(struct.pack("<2I", r[0], card_of[r[0]] | place_of[r[0]] << 11 | r[6] << 22 | slots(r) << 25)
                              for r in rows)),
        (b"REIN", 2, b"".join(rein)),
        (b"REIP", 1, b"".join(armour)),
        (b"FORG", 1, b"".join(struct.pack("<16H16B", *[g for g, _ in w], *[n for _, n in w]) for w in forge)),
        (b"FKND", 1, bytes(forge_of.get(r[0], 0) | (128 if r[0] in no_repair else 0) for r in rows)),
        (b"ASCD", 1, b"".join(struct.pack("<4H", *step, *steps[step]) for step in ASCENSIONS.values())),
        (b"WEPN", 3, b"".join(wepn))])

    # cards.bin + desc.bin
    desc, cards, icon_of = bytearray(), bytearray(), {}
    icon = icon_reader(game)
    for (iid, sort, name, hlp, dsc, ic, tab, sub, weight, dur, x0, x1, st, _rt, x3, x4) in order:
        nb, hb, db = (ascii_text(t) + b"\0" for t in (name, hlp, dsc))
        if len(desc) % DESC_BLOCK + len(db) > DESC_BLOCK:
            desc += bytes(-len(desc) % DESC_BLOCK)
        toff = len(desc)
        desc += db
        st = (list(st) + [0] * 16)[:16]
        if len(nb) + len(hb) > TEXT_BYTES:
            raise ValueError(f"item {iid:#x}: name + help line {len(nb) + len(hb)} B, a card holds {TEXT_BYTES}")
        if ic not in icon_of:
            icon_of[ic] = icon(ic)
        buy, fix = price.get(iid, (0, 0))
        body = struct.pack("<3I2H2HHBBHH4H16hI", iid, sort & 0xFFFFFFFF, toff, len(nb), buy, fix,
                           min(len(db), 0xFFFF), ic & 0xFFFF, tab, sub & 0xFF, min(int(round(weight * 100)), 0xFFFF),
                           min(dur, 0xFFFF), x0 & 0xFFFF, x1 & 0xFFFF, _rt & 0xFFFF, x3 & 0xFFFF,
                           *[i16(v) for v in st], x4 & 0xFFFFFFFF)
        body += (nb + hb).ljust(TEXT_BYTES, b"\0") + struct.pack("<4H", *aux.get(iid, (0,) * 4)) + icon_of[ic]
        assert len(body) == CARD_BYTES and not CARD_BYTES % 64
        cards += body
    cards = chunkfile.pack(b"CARD", [(b"CHDR", 1, struct.pack("<4I", len(order), CARD_BYTES, ICON, 0)),
                                     (b"CARD", 3, cards, 64)])
    desc += bytes(-len(desc) % DESC_BLOCK)
    desc = chunkfile.pack(b"DESC", [(b"TEXT", 2, desc, 64)])
    return order, bytes(items), bytes(cards), bytes(desc), icon_of


def icon_cell(img):
    """ICON x ICON RGBA -> 16 RGB5A1 colours + PSMT4 pixels (low nibble left). Integer k-means over colour x alpha and
    alpha, so every platform gives the same bytes (TECH_DEBT build-7)."""
    import numpy as np
    a = np.asarray(img.convert("RGBA")).reshape(-1, 4).astype(np.int64)
    lv = np.where(a[:, 3] >= ALPHA_FULL, 255, np.where(a[:, 3] >= ALPHA_HALF, 128, 0))
    w = np.concatenate([a[:, :3] * lv[:, None] // 255, lv[:, None]], axis=1)
    u = np.unique(w, axis=0)
    u = u[np.argsort(u.sum(1), kind="stable")]
    c = u[np.arange(ICON_COLOURS) * (len(u) - 1) // (ICON_COLOURS - 1)] if len(u) > ICON_COLOURS else u
    near = lambda: ((w[:, None] - c[None]) ** 2).sum(2).argmin(1)
    if len(u) > ICON_COLOURS:
        for _ in range(12):
            l = near()
            c = np.array([(w[l == j].sum(0) + (l == j).sum() // 2) // (l == j).sum() if (l == j).any() else c[j]
                          for j in range(ICON_COLOURS)])
    l = near()
    clut = []
    for r, g, b, al in c.tolist():
        if al < 64:
            clut.append(0)
            continue
        full = al >= 192
        q = [min(31, (v * 255 // al + 4) >> 3) for v in (r, g, b)]
        if not full and not any(q):
            q = [1, 1, 1]  # (colour 0 with the bit clear is transparent)
        clut.append(q[0] | q[1] << 5 | q[2] << 10 | (0x8000 if full else 0))
    clut += [0] * (ICON_COLOURS - len(clut))
    return struct.pack(f"<{ICON_COLOURS}H", *clut) + (l[0::2] | l[1::2] << 4).astype(np.uint8).tobytes()


def icon_reader(game):
    """icon id -> its cell (icon_cell); an id without a picture gives an empty one"""
    from PIL import Image
    import export_menu as em
    cells = em.icon_cells(souls.read(os.path.join(game, "menu", "menu.drb.dcx")))
    sheets = {}

    def get(i):
        if not 0 <= i < 0xFFFF:
            return bytes(2 * ICON_COLOURS + ICON * ICON // 2)
        try:
            img = em.icon_image(game, sheets, cells, i)
        except (KeyError, IndexError):
            return bytes(2 * ICON_COLOURS + ICON * ICON // 2)
        return icon_cell(resample.resize(img, (ICON, ICON), Image.LANCZOS) if img.size != (ICON, ICON) else img)
    return get


def preview(path, cells):
    from PIL import Image
    cols = 32
    sheet = Image.new("RGBA", (cols * ICON, ((len(cells) + cols - 1) // cols) * ICON), (40, 40, 40, 255))
    for k, cell in enumerate(cells):
        clut = struct.unpack_from(f"<{ICON_COLOURS}H", cell)
        rgba = [((c & 31) << 3, (c >> 5 & 31) << 3, (c >> 10 & 31) << 3, 255 if c >> 15 else 128 if c else 0) for c in clut]
        img = Image.new("RGBA", (ICON, ICON))
        img.putdata([rgba[v] for b in cell[2 * ICON_COLOURS:] for v in (b & 15, b >> 4)])
        sheet.alpha_composite(img, ((k % cols) * ICON, (k // cols) * ICON))
    sheet.save(path)


def main():
    game, out = sys.argv[1], sys.argv[2]
    os.makedirs(out, exist_ok=True)
    order, items, cards, desc, icon_of = build(game)
    if "--icons-preview" in sys.argv:
        preview(sys.argv[sys.argv.index("--icons-preview") + 1], [icon_of[k] for k in sorted(icon_of)])
    for name, data in (("items.bin", items), ("cards.bin", cards), ("desc.bin", desc)):
        with open(os.path.join(out, name), "wb") as f:
            f.write(data)
    print(f"items: {len(order)} items, {len(icon_of)} icons, items.bin {len(items)} B (resident), cards.bin "
          f"{len(cards)} B ({CARD_BYTES} each), desc.bin {len(desc)} B")


if __name__ == "__main__":
    main()
