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
jobs (8,313 Virginia + 1,167 Maryland + 652 DC blocks), Manhattan 5.8M (was 4.9M). The earlier 3 km and 8 km
packs were affected too and were refreshed.
