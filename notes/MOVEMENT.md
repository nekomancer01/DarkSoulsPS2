# How the player moves, and how we know

**What this is:** the player's movement as the port does it, and where each rule comes from. The aim is DSR's
behaviour to the 60 Hz frame and the millimetre. Where the port gets there, this says how it was checked. Where it
doesn't, it points to the row in `notes/TECH_DEBT.md`. Facts only (addresses, constants, formulas, measurements), no
decompiled code, as everywhere in `notes/`. Read "The decisions behind it" first: the collision set, exact rules on a
quantized world, and the other choices that explain most remaining differences.

So far this covers the frame (`src/player.c`), the stick and locomotion (`player_loco.c`: walk / run / dash and
turning) and DSR's character proxy, how a move goes through the map collision (`player_move.c`, and `pxproxy.c` /
`pxgeom.c` / `pxsolve.c`).

## Evidence labels

Every rule below, and the comments in the code, carry one of these (strongest first; "live DSR" in a code comment is
LIVE, an exe address alone is READ or CONST):

| Label | Meaning |
|---|---|
| **READ** | Read from the exe's code (decompile or disassembly), cited by address (`FUN_14031FCA0`). |
| **EMU** | DSR's own code run in an emulator on constructed inputs (the exe as an executable spec), e.g. Havok's solver on random plane sets. |
| **CONST** | A value stored in the exe (`DAT_141A2AE74`, an address) or in the game's data (a param row, a TAE event, an ESD state), read directly. |
| **LIVE** | Measured on DSR running, frame by frame at 60 Hz, offline, on a save made for the test. DSR replays a recording identically (DSR against DSR: the same frames, positions to 0.5 mm), so one recording is a fixed fact. |
| **EMPIRICAL** | A rule fitted to LIVE measurements whose mechanism in the exe was not found. It reproduces DSR, but it may be the wrong reason. |
| **DERIVED** | Follows by calculation from READ / CONST / LIVE facts. |
| **ASSUMED** | A guess. Always has a `TECH_DEBT.md` row. |
| **OPEN** | Not known. Said where it matters. |

The recordings (DSR's inputs, positions and proxy state per frame), the reference model the rules were first checked
in, and the tools that compare them are not in this repo: the recordings are measurements of the game (AGENTS.md §1).
What the repo keeps is the result: the rule, its source, and the numbers below.

## How it was checked

- **The proxy's replay**: DSR's recorded proxy inputs (desired move, yaw, states) per update, fed to the port's
  `pxproxy.c`, give the same feet as the reference model, on the port's own collision, to under 0.2 mm per update in
  24 of 26 recordings and 0.34 mm in the 25th (the means under 0.1 mm); the 26th, a walk down the Firelink stairs,
  parts at one update by the face / edge question (collision-19). The reference model follows DSR's recorded proxy,
  on DSR's own float vertices, to under a millimetre per update over ~8,500 updates (walls, stairs, slopes, slides,
  falls, jumps, rolls, the lift), the exceptions being the tie flips and the face / edge normal below. So every rule
  in the proxy section is checked twice: the model against DSR, the port against the model.
- **The clip benchmark**: 271 recordings of DSR (walks, runs, rolls, attacks, turns, falls, jumps, stairs, walls, the
  lift), each played into the port in the Lab with DSR's own inputs and camera at DSR's frame rate; the path, the
  actions and stamina are compared frame for frame. The proxy's share of it is the path along walls, up stairs and
  slopes, off edges and on landing.

## The decisions behind it

The rules below are DSR's. Where the port still differs, it is mostly because of a few deliberate choices. They are
collected here so that a difference found later can be traced to its choice.

### Two collision sets in DSR, one in the port

Every map collision part in DSR exists twice: **l\*** (LoHit, coarse) and **h\*** (HiHit, detailed).

