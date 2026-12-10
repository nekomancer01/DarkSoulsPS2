"""Export the player data the PS2 character prototype uses into player.gd (tools/gamedata.py; packed into c0000.pak,
layout in the committed src/player_data.h, generated from ANIMS / FLAGS / RECORD below without the game).
Sources (all read from the installed game): c0000 TAE timelines (a00 movement, a23 straight sword), Havok root motion,
BehaviorParam_PC stamina costs, CharaInitParam (Warrior start), EquipParamWeapon (Longsword).
Usage: export_player.py <game dir> <out.gd>"""
import math, struct, sys, os

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gamedata, havok_anim, souls
from gamedata import CHAR, FLOAT, INT, S16, Ptr, Struct

# (C name, TAE file, anim id, loop) — a00 = shared movement, a23 = straight-sword attacks (behaviorVariationId 2300 / 100)
# Movement sets by equip load (MoveParam rows: light, medium, heavy, overloaded; f110, src/player_loco.c move_set)
MOVE_SETS = (0, 5, 10, 15)

ANIMS = [
    ("WALK", "a00", 200, True),
    ("RUN", "a00", 500, True),
    # Dash (Circle held) = MoveParam row 0 superDash 510: WalkAnim's MoveParam load FUN_1403a1cc0 puts row word 9
    # (superDash) at WalkAnim+0xA0, the anim FUN_1403a5d40 tests as "dashing". 510 carries the dash's TAE footsteps.
    ("DASH", "a00", 510, True),
    ("ROLL", "a00", 700, False),
    ("R1_1", "a23", 3000, False),
    ("R1_2", "a23", 3001, False),
    ("R1_3", "a23", 3002, False),
    ("BACKSTEP", "a00", 680, False),  # c0000.esd group 1 state 37: c1_3(2, 680, ...)
    # Running jump: ESD group 1 state 36 plays f110(5) = MoveParam row 0 dashEscapeF (+0x78, FUN_14052dea0 case 5)
    ("JUMP", "a00", 900, False),
    # Fall death: ESD group 0 states 57-59 (HP < 0 while falling): 6065 start, 6066 loop, 6067 impact
    ("FALL_DEATH", "a00", 6065, False),
    ("FALL_DEATH_LOOP", "a00", 6066, True),
    ("FALL_DEATH_LAND", "a00", 6067, False),
    # The ESD's own fall (group 0): state 14 fall start 1550, state 15 fall loop 1500; landings by fall height f224
    # and equip load f263: states 31 / 32 / 33 = 1750 / 1755 / 1760 (c1_12; 35 = 1770 not exported); lethal landing
    # state 97 (f224 >= 20 or HP < 0) = 6070 -> 98 = 6170, state 99 (HP < 0, f224 < 10) = 6073 -> 100 = 6173
    ("ESD_FALL_START", "a00", 1550, False),
    ("ESD_FALL_LOOP", "a00", 1500, True),
    ("ESD_LAND_1750", "a00", 1750, False),
    ("ESD_LAND_1755", "a00", 1755, False),
    ("ESD_LAND_1760", "a00", 1760, False),
    # a jump's fall (live DSR, the jump over the gap on the crow route): group 0 state 0 -> 13 when f271 (ChrActionFlag
    # 66, set late in a00 900 and through 1580) = 1580, then 15 at its end; landing with f271 -> state 34 = 1790
    ("ESD_JUMP_FALL", "a00", 1580, False),
    ("ESD_LAND_1790", "a00", 1790, False),
    ("ESD_FALL_IMPACT", "a00", 6070, False),
    ("ESD_FALL_IMPACT_END", "a00", 6170, False),
    ("ESD_LAND_DEATH", "a00", 6073, False),
    ("ESD_LAND_DEATH_END", "a00", 6173, False),
    # Running (dash) attack, ESD group 1 state 59: c1_3(1, 3500); rolling attack, state 41: c1_3(1, 3900)
    ("R1_DASH", "a23", 3500, False),
    ("R1_ROLL", "a23", 3900, False),
    # Plunging attack: ESD group 0 state 15 (fall loop) + R1 -> state 19 / 20 (a23 3800 fall, 3801 impact)
    ("PLUNGE", "a23", 3800, False),
    ("PLUNGE_LAND", "a23", 3801, False),
    # Hit reactions (ESD group 0, f236 damage level + f222 direction): level 1 state 43 = 2000 + dir, level 2 state 45
    # = 2004 + dir (other levels: 2010-2087, not exported yet)
    ("DAMAGE_2000", "a00", 2000, False),
    ("DAMAGE_2001", "a00", 2001, False),
    ("DAMAGE_2002", "a00", 2002, False),
    ("DAMAGE_2003", "a00", 2003, False),
    ("DAMAGE_2004", "a00", 2004, False),
    ("DAMAGE_2005", "a00", 2005, False),
    ("DAMAGE_2006", "a00", 2006, False),
    ("DAMAGE_2007", "a00", 2007, False),
    # Guard (ESD group 1 states 75/76/78/79: c1_4(2, 100/101/106/116 + f278 guardmotionCategory)); reached when a
    # request is left unconsumed, e.g. R1 at 0 stamina
    ("GUARD", "a00", 100, False),
    ("GUARD_END", "a00", 101, False),
    ("GUARD_MOVE", "a00", 106, False),
    ("GUARD_MOVE_END", "a00", 116, False),
    # The rest of the guard set for guardmotionCategory 0 (Heater Shield; group 1 states 75-85, upper-body layer 4):
    # hold loop 1 (c1_13, state 77), guard walk / run / dash loops 210 / 520 / 515 (states 80-82), guarded-hit
    # reactions 140 / 141 / 142 (states 83 / 84 / 85 by f237 class 1 / 3 / 4 = guard break)
    ("GUARD_HOLD", "a00", 1, True),
    ("GUARD_WALK", "a00", 210, True),
    ("GUARD_RUN", "a00", 520, True),
    ("GUARD_DASH", "a00", 515, True),
    ("GUARD_HIT_S", "a00", 140, False),
    ("GUARD_HIT_L", "a00", 141, False),
    ("GUARD_BREAK", "a00", 142, False),
    # R2 (slot 5): group 1 state 89 = a23 3300, the R2 after an R1 / R2 = state 88 a23 3301, state 90 = 3310
    ("R2_1", "a23", 3300, False),
    ("R2_2", "a23", 3301, False),
    ("R2_3", "a23", 3310, False),
    # Kick (stick forward + R1, group 1 state 52: a23 3100), jumping attack (forward + R2, state 53: a23 3600), plunge
    # landing (group 0 states 21-23: a23 3810), shield parry (L2, state 86: c1_3(0, 5100 + f225(2)) on the left hand's
    # weapon motion a48; its AttackBehavior of AttackType 64 "Parry" at 0-0.23 s is the parry window)
    ("KICK", "a23", 3100, False),
    ("JUMP_ATK", "a23", 3600, False),
    ("PLUNGE_LAND_ATK", "a23", 3810, False),
    ("PARRY", "a48", 5100, False),
    # Throws (ThrowParam atkAnimId on the right weapon's motion, played by the engine, not an ESD state): backstab
    # a23 3400, riposte a23 3201
    ("BACKSTAB", "a23", 3400, False),
    # Lock-on (PR D): rolls back / left / right (group 1 states 33 / 35 / 34 via f110(1 / 2 / 3)) of every movement
    # set, the other sets' forward rolls and steps, and the strafe loops (MoveParam row 0 walkB/L/R, dashB/L/R)
    # Item use (Square = request slot 14, Item Key Input): group 1 state 0 branches on f231 = the quick item's
    # goodsUseAnim (EquipParamGoods +0x3E, FUN_140323b20) and plays c1_3(3, a00 id) on layer 6; the anim's TAE 65
    # ConsumeCurrentGoods is the moment the item takes effect. Estus (goodsUseAnim 10, empty flask 254): state 16 7585
    # (raise), 18 7586 (drink, TAE 65 at 0.27 s; Square again in its Item Key Input window drinks again), 19 7587
    # (lower), empty flask state 17 7588. Other goodsUseAnim values: 0 -> 7500, 1 -> 7530, 2 -> 7540, 3 -> 7550,
    # 4 -> 7560 / 7561 (loop) / 7562, 5 -> 7502, 6 -> 7570, 7 -> 7580, 8 -> 7503 (PICKUP), 9 -> 7501, 11 -> 6212 /
    # 6412, 13 -> 7571 / 7570, 15 -> 7571, no usable item -> 7510. (12 -> 6312 / 6512 and 14 -> 7581 / 7582 are not in
    # DSR's c0000 anim archives.) a00 62xx-65xx (groups 1 states 133-181: f227 = MagicParam refType) are spell casts.
    ("ESTUS_RAISE", "a00", 7585, False), ("ESTUS_DRINK", "a00", 7586, False), ("ESTUS_LOWER", "a00", 7587, False),
    ("ESTUS_EMPTY", "a00", 7588, False), ("ITEM_NONE", "a00", 7510, False),
    ("ITEM_7500", "a00", 7500, False), ("ITEM_7501", "a00", 7501, False), ("ITEM_7502", "a00", 7502, False),
    ("ITEM_7530", "a00", 7530, False), ("ITEM_7540", "a00", 7540, False), ("ITEM_7550", "a00", 7550, False),
    ("ITEM_7560", "a00", 7560, False), ("ITEM_7561", "a00", 7561, True), ("ITEM_7562", "a00", 7562, False),
    ("ITEM_7570", "a00", 7570, False), ("ITEM_7571", "a00", 7571, False), ("ITEM_7580", "a00", 7580, False),
    ("ITEM_6212", "a00", 6212, False), ("ITEM_6412", "a00", 6412, False),
    # Weapon switch (d-pad left / right: group 1 states 218 / 217, c1_4(2, 80 / 81) on layer 4)
    ("SWITCH_L", "a00", 80, False), ("SWITCH_R", "a00", 81, False), ("SWITCH_END", "a00", 86, False),  # 221
    # Two-handing (Triangle -> f104 3 / 1): hold changes with a shield in the left hand (group 1 states 200 -> 203:
    # a00 90 / 30; back 186 -> 189: a00 42 / 85; c1_104 sets the style) and the two-handed moveset c1_3(-1, ...):
    # R1 4000-4002 (107-110), kick 4100 (112), R2 4300 / 4301 / 4310 (115 / 114 / 116), jumping attack 4600 (113)
    # (a00 90 / 30 / 42 are not in DSR's c0000 anim archives: those states pass straight through, as c1_4 of a
    # missing anim ends at once)
    ("HOLD_1H_END", "a00", 85, False),
    ("R1_2H_1", "a23", 4000, False), ("R1_2H_2", "a23", 4001, False), ("R1_2H_3", "a23", 4002, False),
    ("KICK_2H", "a23", 4100, False), ("R2_2H_1", "a23", 4300, False), ("R2_2H_2", "a23", 4301, False),
    ("R2_2H_3", "a23", 4310, False), ("JUMP_ATK_2H", "a23", 4600, False),
    ("ROLL_B", "a00", 701, False), ("ROLL_L", "a00", 702, False), ("ROLL_R", "a00", 703, False),
    ("ROLL_M_F", "a00", 710, False), ("ROLL_M_B", "a00", 711, False), ("ROLL_M_L", "a00", 712, False),
    ("ROLL_M_R", "a00", 713, False), ("ROLL_H_F", "a00", 720, False), ("ROLL_H_B", "a00", 721, False),
    ("ROLL_H_L", "a00", 722, False), ("ROLL_H_R", "a00", 723, False), ("ROLL_O_F", "a00", 730, False),
    ("ROLL_O_B", "a00", 731, False), ("ROLL_O_L", "a00", 732, False), ("ROLL_O_R", "a00", 733, False),
    ("STEP_M", "a00", 690, False), ("STEP_H", "a00", 695, False), ("STEP_O", "a00", 696, False),
    ("WALK_B", "a00", 201, True), ("WALK_L", "a00", 202, True), ("WALK_R", "a00", 203, True),
    ("RUN_B", "a00", 501, True), ("RUN_L", "a00", 502, True), ("RUN_R", "a00", 503, True),
    ("RIPOSTE", "a23", 3201, False),
    # Played by EMEVD 2003[18] Force Animation Playback on the player (src/event.c -> player_event_anim): 7410 = the
    # walk through a boss fog wall (m10_01 events 11015370 / 11015380 / 11015390, Taurus / Capra / Gargoyles)
    ("EVENT_FOG_WALK", "a00", 7410, False),
    # Bonfire (src/bonfire.c), played by eventCommon global_event.lua: Lua_BonfireFirstInjectAnim 7698 (light; TAE 231
    # EzState message 30 at 1.4 s -> OnEvent_BonfireFirstLvUp), Lua_BonfireInjectAnim 7699 (kindle; message 10 at
    # 3.667 s -> OnEvent_BonfireLvUp), Lua_BonfireLoopAnimBegin 7700 + 10 x GetRandom(0, 2) (sit; message 20 at
    # 0.667 s -> OnEvent_BonfireRespawn), then its loop (+1) and on leaving its stand-up (+2)
    ("BONFIRE_LIGHT", "a00", 7698, False),
    ("BONFIRE_KINDLE", "a00", 7699, False),
    ("BONFIRE_SIT_0", "a00", 7700, False),
    ("BONFIRE_LOOP_0", "a00", 7701, True),
    ("BONFIRE_STAND_0", "a00", 7702, False),
    ("BONFIRE_SIT_1", "a00", 7710, False),
    ("BONFIRE_LOOP_1", "a00", 7711, True),
    ("BONFIRE_STAND_1", "a00", 7712, False),
    ("BONFIRE_SIT_2", "a00", 7720, False),
    ("BONFIRE_LOOP_2", "a00", 7721, True),
    ("BONFIRE_STAND_2", "a00", 7722, False),
    # Item pickup (src/pickup.c PICKUP_ANIM: treasures, enemy drops): a00 7503, the crouch with the right hand to the
    # floor (ASSUMED, TECH_DEBT item-2; 8000, ObjActParam row 0, is a lever pull)
    ("PICKUP", "a00", 7503, False),
    # Dash stop (player.c: the stick centred while dashing): a00 511, clip 1.367 s, TAE 225 regen 0 % 0-1.0 s, move
    # cancel (flag 11) from 0.267 s. Live DSR: centring the stick mid-dash holds regen 1.03 s; releasing only Circle
    # (still moving) holds none (TECH_DEBT gameplay-14)
    ("DASH_STOP", "a00", 511, False),
    # Locomotion of the medium / heavy movement sets (MoveParam rows 5 / 10: walkF, dashF = the run, superDash). Live
    # DSR (saves edited to 38 % / 76 % load): the run is slower and its speed pulses with the stride (3.40 / 2.75 m/s
    # median against 3.66), as these loops' own root motion. Row 15 (overloaded) walks 310 only.
    ("WALK_M", "a00", 300, True),
    ("RUN_M", "a00", 550, True),
    ("DASH_M", "a00", 760, True),
    ("WALK_H", "a00", 310, True),
    ("RUN_H", "a00", 560, True),
    ("DASH_H", "a00", 770, True),
    # Turning on the spot without lock-on: a00 620 (the free-movement turn FUN_1403A0440 plays this one id, through the
    # remap FUN_140325F70, for either side, when the stick is more than 135 deg (0x141A2C150) from the facing after
    # more than 0.2 s standing). Its root motion is DSR's live large turn to the 60 Hz frame (2026-12-04: yaw -0.139
    # rad a frame, the 0.0225 m a frame back, -pi in all after the stick is let go); the move cancel (flag 11) from
    # 0.233 s is where a held stick snaps the rest and runs (MoveParam largeTurnL / R 604 / 605 are the lock-on turns)
    ("TURN", "a00", 620, False),
    # The run / dash quick turn: ESD group 0 state 38 plays a00 640 when the stick heading jumps more than 105 deg
    # between two frames while running (ctx+0x1DC bit 1, f253; live DSR: 6 frames of its root yaw, then the move
    # cancel and the run again)
    ("QUICK_TURN", "a00", 640, False),
    # The dash's quick turn: group 0 state 37 (f211, ctx+0x1DC bit 0) plays a00 610 the same way (live DSR, a 180 deg
    # swing mid-dash: 610 for 1.32 s)
    ("DASH_TURN", "a00", 610, False),
    # Two-handed movement: the a10 file holds a whole locomotion set, which DSR plays while two-handing (live DSR: the
    # two-handed run is key 100500, a10's 500, coming in over its TAE 16 0.2 s, not a00 500's 0.333)
    ("WALK_2H", "a10", 200, True),
    ("RUN_2H", "a10", 500, True),
    ("DASH_2H", "a10", 510, True),
    ("WALK_M_2H", "a10", 300, True),
    ("RUN_M_2H", "a10", 550, True),
    ("DASH_M_2H", "a10", 760, True),
    ("WALK_H_2H", "a10", 310, True),
    ("RUN_H_2H", "a10", 560, True),
    # The medium and heavy sets' dash stop (player.c, the stick centred mid-dash): a00 761, regen 0 % 0-1.333 s, move
    # cancel (flag 11) from 0.8 s. Live DSR's anim pool: the medium dash 760 and the heavy dash 770 both fade into 761
    # (there is no 771); the light set's is 511 (DASH_STOP)
    ("DASH_STOP_M", "a00", 761, False),
    # Locked-on turns on the spot (TurnAnim FUN_14039FCC0, MoveParam row 0 turnL / turnR / largeTurnL / largeTurnR, the
    # exe's defaults 602-605 at 0x14132C9B0): standing locked on, the target 90 deg or more off the facing (pi/2,
    # 0x141615C70) plays turnL / R, 150 deg or more (0x141330FC8) largeTurnL / R; the clip turns the character
    ("LOCK_TURN_L", "a00", 602, False), ("LOCK_TURN_R", "a00", 603, False),
    ("LOCK_TURN_LL", "a00", 604, False), ("LOCK_TURN_LR", "a00", 605, False),
    # A run strafe's stop (live DSR's anim pool, locked on: the stick let go out of a00 501 / 502 / 503 brings in
    # 805 / 806 / 807 over the standing clip's 0.30 s, as a run forward brings in 804; a walk strafe brings in the
    # idle): 804 + the direction class. Unlike 804 they carry root motion, the stop's last step (807: 0.35 m to
    # the right, 1.66 m/s falling to 0 over 0.47 s)
    ("STOP_B", "a00", 805, False), ("STOP_L", "a00", 806, False), ("STOP_R", "a00", 807, False),
    # The locked strafes of the medium / heavy movement sets (MoveParam rows 5 / 10 walkB / L / R, dashB / L / R)
    ("WALK_M_B", "a00", 301, True), ("WALK_M_L", "a00", 302, True), ("WALK_M_R", "a00", 303, True),
    ("RUN_M_B", "a00", 551, True), ("RUN_M_L", "a00", 552, True), ("RUN_M_R", "a00", 553, True),
    ("WALK_H_B", "a00", 311, True), ("WALK_H_L", "a00", 312, True), ("WALK_H_R", "a00", 313, True),
    ("RUN_H_B", "a00", 561, True), ("RUN_H_L", "a00", 562, True), ("RUN_H_R", "a00", 563, True),
    # Two-handed, locked on: a10's own strafes and run-strafe stops (live DSR lk_2h_walk_90 / _m90 / _180 play keys
    # 100203 / 100202 / 100201, lk_2h_run_90 / _180 100503 / 100501), per movement set as the one-handed ones
    ("WALK_2H_B", "a10", 201, True), ("WALK_2H_L", "a10", 202, True), ("WALK_2H_R", "a10", 203, True),
    ("RUN_2H_B", "a10", 501, True), ("RUN_2H_L", "a10", 502, True), ("RUN_2H_R", "a10", 503, True),
    ("STOP_2H_B", "a10", 805, False), ("STOP_2H_L", "a10", 806, False), ("STOP_2H_R", "a10", 807, False),
    ("WALK_M_2H_B", "a10", 301, True), ("WALK_M_2H_L", "a10", 302, True), ("WALK_M_2H_R", "a10", 303, True),
    ("RUN_M_2H_B", "a10", 551, True), ("RUN_M_2H_L", "a10", 552, True), ("RUN_M_2H_R", "a10", 553, True),
    ("WALK_H_2H_B", "a10", 311, True), ("WALK_H_2H_L", "a10", 312, True), ("WALK_H_2H_R", "a10", 313, True),
    ("RUN_H_2H_B", "a10", 561, True), ("RUN_H_2H_L", "a10", 562, True), ("RUN_H_2H_R", "a10", 563, True),
]
# Played by the event Lua, which goes on at OnChrAnimEnd: the Havok clip's end, not the TAE's last event (their sound
# events run past it, e.g. 7700: clip 66 frames = 2.17 s, TAE to 5.2 s). (Every one-shot anim now ends at its clip:
# main() below; these are listed for the loops among them too.)
CLIP_LENGTH = {7698, 7699, 7700, 7701, 7702, 7710, 7711, 7712, 7720, 7721, 7722}
# The death anims keep the TAE's last event as their length: player.c respawns once they have played, a wait that
# stands in for DSR's event-script timing (TECH_DEBT a4-4), not for their clips (6170 / 6173 are 1-frame poses)
DEATH_TAE_LENGTH = {6065, 6067, 6070, 6170, 6073, 6173}
# ChrActionFlag (TAE event 0) values the controller reads; names from DSAnimStudio's TAE.Template.DS1.xml
FLAGS = {4: "RH_ATTACK_CANCEL", 7: "DISABLE_TURNING", 8: "INVINCIBLE", 11: "MOVE_CANCEL", 26: "STEP_CANCEL",
         27: "IGNORE_GRAVITY", 32: "GENERIC_CANCEL", 51: "DISABLE_FALL_MOTION"}
