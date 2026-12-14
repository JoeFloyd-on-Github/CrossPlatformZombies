#include "SimulationEngine.h"
#include "SimWorldLoader.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <array>
#include <map>
#include <queue>
#include <unordered_map>

// --- POWER: substations, street feeders, generators, street lights and lit homes ---
//
// Layout (LoadPower, fixed once the world has loaded):
//   - Substations come from the pack's OSM power layer (power=substation / plant). A pack without one gets
//     estimated substations: one per SUBSTATION_ESTIMATE_CELL_METERS square with enough buildings, on the road
//     node nearest the buildings' middle. OSM power lines are kept for drawing and join the substations at their ends.
//   - Feeders: every road node is fed by its nearest substation along the roads (multi-source Dijkstra). The tree
//     of shortest paths out of a substation splits at its first junction into branches, and each branch into
//     sections of FEEDER_SECTION_METERS of road distance, cut again by FEEDER_CELL_METERS map cells. A section is
//     fed through the one the road from the substation enters it by (Parent).
//   - Street lights every STREET_LIGHT_SPACING_METERS along each street; buildings take the feeder of the road
//     node nearest them. A 25 m cell grid records which feeder lights each stretch of street.
//
// Flow (FlowPower): while the grid is up (POWER_FAIL_DAYS after the outbreak) every feeder is live. Afterwards only
// generators feed it: each running generator with fuel energises what its cables reach (a substation: its first
// sections and, through power lines, the substations it is joined to; a feeder: that section), then outward
// section by section, nearest first, as long as the load fits its capacity. A section that doesn't fit is left
// dark with everything beyond it.
//
// Effects (UpdatePower, every POWER_UPDATE_SECONDS):
//   - Powered streets are lit at night: LightRange gives LIGHT_STREET_SIGHT_METERS there.
//   - Occupied, powered homes put some lights on at night (LIT_HOME_ON_SHARE of them), unless the people inside
//     know of zombies close by or have learned that drawing attention is deadly (NoiseAversion): then they turn
//     them off. Once the grid is down, lit windows stand out: wandering zombies within LIT_HOME_ATTRACT_METERS
//     head for them. Running generators are loud: zombies within GENERATOR_NOISE_METERS head for them too.
//   - Generators burn fuel by load; a dry one stops.

namespace {

// All "(x y, x y, ...)" runs of a WKT string, innermost parentheses: one per ring / line part.
std::vector<std::vector<std::pair<double, double>>> WktParts(const std::string& wkt) {
    std::vector<std::vector<std::pair<double, double>>> parts;
    size_t p = 0;
    while ((p = wkt.find('(', p)) != std::string::npos) {
        size_t q = p + 1;
        while (q < wkt.size() && wkt[q] == '(') { p = q; ++q; }
        const size_t end = wkt.find(')', q);
        if (end == std::string::npos) break;
        std::vector<std::pair<double, double>> pts;
        const char* s = wkt.c_str() + q;
        const char* e = wkt.c_str() + end;
        while (s < e) {
            char* next = nullptr;
            const double a = std::strtod(s, &next);
            if (next == s) { ++s; continue; }
            s = next;
            const double b = std::strtod(s, &next);
            if (next == s) break;
            s = next;
            pts.push_back({ a, b });
            while (s < e && (*s == ',' || *s == ' ')) ++s;
        }
        if (!pts.empty()) parts.push_back(std::move(pts));
        p = end + 1;
    }
    return parts;
}

unsigned Hash2(unsigned a, unsigned b) {
    unsigned h = a * 0x9E3779B1u ^ (b + 0x7F4A7C15u) * 0x85EBCA77u;
    h ^= h >> 15; h *= 0x2C1B3C6Du; h ^= h >> 12; h *= 0x297A2D39u; h ^= h >> 15;
    return h;
}

} // namespace

const char* SimulationEngine::GeneratorSizeName(int size) {
    static const char* names[] = { "Portable generator", "Trailer generator", "Power plant" };
    return size >= 0 && size < GENERATOR_SIZE_COUNT ? names[size] : "Generator";
}

