"""Export what the HP / damage core (ps2/proto/src/combat.c) needs into combat.gd (tools/gamedata.py; packed into
c0000.pak, layout in the committed src/combat_data.h):
Warrior stats and equip weight, the start weapon's attack values (before the first chrstat recalc), CalcCorrectGraph
rows (stat scaling, max HP), the c0000 skeleton parents and the weapon bones, the common BehaviorParam_PC rows, the
player's throws, the weapon trail's look, and the debug dummy's NpcParam row. Every weapon's own data (its anims'
attack windows and trails, its variation's BehaviorParam_PC / AtkParam_Pc rows, its model's hit dummies) is in
weapons.pak (tools/export_weapons.py: VariationRows of this header's layout).
Usage: export_combat.py <game dir> <out.gd>"""
import os, struct, sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gamedata, souls, havok_anim, havok_ragdoll, weapon_moves
from gamedata import FLOAT, INT, S8, S16, U8, Ptr, Struct

WARRIOR = 3000
# Where a weapon is attached: a dummy poly of c0000.flver per wepmotionCategory, hand and hold (exe 0x141372cb0, rows of
# 8 bytes: left away / one-handed / two-handed, right the same; accessors FUN_1405330a0 / 0e0 / 120; row = category - 19
# for 20..48, else row 0). FUN_140206590 puts the weapon there each frame by the hold style (ChrAsm+8: 1 both in hand; 3
# the right two-handed, the left away on the back or the hip; 2 the mirror; 0 both away). Live DSR (2026-12-27, 12 left
# weapons in both grips): these points
ATTACH_ROW = {  # category (0: every other): (left away, one-handed, two-handed), (right ...)
    0: ((30, 21, 21), (30, 20, 24)), **{c: ((31, 21, 24), (30, 20, 24)) for c in (*range(20, 25), *range(27, 32), 33, 34)},
    **{c: ((36, 21, 24), (35, 20, 24)) for c in (25, 26, 32)}, 35: ((36, 21, 24), (37, 20, 24)),
    **{c: ((38, 21, 24), (37, 20, 24)) for c in range(36, 41)}, 41: ((50, 21, 24), (49, 20, 24)),
    42: ((28, 27, 27), (29, 20, 20)), 43: ((52, 21, 24), (51, 20, 24)), 44: ((40, 19, 21), (40, 18, 21)),
    45: ((40, 21, 21), (40, 20, 21)), 46: ((39, 21, 24), (41, 20, 24)), 47: ((34, 23, 25), (33, 22, 25)),
    48: ((48, 23, 25), (47, 22, 25))}
ATTACH_CAT0, ATTACH_ROWS = 19, 30
QUIVER_DUMMY = 42  # the ammo models, arrows and bolts alike (FUN_140533160; live DSR)
DUMMY_NPC = 206000  # NpcParam: Depths ghoul (sword) - HP 203, def_phys 71, no poise: the debug dummy target
GRAPH_ROWS = (100, 150, 113, 102, 110, 111, 112)  # CalcCorrectGraph rows used besides the weapon's correctType: 100 = max HP
# 102 = base defence from the stat sums of FUN_1402dc850 (FUN_1402dbda0, src/chrstat.c), 110 / 111 / 112 = poison /
# toxic resist at RES and bleed resist at END (FUN_1402dddd0 types 0-2, src/chrstat.c),
# (FUN_1402df9a0), 150 = bonfire Estus refill by kindle points (回復スポットの最大補充数; FUN_1407a41b0, step lookup,
# src/bonfire.c), 113 = curse resist base at min(humanity, 99) (FUN_1402dddd0 resist type 3, src/menu.c)


# KnockBackParam sizes by AtkParam dmgLevel 0..7 (ASSUMED order: none / small / medium / large / blow / push /
# uppercut / strike; src/combat.c combat_knock)
KNOCK_KINDS = ("Min", "S", "M", "L", "BlowS", "Push", "Uppercut", "Strike")
SK_BONES_MAX = 256  # world[] in combat.c is sized by this; the loader refuses a skeleton with more bones

HIT = Struct("AtkHit", [("r", FLOAT), ("dp1", S16), ("dp2", S16), ("type", S8), ("pad", S8, 3)],
             "radius, dummy poly 1, dummy poly 2 (a sphere when both are the same), AtkParam hit<n>_hitType (0 the "
             "blade, 2 the hilt / handle; the attack's core takes either)")
