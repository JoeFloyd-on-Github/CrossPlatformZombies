#include "SimulationEngine.h"
#include "SimWorldLoader.h"

#include <algorithm>
#include <cmath>
#include <numeric>
#include <sstream>
#include <unordered_map>

// --- REGION-PACK DATA: census blocks, jobs, points of interest and building levels in the simulation ---
// Each use is switched by a SimParams flag and is a no-op when the source has no such data (MFC CSV files),
// so turning the flags off reproduces the MFC model on the same world.

namespace {

bool PointInRing(double x, double y, const SimPolygon& ring) {
    bool inside = false;
    for (size_t i = 0, j = ring.size() - 1; i < ring.size(); j = i++) {
        const SimPoint& a = ring[i]; const SimPoint& b = ring[j];
        if ((a.y > y) != (b.y > y) && x < (b.x - a.x) * (y - a.y) / (b.y - a.y) + a.x) inside = !inside;
    }
    return inside;
}

std::string Thousands(double v) {
    std::string s = std::to_string((long long)std::llround(v));
    for (int i = (int)s.size() - 3; i > (s[0] == '-' ? 1 : 0); i -= 3) s.insert((size_t)i, ",");
    return s;
}

bool IsWorkplace(BuildingType t) { return t == COMMERCIAL || t == INDUSTRIAL || t == GOVERNMENT || t == SCHOOL; }

} // namespace

void SimulationEngine::BuildRoadGraph() {
    if (m_HasElevation && m_Params.UseElevation) {
        m_RoadGraph.Build(m_Roads, [this](double x, double y) {
            const int gi = GetGridIdx(x, y);
            return gi >= 0 ? WorldGrid[gi].Elevation : 0.0;
        }, TERRAIN_EFFORT_PER_GRADE);
    } else {
        m_RoadGraph.Build(m_Roads);
    }
}

void SimulationEngine::LoadRegionExtras(SimFeatureSource& source) {
    m_CensusBlocks.clear();
    m_Pois.clear();
    m_DataNotes.clear();
    for (auto& b : m_Buildings) { b.CensusBlock = -1; b.JobWeight = 0; }
    if (source.HasLayer(SimLayer::CensusBlocks)) SimWorldLoader::LoadCensusBlocks(source, m_Params, m_CensusBlocks);
    if (source.HasLayer(SimLayer::Pois)) SimWorldLoader::LoadPois(source, m_Params, m_Pois);

    // Buildings -> census block (by centroid), through a coarse bucket grid of block bounding boxes.
    if (!m_CensusBlocks.empty()) {
        const double R = m_Params.RadiusMeters, cell = 500.0;
        const int n = std::max(1, (int)std::ceil(2 * R / cell));
        std::vector<std::vector<int>> buckets((size_t)n * n);
        auto clampCell = [&](double v) { return std::clamp((int)((v + R) / cell), 0, n - 1); };
        for (int i = 0; i < (int)m_CensusBlocks.size(); ++i) {
            const auto& blk = m_CensusBlocks[i];
            for (int y = clampCell(blk.MinY); y <= clampCell(blk.MaxY); ++y)
                for (int x = clampCell(blk.MinX); x <= clampCell(blk.MaxX); ++x) buckets[(size_t)y * n + x].push_back(i);
        }
        for (auto& b : m_Buildings) {
            for (int i : buckets[(size_t)clampCell(b.CenterY) * n + clampCell(b.CenterX)]) {
                const auto& blk = m_CensusBlocks[i];
                if (b.CenterX < blk.MinX || b.CenterX > blk.MaxX || b.CenterY < blk.MinY || b.CenterY > blk.MaxY) continue;
                if (std::any_of(blk.Rings.begin(), blk.Rings.end(), [&](const SimPolygon& r) { return PointInRing(b.CenterX, b.CenterY, r); })) {
                    b.CensusBlock = i;
                    break;
                }
            }
        }
        double pop = 0, hu = 0, jobs = 0;
        for (const auto& blk : m_CensusBlocks) { pop += blk.Population; hu += blk.HousingUnits; jobs += blk.Jobs; }
        std::ostringstream note;
        note << "Census 2020: " << m_CensusBlocks.size() << " blocks, population " << Thousands(pop) << ", housing units " << Thousands(hu);
        if (jobs > 0) note << ", jobs (LODES) " << Thousands(jobs);
        m_DataNotes.push_back(note.str());
    }

    // POI points -> the building they're in, else the nearest building centre within POI_SNAP_METERS.
    if (!m_Pois.empty()) {
        const double R = m_Params.RadiusMeters, cell = 100.0;
        const int n = std::max(1, (int)std::ceil(2 * R / cell));
        std::unordered_map<long long, std::vector<int>> near;
        auto key = [&](int x, int y) { return (long long)y * n + x; };
        auto cellOf = [&](double v) { return (int)std::floor((v + R) / cell); };
        for (int i = 0; i < (int)m_Buildings.size(); ++i) near[key(cellOf(m_Buildings[i].CenterX), cellOf(m_Buildings[i].CenterY))].push_back(i);
        int attached = 0;
        for (const SimPoi& p : m_Pois) {
            int b = -1;
            const int gi = GetGridIdx(p.X, p.Y);
            if (gi >= 0 && WorldGrid[gi].BuildingRefID >= 0) b = WorldGrid[gi].BuildingRefID;
            if (b < 0) {
                double best = POI_SNAP_METERS;
                const int cx = cellOf(p.X), cy = cellOf(p.Y);
                for (int dy = -1; dy <= 1; ++dy) for (int dx = -1; dx <= 1; ++dx) {
                    auto it = near.find(key(cx + dx, cy + dy));
                    if (it == near.end()) continue;
                    for (int i : it->second) {
                        const double d = std::hypot(m_Buildings[i].CenterX - p.X, m_Buildings[i].CenterY - p.Y);
                        if (d < best) { best = d; b = i; }
                    }
                }
            }
            if (b >= 0 && m_Buildings[b].Poi == POI_NONE) { m_Buildings[b].Poi = p.Kind; ++attached; }
        }
        m_DataNotes.push_back("Points of interest: " + std::to_string(m_Pois.size()) + " survival-relevant, " +
                              std::to_string(attached) + " matched to buildings");
    }
}

