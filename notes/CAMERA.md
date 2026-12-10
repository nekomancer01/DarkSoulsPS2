# How the camera works, and how we know

**What this is:** the follow camera (free and locked) and its collision as the port does them, and where each rule
comes from. The sister of `notes/MOVEMENT.md`, with the same aim (DSR's behaviour to the
60 Hz frame) and the same evidence labels (READ, EMU, CONST, LIVE, EMPIRICAL, DERIVED, ASSUMED, OPEN: the table at the
top of MOVEMENT.md). Facts only (addresses, constants, formulas, measurements), no decompiled code. Where the port
differs, the row in `notes/TECH_DEBT.md` is named.

The code: `src/cam_input.c` (the camera; the pads' dead zones).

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

## Results

The port's own camera, steered by DSR's recorded inputs in the Lab (worst frame per recording, against DSR's view):

| | Before | Now |
|---|---|---|
| Yaw, median recording (60 Hz) | 0.28° | 0.04° |
| Yaw, 90th percentile | 12.6° | 0.43° |
| Pitch, median recording | 2.4° | 0.04° |
| Pitch, 90th percentile | 4.4° | 0.26° |
| Lock-on pitch while locked, median | 0.96° | 0.15° |

- At the console's 30 Hz: yaw median 0.22° (90th percentile 1.22°), pitch 0.12° (0.50°). Part of it is the half rate
  itself: the stick lands a frame ahead mid-turn.
- The camera's internal state is within about 1 mm and 0.006° of DSR's wherever the two players agree.
- The decoded rules themselves, as an offline model on DSR's recorded player positions: yaw median 0.003°, pitch 0.004°
  over 434 recordings.

## Known differences

| Row | What |
|---|---|
| gameplay-32 | Not modelled: the push-out spheres round characters, the wall-avoid mode of the other options value, platform motion (+0x110); obstacles DSR's camera meets by the spawn and over the Firelink stairs that no collision part explains |
| collision-20 | Moving platforms: the lift's cars are not obstacles to the camera (and the lift's LockCamParam row 102 is not applied) |
| collision-6 | LockCamParam rows other than 0 (the lift's camera) |
| esd-7 | The lock point: the target's feet + 1.2 m (EMPIRICAL), not its dummy 220 |