namespace {
// The feeder of the street nearest (x, y), within CABLE_CONNECT_METERS; -1 if none.
int NearestFeeder(const PowerLayout& L, double x, double y) {
    int f = -1; double bd = 1e300;
    for (int dy = -2; dy <= 2; ++dy)
        for (int dx = -2; dx <= 2; ++dx) {
            const double px = x + dx * L.CellSize * 0.6, py = y + dy * L.CellSize * 0.6;
            const int c = L.FeederAt(px, py);
            if (c < 0) continue;
            const double d = std::hypot(px - x, py - y);
            if (d < bd && d <= CABLE_CONNECT_METERS) { bd = d; f = c; }
        }
    return f;
}
}

void SimulationEngine::LoadPower() {
    auto L = std::make_shared<PowerLayout>();
    const double R = m_Params.RadiusMeters;

    // ---- Substations and lines from the pack
    SimFeatureSource& source = GetFeatureSource();
    if (source.HasLayer(SimLayer::Power)) {
        source.ForEach(SimLayer::Power, [&](const std::string& wkt, const SimTags& tags) {
            const std::string& kind = tags["power"];
            auto parts = WktParts(wkt);
            if (parts.empty()) return;
            if (kind == "line" || kind == "minor_line" || kind == "cable") {
                for (auto& part : parts) {
                    std::vector<SimPoint> line;
                    for (auto& [lon, lat] : part) line.push_back(SimWorldLoader::GeoToMeters(lat, lon, m_Params));
                    if (line.size() >= 2) L->Lines.push_back(std::move(line));
                }
                return;
            }
            if (kind != "substation" && kind != "plant") return;
            double sx = 0, sy = 0; int n = 0;
            for (auto& [lon, lat] : parts[0]) { const SimPoint p = SimWorldLoader::GeoToMeters(lat, lon, m_Params); sx += p.x; sy += p.y; ++n; }
            if (!n) return;
            sx /= n; sy /= n;
            if (std::abs(sx) > R || std::abs(sy) > R) return;
            PowerSubstation s;
            s.X = (float)sx; s.Y = (float)sy; s.FromOsm = true;
            s.Name = !tags["name"].empty() ? tags["name"] : (kind == "plant" ? "Power plant" : "Substation");
            L->Substations.push_back(std::move(s));
        });
    }
    // ---- None in the data: estimate them from where the buildings are
    if (L->Substations.empty() && !m_Buildings.empty()) {
        L->Estimated = true;
        const double cell = SUBSTATION_ESTIMATE_CELL_METERS;
        const int n = (std::max)(1, (int)std::ceil(2 * R / cell));
        std::vector<double> sx((size_t)n * n, 0), sy((size_t)n * n, 0);
        std::vector<int> cnt((size_t)n * n, 0);
        for (const SimBuilding& b : m_Buildings) {
            const int cx = std::clamp((int)((b.CenterX + R) / cell), 0, n - 1), cy = std::clamp((int)((b.CenterY + R) / cell), 0, n - 1);
            sx[(size_t)cy * n + cx] += b.CenterX; sy[(size_t)cy * n + cx] += b.CenterY; cnt[(size_t)cy * n + cx]++;
        }
        for (int i = 0; i < n * n; ++i) {
            if (cnt[i] < SUBSTATION_ESTIMATE_MIN_BUILDINGS) continue;
            PowerSubstation s;
            s.X = (float)(sx[i] / cnt[i]); s.Y = (float)(sy[i] / cnt[i]);
            s.Name = "Substation " + std::to_string(L->Substations.size() + 1) + " (estimated)";
            L->Substations.push_back(std::move(s));
        }
    }
    // ---- Snap substations to the road network
    const int N = m_RoadGraph.Empty() ? 0 : (int)m_RoadGraph.NodeCount();
    for (PowerSubstation& s : L->Substations) {
        s.Node = N ? m_RoadGraph.NearestNode(s.X, s.Y, 1500.0) : -1;
        if (s.Node >= 0 && L->Estimated) { const SimPoint p = m_RoadGraph.NodePos(s.Node); s.X = (float)p.x; s.Y = (float)p.y; }
    }
    // ---- Substations joined by power lines (each end near a substation)
    auto nearestSub = [&](const SimPoint& p) {
        int best = -1; double bd = SUBSTATION_LINE_SNAP_METERS;
        for (int i = 0; i < (int)L->Substations.size(); ++i) {
            const double d = FastHypot(L->Substations[i].X - p.x, L->Substations[i].Y - p.y);
            if (d < bd) { bd = d; best = i; }
        }
        return best;
    };
    for (const auto& line : L->Lines) {
        const int a = nearestSub(line.front()), b = nearestSub(line.back());
        if (a < 0 || b < 0 || a == b) continue;
        auto link = [&](int x, int y) { auto& v = L->Substations[x].Linked; if (std::find(v.begin(), v.end(), y) == v.end()) v.push_back(y); };
        link(a, b); link(b, a);
    }

    // ---- Feeders: multi-source Dijkstra over the roads
    std::vector<float> dist((size_t)N, 1e30f);
    std::vector<int> sub((size_t)N, -1), branch((size_t)N, -1), nodeF((size_t)N, -1), pred((size_t)N, -1);
    {
        using QE = std::pair<float, int>;
        std::priority_queue<QE, std::vector<QE>, std::greater<QE>> pq;
        for (int i = 0; i < (int)L->Substations.size(); ++i) {
            const int nd = L->Substations[i].Node;
            if (nd < 0 || dist[nd] == 0.0f) continue;
            dist[nd] = 0.0f; sub[nd] = i; branch[nd] = -1;
            pq.push({ 0.0f, nd });
        }
        std::vector<char> root((size_t)N, 0);
        for (const auto& s : L->Substations) if (s.Node >= 0) root[s.Node] = 1;
        while (!pq.empty()) {
            const auto [d, u] = pq.top(); pq.pop();
            if (d > dist[u]) continue;
            m_RoadGraph.ForEachEdge(u, [&](int v, double len, const std::vector<SimPoint>&) {
                const float nd = d + (float)len;
                if (nd >= dist[v]) return;
                dist[v] = nd; sub[v] = sub[u]; branch[v] = root[u] ? v : branch[u]; pred[v] = u;
                pq.push({ nd, v });
            });
        }
    }
    // A section: one substation's branch, one band of road distance, one map cell (so a section is a few streets,
    // small enough for a generator to carry).
    std::map<std::array<int, 5>, int> feederOf;
    std::vector<double> fx, fy; std::vector<int> fn, nearest;
    for (int v = 0; v < N; ++v) {
        if (sub[v] < 0) continue;
        const int band = (int)(dist[v] / FEEDER_SECTION_METERS);
        const SimPoint p = m_RoadGraph.NodePos(v);
        const std::array<int, 5> k = branch[v] < 0 ? std::array<int, 5>{ sub[v], -1, 0, 0, 0 }
            : std::array<int, 5>{ sub[v], branch[v], band, (int)std::floor(p.x / FEEDER_CELL_METERS), (int)std::floor(p.y / FEEDER_CELL_METERS) };
        auto it = feederOf.find(k);
        int f;
        if (it == feederOf.end()) {
            f = (int)L->Feeders.size();
            feederOf[k] = f;
            PowerFeeder pf; pf.Substation = sub[v];
            L->Feeders.push_back(pf);
            fx.push_back(0); fy.push_back(0); fn.push_back(0); nearest.push_back(v);
        } else f = it->second;
        nodeF[v] = f;
        if (dist[v] < dist[nearest[f]]) nearest[f] = v;
        fx[f] += p.x; fy[f] += p.y; fn[f]++;
    }
    // Parents: the section the road from the substation comes in through (the one before the section's nearest
    // node). Distances fall towards the substation, so this is a tree rooted at each substation's own section.
    for (int f = 0; f < (int)L->Feeders.size(); ++f) {
        const int u = pred[nearest[f]];
        if (u < 0 || nodeF[u] < 0 || nodeF[u] == f) continue;
        L->Feeders[f].Parent = nodeF[u];
        L->Feeders[nodeF[u]].Children.push_back(f);
    }
    for (int f = 0; f < (int)L->Feeders.size(); ++f) {
        if (fn[f]) { L->Feeders[f].X = (float)(fx[f] / fn[f]); L->Feeders[f].Y = (float)(fy[f] / fn[f]); }
        std::sort(L->Feeders[f].Children.begin(), L->Feeders[f].Children.end());
    }

    // ---- Streets: feeder cells and street lights
    L->CellSize = 25.0; L->MinX = -R; L->MinY = -R;
    L->Cols = L->Rows = (std::max)(1, (int)std::ceil(2 * R / L->CellSize));
    L->CellFeeder.assign((size_t)L->Cols * L->Rows, -1);
    auto mark = [&](double x, double y, int f) {
        const int cx = (int)std::floor((x - L->MinX) / L->CellSize), cy = (int)std::floor((y - L->MinY) / L->CellSize);
        if (cx < 0 || cy < 0 || cx >= L->Cols || cy >= L->Rows) return;
        int& c = L->CellFeeder[(size_t)cy * L->Cols + cx];
        if (c < 0) c = f;
    };
    for (int u = 0; u < N; ++u) {
        m_RoadGraph.ForEachEdge(u, [&](int v, double, const std::vector<SimPoint>& pts) {
            if (v < u) return;   // Each street once
            const int f = dist[u] >= dist[v] ? nodeF[u] : nodeF[v];
            if (f < 0) return;
            double carry = Hash2((unsigned)u, (unsigned)v) % 1000 / 1000.0 * STREET_LIGHT_SPACING_METERS;   // Stagger the first pole
            for (size_t i = 0; i + 1 < pts.size(); ++i) {
                const SimPoint& a = pts[i]; const SimPoint& b = pts[i + 1];
                const double dx = b.x - a.x, dy = b.y - a.y, len = FastHypot(dx, dy);
                if (len < 1e-6) continue;
                const double ux = dx / len, uy = dy / len, nx = uy, ny = -ux;   // Right-hand side
                for (double s = 0; s < len; s += 8.0) {
                    const double x = a.x + ux * s, y = a.y + uy * s;
                    mark(x, y, f); mark(x + nx * 9, y + ny * 9, f); mark(x - nx * 9, y - ny * 9, f);
                }
                double s = STREET_LIGHT_SPACING_METERS - carry;
                for (; s < len; s += STREET_LIGHT_SPACING_METERS) {
                    const double x = a.x + ux * s + nx * STREET_LIGHT_OFFSET_METERS, y = a.y + uy * s + ny * STREET_LIGHT_OFFSET_METERS;
                    if (std::abs(x) > R || std::abs(y) > R) continue;
                    const int gi = GetGridIdx(x, y);
                    if (gi < 0 || WorldGrid[gi].BuildingRefID >= 0 || WorldGrid[gi].Terrain == WATER) continue;
                    StreetLight sl;
                    sl.X = (float)x; sl.Y = (float)y; sl.Yaw = (float)std::atan2(-ny, -nx); sl.Feeder = f;
                    L->Lights.push_back(sl);
                    L->Feeders[f].Lights++;
                    L->Feeders[f].LoadKW += (float)STREET_LIGHT_KW;
                }
                carry = len - (s - STREET_LIGHT_SPACING_METERS);
                if (carry < 0) carry = 0;
            }
        });
    }

    // ---- Buildings onto feeders
    m_BuildingFeeder.assign(m_Buildings.size(), -1);
    for (size_t i = 0; i < m_Buildings.size(); ++i) {
        const SimBuilding& b = m_Buildings[i];
        const int nd = N ? m_RoadGraph.NearestNode(b.DoorX != 0 || b.DoorY != 0 ? b.DoorX : b.CenterX, b.DoorX != 0 || b.DoorY != 0 ? b.DoorY : b.CenterY, 250.0) : -1;
        const int f = nd >= 0 ? nodeF[nd] : -1;
        m_BuildingFeeder[i] = f;
        if (f < 0) continue;
        L->Feeders[f].LoadKW += (float)BuildingLoadKW((int)i);
        L->Feeders[f].Buildings++;
    }
    m_DataNotes.push_back("Power: " + std::to_string(L->Substations.size()) + (L->Estimated ? " estimated substations" : " substations (OSM)") +
                          ", " + std::to_string(L->Lines.size()) + " power lines, " + std::to_string(L->Feeders.size()) + " street sections, " +
                          std::to_string(L->Lights.size()) + " street lights");
    m_PowerLayout = L;
    m_FeederPowered.assign(L->Feeders.size(), 1);
    m_BuildingLights.assign(m_Buildings.size(), 0);
    m_DirectPowered.assign(m_Buildings.size(), 0);
    // Generators loaded from a save: their street cables find their sections again from where they end (the layout
    // is rebuilt on every load, and its sections may differ between versions).
    for (SimGenerator& g : m_Generators)
        for (auto& l : g.Links) if (l.Feeder >= 0) l.Feeder = NearestFeeder(*L, l.X, l.Y);
    m_PowerTimer = POWER_UPDATE_SECONDS;   // Work out lights at the first step
    m_PowerChanged = true;
    // ...and cables to anything that no longer exists are dropped.
    for (SimGenerator& g : m_Generators)
        g.Links.erase(std::remove_if(g.Links.begin(), g.Links.end(), [&](const SimGenerator::Link& l) {
            return l.Feeder >= (int)L->Feeders.size() || l.Substation >= (int)L->Substations.size()
                || (l.Feeder < 0 && l.Substation < 0 && l.Building < 0); }), g.Links.end());
    FlowPower();
}