// Called from InitializeBuildings, after the default (random) stocks: building levels and real POIs.
void SimulationEngine::ApplyBuildingData() {
    int tall = 0;
    if (m_Params.UseBuildingLevels) {
        for (auto& b : m_Buildings) {
            if (b.HeightM <= 0) continue;
            const double floors = std::max(1.0, std::round(b.HeightM / METERS_PER_FLOOR));
            if (b.type == APARTMENT) b.HouseholdCapacity = std::max(2, (int)(b.Area * floors / FLOOR_AREA_PER_HOUSEHOLD));
            const double k = std::min(STRENGTH_MAX_FACTOR, 1.0 + STRENGTH_PER_EXTRA_FLOOR * (floors - 1.0));
            b.MaxHealth *= k; b.Health = b.MaxHealth;
            b.Floors = (int)floors;
            ++tall;
        }
        if (tall) m_DataNotes.push_back("Building levels/height: " + Thousands(tall) + " buildings sized from OSM");
    }
    if (m_Params.UsePoiSupplies) {
        int stocked[POI_FUEL + 1] = {};
        for (auto& b : m_Buildings) {
            switch (b.Poi) {
            case POI_GROCERY: b.FoodStoreDays = POI_GROCERY_FOOD_DAYS; b.BottledWaterDays = POI_GROCERY_WATER_DAYS; break;
            case POI_CONVENIENCE: case POI_FUEL: b.FoodStoreDays = POI_CONVENIENCE_FOOD_DAYS; b.BottledWaterDays = POI_CONVENIENCE_WATER_DAYS; break;
            case POI_PHARMACY: b.FoodStoreDays = POI_PHARMACY_FOOD_DAYS; b.BottledWaterDays = POI_PHARMACY_WATER_DAYS; break;
            case POI_HOSPITAL: b.FoodStoreDays = POI_HOSPITAL_FOOD_DAYS; b.BottledWaterDays = POI_HOSPITAL_WATER_DAYS; break;
            case POI_FIRE: b.BottledWaterDays = POI_FIRE_WATER_DAYS; break;
            case POI_POLICE: b.GunStore = POI_POLICE_GUNS; b.AmmoStore = POI_POLICE_AMMO; break;
            case POI_GUN_SHOP: b.GunStore = POI_GUN_SHOP_GUNS; b.AmmoStore = POI_GUN_SHOP_AMMO; break;
            default: continue;
            }
            if (b.Poi != POI_GUN_SHOP && b.Poi != POI_POLICE && b.type != SCHOOL) b.IsShop = true;   // Somewhere people go for supplies
            ++stocked[b.Poi];
        }
        const int total = std::accumulate(std::begin(stocked), std::end(stocked), 0);
        if (total) {
            std::ostringstream note;
            note << "Supplies at real places: " << stocked[POI_GROCERY] << " grocery, " << stocked[POI_CONVENIENCE] + stocked[POI_FUEL]
                 << " convenience/fuel, " << stocked[POI_PHARMACY] << " pharmacy, " << stocked[POI_HOSPITAL] << " hospital, "
                 << stocked[POI_POLICE] << " police, " << stocked[POI_GUN_SHOP] << " gun shop, " << stocked[POI_FIRE] << " fire station";
            m_DataNotes.push_back(note.str());
        }
    }
}