ATKROW = Struct("AtkRow", [("id", INT), ("phys_corr", INT), ("sa_corr", INT), ("dmg_level", INT), ("nhit", INT),
                           ("hit", HIT, 4), ("attr", INT), ("mag_corr", INT), ("fire_corr", INT), ("thun_corr", INT),
                           ("hit_stop", FLOAT), ("knock", FLOAT), ("src", INT), ("base", INT, 4),
                           ("stam", INT)],
                "AtkParam_Pc row, sorted by id: atkPhysCorrection, atkSuperArmorCorrection, dmgLevel, hit shapes, "
                "atkAttribute (1 slash, 2 blow, 3 thrust, else untyped), atkMag / Fire / ThunCorrection, "
                "hitStopTime, knockbackDist, hitSourceType (0 the weapon's dummy polys, 1 the body's); base: atkPhys / "
                "Mag / Fire / Thun (a bullet's own attack: the Dragonslayer Spear's lightning), stam: atkStam")
ATTACH = Struct("WeaponAttach", [("id", S16), ("bone", S16), ("f", FLOAT, 12)],
                "a point a weapon is attached to: the dummy poly, its skeleton bone, and an exported weapon model's frame "
                "in that bone's space (an M34: rotation rows, translation)")
BODYDUMMY = Struct("BodyDummy", [("id", S16), ("bone", S16), ("p", FLOAT, 3)],
                   "a dummy poly of the player's body (c0000.flver), sorted by id (the first of an id): the skeleton bone "
                   "it follows (-1 the character's placement) and its position in that bone's bind space")
RAG = Struct("PlayerRag", [("bone", S16), ("parent", S16), ("a", FLOAT, 3), ("b", FLOAT, 3), ("ba", FLOAT, 3),
                           ("bb", FLOAT, 3), ("radius", FLOAT), ("mass", FLOAT), ("q", FLOAT, 4), ("t", FLOAT, 3),
                           ("piv_c", FLOAT, 3), ("piv_p", FLOAT, 3), ("axis_c", FLOAT, 3), ("axis_p", FLOAT, 3),
                           ("cone", FLOAT), ("twist_min", FLOAT), ("twist_max", FLOAT), ("part", S16), ("pad", S16)],
             "one of c0000.hkx's ragdoll bodies, laid out as src/ragdoll.h's RagBody (export_chr.py ragdoll_blob): the "
             "player's hit capsules, on its drawn pose (DSR casts an enemy's attack shapes against them)")
KNOCK = Struct("KnockRow", [("cont", FLOAT, 8), ("dec", FLOAT, 8)],
               "KnockBackParam row: keep-speed and slow-down time (s) per reaction size, in the order of KNOCK_KINDS")
THROW = Struct("ThrowRow", [("def_chr", INT), ("dist", FLOAT), ("ang_min", FLOAT), ("ang_max", FLOAT), ("type", INT),
                            ("atk_anim", INT), ("def_anim", INT)],
               "ThrowParam row of the player (AtkChrId 0): DefChrId (0 = any), Dist, DiffAngMin / Max (deg, between the "
               "two facings), throwType (0 backstab, 8 riposte), atkAnimId (on the right weapon's motion), defAnimId")
GRAPH = Struct("GraphRow", [("id", INT), ("g", FLOAT, 15)],
               "CalcCorrectGraph row: id, stageMaxVal[5], stageMaxGrowVal[5], adjPt_maxGrowVal[5]")
BEHAV = Struct("BehaviorRow", [("id", INT), ("ref_id", INT), ("stamina", S16), ("ref_type", S16), ("mp", S16),
                                ("pad", S16)],
               "BehaviorParam_PC row, sorted by id: 100000000 + behaviorVariationId x 1000 + BehaviorJudgeID (a common "
               "row: the judge alone); refId (AtkParam_Pc row, or Bullet row for refType 1), stamina, refType, mp (a "
               "weapon special's durability cost: live DSR, the Drake Sword's 30 per shockwave)")
