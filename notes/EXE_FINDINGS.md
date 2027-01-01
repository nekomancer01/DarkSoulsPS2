# Exe findings: player movement / stamina constants and ESD names (2026-10-30)

**What this is:** values and rules found by studying the game's executable, such as stamina regen, turn rates and the
names of ESD script functions, so the port can match the original exactly. Each row gives the value, where in the exe
it lives, how it was found and how confident the finding is. It contains facts only (addresses, offsets, constants,
formulas), no decompiled code. Terms: VA = virtual address in the exe; `FUN_1403...` = Ghidra's name for the function
at that address; ESD = the game's state-machine scripts for characters; TAE = per-animation event timelines.

Source: DarkSoulsRemastered.exe (local Ghidra project, read-only). Every address is a VA.
Object chain used below: `chr` = ChrIns/PlayerIns, `ChrCtrl` = chr+0x68 (PlayerCtrl for the player),
`ctx` = ESD/EzState context = ChrCtrl+0x48 (ctx+0x10 = ChrCtrl), WalkAnim = ChrCtrl+0x1A8 (player: `WalkAnim_Twist`),
TurnAnim = PlayerCtrl+0x308. Frame time `dt` = chr+0x458.

## Values

| Value | Unit | Where (function / constant) | How found | Confidence |
|---|---|---|---|---|
| **Stamina regen, player** = 45 + Σ SpEffectParam.staminaRecoverChangeSpeed | stamina/s | PlayerIns vtable slot +0x1F0 = `FUN_14035ed00`; 45.0 at **0x141A2BE40**; sum `FUN_1404034b0` (SpEffectParam +0xB8 over active effects, skipping entry flags 0x800C0003) | vtable xref (PlayerIns::vftable 0x1413251F0 +0x1F0, also ReplayGhostIns); ChrIns base slot uses NpcParam staminaRecoverBaseVel (`FUN_14034af40`), the player override ignores the param | high |
| Regen formula per frame | — | `FUN_14031fca0` (ChrIns update) at 0x14031FDE0: `rate = slot1F0() * (ctx byte +0x9C / 100.0 [0x1412B2334]) * chr float +0x1E4`; `acc(chr+0x1E0) += rate*dt`, integer part added via `FUN_140339680` | disassembly | high |
| Regen % window (the "regen delay") | % of rate | ctx+0x9C byte, written by TAE event **225** SetSPRegenRatePercent: TAE handler `FUN_14033fd90` case 0xE1 | decompile of the TAE event switch | high |
| Regen % in c0000 TAEs (a00) | % | roll 700-703 0% for 0–1.10 s, 710-713 0% 0–1.37 s, 720-723 0–1.67 s, 730-733 0–2.17 s; backstep 680 0% 0–0.80 s; dash 510 (MoveParam superDash) and 511-519, lean variants 535/536 0% whole anim; a00 1/3/5, 100-138, 210-214 and the tail of 140-152 20%; R1 a23 3000-3002 0% 0–1.0..1.1 s. No event → presumably 100% (reset not located) | `fndb/work/tae_dump.py`, full list in `fndb/work/tae_events.txt` | high (100% default: medium) |
| Regen off | — | ctx+0x1DC bit 3 (ESD command c1_110) or WalkAnim dash active → no regen that frame | `FUN_14031fca0` | high |
| **Dash drain** = 1 stamina per 0.1 s → **10 stamina/s** | stamina/s | `FUN_14031fca0` 0x14031FD40: while WalkAnim vt+0x40 (`FUN_1403a5d40` = current loco anim is the dash anim WalkAnim+0xA0), `chr+0x1F0 += dt`; when ≥ 0.1 (**0x141A2BC28**) add −1 (`FUN_140339680(chr,-1)`) and reset | disassembly | high |
| Dash lockout after running dry | 3.0 s | same place: if stamina ≤ 0 after the tick, chr+0x1F4 = 3.0 (**0x141A2BC2C**), counts down by dt | disassembly | high |
| Dash allowed when | — | `FUN_140378d00` (ChrCtrl update): WalkAnim+0x1B0 (dash) = dash request (manipulator +0x1E4) && stamina ≥ 1 && chr+0x1F4 ≤ 0 (or chr vt+0x148) | decompile | high |
| Dash request = roll button held | > 0.4 s | `FUN_140398920` (PadManipulator input): hold time +0x260 > **0x141A2C0A0** (0.4) | decompile + constant | high |
| Roll on release / backstep without stick | stamina > 9 at release; stick dead zone 0.45 (**0x141A2C09C**); backstep re-press window 0.12 s (**0x141A2C0B4**) | — | `FUN_140398920` (requests: +0x93..+0x96 rolls, +0x8E backstep, +0xAE jump) | high (0.12 meaning medium) |
| **Roll stamina cost** = 30 (all weight classes) | stamina | ESD `c1_1001(-30)` in group 1 states 32-36 / 94-98 (`c1_3(2, f110(dir))`); c1_1001 = `FUN_14038dae0` case 0x3E9 → `FUN_140322cf0(chr, stamina + n)` | ESD + command decompile; roll anim set chosen by f110 (ChrCtrl+0x210 movement set), cost is the same for every set | high |
| **Backstep cost** = 20 | stamina | ESD states 37-40 / 99-102: `c1_3(2, 680/682/683 or f110(4))` + `c1_1001(-20)` | ESD | high |
| Other ESD costs | stamina | jump/roll-from-dash f110(5) −30 (state 36); states 245/246 anims 7031/7033+10·f293 −30/−40; state 29 anim 7504 −100; group 0 states 2-7 and group 1 50/54/120 (anims 3150/3200/4150/4200/5150/5200) −20 | ESD | high (what the anims are: unknown) |
| R1 attack cost | 20 | BehaviorParam_PC 1023000xx `stamina` (already in export_player.py) | — | high |
| Roll gate in ESD | stamina > 10 | `f1001() > 10` in every roll/backstep transition | ESD | high |
| Generic action gate | stamina ≥ 1 | `FUN_140323c60` (called by every input test f100/f101/f102/f108/f241-243): returns false if chr+0x3F8 < 1 | decompile | high |
| Minimum stamina | −50 | setter `FUN_140322cf0`: lowering is ignored with chr+0x525 bit 2 or DAT_141C77E5B (infinite stamina); < −50 → −50; > max → max. Max-change paths clamp to [−100, max] (`FUN_14035c090`) | decompile | high |
| Max stamina | 80..160 from END | `FUN_1402dfcd0` (see PORTING.md) | earlier session | high |
| **Turn rate, player, walking** | **180 °/s** | `FUN_140381fe0` (PlayerCtrl vtable +0xC8) end: TurnAnim+0x3C = 180.0 (0x43340000) when WalkAnim_Twist+0x140 (gait) == 0 | decompile | high |
| **Turn rate, player, idle / run / dash** | **720 °/s** | same: 720.0 (0x44340000) otherwise (gait −1 idle or 1 run); TurnAnim ctor `FUN_14039ee90` default 720 | decompile | high |
| Turn step | rad/frame | TurnAnim step `FUN_14039fcc0` (also `FUN_1403a0440`, `FUN_1403a0900`): `max = TurnAnim+0x3C * dt * π/180` (0x141615C54 = 0.017453292); yaw delta scaled down to max. Network-driven (ChrCtrl+0x21D) uses 10000 °/s | decompile | high |
| Turn override (attacks etc.) | °/s | ctx float +0x98 ≥ 0 replaces +0x3C (multiplied by π/180 twice in the code); written by TAE event **224** SetTurnSpeed (`FUN_14033fd90` case 0xE0). **No c0000 TAE has event 224**, so the player never uses it; attack/roll turning is limited by TAE ChrActionFlag 7 (DISABLE_TURNING) windows | decompile + TAE scan | high |
| NpcParam turnVellocity (+0x0C) for the player | not used | only EnemyCtrl (`FUN_14037fb90`, vtable +0xC8) reads NpcParam+0x0C (via EnemyCtrl+0x300); `ParamFieldReaders.java` finds no +0x0C read through the ChrIns param getter | decompile + scan | high |
| Walk→run threshold | stick 0.97 ± 0.01 | WalkAnim_Twist +0x21C (0.97) / +0x220 (0.01), ctor `FUN_1403a4bc0`, used in `FUN_1403a5030` | decompile | high |
| Quick-turn anim trigger | 105° | `FUN_14039f980` with DAT_141A2C154/158 = 105.0 (TurnAnim anims 602-605/620) | decompile | medium |
| **Character point lights** = colour x falloff x max(N . L, 0) per light (Polaris 2.2 PR 3, src/chrlight.c) | 0x80 = 1.0 colour | FRPG_Deferred_PointLight pixel shader (decompiled for tools/dsr_light.py): saturate((end - d) / (end - begin)) for the player's PointLightBank light, saturate(((end - d) / (end - begin))^3) for FFX effect lights (fx-9); begin / end from the bank row / FFX light | shader decompile + RenderDoc light buffer (fx-9) | high (formula); the port's cap of 2 directional point lights per character is its own (char-16) |