# Value ramps over an event window (Grad): TAE 300 ChrActionGradient with output 27 = gravity multiplier
# (FUN_1403410f0 -> ctx+0x448 -> proxy+0x1E4), TAE 236 RootMotionReduction (FUN_140343660 -> ctx+0x198)
GRAD_GRAVITY, GRAD_ROOT_REDUCTION = 27, 236
ITEM_USE = -600  # Window type of TAE 65 (ConsumeCurrentGoods): the moment the quick item takes effect
EZ_MESSAGE = -300  # Window type of a TAE 231 EzState message n: EZ_MESSAGE - n (SP regen windows use -2 .. -257)
# "Anim Cancel" ChrActionFlags (DSAnimStudio TAE.Template.DS1): 4 RH Attack, 11 By Movement Key Input, 16 LH Attack,
# 22 LH Guard, 26 Step Movement, 29 Magic, 31 Item, 32 Generic, 36 First Step RH Attack
ANIM_CANCEL = {4, 11, 16, 22, 26, 29, 31, 32, 36}
# Window type at the anim's first AttackBehavior (1) / PCBehavior (307) event: DSR takes the attack's stamina there,
# not at the anim's start (TECH_DEBT esd-3; live trace: a23 3000's 20 leave at 0.534 s, its event starts at 0.533 s)
STAMINA_AT = -700
WARRIOR, LONGSWORD = 3000, 201000