- **DSR's character proxy walks on l\*** (LIVE): DSR's standing heights follow the l\* floor, not h\*'s (collision-7).
- **l\* is a different shape, not just a coarser one.** Stairs on l\* are ramps. The Firelink well's rim is a smooth
  0.65-0.72 m wall on l\*, but 0.35-0.52 m with notches on h\*. So movement on h\* would be wrong, not just more
  detailed: the well's rim was climbable on h\*, and DSR never lets you in (collision-15).
- **The port holds l\* only** (collision.bin; collision-7). It is what movement needs, and it is the smaller set.

### Rules from exact vertices, applied to a quantized world

The rules in "The character proxy" were found and checked against DSR's **exact float vertices**. The reference
model that validates them reads the game's l\* meshes directly, and follows DSR to under a millimetre per update.

The port's collision.bin stores the same triangles with vertices **on a 1/128 m grid** (≤ 3.9 mm off), in 2 m cells,
packed as the format was designed: compact fragments, with integer box tests that depend on the grid. That format
stays. The port reproduces DSR's *behaviour* on top of it instead of changing it:

- **It was checked in two halves.** The rules against DSR: the model on exact vertices against the recordings. The
  implementation against the rules: the port's `pxproxy.c` against the same model *on the port's grid*, to under 0.4 mm
  per update. A difference from DSR is then either a rule (model against DSR) or the grid (model on exact against
  model on the grid), never the code.
- **What the grid costs.** A behaviour that turns on an exact edge can come out a frame earlier or later: a walk-off at
  a sharp cliff edge leaves the face a frame apart, and the fall lands 0.3-0.4 m elsewhere (collision-16). Edges,
  ledges and boxes move by up to 3.9 mm. The grid is also why the ground sweep's tie rule matters: coincident surfaces
  stay coincident on the grid.
- **What exact vertices would cost.** With exact float vertices, Firelink's boot-area collision grows from 632 to 969
  KB. That is a format change, out of scope here.

### DSR's update rate inside the port's frame

DSR updates the proxy, the slide, the air drag, the gravity ramps and the animation blender once per 60 Hz frame. Its
30 fps option changes only the display (LIVE: still 60 updates a second, dt 1/60). Those rules are per update and do
not scale linearly with time (a 0.975 drag per update, a smoothstep fade, a two-update velocity carry). So the port
runs them per 60 Hz step: two proxy updates and two blender steps per 30 Hz console frame (DERIVED).

### Same behaviour, not the same bits

Where DSR's result depends on float rounding, it is not reproduced. The clearest case is exact ties between coincident
triangles, where DSR's own result flips from one update to the next (collision-18). Matching it would need Havok's
arithmetic bit for bit. The PS2's FPU is not IEEE (it rounds toward zero and has no NaN or denormals), so the port
matches DSR's rules and accepts the rounding.

### The port's formats and designs stay

Fidelity work ports DSR's behaviour on top of the port's existing formats and engine designs (the collision grid and
packing, the anim and model formats, the module layout) and documents what that leaves behind. It does not replace
them. A concession like the grid is a row in `TECH_DEBT.md`, so it can be revisited once the other systems are in.

### What the recordings can and cannot say

- **DSR is deterministic** to the frame and to 0.5 mm when a recording is replayed from the same save, so one
  recording is a fact (LIVE: every recording used was made twice, and the two runs agree).
- **Coverage is what was recorded:** Firelink, the Burg's stairs, the lift, the crow route's jump; walls, stairs,
  slopes, ledges, falls, rolls, attacks, turns; one character (the Warrior). A rule is checked as far as its
  recordings reach, and "Known differences" and `TECH_DEBT.md` name what has none.