double SimulationEngine::BuildingLoadKW(int bi) const {
    const SimBuilding& b = m_Buildings[bi];
    return b.HouseholdCapacity > 0 ? HOME_LOAD_KW * b.HouseholdCapacity
                                   : (std::min)(OTHER_LOAD_MAX_KW, (std::max)(0.5, b.Area * OTHER_LOAD_KW_PER_M2));
}

void SimulationEngine::FlowPower() {
    const PowerLayout* L = m_PowerLayout.get();
    if (!L) return;
    const size_t F = L->Feeders.size();
    std::vector<unsigned char> powered(F, 0);
    std::vector<unsigned char> direct(m_Buildings.size(), 0);
    // Buildings cabled straight to a generator come first (a small generator runs one house).
    for (SimGenerator& g : m_Generators) {
        g.LoadKW = 0; g.Powered.clear();
        if (!g.Running || g.FuelHours <= 0) continue;
        for (const auto& link : g.Links) {
            const int b = link.Building;
            if (b < 0 || b >= (int)m_Buildings.size() || direct[b]) continue;
            const double kw = BuildingLoadKW(b);
            if (g.LoadKW + kw > g.CapacityKW) continue;
            direct[b] = 1;
            g.LoadKW += (float)kw;
        }
    }
    if (direct != m_DirectPowered) { m_DirectPowered.swap(direct); m_PowerChanged = true; }
    if (m_PowerUp) {
        std::fill(powered.begin(), powered.end(), 1);
        for (SimGenerator& g : m_Generators) g.LoadKW = 0;   // The grid carries the load
    } else {
        for (SimGenerator& g : m_Generators) {
            if (!g.Running || g.FuelHours <= 0) continue;
            std::vector<int> queue;
            std::vector<char> subSeen(L->Substations.size(), 0);
            for (const auto& link : g.Links) {
                if (link.Feeder >= 0) queue.push_back(link.Feeder);
                if (link.Substation >= 0) {
                    // This substation and those joined to it by power lines.
                    std::vector<int> subs = { link.Substation };
                    subSeen[link.Substation] = 1;
                    for (size_t k = 0; k < subs.size(); ++k)
                        for (int o : L->Substations[subs[k]].Linked) if (!subSeen[o]) { subSeen[o] = 1; subs.push_back(o); }
                    for (int s : subs)
                        for (int f = 0; f < (int)F; ++f) if (L->Feeders[f].Substation == s && L->Feeders[f].Parent < 0) queue.push_back(f);
                }
            }
            for (size_t k = 0; k < queue.size(); ++k) {
                const int f = queue[k];
                if (f < 0 || f >= (int)F || powered[f]) continue;
                const float load = L->Feeders[f].LoadKW;
                if (g.LoadKW + load > g.CapacityKW) continue;   // Doesn't fit: dark, and everything beyond it
                powered[f] = 1;
                g.LoadKW += load;
                g.Powered.push_back(f);
                for (int c : L->Feeders[f].Children) queue.push_back(c);
            }
        }
    }
    if (powered != m_FeederPowered) { m_FeederPowered.swap(powered); m_PowerChanged = true; }
}

