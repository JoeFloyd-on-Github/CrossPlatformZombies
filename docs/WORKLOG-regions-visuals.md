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
