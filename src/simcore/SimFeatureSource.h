#pragma once
// Where the world loader gets its GIS features from. simcore only knows this interface; the CSV
// implementation (the MFC app's roads.csv / env.csv / buildings.csv) lives here, and the region-pack
// implementation (GeoPackage + GeoTIFF via GDAL) lives in the gisdata library.
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

struct GridNode;
struct SimParams;

enum class SimLayer { Roads, LandCover, Buildings };

// OSM-style tags of one feature (e.g. "highway" -> "residential"). Missing tags read as "".
class SimTags {
public:
    const std::string& operator[](const std::string& key) const {
        static const std::string empty;
        auto it = m_Tags.find(key);
        return it == m_Tags.end() ? empty : it->second;
    }
    void Set(const std::string& key, std::string value) { m_Tags[key] = std::move(value); }
    void Clear() { m_Tags.clear(); }
private:
    std::unordered_map<std::string, std::string> m_Tags;
};

// Geometry is WKT in WGS84 lon/lat: LINESTRING / MULTILINESTRING for roads, POLYGON / MULTIPOLYGON otherwise.
using SimFeatureVisitor = std::function<void(const std::string& wkt, const SimTags& tags)>;

class SimFeatureSource {
public:
    virtual ~SimFeatureSource() = default;
    virtual void ForEach(SimLayer layer, const SimFeatureVisitor& visit) = 0;
    // Fills GridNode::Elevation (metres) for every cell of the simulation grid. Returns false when the
    // source has no elevation data (the grid stays flat).
    virtual bool FillElevation(const SimParams& params, std::vector<GridNode>& grid) { (void)params; (void)grid; return false; }
    virtual std::string Describe() const = 0;
    // World cache: where to keep the loaded world (empty = don't cache) and a key that changes whenever the
    // source data changes. The engine adds its own parameters (centre, radius, grid, loader version) to the key.
    virtual std::string CachePath() const { return {}; }
    virtual std::string CacheKey() const { return {}; }
};

// The MFC app's CSV exports (WKT in column 0; the tag columns differ per file).
class SimCsvFeatureSource : public SimFeatureSource {
public:
    SimCsvFeatureSource(std::string roads, std::string env, std::string buildings)
        : m_Roads(std::move(roads)), m_Env(std::move(env)), m_Buildings(std::move(buildings)) {}
    void ForEach(SimLayer layer, const SimFeatureVisitor& visit) override;
    std::string Describe() const override { return "CSV (" + m_Roads + ", " + m_Env + ", " + m_Buildings + ")"; }
private:
    std::string m_Roads, m_Env, m_Buildings;
};
