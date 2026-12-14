# CrossPlatformZombies

Cross-platform (Windows / Linux / macOS) port of `MFCApplication_Zombies` (a zombie-outbreak simulator over real
OSM GIS data). Plan and milestones: `docs/ARCHITECTURE.md`. The MFC original lives at
`~/GitHub/MFCApplication_Zombies`; its `current_work.md` documents the simulation model in detail.

## Layout
- `src/simcore/` — the simulation engine (reads GIS features through `SimFeatureSource.h`: CSV built in, packs via gisdata), ported from the MFC app with minimal changes. **No Qt or OS headers.**
  `SimArchive.h` replaces `CArchive`; `COLORREF`/`RGB` are defined portably in `SimConstants.h`.
- `src/cli/zsim.cpp` — headless runner (load CSVs or a save, run N sim days, print stats CSV). Use it for balance runs
  and benchmarks instead of driving the UI.
- `src/render/` — Qt-free world geometry for the GPU (terrain, buildings, roads in 1 km chunks; land-cover texture).
  `AvatarPack` (file format, BC3/BC5 codecs) and `Avatars` (who looks like what, posing, `FigureAnimator`) for 3D people.
- `src/avatars/` — `zsim import-avatars`: Rocketbox FBX/TGA → `data/avatars/avatars.bin` (ufbx in `third_party/ufbx`).
  `src/gisdata/AvatarFetch.cpp` is `zsim fetch-avatars` (downloads Rocketbox, MIT, into `data/rocketbox`). ARCHITECTURE §14.
  Re-run import-avatars after changing the importer (skin masks, categories): the pack is not rebuilt by the build.
- `src/app/` — Qt 6 Quick application. `SimController` loads packs and runs the paced sim thread; `MapItem` /
  `MapRenderer` (`QQuickRhiItem`) draw with Qt RHI. Shaders share a uniform block that must match `Globals` in MapItem.cpp.
  `OverlayItem` draws combat lines/labels with QPainter using the same `ViewMath.h` camera; `SnapshotTimeline.h`
  interpolates between snapshots for both (along the corners in `RenderVia`). Shaders target GLSL 330 / ES 300 (texelFetch), not ES 100.
  `item.vert/frag` draw things on the ground from `render/ItemModels` (procedural models, `LayoutPile` sizes a pile by its amount;
  `render::ItemVertex` and MapRenderer's `ItemInstance` must match item.vert), on the drawn surface (`WorldMeshes::SurfaceAt`: terrain triangles, or a road ribbon).
  `agent.vert/frag` draw jointed figures (walk cycles from `Globals.world.w`, combat poses from the snapshot's `RF_*`
  flags); people indoors go in a second pass without the depth test (pale, through roofs). `AgentInstance` must match
  agent.vert's inputs. The nearest people outdoors (`--avatar-count`, default 48) are 3D bodies instead (`BuildAvatars`;
  `avatar.vert/frag`, zombie decay in the shader); their sprites are uploaded with no size. `render::AvatarVertex` and
  MapRenderer's `AvatarInstance` must match avatar.vert; the palette texture is a row per figure, 3 texels per bone.
  Day and night: `UpdateSkyLight` turns the snapshot's sun/moon (`SunAltitudeDeg`…, from `UpdateAmbientLight`) into the light
  direction and the `sunLight`/`ambLight`/`skyColor` colours every shader uses (lit windows at night while the power lasts).
  Selection panel: `GetSelectionInRect` attributes (a person's destination and distance; a building's `People` inside) and
  `GetEditFields` (`EditField::CHOICE` shows as a drop-down). `mesh.frag` draws homes' windows from `render::Vertex` wu/wv and the alpha byte; doors are geometry.
