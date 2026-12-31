"""Export the player data the PS2 character prototype uses into player.gd (tools/gamedata.py; packed into c0000.pak,
layout in the committed src/player_data.h, generated from weapon_moves.MOVES / FLAGS / RECORD below without the game).
Sources (all read from the installed game): c0000 TAE timelines and Havok root motion of every anim weapon_moves.py
exports (the moves resolved for the carried weapons), BehaviorParam_PC stamina costs, CharaInitParam (Warrior start).
Usage: export_player.py <game dir> <out.gd>"""
import math, struct, sys, os

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gamedata, havok_anim, souls, weapon_moves
from gamedata import CHAR, FLOAT, INT, S16, Ptr, Struct

# Movement sets (MoveParam rows, src/player_loco.c move_set): the Dark Wood Grain Ring's, light, medium, heavy,
# overloaded; then the same disguised, in deep water, with an iron body
MOVE_SETS = tuple(g + c for g in (0, 20, 40, 60) for c in (16, 0, 5, 10, 15))

# Played by the event Lua, which goes on at OnChrAnimEnd: the Havok clip's end, not the TAE's last event (their sound
# events run past it, e.g. 7700: clip 66 frames = 2.17 s, TAE to 5.2 s). (Every one-shot anim now ends at its clip:
# main() below; these are listed for the loops among them too.)
CLIP_LENGTH = {7697, 7698, 7699, 7700, 7701, 7702, 7710, 7711, 7712, 7720, 7721, 7722}
# The death anims keep the TAE's last event as their length: player.c respawns once they have played, a wait that
# stands in for DSR's event-script timing (TECH_DEBT a4-4), not for their clips (6170 / 6173 are 1-frame poses)
DEATH_TAE_LENGTH = {6065, 6067, 6070, 6170, 6073, 6173, 6183}
# ChrActionFlag (TAE event 0) values the controller reads; names from DSAnimStudio's TAE.Template.DS1.xml
FLAGS = {4: "RH_ATTACK_CANCEL", 7: "DISABLE_TURNING", 8: "INVINCIBLE", 11: "MOVE_CANCEL", 26: "STEP_CANCEL",
         27: "IGNORE_GRAVITY", 32: "GENERIC_CANCEL", 41: "STAGGERED", 51: "DISABLE_FALL_MOTION"}