WINDOW = Struct("Window", [("type", S16), ("start", FLOAT), ("end", FLOAT)],
                "type: ChrActionFlag id, or -1 hit, -2 - sp regen %, ITEM_USE, STAMINA_AT, EZ_MESSAGE - n")
ROOT = Struct("RootSample", [("x", FLOAT), ("z", FLOAT), ("yaw", FLOAT)], "30 fps; forward is -z")
GRAD = Struct("Grad", [("type", S16), ("start", FLOAT), ("end", FLOAT), ("v0", FLOAT), ("v1", FLOAT)],
              "value ramp from v0 at start to v1 at end: type 27 gravity multiplier, 236 root-motion reduction")
ANIM = Struct("AnimData", [("name", Ptr(CHAR)), ("id", INT), ("key", INT), ("length", FLOAT), ("loop", INT),
                           ("speed", FLOAT), ("stamina", INT), ("win", Ptr(WINDOW)), ("nwin", INT), ("root", Ptr(ROOT)),
                           ("nroot", INT), ("grad", Ptr(GRAD)), ("ngrad", INT), ("blend", FLOAT)],
              "key: ESD anim id as resolved by c1_3: a00 ids as they are, weapon-motion files (aNN) NN * 10000 + id; "
              "blend: the default blend time (s) a new play of the anim fades in over, -1 none (tae_blend)")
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
    ("start_end", INT), ("idle_blend", FLOAT), ("weapon_id", INT), ("weapon_weight", FLOAT), ("weapon_atk_phys", INT),
    ("move_escape", S16, 24), ("weapon_motion_r", INT), ("weapon_motion_l", INT), ("guard_motion_r", INT),
    ("guard_motion_l", INT), ("anims", ANIM, len(ANIMS)), ("foot_ik", FLOAT, len(FOOT_IK)),
    ("foot_bones", INT, len(FOOT_BONES)), ("twist_bones", INT, len(TWIST_BONES)), ("lockcam", Ptr(LOCKCAM)),
    ("nlockcam", INT)],
    f"Warrior (CharaInitParam {WARRIOR}) with the Longsword; move_escape = f110(n) per movement set (equip load: MoveParam rows 0 / 5 / 10 / 15, 6 each): escapeF/B/L/R, "
    "stepMove, dashEscapeF")


