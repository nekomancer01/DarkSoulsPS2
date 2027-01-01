# Tool index

**What this is:** a list of every tool and script in the repository, grouped by what it's for, with one line on what
each does. Use it to find the right script; most tools print their usage with `--help` or in the comment at the top
of the file. Paths are relative to the repo root.

You only need a few of these to build and play (see `README.md`). Heavy jobs (exports, builds, emulator tests) should
run through the job queue, `tools/q [-m GB] <command>`, which waits for free RAM. (The maintainer's per-task notes,
`notes/threads/`, hold extra usage details; they live in the same checkout but `.gitignore` keeps everything in
`notes/` except the public docs out of git.)

## Game data readers (`tools/`)
| Tool | What it does |
|---|---|
| `souls.py` | DCX, BND3, FMG, PARAMDEF/PARAM, TAE |
| `params.py` | Every param table, with Paramdex row names and field descriptions |
| `havok_anim.py` | Havok skeletons + spline-compressed animations |
| `havok_ragdoll.py` | A character's Havok ragdoll (chrbnd hkx): capsule bodies, joints, the bone each follows |
| `havok_collision.py` | Map collision (hkx) -> world-space triangles |
| `esd.py` | EzState (.esd) reader + expression decompiler |
| `lua50.py`, `lua50_pseudo.py` | Lua 5.0 bytecode disassembler, pseudo-code |
| `emevd.py` | Event scripts (EMEVD), decoded with the game's instruction definitions |
| `worldgraph.py` | Which maps load together / connect (level streaming) |
| `dsr_points.py` | FromSoft autotest point lists |
| `flag_scan.py` | Checks the event flag id layout (`src/flags.h`) against every flag id the game data uses |
| `navroute.py` | Walking route between points of one map from the game's navmesh, for a test script |
| `dsr_light.py` | Map lighting, fog, tone map decoded for baking |
| `fev.py`, `fsb4.py` | FMOD event projects (FEV1), sample banks (FSB4) |
| `ffx.py` | DSR effects (FXR1 in sfx/*.ffxbnd): nodes, states, actions, particle data, curves; `--check` |
| `xcheck.py` | Cross-check of the readers against soulstruct |
| `scan/scan.py` | Coverage scan (Polaris 3.4): every reader over every game file (per-file cache in build/scan), variants per kind with status ok / unported / unknown; fails on an unknown not in `scan/known.tsv` (rows point at TECH_DEBT). Readers raise `souls.UnknownVariant`; `SOULS_STRICT=1` makes their silent skips raise too |

## Exporters (game files -> PS2 data)
| Tool | Output |
|---|---|
| `export_map.py` (+ `native/simplify.c`, `texmap.py`) | Map geometry, textures, lighting bake |
| `material.py` | Material classes (Polaris 2.1): MTD -> class (opaque, alpha test, blend, additive, water, foliage, skin, decal, sky), each with its VU1 program, GS state and passes; `material.py header` writes `ps2/proto/src/material_table.h`, `material.py test` checks the classifier (tools/ci/offline.sh runs both) |
| `mtd_census.py <map id>...` | Census of a map's FLVER meshes per MTD: shader, g_BlendMode / g_LightingType / g_IsFoliage, the class material.py gives, the old exporter checks, textures carrying two classes (`--counts`: counts only) |
| `native/simplify.c`, `simplify_native.py` | The map simplifier, the source of truth (in libmapx for export_map; ctypes binding for horizon.py). Output at the shipped settings pinned by `mapx/test_simplify_golden.py` (`--update` after an intended change) |
| `simplify.py`, `simplify_pool.py` | Frozen reference of simplify.c's core collapse (identical with simplify.c's own rules off: `simplify_native.py --test`, `mapx/test_mapx.py`), and the Python fallback's job pool / cache |
| `export_collision.py` | collision.bin |
| `export_normal.py` | bump.bin: normal-map relief for the map (CLUT dot3) |
| `pose_obj.py` | Skinned MSB objects (corpses, hanging chains) posed once as static map geometry for export_map |
| `mapsplit.py`, `horizon.py` | A map.bin split for world streaming (maptab.bin + mapres.bin), and its resident far backdrop (hzn.bin) |
| `farpano.py` | A world block's far panorama (far.bin): the other blocks of its area as a coarse coloured mesh of what is seen of them from the block, baked from their horizons; drawn while those blocks are not loaded (src/world.c, mapblock.c mp_draw_far) |
| `pano.py bake` | The boot map's far backdrop as textured picture layers (pano.bin): the distant pieces horizon.py leaves out (pano_tris), rendered offline into 128 px tiles placed at the depth seen; `mapshot.py` previews them (`--no-pano` = before). The script / build modes are the older PS2-capture path |
| `drawgroups.py` | dg.bin: DSR's draw groups for the runtime (`src/drawgrp.c`) |
| `pvs_bake.c`, `pvs_cache.py` | pvs.bin: the occlusion bake (sampled visible set per camera cell) and its content cache |
| `buildcache.py` | Content-addressed build cache shared by the export steps (pvs, simplify, snd, tex namespaces under build/cache; BUILDCACHE=0 bypass, BUILDCACHE_VERIFY=1 recompute and compare, BUILDCACHE_GB cap); `python3 tools/buildcache.py stats` / `trim` / `clear <ns>` |
| `stepcache.py` | Runs one export step of the generated make rules, or restores its outputs from the build cache's step namespace (key: prerequisites, reads, command line, environment, game version); STEPCACHE=0 runs the tools directly |
| `export_world.py`, `world_budget.py` | World block table (which block packs exist, neighbours, link triangles); streaming budget check across blocks |
| `worldmanifest.py` | Whole-world manifest (Polaris 4.8): every Lordran map cut into world blocks with collision, enemies, spawn, budget row and seams; `--check` fails on a built block without its own RES_BLOCK row, overlapping pinned blocks, a WORLDS name with no block or more than WORLD_MAX blocks; `--propose <map>` prints BLOCKS rows |
| `blockreport.py` | Per-block report and budget gate (Polaris 3.6): triangles and bytes per level, hard tier vs room and residency.h (world_budget.py run unchanged), VRAM per gs_budget.h owner, script / effect coverage; `--strict` fails on a miss (BLOCKREPORT_STRICT=0 reports), `--check` compares with the build's world_budget.json |
| `pano.py` | Far panorama for capture builds (render-distance variant A) |
| `navwalls.py` | Walls of one collision part that seal a doorway another part leaves open (navmesh crosses them onto another part's floor); export_collision.py drops them (NAVWALLS=0 keeps them). `navwalls.py <map>` lists them |
| `export_model.py`, `export_player.py`, `export_combat.py` | Warrior model + animations, player data, combat data |
| `export_chr.py`, `export_enemies.py` | Enemy / NPC models, placements |
| `export_objects.py` | Breakable objects (pots) |
| `export_esd.py` | ESD runtime data |
| `export_emevd.py` | Event scripts (EMEVD) as compact bytecode for `src/event.c` |
| `export_speffect.py` | The status effects' rows (`SpEffectParam`, speffect.gd), each as the fields that differ from neutral |
| `export_progress.py` | New-game progression state (progress.gd) from the starting class; the bonfires a warp can go to, every map's spawn points |
| `export_loading.py` | DSR's loading screen for `src/loading.c` |
| `export_menu.py` | HUD / menu assets |
| `export_items.py` | Item database for the menus: stack sizes, kinds, list order, reinforcement (items.bin), a card per item with stats, name, help line and 32 px icon (cards.bin), long descriptions (desc.bin) |
| `export_screens.py` | DSR menu screens (scr_<name>.bin): menu.drb dialog trees at their own layout (R00 bar, I01 Inventory, I02 Equipment, R02 Status, I06 System; F04 bonfire, C01 Level Up, S02 Reinforce, S01 Repair, C07 Bottomless Box; F25 item get, F15 gestures) and the art each group shares (scr_art.bin, scr_artb.bin) |
| `export_audio.py` | Sound packs data/snd/{main,mAA,cXXXX}.pak: FMOD banks as SPU2 ADPCM (resident / streamed), TAE sound cues, MSB sound emitters (src/sound.c); encoded samples cached in build/cache/snd (SND_CACHE=0 = off); per-sample SPU2 rates (SND_RATE_PICK=global = one rate) |
| `audio_rate.py` | export_audio.py's rate pick: band_loss (share of a sample's energy above each candidate rate's Nyquist) and pick_rates (greedy per-sample downgrade by weighted loss per byte saved until the counted packs fit); test tools/ci/test_audio_rate.py |
| `export_effects.py` | fx.bin: bonfire / MSB SFX particle systems, effect lights, textures; static lights for the map bake |
| `pack.py` | LZ4 area packs (.pak) |
| `area.py`, `gamepath.py`, `verify_game.py` | Per-area selection, game folder, game version check |

## Native libraries (`tools/` subfolders)
| Folder | Contents |
|---|---|
| `meshopt/` | meshoptimizer bindings |
| `liq/` | libimagequant colour quantisation |
| `lz4hc/` | LZ4 high-compression packing |
| `native/` | BC7 decode, LZ4 packer, the map export's C helpers (`geom_native.py` binds them) |
| `mapx/` | The map exporter's C rewrite, libmapx (`mapx_native.py` binds it) |
| `adpcm/` | PS2 ADPCM (VAG) audio encoder |
| `vgmstream/` | Audio decoding |
| `vu1/` | VU1 microprogram generator (`gen.py`), VU emulator (`vuemu.py`) + unit tests, A/B and reference runs |

## Running and testing the PS2 build
| Tool | What it does |
|---|---|
| `pcsx2-run.sh` | Boot an ELF in PCSX2: headless + screenshot, or a visible window (`STATEFILE=`: start from a savestate) |
| `hostexec` | Runs a command on the host: through `distrobox-host-exec` inside a distrobox, directly otherwise (the PCSX2 and reference-game scripts use it) |
| `test-all.sh` | Build + smoke test + render diff + perf check in one run |
| `test-checks.py` | Build, run every test script that checks something (`--list`), four at once, and say what failed or wavers; known failures (`# fails: ID why`), `# needs:`; `--publish DIR` puts the result on the commit; `--lint` checks the scripts' comment lines (CI) |
| `test-run.py` | Run one test script headless; stops 5 s after the first EE log error (`--keep-going` runs on), progress line every minute. Unthrottled by default (`--realtime` / `TURBO=0`: normal speed; the ELF's numbers run on emulated time) and ISO runs warm-start from a cached savestate (`--cold` boots; host-ELF runs always boot) |
| `warmstate.py` | test-run.py's warm starts: per ELF / ISO / boot options / first spawn, a state of the ELF parked at the script's start (testscript.c `park`), cached in build/cache/warm (`WARM_CACHE`, 0 = off); `list` / `clear` |
| `test-smoke.py` | Autotest smoke test |
| `test-gsdump.py` | Graphics regression diff |
| `test-perf.py` | Perf history |
| `test-report.py` | HTML report of a run |
| `test-pcsx2-ini.py` | PCSX2 config for one headless test instance |
| `pine.py` | EE memory by symbol, savestates, test mailbox |
| `pose_check.py` | Offline reference pose for the character |
| `golden.py` | Golden routes (Polaris 0.3): `record` runs the six short ISO routes `ps2/proto/tests/golden_*.txt` (Asylum, Firelink, Burg west, Burg bonfire, Taurus tower / bridge, Parish seam) with GS dumps into `build/golden/base/`; `compare` runs them again into `build/golden/new/` and reports per route the GS dump replay diff (test-gsdump.py), frame p50 / p90 / max and streamer refusals vs the base (`--gate`: exit code = routes over the noise thresholds). Reported, not gating, in `tools/ci/pcsx2-smoke.sh` |
| `budget.py` | Frame and disc budget check of test-run results (the gate table of `test-all.sh --iso --burg`). The frame numbers come from `ps2/proto/src/frame_budget.h` (`load_budget()`); per shot also `miss_run` (missed vsyncs in a row), `frame_max`, busy p50 / p90 / p99 and the governor share `gov_pct`. `--ratchet tools/ci/budget_ratchet.json`: a failing gate passes when the file allows at least the measured value (script / shot or `*` or `run` / gate), the exit code counts the rest, "can lower" lines name entries a run beat (entries only go down); `test-all.sh` passes it to both budget steps when the file exists (`BUDGET_RATCHET=` another file) |
| `ci/budget_ratchet.json` | The frame budget's allowed misses per test script and shot (CI gate of `ci/pcsx2-smoke.sh`); seeded from the baseline of the frame-time plan, lowered as fixes land |
| `ci/test_budget.py` | Offline test of `budget.py`'s header parse and `--ratchet` gate on fixture results (run by `ci/offline.sh` and `ci/pcsx2-smoke.sh`) |
| `gs_budget.py` | GS memory (VRAM) budget per owner from `ps2/proto/src/gs_budget.h` (Polaris 1.1); `tools/ci/gsown.py` (CI hygiene) checks the rows sum to 4096 KB and that GS register words are written only through `src/gs.h` |
| `hitchsum.py` | Summary of the hitch monitor's EE log lines over a run |
| `heapdrift.py` | EE heap drift from an EE log: GC sawtooth or a real leak |
| `soaklaps.py` | Cuts the Burg soak script to its first N laps |
| `save-dump.py` | Reads a save file: header, progression, set event flags; `--expect` checks |
| `colcheck.c` | Host harness: two collision.bin files of one block give the same answers |
| `gamedata_test.py` | Offline test of `gamedata.py` (run by `ci/offline.sh`) |
| `ci/offline.sh` | PR check: VU1 emulator tests, generated `.vsm` up to date, Python compiles (no game data) |
| `ci/pcsx2-smoke.sh` | Self-hosted CI run after each merge to main and nightly: build + smoke (Firelink + Burg areas, one PCSX2 at a time) + golden; gates build, smoke and the frame budget (`budget.py --ratchet ci/budget_ratchet.json`); `--burg` runs the Burg ISO routes (`test-all.sh --iso --burg`, ~30 min with warm starts) instead, the manual gate before merging a perf change |
| `ci/hygiene.py` | PR check: no game data, screenshots, binaries or home paths tracked; TECH_DEBT IDs unique |
| `ci/test_chunk.sh` | PR check (hygiene): the chunk reader and C writer built 64-bit, every refusal (bumped version, missing chunk, other file, truncated), and `tools/chunkfile.py` writing the same bytes as `chunkw.h` |
| `ci/compile.sh` | PR check: compile the engine sources that need no generated header with `-Werror` (ps2dev container) |
| `ci/switches.py` | PR check: the switch registry matches the sources. `ps2/proto/src/switches.h` lists every compile-time switch the engine tests, `tools/switches.tsv` every Makefile variable and every environment variable the tools read, each with its owner module and the PR that added it, and nothing else; `--list` prints the CI builds, `--tsv` the whole registry as one table |
| `ci/switches.sh` | PR check: one `-Werror` compile + link per fallback / debug build in `switches.h` (only the sources a switch reaches are rebuilt; ps2dev container, ~1.5 min) |

## Real hardware and profiling
| Tool | What it does |
|---|---|
| `ps2-iso.sh` | Bootable ISO |
| `build-iso.sh` | One command from the game folder to a playable ISO: downloads the source (or builds this checkout), pulls the ps2dev image and builds in a container on it (`iso-builder/Dockerfile`, Docker or Podman) or with `--engine native`, writes `DarkSoulsPS2.iso` |
| `buildtui.py` | Progress view for a long build: runs a command and shows a progress bar, the current step and the latest output line, redrawn in place, with the full log in a file. `./build-iso.sh` runs under it in a terminal (`--plain` / `DSR_TUI=0` for the plain log); it plans with a `make -n --trace` dry run and follows `make --trace` |
| `ps2-pcsx2.sh` | Debugger / savestate runs |
| `ps2-run.sh` | Real PS2 over ps2link (untested on hardware) |
| `ps2-mc.sh` | Memory card images |
| `ps2-gprof.sh` | gprof profile |

## Reference capture from the real game (duplicate install)
| Tool | What it does |
|---|---|
| `dsr-ref.sh` | Start, load, camera, savestates, screenshots |
| `dsr-ref-cam.py` | Precise camera placement |
| `mapshot.py` | Offline shots of exported map blocks at a spot or a test script's shots (levels as the runtime draws them), sheets next to reference shots and a build before the change: seconds per view, no PCSX2 |
| `chunkstats.py` | Summarise a CHUNK_STATS file (tools/mapchunks.py, one line a chunk): bytes / triangle, corner sharing, the share of triangles eligible for 8-bit positions (pos8%), 8-bit UVs (st8span%) and 5-bit colour (opaque%) |
| `vifsim.py` | A minimal VIF1 model for map chunk packets (STCYCL, STMOD normal / offset, STROW, STMASK data / ROW / protect, the UNPACK forms the map uses): what lands in VU1 memory, so tools/ci/test_st8.py checks every stream form against tools/mapstreams.py decode_streams and that offset mode (MAP_ST8) never outlives its st stream; tools/ci/test_pack.py runs packed packets (MAP_FOLD / MAP_A24 / MAP_IPAD / MAP_GRASS_IDX / MAP_TIGHT) through it against the unpacked ones |
| `seam_audit.py` | Hole audit at every world seam (world.bin links): spots x yaws near each seam, depth renders of every block at full detail against the runtime's picks (blocks on at their levels, far panorama with seam sets, draw groups with DG_SEAM), steady and with the far block still loading; audit.json, a sheet of the worst views, exit 1 over --fail % steady holes |
| `b9-dsr-shots.sh` | Reference shots matching `tests/iso_burg_looks.txt` |
| `dsr_mem.py` | Read / write game memory (position, warp, HP) |
| `dsr-ei.c` | Input injection |
| `dsr-rdc.sh` + `dsr_rdc.py`, `dsr_rdc_replay.py` | RenderDoc capture -> named shader constants |

## Exe research
| Tool | What it does |
|---|---|
| `ghidra/scripts/` | 11 Ghidra scripts: DecompileList, DecompileAt, VtableSlots, FindDisp, FindOperand, RefsTo, JpRefs, ExportFunctions, ParamFieldReaders, Peek, DsrFastAnalysis |
| `fndb/fndb.py` | Function database + code search |
| `tools/exe-dearxan/` | Arxan decryption (route blocked) |
| `tools/exe-vtable.py` | MSVC RTTI / vtable lookup |

## Infrastructure
| Tool | What it does |
|---|---|
| `tools/q` | Job queue: `-m` address-space cap, `-r` RAM reservation against a 20 GB budget (default: the measured peak of earlier runs of the same kind of job + 10 %, from notes/jobq-peaks.tsv, which `tools/qpeak.py` fills; without history builds and test-all reserve 8 GB); builds lock their own build dir, so builds of different `BUILD=` dirs run side by side; notes/jobq.log has wait and run time per job |
| `tools/qd` | Delegator: same arguments as `tools/q`, runs the job on whichever machine in `tools/hosts.local` (git-ignored) has room, copying the tree there over rsync for another machine; `--fetch PATH` copies results back, `-H NAME` forces a machine |
| `tools/qstat.py` | This machine's queue state as JSON (budget, reserved, free, MemAvailable, swap, memwatch level, running and waiting jobs); `--fits GB` exits 0 when a job fits now. Used by `tools/qd` |
| `tools/newbuild` | Seed a new build dir (`make BUILD=...`) or a new clone's `build/` (`--from` another tree's build) from an existing build, stamps included, so only what changed re-exports |
| `tools/srcsum.py` | The Makefile's tool stamps: hash of a Python tool's syntax tree without comments / docstrings, so comment edits re-export nothing |
| `tools/later` | Night queue: `later add <cmd>` keeps long jobs (soaks, routes, sweeps) for the idle hours, `later run` starts them through `tools/qd` (exports to the VPS, PCSX2 runs here); `later timer` prints a systemd timer |
| `tools/lodview.py` | LOD budget viewer: `tools/lodview.py [gen dir]`, then http://127.0.0.1:8771/. Three.js view of every streamed block cell by cell (near / coarse / kept / backdrop from map.bin + cells.bin); pick a meshoptimizer LOD per level or per cell and the distance bands (near, HZN_R, soft edge), and `tools/world_budget.py` recomputes room, arena want per spot, hard-tier gate and WS_B0 / WS_B1 live (~3 s for four blocks). Local only: serves game-derived data on 127.0.0.1 |
| `tools/heapmap.py` | EE heap census: `make HEAPMAP=1` build, run a test, then `tools/heapmap.py <emulog.txt> <proto.sym.elf> [t ...]` lists the live heap per caller (addr2line) and label (pack entry, model) at the chosen hitch times |
| `tools/worktree.sh` | One git worktree per work segment (`wt/<name>`): add, land the changes back, remove |
| `tools/runstamp.py` | Git revision, uncommitted-change hash and ELF / script hashes of a test run (result.json, report) |
| `tools/memwatch.py` | Host memory watchdog (memwatch.service): under memory pressure (PSI, disk swap-ins; zram and page cache don't count) pauses, then kills, the largest job of its own checkout (plus folder names in `DSR_MEMWATCH_TREES`), never other apps; state in `/tmp/memwatch.json` |
| `tools/py` | Runs the exporters' Python (Pillow + numpy) |
| `tools/techdebt-site/build.py` | Builds the tech-debt web page |
| `tools/recipe.py` | The export recipe (tools/recipe.toml: every export step's tool, arguments, environment, inputs, outputs, knobs). `make` regenerates ps2/proto/export_vars.mk + export_rules.mk after a recipe edit (`make --check`: CI), `list <game> <build> [--json]` prints the default build's step instances, `format` the field reference |
| `tools/convert.py` | The default build's packs without make (every export in one Python process; it was also what the retired in-browser converter ran, TECH_DEBT build-23). `--list` shows the steps, `--compare <dir> build` checks them byte for byte against make's. Its steps are tools/recipe.toml's, as make's are. `--lean` removes each intermediate once no later step needs it (the browser's run) |
| `tools/resample.py` | `resize(img, size, resample)`: Image.resize with the two passes in a fixed order (horizontal, then vertical, premultiplied), the pixels of Pillow <= 12 on every Pillow version (13 orders them per shape) and in the browser. Every export's resize goes through it |
| `tools/octree.py` | Pillow's FASTOCTREE quantizer in numpy with a stable bucket sort: the same palettes natively and in the browser (Pillow's own depends on the platform's qsort). Used by texmap, export_map, export_effects, export_menu |
| `tools/iso9660.py` | Bootable disc image in pure Python, same layout and pack order as `ps2-iso.sh` (no xorriso); `ISO_PAD_MB=N` pads the files out to the disc's outer edge (CAV read speed), the image a sparse file |
| `tools/chunkfile.py` | Chunk streams (Polaris 3.3): the container the exported files the runtime reads in place are written in (`pack`/`write`), and read back (`read`, `File.get(id, version)`); `python3 tools/chunkfile.py <file>` lists a file's chunks. C side: `ps2/proto/src/chunk.[ch]` (runtime reader), `tools/native/chunkw.h` (writer for pvs_bake / libmapx) |
| `tools/gamedata.py` | Layout of the game values the ELF loads at boot (player.gd / combat.gd / progress.gd / speffect.gd) and the generator of `src/*_data.h` |