void SimulationEngine::UpdatePower(double dt) {
    if (!m_PowerLayout) return;
    // Fuel
    for (SimGenerator& g : m_Generators) {
        if (!g.Running || g.FuelHours <= 0) continue;
        const double frac = g.CapacityKW > 0 ? std::clamp((double)g.LoadKW / g.CapacityKW, 0.0, 1.0) : 0.0;
        g.FuelHours -= (float)(dt / 3600.0 * (GENERATOR_MIN_FUEL_FRACTION + (1.0 - GENERATOR_MIN_FUEL_FRACTION) * frac));
        if (g.FuelHours <= 0) { g.FuelHours = 0; m_PowerChanged = true; }
    }
    m_PowerTimer += dt;
    if (m_PowerTimer < POWER_UPDATE_SECONDS) return;
    m_PowerTimer = 0.0;
    FlowPower();

    // ---- Lit homes
    const PowerLayout& L = *m_PowerLayout;
    const bool night = m_SunAltitudeDeg < 0.0;
    const double R = m_Params.RadiusMeters, zc = 50.0;
    const int zn = (std::max)(1, (int)std::ceil(2 * R / zc));
    std::vector<unsigned char> zombieNear;
    if (night) {
        zombieNear.assign((size_t)zn * zn, 0);
        for (const Zombie& z : Zombies) {
            if (!z.IsActive) continue;
            const int cx = std::clamp((int)((z.X + R) / zc), 0, zn - 1), cy = std::clamp((int)((z.Y + R) / zc), 0, zn - 1);
            zombieNear[(size_t)cy * zn + cx] = 1;
        }
    }
    // Buildings whose occupants have learned to keep dark.
    std::vector<unsigned char> cautious(m_Buildings.size(), 0);
    if (night)
        for (const Human& h : Humans) {
            if (!h.IsActive || h.NoiseAversion < LIGHTS_OFF_AVERSION) continue;
            const int gi = GetGridIdx(h.X, h.Y);
            const int b = gi >= 0 ? WorldGrid[gi].BuildingRefID : -1;
            if (b >= 0) cautious[b] = 1;
        }
    const int reach = (int)std::ceil(LIGHTS_OFF_ZOMBIE_METERS / zc);
    const unsigned day = (unsigned)std::floor(m_Params.TotalSimDays);
    std::vector<unsigned char> lights(m_Buildings.size(), 0);
    for (size_t i = 0; i < m_Buildings.size(); ++i) {
        const int f = m_BuildingFeeder[i];
        const bool onDirect = i < m_DirectPowered.size() && m_DirectPowered[i];
        if (!onDirect && (f < 0 || !m_FeederPowered[f])) continue;
        const SimBuilding& b = m_Buildings[i];
        if (b.IsDestroyed) continue;
        unsigned char flags = BUILDING_POWERED;
        if (night && b.CurrentOccupants > 0 && !cautious[i] && (Hash2((unsigned)i, day) % 1000) < LIT_HOME_ON_SHARE * 1000) {
            bool near = false;
            const int cx = std::clamp((int)((b.CenterX + R) / zc), 0, zn - 1), cy = std::clamp((int)((b.CenterY + R) / zc), 0, zn - 1);
            for (int y = (std::max)(0, cy - reach); y <= (std::min)(zn - 1, cy + reach) && !near; ++y)
                for (int x = (std::max)(0, cx - reach); x <= (std::min)(zn - 1, cx + reach); ++x)
                    if (zombieNear[(size_t)y * zn + x]) { near = true; break; }
            if (!near) flags |= BUILDING_LIGHTS_ON;
        }
        lights[i] = flags;
    }
    if (lights != m_BuildingLights) { m_BuildingLights.swap(lights); m_PowerChanged = true; }

    // ---- What draws wandering zombies: lit windows in a blacked-out town, and running generators
    struct Lure { float X, Y, R; };
    std::vector<Lure> lures;
    if (night && !m_PowerUp)
        for (size_t i = 0; i < m_Buildings.size(); ++i)
            if (m_BuildingLights[i] & BUILDING_LIGHTS_ON) lures.push_back({ (float)m_Buildings[i].DoorX, (float)m_Buildings[i].DoorY, (float)LIT_HOME_ATTRACT_METERS });
    for (const SimGenerator& g : m_Generators)
        if (g.Running && g.FuelHours > 0) lures.push_back({ g.X, g.Y, (float)GENERATOR_NOISE_METERS[std::min<int>(g.Size, 2)] });
    if (lures.empty()) return;
    const double lc = 100.0;
    const int ln = (std::max)(1, (int)std::ceil(2 * R / lc));
    std::unordered_map<int, std::vector<int>> cells;
    for (int k = 0; k < (int)lures.size(); ++k) {
        const int cx = std::clamp((int)((lures[k].X + R) / lc), 0, ln - 1), cy = std::clamp((int)((lures[k].Y + R) / lc), 0, ln - 1);
        cells[cy * ln + cx].push_back(k);
    }
    const int lr = (int)std::ceil((std::max)(LIT_HOME_ATTRACT_METERS, GENERATOR_NOISE_METERS[2]) / lc);
    for (Zombie& z : Zombies) {
        if (!z.IsActive || z.State != Z_WANDERING) continue;
        const int cx = std::clamp((int)((z.X + R) / lc), 0, ln - 1), cy = std::clamp((int)((z.Y + R) / lc), 0, ln - 1);
        int best = -1; double bd = 1e300;
        for (int y = (std::max)(0, cy - lr); y <= (std::min)(ln - 1, cy + lr); ++y)
            for (int x = (std::max)(0, cx - lr); x <= (std::min)(ln - 1, cx + lr); ++x) {
                auto it = cells.find(y * ln + x);
                if (it == cells.end()) continue;
                for (int k : it->second) {
                    const double d = FastHypot(lures[k].X - z.X, lures[k].Y - z.Y);
                    if (d < lures[k].R * (m_Params.UseDecayWeakens ? (std::max)(0.0, 1.0 - z.Degradation) : 1.0) && d < bd) { bd = d; best = k; }
                }
            }
        if (best < 0) continue;
        z.State = Z_FOLLOWING;
        z.FollowingSound = true;
        z.TargetHumanID = -1;
        z.LastSeenX = lures[best].X; z.LastSeenY = lures[best].Y;
        z.WaitTimer = LIGHT_ATTRACT_FOLLOW_SECONDS;
    }
}