BULLET = Struct("BulletRow", [
    ("id", INT), ("atk", INT), ("sfx", INT), ("sfx_hit", INT), ("life", FLOAT), ("dist", FLOAT), ("grav_in", FLOAT),
    ("grav_out", FLOAT), ("v0", FLOAT), ("acc_in", FLOAT), ("acc_out", FLOAT), ("vmax", FLOAT), ("vmin", FLOAT),
    ("acc_time", FLOAT), ("r0", FLOAT), ("r1", FLOAT), ("spread", FLOAT), ("rehit", FLOAT), ("sp_shooter", INT),
    ("child", INT), ("sp", INT), ("num", S16), ("ang", S16), ("ang_iv", S16), ("pitch", S16), ("lock_ang", S16),
    ("launch", S16), ("follow", S8), ("emit", S8), ("pen", S8), ("pen_map", S8), ("both", S8), ("shared", S8),
    ("attach", S8), ("pad", S8), ("model", INT), ("model_scale", FLOAT, 3), ("tr_time", FLOAT), ("tr_w", FLOAT, 2),
    ("tr_rgba", INT, 4)],
    "Bullet row, sorted by id: atkId_Bullet (AtkParam_Pc), sfxId_Bullet / Hit, life (s, -1 endless), dist (m: past it "
    "the out-of-range gravity / accel), gravityIn / OutRange, initVellocity, accelIn / OutRange, max / minVellocity, "
    "accelTime, hitRadius, hitRadiusMax (-1 = hitRadius), spreadTime, dmgHitRecordLifeTime (s a target stays hit, <= 0 "
    "for good), spEffectIDForShooter, HitBulletID (the bullet it spawns, -1 none), spEffectId0, numShoot, shootAngle, "
    "shootAngleInterval, shootAngleXZ (deg above the horizontal), lockShootLimitAng, launchConditionType, FollowType, "
    "EmittePosType, isPenetrate, isPenetrateMap, isHitBothTeam, isUseSharedHitList, attachEffectType; model: the "
    "weapons.pak model its sfxId_Bullet effect draws (10000 + the effect model's id: the arrow, the bolt; 0 none) and "
    "its scale; its tracer (FFX action 40): TrailMaxTime (s, 0 none), Scale1Y / Scale2Y (the width at the head / the "
    "tail, x BULLET_TRAIL_W in src/bullet.c), colour 0..0x80")
SPROW = Struct("SpRow", [("id", INT), ("time", FLOAT), ("atk_rate", FLOAT, 4), ("flick", INT), ("state", INT),
                         ("targets", INT), ("dmg_lv", S8, 12)],
               "SpEffectParam row a weapon special's bullet puts on (spEffectIDForShooter / spEffectId0), sorted by id: "
               "effectEndurance (s, -1 for good), physics / magic / fire / thunderAttackPowerRate, defFlickPower, "
               "stateInfo, effectTarget flags (1 self, 2 friend, 4 enemy), dmgLv_S .. dmgLv_Breath at [1..11] (the "
               "damage level that level n is replaced by, 0 kept)")
VARROWS = Struct("VariationRows", [("rows", Ptr(BEHAV)), ("nrows", INT), ("atk", Ptr(ATKROW)),
                                   ("natk", INT), ("bullets", Ptr(BULLET)), ("nbullets", INT), ("sp", Ptr(SPROW)),
                                   ("nsp", INT)],
                 "a behaviorVariationId's rows (weapons.pak v<variation> chunk VROW, tools/export_weapons.py: a "
                 "gamedata blob of this header's layout): its BehaviorParam_PC rows, the AtkParam_Pc rows they name, "
                 "the Bullet rows its refType-1 rows name with the bullets those spawn (HitBulletID), whose AtkParam_Pc "
                 "rows are in atk too, and the SpEffectParam rows the bullets put on")
RECORD = Struct("CombatData", [
    ("pl_vit", INT), ("pl_str", INT), ("pl_dex", INT), ("pl_end", INT), ("pl_equip_weight", FLOAT),
    ("wep_atk_phys", INT), ("wep_correct_str", FLOAT), ("wep_correct_dex", FLOAT), ("wep_req_str", INT),
    ("wep_req_dex", INT), ("wep_poise_dmg", INT), ("graph_weapon", FLOAT, 15)] +
    [(f"graph_{rid}", FLOAT, 15) for rid in GRAPH_ROWS] + [
    ("sk_bones", INT), ("sk_parent", Ptr(S8)), ("dummy_hp", INT), ("dummy_def_phys", INT),
    ("dummy_radius", FLOAT), ("dummy_height", FLOAT), ("dummy_poise", INT), ("graphs", Ptr(GRAPH)), ("ngraphs", INT),
    ("sk_spine", INT), ("throws", Ptr(THROW)), ("nthrows", INT), ("knock_rows", KNOCK, 2),
    ("trail_time", FLOAT), ("trail_rgba", INT, 4), ("behaviors", Ptr(BEHAV)), ("nbehaviors", INT),
    ("body_dummies", Ptr(BODYDUMMY)), ("nbody_dummies", INT), ("rag", Ptr(RAG)), ("nrag", INT),
    ("attach", Ptr(ATTACH)), ("nattach", INT), ("attach_row", U8, ATTACH_ROWS * 6),
    ("attach_quiver", INT)],
    "Warrior stats + start equip weight, the start weapon's values (before the first chrstat recalc), CalcCorrectGraph "
    "rows (stageMaxVal[5], stageMaxGrowVal[5], adjPt_maxGrowVal[5]; graph_weapon = the weapon's correctType), c0000 "
    f"skeleton, debug dummy (NpcParam {DUMMY_NPC}), every CalcCorrectGraph row a weapon correctType names (sorted by "
    "id), the weapon trail's FFX tracer values (lifetime s, colour 0..0x80), the common BehaviorParam_PC rows, the "
    "body's dummy polys (the kick's foot: AtkParam_Pc hitSourceType 1), the weapons' attach points; attach_row: indices into attach, "
    "[row][right, left][away, one-handed, two-handed], row = wepmotionCategory - ATTACH_CAT0, 0 out of range; attach_quiver: the quivers'")


