#include "SimulationEngine.h"

#include <cstdio>
#include <filesystem>
#include <sstream>

namespace {

void WritePoints(SimArchive& ar, const std::vector<SimPoint>& v) { ar.WriteArray(v); }
void ReadPoints(SimArchive& ar, std::vector<SimPoint>& v) { ar.ReadArray(v); }

const char* kMagic = "ZOMBIE_WORLD_CACHE";

} // namespace

std::string SimulationEngine::WorldCacheKey(SimFeatureSource& source) const {
    std::ostringstream k;
    k.precision(12);
    k << kMagic << " v" << WORLD_CACHE_VERSION
      << " lat=" << m_Params.CenterLat << " lon=" << m_Params.CenterLon << " r=" << m_Params.RadiusMeters
      << " grid=" << WorldGrid.size() << " res=" << DEFAULT_GRID_RES << " elev=" << m_Params.UseElevation
      << " sizes=" << sizeof(GridNode) << "," << sizeof(SimPoint)
      << " src=" << source.CacheKey();
    return k.str();
}

bool SimulationEngine::SaveWorldCache(const std::string& path, const std::string& key) const {
    namespace fs = std::filesystem;
    const std::string tmp = path + ".tmp";
    try {
        std::error_code ec;
        fs::create_directories(fs::path(path).parent_path(), ec);
        {
            SimArchive ar(tmp, SimArchive::Store);
            ar << key << m_HasElevation;
            ar.WriteArray(WorldGrid);

            ar << (std::uint64_t)m_Roads.size();
            for (const auto& r : m_Roads) {
                ar << r.ID << (int)r.type << r.name;
                WritePoints(ar, r.geometry);
            }

            ar << (std::uint64_t)m_Buildings.size();
            for (const auto& b : m_Buildings) {
                ar << b.ID << (int)b.type << b.Floors << b.MaxOccupants << b.SchoolLevel << b.IsShop
                   << b.CenterX << b.CenterY << b.Area << b.HouseholdCapacity << b.HeightM << b.Poi << b.HouseNumber << b.Street << b.Untyped;
                WritePoints(ar, b.geometry);
            }

            ar << (std::uint64_t)m_LandCover.size();
            for (const auto& lc : m_LandCover) {
                ar << (int)lc.Type << lc.Priority << lc.MinX << lc.MinY << lc.MaxX << lc.MaxY;
                WritePoints(ar, lc.Bezier);
                ar.WriteArray(lc.RingCounts);
            }
            ar << std::string("END");
        }
        fs::rename(tmp, path);   // Atomic replace: a crash never leaves a half-written cache
        return true;
    } catch (const std::exception&) {
        std::remove(tmp.c_str());
        return false;
    }
}

bool SimulationEngine::LoadWorldCache(const std::string& path, const std::string& key) {
    if (!std::filesystem::exists(path)) return false;
    std::vector<GridNode> grid;
    std::vector<SimRoad> roads;
    std::vector<SimBuilding> buildings;
    std::vector<SimLandCover> cover;
    bool hasElevation = false;
    try {
        SimArchive ar(path, SimArchive::Load);
        std::string fileKey;
        ar >> fileKey;
        if (fileKey != key) return false;   // Stale: different data, parameters or loader version
        ar >> hasElevation;
        ar.ReadArray(grid);
        if (grid.size() != WorldGrid.size()) return false;

        std::uint64_t n = 0;
        ar >> n; roads.resize((size_t)n);
        for (auto& r : roads) {
            int t; ar >> r.ID >> t >> r.name; r.type = (RoadType)t;
            ReadPoints(ar, r.geometry);
        }
        ar >> n; buildings.resize((size_t)n);
        for (auto& b : buildings) {
            int t; ar >> b.ID >> t >> b.Floors >> b.MaxOccupants >> b.SchoolLevel >> b.IsShop
                      >> b.CenterX >> b.CenterY >> b.Area >> b.HouseholdCapacity >> b.HeightM >> b.Poi >> b.HouseNumber >> b.Street >> b.Untyped;
            b.type = (BuildingType)t;
            ReadPoints(ar, b.geometry);
        }
        ar >> n; cover.resize((size_t)n);
        for (auto& lc : cover) {
            int t; ar >> t >> lc.Priority >> lc.MinX >> lc.MinY >> lc.MaxX >> lc.MaxY; lc.Type = (TerrainType)t;
            ReadPoints(ar, lc.Bezier);
            ar.ReadArray(lc.RingCounts);
        }
        std::string end; ar >> end;
        if (end != "END") return false;
    } catch (const std::exception&) {
        return false;
    }
    WorldGrid = std::move(grid);
    UpdateGridGeometry();
    m_Roads = std::move(roads);
    m_Buildings = std::move(buildings);
    m_LandCover = std::move(cover);
    m_HasElevation = hasElevation;
    return true;
}