- `shaders/` — GLSL 440, compiled to `.qsb` by `qt_add_shaders`.
- Photo-realistic view (View > Photo-realistic World, toolbar "Photo", `--photo`; ARCHITECTURE §15): `render/PhotoTextures`
  generates 28 tileable materials (albedo + surface map: normal xy, roughness, AO) in C++; `--write-textures DIR` saves them
  as PNGs, and `<name>_albedo.png`/`_surface.png` in `<exe>/textures`, `data/textures` or `$CPZ_TEXTURES` replace them.
  `render/PhotoWorld` builds 1 km chunks from the GIS shapes (`PhotoSource`, made in the load thread): procedural houses
  consistent per neighbourhood (`StyleAt`), roofs, roads with kerbs, sidewalks and markings, trees (instanced, 2 LODs),
  water from the land-cover outlines, and barricades/fences/walls from the building status byte (`BuildFortifications`;
  `BUILDING_BARRICADED`, level in the top 4 bits). `app/PhotoRenderer` streams chunks round the camera on worker threads,
  renders a sun shadow map and draws sky, ground, world and water; classic roads and plain blocks fill in beyond it.
  Photo shaders share `photo_common.glsl` / `photo_light.glsl`: edit those, then run `python tools/sync_shader_common.py`
  (qsb has no #include). Bindings: 0 Globals, 1/2 material arrays, 3 PhotoGlobals, 4 shadow map, 5 building status, 6 land use.
  Give every photo pipeline its own binding set (D3D11 pitfall, ARCHITECTURE §15.3). `--focus-fortified [N]` centres a
  screenshot on the Nth most fortified building.
- `src/gisdata/` — region packs (GDAL, no Qt): `RegionPack` reads a pack as a `SimFeatureSource` (vector.gpkg + dem.tif);
  `RegionFetch` downloads OSM (Overpass or a local .osm/.pbf), USGS 3DEP DEM, NLCD land cover, Census blocks. Only fetch code uses the network.
- `data/` — downloaded test data (gitignored): 3 km / 8 km Fairfax packs and 20 km packs for Fairfax, Las Vegas, Hollywood,
  Newport News and Manhattan (built from Geofabrik extracts in `data/osm-extracts/`; see docs/WORKLOG-regions-visuals.md).

## Build
```
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release        # add -DCPZ_BUILD_APP=OFF to build without Qt
cmake --build build -j
```
Overpass downloads go in 8 km tiles under `<pack>/osm/`, trying several public servers per tile; finished tiles
are kept, so re-running `zsim fetch` resumes. For very large areas pass `--osm-file` a Geofabrik `.osm.pbf`. Fetch skips sources already in the pack unless `--refresh`.

Linux packages: `qt6-base-dev qt6-base-private-dev qt6-declarative-dev qt6-shadertools-dev libgdal-dev`.

Windows (MSVC + Ninja, Qt from the Qt installer/aqt, GDAL from vcpkg via `vcpkg.json`): `cmake --preset windows`,
`cmake --build --preset windows`, `ctest --preset windows`, run inside the MSVC environment (vcvars64.bat; from Git Bash:
`cmd //c "<vcvars64.bat> && cmake ..."`). Programs, DLLs and GDAL/PROJ data land in `build-win/bin`, so the commands
below become `build-win/bin/zsim.exe`, `build-win/bin/CrossPlatformZombies.exe`. See `docs/BUILD-windows.md`; the
Windows bring-up status and next steps are in `docs/WORKLOG-windows.md`.

## Two machines, one repo
The project is developed on a Linux VM (GCC, system Qt/GDAL; no GPU) and a Windows machine (MSVC, VS Community, Qt
from aqt, GDAL from vcpkg). Both push to `origin/main`: pull before starting, push when done, don't work on both at once.
- **Keep both builds working.** On push, CI (`.github/workflows/build.yml`) builds Linux and Windows and runs every
  test on `data/fairfax-8km-pack` (macOS is experimental and may fail). After pushing, check it:
  `gh run list`, `gh run view --log-failed`. On Windows, WSL (Ubuntu + the Linux packages above) builds the Linux version locally.
- Portable code: no `<windows.h>` or POSIX headers outside `gisdata/Platform.cpp` (and the `__linux__` profiler in
  zsim); include every standard header you use (MSVC's headers include each other less than GCC's); archive only
  fixed-width types; no GCC extensions (VLAs, statement expressions); paths via `std::filesystem`.
- Line endings stay LF on both (`.gitattributes`). Region packs, avatar packs and saves are the same files on both.
- `data/` is gitignored except `data/fairfax-8km-pack` (the test pack). The other packs and `data/avatars/avatars.bin`
  are copied between machines as zips (`docs/WORKLOG-windows.md`); never commit them. Don't copy `cache/` folders:
  `world.bin` is rebuilt on first load.

## Test
```
build/src/cli/zsim fetch --out data/fairfax-3km-pack --lat 38.8418 --lon -77.3005 --radius 3000 --name "Fairfax VA 3 km"
build/src/cli/zsim --pack data/fairfax-3km-pack --humans 10000 --step 60 --days 0.5      # offline from here on
build/src/cli/zsim --pack data/fairfax-3km-pack --humans census --legacy ...            # census head count; MFC model
build/src/cli/zsim --data DIR_WITH_MFC_CSVS --radius 3000 ...                             # the MFC app's CSV files
build/src/cli/zsim import-csv --data DIR_WITH_MFC_CSVS --out data/mfc-pack --lat .. --lon .. --radius ..
build/src/cli/zsim fetch-avatars && build/src/cli/zsim import-avatars    # 3D people: data/rocketbox (7.4 GB) -> data/avatars/avatars.bin
cmake -S . -B build -DCPZ_AVATAR_PACK=$PWD/data/avatars/avatars.bin    # adds avatar_test (feet on the ground; build/tests/avatar_test PACK DIR draws poses)
cmake -S . -B build -DCPZ_TEST_PACK=$PWD/data/fairfax-3km-pack && (cd build && ctest)        # world-cache + homes tests
```
`build/src/app/CrossPlatformZombies --pack data/fairfax-3km-pack --run --camera 30,40,350 --screenshot out.png`
loads, waits `--screenshot-delay` ms (default 3000), saves the window and quits (visual checks). Test aids:
`--street EYE[,PITCH]`, `--follow human|zombie`, `--target x,y`, `--focus-zombie`, `--select`, `--panel N`, `--save-to FILE`, `--no-slowmo`, `--speed 0`,
`--spawn human|zombie,X,Y[,N]` (a group at a spot; shows even while paused), `--avatars FILE`, `--avatar-count N` (0 = sprites only; given above 0 it
turns 3D people on, otherwise off by default: View > Photo-realistic People), `--hour H` (start a new world at that clock time), `--select-building`,
`--tuning zombies|people` (opens that Tuning dialog), `--daylight` (View > Always Daylight), `--demo-build` (builds one barrier of each
type, the three generators with the trailer cabled to the street, and boxes the people round the view into a selected group;
prints the power flow to stderr);
env `CPZ_DECAY=spread|D` (zombie decay shown, for screenshots), `CPZ_AVATAR_DEBUG=1` (CPU ms per frame of the 3D people). Slow-motion holds the clock while
combat is in a view under 3 km wide, so use `--no-slowmo` or a wide `--camera` for long runs.
The Linux machine is a VM without a GPU: rendering there runs on software (llvmpipe); measure frame rates on real hardware.
On Windows the app uses Direct3D 11 (`QSG_RHI_BACKEND=opengl|vulkan|d3d12` to compare).

## Behaviour modules (simcore)
`docs/BEHAVIOR.md` describes current human and zombie behaviour (Part A) and the requested changes not yet built
(Part B). Update Part A whenever behaviour changes, and move Part B items over when they are done.
Behaviour should model the survival tactics of Max Brooks's *The Zombie Survival Guide* (noise draws zombies, silent
ranged and melee weapons over guns, training and experience matter, sieges, moans that spread, people learning which
tactics work). Check designs against it and note departures in BEHAVIOR.md; paraphrase it, never quote at length.
- `SimulationEngine_Homes.cpp` — building doors, capped census homes, per-household home points and addresses.
- `SimulationEngine_Routing.cpp` — cost grid (10 m) and two-level route planning (grid A* + road graph); stuck re-plans.
- `SimulationEngine_Cover.cpp` — line of sight, hiding / taking cover / entering buildings.
- `SimulationEngine_Access.cpp` — who may enter which building (locks, break-ins, barricades), being indoors
  (`IsInside`: walls protect only people who went in), fleeing to shelter.