def behavior_value(beh, k):
    return {"id": k, "ref_id": beh[k][1]["refId"], "stamina": beh[k][1]["stamina"], "ref_type": beh[k][1]["refType"],
            "mp": beh[k][1]["mp"], "pad": 0}


def bullet_chain(bl, root):
    """the Bullet rows a refType-1 behaviour row's bullet reaches: itself and its HitBulletID chain"""
    out, b = [], root
    while b > 0 and b in bl and b not in out:
        out.append(b)
        b = bl[b][1]["HitBulletID"]
    return out


def bullet_value(bl, k, model=None):
    """a Bullet row's BulletRow value (model: (key, scale, tracer) of its effect, export_weapons.bullet_models)"""
    r3 = lambda v: round(v, 4)  # noqa: E731
    b = bl[k][1]
    return {"id": k, "atk": b["atkId_Bullet"], "sfx": b["sfxId_Bullet"], "sfx_hit": b["sfxId_Hit"], "life": r3(b["life"]),
            "dist": r3(b["dist"]), "grav_in": r3(b["gravityInRange"]), "grav_out": r3(b["gravityOutRange"]),
            "v0": r3(b["initVellocity"]), "acc_in": r3(b["accelInRange"]), "acc_out": r3(b["accelOutRange"]),
            "vmax": r3(b["maxVellocity"]), "vmin": r3(b["minVellocity"]), "acc_time": r3(b["accelTime"]),
            "r0": r3(b["hitRadius"]), "r1": r3(b["hitRadiusMax"]), "spread": r3(b["spreadTime"]),
            "rehit": r3(b["dmgHitRecordLifeTime"]), "sp_shooter": b["spEffectIDForShooter"], "child": b["HitBulletID"],
            "sp": b["spEffectId0"], "num": b["numShoot"], "ang": b["shootAngle"], "ang_iv": b["shootAngleInterval"],
            "pitch": b["shootAngleXZ"], "lock_ang": b["lockShootLimitAng"], "launch": b["launchConditionType"],
            "follow": b["FollowType"], "emit": b["EmittePosType"], "pen": min(127, b["isPenetrate"]),
            "pen_map": b["isPenetrateMap"], "both": b["isHitBothTeam"], "shared": b["isUseSharedHitList"],
            "attach": b["attachEffectType"], "pad": 0, "model": model[0] if model else 0,
            "model_scale": list(model[1]) if model else [1, 1, 1],
            "tr_time": model[2][0] if model and model[2] else 0, "tr_w": list(model[2][1]) if model and model[2]
            else [0, 0], "tr_rgba": list(model[2][2]) if model and model[2] else [0, 0, 0, 0]}


DMG_LV = ("S", "M", "L", "BlowM", "Push", "Strike", "BlowS", "Min", "Uppercut", "BlowLL", "Breath")  # dmgLv_* 1..11


def sp_value(sp, k):
    """a SpEffectParam row's SpRow value (k None: an empty row)"""
    if k is None:
        return {"id": -1, "time": 0, "atk_rate": [1, 1, 1, 1], "flick": 0, "state": 0, "targets": 0, "dmg_lv": [0] * 12}
    s = sp[k][1]
    return {"id": k, "time": round(s["effectEndurance"], 3),
            "atk_rate": [round(s[f"{e}AttackPowerRate"], 4) for e in ("physics", "magic", "fire", "thunder")],
            "flick": s["defFlickPower"], "state": s["stateInfo"],
            "targets": (1 if s["effectTargetSelf"] else 0) | (2 if s["effectTargetFriend"] else 0) |
                       (4 if s["effectTargetEnemy"] else 0),
            "dmg_lv": [0] + [s[f"dmgLv_{n}"] for n in DMG_LV]}


def bullet_empty():
    return {k: 0 for k, *_ in BULLET.fields} | {"id": -1, "model_scale": [1, 1, 1], "tr_w": [0, 0],
                                                "tr_rgba": [0, 0, 0, 0]}


