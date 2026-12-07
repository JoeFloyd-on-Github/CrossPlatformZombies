#include "SimulationEngine.h"

#include <algorithm>
#include <cmath>
#include <map>

// --- HOMES AND ADDRESSES ---
// Every building gets a door on the side facing the nearest road. Every household gets its own home point
// (houses: the door; apartments: units spread around the outline from the door) and a street address:
// OSM addr:housenumber/addr:street when mapped, otherwise a number generated from the position along the
// nearest named road. Home points sit just inside the walls, so people at home are protected by them.

namespace {
constexpr double kSegCell = 50.0;
long long CellKey(int cx, int cy) { return ((long long)cx << 32) ^ (unsigned int)cy; }

void ClosestOnSegment(double px, double py, const SimPoint& a, const SimPoint& b, double& qx, double& qy, double& t) {
    const double dx = b.x - a.x, dy = b.y - a.y, l2 = dx * dx + dy * dy;
    t = l2 > 1e-12 ? std::clamp(((px - a.x) * dx + (py - a.y) * dy) / l2, 0.0, 1.0) : 0.0;
    qx = a.x + dx * t; qy = a.y + dy * t;
}

// Outline without the closing duplicate vertex.
std::vector<SimPoint> Ring(const SimPolygon& g) {
    std::vector<SimPoint> r = g;
    if (r.size() > 1 && r.front().x == r.back().x && r.front().y == r.back().y) r.pop_back();
    return r;
}
} // namespace

// The 10 m grid rasterises small and narrow buildings coarsely, so a point just inside the walls can sit in a
// cell the building doesn't own. Claim it (unless it is a road or another building's), so walls protect there.
bool SimulationEngine::ClaimBuildingCell(int bi, double x, double y) {
    const int gi = GetGridIdx(x, y);
    if (gi < 0) return false;
    GridNode& n = WorldGrid[gi];
    if (n.BuildingRefID == bi) return true;
    if (n.BuildingRefID >= 0 || n.IsRoad || n.IsWater) return false;
    n.BuildingRefID = bi;
    n.Building = m_Buildings[bi].type;
    return true;
}

void SimulationEngine::BuildRoadSegmentIndex() {
    m_RoadSegIndex.clear();
    for (int r = 0; r < (int)m_Roads.size(); ++r) {
        const auto& g = m_Roads[r].geometry;
        for (int s = 0; s + 1 < (int)g.size(); ++s) {
            const int x0 = (int)std::floor(std::min(g[s].x, g[s + 1].x) / kSegCell), x1 = (int)std::floor(std::max(g[s].x, g[s + 1].x) / kSegCell);
            const int y0 = (int)std::floor(std::min(g[s].y, g[s + 1].y) / kSegCell), y1 = (int)std::floor(std::max(g[s].y, g[s + 1].y) / kSegCell);
            if ((long long)(x1 - x0 + 1) * (y1 - y0 + 1) > 400) continue;   // Absurdly long segment: skip
            for (int cy = y0; cy <= y1; ++cy) for (int cx = x0; cx <= x1; ++cx) m_RoadSegIndex[CellKey(cx, cy)].push_back({ r, s });
        }
    }
}

bool SimulationEngine::NearestRoadPoint(double x, double y, double maxMeters, bool namedOnly, double& px, double& py, int& road, int& seg, double& tOut) const {
    const int cx = (int)std::floor(x / kSegCell), cy = (int)std::floor(y / kSegCell);
    const int rings = (int)std::ceil(maxMeters / kSegCell);
    double best = maxMeters;
    bool found = false;
    for (int r = 0; r <= rings; ++r) {
        if (found && (r - 1) * kSegCell > best) break;   // Nothing in further rings can be closer
        for (int dy = -r; dy <= r; ++dy)
            for (int dx = -r; dx <= r; ++dx) {
                if (std::abs(dx) != r && std::abs(dy) != r) continue;
                auto it = m_RoadSegIndex.find(CellKey(cx + dx, cy + dy));
                if (it == m_RoadSegIndex.end()) continue;
                for (auto [ri, si] : it->second) {
                    const SimRoad& rd = m_Roads[ri];
                    if (namedOnly && rd.name.empty()) continue;
                    double qx, qy, t;
                    ClosestOnSegment(x, y, rd.geometry[si], rd.geometry[si + 1], qx, qy, t);
                    const double d = std::hypot(qx - x, qy - y);
                    if (d < best) { best = d; px = qx; py = qy; road = ri; seg = si; tOut = t; found = true; }
                }
            }
    }
    return found;
}

