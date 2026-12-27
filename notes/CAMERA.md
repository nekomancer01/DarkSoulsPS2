# How the camera and the lock-on work, and how we know

**What this is:** the follow camera (free and locked), its collision, and the lock-on's choice of target as the port
does them, and where each rule comes from. The sister of `notes/MOVEMENT.md`, with the same aim (DSR's behaviour to the
60 Hz frame) and the same evidence labels (READ, EMU, CONST, LIVE, EMPIRICAL, DERIVED, ASSUMED, OPEN: the table at the
top of MOVEMENT.md). Facts only (addresses, constants, formulas, measurements), no decompiled code. Where the port
differs, the row in `notes/TECH_DEBT.md` is named.

The code: `src/cam_input.c` (the camera; the pads' dead zones), `src/combat.c` (`combat_lock_frame`,
`combat_lock_switch`: the lock-on manager's rules), `src/player.c` (the lock state each frame).

As in MOVEMENT.md, the recordings and the tools that compare them are not in this repo (AGENTS.md §1): the repo keeps
the rules, their sources and the numbers below.

## How it was checked

- **The camera's internal state, recorded.** The camera recordings read DSR's ChrExFollowCam every frame (the smoothed
  player, the pivot, the orbit point, the ideal and the shown camera, the orbit angles, the pitch memory, the trail and
  rigidity weights, the orbit distance, the stick ramp). So the camera's own logic is compared, not only where it looks,
  and apart from differences in the player's path.
- **The camera bench.** Every recording (463, walks, runs, turns, rolls, falls, walls, stairs, the stick, lock-on) is
  played into the port's Lab with DSR's inputs, the port steering its own camera; the worst frame of each recording
  is compared with DSR's view (yaw and pitch).
- **The lock-on rig.** DSR with the enemies' AI off (DSR's own debug flags), up to four hollows moved by their warp
  request to chosen places around the player, R3 and the right stick sent frame by frame, and the lock-on manager's
  state read every frame: its candidate list (each lock point, the distances and cone cosines it measured, its flags),
  the lock byte, the camera's lock point and DSR's camera matrix and projection. The same trials then run in the
  Lab (`chrwarp` / `chrdrop` / `chrkill` place, drop and kill the hollows) and the lock target is compared frame by frame.

## The camera

One function runs the free and the lock camera: ChrExFollowCam's update `FUN_140236C60` (READ), constants from its
constructor `FUN_140236590` (CONST). Every factor is a fraction a 60 Hz frame; the stick is in rad/s and the timers in
seconds. The port runs the update once a 60 Hz frame (twice at 30 Hz, the player's position interpolated: DERIVED, as
the movement's per-update rules).

### The state

- **S**, the player's position smoothed by 0.1 a frame (+0x190); the **pivot D** = S + 1.42 m (LockCamParam row 0
  chrOrgOffset_Y). The camera always looks at D, never at a target (READ, LIVE).
- **E**, the orbit point, and its angles **P** (pitch, > 0 looking down) and **Y** (yaw) of D − E.
- **F**, the ideal camera: D + 4 m (camDistTarget) along D → E.
- **C**, the camera, easing toward F; **Cd**, the shown position (C after the last collision cast).

### The free camera