def atk_value(atk, rid):
    """an AtkParam_Pc row's AtkRow value (rid None: an empty row)"""
    r3 = lambda v: round(v, 3)  # noqa: E731
    if rid is None:
        return {"id": -1, "phys_corr": 0, "sa_corr": 0, "dmg_level": 0, "nhit": 0,
                "hit": [{"r": 0, "dp1": 0, "dp2": 0, "type": 0, "pad": [0, 0, 0]}] * 4,
                "attr": 0, "mag_corr": 0, "fire_corr": 0, "thun_corr": 0, "hit_stop": 0, "knock": 0, "src": 0,
                "base": [0, 0, 0, 0], "stam": 0}
    a = atk[rid][1]
    hits = [(a[f"hit{h}_Radius"], a[f"hit{h}_DmyPoly1"], a[f"hit{h}_DmyPoly2"], a[f"hit{h}_hitType"]) for h in range(4)]
    hits = [(r, d1, d2 if d2 >= 0 else d1, t) for r, d1, d2, t in hits if r > 0 and d1 >= 0]
    return {"id": rid, "phys_corr": a["atkPhysCorrection"], "sa_corr": a["atkSuperArmorCorrection"],
            "dmg_level": a["dmgLevel"], "nhit": len(hits),
            "hit": [{"r": r3(r), "dp1": d1, "dp2": d2, "type": t, "pad": [0, 0, 0]} for r, d1, d2, t in hits] +
                   [{"r": 0, "dp1": 0, "dp2": 0, "type": 0, "pad": [0, 0, 0]}] * (4 - len(hits)),
            "attr": a["atkAttribute"], "mag_corr": a["atkMagCorrection"], "fire_corr": a["atkFireCorrection"],
            "thun_corr": a["atkThunCorrection"], "hit_stop": r3(a["hitStopTime"]), "knock": r3(a["knockbackDist"]),
            "src": a["hitSourceType"], "base": [a["atkPhys"], a["atkMag"], a["atkFire"], a["atkThun"]],
            "stam": a["atkStam"]}


TAE_BLADE = 118  # SpawnFFX_Blade (DSAnimStudio TAE.Template.DS1.xml)
TRAIL_GAIN = 16.0  # ASSUMED: the tracer's ColorA x ColorModA (0.137 x 0.2 for 250) as a GS add is ~7 / 255, invisible;
# DSR's blend mode 4 in HDR plus the tone map shows a white arc. In PCSX2, 8x read as a faint grey band at Firelink and
# 24x as near-white; 16x is a clearly visible light streak (TECH_DEBT fx-16: compare with a DSR capture)


def tracer(game, fx_ids):
    """(TrailMaxTime s, [r, g, b, a] 0..0x80) of the first tracer (action 40) in the given effects (CommonEffects),
    or the defaults (0.3 s, faint white) when there is none"""
    import export_effects, ffx
    lib = export_effects.Library(game, "m10_02_00_00")
    for fid in fx_ids:
        e = lib.effect(fid)
        for d in (e.datas.values() if e else ()):
            if d.get("sub") != 40:
                continue
            def val(k, dflt=1.0):
                f = export_effects._f(d, k)
                if f is not None:
                    v = ffx.field_eval(f, 0.0)
                    return v[0] if isinstance(v, list) else v
                v = d.get(k)
                return v if isinstance(v, (int, float)) else dflt
            a = val("ColorA") * val("ColorModA") * val("ColorModMult") * TRAIL_GAIN
            rgb = [min(0x80, round(0x80 * val(f"Color{c}") * val(f"ColorMod{c}"))) for c in "RGB"]
            return round(float(val("TrailMaxTime", 0.3)), 3), rgb + [min(0x80, round(0x80 * a))]
    return 0.3, [0x80, 0x80, 0x80, 28]


def HEADER():
    names = ["PL_VIT", "PL_STR", "PL_DEX", "PL_END", "PL_EQUIP_WEIGHT", "WEP_ATK_PHYS", "WEP_CORRECT_STR",
             "WEP_CORRECT_DEX", "WEP_REQ_STR", "WEP_REQ_DEX", "WEP_POISE_DMG", "SK_BONES",
             "DUMMY_HP", "DUMMY_DEF_PHYS", "DUMMY_RADIUS", "DUMMY_HEIGHT", "DUMMY_POISE", "SK_SPINE"]
    macros = [f"#define {m} (combat_data->{m.lower()})" for m in names]
    macros += ["#define NGRAPHS (combat_data->ngraphs)", "#define NTHROWS (combat_data->nthrows)",
               "#define NBEHAVIORS (combat_data->nbehaviors)",
               "#define NBODY_DUMMIES (combat_data->nbody_dummies)", "#define NPLAYER_RAG (combat_data->nrag)"]
    macros += [f"#define {a} (combat_data->{a})" for a in
               ["graph_weapon"] + [f"graph_{rid}" for rid in GRAPH_ROWS] + ["sk_parent", "graphs", "throws", "knock_rows",
                "trail_time", "trail_rgba", "behaviors", "body_dummies"]]
    return gamedata.header("combat", [HIT, ATKROW, ATTACH, BODYDUMMY, RAG, GRAPH, THROW, KNOCK, BEHAV, BULLET, SPROW, VARROWS, RECORD], RECORD,
                           ([f"#define SK_BONES_MAX {SK_BONES_MAX}  /* cap for arrays sized by the skeleton */",
                            f"#define ATTACH_CAT0 {ATTACH_CAT0}", f"#define ATTACH_ROWS {ATTACH_ROWS}"], macros))