# Value ramps over an event window (Grad): TAE 300 ChrActionGradient with output 27 = gravity multiplier
# (FUN_1403410f0 -> ctx+0x448 -> proxy+0x1E4), TAE 236 RootMotionReduction (FUN_140343660 -> ctx+0x198)
GRAD_GRAVITY, GRAD_ROOT_REDUCTION = 27, 236
# TAE 300 with an Anim Cancel flag as its output (FUN_1403410f0): the flag is set early while an input of the character
# is below the ramp's value (input 1: vt+0x580, the position inside the equip load class; 2: vt+0x588, the attacking
# weapon's EquipParamWeapon.weaponWeightRate). Every such ramp in c0000 runs 0 -> 1 (asserted), so one Window per
# (input, start, end) carries them: type CANCEL_RAMP | input << 8 | the flags as bits of RAMP_FLAGS (12 B against 20 B
# a Grad per flag: an attack set's weapons.pak entry must fit one run of the weapon region). Inputs 3 / 4 / 5
# (vt+0x570, chr+0x404, vt+0x198) are not modelled and not exported
CANCEL_RAMP, RAMP_INPUTS, RAMP_FLAGS = 0x4000, (1, 2), (4, 11, 16, 22, 26, 29, 31, 32)
# (the "Anim Cancel" ChrActionFlags, DSAnimStudio TAE.Template.DS1: 4 RH Attack, 11 By Movement Key Input,
# 16 LH Attack, 22 LH Guard, 26 Step Movement, 29 Magic, 31 Item, 32 Generic)
ITEM_USE = -600  # Window type of TAE 65 (ConsumeCurrentGoods): the moment the quick item takes effect
EZ_MESSAGE = -300  # Window type of a TAE 231 EzState message n: EZ_MESSAGE - n (SP regen windows use -2 .. -257)
# Window type at the anim's first AttackBehavior (1) / PCBehavior (307) event: DSR takes the attack's stamina there,
# not at the anim's start (TECH_DEBT esd-3; live trace: a23 3000's 20 leave at 0.534 s, its event starts at 0.533 s)
STAMINA_AT = -700
# Window type of an AttackBehavior of AttackType 64 "Parry" (DSAnimStudio TAE.Template.DS1): the parry window (the
# shields' a48 5100: 0-0.23 s); the same event is also a -1 window
PARRY_AT = -800
# Window type of TAE 232 AllowVerticalTorsoAim (u8 x 4, AnimData.torso): the anim's torso tilts toward the aim's pitch
# over the window (src/player_draw.c torso_aim; DSR's ArrowTurnAnim, PlayerCtrl+0x310: FUN_14039BD40)
TORSO_AIM = -900
# Window type of ChrActionFlag 3, a guard: GUARD_J - judge, the BehaviorParam_PC row (the guarding weapon's variation)
# whose AtkParam_Pc row says how good a guard it is (430 a raised shield, 600 a parry's); flag 3 is a window of its own too
GUARD_J = -1000
# Window type of TAE 226 SetKnockbackPercent: KNOCK_PCT - %, what a reaction lets through of the push of its blow
# (src/combat.c combat_player_knock_share). DSR reads it once, as the push starts, so only a window that is on from the
# anim's start counts: the attacks' 80 % (over their blow) is never read, every reaction seen cuts the attack first
KNOCK_PCT, KNOCK_START = -2100, 0.02
PARRY_TYPE = 64
# Window types naming a BehaviorParam_PC row by its BehaviorJudgeID j, which the weapon's behaviorVariationId completes
# at run time (row 100000000 + variation x 1000 + j; combat_data's behaviour rows, src/player_weapon.c anim_stamina):
# BEH_J - j an AttackBehavior (1) / PCBehavior (307) event, BEH_C - j a PCBehavior of type bit 4 (a00's rolls, jumps,
# falls and landings: the common row j, variation 0, no stamina), THROW_J - j a ThrowAttackBehavior (304), ATK_J - j
# an AttackBehavior's or a weapon PCBehavior's hit window (src/combat.c: the row's AtkParam_Pc, swept on the anim's
# weapon or the body by its hitSourceType)
BEH_J, BEH_C, THROW_J, ATK_J = -12000, -14000, -16000, -18000
JUDGE_MAX = 2000
# Window types of a weapon trail (TAE 118 SpawnFFX_Blade of the right weapon, src/trail.c): TRAIL_B - base dummy poly,
# TRAIL_T - tip, two windows over the same time
TRAIL_B, TRAIL_T, DUMMY_MAX = -20000, -21000, 1000
# Window types of a BulletBehavior (TAE 2: DummyPolyID, unk, BehaviorJudgeID): BULLET_J - judge (the weapon variation's
# BehaviorParam_PC row, refType 1: its Bullet row, src/bullet.c; a weapon special's shockwave / wave / burst, a bow's
# arrow) and BULLET_D - the dummy poly it leaves from (c0000's body dummies: 1 the right hand, 3 the left, 9 the
# pelvis, 100 / 101 / 111 along the right weapon), two windows over the same time
BULLET_J, BULLET_D = -22000, -24000
# Window type of TAE 66 / 67 (AddSpEffect): FX_ON - the SpEffectParam row that is on the player while it lasts
# (FUN_140341f20): 31, a thrust hurts more, over every attack and roll
FX_ON = -25000
# Window type of TAE 302 / 401: FX_ONCE - the SpEffectParam row put on the player once, at the event's first frame
# (FUN_140343710): 39 as a landing starts, 1520 / 1530 the dragon stones, 55 the kindling
FX_ONCE, FX_ONCE_MAX = -5000, 5000
# Window type of TAE 33 SwitchWeapon (FUN_140341980): SWITCH_WEAPON - slot (src/player_bow.c), 0 / 1 the left / right
# hand's other weapon (a00 80-83 / 60-63), 2 / 3 its other ammo (a00 96 / 95)
SWITCH_WEAPON = -11000
# Window type of TAE 32 (the hold style: FUN_1403418f0, the TAE dispatcher FUN_14033fd90's case 0x20, writes its value
# to the hold style, chr+0x198[0]): HOLD_STYLE - style, 1 / 3 (the hold changes a00 90-93 put the left weapon away and
# set 3, a10 40-42 let go with the left hand and set 1; src/player_bow.c)
HOLD_STYLE = -10000
TAE_BLADE = 118  # SpawnFFX_Blade (DSAnimStudio TAE.Template.DS1.xml): FFXID s32, DummyPolySource s16, BladeBase s16, ..
WARRIOR = 3000