- **The trail** (READ): E follows only f = 0.3 + 0.7 w of the pivot's motion (+0x19C). w (+0x154) is 0 while the right
  stick is held, 1 the frame it lets go, then falls to 0 over 1 s. The free frame reads P and Y from D − E. So a player
  walking across the view drags the camera round behind them: there is no other "turn behind" rule (LIVE: w and E
  match DSR's recorded values every frame).
- **The orbit distance** (READ): E sits at R = max(0.5, (1 − clamp(|right_prev · ΔS_xz| / 0.3 m, 0.1, 0.99)) ×
  |Cd_prev − D|): 0.9 × the shown distance at rest, shorter while the pivot crosses the view or a wall is close.
- **The pitch memory** (READ): P = mem + 0.3 × wrap(P − mem) every free frame (+0x1A0), so walking never drifts the pitch.
  The free pitch is clamped to −40° (rotRangeMinX) .. 70°.
- **The stick** (READ; the curve EMPIRICAL): a radial dead zone of 0.37, full at 0.95, the direction kept (the pad
  manipulator's code is encrypted in the exe; a 1/60-step ramp of the stick fits the curve to 0.003 a step). Pitch
  input = stick down, yaw input = stick right. 120°/s (the speed options at 5 of 10: lerp(80, 240°/s, 0.5²)). A full
  push (|input| > 0.998) mostly sideways (|yaw input| > cos 60°) ramps the yaw to 260°/s over 0.6 s and eases the pitch
  3 % a frame toward the push's vertical part (70° down / 40° up at 60° off sideways). On stick frames the angles are
  read from D − C, the memory becomes P, and u = 1 (held 2 s, then falling over 1 s).
- **The shown camera** (READ): C eases toward F by 0.1 across and 0.03 up, with an angular dead band of 0.01-0.02° across
  (+0x1B4 / +0x1B8); each factor blended toward 1 by u (rigid for 2 s after the stick); its distance from D by 0.4.
- **R3 with nothing to lock** (READ; LIVE): P and Y step 0.3 a frame toward (the pitch memory, the player's facing)
  until both are within 1°, or the stick moves after 0.3 s; the lock factors (below) meanwhile.
- **A load or a warp snaps it** (READ): S = the player, P = 0, Y = the facing, C = F.

### The LockCamParam row

The camera reads the floor's LockCamParam row every frame, the same id as the lock-on's (below; `FUN_14024F6B0` hands
it to +0x31C), and blends each field toward it 0.05 a frame (+0x320, READ): camDistTarget (the camera's distance from
the pivot), chrOrgOffset_Y (the pivot's height), rotRangeMinX (the pitch's upper limit), lockRotXShiftRatio and camFovY
(the lock's pitch shift). Row 0 is 4 m, 1.42 m, −40°, 0.6, 43°. Firelink's lift house and shaft use 102 (3.2 m, 1.32
m), as do 20 parts of the Burg and 15 of the Depths; other Burg parts 101 and 103. EMEVD's ChangeCamera (2008[01])
overrides the camera's row for a frame at a time (boss arenas), not the lock-on's; the port does not run it.

### The lock camera

The lock flag is read a frame late: the lock-on manager writes ChrCam +0xA0 / +0x90, the next camera update copies
them (READ; LIVE: the camera swings the frame after the lock byte). On the R3 press that lets the lock go the manager
stops asserting it, so the camera is free on the frame the lock byte drops (LIVE: the release recording's orbit pitch
21.9° → 0.14° off once modelled).

- w = 1 (E moves with the pivot); the stick is not read.
- P and Y step 0.3 a frame (+0x23C) toward the lock point L seen from D. The pitch target puts L lockRotXShiftRatio ×
  fovY / 2 (0.6 × 43° / 2 = 12.9°) above the screen's centre: pT + s + asin(sin s × |E − D| / |L − D|), clamped by L's
  height above D (±40° at 0.5 m, to 70° / −40° at 2 m).
- Within 3° (+0x240, pitch and yaw together) it holds; a step shorter than that closes on a point 3° short (READ; LIVE:
  "stops 2-3° short").
- C eases by 0.4 across and 0.3 up, no dead band. Released, the free branch's memory pull brings back the pitch from
  before the lock (the memory is frozen while locked).

### Collision

All casts are Havok sphere casts of radius 0.05 (`FUN_1402B0AF0`, filter info 0x24: READ), in the mode the reference
saves use (the options byte at 0x141A29320 = 0):

- **E and F are pulled in** to a hit on their casts from D; a **last cast** from D to C clamps the shown position Cd
  only: C and the view direction keep their values. Cd's distance feeds the next frame's R (READ; LIVE: the camera's
  position within 4 mm of DSR's on the wall recordings).
- **What it collides with:** the map's hit filters 0-8 and 9 (LIVE). Filter 9 is a camera-only surface: at Firelink
  h7000B2, a near-level sheet of 264 triangles over the whole map; looking up, DSR's camera stops 0.5 m above the
  floor on it. The port's `COL_CAMERA` (collision-4).
- **The sphere:** the port casts a ray and stops it margin / |cos(the angle to the hit's normal)| short, which is the
  0.05 m sphere against a flat wall (DERIVED; LIVE: DSR's stop short of a grazed wall).
- **Big falls are collision** (LIVE): falling 5 m and more, DSR looks down 10-30° more than the free camera alone would.
  It is E's cast meeting the ledge the player ran off (the orbit distance 3.79 → 1.45 m); the port follows within 6°.
- **The PS2's near plane is 0.5 m** (DSR's camera stops 0.05 m off a wall), so the eye drawn is pulled CAM_WALL in front
  of walls on top of that. This changes no state.

## The lock-on

DSR's lock target manager (LockTgtManImp at `[0x141C7A138]`, constructor `FUN_14040AD70`; READ) runs once a frame
(`FUN_14040B0F0`): it measures every candidate, keeps the line of sight, scores them, commits the lock, then reads the
right stick. Its constants were read from the constructor and again from the running game (CONST, LIVE).

### What it measures from (READ; LIVE)

- **The player's chest:** the feet + 0.8 × min(H, 10), H the character proxy's capsule height (1.5 m): + 1.2 m.
- **The player's facing** (the character's rotation, horizontal), and **the camera's eye and look direction** (ChrCam's
  matrix: the shown camera Cd and D − C).
- **Each candidate's lock point:** the world position of one of the character's dummy polys 220-227 on its animated
  skeleton, recomputed every update (`FUN_140810180`). Every such dummy is its own candidate, a repeated id too; 228 is
  the camera's push-out sphere, not a point. A Lua method can mask points (ChrIns +0x2A4); no DSR script calls it.
- All in 3-D. LIVE: DSR's stored distance and cone cosines for each candidate equal the ones computed from these to
  4-5 digits.

### Range and line of sight (READ; LIVE)

A candidate is **in range** when its distance d from the chest is at most R = 15 m and one of:

- d ≤ 4 m (any direction);
- within 30° of the facing;
- within 60° of the camera's look and 15 m of the camera's eye.

The camera's cone is measured from the eye, about 4 m behind the player: it is why a hollow 5 m to the player's side
(98° off the facing) locks (LIVE).

**R** is LockCamParam's chrLockRangeMaxRadius, blended 0.1 a frame toward the row of the floor:
- 15 m in most rows, 7 m in rows 110-113, 1511, 10003 and 10004 (CONST);
- the row is the floor part's LockCamParamID in its map block's slot (READ, `FUN_14024F6B0`);
- the slot is 0 from the load, set by EMEVD 2008[03]: Anor Londo after Gwynevere and around Izalith's boss, where the
  second ids are the dark rows;
- the floor is the part the character proxy last stood on, kept in the air; parts of HitFilterID 9, 11-21 and 23 are
  never a floor;
- an id the param lacks (-1) is row 0;
- the follow camera reads the same id.

**NpcParam lockDist** (m) adds to every radius above, in full on the camera's axis and tapered to nothing 40° off it
(+0x1524 / +0x1528). It is 0 for 506 of 556 rows (CONST); in the port's areas the Burg's and the Depths' bosses carry
5-15 m. When a lost target is replaced (the auto lock-on option), it counts for nothing.

**Line of sight:** a ray from the camera's eye to the lock point, cast when a candidate comes into range and every 0.5 s
after. A candidate that cannot be seen is never picked or switched to; it never releases a lock (the 2 s lost-sight
countdown exists but is disabled: +0x1574 = 0). What stops it (READ): DSR's collision filter is its own
(`NS_FRPG::FrpgCollisionFilter`, a 64-layer table filled by `FUN_14029F2B0`, which an emulator ran on the exe):
- the ray (filter 0x65, layer 37) meets the map's l\* collision of HitFilterIDs 0-8, 10 and 24-31 (layers 27 / 28), not
  their h\* copies, not the camera-only filter 9, not 11-23;
- the camera's casts (0x24, layer 36) meet the same plus filter 9;
- characters are most likely not in the ray's layers (OPEN in the exe: their layer is set in obfuscated code); objects
  OPEN.

### The pick (READ; LIVE)

Score = (R − d) + 10 × clamp((cos θ + 1) / (cos 30° + 1), 0, 1), θ the angle to the **facing**: the nearest target
within 30° of the facing wins; one 90° off pays 4.64 m, one behind 10 m. The camera only enters through the range test
and the ray.

Every frame the best candidate is marked; on R3's frame that one wins while it stays in range. With nothing in range, R3
turns the camera behind the player instead.

LIVE: 56 picks with two to four hollows (sides, distances, the camera turned away, the cone edges, range 15 m), every
one as the score; the closest decided by 0.02. With the camera pointed 3.6° from one hollow and 31° from another, R3
took the one straight ahead of the player.

### Keeping it (READ; LIVE)

- The lock target wins every frame while it stays in range, seen or not.
- Out of the cones but inside 15 m: the lock moves to the best other candidate, or drops with none (READ).
- Past 15 m, or 0.8 s after it died (0x141A2D7E0): **lost**. Then DSR's auto lock-on option decides: off, the lock
  drops; on, it moves to the best other candidate. There is no release radius beyond the pick's 15 m.
- LIVE: a hollow walked away 0.25 m a step lost the lock at 15.01 m from the chest; killed, it stayed locked 48-49
  frames (0.8 s); both dropped with the option off and moved to the other hollow on the same frames with it on.
- The option is LockTgtManImp +0x1571, copied every frame from the options byte +0x15 (READ, LIVE). The reference save
  has it off. It is the game option "Auto Lock-On", ON by default (the Steam community guide "Mastering the camera" describes it as
  locking another enemy once the target dies or leaves lock-on range); the port keeps the reference save's 0
  (`player_lock_auto`; test scripts: `option autolock 1`).
- R3 while locked lets go: the lock byte reads 1 on the press frame and 0 from the next (LIVE).

### When it cannot lock (READ)

- **TAE ChrActionFlag 55** (`FUN_140340580` case 0x37: ctx+0xA0 bit 22): while it is on, the camera step
  (`FUN_14024F6B0`, 0x14024FD5C) zeroes the lock request, which the pass copies into the lock. No lock starts, and a
  held one drops, with no auto lock-on re-pick. The player's TAE carries it on throws and critical hits, given (each
  weapon's ripostes and backstabs, a2x 3201-3203, 3400-3402, 4400-4402) and taken (a00 6000-6221, 6960, 9000-9463: the
  ESD's thrown states). No fall, jump, roll or other anim carries it, and nothing else gates R3: DSR locks on in the air.
- **A forced release** (+0x1432, set by `FUN_140356840`) while PlayerIns+0x2A6 bit 4 or spEffect state 15 is on. The
  bit is a pad toggle (`FUN_140388020`) that ChrActionFlag 88 clears and blocks, and the camera step reads it to choose
  its camera. GUESS: the bow's aim mode.
- **Targets** must be alive (HP 1 or more) and lockable by the team table, with their lock dummy enabled (`FUN_140810180`,
  each character each frame).
- **A falling target** is not lockable once it has fallen more than 0.5 m. The fall (`FUN_14037AC30`) is ChrProxy
  +0x114 − +0x14, where +0x110 is the position at which the character last stood on the ground. It is compared with
  [0x141C77E88]+0xAC (only when that is above 0). LIVE (2026-12-10): +0xAC reads 0.5 in the game, and through a 3 m
  drop of the player the fall grew from 0 to 3.0 m and went back to 0 on landing.
- **Not lockable** is the death's rule: no new lock, and a held one stays for the 0.8 s grace, then is lost (dropped, or
  moved on by the auto lock-on option). A target that lands within the grace keeps the lock. ChrActionFlag 49 on the
  target skips the grace; no player anim carries it.

### Switching with the right stick (READ; LIVE)

- **The trigger:** the stick as the camera reads it (the radial 0.37 / 0.95 scale above) past 0.95. Then the switch
  waits 0.5 s, unless the stick comes back under 0.5 first. LIVE: raw 0.92 never switches, 0.93 does (0.95 on the
  scaled stick is 0.921 raw); back to 0.64 re-arms at once, 0.68 waits (0.5 scaled is 0.66 raw); held, the stick steps
  one target every 30 frames.
- **The choice** (`FUN_14040C2C0`): each in-range, visible candidate's offset Δ from the current target on the screen
  (ChrCam's view and projection, x and y divided by the clip z rather than w) scores cos(the angle between Δ and the
  stick) / |Δ|; the best above 0 wins: the nearest on the screen within 90° of the stick. Up, down and the diagonals all
  switch; up is up on the screen.
- **The projection:** ChrCam +0x50..+0x5C: 43° vertical field of view, the window's aspect (1.6 on the reference PC),
  near 0.05 m, far 3100 m (LIVE). The port uses DSR's 43° and 0.05 m and 16:9 (the aspect is the window's, not a constant).
  The aspect does not change the follow camera (LIVE, 2026-12-27: the same inputs at 1360 × 768 and 1024 × 768, run
  sideways, walk sideways, right stick: the camera within 0.01 cm on every frame). The same lag is a third more of a 4:3
  screen's width: at most 56 cm off the centre in a sideways run, 20 % of the way to the edge at 16:9, 26 % at 4:3.
- **The lock moves the next frame** (READ; LIVE within the rig's one-frame input jitter).
- LIVE: every switch's target as the rule on the candidates' recorded lock points (DSR's own, from the manager's list).
  Four switches 86-88° off the stick looked like a narrower cone until those were used: one hollow's dummy 220 stands
  1.28 m up and 21 cm forward of its feet, the others 1.22 m and 4 cm back.

### The marker (READ; LIVE)

- **What it is:** menu.drb dialog `F20_LockCursor`. Its one sprite, `lock`, is a glowing ring from Menu08, drawn
  additively (DRB sprite flag 0x200) at the lock point. F20-00 fits the 102 × 102 dialog into a 46 × 46 box, so the ring
  is 34 of 720 UI pixels tall.
- **Its animations** (DRB keys, 1/60 s a frame): `F20_lockon` plays when a lock starts. Its scale keys are 80, 250, 50
  and 100 % at frames 0, 15, 25 and 30. Its alpha keys are 0, 0xB4, 0xFF and 0xFF. `F20_lockout` plays when the lock
  ends: scale 100 to 20 % and alpha 0xFF to 0 over 11 frames, on the target it left.
- LIVE (a Firelink hollow at 6 m, the screen grabbed every 3 frames; the HUD is options byte +0x11):
  - The marker swells to its largest about 15 frames after the lock, is smallest about 10 frames later and is steady
    from about 30.
  - After R3 it shrinks away within about 11 frames.
  - A switch moves it to the new target at its steady size, with no `F20_lockon`.
  - Steady, it is about as bright as its texture: the animation's alpha replaces the sprite's own 0xB4.
  - Its bright pixels span 3.7-3.8 % of the UI's height (the port: 3.9 %).

### What the port does

`combat_lock_frame` / `combat_lock_switch` and the block in `player_update` follow the rules above:

- **The lock points** are the model's dummy polys 220-227 (chr.bin v14, `tools/export_chr.py`) on the enemy's current
  pose (`enemy.c` `lock_points`); a character without a pose or points uses its feet + 1.2 m (the NPC stand-ins). The
  facing's turn toward the target and the lock camera track the point, as DSR's do.
- **The line of sight** casts against `COL_SIGHT` (HitFilterIDs 0-8, 10, 24-31 of the l\* set the port holds).
- **The range** follows the floor part's row (`dg.bin`'s CLCM section, `drawgrp.c` `dg_floor_lockcam`; slot 0 always,
  esd-7); lockDist comes from the variant's NpcParam.
- **The switch's projection** is 43°, 16:9 and a 0.05 m near plane: DSR's own uses its window's aspect (1.6 on the
  reference PC). Either aspect gives DSR's choice on every recorded case; 4:3 misses one.
- **The floor** is the collision part under the feet (`dg_player`), not the proxy's last contact.
- **The pass runs before the player moves** (with the frame before's facing and camera); DSR's runs after the characters
  and reads R3 a frame late (READ).
- The locked target stays in `enemy.c`'s active set whatever the budget (only the 16 nearest characters update).
- **ChrActionFlag 55** is read from the frame before's flags. In the Lab, a backstab drops the lock on its second
  frame, and R3 inside the window does not lock. The forced release is not modelled (esd-7): the port has no aim mode
  and no spEffect states.
- **The fall cut-off** uses the enemy's height when it left the ground (`fall_y0`). In the Lab, a held hollow that
  falls 8.9 m is lost 48 frames (0.8 s) after its fall passes 0.5 m, still in the air. Over a 3 m fall it stays locked,
  and R3 during a fall does not lock.
- **The marker** (`hud.c` `lock_marker`): the `lock` sprite (`tools/export_menu.py`), drawn additively on the lock
  point with the two animations' keys, taken as linear. It is round on the 4:3 screen: 21 lines tall, 23 HUD pixels
  wide. On the console (Firelink, a hollow at 5 m) it swells, shrinks and settles as DSR's does, at 30 Hz.

LIVE vs the port (the same trials in the Lab, the hollows facing as DSR's were warped, the port's own camera): every
pick, every release (at the same 15 m step, 0.8 s after a death, with and without the auto lock-on option), and every
switch's target and frame within two frames (thresholds, re-arm, cooldown, the held repeat, up / down), but two
switches 86-88° off the stick: there DSR's second hollow stood in another pose (its lock point 1.03-1.28 m up, the
port's idle 1.22 m). The 7 m rows and lockDist follow the decode; no recording covers them (no ported floor names a 7 m
row).

## Results

The port's own camera, steered by DSR's recorded inputs in the Lab (worst frame per recording, against DSR's view):

| | Before | Now |
|---|---|---|
| Yaw, median recording (60 Hz) | 0.28° | 0.04° |
| Yaw, 90th percentile | 12.6° | 0.43° |
| Pitch, median recording | 2.4° | 0.04° |
| Pitch, 90th percentile | 4.4° | 0.26° |
| Lock-on pitch while locked, median | 0.96° | 0.15° |

- With the floor's LockCamParam rows and the posed lock points: the medians the same, yaw's 90th percentile 0.30°,
  pitch's 0.33° (the lock-on recordings move both ways: the facing and the lock camera now track the posed point).
- At the console's 30 Hz: yaw median 0.22° (90th percentile 1.22°), pitch 0.12° (0.50°). Part of it is the half rate
  itself: the stick lands a frame ahead mid-turn.
- The camera's internal state is within about 1 mm and 0.006° of DSR's wherever the two players agree.
- The decoded rules themselves, as an offline model on DSR's recorded player positions: yaw median 0.003°, pitch 0.004°
  over 434 recordings.

## Known differences

| Row | What |
|---|---|
| gameplay-32 | Not modelled: the push-out spheres round characters, the wall-avoid mode of the other options value, platform motion (+0x110), ChangeCamera (EMEVD 2008[01]), the casts' skipped materials; obstacles DSR's camera meets by the spawn and over the Firelink stairs that no collision part explains |
| collision-20 | Moving platforms: the lift's cars are not obstacles to the camera |
| esd-7 | The map block's LockCamParam slot (2008[03]); the floor from the feet, not the proxy's contact; objects against the sight ray |
| esd-17 | The "Auto Lock-On" option: DSR defaults it ON, the port runs it OFF (the reference save's) |
| hud-3 | The lock marker: its keys are taken as linear (their INTP curves read as straight lines); it is drawn round on the 4:3 screen, where the rest of the HUD is 16:9 squeezed; no enemy HP bar over the target (DSR shows one with the lock) |