- `SimulationEngine_Crowd.cpp` — no overlapping bodies, zombies spreading out (and their heading), families/groups travelling and fleeing together.
- `SimulationEngine_Sound.cpp` — moans, gunshots, break-ins: delivered once per phase (`DeliverSounds`); siege interest;
  people remembering what they heard and keeping away (`HeardDanger`, `SteerFromSound`, route costs in `PlanTrip`).
  Zombie-phase slices emit with `EmitSound(slice, …)`, anything else with `EmitSoundSerial`.
- `SimulationEngine_Weapons.cpp` — weapon choice (guns vs bows vs hand weapons), learning that gunfire draws zombies,
  melee strength by age/health/skill, weapon types found (`FoundGunType`…) and made at home (`Craft`).
  Design reference: Max Brooks's *The Zombie Survival Guide* (BEHAVIOR.md).
- `SimulationEngine_Items.cpp` — things on the ground (BEHAVIOR.md A.13): drops (`PlaceResourceAt`, `DropLoot`; on a
  building they go into its stores), picking up (`CollectGroundItems`, serial) and going to get them (`NearestWantedItem`
  in `PursueGoal`). `--drop TYPE[:KIND],X,Y[,AMOUNT]` in zsim and the app (`ParseDrop`); `--no-ground-items`.