- **Not yet through the proxy:** enemies still move with collision.c's simpler `col_move` (collision-2), and keyframed
  object bodies (the Firelink lift's cars, doors) are not in the proxy's world (collision-20). Their rules are
  measured; the port's code is not written yet.

## The frame

DSR's frame, as the port runs it (`player_update`):

1. **Input** → the pad's requests (roll, dash, jump, attack slots).
2. **Animations step**: the playing action's root motion; the locomotion's clips (walk / run / dash and the blend
   between them).
3. **The proxy**: the frame's move goes through the character proxy, one update per 60 Hz step (two per 30 Hz frame).
4. **The ESD steps last** (`esd_step`): it sees this frame's proxy (on the ground or not) and decides what the next
   frame plays.

Why this order:

- **The ESD reacts to the proxy on the same frame** (LIVE). At every fall start and landing recorded with the proxy
  (13 transitions), DSR's ESD enters its fall state (14) on the frame its proxy goes airborne and its landing state
  (31-34) on the frame it grounds. The ESD stepping before the move was a frame late at every one.
- **An action out of the loop moves by the loop on its first frame** (LIVE): a roll out of a run covers the run's
  distance on its first frame. With the ESD last this falls out: the loop moved before the ESD started the roll.
- **Nothing of an ended action moves twice** (LIVE): on the frame the ESD ends a roll cancelled into a run, DSR moves
  1.62 m/s; the ESD stepping first moved 3.26 (the action's last step plus its fade's first).

Kept by hand, each because DSR's recordings show it (`player.c`, `player_esd.c`):

- The quick turn's request (ctx+0x1DC bit 1) is set the frame *after* the stick swing (LIVE: the bit and anim 640 on
  the frame after the swing).
- WalkAnim starts a loop clip after one frame stopped with the stick (from standing, after a swing's stop frame), but at
  once when an action re-enables locomotion (ESD `c1_101`) (EMPIRICAL: WalkAnim's states were not decoded).

The one-shot animations end where DSR's do: at their Havok clip's end, where the ESD's IsAnimEnd sees them (LIVE: both
ESD states left one 60 Hz frame after the clip end), not at the TAE's last event, which often runs past it (a00 700:
clip 1.667 s, TAE to 2.367 s). The death anims keep the TAE's length: the respawn waits on it (`tools/export_player.py`).

## Input

- **Stick**: a radial dead zone of 0.37, the magnitude rescaled to reach 1 at 0.95 (READ `FUN_1401AD530`; LIVE: no
  move at 0.35, a walk from 0.40). The stick's heading uses the camera of the frame before (LIVE: DSR moves the
  character before its camera).

## Locomotion (walk / run / dash, turning)

Walking is the engine's, not the ESD's: DSR's WalkAnim / TurnAnim run while the ESD enables locomotion (`c1_101`).

- **Gait**: run above 0.98 of the move vector's length, kept down to 0.96, then held 0.1 s before the walk (READ
  WalkAnim_Twist +0x21C / +0x220 / +0x270; LIVE thresholds).
- **The anim blender** (READ `FUN_14043F1E0` / `FUN_14043F270`; LIVE through DSR's anim control pool): every clip
  change starts a new clip that fades in by a smoothstep over its default blend time (TAE event 16: walk 0.30 s, run
  0.333, dash 0.50, CONST), while the clip it replaces fades out from full weight. The root motion is the weighted mean
  of the clips' root motions over their total weight (floored at 0.025; the standing clip counts with no motion). That
  one rule gives DSR's start ramp, its stop, a short run's release (8 frames in: 2.22 m/s, live 2.18-2.26) and every
  gait change.
- **Turning**: without lock-on the facing snaps to the stick and the *drawn* body follows at 180 deg/s walking, 720
  otherwise (READ `FUN_140381FE0`, TurnAnim+0x74). A swing past 45 deg in a frame (CONST `DAT_14132BD00`) is a frame
  of stop. Past 105 deg while running (> 0.2 s) or dashing (> 0.4 s) it is a quick turn (anims 640 / 610 through ESD
  group 0 states 38 / 37). From standing, more than 135 deg after 0.2 s still: the large turn a00 620 (LIVE).
- **The dash stop**: centring the stick mid-dash plays a00 511 (761 in the medium and heavy sets), a new clip of the
  blend that the dash fades out under (LIVE: its time 1/60 on the release frame); letting go of Circle while still
  moving just runs on.
- **Movement sets** by equip load (MoveParam rows 0 / 5 / 10 / 15 at ≤ 25 / 50 / 100 % / over, the boundary in the
  lighter class) choose the loops and the dash stop (LIVE through the movement-set object, ChrCtrl+0x390). Two-handed,
  the a10 file's loops play (LIVE: the two-handed run is a10's 500).

