# Work log: 20 km regions, agent visuals, road names (started 2026-12-07)

Requested: full 20 km region packs for Fairfax VA, Las Vegas (LAS airport), Hollywood, Newport News (PHF airport)
and Manhattan; better human and zombie visuals; road names on the map (major roads when zoomed out, minor
streets when zoomed in). Worked autonomously; each objective is committed and pushed separately.

## 1. Region packs at 20 km

| Pack (`data/`) | Centre | OSM extracts (Geofabrik) |
|---|---|---|
| `fairfax-20km` | 38.8418, -77.3005 | Virginia, Maryland, District of Columbia |
| `lasvegas-20km` | 36.0840, -115.1537 (Harry Reid Intl, LAS) | Nevada |
| `hollywood-20km` | 34.0928, -118.3287 | Southern California |
| `newportnews-20km` | 37.1319, -76.4930 (Newport News/Williamsburg Intl, PHF) | Virginia |
| `manhattan-20km` | 40.7831, -73.9712 | New York, New Jersey |

**Problem: Overpass can't deliver 20 km regions.** The 8 km Fairfax pack took ~47 min plus a resume through
Overpass, with two of three public servers broken; a 20 km region is ~6x the area (25 tiles). **Workaround:**
download Geofabrik state extracts once (~2.1 GB total for seven states) into `data/osm-extracts/` and import
them with `zsim fetch --osm-file`.

**Problem: regions cross state lines.** A 20 km radius around Fairfax reaches DC and Maryland; around
Manhattan it reaches New Jersey. **Workaround:** `--osm-file` now takes several extracts (repeatable or
comma-separated); the importer merges them and drops features repeated across files by OSM id (the same
de-duplication the Overpass tiles use). Census and LODES fetchers already handle several states (state FIPS
codes come from the block GEOIDs).

Non-OSM sources (3DEP elevation, NLCD land cover, Census blocks, LODES jobs, NOAA normals) are fetched while
the extracts download, since they don't depend on them.

## 2. Human and zombie figures

People and zombies were 3–4 m dots. They are now standing billboard figures drawn procedurally in
`shaders/agent.frag` (signed-distance shapes, no textures to ship):
- **People:** skin-toned head, clothing in the state colour (blue calm, cyan fleeing, orange fighting, green
  at home, olive hiding, purple resting, yellow scavenging), arms and legs, dark outline, light from above-left.
  Children are drawn smaller (1.0 m under 6, 1.35 m under 13, 1.75 m adults; x1.6 for readability).
- **Zombies:** grey-green skin, hunched head with red eyes, arms reaching forward, torn dark-red clothes that
  darken as the zombie decays; wider billboard for the arms.
- **Both:** a soft ground shadow, antialiased edges (alpha blending), feet planted on the terrain.
- **Far away** (figure under ~9 px) they fall back to outlined dots with a minimum on-screen size, so crowds stay
  readable when zoomed out.

The instance format didn't change: the colour's alpha channel marks zombies (< 0.75), so `BuildInstances` and the
upload path are untouched. **Problem:** with depth writes on, a translucent shadow hid figures standing behind it.
**Workaround:** agents test depth (buildings still hide them) but don't write it. Overlay labels were moved up
to head height so they no longer cover the figures.

![Zombie figures besieging a house](img/agents-figures.png)

## 3. Road names

- `render::BuildWorldMeshes` computes label anchors once per world: on every named road (not service roads or
  footpaths), every ~700 m on major roads (secondary, primary, trunk, motorway) and ~220 m on minor streets, with
  the road's direction there; anchors are bucketed by 1 km chunk (`WorldMeshes::roadLabels`, `labelCells`).
- `OverlayItem::DrawRoadNames` shows **major names at any zoom up to 40 km across** (bold, brown) and **minor street
  names once the view is under 2 km across** (regular, grey). Names follow the road's on-screen direction, are
  flipped to stay upright, get a white halo, never overlap (rotated boxes), aren't repeated within 260 px, and are
  capped at 140 per frame (major roads first, then nearest the centre). View → Show Road Names toggles them.
- **Problem:** zoomed out, no names appeared. The overlay only repaints continuously when zoomed in, and its first
  paint happened before the first snapshot arrived (it returned early). **Workaround:** road names are drawn
  before the snapshot check, the overlay repaints whenever the camera moves, and once when a new snapshot arrives.

![Major road names, 6 km view](img/roadnames-major.png)
![Street names, 900 m view](img/roadnames-minor.png)

### LODES jobs were silently undercounted (fixed)

**Problem:** for the 20 km packs, GDAL logged `decompression failed with z_err = -5` while reading several LODES
files (Maryland, Virginia, New York); the reader stopped part-way and Fairfax got 0 Maryland and 1,195 Virginia
blocks with jobs (184k jobs). Retrying didn't help: the downloads were the advertised size every time, and
`gzip -t` showed the files are valid. The fault is GDAL's `/vsigzip/` reader over an in-memory buffer.
**Workaround:** decompress with zlib directly (`inflateInit2` with automatic gzip detection, multi-member
support); a file that doesn't decompress completely is retried, never half-used. Fairfax 20 km now has 1.27M
jobs (8,313 Virginia + 1,167 Maryland + 652 DC blocks), Manhattan 5.8M (was 4.9M). Re-fetching the earlier 3 km
and 8 km packs gave the same counts as before (47k and 221k jobs), so they had not been affected.

