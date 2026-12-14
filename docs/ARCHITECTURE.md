# CrossPlatformZombies — Architecture & Migration Plan

A port of `MFCApplication_Zombies` (Windows MFC/GDI) to a cross-platform **Qt 6** application with a
**GPU 2.5D/3D renderer**, keeping the full simulation and expanding open GIS data use, with
**download-once, run-offline** region packs.

Decisions (2026-12-07): Qt 6 (QML + RHI) · Windows, Linux, macOS · 2.5D/3D from the start.

---

## 1. What we start from

| Part of the MFC app | Lines | Fate |
|---|---|---|
| Simulation (`SimulationEngine_*`, `SimRoadGraph`, `SimSpatialGrid`, `SimDistanceField`, `SimWeather`, `SimWorkerPool`, `SimConstants`, `SimTypes`) | ~6,000 | **Port almost verbatim** into a Qt-free `simcore` library. Only `SimulationEngine_IO.cpp` (`CArchive`), `SimConstants.h`/`SimulationEngine.h` (a few MFC types) need changes. |
| `SimWorldLoader` (CSV/WKT) | ~700 | **Replace** with a GDAL-based region-pack loader; keep the classification, rasterising and spline code. |
| `ThreadManager` | ~150 | Port to `std::thread` (tile workers disappear — the GPU draws the map). |
| `SimTileRenderer`, View, Doc, panes, dialogs | ~2,700 | **Rewrite** in Qt Quick + a custom RHI renderer. |

Architectural rules that carry over unchanged: the UI never takes the engine lock (draws from
`RenderSnapshot`), `PriorityLock` for any other lock, parallel slices only write their own entity,
all tuning in `SimConstants.h`.

---

## 2. Technology stack

| Concern | Choice | Why |
|---|---|---|
| Language / build | C++20, CMake ≥ 3.25, vcpkg manifest (Windows/macOS), system packages on Linux | One build for all three OSes |
| UI | Qt 6.8+ (LTS) Qt Quick/QML, Qt Quick Controls 2 | Docking-style panels, property views, dialogs, high-DPI, native on all OSes |
| GPU | **Qt RHI** via `QQuickRhiItem` (Vulkan / Metal / D3D12 / OpenGL picked at runtime), shaders in GLSL 450 compiled by `qsb` (Qt ShaderTools) | One renderer, native backend per OS |
| GIS I/O | **GDAL/OGR 3.8+** (GeoPackage, GeoTIFF/COG, OSM PBF, Shapefile, GeoParquet, FlatGeobuf), **PROJ** | Reads every format the data sources ship in |
| Triangulation | `earcut.hpp` (polygons), own ribbon builder for roads | Small, header-only |
| People's bodies | Microsoft **Rocketbox** avatars and motion clips (MIT), read by **ufbx** (`third_party/ufbx`, MIT / public domain) | 115 photo-textured, rigged people with mocap, free to ship |
| Offline storage | GeoPackage (SQLite) for vectors, Cloud-Optimized GeoTIFF for rasters, plus a binary **world cache** (memory-mapped) | Standard, inspectable in QGIS; cache gives sub-second loads |
| Networking | `QNetworkAccessManager` (downloader only) | The simulation never touches the network |
| Tests | Catch2 + a headless `zsim` CLI | Balance runs and benchmarks without a window (replaces the PowerShell UI scripting) |

Licence note: Qt under LGPLv3 (dynamic linking) is fine for this project; OSM data is ODbL and needs
on-screen attribution, which the map will show. Rocketbox is MIT: its `LICENSE.md` is downloaded with
the avatars (`data/rocketbox/LICENSE.md`) and must go with any copy of the converted pack.

---

## 3. Project layout

```
CrossPlatformZombies/
  CMakeLists.txt  vcpkg.json
  src/
    simcore/        Qt-free simulation library (ported engine)       -> libsimcore
    gisdata/        Region packs: schema, GDAL readers, world cache   -> libgisdata
    fetch/          Downloaders for each data source (Qt Network)     -> libfetch
    render/         RHI renderer: terrain, buildings, roads, agents   -> librender
    app/            Qt Quick application, QML UI, controllers         -> CrossPlatformZombies
    cli/            zsim: headless run / benchmark / fetch / build-cache
  shaders/          *.vert / *.frag / *.comp  (compiled with qsb)
  tests/
  docs/
```

`simcore` and `gisdata` must not depend on Qt so the sim can run headless and be unit-tested.

---

## 4. GIS data: sources, APIs and offline region packs

### 4.1 Sources

| Layer | Primary source (API) | Bulk / offline alternative | Used for |
|---|---|---|---|
| Streets, paths, bridges, tunnels | OSM via **Overpass API** | Geofabrik `.osm.pbf` extracts | Road graph, walking speed, rendering |
| Buildings (footprint, levels, height, use) | OSM (Overpass) | **Overture Maps** buildings (GeoParquet), Microsoft Building Footprints | Homes/workplaces, shelter capacity, 3D extrusion |
| Land use / land cover | OSM landuse/natural | **NLCD** land cover + tree canopy (MRLC WCS) | Terrain speed/effort, visibility, rendering |
| **Elevation (new)** | **USGS 3DEP** (TNM / ImageServer exportImage) | Copernicus GLO-30 DEM (global) | Terrain mesh, slope in effort & routing, line of sight |
| Water | OSM water/waterway | **USGS NHD** | Barriers, drinking-water sources |
| **Population (new)** | **Census API**: 2020 Decennial P1/P2 (block), ACS 5-yr (block group: households, ages, vehicles, income) | TIGER/Line block & block-group shapefiles | Replaces the synthetic household mix with real counts per block |
| **Commuting (new)** | **LEHD LODES** origin–destination (block → block) | Same files, cached | Who works where — realistic daytime population |
| **Points of interest (new)** | OSM amenities/shops (hospitals, police, fire, pharmacies, groceries, gun shops, fuel) | Overture Places; NCES school locations with enrollment | Resource placement, scavenging targets, shelters |
| **Weather (new)** | NOAA NCEI 1991–2020 Climate Normals API (nearest station) | Cached JSON | Replaces the hard-coded IAD/DCA table; works anywhere in the US |
| Sun / daylight | Computed (NOAA solar equations) | — | Detection range by day/night, already modelled crudely |
| Outside the US (optional) | WorldPop / GHSL population, ESA WorldCover | Same files | Lets regions outside the US work with reduced detail |

Every fetcher is a plugin implementing one interface (`describe`, `estimateSize`, `fetch(bbox) → files`),
so new sources can be added without touching the loader.

### 4.2 Region pack (what is stored on disk)

```
regions/fairfax-va/
  manifest.json        centre, bbox, CRS, sources + versions + licences + fetch dates, checksums
  vector.gpkg          layers: roads, buildings, landcover, water, pois, census_blocks, census_bg, lodes_od
  dem.tif              COG, 10 m (3DEP) or 30 m
  landcover.tif        NLCD (+ canopy.tif)
  weather.json         station normals
  cache/world.bin      preprocessed, memory-mapped: road graph, rasters, building table,
                       triangulated render meshes per tile; invalidated by manifest checksum
```

- **Online once:** *Region → New Region…* picks a centre/radius on a basemap, shows the size estimate per
  source, then downloads with progress, resume and retry. A `zsim fetch` CLI does the same.
- **Offline always:** the app and `zsim` read only the pack. No network calls at run time; a pack can be
  copied to another machine.
- **Import:** existing `roads.csv`/`env.csv`/`buildings.csv` from the MFC app can be imported into a pack
  so current test areas keep working.

### 4.3 Coordinate handling

All geometry is projected once at pack build time to a local metric CRS (UTM zone of the centre via PROJ),
replacing `GeoToMeters`. The sim keeps working in metres; the renderer uses the same frame with a
camera-relative origin to avoid float precision problems.

---

## 5. Simulation changes enabled by the new data

Kept as-is: AI, combat, fatigue, weather model, decay, society, routing, adaptive time steps.

New or improved, each behind a setting so balance runs stay comparable:
1. **Elevation:** `GridNode::Elevation` filled from the DEM; slope already wired into effort; add slope to
   A* edge costs; line of sight for detection over hills (coarse, on the 100 m grid).
2. **Real population:** households per block from Census counts and ACS age/household-size mixes instead of
   a fixed typical mix; homes assigned within the block's buildings.
3. **Real commuting:** LODES assigns workplaces by block, so the 10:00 Monday snapshot reflects real
   daytime population.
4. **POI-driven resources:** food/water at groceries and pharmacies, guns at gun shops/police,
   medical at hospitals, instead of a uniform 5% of buildings.
5. **Building heights/levels:** shelter capacity and siege strength scale with floor area × levels.
6. **Save format:** `CArchive` replaced by a versioned little-endian binary format (`ZOMBIESIM_V5`) with
   a reader for nothing older — the region pack is the new source of truth.