## ESD names (full list with evidence: `data/esd_names.json`)
Env functions: `EzStateActionEnv` vtable +0x8 = `FUN_14038b540` (switch on the id). Commands: `EzStateActionEvent`
vtable +0x8 = `FUN_14038dae0`. The id is the case value (f102 = case 0x66).

| Id | Name | Args | What it reads / does |
|---|---|---|---|
| f0 / f1 | IsAnimEnd / IsMoveAnimEnd | – | anim handle ctx+0x80 (c1_3) / ctx+0x78 (c1_4) finished |
| f100 | IsButtonTriggered | slot | pad request cur && !prev |
| f101 | IsButtonReleased | slot | !cur && prev |
| f102 | IsActionRequested | slot | latched request ctx+0x468, stamina ≥ 1 gate, delay timer ctx+0x320 ≤ 0. Slots: 0/7 R1, 5 R2, 10 backstep, 15-18 rolls, 42 jump; 14 → item states (Square, TAE flag 30 Item Key Input), 2/3 → spell states (flag 10 Magic Key Input) |
| f108 | IsStepRequested | slot | same, only slots 9-12/15-18/42 |
| f110 | GetRollAnimId | dir 0-5 | anim from ChrCtrl movement set (+0x1C0[+0x210]) |
| f207 | GetWeaponHoldStyle | – | chr+0x198[0]: 1 one-hand, 2/3 two-hand |
| f219 | GetMoveState | – | 0 idle, 1 walk, 2 run, 3 dash |
| f220 | IsSlotHeld | slot | ctx+0x2E1[slot] |
| f222 | GetDamageDirection | – | ctx+0x1E8 |
| f225 | GetWeaponMotionCategory | hand | EquipParamWeapon.wepmotionCategory of the hand's weapon (23 straight sword, 44 bow, 46 crossbow …) |
| f227 / f231 | GetSelectedSpellMotionType / GetSelectedItemMotionType | – | `FUN_1403239f0`: MagicParam (param table 14) refType +0x25, 0xFE unusable / `FUN_140323b20`: EquipParamGoods (table 3) goodsUseAnim +0x3E, 0xFF unusable |
| f232 / f233 | CanCastSpell / HasUsableItem | – | `FUN_140323bf0` attuned magic / `FUN_140325230` quick-slot goods checks |
| f236 / f237 | GetDamageLevel / GetDamageReactionClass | – | ctx+0x1EC / table 0x141A2B780[lvl][ctx+0x1F0] |
| f241 / f242 / f243 | IsActionRequested19 / 20 / IsSlotHeld21 | – | fixed slots 19, 20, 21 |
| f284 / f285 | GetDamageInfo3 / 4 | – | ctx+0x1F4 / ctx+0x1F8 (meaning open) |
| f300 | IsCtxFlagA0_20 | – | ctx+0xA0 bit 20 (meaning open) |
| f305 | HasSpEffectStateInfo | stateInfo | active SpEffect with SpEffectParam.stateInfo == arg |
| f311 / f312 | GetHandWeaponInventoryValue / IsWeaponUsableInHand | hand | PlayerIns vt+0x3D8 / +0x3E0 (low confidence) |
| f1000 / f1001 | GetHP / GetStamina | – | chr+0x3E8 / chr+0x3F8 |
| f1003 / f1004 | RandInt / RandFloat | min, max | |
| c1_3 | SetAnim | weaponSel, animId, layer, blend, loop | resolves weapon-motion anim (FUN_140325f70), plays, handle → ctx+0x80 |
| c1_4 | SetMoveSyncAnim | + syncMode | handle → ctx+0x78, speed synced to WalkAnim |
| c1_101 | SetLocomotionEnabled | bool | ChrCtrl+0x1B0; 0 during rolls/attacks |
| c1_109 | SetChrMotionMode | −1..12 | chr+0x270: which hand's weapon model plays the anim with the player (0 / 1 / 5 / 6 the right only, 4 the left only, else both: FUN_140357ae0, live; TECH_DEBT weapons-6) |
| c1_110 | DisableStaminaRegen | bool | ctx+0x1DC bit 3 |
| c1_123 / c1_124 | OnSpellRejected / OnItemRejected | – | obfuscated PlayerIns vt+0x330 / +0x368 (low) |
| c1_134 | SetAnimOverride | animId | ctx+0x440 |
| c1_1001 | AddStamina | delta | FUN_140322cf0(stamina + delta) |
| c1_1100 | (no-op) | arg | case 0x44C only reads its argument |
| c1_9000 | DebugPrint | string | |