### OSM import and first loads

Importing the Geofabrik extracts with GDAL's OSM driver took 18–81 s per pack (the Overpass route needed ~1 hour
for 8 km). Cold loads (building the world cache) on this 12-core VM, with 30–50k people:

| Pack | Buildings | Roads | POIs | Census pop. | Jobs | Elevation | Cold load | Peak RAM |
|---|---|---|---|---|---|---|---|---|
| Fairfax 20 km | 453,956 | 260,610 | 18,492 | 2.04 M | 1.23 M | -62..173 m | 46 s | 1.9 GB |
| Las Vegas 20 km | 316,076 | 241,744 | 9,210 | 1.98 M | 1.09 M | 427..1,631 m | 34 s | 1.7 GB |
| Hollywood 20 km | 1,461,087 | 366,594 | 30,646 | 5.22 M | 2.99 M | -5..1,765 m | 89 s | 2.6 GB |
| Newport News 20 km | 194,420 | 59,623 | 2,727 | 0.48 M | 0.20 M | -18..56 m | 17 s | 1.1 GB |

**Problem: Las Vegas couldn't house its census population.** 440,726 of ~805k housing units found no home with room:
216k of Las Vegas's buildings are tagged only `building=yes`, and untyped buildings over 300 m² were classed as
commercial, so most apartment blocks counted as businesses. **Workaround:** an untyped building of at least 300 m²
whose centre lies in OSM `landuse=residential` is an apartment block (houses below that size were already homes).
Unplaced units fell to 46,749 (1.84 M of 1.98 M people housed). World cache version 5.

**Not fixed:** Fairfax's DEM minimum of -62 m is below sea level for an inland area; most likely a bad 3DEP pixel
over water near the region edge (worth checking); the grid stores it as-is.

**Size limit:** the full census populations (2–11 million) don't fit: each simulated person carries a movement
history and route, so runs on these packs should pass `--humans N` (tested up to 50,000) rather than `--humans census`.

### Manhattan, and census homes in cities that don't tag building use

Manhattan imports New York + New Jersey (919 border duplicates dropped) in 87 s: 1,259,198 buildings, 522,706 roads,
102,551 POIs; 10.8 M people and 5.8 M jobs in 56,974 census blocks; cold load 79 s, 2.8 GB.

**Problem:** 1.9 M of 4.4 M housing units found no home: 983k of New York's 1.26 M buildings are `building=yes`,
and the city maps little `landuse=residential`, so the residential-land-use rule above rarely applies.
**Workaround (census-guided):** where a census block counts more housing units than its mapped homes can hold,
its untyped buildings become apartment blocks (largest floor area x floors first) until the units fit; they stay
workplaces too (mixed use). This only uses buildings whose use OSM didn't state. World cache v6 (`Untyped` flag).

Units not placed, before → after both fixes:

| Pack | Before | After | Untyped buildings used as homes |
|---|---|---|---|
| Fairfax 20 km | 89,454 | 8,625 | 1,190 |
| Las Vegas 20 km | 440,726 | 21,431 | 1,451 |
| Hollywood 20 km | 1,000 | 844 | 978 |
| Newport News 20 km | 8,023 | 3,194 | 375 |
| Manhattan 20 km | 1,913,683 | 515,490 | 31,004 |

Manhattan's remaining gap is capacity: apartments are sized at 90 m² of floor per household and New York's are
smaller; tuning `FLOOR_AREA_PER_HOUSEHOLD` per region is a possible follow-up.

### In the app

All five packs load in the app; road names and figures work at 20 km scale.
- **Manhattan** (1.26 M buildings, 36.5 M triangles): street-level view of the Upper West Side and Central Park
  draws ~0.4 M triangles thanks to chunk culling. **Problem:** the app peaked at 9.9 GB RAM on this 14 GB VM:
  the world's mesh data is kept on the CPU after upload and llvmpipe keeps its "GPU" copy in RAM too.
  Not fixed (listed in `docs/ISSUES.md`): free the CPU copies after upload, and generate buildings per chunk on
  demand for the largest regions. On a machine with a real GPU only one copy lives in RAM.
- **Las Vegas**, 9 km view: major road names (Las Vegas Boulevard, Flamingo, Tropicana, Desert Inn, Maryland
  Parkway, ...) at city scale.

![Manhattan 20 km: Upper West Side and Central Park](img/manhattan-20km.png)
![Las Vegas 20 km: major road names](img/lasvegas-20km.png)

## Summary

| Objective | Commits |
|---|---|
| Several OSM extracts per pack | `593a8ce` |
| Human and zombie figures | `ef550b5` |
| Road names by zoom | `da38e0b` |
| LODES jobs fix (zlib) | `ae5fb58` |
| 20 km packs, apartments in residential land use | `b3addff` |
| Census-guided homes, Manhattan | `c4df7a4` |

The packs themselves live in `data/` (gitignored, ~1–3 GB each with caches) and can be rebuilt with:
```
zsim fetch --out data/fairfax-20km --lat 38.8418 --lon -77.3005 --radius 20000 --osm-file VA.pbf,MD.pbf,DC.pbf
```
(similarly for the others; extracts from download.geofabrik.de/north-america/us/).