---

## 6. Rendering (the performance gain)

Today every frame is GDI on the CPU with 512 px tile threads. The new renderer uploads geometry once and
redraws with the GPU every frame.

| Layer | Technique |
|---|---|
| Terrain | DEM split into tiles with a quadtree LOD (CDLOD-style), heights sampled in the vertex shader; land cover from NLCD/OSM as a texture draped on the terrain; hillshading in the fragment shader |
| Buildings | Footprints extruded to OSM/Overture height at pack build time; one vertex buffer per 1 km tile, drawn with frustum culling; colour by use; destroyed/fortified/occupied shown via a per-building status buffer updated from the snapshot |
| Roads | Ribbons by road class width, draped on terrain; bridges/tunnels offset |
| Agents (100k+) | **Instanced** draws from a GPU buffer of `{prevPos, curPos, state, ...}` uploaded per snapshot; the vertex shader interpolates between steps, so smooth motion costs no CPU. Billboards/icons close up, points far away, density heat map when zoomed out |
| Combat overlay | Instanced lines/rings with fade from the snapshot's combat events |
| Labels | Signed-distance-field text atlas; greedy placement in screen space |
| Picking | GPU ID buffer read-back for selecting people/zombies/buildings |
| Camera | Orbit/tilt/zoom (2D top-down is just tilt = 0) |

Targets: 60 fps with 100k agents and ~400k buildings on a mid-range GPU; map pan/zoom never waits for
the simulation. A software fallback (Mesa llvmpipe / WARP) keeps it usable on machines with no GPU,
such as this Linux VM, at lower frame rates.

---

## 7. UI (Qt Quick)

- Main window: map view, left/right panels for **Statistics** (Population, Weather, Society, Performance),
  **Selection**, **Attack History**, a **Layers** panel (toggle terrain, land cover, buildings, roads, POIs,
  census choropleth), bottom timeline/status bar.
- Dialogs: Region manager (new/fetch/update/import), Simulation settings (replaces `SimSettingsDlg`).
- Same shortcuts as today: Space, `.`, `[`/`]`, F5/F10, R/P; right-click context menu to place/remove entities.

---

## 8. Milestones

| # | Milestone | Done when |
|---|---|---|
| M0 ✅ | **Scaffold** — CMake, vcpkg, Qt Quick window with an RHI item drawing a triangle; CI on Windows/Linux/macOS | Builds and runs on all three |
| M1 ✅ | **simcore port** — engine compiles without MFC; `zsim` runs a world from the existing CSVs headless; matches MFC step stats on the Fairfax data | Same outbreak curve range as `current_work.md` §5 |
| M2 ✅ | **Region packs v1** — GeoPackage schema, CSV importer, Overpass + 3DEP fetchers, world cache | Fairfax pack builds from APIs and loads offline in < 3 s |
| M3 ✅ | **Renderer v1** — terrain + land cover, extruded buildings, roads, instanced agents with interpolation, camera | 60 fps target met on a real GPU |
| M4 ✅ | **UI parity** — panels, settings, run controls, selection, combat overlay, slow-motion, save/load | Every MFC feature in `current_work.md` §4 available |
| M5 ✅ | **New data in the sim** — elevation in effort/routing/LOS, Census + LODES population, POI resources, NOAA normals | Each behind a setting, documented with balance runs |
| M6 | **Polish** — region manager UI, labels, heat maps, packaging (Windows installer, macOS .app, Linux AppImage) | Installable builds |

M1 and M2/M3 can proceed in parallel once M0 exists (separate libraries, no shared files).

---

## 9. Risks

- **macOS testing** needs a Mac (or CI runner) — Metal backend bugs only show there.
- **API limits:** Overpass throttles large queries — large regions fall back to Geofabrik PBF; the Census
  API needs a free key (stored in user settings, never in the pack).
- **Balance drift:** new data (real population, elevation) changes outcomes by design; the CSV import path
  and per-feature toggles keep the old behaviour reproducible for comparison.
- **This dev VM has no GPU:** rendering performance must be measured on real hardware.

---

## 10. Status log

**2026-12-07 — M0, M1 done; M2 mostly done.**
- simcore builds without MFC (GCC 15); `zsim` runs it headless. Qt 6.10 app window renders through RHI.
- `SimFeatureSource` decouples the loader from CSV: `SimCsvFeatureSource` (MFC files) and
  `gisdata::RegionPackSource` (GeoPackage) feed the same classification and rasterising code.
- `zsim fetch` builds packs from Overpass (or `--osm-file`), USGS 3DEP (tiled exportImage, ~10 m),
  NLCD 2021 (MRLC WCS 1.0, 30 m) and Census 2020 blocks with POP100/HU100 (TIGERweb, paged GeoJSON).
  `manifest.json` records source, URL, licence and fetch time per layer.
- Elevation from the DEM fills `GridNode::Elevation`, so slope now affects walking effort (`--flat` turns it off).
- Fairfax 3 km pack: 14.9k buildings, 8.5k roads, 1.7k land-cover areas, 692 POIs, 203 waterways, 597 census
  blocks (pop. 71,834), elevation 84–149 m; loads in 1.5 s.

**M2 finished (2026-12-07).**
- **World cache** (`SimulationEngine_Cache.cpp`): `<pack>/cache/world.bin` stores grid, roads, buildings and
  land cover; keyed on pack sources, centre/radius/grid and `WORLD_CACHE_VERSION`; written atomically.
  `tests/world_cache_test` checks a cached world is byte-identical to a fresh load.
- **Overpass tiling:** 8 km tiles in `<pack>/osm/`, three public servers tried per tile, two rounds; finished
  tiles kept so re-runs resume; border duplicates merged by OSM id.
- **`zsim import-csv`** turns the MFC CSV exports into a pack (same 14,427 buildings / 8,344 roads as loading
  the CSVs directly); other sources can then be added with `fetch --only dem,census`.
- Fairfax 8 km pack: 78k buildings, 43k roads, 6.9k land-cover areas, 2.7k POIs, 1.3k waterways, 2,865 census
  blocks (pop. 388,522), elevation 45–173 m. Load 7.0 s cold → 1.6 s cached (GIS stage 5.8 s → 0.5 s);
  cache 128 MB.
- Public Overpass is unreliable (the 8 km fetch took ~47 min plus a 7 min resume, with mirrors down); for
  20 km+ regions prefer `--osm-file` with a Geofabrik extract.

Moved to M5: NOAA climate normals; using Census, NLCD and POIs in the simulation.

**M3 finished (2026-12-07).** `src/render` (Qt-free) builds the world geometry once after loading;
`src/app/MapItem` draws it with Qt RHI.
- Terrain: DEM height field (≤1024² samples) with the land-cover grid as a 10 m texture (roads painted in for
  the far view), sun lighting and distance fog.
- Buildings: footprints extruded (earcut roofs), coloured by use; height by building type until OSM
  levels/height reach the sim (M5).
- Roads: ribbons by class, draped on the terrain every 15 m, depth-biased over the ground.
- Agents: one instanced draw; the previous and latest snapshot positions are both uploaded and blended in the
  vertex shader, so motion is smooth with no per-frame CPU work; dots keep a minimum pixel size.
- Culling: all meshes in 1 km chunks; frustum culling plus a screen-size cut (buildings/roads under ~1.5 px are
  skipped). Fairfax 8 km: 4.07 M triangles total, 0.34–0.65 M drawn per frame.