// ---------------------------------------------------------------- Generators

int SimulationEngine::AddGenerator(double x, double y, int size) {
    PriorityLock lock(*this);
    SimGenerator g;
    g.ID = (int)m_Generators.size();
    g.Size = (unsigned char)std::clamp(size, 0, (int)GENERATOR_SIZE_COUNT - 1);
    g.X = (float)x; g.Y = (float)y;
    g.CapacityKW = (float)GENERATOR_CAPACITY_KW[g.Size];
    g.FuelHours = (float)GENERATOR_FUEL_HOURS[g.Size];
    m_Generators.push_back(g);
    FlowPower();
    m_PowerChanged = true;
    PublishSnapshot();
    return g.ID;
}

bool SimulationEngine::RemoveGenerator(int id) {
    PriorityLock lock(*this);
    if (id < 0 || id >= (int)m_Generators.size()) return false;
    m_Generators.erase(m_Generators.begin() + id);
    for (int i = 0; i < (int)m_Generators.size(); ++i) m_Generators[i].ID = i;
    FlowPower();
    m_PowerChanged = true;
    PublishSnapshot();
    return true;
}

bool SimulationEngine::ConnectGenerator(int id, double x, double y, std::string* why) {
    PriorityLock lock(*this);
    if (id < 0 || id >= (int)m_Generators.size() || !m_PowerLayout) { if (why) *why = "No such generator"; return false; }
    const PowerLayout& L = *m_PowerLayout;
    SimGenerator::Link link;
    link.X = (float)x; link.Y = (float)y;
    const int s = SubstationNear(x, y, CABLE_CONNECT_METERS * 1.5);
    const int gi = GetGridIdx(x, y);
    const int bAt = gi >= 0 ? WorldGrid[gi].BuildingRefID : -1;
    if (bAt >= 0 && !m_Buildings[bAt].IsDestroyed) { link.Building = bAt; link.X = (float)m_Buildings[bAt].CenterX; link.Y = (float)m_Buildings[bAt].CenterY; }
    else if (s >= 0) { link.Substation = s; link.X = L.Substations[s].X; link.Y = L.Substations[s].Y; }
    else {
        const int f = NearestFeeder(L, x, y);
        if (f < 0) { if (why) *why = "Nothing to connect to there: end the cable on a street, a building or a substation"; return false; }
        link.Feeder = f;
    }
    for (const auto& l : m_Generators[id].Links)
        if (l.Feeder == link.Feeder && l.Substation == link.Substation && l.Building == link.Building) { if (why) *why = "Already connected there"; return false; }
    m_Generators[id].Links.push_back(link);
    FlowPower();
    m_PowerTimer = POWER_UPDATE_SECONDS;   // Lights follow at the next step
    m_PowerChanged = true;
    PublishSnapshot();
    return true;
}