WINDOW = Struct("Window", [("type", S16), ("start", FLOAT), ("end", FLOAT)],
                "type: ChrActionFlag id, or -1 hit, -2 - sp regen %, ITEM_USE, STAMINA_AT, PARRY_AT, TORSO_AIM, "
                "EZ_MESSAGE - n, "
                "BEH_J / BEH_C / THROW_J / ATK_J / BULLET_J - judge, TRAIL_B / TRAIL_T / BULLET_D - dummy, "
                "FX_ON / FX_ONCE - SpEffect, SWITCH_WEAPON - slot, HOLD_STYLE - style, GUARD_J - judge, KNOCK_PCT - %")
ROOT = Struct("RootSample", [("x", FLOAT), ("z", FLOAT), ("yaw", FLOAT)], "30 fps; forward is -z")
GRAD = Struct("Grad", [("type", S16), ("start", FLOAT), ("end", FLOAT), ("v0", FLOAT), ("v1", FLOAT)],
              "value ramp from v0 at start to v1 at end: type 27 gravity multiplier, 236 root-motion reduction")
ANIM = Struct("AnimData", [("name", Ptr(CHAR)), ("id", INT), ("key", INT), ("length", FLOAT), ("loop", INT),
                           ("speed", FLOAT), ("win", Ptr(WINDOW)), ("nwin", INT), ("root", Ptr(ROOT)),
                           ("nroot", INT), ("grad", Ptr(GRAD)), ("ngrad", INT), ("blend", FLOAT), ("move", INT),
                           ("torso", INT)],
              "id: model.bin's anim id (the clip it plays; -1 none); key: ESD anim id as resolved by c1_3: a00 ids as "
              "they are, every other set (aNN) NN * 10000 + id; blend: the default blend time (s) a new play of the anim "
              "fades in over, -1 none (tae_blend); move: the ANIM_<move> this anim is a version of (the move's "
              "first entry; another weapon's or the locomotion set's version of a move is a later entry); torso: "
              "its TAE 232 AllowVerticalTorsoAim bytes (byte 0 the up limit, 1 the down limit, 2 / 3 the dead zone "
              "above / below, degrees, < 0 none), 0 none")
ANIMSET = Struct("AnimSet", [("anims", Ptr(ANIM)), ("nanims", INT)],
                 "a weapon set's anims (weapons.pak s<set> chunk ANIM, tools/export_weapons.py: a gamedata blob of this "
                 "header's layout; their clips in chunk CLIP, model.c mdl_clips_add)")
# Foot placement (SkeletonParam row 0, read by FUN_140380170 for the IK objects: s16 fields / 100): the legs'
# hkaFootPlacementIkSolver (FUN_1402A0200). Live DSR's leg solver runs on bones 9 / 10 / 11 (R_Thigh / R_Calf /
# R_Foot); the left leg's are the same three by name
FOOT_IK = ("minAnkleHeightMS", "maxAnkleHeightMS", "cosineMaxKneeAngle", "cosineMinKneeAngle",
           "footPlantedAnkleHeightMS", "footRaisedAnkleHeightMS", "raycastDistanceUp", "raycastDistanceDown",
           "onOffGain", "groundAscendingGain", "groundDescendingGain", "footRaisedGain", "footPlantedGain",
           "footPlacementOn")