def HEADER():
    consts = (["/* ChrActionFlag ids (TAE event 0) */"] + [f"#define FLAG_{name} {fid}" for fid, name in FLAGS.items()] +
              [f"#define EZ_MESSAGE ({EZ_MESSAGE})  /* Window type of TAE 231 EzState message n: EZ_MESSAGE - n */",
               f"#define ITEM_USE ({ITEM_USE})  /* Window type of TAE 65: the quick item takes effect */",
               f"#define STAMINA_AT ({STAMINA_AT})  /* Window type: the attack's stamina, at its first "
               "AttackBehavior / PCBehavior */"] +
              ["", "enum { " + ", ".join(f"ANIM_{c}" for c, *_ in ANIMS) + ", ANIM_COUNT };"])
    names = [("START_END", "start_end", "Warrior END"),
             ("IDLE_BLEND", "idle_blend", "the standing anim a00 0's default blend time (tae_blend)"),
             ("WEAPON_ID", "weapon_id", "EquipParamWeapon: Longsword"),
             ("WEAPON_WEIGHT", "weapon_weight", None), ("WEAPON_ATK_PHYS", "weapon_atk_phys", None),
             ("WEAPON_MOTION_R", "weapon_motion_r", "EquipParamWeapon.wepmotionCategory, right hand"),
             ("WEAPON_MOTION_L", "weapon_motion_l", "left hand (Kite Shield)"),
             ("GUARD_MOTION_R", "guard_motion_r", "EquipParamWeapon.guardmotionCategory (ESD f278)"),
             ("GUARD_MOTION_L", "guard_motion_l", None), ("move_escape", "move_escape", None)]
    macros = [f"#define {m} (player_data->{f}){f'  /* {c} */' if c else ''}" for m, f, c in names]
    macros.append("/* player.c reads player_data->anims[] (a bare `anims` macro would clash with model.h's field) */")
    return gamedata.header("player", [WINDOW, ROOT, GRAD, ANIM, LOCKCAM, RECORD], RECORD, (consts, macros))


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