void SimulationEngine::ComputeBuildingDoors() {
    BuildRoadSegmentIndex();
    // A point `inset` metres inside the outline from q (towards the centroid), inside this building's grid cells.
    auto inside = [&](int bi, double qx, double qy, double& ox, double& oy) {
        const SimBuilding& b = m_Buildings[bi];
        const double dx = b.CenterX - qx, dy = b.CenterY - qy, d = std::hypot(dx, dy);
        if (d < 1e-6) { ox = b.CenterX; oy = b.CenterY; return; }
        for (double step = std::min(DOOR_INSET_METERS, d * 0.5); step <= d; step += 2.0) {
            ox = qx + dx / d * step; oy = qy + dy / d * step;
            const int gi = GetGridIdx(ox, oy);
            if (gi >= 0 && WorldGrid[gi].BuildingRefID == bi) return;
        }
        ox = qx + dx / d * std::min(DOOR_INSET_METERS, d * 0.5); oy = qy + dy / d * std::min(DOOR_INSET_METERS, d * 0.5);
        if (!ClaimBuildingCell(bi, ox, oy)) { ox = b.CenterX; oy = b.CenterY; ClaimBuildingCell(bi, ox, oy); }
    };
    for (int bi = 0; bi < (int)m_Buildings.size(); ++bi) {
        SimBuilding& b = m_Buildings[bi];
        b.DoorX = b.CenterX; b.DoorY = b.CenterY; b.DoorPerimeter = 0;
        const auto ring = Ring(b.geometry);
        if (ring.size() < 3) continue;
        double rx, ry, t; int road, seg;
        if (!NearestRoadPoint(b.CenterX, b.CenterY, DOOR_ROAD_SEARCH_METERS, false, rx, ry, road, seg, t)) continue;
        // The point of the outline closest to that road point.
        double best = 1e300, qx = 0, qy = 0, along = 0, acc = 0;
        for (size_t i = 0; i < ring.size(); ++i) {
            const SimPoint& a = ring[i]; const SimPoint& c = ring[(i + 1) % ring.size()];
            double x, y, tt;
            ClosestOnSegment(rx, ry, a, c, x, y, tt);
            const double d = std::hypot(x - rx, y - ry), len = std::hypot(c.x - a.x, c.y - a.y);
            if (d < best) { best = d; qx = x; qy = y; along = acc + tt * len; }
            acc += len;
        }
        inside(bi, qx, qy, b.DoorX, b.DoorY);
        b.DoorPerimeter = along;
    }
}

int SimulationEngine::HomeCapacity(const SimBuilding& b) const {
    if (b.type == SINGLE_FAMILY) return b.Area >= HOUSE_DUPLEX_MIN_AREA ? 2 : 1;
    if (b.type == APARTMENT) {
        const int floors = b.HeightM > 0 ? std::max(1, (int)std::lround(b.HeightM / METERS_PER_FLOOR)) : APARTMENT_DEFAULT_FLOORS;
        return std::max(2, (int)(b.Area * floors / FLOOR_AREA_PER_HOUSEHOLD));
    }
    return 0;
}

std::string SimulationEngine::StreetAddress(const SimBuilding& b, double x, double y, bool& generated) const {
    generated = false;
    if (!b.HouseNumber.empty() && !b.Street.empty()) return b.HouseNumber + " " + b.Street;
    double px, py, t; int road, seg;
    if (!NearestRoadPoint(x, y, ADDRESS_ROAD_SEARCH_METERS, true, px, py, road, seg, t))
        return b.Street.empty() ? std::string("No named road nearby") : b.Street;
    generated = true;
    // Number from the distance along the road (from its first vertex); even on the left side, odd on the right.
    const auto& g = m_Roads[road].geometry;
    double along = 0;
    for (int s = 0; s < seg; ++s) along += std::hypot(g[s + 1].x - g[s].x, g[s + 1].y - g[s].y);
    along += t * std::hypot(g[seg + 1].x - g[seg].x, g[seg + 1].y - g[seg].y);
    const double cross = (g[seg + 1].x - g[seg].x) * (y - g[seg].y) - (g[seg + 1].y - g[seg].y) * (x - g[seg].x);
    const int number = ADDRESS_FIRST_NUMBER + 2 * (int)(along / ADDRESS_METERS_PER_NUMBER_PAIR) + (cross < 0 ? 1 : 0);
    const std::string street = b.Street.empty() ? m_Roads[road].name : b.Street;
    return std::to_string(number) + " " + street;
}

