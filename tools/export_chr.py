"""Export an enemy / NPC character (chr/c####) for the PS2 prototype: model.bin (export_model.py's layout and writer)
+ chr.bin (one variant per NpcParam / NpcThinkParam pair placed in the map, anims with root motion and TAE windows,
attack hit capsules). Packed by tools/pack.py into data/c####.pak.

Variants: every MSB enemy part of this model in the map (tools/area.py enemy_parts) gives an (NpcParam, ThinkParam)
pair; each keeps its own HP, defence, turn rate, capsule, model masks and think values (perception, distances, the
GetExcelParam table the AI scripts read).
Model: the chrbnd FLVER's LOD face sets drawn within the switch distances [lod0 m] / [lod1 m] (DSR swaps them by
camera distance: NpcParam.defaultLodParamId -> LodBank lv01_BorderDist / lv12_BorderDist; enemy.c picks per draw).
LOD k's triangle groups get flag bit LOD_SHIFT + k and enemy.c hides the levels it does not draw (mdl_hide); a mesh
whose face set is the same at every exported level is written once, without a level bit. Levels no distance reaches
are not exported (lod0 m 0: LOD0 never drawn). Textures from the chrbnd tpf, the external chr/c####.chrtpfbdt (chrtpfbhd in the
chrbnd) and NpcParam.normalChangeTexChrId's chrbnd; at most TEX_MAX px (VRAM: every type stays resident).
Meshes named "#NN#..." are equipment variants shown only when a variant's NpcParam modelDispMaskNN is set: such a
mesh's triangle group gets flag bit 8 + NN, and enemy.c hides the bits its variant does not show (mdl_hide). Meshes
no variant shows are dropped.
Skeleton: anibnd skeleton.hkx. Above PALETTE (61, what one VU1 bone window holds) bones are folded into their
children (their local transforms multiplied in per frame), keeping the hierarchy: first those no vertex / hit capsule /
ragdoll body uses, then, above [max bones] (default 61 = one window; up to 255: u8 bone ids in model.bin vertices and
compact anims), the ones carrying the least vertex weight. A model over 61 bones draws through per-batch bone windows
(model.c, TECH_DEBT char-7); ps2/proto/Makefile CHR_BONES sets [max bones]: more bones cost RAM (anims, poses).
Animations: the ESD essentials (ANIMS) + every anim id the variants' battle / logic scripts can play (script_anims:
the constants of their Lua chunks in script/<map>.luabnd, of the aiCommon functions they call, and of the default acts
they leave to Common_Battle_Activate), plus the NpcParam.animIdOffset versions (a01_ = 10000 + id, a02_ = 20000 + id)
for variants that use them.

chr.bin (little-endian):
  header  "DSRC", u32 version 23, u32 anims, windows, variants, u32 anim_off, win_off, root_off, var_off,
          u32 hide_bits (every variant mesh bit used), i32 spine (the first "Spine" bone, -1 none; no use;
          parents come before their children), u32 bones (skeleton bones), u32 rag_off, rag_bodies, f32 rag_reach, rag_top (bind-pose bounds of
          the bodies: horizontal distance from the root axis and height, radius included), u32 lock_off, locks,
          f32 lod_m[2] (camera distance up to which LOD0 / LOD1 are drawn, LOD2 beyond: [lod0 m] [lod1 m]) (80 B)
  variant i32 npc, think, hp, logic, battle, anim_offset; u32 show_bits;
          f32 radius, height, turn deg/s, def_phys, poise (superArmorDurability),
          f32 eye_dist, eye_ang_x, eye_ang_y, ear_dist, ear_cut, near, mid, far, out, sight_forget, sound_forget (s),
          i32 goal_action_caution, goal_id_caution, goal_action_find, goal_id_find, f32 call_range, call_min_dist,
          i32 team_type, f32 excel[24] (AI_EXCEL_THINK_PARAM_TYPE__*),
          f32 def_mag, def_fire, def_thunder (NpcParam), f32 def_slash, def_blow, def_thrust (NpcParam % adjustments of
          def_phys against typed attacks), f32 nose_dist, ear_ang_x, ear_ang_y (deg), i32 skip_arrival_visible_check
          (NpcThinkParam nose_dist, ear_angX, ear_angY, skipArrivalVisibleCheck), f32 weight (NpcParam, kg),
          f32 lock_dist (NpcParam lockDist, m: the lock-on's extra radius), i32 effects[8] (NpcParam spEffectID0..7, the
          SpEffects it is born with: the area tiers 7000-7011 ...; <= 0 none), i16 resist[4] (poison, toxic, bleed,
          curse) (NpcParam);
          f32 part_rate[10] (by damage part id: 0 = 1, 1-6 partsDamageRate1-6, 7 weakPartsDamageRate, 8 / 9
          partsDamageRate7 / 8), i32 parts_type (NpcParam partsDamageType)
          i32 turn_anim[5] (MoveParam turnL, trunR, largeTurnL, largeTurnR, 606), f32 turn_thr (deg), u8 turn_keep,
          turn_wait, move_type, chr_layer (the proxy's Havok layer), undulate (deg), 3 pad,
          f32 guard cut[4] (phys, magic, fire, lightning: %), staminaGuardDef, guardAngle (deg), stamina,
          staminaRecoverBaseVel (per s), u8 guard resist[4] (poison, toxic, bleed, curse: %), i16 guardLevel,
          defFlickPower, flickDamageCutRate, knockbackRate, i16 x10 walk and run loops by how hard it turns (lean_set)  (444 B)
  anim    i32 id, f32 length s, u32 first window, u32 windows, u32 first root sample, u32 root samples,
          i32 first root height (-1 none: only anims with an IGNORE_GRAVITY window that move up or down),
          f32 blend time s (TAE event 16; -1 none)                                                         (32 B)
  window  i16 type (ChrActionFlag id, -1 = attack hit (TAE 1, and the common ones of TAE 5), -6 = another hit shape of it, -2 = turn speed, -3 = holds the SpEffect in the AtkParam field on itself
          (TAE 66, 67), -4 = puts it on once (TAE 302, 401), 10000 + id = TAE 231 event message), i16 bone A, i16 bone B, i16 damage level (AtkParam
          dmgLevel), i32 AtkParam_Npc row, f32 start, end, atkPhys, radius, poise damage (atkSuperArmor),
          f32 a[3], b[3] (capsule ends, bone-local: AtkParam hit0_DmyPoly1 / 2),
          f32 atkPhysCorrection / 100 (0 on the NPC rows read as 1), i32 atkAttribute (1 slash, 2 blow, 3 thrust),
          f32 atkMag, atkFire, atkThun (each x its atk*Correction / 100, 0 read as 1),
          f32 atkStam (stamina a guard pays), i32 disableGuard,
          i32 effects[5] (AtkParam spEffectId0-4: what a hit puts on), i32 category (BehaviorParam: which of the
          attacker's own effects count), f32 knockbackDist, hitStopTime, i32 guardAtkRate (how hard it is to repel);
          type 3, a guard: its own AtkParam_Npc row, its guardRate (% on the cut) and guardBreakRate (what it repels)
          in atkPhys's and radius's place                                                                   (120 B)
  root    f32 x, z, yaw at 30 fps from the anim start (forward = -z), as souls.root_motion
  ragdoll (havok_ragdoll.py: the chrbnd hkx's hkaRagdollInstance) per body: i16 bone (skeleton bone it follows),
          i16 parent body (its joint's other body, -1 the root), f32 a[3], b[3] (capsule ends in the bone's space),
          f32 ba[3], bb[3] (the same in the body frame), f32 radius, mass, f32 q[4], t[3] (body frame in the bone's
          space), f32 pivot_child[3] (joint in this body's frame), pivot_parent[3] (in the parent body's frame),
          f32 axis_child[3], axis_parent[3] (the joint's twist axis in each body's frame),
          f32 cone (max angle between the two twist axes, rad), twist_min, twist_max (rad)                 (148 B)
  height  f32 root y at 30 fps from the anim start, one per root sample of the anims that have one
  lock    the lock-on points: the FLVER's dummy polys 220-227 (LockTgtManImp's candidates, one per dummy), i16 skeleton
          bone, i16 dummy id, f32 pos[3] in the bone's space                                               (16 B)
Usage: export_chr.py <game dir> <chr id e.g. c2900> <map id> <out dir> [lod0 m] [lod1 m] [tex max px] [max bones]"""
import math, os, struct, sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import souls
import havok_anim as ha
import havok_ragdoll
import anim_vr
import lua50
import resample  # Image.resize with a fixed pass order (TECH_DEBT build-7)
import export_model
from export_model import MeshBuilder, bake, bind_world, to_local, write_model
from area import enemy_parts