// Census mode: every 2020 housing unit becomes a home "slot" in one of its block's home buildings
// (shared out by household capacity). Households then fill slots in random order, so people live where
// the census says they do. HumanCount <= 0 asks for the census population itself.
void SimulationEngine::PrepareCensusHomes() {
    m_HomeSlots.clear();
    m_NextHomeSlot = 0;
    m_WorkCdf.clear();
    if (!m_Params.UseCensusPopulation || m_CensusBlocks.empty()) {
        if (m_Params.HumanCount <= 0) m_Params.HumanCount = DEFAULT_HUMAN_COUNT;
        return;
    }
    std::vector<std::vector<int>> homesIn(m_CensusBlocks.size());
    for (int idx : m_HomeBuildings) if (m_Buildings[idx].CensusBlock >= 0) homesIn[m_Buildings[idx].CensusBlock].push_back(idx);

    double placedHU = 0, totalHU = 0, placedPop = 0;
    for (size_t bi = 0; bi < m_CensusBlocks.size(); ++bi) {
        const SimCensusBlock& blk = m_CensusBlocks[bi];
        totalHU += blk.HousingUnits;
        const auto& homes = homesIn[bi];
        const int units = (int)std::llround(blk.HousingUnits);
        if (homes.empty() || units <= 0) continue;
        // Largest-remainder split of the block's units over its homes by capacity.
        double cap = 0;
        for (int h : homes) cap += std::max(1, m_Buildings[h].HouseholdCapacity);
        std::vector<std::pair<double, int>> rema;
        int given = 0;
        for (int h : homes) {
            const double share = units * std::max(1, m_Buildings[h].HouseholdCapacity) / cap;
            const int whole = (int)share;
            for (int k = 0; k < whole; ++k) m_HomeSlots.push_back(h);
            given += whole;
            rema.push_back({ share - whole, h });
        }
        std::sort(rema.begin(), rema.end(), [](auto& a, auto& b) { return a.first > b.first; });
        for (int k = 0; given < units && k < (int)rema.size(); ++k, ++given) m_HomeSlots.push_back(rema[k].second);
        placedHU += units;
        placedPop += blk.Population;
    }
    if (m_HomeSlots.empty()) { if (m_Params.HumanCount <= 0) m_Params.HumanCount = DEFAULT_HUMAN_COUNT; return; }
    std::shuffle(m_HomeSlots.begin(), m_HomeSlots.end(), rng);
    // Each building holds as many households as it has slots.
    for (int idx : m_HomeBuildings) m_Buildings[idx].HouseholdCapacity = 0;
    for (int h : m_HomeSlots) m_Buildings[h].HouseholdCapacity++;

    if (m_Params.HumanCount <= 0) m_Params.HumanCount = (int)std::llround(placedPop);
    m_DataNotes.push_back("Homes from census: " + Thousands(placedHU) + " of " + Thousands(totalHU) +
                          " housing units placed in buildings (blocks without homes in OSM are skipped); census population there " +
                          Thousands(placedPop) + ", simulating " + Thousands(m_Params.HumanCount));

    // Jobs: LODES jobs per block shared over the block's workplaces by floor area.
    if (m_Params.UseJobs) {
        std::vector<double> area(m_CensusBlocks.size(), 0.0);
        for (const auto& b : m_Buildings)
            if (b.CensusBlock >= 0 && IsWorkplace(b.type)) area[b.CensusBlock] += b.Area * std::max(1, b.Floors);
        double placedJobs = 0;
        for (auto& b : m_Buildings) {
            if (b.CensusBlock < 0 || !IsWorkplace(b.type) || area[b.CensusBlock] <= 0) continue;
            b.JobWeight = m_CensusBlocks[b.CensusBlock].Jobs * b.Area * std::max(1, b.Floors) / area[b.CensusBlock];
            placedJobs += b.JobWeight;
        }
        if (placedJobs > 0) {
            double acc = 0;
            m_WorkCdf.reserve(m_WorkBuildings.size());
            for (int idx : m_WorkBuildings) { acc += m_Buildings[idx].JobWeight; m_WorkCdf.push_back(acc); }
            m_DataNotes.push_back("Workplaces from LODES: " + Thousands(placedJobs) + " jobs in " + Thousands((double)m_WorkBuildings.size()) + " buildings");
        }
    }
}

// A workplace for someone living at (x, y): jobs-weighted within commuting range when LODES data is loaded.
int SimulationEngine::PickWorkplace(double x, double y) {
    if (m_WorkCdf.empty() || m_WorkCdf.back() <= 0) return PickNearby(m_WorkBuildings, x, y, COMMUTE_MAX_METERS);
    std::uniform_real_distribution<double> u(0.0, m_WorkCdf.back());
    int best = -1; double bestD = 1e300;
    for (int attempt = 0; attempt < 60; ++attempt) {
        const size_t k = std::lower_bound(m_WorkCdf.begin(), m_WorkCdf.end(), u(rng)) - m_WorkCdf.begin();
        const int idx = m_WorkBuildings[std::min(k, m_WorkBuildings.size() - 1)];
        const double d = std::hypot(m_Buildings[idx].CenterX - x, m_Buildings[idx].CenterY - y);
        if (d <= COMMUTE_MAX_METERS) return idx;
        if (d < bestD) { bestD = d; best = idx; }
    }
    return best;
}