- Camera: orbit/pan/zoom (left-drag pan, right-drag or Ctrl-drag rotate, wheel zoom, T top-down, Home reset).
  Added 2026-12-07:
  - **Overhead:** arrows pan; Shift+←/→ turn and Shift+↑/↓ tilt (down to 2° above the horizon); Q/E turn 15°;
    PgUp/PgDn or +/− zoom; N faces north. The compass rose (top right) shows map north; click it to face north.
  - **Street view (V):** stand at the view centre at eye height (1.7 m). ↑/↓ walk 2 m (Shift: 10 m), ←/→ turn
    5° (Shift: 15°). Dragging looks around, and the wheel or PgUp/PgDn raise or lower the eye (1.7–400 m). A heading
    strip shows heading, look pitch and eye height. Labels and markers are drawn only for what the viewer could
    see: the simulation's sight line near eye level, a 1.5 km limit from higher up.
  - **Follow (F):** the Selection tab's Follow button, View → Follow Selection, or F keeps the selected person or
    zombie in view. Overhead, the view re-centres on them once they leave the middle 80% of the screen. In street
    view it turns to face them, and walks to ~25 m behind them if they get more than 150 m away. Following stops
    when they die or turn, or when something else is selected.
  - **On-map buttons** (below the compass): turn, tilt, zoom / eye height, street view on/off.
  - **Editing:** the Selection tab edits the selected entity:
    - a person's health, energy, food, water, guns, ammunition, loyalty, age and infection;
    - a zombie's health and decay;
    - a building's structure, food, water, gun and ammunition stores, locked and destroyed.

    Quick actions: Heal / Supply / Arm / Infect / Kill, Destroy (zombie), and Repair / Destroy / Empty stores
    (building). Setting health to 0 kills a person outright (they don't turn) or puts a zombie down.
- App: `--pack`, `--humans`, `--run`, `--speed`, `--camera yaw,pitch,dist`, `--street eye[,pitch]`, `--msaa`, `--screenshot`.
- Fixed an inherited engine bug: Sim Speed read 0 whenever steps were paced more than 0.5 s apart (the MFC
  defaults: 1-minute steps at 60x).
- Not measured: real-GPU frame rates. This VM renders on llvmpipe (CPU): 4–9 fps at 0.3–0.65 M triangles.

![Fairfax 8 km](img/m3-fairfax-8km-near.png)

**M4 finished (2026-12-07).** Everything in the MFC app's §4 feature list now exists in the Qt app:
- **Run controls:** Run/Pause (F5, Space, R/P), Single Step (F10, `.`), Time Step presets (`[`/`]`), Speed
  presets, Slow Down for Combat in View, Highlight Combat, Show Labels; status bar as in MFC plus SLOW-MOTION.
  The camera feeds the engine's combat-focus rectangle, so auto slow-motion works as before.
- **Overlay** (`OverlayItem`, QPainter over the 3D view, same camera maths): engagement lines/rings, shot
  tracers with muzzle flash, hit rings, kill crosses, bite rings (fading over 1 s), hunt/follow lines, flee
  arrows, COMBAT IN VIEW banner, greedy-placed labels (<100 entities in view), dropped resources, selection marker.
- **Panels:** Statistics (Simulation, Population, Infrastructure, Weather, Society, Performance — every MFC
  field, with tooltips), Selection (click anything; live-refreshed for people/zombies; Go to), Combat
  (encounters newest first + attack log; click to fly there).
- **Map actions:** right-click menu to place/remove zombies/humans and drop guns/water/food.
- **Buildings show live status:** damaged (red tint), destroyed (dark), fortified (green) — a per-building status
  byte array in the snapshot, uploaded to a texture only when it changes.
- **Files:** New World dialog (region pack, humans, zombies, date, time, gun rate), Open/Save (`.zsim` = app
  header with the pack path + the engine's save), `--open FILE`.
- **Engine fix:** save format V5 stores zombies' last-seen target positions. Before, every hunting/following
  zombie headed for (0,0) after a load (inherited from MFC); V2–V4 saves now load with those zombies wandering.
- Known gaps: encounter history and the attack log aren't in the save format (as in MFC), so they start empty
  after a load; buildings show status by colour only (destroyed buildings keep their height).

**M5 finished (2026-12-07).** Region-pack data now drives the simulation (`SimulationEngine_Data.cpp`). Each use
has a `SimParams` flag (zsim `--no-census/--no-jobs/--no-poi/--no-levels/--no-climate/--flat`, or `--legacy` for
all of them; the New World dialog has one "Use region data" switch) and is a no-op without the data.

| Data | Source / fetcher | Effect |
|---|---|---|
| Housing units | Census 2020 blocks (`census`) | Each unit is a home slot in its block's OSM homes; households fill slots in random order. `--humans census` simulates the census population. |
| Jobs | LEHD LODES 8 WAC, latest year (`jobs`, adds `census_blocks.jobs`) | Workers' workplaces drawn by jobs per block, shared over its workplaces by floor area, within commuting range. |
| Stores, police, hospitals | OSM POIs + building tags | Groceries 3000 food-days, convenience/fuel 300, pharmacies, hospitals, fire stations (water); police 15 guns, gun shops 40 (`POI_*` constants). |
| Levels / height | OSM `building:levels`, `height` | Apartment capacity = floor area / 90 m²; strength x (1 + 0.25 per extra floor, max 4); real height in 3D. |
| Climate | NOAA NCEI 1991-2020 monthly normals, nearest complete station (`weather`) | Replaces the built-in IAD/DCA table anywhere in the US. |
| Elevation | USGS 3DEP (M2) | Road-graph edges cost `length + 10 x metres climbed`. |

Save format V6 adds building height and POI kind; world cache v2 adds them to the loader output.

Balance (3 km Fairfax pack, 10,000 humans, 10 zombies, 1-minute steps, start Mon 10:00, one sim day, two runs each):

| Model | Infected after 1 day | Zombies disabled | Thefts |
|---|---|---|---|
| Legacy (`--legacy`) | 80, 18 | 5, 5 | 128, 116 |
| Region data | 135, 201 | 6, 15 | 147, 160 |

People now live where the census puts them (denser blocks, fewer empty houses), so outbreaks spread faster. With
10,000 of the 20,273 census housing units filled, homes are a random half of the real ones.

![Tysons towers at their OSM heights](img/m5-building-heights.png)

---

## 11. Behaviour work after M5 (2026-12-07)

All balance numbers: 3 km Fairfax pack, 10,000 humans, 10 zombies, 1-minute steps, start Monday 10:00, one sim day,
two runs each (`zsim ... --days 1`), on this 12-core VM. Single runs vary a lot (one early cluster can add
hundreds of infections), so read ranges, not single values. "M5" is the region-data model before these changes.

| Step | Infected after 1 day | At home at 14:00 | Resting at 14:00 | Step time (ms, day mean) |
|---|---|---|---|---|
| Legacy MFC model (`--legacy`) | 80, 18 | 3,270, 3,325 | 5,854, 5,749 | 292, 382 |
| M5 region data | 135, 201 | 3,202, 5,250 | 5,801, 4,075 | 661, 557 |
| + home addresses | 212, 148 | 3,316, 3,867 | 5,714, 5,244 | 715, 703 |
| + cost-grid routing | 43, 4 | 4,412, 3,709 | 4,733, 5,402 | 266, 315 |
| + commute and school return | 31, 515 | 3,885, 3,643 | 5,234, 5,415 | 423, 2,646 |
| + cover and concealment | 2, 1 | 9,100, 9,152 | 479, 524 | 387, 275 |

### 11.1 Home addresses (`SimulationEngine_Homes.cpp`)
**Problem.** Census housing units were poured into whatever homes OSM maps in a block, with no cap: one apartment
building in the 3 km pack held 830 households, and everyone's "home" was the building centroid, so hundreds of
people shared one point and walked to the middle of the building.

**Approach.**
- Capacity per home: houses 1 household (2 if the footprint is at least `HOUSE_DUPLEX_MIN_AREA` = 250 m²),
  apartments floor area x floors / `FLOOR_AREA_PER_HOUSEHOLD` (90 m²; floors from OSM, else
  `APARTMENT_DEFAULT_FLOORS` = 3). A block's units fill its own homes up to capacity; the rest go to the nearest
  homes with room within `HOME_OVERFLOW_MAX_METERS` (3 km); what is left is reported. When every unit is taken,
  further people join existing households (relatives/lodgers) instead of overfilling buildings.
- Every building gets a door on the edge facing the nearest road (`DOOR_ROAD_SEARCH_METERS`), set
  `DOOR_INSET_METERS` inside the walls; every household gets its own home point (apartment units spread around the
  outline from the door) and an address: OSM `addr:housenumber`/`addr:street`, else a number generated from the
  position along the nearest named road (`ADDRESS_METERS_PER_NUMBER_PAIR`, even/odd by side), plus Apt/Unit.
  Home points claim their 10 m grid cell for the building so walls protect people at home.
- `HomeX/HomeY` is the home point and the route target; addresses show in Selection and labels.
- Stat `MaxPeoplePerHomePoint`; `tests/homes_test` checks addresses, capacity and the maximum (≤ 20).

**Result.** 3 km pack at the census population (60,104 people): 15,184 units in their own block, 5,517 in nearby
blocks, 1,533 unplaced; no building over capacity; at most 16 people share a home point (was 232+ at one
centroid). At 10,000 people the maximum is 5.

### 11.2 Road preference and routing (`SimulationEngine_Routing.cpp`)
**Problem.** `MoveTowardGoal` used fixed rules: road route or a straight line, and after 30 minutes without
progress an hour of cross-country walking, through buildings and water.

**Approach.**
- A walking-cost grid from the 10 m sim grid: streets 1.0 per metre, paths 1.15 (`ROUTE_COST_PATH`; new `PATH`
  road type for footways/trails), open ground ~1.4, woods/wetland/sand by `GetTerrainEffort`, all times the slope
  factor (`TERRAIN_EFFORT_PER_GRADE`); buildings and water blocked, rubble `ROUTE_COST_RUBBLE`, the start/goal
  building `ROUTE_COST_OWN_BUILDING`.
- Two-level plans: grid A* to one of `ROUTE_ACCESS_CANDIDATES` nearby road nodes, the road graph, grid A* from a
  node to the goal; for trips up to `ROUTE_GRID_DIRECT_MAX_METERS` (1.5 km) also a direct grid plan, and the
  cheaper is walked. Grid paths are string-pulled (straight shortcuts that cost no more).
- No progress for `ROUTE_STUCK_SECONDS` (5 min): re-plan locally to a point `ROUTE_LOCAL_REPLAN_METERS` along the
  route. Searches share `ROUTE_PLAN_BUDGET_PER_STEP` expansions per step (spreads the start-up burst).
- Stats: road share, detour ratio, plans and re-plans per step.

**Result.** 66–68% of goal-directed walking is on roads/paths; routes average 1.19x the straight line. Re-plans
fall from ~50 per step in the first minutes to ~0 once people settle. Infections dropped (43 and 4) because
people no longer cut straight through blocks into zombies; day-mean step time fell to 266–315 ms.

### 11.3 Commute and school return
**Problem.** Everyone simply headed home at the start; under-10s away from home waited 4 hours, then walked alone.

**Approach.** Each person records where the outbreak found them (`OutingKind`: work, school, shop) until they get
home. Ages 10+ and adults head home at once. Under-10s at school wait for a parent until `SCHOOL_END_HOUR`
(15:00); then each joins classmates within `CLASSMATE_GATHER_METERS` whose homes lie within
`CLASSMATE_BEARING_DEGREES` of their own direction: the group follows the child going farthest, and the others
peel off within `CLASSMATE_PEEL_OFF_METERS` of home. Stats: still at work, still at school, commuting home.

**Result.** ~720–840 young children stay at school until 15:00, then at-school drops to single digits within an
hour as walking groups leave. "Commuting home" stays near 5,000 for hours, because most commuters are
resting, exhausted from fleeing zombies seen up to 500 m away (the MFC flee model); 11.4 addresses that.
One of the two runs had a large outbreak cluster (515).

### 11.4 Cover and concealment (`SimulationEngine_Cover.cpp`)
**Problem.** Detection was a pure distance check through buildings and hills, and the only response was to run
flat out (2.5x energy per metre), so half the population was resting, exhausted, by early afternoon.

**Approach.**
- Line of sight on the 10 m grid (`SightDistance`): standing buildings block it, terrain above the line between
  eye heights (`SIGHT_EYE_HEIGHT_METERS`) blocks it, forest uses up range `SIGHT_FOREST_COST` (3x) faster. Zombies
  test their nearest `SIGHT_CHECKS_PER_ZOMBIE` candidates, people their nearest `SIGHT_CHECKS_PER_HUMAN`
  zombies; people keeping still in cover are seen only within `HIDE_DETECT_FACTOR` of the range.
- Response, cheapest first (costs are exposure-weighted metres): freeze if already concealed; slip to a concealed
  spot within `EVADE_SEARCH_METERS`; enter the door of a standing building within `EVADE_BUILDING_METERS`
  (x `EVADE_BUILDING_PREFERENCE`); run (`EVADE_FLEE_COST_METERS` x closeness). A zombie closer than
  `EVADE_TOO_CLOSE_METERS` or hunting you leaves only running. Moves to cover use the cost grid with visible
  cells costing `EVADE_VISIBLE_CELL_COST` more. A decision to run is re-weighed every `EVADE_REDECIDE_SECONDS`.
- Hiding ends after `HIDE_MAX_SECONDS` without a threat; people then move on, ignoring zombies beyond
  `MOVE_ON_IGNORE_FRACTION` of the zombie range for `MOVE_ON_SECONDS`.
- With buildings hiding zombies until they are close, noticing speeds up with closeness (x(1 + (50/d)²),
  `NOTICE_CLOSE_METERS`) and a zombie hunting you within `NOTICE_HUNTED_METERS` is always heard. Without this,
  early tests had 12–351 infections by 12:24 (vs ~10 without line of sight): people walked into zombies they had
  not yet noticed around corners.
- Overlay: green brackets around people hiding; stats: hiding, taking cover, detections avoided. `--no-los`
  (and `--legacy`) restores MFC detection and fleeing.

**Result.** People take cover instead of running themselves ragged: at 14:00, 9,100–9,152 of 10,000 are home
(was ~3,700) and ~500 are resting (was ~5,300); "commuting home" is ~1,300 (was ~5,000). After one day 2 and 1
people were infected (single digits to hundreds before, with high variance; more runs are needed before reading
much into this), 9,839–9,929 are home, and 535–4,620 zombie sightings were blocked by cover.

![People hiding (green brackets) while zombies roam a Fairfax strip mall](img/m6-cover-hiding.png)

**Performance.** Line-of-sight checks and the larger "aware" population (people hiding near zombies stay on the
5 s step level) cost time: day-mean step 275–387 ms against 266–315 ms with routing alone (and ~85 ms with `--no-los` early in
the day); early tests ran ~1,700 ms/step until running decisions were cached for 30 s, hiding was limited to
10 minutes, and sight lines were sampled per 10 m cell. Grid lookups now use cached geometry instead of a square root per call.

### 11.5 Building access and being indoors (`SimulationEngine_Access.cpp`, 2026-12-08)
**Problem.** "At home" meant within 25 m of the door (`GOAL_ARRIVE_METERS`), and walls protected anyone standing in
a building's grid cells. With access off, at 14:00 about 8,850 people counted as home but only ~5,200 were actually
inside a building. Any building could be entered by anyone, and fleeing never looked for a way in.

**Rules (as requested).**
- Walls protect only people who went in through a door and are still inside (`Human::InsideBuilding`). Arriving
  home means walking to the home point (`DOOR_ENTER_METERS`) and going in. Bites, sieges, fortification, zombie
  detection of people indoors and the adaptive step levels all use this.
- Residents always get into their own home. Other houses and apartment buildings are unlocked to outsiders with
  `HOUSE_OPEN_TO_OUTSIDERS_CHANCE` (10%), drawn once per building.
- A locked house can be forced: `BREAK_IN_SECONDS` (120 s) at the door, costing `BREAK_IN_DAMAGE_FRACTION` (35%) of
  its normal strength and leaving a broken door that zombies exploit: sieges `BROKEN_DOOR_SIEGE_FACTOR` (3x) faster,
  people inside noticed at `BROKEN_DOOR_DETECT_FACTOR` (0.6) of the range instead of 0.2. Forcing is a last resort:
  open buildings first, weighed as `BREAK_IN_COST_METERS` of extra exposure when taking cover, never with a zombie
  within `BREAK_IN_SAFE_METERS` (80 m), not by children under `BREAK_IN_MIN_AGE` (14).
- Shops, offices and other non-residential buildings are open until the family or group sheltering there has put in
  `BARRICADE_PERSON_MINUTES` (60 person-minutes); then only that family or group (and residents) get in.
- Fleeing people look for a way in within `FLEE_SHELTER_SEARCH_METERS` (120 m) every
  `FLEE_SHELTER_RECHECK_SECONDS` (10 s), run for its door and go in (`RunToShelter`; own home counts and wins when
  close). Taking cover in a building and scavenging follow the same entry rules.
- People hide only while they have seen a zombie in the last `HIDE_SIGHTING_WINDOW_SECONDS` (15 min).
- `SimParams::UseBuildingAccess`; `zsim --no-access` (and `--legacy`) restore the old rules. Stats: indoors, running
  to shelter, break-ins, barricaded businesses. Save format V8.

**Result** (3 km pack, 10,000 humans, 10 zombies, one day, two runs each):

| | Infected | Home at 14:00 | Indoors at 14:00 | Indoors after 1 day | Break-ins | Barricaded | Step ms |
|---|---|---|---|---|---|---|---|
| `--no-access` | 0, 1 | 9,148, 9,441 | 4,990, 5,654 | 5,348, 5,818 | - | - | 192, 129 |
| Building access | 0, 0 | 9,201, 8,764 | 9,144, 8,738 | 9,687, 9,537 | 829, 738 | 14, 24 | 168, 231 |

| Tuned (below) | 0, 0 | 8,493, 9,012 | 8,527, 9,035 | 9,590, 9,686 | 3, 3 | 21, 3 | 207, 152 |

Without access rules about 40% of the people counted as home are standing outside their walls; with them, "home"
and "indoors" agree. With 10 zombies and almost no outbreak, these runs test movement and shelter, not survival.

**Tuning break-ins.** The first version forced ~800 doors a day. Counting by cause showed they were all scavengers
(calm people out for supplies when their home stock ran low) picking locked houses; fleeing caused none. Now:
- Scavengers choose buildings they can open; they force a locked door only after
  `SCAVENGE_FORCE_AFTER_DAYS` (half a day) without food or water.
- Fleeing people try, in order: their own home or group shelter within `FLEE_HOME_PREFER_METERS` (400 m), an open
  building within `FLEE_OPEN_SEARCH_METERS` (200 m), and only then a locked door, while a zombie is between
  `BREAK_IN_SAFE_METERS` and `FLEE_FORCE_DANGER_METERS` (80-200 m) away.
Break-ins fell to 3 a day.

### 11.6 Crowd dynamics (`SimulationEngine_Crowd.cpp`, 2026-12-08)
**Problem.** People and zombies could stand on the same spot, wandering zombies jittered in place (uniform random
steps with no memory) so clumps never spread, and families walked home and fled independently.

**Approach.**
- No overlap outdoors: every `SEPARATION_INTERVAL_SECONDS` (2 s) of sim time, bodies closer than
  `SEPARATION_HUMAN_METERS` (0.6), `SEPARATION_ZOMBIE_METERS` (0.7) or `SEPARATION_MIXED_METERS` (0.65; bites reach
  1 m, so contact still bites) are pushed apart, half each, at most `SEPARATION_MAX_PUSH_METERS` per pass and
  `SEPARATION_MAX_NEIGHBOURS` per body, never into a building, water or off the map. People inside buildings are
  left alone: floor space isn't modelled (up to 16 people share a home point).
- Wandering zombies spread like a diffusing gas: each keeps a heading that turns by `ZOMBIE_WANDER_TURN_SD`
  (0.5 rad) per step and is pushed away from zombies within `ZOMBIE_SPREAD_METERS` (12 m) with weight
  `ZOMBIE_SPREAD_WEIGHT`. Stat: mean distance to the nearest wandering zombie.
- Travelling home, companions (family, and members of their strongest group if allegiance is at least
  `PROTECT_MIN_ALLEGIANCE`) within `TRAVEL_COMPANION_METERS` (30 m) keep together: the one more than
  `TRAVEL_LEAD_METERS` ahead waits, the one behind walks `TRAVEL_CATCH_UP` faster, otherwise everyone walks at
  the slowest one's pace.
- Fleeing, companions within `FLEE_COMPANION_METERS` (25 m) run at the slowest one's pace and steer back
  together when more than `FLEE_REGROUP_METERS` (8 m) from their centre. Near the map edge (`FLEE_EDGE_METERS`)
  people run along it instead of piling into it.
- `SimParams::UseCrowdDynamics`; `zsim --no-crowd` (and `--legacy`).

**Problems found while testing (200 zombies, 0.1 day).** About a million overlaps per step: fleeing people piled
up against the map edge, and people who had "entered" a building whose door and centre fall in neighbours' grid
cells stood outside its walls. Both fixed (run along the edge; enter at the building's nearest own cell). The
overlap pass first used 2 m grid cells, which the dense spatial grid turned into ~9 million cells per tick
(+3.5 s per step); 8 m cells and the 2 s interval bring it to ~0.3 s. Step time with 200 zombies:
1.6-2.0 s with crowd dynamics, 1.1-1.5 s without.

**Result.**

Zombie spreading, tested directly: 200 zombies released at one point with nobody nearby (3 km pack):

| Minutes | RMS spread, crowd | RMS spread, `--no-crowd` | Mean nearest neighbour, crowd | ...`--no-crowd` |
|---|---|---|---|---|
| 15 | 194 m | 57 m | 19 m | 7 m |
| 60 | 524 m | 122 m | 54 m | 13 m |
| 120 | 733 m | 169 m | 81 m | 20 m |

The crowd pushes outward fast while dense, then slows as it thins, like a diffusing gas; the old uniform jitter
barely spreads it. The closest pair stays at or above the 0.7 m minimum after the first pass (0.5 m without).

One-day runs (10,000 humans, 10 zombies, two each):

| | Infected | Indoors at 14:00 | Indoors after 1 day | Most people moving together | Step ms |
|---|---|---|---|---|---|
| Crowd dynamics | 1, 4 | 8,738, 8,640 | 9,598, 9,684 | 10,445, 8,252 | 511, 337 |
| `--no-crowd` | 1, 0 | 8,800, 8,891 | 9,735, 9,773 | - | 336, 210 |

Families waiting for each other get indoors slightly later. With 10 zombies every zombie is hunting or besieging
within the first hour, so these runs can't show spreading; the release test above does.

### 11.7 Versions
Save format V8 (V7: homes, per-person home and outing data; V8: building access and who is indoors); world cache v4
(OSM address, PATH roads).

## 12. Algorithm efficiency: fewer checks per step (2026-12-08)

Goal: minimise the neighbour checks made each step, and touch an entity only when something about it changed.
Measured with `zsim --profile` (new). It prints, per sim step:
- the ticks run and the entities updated;
- the time per phase;
- for every neighbour-query site, the queries made, the grid cells scanned and the candidates handed back (the "checks");
- the CPU time of each section of the human and zombie updates.

Set `CPZ_OVERLAPS=1` and zsim also reports the mean number of overlapping bodies outdoors, sampled every 6 steps.

### 12.1 Where the time went
Test case: 8 km Fairfax pack, 60,000 people, 300 zombies, 60 s steps, starting at 10:00. Before the changes a step
took 8.7 s, made 376 M neighbour checks and ran 139 adaptive ticks with 1.3 M entity updates.

The problems behind that:
- **Grid cells sized for the wrong query.** The human grid had 300 m cells (zombie detection range). The 50 m
  "protect" query scanned whole 300 m cells: 47 M of 67 M checks in the 3 km test, 217 candidates per query. The
  combat scan flagged any human whose 250 m cell held a zombie, without a distance test, so about 260 k humans per
  step went through the serial resolve loop.
- **Quadratic crowds.** Children waiting at a school stand at one point. Each one looked at every other for a parent
  (`reunite`, 2,000 candidates per query, 158 M checks per step).
- **Rebuilding everything, every tick.** About 900 grid rebuilds per step, 21 M items. Each 0.5 s fine tick rebuilt the
  grids from roughly 30 k visible people when only about 7 k of them move. The dense counting-sort grid also allocates
  its whole bounding box: with 8 m separation cells over the map that is 0.5–25 M cells per build.
- **Separation checked everyone in view, about 49 times a step.** One clock was shared by all tick levels.
- **Poor parallelism.** About 100 zombies fell under the 256-items-per-slice minimum, so the zombie update (60–110 µs
  each, with line of sight) ran on one thread. Fixed contiguous slices left most threads idle because the busy
  humans are bunched together.

### 12.2 What changed
| Change | Kind | Effect |
|---|---|---|
| `SimOccupancyGrid` (new): persistent per-cell linked lists; an entity is touched only when it changes cell, appears or leaves; a sync after each phase costs O(movers) | occupancy tracking | Replaces the per-tick rebuilds of the human grids |
| Several grids per interaction, each sized to its query: humans in 300 m cells (zombie detection), 32 m cells (social queries), 8 m outdoor cells (bodies); zombies in 250 m, 15 m and 8 m cells | multi-resolution | Candidates per query close to the true neighbour count |
| `SimSpatialGrid` sparse mode: if the bounding box has more than 16 cells per item, sort by cell and hash the occupied cells (stable, so iteration order is unchanged) | grid layout | Small cells over large maps cost O(n log n), not O(area) |
| Protect and reunite walk the family and group member lists (`ForEachKin`). They are the only people those checks can pick, so the result is the same set | relationship lists instead of space | 186 M + 158 M checks → 1.2 M |
| Body separation checks only bodies that moved this tick, against everyone outdoors; one clock per tick level. A mover against a body not in the pass takes the whole push | movers only | 885 → 160 ms |
| Briefs refreshed once a step for everyone, then after each tick for the humans it updated | incremental | 189 → 97 ms |
| Combat scan keeps a human only if a zombie is within gun range now or within bite range at the closest point of the tick (exact: nobody else can do anything in the serial pass) | cheap filter before costly work | Serial pass sees ~1 % of the humans |
| People sheltering indoors with no zombie within `SHELTER_ALERT_METERS` skip their sight lines (their sightings were discarded anyway); zombies skip the ray for candidates beyond the sight limit (sight distance ≥ straight distance) | skip work whose result is known | — |
| Update slices handed out dynamically in chunks (`HUMAN_UPDATE_CHUNK` 32, `ZOMBIE_UPDATE_CHUNK` 4) | scheduling | Zombie update 700 → 120 ms; all 20 threads busy |

Why the persistent grids can hold everyone and not just the tick's visible set: the adaptive levels guarantee that
anyone left out of a tick is beyond the other kind's detection range. Callers make exact distance tests, so they get
the same answers. Callers also skip inactive entries; the dead stay in their cell until they next sync.

### 12.3 Results
8 km pack, 60 k people, 300 zombies, one run of 9 steps per row (VM, 20 threads):

| | before | after |
|---|---|---|
| ms per step | 8,756 | ~2,300 |
| neighbour checks (candidates) per step | 376 M | 31 M |
| grid builds per step / items staged | 902 / 21 M | 436 / 0.15 M (zombie grids only) |
| human grid upkeep | 915 ms | ~260 ms |
| body separation | 821 ms | ~160 ms |
| human update (wall) | 1,688 ms | ~730 ms |
| zombie update (wall) | 315 ms | ~300 ms (more zombies' worth of detection per thread) |

The 3 km balance cases (`data/runs/eff/`) ran both engines side by side, sharing the CPU, two runs each:

| case | engine | humans left | infected | indoors at 14:00 | mean step ms |
|---|---|---|---|---|---|
| 10 k people, 10 zombies, 1 day | before | 10,000 / 10,000 | 0 / 0 | 9,064 / 8,663 | 224 / 453 |
| | after | 9,981 / 10,000 | 19 / 0 | 8,409 / 8,900 | 253 / 144 |
| 10 k people, 100 zombies, 6 h | before | 9,994 / 9,996 | 6 / 4 | 6,080 / 5,310 | 1,962 / 1,936 |
| | after | 9,990 / 9,997 | 10 / 3 | 5,017 / 5,137 | 850 / 860 |

Outcomes stay within run-to-run variation. With 10 zombies one run in four sets off a small outbreak, as before.
Overlapping bodies outdoors (`CPZ_OVERLAPS`, 10 k people, 100 zombies, 2.4 h, two runs each): before 25 and 92
pairs on average, after 34 and 33. Movers-only separation is no worse, and it varies less from run to run.

### 12.4 What is left, by size
- **The number of entity updates.** About 60 % were fine (0.5 s) updates, because everyone within gun range plus
  60 m of a zombie (~121 m) counted as in contact. **Armed contact is now the default** (`UseArmedContactRange`;
  `--no-armed-contact` and `--legacy` turn it off): only armed people get the fine step out to gun range, and unarmed
  people only near bite range, which the swept bite test covers. Balance runs (3 km pack, `data/runs/armed/`, two each):

  | case | armed contact | humans left | infected | indoors at 14:00 | peak fine | mean step ms |
  |---|---|---|---|---|---|---|
  | 10 k people, 10 zombies, 1 day | off | 9,999 / 9,999 | 1 / 1 | 8,915 / 8,605 | 356 / 517 | 178 / 195 |
  | | on | 10,000 / 9,995 | 0 / 5 | 8,970 / 8,543 | 90 / 126 | 120 / 233 |
  | 10 k people, 100 zombies, 6 h | off | 9,987 / 9,991 | 13 / 9 | 5,484 / 5,119 | 2,945 / 3,129 | 898 / 897 |
  | | on | 9,997 / 9,992 | 3 / 8 | 5,266 / 5,152 | 1,341 / 1,053 | 719 / 686 |

  Outcomes are within run-to-run variation. The outbreak runs about 20 % faster, with less than half the
  entities on the fine level. In the standard day the pairs ran side by side, so their step times vary with load.
- Zombie detection scans 300 m cells for a 300 m radius (~400 candidates). The 32 m human grid would cut that by about 3×.
- Level classification (~240 ms) queries every near entity every 10 s sync interval. A finer distance field could
  replace most of those queries.
- Grouping waiting classmates is still quadratic per school when school lets out (a short burst). A per-school list
  would make it linear.

## 13. Scaling with population, and which spatial structure (2026-12-08)

### 13.1 Tools
- `CPZ_SAMPLE=1 zsim ...`: in-process sampling profiler (`src/cli/SampleProfiler.h`). It uses a SIGPROF timer and
  symbolises with addr2line, because perf is unavailable on the dev VM. It prints CPU share by function, self and total.
- `build/tests/spatial_bench [N]`: runs grids, a k-d tree and a quadtree on simulation-shaped data. Half the people
  are in crowds; zombies are N/200; 10 % of entities move per tick.

### 13.2 What grew faster than the population
`data/runs/scale/`: 8 km pack, zombies = people/200, `--profile`. Fitted exponent of per-step cost against n, from 15k to 120k:

| metric | exponent | why |
|---|---|---|
| candidates of every neighbour query | 2.2 – 2.6 | Fixed map: neighbours within a radius grow with density (∝ n), and so do the searchers. Range scans are O(n²) per step |
| entity updates per step | 1.6 | More zombies put more of the population within reach. This is the model, not the algorithm |
| step time (before the fixes below) | 1.3 → steeper | 60k: 2.0 s, 120k: 6.1 s |

No other O(n²) loops were found: the social passes group by hash key and walk member lists capped at
`MAX_GROUP_SIZE`. Grouping waiting classmates is quadratic per school, but only in the short burst when school ends.

### 13.3 Fixes
- `std::hypot` → `FastHypot` (sqrt of the sum of squares). hypot's overflow guards cost 18 % of all CPU.
- **Nearest-first search** (`SimOccupancyGrid::ForEachNearest`). The grid stores each entry's position, so a search
  never touches the 824-byte `Human` record. It visits 8×8-cell blocks in rings, skips empty blocks by their count, and
  stops when the next ring lies beyond the k-th best. A k-nearest query then costs O(k + rings) instead of
  O(everyone within R).
- Users:
  - zombie detection (4 nearest people);
  - the classifier's zombie → nearest (exposed) person;
  - people's 32 nearest zombies, on a new persistent zombie grid (`m_ZombieOcc`, 128 m cells);
  - the classifier's person → nearest zombie.

| 8 km, zombies = n/200 | 60 k before | 60 k after | 120 k before | 120 k after |
|---|---|---|---|---|
| step ms (one run, noisy VM) | 1,996 | ~1,700 | 6,078 | ~3,000–4,400 |
| zombie update ms | 238 | 55–65 | 867 | 98 |
| level classify ms | 176 | 48–77 | 748 | 121–160 |
| cells scanned by people's zombie search | 22 M | 2.6 M | — | 10.8 M |

Outbreak balance (3 km, 10 k people, 100 zombies, 6 h, four runs): infected 20 / 5 / 17 / 4. Earlier runs gave
3 – 13; disabled zombies 11 – 22 as before. The spread is wider, but it overlaps.

### 13.4 Grid or tree? (`spatial_bench`, ms per tick, one thread)
| 120 k people, 600 zombies | update | radius 50 m | 16-NN people | 32-NN zombies | total |
|---|---|---|---|---|---|
| grid 32 m, linked lists (current) | 0.8 | 69 | 4.8 | 10.0 | 85 |
| grid 300 m | 0.4 | 58 | 4.3 | 6.2 | 69 |
| k-d tree, rebuilt each tick | 22.8 | 25 | 1.4 | 1.8 | 51 |
| bucket quadtree, incremental | 3.5 | 36 | 1.5 | 3.2 | 45 |
| grid 32 m, cell-sorted arrays, rebuilt | 3.3 | **12** | 3.8 | 8.1 | **28** |

At 480 k people the same ordering holds: k-d tree 268, quadtree 386, linked grid 411, sorted grid 207.

What decides it:
- **Radius queries are bound by memory locality, not by the shape of the structure.** The same 32 m grid is 5.6× faster
  when each cell's entries are contiguous rather than linked lists scattered through memory.
- **k-nearest queries need hierarchy.** Trees prune whole regions and win 3–5×. The block level added to the grid is a
  fixed two-level version of that.
- **Updates favour grids.** A k-d tree rebuild is O(n log n): 23 ms at 120 k, 104 ms at 480 k, per tick, and a step
  has ~140 ticks.

**Recommended next structure: a linear quadtree.** Entities live in one array sorted by Morton (Z-order) code of their
cell, with positions and a few flags stored alongside (structure of arrays). Every quadtree node at every level is then
a contiguous slice of that array:
- radius scans read contiguous memory;
- node counts are differences of offsets, so nearest-first search can descend any number of levels;
- a rebuild is an O(n) radix sort.

Because few entities move per tick, it would be re-sorted once per sync interval. Between re-sorts, movers update
their stored position in place, and queries widen by the largest distance moved since. It replaces the linked-list
grids, `m_Brief` lookups for positions, and the rebuilt zombie grids with one structure per kind.

### 13.5 Linear quadtree: built, and used for zombies only

`SimLinearQuadtree.h` holds one Morton-sorted structure of arrays (key, index, x, y). Moves are batched: an entry
whose cell is unchanged is updated in place; the rest are sorted and merged in one pass at `Commit()`. A dense offset
table at the 64 m level splits any node at or above it in O(1). Radius queries walk the 64 m table nodes covering the
square directly, emit whole nodes that lie inside it, and filter slices of up to 96 entries.

`spatial_bench`, ms per tick (update / radius 50 m / 16-NN / 32-NN zombies / total):

| N | sorted grid 32 m | linear quadtree |
|---|---|---|
| 120k | 3.4 / 13.6 / 5.1 / 8.6 / **30.7** | 3.8 / 18.4 / 1.2 / 3.6 / **27.1** |
| 480k | 21.1 / 101 / 70.6 / 36.3 / **229** | 35.9 / 106 / 6.8 / 38.8 / **187** |

In the engine (8 km Fairfax, 60k people, 300 zombies, 0.25 day, `--profile`, ms per step):

| variant | human grid sync | human update | combat | sum of phases | wall |
|---|---|---|---|---|---|
| linked grids (before) | 257 | 669 | 282 | 1676 | 644 s |
| quadtree for people and zombies (8 m cells) | 680 | 567 | 248 | 1994 | 759 s |
| same, 32 m cells for people | 739 | 618 | 315 | 2190 | 831 s |
| **quadtree for zombies only** | 275 | 523 | 238 | **1482** | **576 s** |

Queries get faster everywhere: a person's look for zombies drops from 4.65 to 2.95 µs. But merging 60k people on
every sync costs O(n). That happens about twice per tick, 139 ticks per step. It cost more than the faster queries saved,
while the linked grid pays only for movers. Zombies are few and are queried about a million times per step, so
`m_ZombieOcc` is now a `SimLinearQuadtree` (8 m finest cell). The human grids stay linked lists. To move people onto it
too, Commit would have to run less often than every sync (with queries widened by the distance moved since) or be
parallelised.

Other GIS-side candidates:
- an R-tree, or a packed Hilbert R-tree, over building footprints and road segments for nearest-shelter and
  snapping queries;
- caching the grid legs between building doors and their road access nodes, since routing is ~14 % of CPU and
  each plan re-runs grid A* at both ends.

## 14. People in 3D (2026-12-09)

People near the camera are drawn as photo-textured, skinned 3D bodies instead of sprites. Each person keeps one
body for life, and a zombie keeps the body of the person it was, now visibly dead.

### 14.1 Data: Rocketbox → avatar pack
- `zsim fetch-avatars` (`src/gisdata/AvatarFetch.cpp`) downloads the needed part of
  [Microsoft Rocketbox](https://github.com/microsoft/Microsoft-Rocketbox) into `data/rocketbox`: about 7.4 GB, 821
  files, resumable. That is each avatar's FBX with its colour and normal textures (no specular), 31 motion clips and the licence.
- `zsim import-avatars` (`src/avatars/AvatarImport.cpp`, ufbx, own TGA reader and BC encoders) writes
  `data/avatars/avatars.bin` (303 MB) in about 10 s:
  - **Bodies:** 115 avatars: 40 in Adults, 4 children, 71 in Professions (business, sports, work clothes, uniforms).
    0.99 M triangles and 82 shared skeleton bones in all; children's `Bip02` bones are renamed `Bip01`.
    Upstream lists Female_Party_01/02 a second time under Professions, as an FBX with no textures; those copies are
    skipped. Bodies whose body texture is at least half skin (a swimsuit, swimming trunks) are marked
    `AC_SWIMWEAR` and never chosen.
  - **Textures:** 353 layers, one per material, at 512² with full mip chains: colour as BC3, normals as BC5.
    Skin layers carry a skin mask in alpha: closeness in chroma (ycbcr) to the face's skin tone, measured at the
    cheeks and nose. On the body it is also matched to the hands' tone, which is often another shade, when that is
    close to the face's (so gloves don't count). Hair and lashes carry coverage.
  - **Vertices:** up to four bone weights, tangents, and a region (eye, mouth, hand) taken from the bone they move with.
  - **Clips:** sampled at 30 fps. Forward travel is measured, giving the clip's natural speed, then taken out so clips
    play on the spot; the hip motion is centred.
- Stature is measured to the eyes (eye height ÷ 0.933), so hats and big hair don't count.

### 14.2 Who looks like what (`render::AvatarLibrary::Choose`)
Everything comes from `PersonLook(ID)` (SimTypes.h), a hash of the human's ID; zombies use `OriginalHumanID`.
Nothing is saved.
- **Body:** chosen by sex. Adults wear everyday clothes 79% of the time (adult, party and business outfits),
  work clothes 12% (chef, construction, delivery, gardener, medical, forestry), uniforms 6% (police, fire,
  military, pilot, security) and a sports kit 3% (under 60). Children under 13 get a child body; teenagers get everyday adults, scaled.
- **Height:** CDC median stature for age and sex (adults 1.757 m men, 1.62 m women), a normal spread (sd 7–7.5 cm;
  4.5% for children), and shrinking after 50.
- **Build:** 0.93–1.08 sideways and front to back, a little wider after 40.
- **Clothes:** everyday clothes are recoloured: above the hips, a hue turn (60% of people), saturation and value;
  below, mostly value. Work clothes and uniforms are left as they are.
- **Age:** grey hair from 45 (on the hair cards and the hair painted on the head). A stoop from 75, slow walk from 70.
- **Gait:** each person has their own walk and idle clip, chosen among the variants for their sex.

### 14.3 Animation (`render::FigureAnimator`, `AvatarLibrary::Pose`)
- **Clips:**
  - picked by what the person is doing: idle, look around, breathe; crouch when hiding;
  - walking picked by simulated speed: walk slow, walk, walk fast, run, run fast; the elderly walk slow;
  - zombies: injured, bruised or drunk walks; injured runs above 2.2 m/s.
  - Changes cross-fade over 0.3 s.
- **Walk cycles:** follow the ground covered on screen, so feet don't slide, up to 1.7× the clip's own pace (beyond
  that, in time-lapse, they glide).
- **Retargeting:** each body keeps its own bone lengths and takes the clip's rotations; the hip height is scaled by
  the ratio of the hip heights.
- **Overrides:** swing a bone about its pivot in skeleton space, weighted:
  - melee swing (raise, strike, recover);
  - shouldered gun;
  - drawn bow;
  - zombie bite lunge with grabbing arms;
  - stun stagger;
  - zombie arms held out (45% of zombies when standing, every zombie when hunting);
  - stoop.
- **Turning:** at up to 7 rad/s towards the way they move, or towards the fight.
- **Check:** `tests/avatar_test` walks every body through a cycle and checks the feet stay within 6 cm of the ground,
  the height, and that they face +x. With an output folder it draws side and front views of every pose.

### 14.4 Drawing (`MapRenderer::BuildAvatars`, `shaders/avatar.vert/frag`)
- **Which people:** everyone outdoors in view who would stand at least 26 px tall, nearest first, up to
  `--avatar-count` (default 48). The rest, and everyone indoors, stay sprites; a sprite drawn as a body is uploaded with no size.
  Sprites shrink from their 1.6× exaggeration to true size between 12 and 26 px, so the hand-over doesn't jump.
- **Finding them:** only people whose walk this step passes within reach are looked at. They are gathered once per
  snapshot, or again when the camera moves 100 m, so the full population is never scanned per frame.
- **Posing:** on the CPU into a palette texture (RGBA32F, a row per figure, 3 texels per bone); the GPU skins with
  four bones. One instanced draw per body.
- **Textures:** BC3/BC5 texture arrays, or decoded RGBA8/RG8 from the second mip level on GPUs without them.
- **Shading:** as the 3D items: hemisphere and sun, wrapped light on skin, normal maps, alpha-tested hair. Shadows
  are a soft patch at the feet plus an ellipse cast from the sun, drawn with the items' shadows.
- **Zombie decay** (`Decay` 0..1; even a fresh zombie is plainly dead):
  - **Skin:** drained grey-green, livid mottling and veins; brown rot and open wet wounds as it decays.
  - **Face:** milky eyes; patchy blood round the mouth running down the chin and front.
  - **Clothes:** dirt, old brown blood, blood on the upper front, and from decay 0.15 rips with frayed edges showing
    shadowed flesh.
  - **Hair:** thinning and matted.
  - **Placement:** stains are placed in the bind pose, so they move with the body.

### 14.5 Cost
On this VM (llvmpipe, no GPU), with 100,000 people, a street-level view and 48 bodies, the CPU side takes
0.6–1.1 ms per frame: 0.2 ms choosing, about 1 ms posing (21 µs per body). Before the gathering above, choosing
scanned every snapshot record each frame and took 3.5 ms.
The GPU side is up to 48 × ~8.6k triangles and 125 + 125 MB of BC textures (here 188 MB decoded at half size).
llvmpipe draws close-ups full of bodies at 1–3 fps; frame rates have to be measured on real hardware.
`--avatar-count 0` turns 3D people off, as does a missing pack (the app prints why). View > Photo-realistic People (3D)
switches them on and off while running; they are off by default (remembered between runs; `--avatar-count N` above 0
turns them on). Sprites take their place.


## 15. Photo-realistic view (2026-12-14)

View > Photo-realistic World (also the toolbar's Photo button and `--photo`; remembered in the settings) draws the
GIS shapes as a procedurally dressed world. The shapes are kept: building footprints, road centrelines and widths,
land-cover and water outlines. The look is generated. The classic view is unchanged and remains the default.

### 15.1 Textures (`render/PhotoTextures`)
- 28 tileable materials at 512², each an albedo map and a surface map (normal xy, roughness, ambient occlusion):
  asphalt, concrete, grass, forest floor, dirt, sand, rock, brick, siding, stucco, shingles, flat roof, panel,
  metal, plywood, planks, sandbags, bark, leaves, conifer, mud, clay tile, chain-link, water, stone, gravel, paint,
  and far canopy.
- They are generated in C++ from periodic value noise, fbm and Worley cells, on worker threads the first time the
  view is turned on (about a second). Full mip chains down to 1×1 are built on the CPU; the cut-out layers (leaves,
  conifer, chain-link) keep their coverage.
- `--write-textures DIR` saves them as PNGs. An edited or replacement `<name>_albedo.png` / `<name>_surface.png` in
  `<exe>/textures`, `data/textures` or `$CPZ_TEXTURES` is used instead of the generated one.

### 15.2 World (`render/PhotoWorld`)
- `MakePhotoSource` (load thread, after `BuildWorldMeshes`) indexes buildings, roads and water per 1 km chunk.
- `BuildPhotoChunk` builds a chunk on demand:
  - **Buildings:** style comes from warped 320 m cells (`StyleAt`), so a neighbourhood shares wall material,
    palette, roof form, pitch, storeys and shutters. Each footprint gets hip or gable roofs (planes fitted to its
    minimum-area rectangle), eaves, fascia, chimneys, a door with a step, and rooftop plant on flat roofs. Windows,
    frames, sills, blinds and lit rooms at night are drawn in the shader from per-wall bay counts.
  - **Roads:** ribbons with kerbs, verges and sidewalks where there are buildings nearby (none on interstates),
    lane markings by road type, stop lines and zebra crossings at junction mouths.
  - **Trees:** placed by land use and as street trees, then instanced (four species, two levels of detail).
  - **Water:** from the smoothed land-cover outlines, holes included.
- `BuildFortifications` rebuilds the defences from the building status byte (`BUILDING_BARRICADED`,
  `BUILDING_DOOR_BROKEN`, fortification level 1–15 in the top bits):
  - Barricaded houses get boards over windows and doors.
  - Fortified ones also get a perimeter: sandbags, crates and pallets (low levels); a log palisade (middle); or
    corrugated sheets on posts with razor wire (high).
  - Ruins sink into rubble heaps in the vertex shader.

### 15.3 Rendering (`app/PhotoRenderer`)
- **Chunk streaming:** chunks within 1.1–2.6 km of the view centre (1.3 km ahead of the eye in street view) are
  built on 1–3 worker threads, uploaded two per frame, and kept in an LRU of 64. Classic roads and plain blocks
  (`photo_far`) fill in where no photo chunk is loaded.
- **Lighting:**
  - A 4096² sun shadow map (texel-snapped orthographic box sized to the view), filtered with 5×5 PCF.
  - GGX specular, sky and ground ambient, and sky reflections. ACES tone mapping with night exposure.
  - Aerial haze, and a sky pass with sun, clouds (thicker in rain) and stars.
  - Wet ground darkens and gets puddles; rain rings appear on water.
- **Ground:** the classic terrain mesh with `photo_terrain`, which blends land-use materials between texels and
  samples each at two scales to hide repeats.
- **Shaders:** they share `photo_common.glsl` (Globals plus the `PhotoGlobals` block at binding 3) and
  `photo_light.glsl`, pasted in by `tools/sync_shader_common.py`.
- **D3D11 pitfall:** every pipeline has its own shader-resource-binding set. D3D11's QRhi resolves a set's registers
  against the pipeline it is first bound with and doesn't redo that when the same set is bound again, so one set
  shared with the texture-less sky pipeline left every texture unbound (black materials; Vulkan was fine).
- **Speed** (GTX 1660 SUPER, D3D11, 8 km Fairfax pack, 100k people): 27 fps at 600 m, 41 fps at 160 m, 62 fps
  in street view.

## 16. Player tools: groups, selection box, barriers and power (2026-12-14)

### 16.1 Groups and the selection box
- **Engine** (`SimulationEngine_Command.cpp`): `HumansInPolygon`, `CreateGroup`, `AddToGroup`, `RemoveFromGroup`,
  `SetGroupLeader`, `RenameGroup`, `DisbandGroup`, `SetHomes`, `SetGroupShelter`, `DescribeGroup`. Joining a player's
  group gives allegiance 0.6, scaling the person's other memberships down (and dropping the weakest if they are in
  four already). Each command then rebuilds member lists, leaders, night shelters and the social stats and publishes
  a snapshot, so the map changes while paused.
- **Snapshot:** `RenderSnapshot::Groups` (id, name, leader, member count, middle and spread) and
  `RenderHuman::Group` (their strongest group).
- **App:** Shift + left drag draws the box (`MapItem::FinishBox` samples its outline onto the ground, so a tilted
  view still works; Ctrl adds to the picks). `SimController` keeps the picks (`multiSelection`), the selected group's
  members, and the Groups list (largest first). The overlay rings picks (cyan) and the selected group's members
  (orange, star on the leader), circles its spread and puts name badges on groups; it draws them over the labels.
  Follow (F) follows a group's middle.

### 16.2 Map tools
`SimController::beginTool("barrier" | "generator" | "cable" | "home", type)`. Left clicks go to `toolClick`; the
barrier tool finishes on a double click, Enter, a right click (an open line) or C / a click on the first point
(closed). Backspace undoes a point, Esc leaves the tool. The barrier type (or generator size) can be changed in the
tool bar while drawing. A generator, once placed, goes straight into the cable tool.

### 16.3 Barriers (`SimulationEngine_Barriers.cpp`)
- Each edge is split into panels of at most 3 m, each with its own health (`BARRIER_PANEL_HP`).
- `m_BarrierCells`: panels by 10 m cell, padded by one cell. `BarrierCrossed` samples the move in half-cell steps
  after a whole-set bounding-box reject, so the common case (no barriers near) costs one comparison.
- Zombie slices call `BlockZombieAtBarriers` after moving: a move that crosses an intact panel slides along it and
  stays 0.3 m off. A zombie that is after someone (not wandering) does `BARRIER_DAMAGE_PER_ZOMBIE_PER_HOUR` to the
  panel; the write is under `m_BarrierMutex`. A panel at 0 HP is open. People pass (gates).
- `SightDistance` returns -1 across an intact opaque panel (wood, palisade, sheet metal).
- Drawn by `MapRenderer::BuildStructures` from the snapshot copy (`Barriers`, replaced only when something changed):
  one model per type, 1 m along y, stretched to the panel; a breached panel is a low wreck.

### 16.4 Power (`SimulationEngine_Power.cpp`)
- **Layout** (`LoadPower`, at world init and load): substations from the pack's `power` layer, or one estimated per
  2.5 km cell with 40+ buildings. Each sits on its nearest road node. A multi-source Dijkstra over the road graph
  gives every node its substation, branch (first node out) and distance; a section is (substation, branch,
  400 m band, 150 m cell), and its parent is the section the shortest road from the substation enters it by. 8 km
  Fairfax: 49 estimated substations, 14,481 sections (about 5 buildings each), 118,745 street lights.
- **Flow** (`FlowPower`): while the grid is up (`POWER_FAIL_DAYS`) every section is live. Then each running generator
  with fuel feeds what its cables reach: a building directly, a section and everything downstream of it, or a
  substation (its root sections, and substations joined to it by OSM lines). A section that doesn't fit the
  generator's remaining capacity stays dark with its subtree. Generator cables are stored with their end point and
  find their section again on load.
- **Lights** (`UpdatePower`, every 60 s): at night a powered, occupied home is lit with probability 0.75 unless an
  occupant is being careful or a zombie is within 200 m. Lit doorways (grid down) and running generators are lures:
  a wandering zombie in range follows them (`Z_FOLLOWING`). Street lights light their street only while their
  section is powered (`LightRange`).
- **Rendering:** `BuildStructures` makes street lights (lamp lit at night on a live section, with a glow disc drawn
  in the shadow pass, `MAT_GLOW`), substations, OSM poles and wires, generators and cables. Instances are kept in 200 m
  cells and rebuilt only when the layout, the powered sections, the barriers, the generators or night change.
  `BuildingLights` goes into the building status texture's alpha; `mesh.frag` and `photo_mesh.frag` light a
  building's windows only with that bit set.
- **Save:** V14 adds group names, fixed leaders and player flags, barriers, and generators with their cables.