# Anims every enemy needs (enemyCommon.esd): idle, walk F/B/L/R, run, steps, turns, damage (2000-2014 by level /
# direction, f222), parried 2100, deaths 2200 / 2205, the swing a guard or a hard body repelled 3500 / 3501
ANIMS = [0, 200, 201, 202, 203, 500, 700, 701, 702, 703, 2000, 2001, 2002, 2004, 2005, 2006, 2007, 2010, 2100, 2200, 2205,
         3500, 3501]
# The guard's (NpcParam with a guard cut, or a script that asks for it): held 9900, raised 9910, let go 9920, walking 9100-9103 and running 9200 with it, a
# hit on it 9600 / 9601, broken 9930; and those of the second guard (request 9920: raised 9311, let go 9312, held 9310,
# walking 9300-9303)
GUARD_ANIMS = [9100, 9101, 9102, 9103, 9200, 9600, 9601, 9900, 9910, 9920, 9930]
GUARD2_ANIMS = [9300, 9301, 9302, 9303, 9310, 9311, 9312]
# Script constants in these ranges name anims: attacks / special actions, steps, guard poses
SCRIPT_ANIM = [(3000, 3999), (700, 799), (6000, 6999), (9900, 9999)]
# ChrActionFlag: 3 guarding (with the BehaviorJudgeID whose AtkParam_Npc row is the guard's own), 5 parry window, 7 disable turning, 8 invincible, 24 super armour, and the enemy ESD gates (exe
# FUN_140340580 -> ctx+0x19C): 23 bit0 (f107), 11 / 79 bit1 (f118 steps), 86 bit4 (f120 combo continuation);
# 27 IGNORE_GRAVITY (export_player.py): inside it the root motion's height moves the character (the Taurus Demon's
# 9061 jump down from its tower, 11.5 m; its 3008 jump attack);
# 12: the ragdoll takes over (ASSUMED from where it sits: only in the deaths 22xx, ladder falls 16xx and thrown deaths
# 25xx, near the moment the body reaches the ground; TECH_DEBT enemy-17);
# 78 movement ends the action: an ordered walk or run starts the frame after it opens (live, the Butcher's step 701);
# 42 the attack's core: a hit while it is open takes FUN_1402d9660's x1.125, as the player's (live, TECH_DEBT enemy-28)
FLAGS = (3, 5, 7, 8, 11, 12, 23, 24, 27, 41, 42, 78, 79, 86)
EVENT_MSG = 10000  # window type of a TAE 231 event message: 10000 + its id (enemy.c W_EVENT_MSG)
LODS = {0: 0x0, 1: 0x1000000, 2: 0x2000000}  # FLVER face set flags
LOD_SHIFT = 24  # group flag bit of LOD k: 1 << (24 + k) (model.h MDL_LOD; bits 8-23 the #NN# masks, 28-31 spec k)
PALETTE = 61  # bones one VU1 window holds (vu1.c palette room); above it the unused bones are folded
MAX_SKELETON = 255  # u8 bone ids (model.bin vertices, compact anims): the highest [max bones]
MAX_ANIMS = 80  # a type's clips, for the RAM they take while it is loaded (model.c's table is sized to them)
# enemy clips' VR error budget (mm at a bone's reach; the player's and the weapon sets' stay at export_model.VR_MM 2.5):
# 10 mm costs a type's clips about 30 % less than 2.5 (c2540: 222 -> 154 KB before the chord blocks), the attack shapes
# ride the hand / weapon bones within 1 cm of DSR's curve at the frames and half frames (TECH_DEBT enemy-15)
ENEMY_VR_MM = 10.0
# GetExcelParam index -> NpcThinkParam field (ai_define.lua AI_EXCEL_THINK_PARAM_TYPE__*; 0, which the scripts do not have: its
# weight in a group, for ai.c's roles); None = derived below
EXCEL = ["TeamAttackEffectivity", "maxBackhomeDist", "backhomeDist", "backhomeBattleDist", "nonBattleActLife", "BattleStartDist", None,
         "idAttackCannotMove", "battleGoalID", "BackHome_LookTargetTime", "BackHome_LookTargetDist",
         "BackHomeLife_OnHitEneWal", None, None, "callHelp_MyPeerId", "callHelp_CallPeerId", None,
         "callHelp_CallActionId", "callHelp_ReplyBehaviorType", "callHelp_ForgetTimeByArrival", "callHelp_MinWaitTime",
         "callHelp_MaxWaitTime", "callHelp_ActionAnimId", "thinkAttr_doAdmirer"]
FORGET_FPS = 30.0  # Sight/SoundTargetForgetTime read as frames at 30 fps (600 -> 20 s; TECH_DEBT enemy-1)


class ChrMeshBuilder(MeshBuilder):
    """MeshBuilder with a smaller texture cap (every enemy type's textures stay in VRAM)"""

    def __init__(self, sk_index, tex_max):
        super().__init__(sk_index)
        self.tex_max = tex_max

    def texture(self, name, dds):
        if dds and name not in self.tex_index:
            dec = souls.dds_decode(dds, self.tex_max)
            if not dec:  # BC7 (DX10) bodies: decode via bcdec, drop alpha
                rgba = souls.dds_decode_rgba(dds, self.tex_max)
                if rgba:
                    w, h, px = rgba
                    dec = (w, h, bytes(px[i] for i in range(len(px)) if i % 4 != 3))
            # resample to <= tex_max high and exactly >= 128 wide (PSMT8 uploads; quantize would otherwise widen a
            # narrow mip to 128 keeping its aspect, e.g. 32x128 -> 128x512). UVs are normalized per texture.
            if dec and (max(dec[0], dec[1]) > self.tex_max or dec[0] < 128):
                from PIL import Image
                w, h = dec[0], dec[1]
                im = resample.resize(Image.frombytes("RGB", (w, h), dec[2]),
                                     (max(128, min(w, self.tex_max)), max(8, min(h, self.tex_max))), Image.LANCZOS)
                dec = (im.width, im.height, im.tobytes())
            if dec:
                self.tex_index[name] = len(self.textures)
                self.textures.append(export_model.quantize(*dec))
        return self.tex_index.get(name, -1)


