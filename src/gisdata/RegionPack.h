#pragma once
// Region packs: everything the simulation needs for one area, downloaded once and then used offline.
//
//   <pack>/manifest.json   centre, radius, bbox, and one entry per data source (url, licence, date, file)
//   <pack>/vector.gpkg     layers roads, buildings, landcover, pois, census_blocks (WGS84)
//   <pack>/osm/            raw OpenStreetMap tiles (Overpass XML) the vector layers were built from
//   <pack>/dem.tif         USGS 3DEP elevation, metres, WGS84, Float32
//   <pack>/landcover.tif   NLCD land cover classes, WGS84, Byte
//   <pack>/weather.json    NOAA 1991-2020 monthly normals of the nearest station
//   <pack>/cache/world.bin the loaded world (rebuilt automatically when the data or loader changes)
//
// The pack is the only thing the app and zsim read at run time; nothing here touches the network.
#include "SimFeatureSource.h"
#include <memory>
#include <string>
#include <vector>

namespace gisdata {

struct BBox { double minLon = 0, minLat = 0, maxLon = 0, maxLat = 0; };

// Square box of half-size radiusMeters around (lat, lon); matches the simulation's world square.
BBox BoxAround(double lat, double lon, double radiusMeters);

struct SourceInfo {
    std::string id;        // "osm", "dem", "landcover", "census"
    std::string name;      // Human-readable source name
    std::string url;       // Endpoint or file it came from
    std::string license;   // Attribution / licence text
    std::string file;      // File in the pack
    std::string fetched;   // ISO 8601 UTC time of download
    long long features = -1;
};

struct Manifest {
    int version = 1;
    std::string name;
    double centerLat = 0, centerLon = 0, radiusMeters = 0;
    BBox bbox;
    std::string created;
    std::vector<SourceInfo> sources;

    const SourceInfo* Find(const std::string& id) const;
    void Upsert(const SourceInfo& s);
    bool Load(const std::string& packDir, std::string* error = nullptr);
    bool Save(const std::string& packDir, std::string* error = nullptr) const;
};

std::string NowIso8601();

// SimFeatureSource over a region pack's vector.gpkg and dem.tif.
class RegionPackSource : public SimFeatureSource {
public:
    explicit RegionPackSource(std::string packDir);
    // Opens the pack and reads its manifest; returns null (and sets *error) on failure.
    static std::shared_ptr<RegionPackSource> Open(const std::string& packDir, std::string* error = nullptr);

    void ForEach(SimLayer layer, const SimFeatureVisitor& visit) override;
    bool FillElevation(const SimParams& params, std::vector<GridNode>& grid) override;
    std::string Describe() const override { return "Region pack " + m_Dir; }
    // <pack>/cache/world.bin, keyed on every source's fetch time and size (re-fetching invalidates it).
    bool HasLayer(SimLayer layer) const override;
    bool GetClimateNormals(SimClimateNormals& out) const override;   // <pack>/weather.json
    std::string CachePath() const override;
    std::string CacheKey() const override;

    const Manifest& GetManifest() const { return m_Manifest; }
    const std::string& Dir() const { return m_Dir; }

private:
    std::string m_Dir;
    Manifest m_Manifest;
};

void EnsureGdalRegistered();

} // namespace gisdata