## Implemented in ps2/proto (2026-10-30)
`src/player.c` now uses these values (addresses in its comments): int stamina with the FUN_140322cf0 clamp [-50, max],
max from END (Warrior 95), regen 45/s x TAE 225 % with the fraction carried, dash -1 per 0.1 s without regen,
3.0 s dash lockout, dash only after > 0.3 s in the run gait, ROLL_TAP 0.40, walk/run hysteresis 0.97 +- 0.01 on
tilt / 0.92 (assumed pad mapping), turn 180 deg/s walking / 720 otherwise, roll 30 (> 10 needed, > 9 at release),
backstep a00 680 for 20 on a Circle tap with no stick, R1 needs stamina >= 1. Checked by a native harness
(`fndb/work/ptest`: test.c / test2.c compile player.c with stubs) and in PCSX2. Open: TECH_DEBT gameplay-8, 12-14.

## ESD runtime (2026-10-31)
The names above drive ps2/proto's ESD runtime (src/esd.c, player.c player_esd_env / player_esd_cmd). New from it:
f110(n) = MoveParam row fields escapeF/B/L/R (0x28-0x34), stepMove (0x48), dashEscapeF (0x78) (case 5 found by
map-collision); EzState `~abort` = condition false, `~continue` = no-op (inferred from the bytecode patterns).
See PORTING.md "ESD runtime" and TECH_DEBT esd-1..7.