def dummies(b):
    """FLVER2 dummy polys: [(ref id, pos, parent bone, attach bone)] (64 B each at 0x80)"""
    n = struct.unpack_from("<i", b, 0x14)[0]
    out = []
    for i in range(n):
        o = 0x80 + 0x40 * i
        pos = struct.unpack_from("<3f", b, o)
        ref, parent = struct.unpack_from("<hh", b, o + 28)
        attach = struct.unpack_from("<h", b, o + 44)[0]
        out.append((ref, pos, parent, attach))
    return out


# aiCommon's shared AI functions (common_battle_func.lua: Common_Battle_Activate and its default acts defAct01..20, the
# HumanCommon_* combos; common_func*.lua: the approach / step helpers)
COMMON_LUA = ("common_battle_func.lua", "common_func.lua", "common_func2.lua", "common_logic_func.lua")


def _lname(f, r, pc):
    """the name of the r-th local active at pc (Lua 5.0 debug info), or None"""
    act = [l for l in f.locals if l[1] <= pc < l[2]]
    return act[r][0] if r < len(act) else None


def _protos(f):
    yield f
    for s in f.p:
        yield from _protos(s)


def _globals_defined(top):
    """global name -> proto for the functions a chunk's main defines (CLOSURE rA n; SETGLOBAL rA name)"""
    out, held = {}, {}
    for f in _protos(top):
        for ins in f.code:
            op, a, b, c, bx, _ = lua50.decode(ins)
            if lua50.OPS[op] == "CLOSURE":
                held[a] = f.p[bx]
            elif lua50.OPS[op] == "SETGLOBAL" and a in held:
                out[f.k[bx]] = held.pop(a)
    return out


def _default_acts(top):
    """Common_Battle_Activate's acts a battle script leaves to aiCommon's defaults: the act numbers it gives odds
    (actPerArr[n] = v > 0) but no function of its own (actFuncArr[n] = REGIST_FUNC(...)): those run defActNN"""
    odds, own = set(), set()
    for f in _protos(top):
        for pc, ins in enumerate(f.code):
            op, a, b, c, bx, _ = lua50.decode(ins)
            if lua50.OPS[op] != "SETTABLE" or b < lua50.MAXSTACK:
                continue
            key = f.k[b - lua50.MAXSTACK]
            if not isinstance(key, float):
                continue
            name = _lname(f, a, pc)
            if name == "actFuncArr":
                own.add(int(key))
            elif name == "actPerArr" and c >= lua50.MAXSTACK and isinstance(f.k[c - lua50.MAXSTACK], float) and \
                    f.k[c - lua50.MAXSTACK] > 0:
                odds.add(int(key))
    return sorted(odds - own)


def _anim_consts(f, common, out, seen):
    """anim ids named as constants in f, its nested functions and the aiCommon functions it calls, transitively"""
    for g in _protos(f):
        for v in g.k:
            if isinstance(v, float) and v == int(v) and any(lo <= v <= hi for lo, hi in SCRIPT_ANIM):
                out.add(int(v))
        for ins in g.code:
            op, a, b, c, bx, _ = lua50.decode(ins)
            if lua50.OPS[op] == "GETGLOBAL" and f"{g.k[bx]}" in common and g.k[bx] not in seen:
                seen.add(g.k[bx])
                _anim_consts(common[g.k[bx]], common, out, seen)


def script_anims(game, map_id, goal_ids):
    """Anim ids the battle / logic goals of these ids can play (NNNNNN_battle.lua, NNNNNN_logic.lua in the map's
    luabnd and aiCommon): the constants of their Lua chunks, of the aiCommon functions they call (Approach_Act,
    HumanCommon_ActAfter_* ...) and of the default acts they leave to Common_Battle_Activate (defActNN: the hollows'
    act 1 / 2 are defAct01's 3000 and defAct02's HumanCommon_Approach_and_ComboAtk 3000 -> 3001 -> 3002, their most
    common attacks live, TECH_DEBT enemy-27)"""
    names = {f"{g:06d}_battle.lua" for g in goal_ids} | {f"{g:06d}_logic.lua" for g in goal_ids}
    chunks, common = [], {}
    for arc in (f"{game}/script/{map_id}.luabnd.dcx", f"{game}/script/aiCommon.luabnd.dcx"):
        for _, n, d in souls.bnd3(souls.read(arc)):
            if d[:5] != b"\x1bLuaP":
                continue
            if souls.basename(n) in names:
                chunks.append(lua50.load(d))
            elif souls.basename(n) in COMMON_LUA:
                common.update(_globals_defined(lua50.load(d)))
    out = set()
    for top in chunks:
        seen = {"Common_Battle_Activate"}  # (it names every defActNN: the defaults the script uses come below)
        _anim_consts(top, common, out, seen)
        for n in _default_acts(top):
            if f"defAct{n:02d}" in common:
                _anim_consts(common[f"defAct{n:02d}"], common, out, seen)
    return out


def textures_of(game, cid, chrbnd, alt):
    tex = {}
    for k, d in chrbnd.items():
        if k.endswith(".tpf"):
            tex.update(souls.tpf(d))
        elif k.endswith(".chrtpfbhd"):
            bdt = f"{game}/chr/{cid}.chrtpfbdt"
            if os.path.exists(bdt):
                for _, n, d2 in souls.bnd3(d, souls.read(bdt)):
                    if souls.basename(n).endswith((".tpf", ".tpf.dcx")):
                        tex.update({nm: v for nm, v in souls.tpf(d2).items() if nm not in tex})
    if alt > 0 and os.path.exists(f"{game}/chr/c{alt:04d}.chrbnd.dcx"):
        altbnd = {souls.basename(n): d for _, n, d in souls.bnd3(souls.read(f"{game}/chr/c{alt:04d}.chrbnd.dcx"))}
        for k, d in altbnd.items():
            if k.endswith(".tpf"):
                tex.update({n: v for n, v in souls.tpf(d).items() if n not in tex})
    return tex


def qt_mul(a, b):
    """(q, t) local transforms: a * b (b in a's space)"""
    qa, ta = a
    qb, tb = b
    r = ha.qrot(qa, tb)
    return ha.qmul(qa, qb), (ta[0] + r[0], ta[1] + r[1], ta[2] + r[2])


RAG_BODY = 152