bool SimulationEngine::DisconnectGenerator(int id) {
    PriorityLock lock(*this);
    if (id < 0 || id >= (int)m_Generators.size()) return false;
    m_Generators[id].Links.clear();
    FlowPower();
    m_PowerTimer = POWER_UPDATE_SECONDS;
    m_PowerChanged = true;
    PublishSnapshot();
    return true;
}

bool SimulationEngine::RefuelGenerator(int id) {
    PriorityLock lock(*this);
    if (id < 0 || id >= (int)m_Generators.size()) return false;
    m_Generators[id].FuelHours = (float)GENERATOR_FUEL_HOURS[m_Generators[id].Size];
    FlowPower();
    m_PowerTimer = POWER_UPDATE_SECONDS;
    m_PowerChanged = true;
    PublishSnapshot();
    return true;
}

bool SimulationEngine::SetGeneratorRunning(int id, bool on) {
    PriorityLock lock(*this);
    if (id < 0 || id >= (int)m_Generators.size()) return false;
    m_Generators[id].Running = on;
    FlowPower();
    m_PowerTimer = POWER_UPDATE_SECONDS;
    m_PowerChanged = true;
    PublishSnapshot();
    return true;
}

int SimulationEngine::GeneratorNear(double x, double y, double radius) const {
    int best = -1; double bd = radius;
    for (int i = 0; i < (int)m_Generators.size(); ++i) {
        const double d = FastHypot(m_Generators[i].X - x, m_Generators[i].Y - y);
        if (d < bd) { bd = d; best = i; }
    }
    return best;
}