## Request gate and anim layers (2026-10-31, ESD runtime)
- FUN_140323c60(chr, b): chr+0x3F8 < 1 -> false; b -> true; else !FUN_14032c4f0(chr). FUN_14032c4f0: if
  (chr+0x68)->+0x20 == 0 returns (chr+0x20)->+4 >= 0, else 1 unless the handles at chr+0x16C..+0x178 equal
  DAT_141a2bc90 (0x20FFFFFFFF, invalid handle) -> partner link (throw). Callers: f100 / f102 / f108 pass ctx+0xF2[slot],
  f111 (FUN_140386bb0) ctx+0x49E, FUN_140388020 ctx+0x49F before FUN_140388790.
- FUN_140388020 sets ctx+0x49E = some slot has ctx+0xF2 (Anim Cancel) set, ctx+0x49F = some slot latchable (Key Input
  window or c1_146) with ctx+0x127 set; ctx+0x49D/0x49E cleared each frame.
- FUN_140385550 (c1_3's play): layer < 11 -> ChrCtrl vt+0x38 with slot table 0x14132D000[layer]
  (0 1 2 3 5 6 7 8 9 11 10), layer < 13 -> again with 0x14132D030[layer] (15 16 20 21 17 18 23 24 19 26 25 27 28), the
  second handle stored in ctx+0x80; then FUN_140388670 (latch clear) when animId >= 0. c0000 uses layers 2 / 4 / 6 / 7 / 9
  (group 0: falls 7, plunge 6, damage 9; group 1: actions 6, guard 4).

## EMEVD runtime and event flags (2026-11-02, A2 / E2)

| Value | Where (function / constant) | How found | Confidence |
|---|---|---|---|
| Event flag manager | `DAT_141c7c5f0`; two flag sets (+0x28 and +0x120, active set +0x218), per id digit group (id / 10^7 % 10) a list of area records of 0xA8 bytes (10 x {ptr, size 0x80} per 1000 flags); record counts per group at **0x141369fc0** (set 0: group 0 one record, groups 1 / 5 / 6 / 7 18 records each) | Lua binding SetEventFlagValue (`FUN_140020a70` -> vtable 0x141a2ff00 -> `FUN_1404b12a0` -> `FUN_1404f57c0`), record lookup `FUN_1404f39a0` | high |
| Flag bit | flag n = bit 31 - (n % 1000 % 32) of word (n % 1000) / 32 of its chunk (`FUN_1404f22b0` set, `FUN_1404f23d0` get) | decompile | high |
| EventValue (N flags as a number) | `FUN_1404f2590` get, `FUN_1404f24b0` set: the 64-bit pair of words at the first flag, shift 64 - bit - N: the first flag is the most significant bit; Lua Get/SetEventFlagValue use N = 8 | decompile | high |
| Temporary flags at an area load | `FUN_1404f1fb0` (called from `FUN_1403ce680` in the load task `FUN_14024f530`): clears chunks 4 + 5 of the group-0 record and chunks 5 + 6 of every group-1 record (flags 4000-5999, 1AAB5000-1AAB6999) | decompile | high (when it runs: medium) |
| Temporary flags on the event manager's restart pass | `FUN_1404f20b0`, first call of `FUN_1407cb660` (callers `FUN_1407cbf30`, `FUN_1407cc300`): group-0 chunk 5, group-1 chunks 5 + 6 | decompile | high (that this is the rest: medium) |
| Event instance End / SetEventState | EmkEventIns vtable **0x1413fabf8** +0x28 = `FUN_1407d4230(state)`: 0 ends, else restarts; then sets flag id + slot if id > 98 and slot >= 0. The run loop `FUN_1407d40b0` calls it with 0 at the end; 2003[08] reaches it through `FUN_1407cb090` (instance lists of the event manager, matched by id and slot) | decompile | high |
| Bank 2003 handler | `FUN_1407d0970` (switch on the instruction index: [02] SetEventFlag, [04] AwardItemLot -> `FUN_1404ab360` -> `FUN_1403fc940`, [08] SetEventState, [11] boss health bar `FUN_1404905f0` (entity, name id, slot), [12] HandleBossDefeat `FUN_1404ab4b0(0xFD2, entity)`); bank 2004 handler `FUN_1407ce820` | decompile | high |
| Event clock | Waits (bank 1001, `FUN_1407d3e70`) and elapsed-time conditions (bank 1, `FUN_1407d3d60`) make the same test, NS_FRPG::EcTestPassTime (vtable **0x141400390**, update `FUN_1407e8d00`): s left, less the frame's time each frame, true at 0 or less. [0] s (`FUN_1407e8990`); [1] frames, n x 1/30 s (**0x1412dcf80**) whatever the frame rate (`FUN_1407e8a10`); [2] / [3] a random number of s / frames, drawn once from the shared generator `FUN_1402c8cb0` (`FUN_1407e8a90`, `FUN_1407e8b70`). Registering a test (`FUN_1407ca300`) updates it with a step of 0: the frame that starts a wait takes nothing off, and a wait of 0 is over at once. Live at 60 fps, flag to flag: 200 frames (common 761) 6.67-6.69 s, 0.5 s (common 822) 0.53 s | decompile + constant + live | high |
| Item lot draw | `FUN_1403f5d90` (`FUN_1403f5360` is the online variant): rows id, id + 1, ... while one exists, each rolls one item: weight = basePoint x 100 (cumulate share by the counter, luck items x item discovery else x 1.0 at **0x141615c6c**), items whose get flag (getItemFlagId0N, else the row's) is on are skipped; roll = tempered random x 2^-23 (**0x14130ca90**) x total; "nothing" = lotItemNum 0 or id / category < 0. `FUN_1403fc940` then awards the results and sets their flags | decompile | high (luck factor value: unknown) |
| Region box / cylinder test | FrpgRegionBox vtable 0x14133d258 +0x18 = `FUN_1403f00e0`: offset turned by -rotY, x in (-w/2, w/2), y in (0, h), z in (-d/2, d/2) (bounds from **0x14133d4e0** / **0x14133d490**, set in `FUN_1403efa00`); FrpgRegionCylinder +0x18 = `FUN_1403f0de0`: y in [0, h], xz distance < r | decompile + constants | high |

## Material blend modes (2026-11-19, Polaris 2.1)
- MTD `g_BlendMode` order: the exe's UTF-16 label table in .rdata at 0x141306b36 (file offset 0x1305336) lists the modes
  as `(Normal)`, `(TexEdge)`, `(Blend)`, `(Water)`, `(Add)`, `(Sub)`, `(Mul)`, `(AddMul)`, `(SubMul)`, `(WaterWave)`, then the
  same set prefixed `LS` (the + 32 values). So 0 normal, 1 alpha-tested edge, 2 blend, 3 water, 4 add, 5 subtract, 6 multiply,
  7 add-multiply, 8 subtract-multiply, 9 water wave. tools/material.py classify uses it (SUBTRACT class for 5).
- Not decoded: the D3D11 blend descs behind those modes (BLEND_OP / SRC / DEST per mode), and the FFX particle BlendMode
  table (a different enum: 6 is alpha blend there). material.py SUBTRACT (Cd - Cs x As) and FFX_CLASS stay ASSUMED.

## File read queues and block loads (2026-11-10, thread el8v8a; written up 2026-11-21, Polaris 4.4)
- FUN_14059f530 creates five file-read queues; FUN_14059e300 serves them strictly in order each frame, the work after a
  read capped at about 95 % of a 60 Hz frame. Order (queue names from the exe's strings): Default, BackRead_MapHit
  (collision), BackRead_MapDefault (map), BackRead_MapTpf (textures), Prefetch. A request's queue is its byte +0x39,
  >> 2 & 7. So a block's collision is read before its map, its map before its textures, and prefetch last.
- Block load (WorldBlockRes.cpp, FUN_1403dac50; FUN_1403e1000 walks the blocks, 0x270 bytes each): both the h and the l
  hkxbhd collision of every block are mounted (FUN_1403da1d0), the tpfbhd per area in four groups (_0000.._0003) plus
  GI_EnvM, then the steps WorldBlockNvmPrepare and WorldBlockChrPrepare (characters load with the block, not by
  distance). Area lists: arealoadlist / WorldMsbList.worldloadlistlist (FUN_14027a770). What the l collision is used
  for is not confirmed.
- Ported as far as it helps (TECH_DEBT world-16, world-32): lite sets (collision index + tables) and the collision
  tiles within 16 m go out ahead of map reads; a strict queue order and "map waits for the tiles under it" were
  measured and not adopted (thread el8v8a 2026-11-10, world-32).
- The port now follows WorldBlockNvmPrepare / WorldBlockChrPrepare (2026-11-27, world-46 item 3): a block's navmesh,
  enemy placements and types, effect tables, object types and map AI load with that block (its lite set) at turn-on
  and are let go at its turn-off, instead of every block's at boot.

## Weapon specials, bullets, durability, bows (2026-12-12, ek/arts / ek/bows2)

Facts behind src/bullet.c, src/speffect.c, src/player_bow.c and the durability rules (TECH_DEBT weapons-2, bows-1).
Most were read by agents in the bullet module (0x14041xxxx-0x14042xxxx, clean .text; RTTI BulletIns, BulletManImpl,
BulletEmitter, BulletWaitState / BulletFlyState / BulletExplosionState).

| Value | Where | How found | Confidence |
|---|---|---|---|
| TAE 2 BulletBehavior handler: the BehaviorParam_PC row from the hand's variation (a bow / crossbow: its ammo's) + the event's judge; skips the spawn for the player when the row's mp != 0 and vt+0x3D0 (the weapon's durability) < 1; after the spawn takes one ammo (thunk_FUN_1424E7EC1) | `FUN_140341670`; row id `FUN_1403597C0` = (variation + 100000) x 1000 + judge | decompile | high |
| f311(sel) = the weaponSel's weapon's inventory entry +0x14 (durability) as a float; f312(sel) = EquipParamWeapon isDurabilityDivergence (+0xFF) allows the sel: 1 right, 2 left, 3 two-handed, 4 right / two-handed, 5 right / left, 6 left / two-handed, 7 any | PlayerIns vt+0x3D8 = `FUN_140358f40` (via `FUN_140359170`, `FUN_140749fb0`); f312 = `FUN_140358f90` | decompile + live (Drake Sword at 0: the x305 twin) | high |
| Inventory entry: 0x1C B {category, id, count, handle, ?, durability +0x14, ?}; equip slot -> entry index at inventory +0x24 + 4 x slot (inventory = PlayerIns [0xAF] + 0x280); entries at +0x150 / +0x158, first-array count +0x140 | `FUN_140749fb0`, `FUN_14031d1a0` | decompile + live read | high |
| The hold request (manipulator +0x1C8, f104) is written only by the Triangle toggle (1 -> 3, else -> 1), `FUN_1403912a0` (1 after an equipment change) and a clear: no input asks for style 2 | `FUN_140391230`, `FUN_1403912a0` (caller `FUN_140356840`), `FUN_140391100` | decompile + live | high |
| BulletManImpl global; 128 BulletIns of 0x360 B at man+0x00, active list head man+0x08 (next at +0x348), free list +0x10; BulletIns pos +0x10, orientation +0x20, velocity +0x30, state +0x88 (1 Wait, 2 Fly, 3 Explosion, 4 dying), spawn row +0x94, owner handle +0x9C, distance +0x1F0, life left +0x1F4, flags +0x2D0 (bit 0 alive, bit 7 child spawned), per-state row ids +0x2E0 / +0x308 / +0x330 | `DAT_141c7a488` (set in `FUN_14027b080`); ctor `FUN_140429440`, update `FUN_140429940` | decompile + live (bowdir.py) | high |
| Each state takes a row along the HitBulletID chain (`FUN_140424620`, `FUN_140428750` returns row +0x68); at life end the Explosion slot's row is launched as a new bullet (`FUN_140427380` with code -1) and the bullet dies | `FUN_140426d30` | decompile | high |
| launchConditionType (row +0x99) of the ending bullet: 0 always, 254 life end only, 255 on a hit only, 1 / 2 hit codes 0x14-0x15 / 0x14-0x17 (meaning not found); once only, at the hit point (hit +0xD0) or its position, with its orientation | `FUN_140427380`, `FUN_140425710` | decompile | high (codes: unknown) |
| FollowType (+0x9A bits 0-2): 0 starts in Fly; 1 / 2 start in Wait on the owner (2 snapped each frame, `FUN_140424c50`; 1 eased to a fanned offset, `FUN_1404210b0`); 4 slides on walls. EmittePosType (+0x9A bits 3-5): 0 the dummy poly's matrix (`FUN_140324860`), 2 the same + (0, 1.0, 0) and the parent's heading made level | `FUN_1404241d0`, `FUN_1404246a0`, `FUN_140421760` / `FUN_140421810` | decompile | high |
| Shot i of a volley: yaw (shootAngle + i x shootAngleInterval), pitch (shootAngleXZ + i x shootAngleXInterval) on the base matrix; spEffectIDForShooter once a volley; radius hitRadius -> hitRadiusMax over spreadTime | `FUN_140421810`, `FUN_140422a70`, `FUN_140428aa0` | disassembly | high |
| attachEffectType (+0x9B bits 4-5) 1: each frame pushes other owners' bullets out of the radius (impulse 50, -0.5 up) | `FUN_14042a060` / `FUN_14042a9c0` | decompile | high |
| SpEffect HasState(s): the active list's row +0x156 (stateInfo) == s; stateInfo 102 turns an enemy's run into a walk (EnemyCtrl's move request -> WalkAnim vfunc +0x28: gait 1 -> 0) | `FUN_140404580`; `FUN_140321b50` (only caller `FUN_14037fb90`, EnemyCtrl vt+0xC8) | decompile | high |
| ChrData2 +0x308 hold style, +0x30C / +0x310 the left / right active weapon slot, +0x324.. LH1 RH1 LH2 RH2 arrow1 bolt1 arrow2 bolt2 | live (Triangle tap 1 -> 3) | live | high |
| The aim mode: PlayerIns+0x2A6 bit 4, toggled by L1 with a two-handed bow | live (bowlive.py) | live | high |
| TAE 232 AllowVerticalTorsoAim: its 4 bytes go to ArrowTurnAnim (PlayerCtrl+0x310) +0x1B8..0x1BB; with x the aim's pitch (> 0 up), x = min(x, byte 0), x = max(x, -byte 1) (each when >= 0), then 0 if -byte 3 < x < byte 2; the group +0x1A0's +0x10 = -x (0 outside a window) | `FUN_14039bea0` (stores), `FUN_14039bd40` (clamps), `FUN_14039bd10` (reset) | decompile; live: +0x10 = -(the camera's pitch) to 0.03 deg, the Longbow held drawn (bytes 60 60 0 0) | high |
| The vertical group (+0x1A0, 2 joints: Spine cap 20 deg 0x1412C1F8C, Spine1 cap 70 deg 0x141330200, rate 0.1 each, axis -X of the model, +0x70 = 1): the total handed out greedily in order, each joint's share at +0x20 | `FUN_140440260`; setup in the ArrowTurnAnim ctor (bone names "Spine" / "Spine1"); `FUN_1404425d0` (the joint's turn multiplied into its local rotation) | decompile; live: shares -20 / -13.17 for a total of -33.17 | high |
| TAE 232 bytes in c0000's sets: bows a44 60 60 0 0, crossbows a46 50 50 0 0, most melee attack sets 30 35 18 35 (also 30 15 18 15, 30 10 18 10, 30 20 18 20, 30 30 18 30), a00 6200-6613 and 7540-7550 20-50 | TAE dump | data | high |

## SpEffects, movement sets, wear, death (2026-12-30, ek/effects)

Facts behind src/speffect.c, chrstat.c, combat.c and player_loco.c. "Live" is a running DSR read or driven through its
own functions; the effect list's rules (what replaces, restarts, waits or refuses) are in speffect.c next to the code and
are replayed by its host test.

| Value | Where | How found | Confidence |
|---|---|---|---|
| A physical attack of atkAttribute 0 has no typed cut rate: the Ring of Calamity (all rates x2) leaves it at 77, types 1-4 154 | AtkParam atkAttribute | live | high |
| A counter-hit (row 31 on whoever is struck, a thrust): x1.2, with the Leo Ring on the striker x1.68; other types unchanged | SpEffectParam 31, 2260 | live, both ways | high |
| The right hand's slot in use: ChrData2 +0x310 (0 / 1), 10-11 frames after the press; a resin goes in that frame, the same weapon in the other slot or not; the two-hand grip and the left hand leave it | ChrData2 +0x310 | live | high |
| A gauge returns 1 every 12 frames, an enemy's too | ChrIns +0x418.. | live, frame by frame | high |
| Each later effect of a moss clump or a Divine Blessing comes 3 frames after the one before (bullets of life 0.03 s) | Bullet 170, 190, 220 .. | live | high |
| TAE 66 / 67: the row is on while the window lasts, on any animation; TAE 302 / 401: put on once, at the event's first frame | `FUN_140341f20`, `FUN_140343710` from the TAE dispatcher `FUN_14033fd90` | decompiled | high |
| ESD f1101: the character cannot die (a debug flag, its own flags) | `FUN_14038b540` case 0x44D, `FUN_14032cbf0` | decompiled, live: the curse's state 63 waits for it to clear | high |
| Movement set index = group x 5 + class. Class 0 state 115 up to 25 % load, 1 / 2 / 3 / 4 up to 25 / 50 / 100 % / over or state 102; group 1 / 2 / 3 by moveType 3 / 4 / 5. Table: MoveParam rows 16 0 5 10 15, 36 20 25 30 35, 56 40 45 50 55, 76 60 65 70 75 | [PlayerIns+0x68] -> +0x390 -> table +0x1C0, index +0x210; `FUN_1404040a0` | live at 9 loads with each group on | high |
| Stamina recovery x0.8 in class 3, x0.7 in class 4 | PlayerIns +0x1E4 | live | high |
| Item discovery: 1 + f(humanity) + 2 with state 66; the weight of a lot's enableLuck items | `FUN_1402e2920`, `FUN_1403f5d90` | decompiled | high |
| Wear: inventory entry +0x14 durability, +0x18 blows; at 10 + the effects' maxDurability a point goes, the rest stays | `FUN_14074e760`, `FUN_140403ba0`; the weapon `FUN_140749b70` (not with state 156), the armour `FUN_140749c10` | decompiled; live: 1 a blow landed (light or heavy), 2 a wall struck, 0 a miss; the guarding weapon 1 a guarded hit, each worn piece 1 an open hit | high |
| insideDurability by state: 4 both hands' weapons and the armour, 26 the right hand's weapon, 146 all of them | `FUN_140403c00` | live, every wepParamChange | high |
| Gauges: a guarded hit fills x (100 - *GuardResist) / 100 | EquipParamWeapon +0xFB .. +0xFE | live at 0, 50, 100 | high |
| A death: the moment is the animation's ChrActionFlag 12 (it kills, if HP is left: the curse's 6083, 3.167 s). Rows 2130 / 2131 and their ring go then; YOU DIED 2.5 s + 0.5 s out; +5.4 s souls and humanity 0, the curse row (70 + the count, 71 .. 74) on, 0.5 s to black, the load. Kept: +4.7 s | curse count: PlayerGameData +0x117; `FUN_140402760` what is kept | live, 10 deaths: plain, each ring, first and second curse, curse with each ring | high |
| A curse death makes the player Hollow; the Ring of Sacrifice (126) neither helps nor breaks, the rare one (127) keeps all. A cure clears the count, and HP rises with the maximum (329 -> 659) | | live | high |

## Still unknown
- Slot priority inside the anim player (ChrCtrl vt+0x38) when both ESD groups play anims; what f0 sees then (esd-9).
- Which NpcParam row PlayerIns+0x7E0 points at (PlayerIns ctor is in the obfuscated .text). It no longer matters for
  regen (player override uses 45) or turn rate (not param-driven); HP/MP come from PlayerGameData.
- Where ctx+0x9C (regen %) and ctx+0x98 (turn override) are reset each frame (assumed 100 / −1).
- The anims behind the other ESD stamina costs (3150/3200/4150/4200/5150/5200, 7031/7033, 7504) and what each roll
  movement set (ChrCtrl+0x210 → 700/710/720/730/735/740 families) corresponds to in equip-load terms.
- Pad slot → button mapping beyond rolls/backstep/jump/R1/R2; f284/f285/f300/c1_109 meanings.
- WalkAnim_Twist debug labels ("Turn Gain", "UpperBody Rotation Rate", "Forward Limit Angle"...) have no code refs
  (debug draw is in the obfuscated .text), so its +0x208..+0x218 fields (0.35, 60, 5, 60, 5) are unnamed.

## Tools added (ghidra/scripts, fndb/work)
- `Peek.java kind:addr[:n]` – floats/ints/qwords/disassembly/refs (refs name the vftable slot for data refs).
- `ParamFieldReaders.java [disp]` – reads of the NpcParam row behind ChrIns vtable +0x100.
- `FindOperand.java text…` – instructions containing a substring.
- `DecompileList.java` takes an optional 5th arg: max characters per function (default 24000, which truncated
  the ESD evaluator/dispatcher in fndb).
- `fndb/work/gh.sh <script> args` – headless wrapper; `fndb/work/shrink.py` compacts ESD switch decompiles;
  `fndb/work/params.py` param field offsets; `fndb/work/tae_dump.py` TAE 224/225/flag-7 dump;
  `fndb/work/make_esd_names.py` regenerates data/esd_names.json. Full decompiles: `fndb/work/esd_14038b540.c`,
  `esd_14038dae0.c`, `fn_14031fca0.c`, `fn_1403a5030.c`, `fn_14039fcc0.c`.
