"""Export SpEffectParam, whole, into speffect.gd (tools/gamedata.py; packed into c0000.pak, layout in the committed
src/speffect_data.h; read by src/speffect.c). DSR keeps everything that acts on a character for a while, or once, as a row
of this table: rings, resins, poison, Estus, a rest, an area's enemy scaling.

A row sets 6-7 of its 171 fields on average, so it is stored as a head (the fields its clock and its category rules read)
plus the values that differ from the neutral one: vals[first .. first + nval), each named by fields[] (SPF_*, the param's
own field names). The flags are bits (SPB_*), effectTargetAttacker among them; target holds the first eight effectTarget
flags in the param's bit order.
The ground: HitMtrlParam spEffectIdOnHit0 / 1, what standing on a material puts on (mud 4100, a poison swamp, lava).
Left out: the online requests, effectTargetBlackGhost, the vfx rows (SpEffectVfxParam) and the fields no row sets.

Usage: export_speffect.py <game dir> <out.gd>"""
import os, sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gamedata, params
from gamedata import FLOAT, INT, S8, S16, U8, Ptr, Struct

# (field, neutral value): a field at its neutral value is not stored
_EL = ("physics", "magic", "fire", "thunder")
FIELDS = [
    ("maxHpRate", 1), ("maxMpRate", 1), ("maxStaminaRate", 1),
    ("neutralDamageCutRate", 1), ("slashDamageCutRate", 1), ("blowDamageCutRate", 1), ("thrustDamageCutRate", 1),
    ("magicDamageCutRate", 1), ("fireDamageCutRate", 1), ("thunderDamageCutRate", 1),
    *[(f"{e}AttackRate", 1) for e in _EL], *[(f"{e}AttackPowerRate", 1) for e in _EL],
    *[(f"{e}AttackPower", 0) for e in _EL], *[(f"{e}DiffenceRate", 1) for e in _EL], *[(f"{e}Diffence", 0) for e in _EL],
    ("behaviorId", -1), ("changeHpRate", 0), ("changeHpPoint", 0), ("changeMpRate", 0), ("changeMpPoint", 0),
    ("changeStaminaRate", 0), ("staminaRecoverChangeSpeed", 0), ("insideDurability", 0), ("maxDurability", 0),
    ("staminaAttackRate", 1), ("poizonAttackPower", 0), ("registIllness", 0), ("registBlood", 0), ("registCurse", 0),
    ("fallDamageRate", 1), ("soulRate", 1), ("equipWeightChangeRate", 1), ("allItemWeightChangeRate", 1), ("soul", 0),
    ("animIdOffset", 0), ("haveSoulRate", 1), ("targetPriority", 0), ("sightSearchEnemyCut", 0),
    ("hearingSearchEnemyCut", 0), ("grabityRate", 1), ("registPoizonChangeRate", 1), ("registIllnessChangeRate", 1),
    ("registBloodChangeRate", 1), ("registCurseChangeRate", 1), ("soulStealRate", 1), ("lifeReductionRate", 1),
    ("hpRecoverRate", 1), ("replaceSpEffectId", -1), ("cycleOccurrenceSpEffectId", -1), ("atkOccurrenceSpEffectId", -1),
    ("guardDefFlickPowerRate", 1), ("guardStaminaCutRate", 1), ("rayCastPassedTime", -1), ("changeSuperArmorPoint", 0),
    ("bowDistRate", 0), ("changeMagicSlot", 0), ("changeMiracleSlot", 0), ("heroPointDamage", 0), ("defFlickPower", 0),
    ("bloodDamageRate", 100),
    *[(f"dmgLv_{n}", 0) for n in ("None", "S", "M", "L", "BlowM", "Push", "Strike", "BlowS", "Min", "Uppercut", "BlowLL",
                                  "Breath")],
    ("atkAttribute", 0), ("spAttribute", 0), ("moveType", 0), ("throwCondition", 0), ("addBehaviorJudgeId_condition", -1),
]
BITS = ["bAdjustMagicAblity", "bAdjustFaithAblity", "bGameClearBonus", "magParamChange", "miracleParamChange", "clearSoul",
        "bCurrHPIndependeMaxHP", "corrosionIgnore", "sightSearchCutIgnore", "hearingSearchCutIgnore", "antiMagicIgnore",
        "fakeTargetIgnore", "fakeTargetIgnoreUndead", "grabityIgnore", "disablePoison", "disableDisease", "disableBlood",
        "disableCurse", "enableCharm", "enableLifeTime", "hasTarget", "isExtendSpEffectLife", "effectTargetAttacker"]