FOOT_BONES = ("L_Thigh", "L_Calf", "L_Foot", "R_Thigh", "R_Calf", "R_Foot")
# The SpinJoints DSR turns after the animation (player_draw twist_pose): WalkAnim_Twist's Master / Upper_Root / Neck
# (FUN_1403A4E30) and TurnAnim's head / spine distributor on Head / Spine1 / Spine (FUN_1404400A0)
TWIST_BONES = ("Master", "Upper_Root", "Neck", "Head", "Spine1", "Spine")
# LockCamParam, every row (the floor's collision part names one; row 0 elsewhere): the follow camera's distance, pitch
# limit, lock pitch shift, pivot height and field of view, and the lock-on's range (FUN_140236C60, FUN_14040B0F0)
LOCKCAM = Struct("LockCamRow", [("id", INT), ("cam_dist", FLOAT), ("rot_min_x", FLOAT), ("shift_ratio", FLOAT),
                                ("org_y", FLOAT), ("lock_range", FLOAT), ("fov_y", FLOAT)],
                 "LockCamParam: camDistTarget (m), rotRangeMinX (deg), lockRotXShiftRatio, chrOrgOffset_Y (m), "
                 "chrLockRangeMaxRadius (m), camFovY (deg)")
RECORD = Struct("PlayerData", [
    ("start_end", INT), ("idle_blend", FLOAT), ("move_escape", S16, 120), ("anims", Ptr(ANIM)), ("nanims", INT),
    ("foot_ik", FLOAT, len(FOOT_IK)), ("foot_bones", INT, len(FOOT_BONES)), ("twist_bones", INT, len(TWIST_BONES)),
    ("lockcam", Ptr(LOCKCAM)), ("nlockcam", INT)],
    f"Warrior (CharaInitParam {WARRIOR}); move_escape = f110(n) per movement set (MOVE_SETS, 6 each): escapeF/B/L/R, "
    "stepMove, dashEscapeF; anims: one entry per move (ANIM_<move>), then every a00 version a weapon "
    "resolves to (tools/weapon_moves.py; the other sets: weapons.pak); the weapons: items.bin WEPN")


def HEADER():
    consts = (["/* ChrActionFlag ids (TAE event 0) */"] + [f"#define FLAG_{name} {fid}" for fid, name in FLAGS.items()] +
              [f"#define EZ_MESSAGE ({EZ_MESSAGE})  /* Window type of TAE 231 EzState message n: EZ_MESSAGE - n */",
               f"#define ITEM_USE ({ITEM_USE})  /* Window type of TAE 65: the quick item takes effect */",
               f"#define STAMINA_AT ({STAMINA_AT})  /* Window type: the attack's stamina, at its first "
               "AttackBehavior / PCBehavior */",
               f"#define TORSO_AIM ({TORSO_AIM})  /* Window type: TAE 232 AllowVerticalTorsoAim (its bytes: "
               "AnimData.torso) */",
               f"#define PARRY_AT ({PARRY_AT})  /* Window type: an AttackBehavior of AttackType {PARRY_TYPE} (Parry) */",
               f"#define GUARD_J ({GUARD_J})  /* GUARD_J - judge: a guard (ChrActionFlag 3) of that judge's row */",
               f"#define KNOCK_PCT ({KNOCK_PCT})  /* KNOCK_PCT - %: what a reaction lets through of a push (TAE 226) */",
               f"#define BEH_J ({BEH_J})  /* Window type BEH_J - judge: an AttackBehavior / PCBehavior's "
               "BehaviorJudgeID (the weapon's variation row) */",
               f"#define BEH_C ({BEH_C})  /* BEH_C - judge: a PCBehavior's common row (judge, no variation) */",
               f"#define THROW_J ({THROW_J})  /* THROW_J - judge: a ThrowAttackBehavior's judge */",
               f"#define ATK_J ({ATK_J})  /* ATK_J - judge: an AttackBehavior's hit window */",
               f"#define JUDGE_MAX {JUDGE_MAX}  /* judges are below this (window types BEH_J - JUDGE_MAX + 1 .. "
               "BEH_J) */",
               f"#define TRAIL_B ({TRAIL_B})  /* TRAIL_B / TRAIL_T - dummy: a weapon trail's base / tip */",
               f"#define TRAIL_T ({TRAIL_T})",
               f"#define DUMMY_MAX {DUMMY_MAX}",
               f"#define BULLET_J ({BULLET_J})  /* BULLET_J - judge: a BulletBehavior (TAE 2); BULLET_D - dummy its "
               "dummy poly (c0000's), the same time */",
               f"#define BULLET_D ({BULLET_D})",
               f"#define FX_ON ({FX_ON})  /* FX_ON - row and below: a SpEffect on the player while it lasts (TAE 66 / 67) */",
               f"#define FX_ONCE ({FX_ONCE})  /* FX_ONCE - row: a SpEffect put on once, at the start (TAE 302 / 401) */",
               f"#define FX_ONCE_MAX {FX_ONCE_MAX}",
               f"#define SWITCH_WEAPON ({SWITCH_WEAPON})  /* TAE 33: SWITCH_WEAPON - slot, 0 / 1 the weapon switch, "
               "2 / 3 the ammo swap */",
               f"#define HOLD_STYLE ({HOLD_STYLE})  /* TAE 32: HOLD_STYLE - the hold style it sets (1 / 3) */",
               f"#define CANCEL_RAMP {CANCEL_RAMP:#x}  /* Window type CANCEL_RAMP | input << 8 | flag bits: TAE 300 ramps "
               "(0 -> 1) setting Anim Cancel flags early (input 1 the load class position, 2 the weapon's weight rate) */",
               "#define RAMP_FLAGS {" + ", ".join(map(str, RAMP_FLAGS)) + "}  /* the flags of a CANCEL_RAMP's bits */"] +
              ["", "/* the moves (tools/weapon_moves.py MOVES): anims[ANIM_<move>] is the move's first version */",
               "enum { " + ", ".join(f"ANIM_{c}" for c, *_ in weapon_moves.MOVES) + ", ANIM_MOVES };"])
    names = [("START_END", "start_end", "Warrior END"),
             ("IDLE_BLEND", "idle_blend", "the standing anim a00 0's default blend time (tae_blend)"),
             ("move_escape", "move_escape", None),
             ("ANIM_BASE", "nanims", "player.gd's anims: the moves, then the other a00 versions")]
    macros = [f"#define {m} (player_data->{f}){f'  /* {c} */' if c else ''}" for m, f, c in names]
    macros.append("/* player.c reads player_data->anims[] (a bare `anims` macro would clash with model.h's field) */")
    return gamedata.header("player", [WINDOW, ROOT, GRAD, ANIM, ANIMSET, LOCKCAM, RECORD], RECORD, (consts, macros))


