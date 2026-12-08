# Open issues and possible improvements

Collected from the work log in `docs/ARCHITECTURE.md` (§10–§11) and from testing. Status as of 2026-12-07.

## Not yet verified
- **Windows and macOS builds** have never been compiled. The first check is the GitHub Actions build started by
  the push of `main`; MSVC (`/permissive-`) and the Metal backend may need fixes.
- **Real-GPU frame rate** (M3 target: 60 fps) has never been measured. The dev VM renders on llvmpipe (CPU) at
  4–15 fps with 0.1–0.65 M triangles drawn.
- **20 km regions** (Fairfax, Las Vegas, Hollywood, Newport News, Manhattan) are built and load (see
  `docs/WORKLOG-regions-visuals.md`), but runs were only tested up to 50k people; census populations (0.5–11 M)
  don't fit in memory. The app peaked at 9.9 GB RAM with Manhattan on llvmpipe: free the CPU mesh copies after
  upload, and build building meshes per chunk on demand for the largest regions.
- Fairfax 20 km DEM has a -62 m minimum (probably a bad 3DEP pixel over water); not investigated.
- Apartment capacity uses 90 m² per household everywhere; New York's homes are smaller (515k Manhattan housing
  units still unplaced). Could be tuned per region from census household counts.

## Milestone M6 (not started)
- Region manager in the app (create / update packs without `zsim fetch`).
- Map labels (street names, places) and density heat maps for the zoomed-out view.
- Packaging: Windows installer, macOS `.app`, Linux AppImage.

## Simulation
- **Line-of-sight cost.** Day-mean step 275–387 ms vs 266–315 ms without cover (10k people, 3 km). Ideas: cache
  sight results per person between ticks, cheaper DDA traversal, skip detection for people deep indoors.
- **Flee energy model** (from MFC): running costs 2.5x energy per metre in a straight line over any terrain, so
  people who do run end up exhausted far from home. Cover makes this rarer but the model is unchanged.
- **Balance noise.** Comparisons use two one-day runs per variant; single runs swing widely (31 vs 515 infections
  with the same settings). Needs more runs, longer runs, and seeds for reproducibility (the RNG is time-seeded).
- **Thirst wave on day 4** (from MFC, not investigated): thousands die of thirst together around day 3.75.
- **Violent betrayal is rare** (from MFC): 2 in ~6 days.
- **Commute stats**: "commuting home" counts people resting on the way; with cover it is ~1,300 at 14:00.
- **Census housing**: 1,533 of 22,234 housing units in the 3 km pack can't be placed (no OSM home with room within
  3 km); blocks whose homes aren't mapped in OSM rely on neighbours. Microsoft/Overture building footprints would help.
- **Home points off the building grid**: ~1,700 of 60k fall in cells owned by a road or neighbouring building
  (dense rows); walls of the neighbour still protect, but it isn't exact.
- **Generated addresses** can repeat for nearby buildings; numbering is estimated from distance along the road.
- **Routing**: cost grid is static (destroyed buildings become rubble at query time only); planning budget can
  delay plans in large worlds; grid windows are capped at 4 km, so long off-road fallbacks walk straight.
- **NLCD land cover** is fetched but not used to fill gaps in OSM land use.
- **Building heights** come from OSM where mapped (888 of 78k buildings at 8 km); others use a typical height per use.
- **POIs**: 173 survival-relevant POIs at 8 km; gun shops weren't found in the test areas.
- **Weather**: humans don't react to rain or cold; food/water don't affect energy (from MFC).
- **Groups** don't pick new shelters or migrate (from MFC).

## Save / load
- Combat history and the attack log aren't saved (as in MFC); they start empty after a load.
- Last-known family positions and the comms clock aren't saved (from MFC).
- Saves need their region pack at the same path.

## Rendering / UI
- Destroyed buildings change colour but keep their height.
- Building courtyards (inner rings) are filled in roofs; only outer rings are extruded.
- No undo for right-click actions; no way to reload the same world with new settings except New World.
- Overlay (QPainter) repaints the whole window when zoomed in; fine on this VM, but a GPU overlay would scale better.
- The selection marker isn't shown for buildings.

## Data fetching
- Public Overpass servers are often overloaded (504) or broken; tiles retry across servers and resume, but large
  areas can take an hour.
- GDAL's `/vsigzip/` over `/vsimem/` stopped early on LODES files (worked around with zlib); other gzip reads
  through GDAL may deserve the same check.
- Census, LODES and NOAA fetchers are US-only; outside the US only OSM + Copernicus-style sources would work
  (not implemented).
- MFC CSV import doesn't carry OSM addresses, levels or POIs.

## Engineering
- Steps 1 and 2 of the behaviour work share one commit (`c340fa9`).
- Tests: only `world_cache_test` and `homes_test`, both needing a local region pack; no CI tests run.
- `GetSmartRoadDir` and the legacy stats getters are unused leftovers from MFC.

## Sight, light and step cost (measured 2026-12-07)
- `--light` (sun, moon, rain, street lights until power fails at day 3) limits sight and shrinks the 5 s-step
  set at night: 8 km, 100k people + 2k zombies, 30 night steps: 307 s → 212 s; 1M + 20k zombies on 20 km:
  ~122 s → ~106 s per step. Off by default until balance runs are done.
- `--sight-mask` (per-cell directional sight distances, `sight_test`) agrees with the exact trace 87% of the time
  and is no faster in real runs (the exact trace is ~0.5 µs per check); off by default, candidate for removal.
- The real cost is the 0.5 s contact step: with line of sight ~30% of people hide near zombies and stay on it
  (day, 8 km: 852 s vs 500 s without line of sight; 1M at night: 160k people on it). Options: keep unseen,
  still, hiding people on the 5 s step; or a 1–2 s contact step (the bite test is already swept).
- `--armed-contact` (0.5 s contact step out to gun range only for armed people; arm's reach otherwise), 8 km,
  100k + 2k zombies, 30 steps: day 606–670 s vs 852–862 s (0.5 s set 12.8k vs 30k; infected 17–20 vs 26–27);
  night 309 s vs 307 s alone, 190 s with `--light` (vs 212 s light only). Off by default until balance runs.
