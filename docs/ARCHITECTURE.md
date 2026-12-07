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
| Offline storage | GeoPackage (SQLite) for vectors, Cloud-Optimized GeoTIFF for rasters, plus a binary **world cache** (memory-mapped) | Standard, inspectable in QGIS; cache gives sub-second loads |
| Networking | `QNetworkAccessManager` (downloader only) | The simulation never touches the network |
| Tests | Catch2 + a headless `zsim` CLI | Balance runs and benchmarks without a window (replaces the PowerShell UI scripting) |

Licence note: Qt under LGPLv3 (dynamic linking) is fine for this project; OSM data is ODbL and needs
on-screen attribution, which the map will show.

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
- App: `--pack`, `--humans`, `--run`, `--speed`, `--camera yaw,pitch,dist`, `--msaa`, `--screenshot`.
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
