#pragma once
// Downloads open GIS data for a region into a region pack (see RegionPack.h). This is the only code that
// uses the network; once a pack is built the simulation runs entirely offline.
//
// Sources:
//   osm        OpenStreetMap via the Overpass API in 8 km tiles with server fallback (or a local
//              .osm/.pbf extract, e.g. from Geofabrik)
//   dem        USGS 3DEP elevation (ImageServer exportImage), ~10 m
//   landcover  NLCD 2021 land cover (MRLC WCS), 30 m
//   census     2020 Census blocks with population and housing units (Census TIGERweb)
//   jobs       LEHD LODES 8 workplace jobs per census block (adds `jobs` to census_blocks; needs census)
//   weather    NOAA 1991-2020 monthly climate normals of the nearest station with complete data
//   power      OSM power lines, substations and plants only (one small Overpass request; not fetched unless asked:
//              `zsim fetch --out PACK --only power`). A full osm fetch includes them too.
#include "RegionPack.h"
#include <functional>
#include <set>
#include <string>
#include <vector>

namespace gisdata {

using FetchLog = std::function<void(const std::string&)>;

struct FetchOptions {
    std::string packDir;
    std::string name;
    double lat = 0, lon = 0, radiusMeters = 0;
    std::set<std::string> sources = { "osm", "dem", "landcover", "census", "jobs", "weather" };
    std::vector<std::string> osmFiles;         // Use these .osm/.pbf extracts instead of querying Overpass (merged;
                                               // regions crossing state lines need several)
    std::string overpassUrl;                   // Preferred Overpass server (public servers are tried after it)
    bool refresh = false;                      // Re-download sources the pack already has
};

// Builds or updates the pack. Returns false if any requested source failed (the others are still saved).
bool FetchRegion(const FetchOptions& opt, const FetchLog& log);

// Rebuilds vector.gpkg's OSM layers (roads, buildings, landcover, waterways, pois) from .osm/.pbf files,
// clipped to `clip`; features repeated across files (tile borders) are imported once.
// onlyPower: replace just the power layer (FetchPower).
bool ImportOsm(const std::vector<std::string>& osmFiles, const std::string& gpkgPath, const BBox& clip, long long* featureCount, const FetchLog& log,
               bool onlyPower = false);

// Creates or updates a pack's roads, buildings and landcover layers from the MFC app's CSV exports
// (roads.csv, env.csv, buildings.csv), recorded in the manifest as source "osm" (they are OSM-derived).
// Other sources can then be added with FetchRegion (e.g. only dem and census).
bool ImportCsv(const std::string& roadsCsv, const std::string& envCsv, const std::string& buildingsCsv,
               const FetchOptions& region, const FetchLog& log);

} // namespace gisdata