def ragdoll_blob(rag, names, full_names, full_parents, full_world, parts=None):
    """chr.bin ragdoll section (format above) + (reach, top). Each body follows the exported bone it maps to (or its
    nearest kept ancestor), by the hkx's own mapper transform (havok_ragdoll.py); bind frames from the anibnd skeleton."""
    if not rag:
        return b"", 0.0, 0.0
    parent_of = {j["child"]: j for j in rag["joints"]}
    out, reach, top = b"", 0.0, 0.0
    for k, b in enumerate(rag["bodies"]):
        name = b["bone"]
        fi = full_names.index(name) if name in full_names else 0
        bt, bq = b["world"]
        if b["local"] and name in full_names:
            (ht, hq), (lt, lq) = full_world[fi], b["local"]
            bt, bq = tuple(h + v for h, v in zip(ht, ha.qrot(hq, lt))), ha.qmul(hq, lq)
        while full_names[fi] not in names and full_parents[fi] >= 0:
            fi = full_parents[fi]
        bone = names.index(full_names[fi]) if full_names[fi] in names else 0
        bw = full_world[fi]
        wa = [bt[i] + v for i, v in enumerate(ha.qrot(bq, b["a"]))]
        wb = [bt[i] + v for i, v in enumerate(ha.qrot(bq, b["b"]))]
        for p in (wa, wb):
            reach = max(reach, math.hypot(p[0], p[2]) + b["radius"])
            top = max(top, p[1] + b["radius"])
        q = ha.qmul(export_model.qconj(bw[1]), bq)
        j = parent_of.get(k)
        out += struct.pack("<2h6f6f2f4f3f3f3f3f3f3f2h", bone, j["parent"] if j else -1,
                           *to_local(bw, wa), *to_local(bw, wb), *b["a"], *b["b"], b["radius"], b["mass"], *q, *to_local(bw, bt),
                           *(j["pivot_child"] if j else (0, 0, 0)), *(j["pivot_parent"] if j else (0, 0, 0)),
                           *(j["axis_child"] if j else (1, 0, 0)), *(j["axis_parent"] if j else (1, 0, 0)),
                           j["cone"] if j else 0, j["twist_min"] if j else 0, j["twist_max"] if j else 0,
                           parts[k] if parts else 0, 0)
    assert len(out) == RAG_BODY * len(rag["bodies"]), len(out)
    return out, reach, top


def reduce_skeleton(names, parents, ref, keep):
    """Keep the bones in `keep` (+ the root): returns (new names, parents, ref, old -> new index map, fold) where
    fold(pose) turns a full pose [(q, t)] into the reduced one, folding dropped ancestors into their kept children"""
    keep = sorted(set(keep) | {i for i, p in enumerate(parents) if p < 0})
    new_of = {o: n for n, o in enumerate(keep)}

    def kept_parent(i):
        p = parents[i]
        chain = []
        while p >= 0 and p not in new_of:
            chain.append(p)
            p = parents[p]
        return p, chain[::-1]  # nearest kept ancestor, dropped bones from it down to i's parent
    info = [kept_parent(o) for o in keep]

    def fold(pose):
        out = []
        for o, (kp, chain) in zip(keep, info):
            x = None
            for c in chain:
                x = pose[c] if x is None else qt_mul(x, pose[c])
            out.append(pose[o] if x is None else qt_mul(x, pose[o]))
        return out
    ref_pose = fold([(r[1], r[0]) for r in ref])
    n_ref = [(t, q, (1, 1, 1)) for q, t in ref_pose]
    n_parents = [new_of[kp] if kp >= 0 else -1 for kp, _ in info]
    return [names[o] for o in keep], n_parents, n_ref, new_of, fold


def _q16(c):
    return int(round(max(-1, min(1, c)) * 32767))


def _t16(c):
    return int(round(max(-7.99, min(7.99, c)) * 4096))


def append_compact_anims(path, nbones, anims):
    """Replace model.bin's (empty) anim section by compact anims at the end of the file (model.c reads both kinds).
    Compact anim: u32 id, u32 frames | 1 << 31, u8 fps, u8 rotated bones, u8 translated bones, u8 pad,
    u8 rot bone ids[], u8 trans bone ids[] (padded to 4), base pose PackedBone[bones] (16 B: q s16x4 / 32767,
    t s16x3 / 4096, pad), then per frame q s16x4 of the rotated bones and t s16x3 of the translated ones (padded to
    4). Bones whose rotation / translation never leaves the first frame's (quantized) value use the base pose.
    Sampled at 15 fps (RAM; poses are interpolated, TAE windows and root motion keep their own timing)."""
    blob = bytearray(open(path, "rb").read())
    blob += b"\0" * (-len(blob) % 16)
    anim_off = len(blob)
    for aid, baked in anims:
        fps = 15
        step = 30 // fps
        frames = baked[::step]
        if (len(baked) - 1) % step:
            frames.append(baked[-1])
        q = [[tuple(_q16(c) for c in pose[b][0]) for pose in frames] for b in range(nbones)]
        t = [[tuple(_t16(c) for c in pose[b][1]) for pose in frames] for b in range(nbones)]
        rot = [b for b in range(nbones) if any(abs(x - y) > 2 for f in q[b] for x, y in zip(f, q[b][0]))]
        tra = [b for b in range(nbones) if any(abs(x - y) > 2 for f in t[b] for x, y in zip(f, t[b][0]))]
        head = struct.pack("<II4B", aid, len(frames) | 1 << 31, fps, len(rot), len(tra), 0) + bytes(rot) + bytes(tra)
        head += b"\0" * (-len(head) % 4)
        base = b"".join(struct.pack("<4h3hh", *q[b][0], *t[b][0], 0) for b in range(nbones))
        body = bytearray()
        for i in range(len(frames)):
            body += b"".join(struct.pack("<4h", *q[b][i]) for b in rot)
            body += b"".join(struct.pack("<3h", *t[b][i]) for b in tra)
            body += b"\0" * (-len(body) % 4)
        blob += head + base + body
    struct.pack_into("<I", blob, 16, len(anims))
    struct.pack_into("<I", blob, 44, anim_off)
    open(path, "wb").write(blob)
    print(f"  compact anims: {len(blob) - anim_off} bytes for {len(anims)}")


def append_vr_anims(path, sk, anims):
    """Replace model.bin's (empty) anim section by VR clip entries at the end of the file (tools/anim_vr.py; model.c
    reads them as it does the player's): every track within ENEMY_VR_MM at the frames and the half frames
    DSR's 60 Hz sampler sees, at 30 fps where a track needs it. anims: [(id, poses per frame, poses at the half
    frames)]. Before (TECH_DEBT enemy-15): the compact layout at 15 fps, the same bytes per frame for every moving
    bone and fast swings off the spline between its keys"""
    blob = bytearray(open(path, "rb").read())
    blob += b"\0" * (-len(blob) % 16)
    anim_off = len(blob)
    for aid, baked, half in anims:
        blob += anim_vr.encode(aid, baked, sk, ENEMY_VR_MM, half)
    struct.pack_into("<I", blob, 16, len(anims))
    struct.pack_into("<I", blob, 44, anim_off)
    open(path, "wb").write(blob)
    print(f"  VR anims: {len(blob) - anim_off} bytes for {len(anims)}")