// The next household in building bi (b.Households already counts it). Home points: the door for the first
// household; further households (duplexes, apartments) are spread evenly around the outline from the door.
int SimulationEngine::CreateHome(int bi) {
    SimHome home;
    home.Building = bi;
    if (bi < 0 || bi >= (int)m_Buildings.size()) { m_Homes.push_back(home); return (int)m_Homes.size() - 1; }
    const SimBuilding& b = m_Buildings[bi];
    // Unit k of the building's n (fixed capacity); any households beyond it start another lap further in.
    const int n = std::max(1, b.HouseholdCapacity);
    const int lap = std::max(0, b.Households - 1) / n;
    const int k = std::max(0, b.Households - 1) % n;
    home.X = b.DoorX; home.Y = b.DoorY;
    const auto ring = Ring(b.geometry);
    if ((k > 0 || lap > 0) && ring.size() >= 3) {
        double perim = 0;
        for (size_t i = 0; i < ring.size(); ++i) perim += std::hypot(ring[(i + 1) % ring.size()].x - ring[i].x, ring[(i + 1) % ring.size()].y - ring[i].y);
        double s = std::fmod(b.DoorPerimeter + perim * k / n, perim), qx = ring[0].x, qy = ring[0].y;
        for (size_t i = 0; i < ring.size(); ++i) {
            const SimPoint& a = ring[i]; const SimPoint& c = ring[(i + 1) % ring.size()];
            const double len = std::hypot(c.x - a.x, c.y - a.y);
            if (s <= len) { const double f = len > 1e-9 ? s / len : 0; qx = a.x + (c.x - a.x) * f; qy = a.y + (c.y - a.y) * f; break; }
            s -= len;
        }
        // Just inside the walls, as for the door. Where the outline isn't inside the building's own 10 m grid
        // cells (narrow buildings), fall back to a spiral of points around the centre, 1 m apart.
        const double dx = b.CenterX - qx, dy = b.CenterY - qy, d = std::hypot(dx, dy);
        bool placed = false;
        for (double step = std::min(DOOR_INSET_METERS * (1 + lap), d * 0.5); d > 1e-6 && step <= d && !placed; step += 1.0) {
            const double ox = qx + dx / d * step, oy = qy + dy / d * step;
            const int gi = GetGridIdx(ox, oy);
            if (gi >= 0 && WorldGrid[gi].BuildingRefID == bi) { home.X = ox; home.Y = oy; placed = true; }
        }
        if (!placed && d > 1e-6) {   // Claim the cell just inside the walls here
            const double step = std::min(DOOR_INSET_METERS * (1 + lap), d * 0.5);
            const double ox = qx + dx / d * step, oy = qy + dy / d * step;
            if (ClaimBuildingCell(bi, ox, oy)) { home.X = ox; home.Y = oy; placed = true; }
        }
        if (!placed) {
            const double ang = (k + lap * n) * 2.39996, rad = std::sqrt((double)(k + lap * n));   // Golden-angle spiral
            home.X = b.CenterX + std::cos(ang) * rad;
            home.Y = b.CenterY + std::sin(ang) * rad;
            ClaimBuildingCell(bi, home.X, home.Y);
        }
    }
    home.Address = StreetAddress(b, b.DoorX, b.DoorY, home.GeneratedAddress);
    if (b.type == APARTMENT || n > 2) {
        const int floors = std::max(1, b.HeightM > 0 ? (int)std::lround(b.HeightM / METERS_PER_FLOOR) : APARTMENT_DEFAULT_FLOORS);
        const int perFloor = std::max(1, (n + floors - 1) / floors);
        home.Address += ", Apt " + std::to_string((k / perFloor + 1) * 100 + k % perFloor + 1);
    } else if (n == 2) {
        home.Address += k == 0 ? ", Unit A" : ", Unit B";
    }
    m_Homes.push_back(std::move(home));
    return (int)m_Homes.size() - 1;
}

void SimulationEngine::UpdateHomePointStats() {
    std::map<std::pair<long long, long long>, long> count;
    long best = 0;
    for (const Human& h : Humans) {
        if (h.HomeID < 0) continue;
        const auto key = std::make_pair(std::llround(h.HomeX * 10), std::llround(h.HomeY * 10));
        best = std::max(best, ++count[key]);
    }
    m_Stats.MaxPeoplePerHomePoint = best;
}

void SimulationEngine::BasePoint(const Human& h, double& x, double& y) const {
    const int shelter = h.ShelterBuildingID;
    if (shelter >= 0 && shelter != h.HomeBuildingID && shelter < (int)m_Buildings.size()) {
        x = m_Buildings[shelter].DoorX; y = m_Buildings[shelter].DoorY;
    } else {
        x = h.HomeX; y = h.HomeY;
    }
}