TARGETS = ["Self", "Friend", "Enemy", "Player", "AI", "Live", "Ghost", "WhiteGhost"]  # effectTarget*, the param's bits 0-7
NAMES = {f for f, _ in FIELDS}
assert len(NAMES) == len(FIELDS) < 256 and len(BITS) <= 31

ROW = Struct("SpRow", [
    ("id", INT), ("time", FLOAT), ("interval", FLOAT), ("cond_hp", FLOAT), ("bits", INT), ("cat", S16), ("icon", S16),
    ("first", S16), ("vow", S16), ("nval", U8), ("prio", U8), ("state", U8), ("save", S8), ("wep", U8), ("target", U8),
    ("life_type", U8), ("pad", U8)],
    "A SpEffectParam row: effectEndurance (s; < 0 for good, 0 once), motionInterval, conditionHp (< 0 none), SPB_*, "
    "spCategory, iconId, its values (first, nval), vowType0-15, categoryPriority, stateInfo, saveCategory, wepParamChange, "
    "effectTarget*, lifeReductionType")
GROUND = Struct("SpGround", [("material", INT), ("effect", INT, 2)], "HitMtrlParam: the ground's effects, <= 0 none")
RECORD = Struct("SpeffectData", [("rows", Ptr(ROW)), ("vals", Ptr(FLOAT)), ("fields", Ptr(U8)), ("ground", Ptr(GROUND)),
                                 ("nrows", INT), ("nvals", INT), ("nground", INT)], "SpEffectParam: rows by id")


def HEADER():
    defs = ["/* a row's values (the param's field names); neutral: what a row that does not store the field has */", "enum {"]
    defs += [f"    SPF_{f}," for f, _ in FIELDS] + ["    SPF_COUNT", "};"]
    defs += [f"#define SPB_{b} (1 << {i})" for i, b in enumerate(BITS)]
    defs += [f"#define SPT_{t} (1 << {i})" for i, t in enumerate(TARGETS)]
    neutral = [", ".join(f"{v:g}" for _, v in FIELDS[i:i + 24]) for i in range(0, len(FIELDS), 24)]
    defs += ["#define SPF_NEUTRAL { \\"] + [f"    {n}, \\" for n in neutral] + ["}"]
    return gamedata.header("speffect", [ROW, GROUND, RECORD], RECORD, (defs, []))


def row_value(rid, r, vals, fields):
    first = len(vals)
    for i, (f, neutral) in enumerate(FIELDS):
        if r[f] != neutral:
            vals.append(r[f]), fields.append(i)
    vow = sum(1 << k for k in range(16) if r[f"vowType{k}"])
    return {"id": rid, "time": r["effectEndurance"], "interval": r["motionInterval"], "cond_hp": r["conditionHp"],
            "bits": sum(1 << i for i, b in enumerate(BITS) if r[b]), "cat": r["spCategory"], "icon": r["iconId"],
            "first": first, "vow": vow - (vow > 32767) * 65536, "nval": len(vals) - first, "prio": r["categoryPriority"],
            "state": r["stateInfo"], "save": r["saveCategory"], "wep": r["wepParamChange"],
            "target": sum(1 << i for i, t in enumerate(TARGETS) if r[f"effectTarget{t}"]),
            "life_type": r["lifeReductionType"], "pad": 0}


def main():
    game, out = sys.argv[1], sys.argv[2]
    table = params.params("SpEffectParam", game).rows
    vals, fields = [], []
    rows = [row_value(k, table[k], vals, fields) for k in sorted(table)]
    ground = [{"material": k, "effect": [r["spEffectIdOnHit0"], r["spEffectIdOnHit1"]]}
              for k, r in sorted(params.params("HitMtrlParam", game).rows.items())
              if r["spEffectIdOnHit0"] > 0 or r["spEffectIdOnHit1"] > 0]
    n = gamedata.write(out, "speffect", RECORD, {"rows": rows, "vals": vals, "fields": fields, "ground": ground,
                                                 "nrows": len(rows), "nvals": len(vals), "nground": len(ground)})
    print(f"{out}: {len(rows)} effects, {len(vals)} values, {len(ground)} ground materials, {n} B")


if __name__ == "__main__":
    main()