int SimulationEngine::SubstationNear(double x, double y, double radius) const {
    if (!m_PowerLayout) return -1;
    int best = -1; double bd = radius;
    for (int i = 0; i < (int)m_PowerLayout->Substations.size(); ++i) {
        const double d = FastHypot(m_PowerLayout->Substations[i].X - x, m_PowerLayout->Substations[i].Y - y);
        if (d < bd) { bd = d; best = i; }
    }
    return best;
}

void SimulationEngine::SerializePower(SimArchive& ar, bool loading) {
    if (!loading) {
        ar << (std::uint64_t)m_Generators.size();
        for (const SimGenerator& g : m_Generators) {
            ar << (int)g.Size << g.X << g.Y << g.FuelHours << g.Running << (std::uint64_t)g.Links.size();
            for (const auto& l : g.Links) ar << l.Feeder << l.Substation << l.Building << l.X << l.Y;
        }
        return;
    }
    std::uint64_t n = 0;
    ar >> n;
    m_Generators.assign((size_t)n, SimGenerator());
    for (size_t i = 0; i < m_Generators.size(); ++i) {
        SimGenerator& g = m_Generators[i];
        int size = 0; std::uint64_t nl = 0;
        ar >> size >> g.X >> g.Y >> g.FuelHours >> g.Running >> nl;
        g.ID = (int)i;
        g.Size = (unsigned char)std::clamp(size, 0, (int)GENERATOR_SIZE_COUNT - 1);
        g.CapacityKW = (float)GENERATOR_CAPACITY_KW[g.Size];
        g.Links.resize((size_t)nl);
        for (auto& l : g.Links) ar >> l.Feeder >> l.Substation >> l.Building >> l.X >> l.Y;
    }
}