def event_anims(game, map_id, entities):
    """Anim ids the map's events play on these character entities: 2003[18] Force Animation Playback and 2004[09]
    Set Special Animation(s) (waiting, damage, cancel, death, return), with literal targets and through
    InitializeEvent arguments (the called event's parameter substitutions applied to its instructions). The boss
    entries (Taurus Demon 1010700: 11015382 waits in 9001 on the tower, then plays 9061, the jump down to the bridge)
    are played by these alone: no battle script names them."""
    import emevd
    E = emevd.load(map_id, game)
    C = emevd._common(game)
    out = set()

    def visit(ev, args):
        for ii, ins in enumerate(ev.instrs):
            if (ins.bank, ins.id) not in ((2003, 18), (2004, 9)) or not ins.defn or ins.args is None:
                continue
            vals = ins.args
            if args is not None:
                subs = [(dst, src, n) for i, dst, src, n, _ in ev.params if i == ii]
                if not subs:
                    continue  # literal: counted once by the plain pass
                raw = bytearray(ins.raw)
                for dst, src, n in subs:
                    if src + n <= len(args):
                        raw[dst:dst + n] = args[src:src + n]
                try:
                    vals, _ = emevd.decode_args(ins.defn, bytes(raw))
                except ValueError:
                    continue
            if vals[0] not in entities:
                continue
            out.update(v for v in (vals[1:2] if ins.bank == 2003 else vals[1:6]) if isinstance(v, int) and v >= 0)

    for ev in E.events:
        visit(ev, None)
    for ev in E.events:
        for ins in ev.instrs:
            if (ins.bank, ins.id) == (2000, 0) and ins.args and len(ins.raw) > 8:
                target = E.by_id.get(ins.args[1]) or C.by_id.get(ins.args[1])
                if target:
                    visit(target, ins.raw[8:])
    return out


def turn_set(P, npc):
    """EnemyTurnAnim's settings for an NpcParam row (FUN_14037F7B0 / FUN_14039E8B0 / FUN_14039E0F0): the MoveParam row
    moveAnimId's turnL, trunR, largeTurnL, largeTurnR (-1: none), 606, the threshold 5 deg (35 for moveType 4), and
    the flags moveType 4 (+0x34: a playing turn anim may be replaced), isMoveAnimWait (+0x35: a turn anim hands over to
    the plain turn 90 % through), moveType (9: another controller class, FUN_14039C2D0, not decoded)"""
    mv = P["MoveParam"].get(npc["moveAnimId"])
    f = mv[1] if mv else {}
    t = npc["moveType"]
    # then the character's Havok collision layer (enemy.c chr_layer: 5 with NpcParam useRagdoll, the big creatures,
    # else 2: FrpgCollisionFilter, LIVE) and with NpcParam isUnduration its maxUndurationAng (deg; enemy.c undulate: the
    # body leans to the ground; 0: it does not)
    return (f.get("turnL", -1), f.get("trunR", -1), f.get("largeTurnL", -1), f.get("largeTurnR", -1), 606,
            35.0 if t == 4 else 5.0, int(t == 4), int(npc.get("isMoveAnimWait", 0)), t, 5 if npc.get("useRagdoll") else 2,
            min(255, int(npc.get("maxUndurationAng", 0))) if npc.get("isUnduration") else 0, 0, 0, 0)


def lean_set(P, npc):
    """the walk and the run loops of a character that leans into its turns (moveType 4 and 5: NS_FRPG::WalkAnim_Bird, rats and
    dogs; enemy.c): straight, turning a little to the left, right, hard to the left, right. 0 for the others"""
    mv = P["MoveParam"].get(npc["moveAnimId"])
    if not mv or npc["moveType"] not in (4, 5):
        return (0,) * 10
    return tuple(max(0, mv[1][f"fly{g}{k}"]) for g in ("Walk", "Dash") for k in ("F", "FL", "FR", "FL2", "FR2"))


def think_values(think, npc):
    ex = [0.0] * 24
    for i, f in enumerate(EXCEL):
        if f and f in think:
            ex[i] = float(think[f])
    ex[6] = 1.0  # bMoveOnHearSound
    ex[12] = 1.0 if think["callHelp_CallValidRange"] > 0 else 0.0   # callHelp_IsCall
    ex[13] = 1.0 if think["callHelp_ReplyBehaviorType"] >= 0 and think["callHelp_CallValidRange"] >= 0 else 0.0
    ex[16] = float(think.get("callHelp_MinWaitTime", 0))           # callHelp_DelayTime (no own field)
    return ex


def attack_effects(P, a, behaviour):
    """the SpEffects an AtkParam's hit puts on (spEffectId0-4), and its behaviour's category (which of the attacker's own
    effects count: speffect.h SPC_*)"""
    return (*(a.get(f"spEffectId{k}", -1) for k in range(5)), behaviour["category"])