def tae_blend(events):
    """An anim's default blend time: the end of its TAE event 16 (FUN_140434F70 builds it; a c1_3 blend argument of -1
    and the locomotion's clip changes use it): idle / walk 0.30 s, run 0.333, dash 0.5, a00 620 0.033, 640 0.067. -1
    without one"""
    ends = [e for t, s, e, p in events if t == 16]
    return ends[0] if ends else -1.0


def clip_length(hkx):
    """Duration of a Havok clip (hkaSplineCompressedAnimation numFrames - 1 frames of frameDuration), s"""
    h = souls.HkTag(hkx)
    A = h.type("hkaSplineCompressedAnimation")
    o = h.objects("hkaSplineCompressedAnimation")[0]
    return (h.get(o, A, "numFrames", "i") - 1) * h.get(o, A, "frameDuration", "f")


def anim_record(inv, ent):
    """One weapon_moves entry -> its AnimData value (gamedata.write): the TAE windows, ramps and root motion of the
    anim it is; move: its MOVES index (ANIM_<move>, the base entries come first in MOVES order)"""
    f32 = lambda u: struct.unpack("<f", struct.pack("<I", u & 0xFFFFFFFF))[0]
    r3, r4 = (lambda v: round(v, 3)), (lambda v: round(v, 4))  # as the old generated header printed them
    cname, loop, aid = ent["name"], ent["loop"], ent["aid"]
    if ent["clip"] is None:  # a weapon move's placeholder: its versions are in the weapon sets
        return {"name": cname, "id": -1, "key": -1, "length": 0, "loop": int(loop), "speed": 0,
                "win": [{"type": 0, "start": 0, "end": 0}], "nwin": 0, "root": [{"x": 0, "z": 0, "yaw": 0}],
                "nroot": 1, "grad": [{"type": 0, "start": 0, "end": 0, "v0": 0, "v1": 0}], "ngrad": 0,
                "blend": -1.0, "move": ent["move"], "torso": 0}
    if True:
        events = inv.events(ent["set"], aid)
        hkx = inv.hkx(*ent["clip"])
        root = souls.root_motion(hkx)
        length = max([e[2] for e in events] + [(len(root) - 1) / 30])
        if aid in CLIP_LENGTH or (not loop and aid not in DEATH_TAE_LENGTH):
            # A one-shot anim ends at its Havok clip's end, not at the TAE's last event: c0000's ChrActionFlag windows
            # run past the clip (a00 700: clip 1.667 s, TAE to 2.367 s; a23 3002: 2.500 / 3.333 s), and live DSR
            # leaves both ESD states by IsAnimEnd one 60 Hz frame after the clip end. No exported one-shot anim has a
            # hit / stamina / item / EzState / regen event after its clip end. The root samples are no measure of it:
            # many anims carry 0 or 2 (damage, guard, items, bonfire).
            length = clip_length(hkx)
        wins, grads, torso, ramps = [], [], 0, {}
        # (An attack's Anim Cancel flags open before their TAE start through the TAE 300 ramps that end there, below;
        # live a23 3000 flag 4 0.767 -> 0.683: its ramp 0.667 - 0.767 against the Longsword's weaponWeightRate 0)
        for etype, s, e, p in sorted(events, key=lambda e: e[1]):
            if etype == 0 and 0 < p[0] < 128:  # every ChrActionFlag window (the ESD request model reads ~40 ids)
                wins.append((p[0], s, e))
                if p[0] == 3:
                    assert 0 <= p[2] < 1000, p
                    wins.append((GUARD_J - p[2], s, e))
            elif etype == 1:  # AttackBehavior: AttackType, AttackIndex, BehaviorJudgeID
                # its stamina is the BehaviorParam_PC row of the judge and the variation of the weapon the anim plays
                # for (run time: src/player_weapon.c anim_stamina; Longsword R1 102300000 = 20)
                wins.append((-1, s, e))
                if p[0] == PARRY_TYPE:
                    wins.append((PARRY_AT, s, e))
                assert p[2] < JUDGE_MAX, p
                wins.append((BEH_J - p[2], s, e))
                wins.append((ATK_J - p[2], s, e))
                if not any(w[0] == STAMINA_AT for w in wins):
                    wins.append((STAMINA_AT, s, e))
            elif etype == 2 and len(p) >= 3 and 0 <= p[2] < JUDGE_MAX and 0 <= p[0] < DUMMY_MAX:
                # BulletBehavior (DummyPolyID, unk, BehaviorJudgeID): the bullet leaves at the event's start (live DSR:
                # the Drake Sword's durability drops at a58 4300's 1.233 s event); src/bullet.c spawns it
                wins.append((BULLET_J - p[2], s, e))
                wins.append((BULLET_D - p[0], s, e))
            elif etype in (66, 67) and p and 0 < p[0] <= 32768 + FX_ON:
                wins.append((FX_ON - p[0], s, e))
            elif etype in (302, 401) and p and 0 < p[0] < FX_ONCE_MAX:
                wins.append((FX_ONCE - p[0], s, e))
            elif etype == 33 and p and p[0] in (0, 1, 2, 3):  # SwitchWeapon
                wins.append((SWITCH_WEAPON - p[0], s, e))
            elif etype == 32 and p and p[0] in (1, 2, 3):  # the hold style (the hold changes' TAE 32)
                wins.append((HOLD_STYLE - p[0], s, e))
            elif etype == TAE_BLADE and len(p) >= 3:  # SpawnFFX_Blade: the weapon trail (DummyPolySource 2: the
                # right weapon; src/trail.c draws it from the anim's weapon)
                src, base = struct.unpack("<hh", struct.pack("<I", p[1]))
                tip = struct.unpack("<hh", struct.pack("<I", p[2]))[0]
                if src == 2 and 0 <= base < DUMMY_MAX and 0 <= tip < DUMMY_MAX:
                    wins.append((TRAIL_B - base, s, e))
                    wins.append((TRAIL_T - tip, s, e))
            elif etype == 307:  # PCBehavior (u16, u16, PCBehaviorType, BehaviorJudgeID): the kick a2x 3100's hit
                # its stamina is the BehaviorParam_PC row's, as AttackBehavior's (Longsword: 102300410 = 10, a live DSR
                # trace's cost). PCBehaviorType is a bit set: the kick's is 8; the fist weapons' R1 / R2 (a42 3000,
                # a52, a86, a87) 16; the left-hand attacks (5000s) 2 / 128; a00's rolls, jumps, falls, landings carry
                # type 4 with judges 500-504, the common rows (id = judge, variation 0, no stamina): live DSR charges
                # nothing on the fall anims 1550 / 1500, which the weapon's variation row 102300500 would make 20
                # (INFERRED from the rows and that trace; the exe's lookup was not read)
                assert p[2] < JUDGE_MAX, p
                wins.append(((BEH_C if p[1] & 4 else BEH_J) - p[2], s, e))
                if not any(w[0] == STAMINA_AT for w in wins):
                    wins.append((STAMINA_AT, s, e))
                # its hit: a weapon variation's row (types 2 / 8 / 16 / 128) names an AtkParam_Pc row as an
                # AttackBehavior's does (the fists' 104201000: dummy 120 of the fist part; the kick's: a foot dummy of
                # the body, hitSourceType 1). The common rows' body hits (type 4: rolls, falls, landings; AtkParam
                # 300-313, IgnoreNotifyMissSwingForAI 1) are not swept: rolling into a character does not hurt it in
                # DSR (INFERRED: atkObj breakables); nor the ladder attacks' types 32 / 64 (judges 700-703, only in
                # Fists' variation 4201: their lookup was not read)
                if p[1] & (2 | 8 | 16 | 128):
                    wins.append((ATK_J - p[2], s, e))
            elif etype == 304 and len(p) >= 2 and p[1] < JUDGE_MAX:  # ThrowAttackBehavior (Index, BehaviorJudgeID)
                wins.append((THROW_J - p[1], s, e))
            elif etype == 226 and s < KNOCK_START:
                assert 0 <= p[0] <= 100, (aid, p)
                wins.append((KNOCK_PCT - p[0], s, e))
            elif etype == 225:  # SetSPRegenRatePercent
                wins.append((-2 - (p[0] & 0xFF), s, e))
            elif etype == 231:  # EzState message to the event Lua (OnCheckEzStateMessage: bonfire 10 / 20 / 30)
                wins.append((EZ_MESSAGE - (p[0] & 0xFF), s, e))
            elif etype == 232 and p:  # AllowVerticalTorsoAim: u8 x 4 (src/player_draw.c torso_aim)
                wins.append((TORSO_AIM, s, e))
                torso = p[0] & 0xFFFFFFFF
            elif etype == 65:  # ConsumeCurrentGoods: the quick item takes effect (64 CastHighlightedMagic = spells)
                wins.append((ITEM_USE, s, e))
            elif etype == 300 and p[0] & 0xFFFF == GRAD_GRAVITY:  # s16 output, s16 input (0), f32 from, f32 to
                grads.append((GRAD_GRAVITY, s, e, f32(p[1]), f32(p[2])))
            elif etype == 300 and p[0] & 0xFFFF in RAMP_FLAGS and p[0] >> 16 in RAMP_INPUTS:
                assert (f32(p[1]), f32(p[2])) == (0.0, 1.0), (aid, p)
                k = (p[0] >> 16, s, e)
                ramps[k] = ramps.get(k, 0) | 1 << RAMP_FLAGS.index(p[0] & 0xFFFF)
            elif etype == 236 and p[2] & 0xFF == 0:  # f32 at start, f32 at end, u8 type 0 (scaled by mobility)
                grads.append((GRAD_ROOT_REDUCTION, s, e, f32(p[0]), f32(p[1])))
        wins += [(CANCEL_RAMP | inp << 8 | mask, s, e) for (inp, s, e), mask in sorted(ramps.items())]
        # (src/tae.h TAE_LIVE_MAX: the events one frame can hold, a slow one of 4 / 60 s)
        live = max((sum(s <= t + 5 / 60 and e >= t for _, s, e in wins) for _, t, _ in wins), default=0)
        assert live <= 32, (cname, ent["set"], aid, live)
        x0, _, z0, w0 = root[0] if root else (0, 0, 0, 0)
        dist = math.hypot(root[-1][0] - x0, root[-1][2] - z0) if root else 0
        speed = dist / ((len(root) - 1) / 30) if loop and len(root) > 1 else 0
        return {
            # (id: the anim id of the clip it plays, its key: model.bin and the weapon sets' clip lists key every
            # clip so, export_model.py / export_weapons.py)
            "name": cname, "id": weapon_moves.key(*ent["clip"]), "key": ent["key"], "length": r3(length),
            "loop": int(loop), "speed": r3(speed),
            # (window times unrounded to the ms: a start on the frame grid - the Scimitar R1's 28 / 60 s - rounded up to
            # 0.467 opened a 60 Hz frame late against DSR's event test)
            "win": [{"type": t, "start": round(s, 6), "end": round(e, 6)} for t, s, e in wins] or [{"type": 0, "start": 0, "end": 0}],
            "nwin": len(wins),
            "root": [{"x": r4(x - x0), "z": r4(z - z0), "yaw": r4(w - w0)} for x, _, z, w in root]
                    or [{"x": 0, "z": 0, "yaw": 0}],
            "nroot": max(1, len(root)),
            "grad": [{"type": t, "start": r3(s), "end": r3(e), "v0": r3(a), "v1": r3(b)} for t, s, e, a, b in grads]
                    or [{"type": 0, "start": 0, "end": 0, "v0": 0, "v1": 0}],
            "ngrad": len(grads), "blend": r4(tae_blend(events)), "move": ent["move"],
            "torso": struct.unpack("<i", struct.pack("<I", torso))[0]}