def main():
    game, out = sys.argv[1], sys.argv[2]
    chr_dir = os.path.join(game, "chr")
    anibnd = list(souls.bnd3(souls.read(f"{chr_dir}/c0000.anibnd.dcx")))
    taes = {souls.basename(n)[:-4]: souls.tae(d) for _, n, d in anibnd if n.endswith(".tae")}
    hkx = {}
    for f in ("c0000_a00_lo.anibnd.dcx", "c0000_a00_md.anibnd.dcx", "c0000_a1x.anibnd.dcx", "c0000_a2x.anibnd.dcx",
              "c0000_a4x.anibnd.dcx"):
        for _, n, d in souls.bnd3(souls.read(f"{chr_dir}/{f}")):
            hkx[souls.basename(n)[:-4]] = d
    P = souls.game_params(game)
    init = P["CharaInitParam"][WARRIOR][1]
    wep = P["EquipParamWeapon"][init["equip_Wep_Right"]][1]
    variation = wep["behaviorVariationId"]
    beh = P["BehaviorParam_PC"]

    f32 = lambda u: struct.unpack("<f", struct.pack("<I", u & 0xFFFFFFFF))[0]
    anims = []
    for cname, tfile, aid, loop in ANIMS:
        events = taes[tfile][aid]["events"]
        root = souls.root_motion(hkx[f"{tfile}_{aid:04d}"])
        length = max([e[2] for e in events] + [(len(root) - 1) / 30])
        if aid in CLIP_LENGTH or (not loop and aid not in DEATH_TAE_LENGTH):
            # A one-shot anim ends at its Havok clip's end, not at the TAE's last event: c0000's ChrActionFlag windows
            # run past the clip (a00 700: clip 1.667 s, TAE to 2.367 s; a23 3002: 2.500 / 3.333 s), and live DSR
            # leaves both ESD states by IsAnimEnd one 60 Hz frame after the clip end. No exported one-shot anim has a
            # hit / stamina / item / EzState / regen event after its clip end. The root samples are no measure of it:
            # many anims carry 0 or 2 (damage, guard, items, bonfire).
            length = clip_length(hkx[f"{tfile}_{aid:04d}"])
        wins, stamina, grads = [], 0, []
        # ChrActionFlag 72 "Knockback Take-Over Time" (DSAnimStudio TAE.Template.DS1), ArgA (f32) 0.09 in c0000's
        # attacks: DSR applies the anim's Anim Cancel flags that much before their TAE start (live trace, TAE time
        # anchored on the stamina drop: a23 3000 flag 4 0.767 -> 0.683, a23 3300 1.300 -> 1.217 = the first 60 Hz
        # frame after start - 0.09; flags 5 / 7 / 56 / 63 / 72 on time; a00 700 / 680, which lack flag 72, open
        # theirs on time). The code doing it was not found: EMPIRICAL (TECH_DEBT esd-14).
        lead = max([f32(p[1]) for et, s, e, p in events if et == 0 and p[0] == 72] + [0.0])
        for etype, s, e, p in sorted(events, key=lambda e: e[1]):
            if etype == 0 and 0 < p[0] < 128:  # every ChrActionFlag window (the ESD request model reads ~40 ids)
                wins.append((p[0], max(0.0, s - lead) if p[0] in ANIM_CANCEL else s, e))
            elif etype == 1:  # AttackBehavior: AttackType, AttackIndex, BehaviorJudgeID
                wins.append((-1, s, e))
                row = beh.get(100000000 + variation * 1000 + p[2])
                stamina = max(stamina, row[1]["stamina"] if row else 0)
                if not any(w[0] == STAMINA_AT for w in wins):
                    wins.append((STAMINA_AT, s, e))
            elif etype == 307:  # PCBehavior (u16, u16, PCBehaviorType, BehaviorJudgeID): the kick a2x 3100's hit
                # its stamina is the BehaviorParam_PC row's, as AttackBehavior's (Longsword: 102300410 = 10, a live DSR
                # trace's cost); the hit itself (a foot dummy poly, not the weapon sweep of the -1 windows) is not
                # exported yet. PCBehaviorType is a bit set: the kick's is 8; a00's rolls, jumps, falls, landings carry
                # type 4 with judges 500-504, the common rows (id = judge, variation 0, no stamina): live DSR charges
                # nothing on the fall anims 1550 / 1500, which the weapon's variation row 102300500 would make 20
                # (INFERRED from the rows and that trace; the exe's lookup was not read)
                row = beh.get(p[2] if p[1] & 4 else 100000000 + variation * 1000 + p[2])
                stamina = max(stamina, row[1]["stamina"] if row else 0)
                if not any(w[0] == STAMINA_AT for w in wins):
                    wins.append((STAMINA_AT, s, e))
            elif etype == 225:  # SetSPRegenRatePercent
                wins.append((-2 - (p[0] & 0xFF), s, e))
            elif etype == 231:  # EzState message to the event Lua (OnCheckEzStateMessage: bonfire 10 / 20 / 30)
                wins.append((EZ_MESSAGE - (p[0] & 0xFF), s, e))
            elif etype == 65:  # ConsumeCurrentGoods: the quick item takes effect (64 CastHighlightedMagic = spells)
                wins.append((ITEM_USE, s, e))
            elif etype == 300 and p[0] & 0xFFFF == GRAD_GRAVITY:  # s16 output, s16 input (0), f32 from, f32 to
                grads.append((GRAD_GRAVITY, s, e, f32(p[1]), f32(p[2])))
            elif etype == 236 and p[2] & 0xFF == 0:  # f32 at start, f32 at end, u8 type 0 (scaled by mobility)
                grads.append((GRAD_ROOT_REDUCTION, s, e, f32(p[0]), f32(p[1])))
        x0, _, z0, w0 = root[0] if root else (0, 0, 0, 0)
        dist = math.hypot(root[-1][0] - x0, root[-1][2] - z0) if root else 0
        speed = dist / ((len(root) - 1) / 30) if loop and len(root) > 1 else 0
        key = aid if tfile == "a00" else int(tfile[1:]) * 10000 + aid
        # values rounded as the old generated header printed them (%.3f / %.4f), so the engine sees the same numbers
        r3, r4 = (lambda v: round(v, 3)), (lambda v: round(v, 4))
        anims.append({
            # (id: the model's anim id; a10 shares a00's ids, the model keys it by its key)
            "name": cname, "id": key if tfile == "a10" else aid, "key": key, "length": r3(length), "loop": int(loop),
            "speed": r3(speed),
            "stamina": stamina,
            "win": [{"type": t, "start": r3(s), "end": r3(e)} for t, s, e in wins] or [{"type": 0, "start": 0, "end": 0}],
            "nwin": len(wins),
            "root": [{"x": r4(x - x0), "z": r4(z - z0), "yaw": r4(w - w0)} for x, _, z, w in root]
                    or [{"x": 0, "z": 0, "yaw": 0}],
            "nroot": max(1, len(root)),
            "grad": [{"type": t, "start": r3(s), "end": r3(e), "v0": r3(a), "v1": r3(b)} for t, s, e, a, b in grads]
                    or [{"type": 0, "start": 0, "end": 0, "v0": 0, "v1": 0}],
            "ngrad": len(grads), "blend": r4(tae_blend(events))})
    # ESD f110(n) (EzStateActionEnv case 0x6E -> FUN_14037aae0 -> FUN_14052dea0 case n): MoveParam fields of the
    # movement set (ChrCtrl+0x1C0[+0x210]); the set selection by equip load is not decoded, row 0 is used
    mp = P["MoveParam"][0][1]
    # foot placement (FOOT_IK above): the exe scales the s16 fields by 1 / 100 (FUN_140380170)
    skel_hkx = [d for _, n, d in anibnd if souls.basename(n) == "Skeleton.hkx"][0]
    sk = {nm: i for i, nm in enumerate(havok_anim.skeleton(skel_hkx)[0])}
    sp = P["SkeletonParam"]
    foot_ik = [float(sp[0][1][k]) if k == "footPlacementOn" else sp[0][1][k] / 100.0 for k in FOOT_IK]
    left = P["EquipParamWeapon"][init["equip_Wep_Left"]][1]
    lockcam = [{"id": rid, "cam_dist": f["camDistTarget"], "rot_min_x": f["rotRangeMinX"],
                "shift_ratio": f["lockRotXShiftRatio"], "org_y": f["chrOrgOffset_Y"],
                "lock_range": f["chrLockRangeMaxRadius"], "fov_y": f["camFovY"]}
               for rid, (_, f) in sorted(P["LockCamParam"].items())]
    n = gamedata.write(out, "player", RECORD, {
        "start_end": init["baseEnd"], "idle_blend": round(tae_blend(taes["a00"][0]["events"]), 4),
        "weapon_id": init["equip_Wep_Right"], "weapon_weight": round(wep["weight"], 2),
        "weapon_atk_phys": wep["attackBasePhysics"],
        "move_escape": [P["MoveParam"][row][1][k] for row in MOVE_SETS
                        for k in ("escapeF", "escapeB", "escapeL", "escapeR", "stepMove", "dashEscapeF")],
        "weapon_motion_r": wep["wepmotionCategory"], "weapon_motion_l": left["wepmotionCategory"],
        "guard_motion_r": wep["guardmotionCategory"], "guard_motion_l": left["guardmotionCategory"], "anims": anims,
        "foot_ik": foot_ik, "foot_bones": [sk[n] for n in FOOT_BONES],
        "twist_bones": [sk[n] for n in TWIST_BONES], "lockcam": lockcam, "nlockcam": len(lockcam)})
    for a in anims:
        print(a["name"], a["id"], a["key"], a["length"], a["loop"], a["speed"])
    print(f"{out}: {len(anims)} anims, {n} B")


if __name__ == "__main__":
    main()