def main():
    game, cid, map_id, out_dir = sys.argv[1], sys.argv[2], sys.argv[3], sys.argv[4]
    lod_m = (float(sys.argv[5]) if len(sys.argv) > 5 else 0.0, float(sys.argv[6]) if len(sys.argv) > 6 else 25.0)
    # the levels some distance draws: LOD0 within lod_m[0], LOD1 from there to lod_m[1], LOD2 beyond
    levels = [k for k, on in ((0, lod_m[0] > 0), (1, lod_m[1] > lod_m[0]), (2, True)) if on]
    tex_max = int(sys.argv[7]) if len(sys.argv) > 7 else 128
    max_bones = max(PALETTE, min(MAX_SKELETON, int(sys.argv[8]) if len(sys.argv) > 8 else PALETTE))
    chr_dir = os.path.join(game, "chr")
    P = souls.game_params(game)
    msb = souls.read(f"{game}/map/MapStudio/{map_id}.msb")
    pairs, entities = [], set()
    for model, npc_id, think_id, entity, *_ in enemy_parts(msb, map_id):
        if model == cid and (npc_id, think_id) not in pairs:
            pairs.append((npc_id, think_id))
        if model == cid and entity > 0:
            entities.add(entity)
    if not pairs:
        raise SystemExit(f"{cid}: no placement in {map_id}")
    variants = []
    for npc_id, think_id in pairs:
        npc = P["NpcParam"][npc_id][1]
        tid = think_id if think_id in P["NpcThinkParam"] else npc["aiThinkId"]
        variants.append((npc_id, tid, npc, P["NpcThinkParam"][tid][1]))
    npc0 = variants[0][2]

    anibnd = {souls.basename(n): d for _, n, d in souls.bnd3(souls.read(f"{chr_dir}/{cid}.anibnd.dcx"))}
    skel = next(k for k in anibnd if k.lower() == "skeleton.hkx")
    names, parents, ref = ha.skeleton(anibnd[skel])
    sk_index = {n: i for i, n in enumerate(names)}
    chrbnd = {souls.basename(n): d for _, n, d in souls.bnd3(souls.read(f"{chr_dir}/{cid}.chrbnd.dcx"))}
    fb = chrbnd[f"{cid}.flver"]
    F = souls.flver(fb)
    tex = textures_of(game, cid, chrbnd, npc0.get("normalChangeTexChrId", 0))
    bw = bind_world(F["bones"])

    shown_nn = set()
    for _, _, npc, _ in variants:
        shown_nn |= {k for k in range(16) if npc.get(f"modelDispMask{k}", 0)}
    def build(sk_map):
        mb = ChrMeshBuilder(sk_map, tex_max)
        shown = 0
        for m in F["meshes"]:
            mat, bits = m["material"], 0
            if mat.startswith("#") and mat[3:4] == "#" and mat[1:3].isdigit():
                nn = int(mat[1:3])
                if nn not in shown_nn or nn > 15:
                    continue
                bits = 1 << (8 + nn)
            # each level's face set (a mesh without one: its first plain face set), the levels sharing one face set
            # merged; one shared by every level is drawn at all distances (no level bit)
            plain = [f for f in m["facesets"] if not f[0] & 0x80000000]
            if not plain:
                continue
            by_fs = {}
            for k in levels:
                f = next((f for f in m["facesets"] if f[0] == LODS[k]), plain[0])
                by_fs.setdefault(id(f), [f, 0])[1] |= 1 << (LOD_SHIFT + k)
            d = tex.get(m["diffuse"])
            col = (souls.dds_average(d) if d else None) or (160, 150, 130)
            for f, lb in by_fs.values():
                mb.add(F, bw, m, f, mb.texture(m["diffuse"], d), col, bits=bits | (lb if len(by_fs) > 1 else 0),
                       spec=tex.get(m["diffuse"] + "_s"))  # metal / specular per vertex (export_model.spec_terms)
            shown += 1
        return mb, shown
    mb, shown = build(sk_index)
    beh, atk = P["BehaviorParam"], P["AtkParam_Npc"]
    dmy_by_ref = {}
    for r, pos, parent, attach in dummies(fb):
        dmy_by_ref.setdefault(r, (pos, parent, attach))

    def dmy_local(ref_id, by_ref=None):
        """Dummy poly -> (skeleton bone, position in that bone's space); by_ref: another table than the first of an
        id's"""
        by_ref = by_ref or dmy_by_ref
        if ref_id not in by_ref:
            return 0, (0.0, 0.0, 0.0)
        pos, parent, attach = by_ref[ref_id]
        world = pos
        if 0 <= parent < len(bw):
            t, q = bw[parent]
            r = ha.qrot(q, pos)
            world = (t[0] + r[0], t[1] + r[1], t[2] + r[2])
        bone = attach if attach >= 0 else parent
        sk, fbone = mb.skeleton_bone(F, bone) if bone >= 0 else (0, -1)
        b = bw[fbone] if fbone >= 0 else ((0, 0, 0), (0, 0, 0, 1))
        return sk, to_local(b, world)

    def guard_row(judge):
        """a guard's AtkParam_Npc row (id, fields) by its flag 3's BehaviorJudgeID"""
        b = beh.get(200000000 + npc0["behaviorVariationId"] * 1000 + judge)
        a = atk.get(b[1]["refId"]) if b and b[1]["refId"] >= 0 else None
        return (b[1]["refId"], a[1]) if a else (0, None)

    def attack_row(etype, p):
        """the BehaviorParam and AtkParam_Npc rows of an attack event: AttackBehavior (1: by the character's own
        BehaviorJudgeID) or CommonBehavior (5: by the row's id. A step into somebody, a fall on them, a body that flies:
        FUN_140341580 starts it as FUN_140341490 the other)"""
        if etype not in (1, 5) or not p:
            return None, None
        b = beh.get(p[1] if etype == 5 else 200000000 + npc0["behaviorVariationId"] * 1000 + p[2])
        return b, atk.get(b[1]["refId"]) if b and b[1]["refType"] == 0 and b[1]["refId"] >= 0 else None

    def hit_shapes(a):
        """the up to four hit shapes of an AtkParam row: first and second dummy poly (the same: a sphere), radius"""
        return [(a[f"hit{k}_DmyPoly1"], a[f"hit{k}_DmyPoly2"] if a[f"hit{k}_DmyPoly2"] > 0 else a[f"hit{k}_DmyPoly1"],
                 a[f"hit{k}_Radius"]) for k in range(4) if k == 0 or (a[f"hit{k}_Radius"] > 0 and a[f"hit{k}_DmyPoly1"] > 0)]

    # anim set: essentials + script constants (+ offset versions)
    goal_ids = {t["battleGoalID"] for _, _, _, t in variants} | {t["logicId"] for _, _, _, t in variants}
    # the player's throws on this character (ThrowParam AtkChrId 0: backstab / riposte): its side of each, plus the
    # generic rows' (DefChrId 0) reactions when it has those anims
    chr_num = int(cid[1:]) if cid[1:].isdigit() else -1
    throw_anims = {f["defAnimId"] for _, f in P["ThrowParam"].values()
                   if f["AtkChrId"] == 0 and f["DefChrId"] in (chr_num, 0) and f["defAnimId"] > 0}
    ev_anims = event_anims(game, map_id, entities) if entities else set()
    # the turn-in-place anims (EnemyTurnAnim, FUN_14039E8B0: MoveParam turnL / trunR / largeTurnL / largeTurnR of the
    # NpcParam's moveAnimId row, and 606, FUN_14039E8B0's fixed alternative to the large turns), kept with the essentials
    turn_anims = {a for _, _, npc, _ in variants for a in turn_set(P, npc)[:5] if a > 0}
    # MAX_ANIMS keeps the first ones: the essentials and the events' anims, then the script constants (attacks, throws),
    # the turn anims last (a type over the cap loses those first: turn_step falls back to the plain turn without them;
    # ranked with the essentials they had pushed the Burg hollows' 9000 / 9010 and other types' attacks out)
    script = script_anims(game, map_id, goal_ids)
    guards = set(GUARD_ANIMS) if 9910 in script or any(npc["physGuardCutRate"] > 0 for _, _, npc, _ in variants) else set()
    if guards and 9920 in script:
        guards |= set(GUARD2_ANIMS)
    base = set(ANIMS) | guards | {a for _, _, npc, _ in variants for a in lean_set(P, npc) if a > 0}
    want = sorted(base | turn_anims | throw_anims | script | ev_anims |
                  {t["callHelp_CallActionId"] for _, _, _, t in variants if t["callHelp_CallActionId"] > 0},
                  key=lambda a: (0 if a in base or a in ev_anims else 2 if a in turn_anims else 1, a))
    offsets = sorted({npc["animIdOffset"] for _, _, npc, _ in variants if npc["animIdOffset"] > 0})
    ids = []
    for aid in want:
        if f"a00_{aid:04d}.hkx" in anibnd:
            ids.append(("a00", aid, aid))
        for off in offsets:
            pre = f"a{off // 10000:02d}"
            if f"{pre}_{aid:04d}.hkx" in anibnd:
                ids.append((pre, aid, off + aid))
    if not any(i[2] == 0 for i in ids):  # characters without a00_0000 (c1000): their first anim as the idle
        first = sorted(k for k in anibnd if k.endswith(".hkx") and k.lower() != "skeleton.hkx")
        if first:
            ids.insert(0, (first[0][:3], int(first[0][4:8]), 0))
    if len(ids) > MAX_ANIMS:  # (said, not silent: an anim the AI asks for may be among them)
        print(f"  c{chr_num:04d}: {len(ids)} anims over the {MAX_ANIMS} a type may have, left out: "
              f"{[i[2] for i in ids[MAX_ANIMS:]]}")
    ids = ids[:MAX_ANIMS]
    tae_name = next((k for k in anibnd if k.endswith(".tae")), None)
    tae = souls.tae(anibnd[tae_name]) if tae_name else {}

    # skeleton reduction (palette room): the bones carrying the most vertex weight plus hit-capsule bones; vertices of
    # the others ride on their nearest kept FLVER ancestor (cloth / feather bones: no cloth simulation here anyway)
    capsule_bones = set()
    for pre, aid, full in ids:
        for etype, s_, e_, p in tae.get(full, tae.get(aid, {})).get("events", []):
            _, a = attack_row(etype, p)
            for d1, d2, _ in hit_shapes(a[1]) if a else ():
                capsule_bones |= {dmy_local(d1)[0], dmy_local(d2)[0]}
    # ragdoll (c####.hkx in the chrbnd): its bodies are the hit capsules and the death ragdoll; their bones stay
    rag = havok_ragdoll.ragdoll(chrbnd[f"{cid}.hkx"]) if f"{cid}.hkx" in chrbnd else None
    full_names, full_parents, full_world = list(names), list(parents), ha.world(parents, ref)
    for b in (rag["bodies"] if rag else []):
        if b["bone"] in sk_index:
            capsule_bones.add(sk_index[b["bone"]])
    fold = None
    full_bones = len(names)
    if len(names) > PALETTE:
        weight = {}
        for v in mb.verts:
            weight[v[3]] = weight.get(v[3], 0) + v[5] / 255
            weight[v[4]] = weight.get(v[4], 0) + 1 - v[5] / 255
        keep = set(capsule_bones) | {i for i, p in enumerate(parents) if p < 0}
        for b in sorted(weight, key=lambda b: -weight[b]):
            if len(keep) >= max_bones:
                break
            keep.add(b)
        names, parents, ref, _, fold = reduce_skeleton(names, parents, ref, keep)
        mb, shown = build({n: i for i, n in enumerate(names)})
        print(f"  skeleton {full_bones} -> {len(names)} bones (by vertex weight + capsule bones + roots)")
    anims, info, windows, roots, roots_y = [], [], [], [], []
    ref_full = ha.skeleton(anibnd[skel])[2]
    for pre, aid, full in ids:
        key = f"{pre}_{aid:04d}.hkx"
        nf, fps, baked = bake(anibnd, pre, aid, ref_full)
        # (the half frames: what DSR's 60 Hz sampler sees between two frames, the VR encoder's check: anim_vr.py)
        half = bake(anibnd, pre, aid, ref_full, [f + 0.5 for f in range(nf - 1)])[2] if nf > 1 else None
        if fold:
            baked = [fold(pose) for pose in baked]
            half = half and [fold(pose) for pose in half]
        anims.append((full, baked, half))
        root = souls.root_motion(anibnd[key])
        x0, _, z0, w0 = root[0] if root else (0, 0, 0, 0)
        first_root = len(roots)
        roots += [(x - x0, z - z0, w - w0) for x, _, z, w in root]
        events = tae.get(full, tae.get(aid, {})).get("events", [])
        # root height (from the anim start) of the anims with an IGNORE_GRAVITY window and some vertical motion
        y0 = root[0][1] if root else 0
        if any(et == 0 and p[0] == 27 for et, _, _, p in events) and any(abs(r[1] - y0) > 0.05 for r in root):
            first_y = len(roots_y)
            roots_y += [r[1] - y0 for r in root]
        else:
            first_y = -1
        # it ends with its motion, not with its last event (live DSR, the hollow's: 2000 at 40 of the 50 frames its events
        # last, 9600 at 50 of 100, 9910 at 80 of 98); a death to its last event: its flag 12 starts the ragdoll
        length = (nf - 1) / 30
        if 2200 <= full % 10000 < 2300:
            length = max([e[2] for e in events] + [length])
        first_win = len(windows)
        for etype, s, e, p in sorted(events, key=lambda e: e[1]):
            if etype == 0 and p[0] in FLAGS:
                grow, gd = guard_row(p[2]) if p[0] == 3 else (0, None)
                windows.append((p[0], 0, 0, 0, grow, s, e, gd["guardRate"] if gd else 0,
                                gd["guardBreakRate"] if gd else 0, 0, (0, 0, 0), (0, 0, 0), 1.0, 0, 0, 0, 0, 0, 0,
                                (0, 0, 0, 0, 0, 0), 0.0, 0.0, 0))
            elif etype == 231 and p and 0 <= p[0] < 20000:  # event message (EMEVD 4[08] Character Has Event
                # Message: the Taurus Demon's 3008 / 3009 jump attacks send 710 / 700, m10_01 event 11015386 aligns it)
                windows.append((EVENT_MSG + p[0], 0, 0, 0, 0, s, e, 0, 0, 0, (0, 0, 0), (0, 0, 0), 1.0, 0, 0, 0, 0, 0,
                                0, (0, 0, 0, 0, 0, 0), 0.0, 0.0, 0))
            elif etype == 224 and p:  # the turn speed (deg/s) while it lasts (FUN_14033FD90 case 0xE0 ->
                # [ChrCtrl+0x48]+0x98; -1 outside: NpcParam turnVellocity): its value in the phys field (enemy.c W_TURN_SPEED)
                spd = struct.unpack("<f", struct.pack("<I", p[0] & 0xFFFFFFFF))[0]
                windows.append((-2, 0, 0, 0, 0, s, e, spd, 0, 0, (0, 0, 0), (0, 0, 0), 1.0, 0, 0, 0, 0, 0, 0,
                                (0, 0, 0, 0, 0, 0), 0.0, 0.0, 0))
            elif etype == 226 and s < 0.02:  # SetKnockbackPercent: what a reaction lets through of a push, read as the
                # push starts (enemy.c W_KNOCK): the % in the phys field
                windows.append((-5, 0, 0, 0, 0, s, e, p[0], 0, 0, (0, 0, 0), (0, 0, 0), 1.0, 0, 0, 0, 0, 0, 0,
                                (0, 0, 0, 0, 0, 0), 0.0, 0.0, 0))
            elif etype in (66, 67, 302, 401) and p and p[0] > 0:  # AddSpEffect: held (the thrust weakness 31), or once
                windows.append((-3 if etype < 302 else -4, 0, 0, 0, p[0], s, e, 0, 0, 0, (0, 0, 0), (0, 0, 0), 1.0, 0, 0, 0, 0, 0, 0,
                                (0, 0, 0, 0, 0, 0), 0.0, 0.0, 0))
            elif etype in (1, 5):  # AttackBehavior: AttackType, AttackIndex, BehaviorJudgeID; CommonBehavior: AttackIndex, its row
                b, a = attack_row(etype, p)
                if not a:
                    continue
                arow, a = b[1]["refId"], a[1]
                # (in the reduced skeleton's numbers already: mb was built anew with its names)
                for k, (d1, d2, radius) in enumerate(hit_shapes(a)):
                    ba, pa = dmy_local(d1)
                    bb, pb = dmy_local(d2)
                    windows.append((-6 if k else -1, ba, bb, a["dmgLevel"], arow, s, e, a["atkPhys"], radius,
                                    a["atkSuperArmor"], pa, pb, a["atkPhysCorrection"] / 100 or 1.0, a["atkAttribute"],
                                    *(a[f"atk{q}"] * (a[f"atk{q}Correction"] / 100 or 1.0) for q in ("Mag", "Fire", "Thun")),
                                    a["atkStam"] * (a["atkStamCorrection"] / 100 or 1.0), a["disableGuard"],
                                    attack_effects(P, a, b[1]), a["knockbackDist"], a["hitStopTime"], a["guardAtkRate"]))
        info.append((full, length, first_win, len(windows) - first_win, first_root, len(roots) - first_root, first_y,
                     next((e for t, _, e, _ in events if t == 16), -1.0)))

    os.makedirs(out_dir, exist_ok=True)
    write_model(os.path.join(out_dir, "model.bin"), names, parents, ref, mb, [])
    append_vr_anims(os.path.join(out_dir, "model.bin"), anim_vr.Skeleton(names, parents, ref), anims)
    HDR, VAR, WIN = 80, 444, 120
    var_off = HDR
    anim_off = var_off + VAR * len(variants)
    win_off = anim_off + 32 * len(info)
    root_off = win_off + WIN * len(windows)
    rag_off = root_off + 12 * len(roots)
    rag_blob, reach, top = ragdoll_blob(rag, names, full_names, full_parents, full_world,
                                        havok_ragdoll.hit_parts(rag, chrbnd.get(f"{cid}.hkxpwv")))
    hide_bits = 0
    var_blob = b""
    for npc_id, tid, npc, t in variants:
        show = sum(1 << (8 + k) for k in range(16) if npc.get(f"modelDispMask{k}", 0))
        hide_bits |= show
        v = struct.pack("<6iI5f11f4i2fi", npc_id, tid, npc["hp"], t["logicId"], t["battleGoalID"],
                        npc["animIdOffset"], show, npc["hitRadius"], npc["hitHeight"], npc["turnVellocity"],
                        npc["def_phys"],
                        npc["superArmorDurability"], t["eye_dist"], t["eye_angX"], t["eye_angY"], t["ear_dist"],
                        t["ear_soundcut_dist"], t["nearDist"], t["midDist"], t["farDist"], t["outDist"],
                        t["SightTargetForgetTime"] / FORGET_FPS, t["SoundTargetForgetTime"] / FORGET_FPS,
                        t["goalAction_ToCaution"], t["goalID_ToCaution"], t["goalAction_ToFind"], t["goalID_ToFind"],
                        t["callHelp_CallValidRange"], t["callHelp_CallValidMinDistTarget"], npc["teamType"])
        v += struct.pack("<24f", *think_values(t, npc))
        v += struct.pack("<9fi", npc["def_mag"], npc["def_fire"],
                         npc["def_thunder"], npc["def_slash"], npc["def_blow"],
                         npc["def_thrust"], t["nose_dist"], t["ear_angX"], t["ear_angY"], t["skipArrivalVisibleCheck"])
        # NpcParam weight (kg): the capsule push share (enemy.c); lockDist (m): the lock-on's extra radius (combat.c)
        v += struct.pack("<2f8i4h", npc["weight"], npc["lockDist"], *(npc[f"spEffectID{k}"] for k in range(8)),
                         *(npc[f"resist_{k}"] for k in ("poison", "desease", "blood", "curse")))
        # the damage parts' rates by part id 0..9 (FUN_14052e560: 1-6 partsDamageRate1-6, 7 weakPartsDamageRate, 8 / 9
        # partsDamageRate7 / 8) and partsDamageType (0: a hit in an attack's core is x1.125, the rates unused: FUN_14034b250)
        prates = [1.0] + [npc[f"partsDamageRate{k}"] for k in range(1, 7)] + [npc["weakPartsDamageRate"],
                                                                            npc["partsDamageRate7"], npc["partsDamageRate8"]]
        v += struct.pack("<10fi", *prates, npc["partsDamageType"])
        # the turn-in-place controller (enemy.c turn_step): its anims, the angle it starts a turn anim past (deg), and
        # NpcParam moveType 4's flag +0x34 / isMoveAnimWait's +0x35
        v += struct.pack("<5if8B", *turn_set(P, npc))
        # its guard and stamina: the cuts (phys / magic / fire / lightning, %), staminaGuardDef, guardAngle (deg, 0: 90), its
        # stamina and how much comes back a second, the status effects' cuts (%), guardLevel, and what repels a blow on its
        # open body (defFlickPower, flickDamageCutRate %), and how much of a push it does not take (knockbackRate %)
        v += struct.pack("<8f4B4h", *(npc[f"{k}GuardCutRate"] for k in ("phys", "mag", "fire", "thun")),
                         npc["staminaGuardDef"], npc["guardAngle"], npc["stamina"], npc["staminaRecoverBaseVel"],
                         *(max(0, min(100, npc[f"{k}GuardResist"])) for k in ("poison", "disease", "blood", "curse")),
                         npc["guardLevel"], npc["defFlickPower"], npc["flickDamageCutRate"], npc["knockbackRate"])
        v += struct.pack("<10h", *lean_set(P, npc))
        assert len(v) == VAR, len(v)
        var_blob += v
    spine = next((i for i, n in enumerate(names) if "spine" in n.lower()), -1)
    assert all(p < i for i, p in enumerate(parents)), f"{cid}: a parent after its child"
    # the lock-on points (FUN_140810180: one per dummy poly 220-227 the model has, every one of a repeated id; 228 is
    # the camera's push-out sphere, not a point), after the root heights
    locks = []
    for r, pos, parent, attach in sorted((d for d in dummies(fb) if 220 <= d[0] <= 227), key=lambda d: d[0]):
        dmy_by_ref_one = {r: (pos, parent, attach)}
        locks.append((*dmy_local(r, dmy_by_ref_one), r))
    if len(locks) > 8:
        print(f"{cid}: {len(locks)} lock points, the first 8 kept (enemy.c COMBAT_LOCK_PTS)")
        locks = locks[:8]
    lock_off = rag_off + len(rag_blob) + 4 * len(roots_y)
    hdr = struct.pack("<4s9Ii3I2f2I2f", b"DSRC", 23, len(info), len(windows), len(variants), anim_off, win_off, root_off,
                      var_off, hide_bits, spine, len(names), rag_off, len(rag_blob) // RAG_BODY, reach, top, lock_off,
                      len(locks), *lod_m)
    assert len(hdr) == HDR
    body = var_blob + b"".join(struct.pack("<if4Iif", *i) for i in info)
    body += b"".join(struct.pack("<4hi5f6ffi3ffi6i2fi", t, ba, bb, lvl, arow, s, e, dmg, rad, poise, *pa, *pb, rate,
                                 attr, *el, stam, noguard, *st, kb, hs, rep)
                     for t, ba, bb, lvl, arow, s, e, dmg, rad, poise, pa, pb, rate, attr, *el, stam, noguard, st, kb, hs, rep
                     in windows)
    body += b"".join(struct.pack("<3f", *r) for r in roots)
    body += rag_blob
    body += b"".join(struct.pack("<f", y) for y in roots_y)  # root heights: at rag_off + rag bodies * 148
    body += b"".join(struct.pack("<2h3f", bone, r, *pos) for bone, pos, r in locks)
    assert HDR + len(body) == lock_off + 16 * len(locks)
    with open(os.path.join(out_dir, "chr.bin"), "wb") as f:
        f.write(hdr + body)
    print(f"{cid}: {len(variants)} variants {[(n, t) for n, t, _, _ in variants]}, {shown} meshes, {len(mb.tris)} tris, "
          f"{len(names)} bones, {len(anims)} anims {[i[2] for i in ids]}, {len(windows)} windows, "
          f"{len(rag_blob) // RAG_BODY} ragdoll bodies")


if __name__ == "__main__":
    main()