def main():
    game, out = sys.argv[1], sys.argv[2]
    chr_dir = os.path.join(game, "chr")
    anibnd = list(souls.bnd3(souls.read(f"{chr_dir}/c0000.anibnd.dcx")))
    inv = weapon_moves.Inventory(game)
    P = souls.game_params(game)
    init = P["CharaInitParam"][WARRIOR][1]
    entries, _, _ = weapon_moves.exports(inv, P)
    assert [e["move"] for e in entries[:len(weapon_moves.MOVES)]] == list(range(len(weapon_moves.MOVES))), \
        "the first entries are the moves in MOVES order (ANIM_<move>)"
    anims = [anim_record(inv, ent) for ent in entries]
    # ESD f110(n) (EzStateActionEnv case 0x6E -> FUN_14037aae0 -> FUN_14052dea0 case n): MoveParam fields of the
    # movement set (ChrCtrl+0x1C0[+0x210]); the set selection by equip load is not decoded, row 0 is used
    mp = P["MoveParam"][0][1]
    # foot placement (FOOT_IK above): the exe scales the s16 fields by 1 / 100 (FUN_140380170)
    skel_hkx = [d for _, n, d in anibnd if souls.basename(n) == "Skeleton.hkx"][0]
    sk = {nm: i for i, nm in enumerate(havok_anim.skeleton(skel_hkx)[0])}
    sp = P["SkeletonParam"]
    foot_ik = [float(sp[0][1][k]) if k == "footPlacementOn" else sp[0][1][k] / 100.0 for k in FOOT_IK]
    lockcam = [{"id": rid, "cam_dist": f["camDistTarget"], "rot_min_x": f["rotRangeMinX"],
                "shift_ratio": f["lockRotXShiftRatio"], "org_y": f["chrOrgOffset_Y"],
                "lock_range": f["chrLockRangeMaxRadius"], "fov_y": f["camFovY"]}
               for rid, (_, f) in sorted(P["LockCamParam"].items())]
    n = gamedata.write(out, "player", RECORD, {
        "start_end": init["baseEnd"], "idle_blend": round(tae_blend(inv.tae[0][0]["events"]), 4),
        "move_escape": [P["MoveParam"][row][1][k] for row in MOVE_SETS
                        for k in ("escapeF", "escapeB", "escapeL", "escapeR", "stepMove", "dashEscapeF")],
        "anims": anims, "nanims": len(anims),
        "foot_ik": foot_ik, "foot_bones": [sk[n] for n in FOOT_BONES],
        "twist_bones": [sk[n] for n in TWIST_BONES], "lockcam": lockcam, "nlockcam": len(lockcam)})
    for a in anims:
        print(a["name"], a["id"], a["key"], a["length"], a["loop"], a["speed"])
    print(f"{out}: {len(anims)} anims, {n} B")


if __name__ == "__main__":
    main()