def body_dummies(game, names):
    """c0000.flver's dummy polys as BodyDummy values: each is placed in model space (its parent: an origin holder node,
    Model_Dmy) and follows its attach bone (FLVER dummy +0x1C ref id, +0x1E parent, +0x2C attach), here a skeleton
    bone by name; its position is kept in that bone's bind space (export_model.to_local: as the skinned body's vertices,
    unflipped), or model space for attach -1 (the throw / parry dummies 11-13, 131)"""
    import export_model
    files = {souls.basename(n): d for _, n, d in souls.bnd3(souls.read(f"{game}/chr/c0000.chrbnd.dcx"))}
    fb = files["c0000.flver"]
    F = souls.flver(fb)
    bw = export_model.bind_world(F["bones"])
    out = {}
    for i in range(struct.unpack_from("<i", fb, 0x14)[0]):
        o = 0x80 + 0x40 * i
        ref, parent = struct.unpack_from("<hh", fb, o + 0x1C)
        attach = struct.unpack_from("<h", fb, o + 0x2C)[0]
        if ref in out or ref < 0:
            continue
        p = export_model.bone_to_model(F["bones"], parent, struct.unpack_from("<3f", fb, o))
        bone = names.index(F["bones"][attach][0]) if attach >= 0 and F["bones"][attach][0] in names else -1
        if bone >= 0:
            p = export_model.to_local(bw[attach], p)
        elif attach >= 0:
            continue  # (a bone the skeleton lacks)
        out[ref] = {"id": ref, "bone": bone, "p": [round(c, 4) for c in p]}
    return [out[k] for k in sorted(out)]


def weapon_attach(game, names):
    """(WeaponAttach values, attach_row, attach_quiver) of ATTACH_ROW. DSR draws the weapon in the dummy poly's frame (FLVER dummy +0x10
    forward = Z, +0x20 up = Y), which follows its attach bone"""
    import export_model
    files = {souls.basename(n): d for _, n, d in souls.bnd3(souls.read(f"{game}/chr/c0000.chrbnd.dcx"))}
    fb = files["c0000.flver"]
    F = souls.flver(fb)
    bw = export_model.bind_world(F["bones"])
    cross = lambda a, b: [a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]]  # noqa: E731
    unit = lambda v: [c / sum(k * k for k in v) ** 0.5 for c in v]  # noqa: E731
    at = {}
    for i in range(struct.unpack_from("<i", fb, 0x14)[0]):
        o = 0x80 + 0x40 * i
        ref, parent = struct.unpack_from("<hh", fb, o + 0x1C)
        if ref in at:
            continue
        attach = struct.unpack_from("<h", fb, o + 0x2C)[0]
        if attach < 0 or F["bones"][attach][0] not in names:
            continue
        o3 = export_model.bone_to_model(F["bones"], parent, (0.0, 0.0, 0.0))
        p, z, up = (export_model.bone_to_model(F["bones"], parent, struct.unpack_from("<3f", fb, o + k))
                    for k in (0, 0x10, 0x20))
        z, up = unit([a - b for a, b in zip(z, o3)]), [a - b for a, b in zip(up, o3)]
        x = unit(cross(up, z))
        t0, q0 = bw[attach]
        x, y, z = (export_model.to_local(((0.0, 0.0, 0.0), q0), v) for v in (x, cross(z, x), z))
        t = export_model.to_local((t0, q0), p)
        at[ref] = {"id": ref, "bone": names.index(F["bones"][attach][0]),
                   "f": [round(c, 5) for r in range(3) for c in (x[r], y[r], z[r])] + [round(c, 5) for c in t]}
    ids = sorted({d for row in ATTACH_ROW.values() for side in row for d in side} | {QUIVER_DUMMY})
    rows = [ATTACH_ROW.get(r + ATTACH_CAT0 if r else 0, ATTACH_ROW[0]) for r in range(ATTACH_ROWS)]
    return [at[k] for k in ids], [ids.index(d) for left, right in rows for d in (*right, *left)], ids.index(QUIVER_DUMMY)