## The character proxy

DSR wraps Havok's `hkpCharacterProxy` in its own `ChrProxy`. The port reimplements both (`pxproxy.c`), one update per
60 Hz step, against the map's l\* collision. `player_move.c` feeds it the frame's move (the root motion of the
playing animation or the locomotion loop, and the enemies' pushes), split evenly over the frame's updates, and takes
the feet, the velocity and the ground back.

One update (`px_update`):

1. **Velocity in** (READ `FUN_1402BBE40`): the desired move (root motion) per second plus the slope slide; airborne,
   the proxy's last velocity clamped (x, z ±6, y −50..1, CONST) with x / z × 0.975 per update (+0xF0, LIVE); in a
   jump's carry state, the velocity from **two** updates back (+0xD0, below). Then gravity −9.8 scaled by the gravity
   multiplier +0x1E4, except in states +0x1F2 / +0x1F4, which skip slide and gravity entirely.
2. **The still skip** (READ `FUN_1402BB150`): no velocity and supported (a 0.1 m sphere below the feet, READ
   `FUN_1402BD650`) = no Havok step this update.
3. **The lift** (READ `FUN_1402BD420`; the disassembly at `0x1402BD5FD`, which Ghidra's decompile drops): the proxy
   goes up 0.31 m (+0xE4, CONST; 0.8 m, +0xE8, on ground of the material class 300-399, READ `FUN_1402BC4D0`, never
   recorded) before the move; a 0.4 m sphere cast up 1.5 m from there lowers it, to 0 at most, when something is above
   (a box's top beside the character, a rim). This is what makes a 0.33 m box a wall.
4. **Havok's integrate** (READ `FUN_140A78ED0`, `FUN_140A7A210`): up to 10 iterations of a capsule cast (r 0.4, axis
   0.4-1.1 m), the contact manifold kept across updates (findSurface / updateManifold, surface distance
   0.1·|Δv|² + 10·(1 − n·n′)·sensitivity² + Δd², CONST thresholds), each contact a plane kept `keepDistance` 0.05 m
   away (LIVE +0xA8) with a recovery push of 1 m/s when inside it (LIVE +0xDC), slopes steeper than 60 deg (maxSlope
   cosine 0.5, LIVE) also as vertical walls, then **Havok's simplex solver** (`pxsolve.c`, READ `FUN_140AC7210`; EMU:
   checked against the exe's own solver run in an emulator on ~2,400 random inputs, and against a reference solver on
   10,000 random plane sets) and the cast move to the first new surface.
5. **The anti-tunnel cast** (READ `FUN_1402BC870`): a 0.2 m capsule along the move; a hit cuts it.
6. **The ground sweep** (READ `FUN_1402BCB00`): a 0.32 m sphere (0.8 × the capsule's, CONST `DAT_1412B1A24`) cast
   down from 0.01 m above the position lifted by the static lift (+0xE4, not the lowered one; CONST `DAT_141A2AE74`),
   reaching 0.8 m below the lift (+0xE0). Grounded when its bottom rests within lift + 0.4 (lift alone if it was
   airborne or in a jump's carry state, below); the feet go there. Its contact normal is the
   ground: steeper than 35 deg (CONST `DAT_141A2AE50`) slides, `S += g − (g·n)n` with g = 0.5 down (CONST), decaying
   × 0.65 when not steep. The ground's material decides first (READ `FUN_1402BDCD0`): 100-199 and 300-399 never slide,
   400-599 always do (collision.bin keeps the classes of ids over 255 in its material byte: tools/export_collision.py).
7. **Placement**: the feet at the sweep's result; a moving platform's displacement added (the port has no moving
   platforms yet: collision-20).

What took the most finding out, and is worth knowing:

- **Ties are DSR's floating point.** Where several triangles are hit first at the same fraction (an edge seen from two
  triangles; the Firelink stairs carry two coincident copies with different materials), the sweep grounds on the last
  one in triangle order (LIVE: running down the Firelink stairs, 99 cm off before the rule, 0.01 cm after). That fits a
  collector that replaces its closest hit on equal; integrate's capsule casts keep the first (EMPIRICAL). But at
  *exact* ties DSR's own rounding decides, and it flips: dashing down the Firelink and the Burg stairs it took the other
  copy at 1 of 7 ties (LIVE). No fixed order reproduces that, and the PS2's FPU rounds differently from x86 anyway
  (collision-18).
- **The collision grid.** DSR's float vertices put an edge up to 3.9 mm from the port's, so a walk-off at a sharp edge
  can come a frame earlier or later and the paths then part (0.44 m by the landing, walking off a cliff edge). Kept on
  purpose (collision-16): the rules are DSR's, the residual is the grid's.

### The jump's states

The running jump has **no vertical root motion** (LIVE: the desired move's y stays 0 through it). The arc you see is
the animation; the proxy carries the take-off velocity under a reduced gravity.

- **The states** (READ `FUN_14031FCA0`, `FUN_14032FC90`): ChrActionFlag 27 in the jump's TAE (ctx+0xA0 bit 0x1000)
  sets the proxy's +0x1F2 for 6 frames; while it is set, +0x1F3 latches. +0x1E4 follows the TAE's gravity ramp (event
  27: 1.0 through the flag, then 0, then back to 1 over 12 frames, LIVE).
- **Under +0x1F2** the proxy moves by the desired displacement alone: no slide, no gravity (READ; LIVE: vertical speed
  exactly 0 through it, off a ledge).
- **Under +0x1F3** the velocity is ChrProxy+0xD0, the proxy's velocity from *two* updates back (READ:
  `FUN_1402BBE40` stores it at its end, before it sets the new velocity). So the horizontal speed freezes at take-off,
  and in the air the gravity ramp adds up as vy(k) = vy(k−2) + g·dt·gm(k) (LIVE: the jump over the gap on the crow
  route, all 12 updates of the ramp to the bit; a one-update carry falls 0.5 m/s too fast by the ramp's end).
- **The sweep** under +0x1F3 starts at the capsule's centre (0.75 m up, READ `FUN_140879390`) and grounds only with the
  states clear and +0x1E4 back at 1; grounding clears +0x1F3. While +0x1E4 < 1 the character counts as on the ground
  (READ `FUN_1402BC4D0`), so the fall height is counted from the end of the ramp.

## Known differences

| Row | What |
|---|---|
| collision-2 | The proxy's remaining gaps: the +0x6D path (other characters), the anti-tunnel cast never seen hit; enemies still on `col_move` |
| collision-16 | Walk-offs at sharp edges a frame early or late: the 1/128 m collision grid |
| collision-18 | Exact sweep ties on coincident surfaces: DSR's float rounding decides |
| collision-19 | DSR reports a face's own normal where the port's sweep reports an edge contact's |
| collision-20 | Moving platforms (keyframed object bodies, the Firelink lift) are not in the port's proxy |
| collision-21 | The proxy's cost on the EE: pressed into a concave crease, Havok's 10 integrate iterations every update |
| gameplay-23 | The frame after the quick turn 640 ends: DSR still moves 1.26 m/s, the port 0.62 |