- `SimulationEngine_Walls.cpp` — solid building outlines, repulsion and wall following round buildings in the way
  (`MoveWalled`: every move goes through it; pass the mover's `WallFollow` and target), occupant counts. `SimulationEngine_Names.cpp` + `SimNames.cpp` — names (tables, nicknames, uniqueness).
- `SimulationEngine_Command.cpp` — player commands on groups and people (form, add, remove, leader, rename, disband,
  home, group shelter), all under PriorityLock and followed by a snapshot. Player groups are `PlayerMade`; a chosen
  leader is `LeaderFixed` until they die or leave.
- `SimulationEngine_Barriers.cpp` — player-drawn barriers (BEHAVIOR.md A.17): 3 m panels in a 10 m cell index;
  `BlockZombieAtBarriers` (zombie slices; slides along, damages under `m_BarrierMutex`), opaque types block sight.
  They stop zombies only.
- `SimulationEngine_Power.cpp` — the street grid (A.17): substations (OSM `power` layer, else estimated), feeder
  sections from a road-graph Dijkstra, street lights; generators and cables (`FlowPower`), lit homes and light lures
  (`UpdatePower`, every 60 s). Fetch real substations with `zsim fetch --out PACK --only power`.
- Commute and school return live in `SimulationEngine_Population.cpp` (OutingKind) and `PursueGoal` (GOAL_WAIT).
- `zsim` CSV has columns for every stat these add; `docs/ARCHITECTURE.md` §11 has the before/after numbers.
- `--legacy` = MFC model on the same map (no region data, flat, no line of sight); `--no-los` turns off cover only;
  `--no-access` turns off building access (anyone standing in a building counts as sheltered, as in MFC);
  `--no-crowd` turns off crowd dynamics; `--no-armed-contact` gives everyone the 0.5 s contact step out to gun range (old default).
- Zombie and combat features (BEHAVIOR.md B.2, B.7–B.9, B.11–B.13), each off with its own flag and all off with `--legacy`:
  `--no-heading`, `--no-moans`, `--no-siege-drive` (`--siege-half-life MIN`, default 30), `--no-siege-crowd`,
  `--no-weapon-tactics`, `--no-melee`, `--no-skill`.
- People features (BEHAVIOR.md A.4, A.7, A.8, A.10, A.11), same rule: `--no-solid-walls`, `--no-hide-passerby`,
  `--no-kin-align`, `--no-crafting`, `--no-hearing`, `--no-wall-follow`, `--no-child-care`, `--no-calm-down` (A.4),
  `--no-scavenge-rounds` and `--no-scavenge-trigger` (A.3), `--no-group-caches` (A.8), `--no-decay-weakens`,
  `--no-fieldcraft`, `--no-ruins`, `--no-late-scavenging` (A.14), `--no-slow-decay` (A.6), `--no-dead-rise` (A.15), `--no-group-standing` (A.16).
- Late-stage worlds (BEHAVIOR.md A.14): `--late DAYS` (zsim and the app; also the New World dialog), with zsim overrides
  `--late-survivors`, `--late-zombies`, `--late-destroyed`, `--late-supply`, `--late-groups` and `--late-settle DAYS`.
- Tuning menu (app): global `SimConfig` values (zombie speed, sight, siege damage; people's sight and escape run speed
  `HumanRunSpeedMPS`, walking paces stay fractions of `HumanSpeedMPS`). `kTuning` in SimController.cpp lists them; they are
  applied to each loaded world with `SimulationEngine::SetConfig` (under the engine lock), kept in QSettings `tuning/*`, not saved
  with the world. Anything that bounds speeds (the step levels) must read the config each step.
- Step levels (`RunAdaptive`) sample every distance threshold at the closing speed of the pair, so no event is stepped
  over; `UseThresholdSteps` (`--no-threshold-steps`) adds people's non-zombie thresholds (BEHAVIOR.md A.1). A new
  distance-triggered behaviour needs its range and closing speed added to `thresholdStep` there, or a swept test. `zsim --names N` prints sample names and checks uniqueness.

## Efficiency (docs/ARCHITECTURE.md §12)
- `zsim --profile` prints per-step checks (queries, cells, candidates per query site), phase timers and update-section CPU; `CPZ_OVERLAPS=1` adds overlapping-body samples.
- Human grids are persistent `SimOccupancyGrid`s (300 m detection, 32 m social, 8 m outdoor bodies) synced after each phase with the movers (`SyncHumanGrids`); anything that moves humans outside the human phase / separation must sync them, and anything that replaces the population must set `m_HumanGridsDirty`.
- `CPZ_SAMPLE=1` samples CPU by function (perf is blocked here); `build/tests/spatial_bench` compares spatial structures. Scaling notes: ARCHITECTURE §13.
- k-nearest / nearest queries: use `ForEachNearest` (SimOccupancyGrid, or SimLinearQuadtree for the zombie index; see ARCHITECTURE §13.5) (cost independent of crowd density), not a range scan. Use `FastHypot`, not `std::hypot`.
- Size a grid's cells to the query radius it serves; prefer family/group lists over spatial queries when only kin can match.

## Region data in the sim
`SimulationEngine_Data.cpp`: census homes, LODES jobs, POI supplies, building levels, NOAA climate. Each has a `SimParams::Use*`
flag; `--legacy` turns them all off. Balance comparisons should report both.

## World cache
`<pack>/cache/world.bin` holds the loader's output (grid, roads, buildings, land cover). Its key covers the pack's
sources, centre/radius/grid and `WORLD_CACHE_VERSION` (`SimConstants.h`): **bump that constant whenever
SimWorldLoader's output changes**, or stale worlds will load.

## Versions
- Save format: `ZOMBIESIM_V14` (SimulationEngine_IO.cpp); archive fixed-width types (`std::int64_t`, not `long`: 4 bytes on
  Windows), so saves and caches move between platforms; bump the magic and append a section for new saved state, keeping
  older versions loadable.
- World cache: `WORLD_CACHE_VERSION` (now 7) whenever SimWorldLoader output changes.
- Avatar pack: `kAvatarPackVersion` (AvatarPack.h, now 1) whenever the pack layout changes; then re-run import-avatars.

## Balance runs
Compare two or more runs per variant (single runs vary a lot). Copy the zsim binary first (`cp build/src/cli/zsim data/runs/zsim_x`)
when running in the background, so rebuilding doesn't change a run midway. Don't `pkill -f zsim` from a shell whose own
command line contains "zsim" (it kills itself).

## Working agreements
- Commit or push only when asked ("commit" means commit only, not push). Commit messages end with the
  `Co-Authored-By:` line for the model in use.
- Ask before downloading anything (packs, avatars, tools), stating what, from where and how big.
- After a change: build, run ctest, and for visible changes take an app `--screenshot` and look at it.
- Report balance results across 2+ runs per variant, with and without `--legacy` where region data matters.

## Conventions (carried over from the MFC project)
- The UI never takes the engine lock to draw: read `GetSnapshot()` / `GetCombatData()`. Other engine locks use `PriorityLock`.
- Parallel human/zombie slices may only read shared state and write their own entity.
- Tuning values are named constants in `SimConstants.h`.
- Keep simcore behaviour identical to the MFC engine unless a change is deliberate and documented; new data-driven
  behaviour goes behind a setting so old results stay reproducible.
- LF line endings, UTF-8 source.