def player_rag(game, names, parents, ref):
    """c0000.hkx's ragdoll bodies as RAG values (the player's hit capsules: 16 bodies, the chest 0.165 m, the thighs
    0.108). Each follows its skeleton bone (the anibnd's, which the drawn pose uses) or its nearest ancestor there; its
    capsule ends and frames in that bone's bind space, as export_chr.py ragdoll_blob puts an enemy's (same layout)"""
    import export_model
    files = {souls.basename(n): d for _, n, d in souls.bnd3(souls.read(f"{game}/chr/c0000.chrbnd.dcx"))}
    rag = havok_ragdoll.ragdoll(files["c0000.hkx"])
    parts = havok_ragdoll.hit_parts(rag, files.get("c0000.hkxpwv"))
    world = havok_anim.world(parents, ref)
    parent_of = {j["child"]: j for j in rag["joints"]}
    out = []
    r4 = lambda v: [round(c, 5) for c in v]  # noqa: E731
    for k, b in enumerate(rag["bodies"]):
        fi = names.index(b["bone"]) if b["bone"] in names else 0
        bw = world[fi]
        bt, bq = b["world"]
        wa = [bt[i] + v for i, v in enumerate(havok_anim.qrot(bq, b["a"]))]
        wb = [bt[i] + v for i, v in enumerate(havok_anim.qrot(bq, b["b"]))]
        j = parent_of.get(k)
        out.append({"bone": fi, "parent": j["parent"] if j else -1, "a": r4(export_model.to_local(bw, wa)),
                    "b": r4(export_model.to_local(bw, wb)), "ba": r4(b["a"]), "bb": r4(b["b"]),
                    "radius": round(b["radius"], 5), "mass": round(b["mass"], 5),
                    "q": r4(havok_anim.qmul(export_model.qconj(bw[1]), bq)), "t": r4(export_model.to_local(bw, bt)),
                    "piv_c": r4(j["pivot_child"] if j else (0, 0, 0)), "piv_p": r4(j["pivot_parent"] if j else (0, 0, 0)),
                    "axis_c": r4(j["axis_child"] if j else (1, 0, 0)), "axis_p": r4(j["axis_parent"] if j else (1, 0, 0)),
                    "cone": round(j["cone"], 5) if j else 0, "twist_min": round(j["twist_min"], 5) if j else 0,
                    "twist_max": round(j["twist_max"], 5) if j else 0, "part": parts[k], "pad": 0})
    return out


def graph_row(P, rid):
    r = P["CalcCorrectGraph"][rid][1]
    return ([r[f"stageMaxVal{i}"] for i in range(5)] + [r[f"stageMaxGrowVal{i}"] for i in range(5)] +
            [r[f"adjPt_maxGrowVal{i}"] for i in range(5)])


def main():
    game, out = sys.argv[1], sys.argv[2]
    P = souls.game_params(game)
    init = P["CharaInitParam"][WARRIOR][1]
    wep_id = init["equip_Wep_Right"]
    wep = P["EquipParamWeapon"][wep_id][1]
    # equip weight: weapons from EquipParamWeapon, armour from EquipParamProtector (ids overlap between tables)
    weight = sum(P["EquipParamWeapon"][init[k]][1]["weight"] for k in ("equip_Wep_Right", "equip_Wep_Left")
                 if init[k] in P["EquipParamWeapon"])
    weight += sum(P["EquipParamProtector"][init[k]][1]["weight"] for k in ("equip_Helm", "equip_Armer", "equip_Gaunt",
                                                                        "equip_Leg") if init[k] in P["EquipParamProtector"])
    chr_dir = os.path.join(game, "chr")
    anibnd = {souls.basename(n): d for _, n, d in souls.bnd3(souls.read(f"{chr_dir}/c0000.anibnd.dcx"))}
    names, parents, sk_ref = havok_anim.skeleton(anibnd["Skeleton.hkx"])

    beh = P["BehaviorParam_PC"]
    inv = weapon_moves.Inventory(game)
    _, sets, _ = weapon_moves.exports(inv, P)
    npc = P["NpcParam"][DUMMY_NPC][1]
    # the weapon trail's look (src/trail.c): the FFX's tracer (action 40: TrailMaxTime, ColorA x ColorModA) of the TAE
    # SpawnFFX_Blade events (type 118: FFXID s32, DummyPolySource s16 (2 = right weapon), BladeBase, BladeTip) the
    # weapon sets use most; their windows are the anims' own (export_player.py TRAIL_B / TRAIL_T)
    fx = {}
    for s, entries in sets.items():
        for e in entries:
            for etype, _, _, p in inv.events(s, e["aid"]):
                if etype == 118 and len(p) >= 3 and struct.unpack("<hh", struct.pack("<I", p[1]))[0] == 2:
                    fx[p[0]] = fx.get(p[0], 0) + 1
    trail_time, trail_rgba = tracer(game, sorted(fx, key=lambda f: (-fx[f], f))[:1])
    assert len(parents) <= SK_BONES_MAX, f"{len(parents)} bones > SK_BONES_MAX"
    r3 = lambda v: round(v, 3)  # noqa: E731  (as the old generated header printed them)
    # the common BehaviorParam_PC rows (ids below 100000000: PCBehavior type 4, the rolls / falls / landings); every
    # variation's own rows are in weapons.pak (export_weapons.py v<variation>)
    rows = sorted(k for k in beh if k < 100000000)
    g6 = lambda v: float(f"{float(v):.6g}")  # noqa: E731
    value = {
        "pl_vit": init["baseVit"], "pl_str": init["baseStr"], "pl_dex": init["baseDex"], "pl_end": init["baseEnd"],
        "pl_equip_weight": round(weight, 2), "wep_atk_phys": wep["attackBasePhysics"],
        "wep_correct_str": round(wep["correctStrength"], 1), "wep_correct_dex": round(wep["correctAgility"], 1),
        "wep_req_str": wep.get("properStrength", 0), "wep_req_dex": wep.get("properAgility", 0),
        "wep_poise_dmg": wep["saWeaponDamage"], "graph_weapon": [g6(v) for v in graph_row(P, wep["correctType"])],
        "sk_bones": len(parents), "sk_parent": list(parents),
        "dummy_hp": npc["hp"], "dummy_def_phys": npc["def_phys"], "dummy_radius": r3(npc["hitRadius"]),
        "dummy_height": r3(npc["hitHeight"]), "dummy_poise": npc["superArmorDurability"]}
    for rid in GRAPH_ROWS:
        value[f"graph_{rid}"] = [g6(v) for v in graph_row(P, rid)]
    ctypes = sorted({f["correctType"] for _, f in P["EquipParamWeapon"].values()} & set(P["CalcCorrectGraph"]))
    value["graphs"] = [{"id": c, "g": [g6(v) for v in graph_row(P, c)]} for c in ctypes]
    value["ngraphs"] = len(ctypes)
    # the player's throws (ThrowParam AtkChrId 0): their damage is the atk anim's ThrowAttackBehavior (TAE 304:
    # Index, BehaviorJudgeID -> BehaviorParam_PC with the right weapon's variation -> AtkParam_Pc), read at run time
    # from the anim the right weapon resolves (player.c; export_player.py THROW_J windows)
    throws = []
    for _, f in sorted(P["ThrowParam"].items()):
        f = f[1]
        if f["AtkChrId"] != 0 or f["atkAnimId"] <= 0 or f["throwType"] not in (0, 8):
            continue
        throws.append({"def_chr": f["DefChrId"], "dist": r3(f["Dist"]), "ang_min": f["DiffAngMin"],
                       "ang_max": f["DiffAngMax"], "type": f["throwType"], "atk_anim": f["atkAnimId"],
                       "def_anim": f["defAnimId"]})
    value["throws"], value["nthrows"] = throws, len(throws)
    value["behaviors"] = [behavior_value(beh, k) for k in rows]
    value["nbehaviors"] = len(rows)
    # KnockBackParam rows 0 (generic: NPCs) and 1 (PC): per reaction size the time at full speed and the slow-down
    kb = P["KnockBackParam"]
    value["knock_rows"] = [{"cont": [r3(kb[row][1][f"damage_{k}_ContTime"]) for k in KNOCK_KINDS],
                       "dec": [r3(kb[row][1][f"damage_{k}_DecTime"]) for k in KNOCK_KINDS]} for row in (0, 1)]
    value["sk_spine"] = next((i for i, n in enumerate(names) if "spine" in n.lower()), -1)
    value["trail_time"], value["trail_rgba"] = trail_time, trail_rgba
    value["body_dummies"] = body_dummies(game, names)
    value["nbody_dummies"] = len(value["body_dummies"])
    value["attach"], value["attach_row"], value["attach_quiver"] = weapon_attach(game, names)
    value["nattach"] = len(value["attach"])
    value["rag"] = player_rag(game, names, parents, sk_ref)
    value["nrag"] = len(value["rag"])
    n = gamedata.write(out, "combat", RECORD, value)
    print(f"{out}: weight {weight:.1f}, {len(rows)} common behaviour rows, {n} B")


if __name__ == "__main__":
    main()
