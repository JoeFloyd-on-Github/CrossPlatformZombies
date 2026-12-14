#include "SimulationEngine.h"
#include <cmath>
#include <iomanip>
#include <sstream>
#include <algorithm>
#include <set>   
#include <mutex>
#include <cstdio>
#include <unordered_map>

double SimulationEngine::GetDistance(double x1, double y1, double x2, double y2) {
    return FastHypot(x2 - x1, y2 - y1);
}

void SimulationEngine::ConvertXYToLatLon(double x, double y, double& outLat, double& outLon) {
    double dLat = y / EARTH_RADIUS;
    double dLon = x / (EARTH_RADIUS * std::cos(m_Params.CenterLat * 3.14159 / 180.0));
    outLat = m_Params.CenterLat + (dLat * 180.0 / 3.14159);
    outLon = m_Params.CenterLon + (dLon * 180.0 / 3.14159);
}

void SimulationEngine::BuildIntersectionCache() {
    m_Intersections.clear();
    std::map<std::string, std::set<std::string>> pointMap;
    std::map<std::string, std::pair<double, double>> coordMap;
    auto makeKey = [](double x, double y) {
        std::stringstream ss;
        ss << (int)x << "_" << (int)y; return ss.str();
        };
    for (const auto& r : m_Roads) {
        if (r.name.empty()) continue;
        for (const auto& p : r.geometry) {
            std::string k = makeKey(p.x, p.y);
            pointMap[k].insert(r.name);
            coordMap[k] = { p.x, p.y };
        }
    }
    for (const auto& kv : pointMap) {
        if (kv.second.size() >= 2) {
            SimIntersection inter;
            inter.X = coordMap[kv.first].first; inter.Y = coordMap[kv.first].second;
            auto it = kv.second.begin();
            inter.Road1 = *it; std::advance(it, 1); inter.Road2 = *it;
            m_Intersections.push_back(inter);
        }
    }
    // Spatial index: a new combat encounter looks up its nearest named intersection, and a linear scan of
    // every intersection per encounter took seconds per step when thousands of fights started at once.
    m_IntersectionGrid.Reset(250.0);
    for (int i = 0; i < (int)m_Intersections.size(); ++i) m_IntersectionGrid.Insert(i, m_Intersections[i].X, m_Intersections[i].Y);
    m_IntersectionGrid.Finalize();
}

std::string SimulationEngine::FindNearestIntersection(double x, double y) {
    if (m_Intersections.empty()) return "Unknown Area";
    double minD = 1e9;
    const SimIntersection* best = nullptr;
    m_IntersectionGrid.ForEachNear(x, y, 500.0, [&](int k) {
        const SimIntersection& i = m_Intersections[k];
        double d = GetDistance(x, y, i.X, i.Y);
        if (d < minD) { minD = d; best = &i; }
    });
    if (best && minD < 500.0) return best->Road1 + " & " + best->Road2;
    return "Wilderness";
}

// Roads with at least one point inside the world square; spawning samples only from these.
void SimulationEngine::BuildSpawnRoadList() {
    m_SpawnRoads.clear();
    const double r = m_Params.RadiusMeters;
    for (int i = 0; i < (int)m_Roads.size(); ++i) {
        const auto& g = m_Roads[i].geometry;
        if (g.size() < 2) continue;
        for (const auto& p : g)
            if (std::abs(p.x) <= r && std::abs(p.y) <= r) { m_SpawnRoads.push_back(i); break; }
    }
}

// Picks a random point on a random road inside the world. Uses the engine's seeded rng: std::rand()
// was never seeded (same spawns every run) and its RAND_MAX of 32767 meant only the first 32768 of
// ~200k roads could ever be chosen, so everyone spawned on a small slice of the map.
void SimulationEngine::SpawnEntityOnRoad(double radius, double& outX, double& outY, double& outDirX, double& outDirY) {
    std::uniform_real_distribution<double> unit(0.0, 1.0);
    if (!m_SpawnRoads.empty()) {
        std::uniform_int_distribution<size_t> pickRoad(0, m_SpawnRoads.size() - 1);
        for (int attempt = 0; attempt < 50; ++attempt) {
            const SimRoad& road = m_Roads[m_SpawnRoads[pickRoad(rng)]];
            std::uniform_int_distribution<size_t> pickSeg(0, road.geometry.size() - 2);
            size_t segIdx = pickSeg(rng);
            SimPoint p1 = road.geometry[segIdx]; SimPoint p2 = road.geometry[segIdx + 1];
            double t = unit(rng);
            double x = p1.x + t * (p2.x - p1.x), y = p1.y + t * (p2.y - p1.y);
            if (std::abs(x) > radius || std::abs(y) > radius) continue;  // Segment leaves the world here

            outX = x; outY = y;
            double len = FastHypot(p2.x - p1.x, p2.y - p1.y);
            if (len > 0) {
                outDirX = (p2.x - p1.x) / len;
                outDirY = (p2.y - p1.y) / len;
                if (unit(rng) < 0.5) { outDirX = -outDirX; outDirY = -outDirY; }
            }
            else { outDirX = 1.0; outDirY = 0.0; }
            return;
        }
    }
    std::uniform_real_distribution<double> d(-radius, radius);
    outX = d(rng); outY = d(rng);
    double ang = unit(rng) * 2.0 * PI;
    outDirX = std::cos(ang);
    outDirY = std::sin(ang);
}

void SimulationEngine::UpdateGridGeometry() {
    m_GridSide = WorldGrid.empty() ? 0 : (int)std::lround(std::sqrt((double)WorldGrid.size()));
    m_GridInvCell = m_GridSide > 0 ? m_GridSide / (m_Params.RadiusMeters * 2.0) : 0.0;
}

int SimulationEngine::GetGridIdx(double x, double y) const {
    // Side and cell size are cached when the grid is (re)built (UpdateGridGeometry); this runs millions of times a step.
    if (m_GridSide <= 0) return -1;
    const int gx = (int)((x + m_Params.RadiusMeters) * m_GridInvCell);
    const int gy = (int)((y + m_Params.RadiusMeters) * m_GridInvCell);
    if (gx < 0 || gx >= m_GridSide || gy < 0 || gy >= m_GridSide) return -1;
    return gy * m_GridSide + gx;
}

double SimulationEngine::GetTerrainSpeed(int idx, bool isZombie) {
    if (idx < 0 || idx >= WorldGrid.size()) return isZombie ?
        m_Params.Config.ZombieSpeedMPS : m_Params.Config.HumanSpeedMPS;
    const GridNode& n = WorldGrid[idx];
    double speed = isZombie ? m_Params.Config.ZombieSpeedMPS : m_Params.Config.HumanSpeedMPS;
    if (n.IsRoad) return speed;
    if (IsRubble(n)) return speed * RUBBLE_SPEED_FACTOR;   // Climbing over a ruin (UseRuins)
    if (n.IsWater || n.Terrain == WATER) return speed * HUMAN_SWIM_SPEED_FRACTION;  // Swimming / wading
    if (n.Terrain == FOREST) return speed * (isZombie ? m_Params.Config.SpeedMult_Tree_Zombie : m_Params.Config.SpeedMult_Tree_Human);
    return speed * (isZombie ? m_Params.Config.SpeedMult_Field_Zombie : m_Params.Config.SpeedMult_Field_Human);
}

double SimulationEngine::GetDetectionRange(bool isZombie, int idx) {
    bool inTree = (idx >= 0 && idx < WorldGrid.size() && WorldGrid[idx].Terrain == FOREST);
    if (isZombie) return inTree ? m_Params.Config.ZombieDetect_Tree : m_Params.Config.ZombieDetect_Open;
    bool isNight = (m_Params.CurrentTimeOfDay < 6.0 || m_Params.CurrentTimeOfDay > 20.0);
    if (inTree) return isNight ? m_Params.Config.HumanDetect_Tree_Night : m_Params.Config.HumanDetect_Tree_Day;
    return isNight ? m_Params.Config.HumanDetect_Open_Night : m_Params.Config.HumanDetect_Open_Day;
}

double SimulationEngine::GetTerrainEffort(int idx) const {
    if (idx < 0 || idx >= (int)WorldGrid.size()) return TERRAIN_EFFORT_OPEN;
    const GridNode& n = WorldGrid[idx];
    if (n.IsRoad) return TERRAIN_EFFORT_ROAD;               // Roads (including bridges over water)
    if (n.IsWater || n.Terrain == WATER) return TERRAIN_EFFORT_WATER;

    double effort = TERRAIN_EFFORT_OPEN + TERRAIN_EFFORT_PER_VEGETATION * n.VegetationDensity;
    if (IsRubble(n)) effort *= RUBBLE_EFFORT_FACTOR;
    if (n.Terrain == WETLAND) effort += TERRAIN_EFFORT_WETLAND_EXTRA;
    else if (n.Terrain == SAND) effort += TERRAIN_EFFORT_SAND_EXTRA;
    else if (n.Terrain == ROCK) effort += TERRAIN_EFFORT_ROCK_EXTRA;

    // Slope from neighbouring cell elevations (all zero until an elevation source is loaded).
    const int gs = m_GridSide;
    const double cell = 1.0 / m_GridInvCell;
    const int gx = idx % gs, gy = idx / gs;
    if (gx > 0 && gx < gs - 1 && gy > 0 && gy < gs - 1) {
        double dzdx = (WorldGrid[idx + 1].Elevation - WorldGrid[idx - 1].Elevation) / (2.0 * cell);
        double dzdy = (WorldGrid[idx + gs].Elevation - WorldGrid[idx - gs].Elevation) / (2.0 * cell);
        effort *= 1.0 + TERRAIN_EFFORT_PER_GRADE * FastHypot(dzdx, dzdy);
    }
    return (std::min)(effort, TERRAIN_EFFORT_WATER);
}

std::pair<double, double> SimulationEngine::GetSmartRoadDir(double currX, double currY, double dx, double dy, const std::deque<SimPoint>& hist, std::mt19937& rng) {
    int cx = GetGridIdx(currX, currY);
    if (cx == -1) return { 0, 0 };
    double gridSize = std::sqrt((double)WorldGrid.size());
    double cellSize = (m_Params.RadiusMeters * 2.0) / gridSize;
    int gY = cx / (int)gridSize; int gX = cx % (int)gridSize;
    struct Candidate { double x, y, dot; };
    std::vector<Candidate> candidates;
    double hCX = currX, hCY = currY;
    if (!hist.empty()) {
        double sumX = 0, sumY = 0;
        for (const auto& p : hist) {
            sumX += p.x; sumY += p.y;
        }
        hCX = sumX / hist.size(); hCY = sumY / hist.size();
    }
    for (int ny = gY - 1; ny <= gY + 1; ny++) {
        for (int nx = gX - 1; nx <= gX + 1; nx++) {
            if (nx < 0 || ny < 0 || nx >= gridSize || ny >= gridSize) continue;
            if (nx == gX && ny == gY) continue;
            if (WorldGrid[ny * (int)gridSize + nx].IsRoad) {
                double centerWx = (nx * cellSize) - m_Params.RadiusMeters + (cellSize / 2.0);
                double centerWy = m_Params.RadiusMeters - (ny * cellSize) - (cellSize / 2.0);
                double vx = centerWx - currX;
                double vy = centerWy - currY;
                double len = FastHypot(vx, vy);
                if (len > 0.001) {
                    vx /= len;
                    vy /= len;
                    double d = vx * dx + vy * dy;
                    double backX = hCX - currX;
                    double backY = hCY - currY;
                    double backLen = FastHypot(backX, backY);
                    bool isBacktracking = (backLen > 1.0) && ((vx * (backX / backLen) + vy * (backY / backLen)) > 0.5);
                    if (d > -0.1 && !isBacktracking) candidates.push_back({ vx, vy, d });
                }
            }
        }
    }
    if (candidates.empty()) return { 0,0 };
    std::sort(candidates.begin(), candidates.end(), [](const Candidate& a, const Candidate& b) { return a.dot > b.dot; });
    if (candidates.size() > 1) {
        std::uniform_int_distribution<int> dist100(0, 100);
        if (dist100(rng) > 75) {
            std::uniform_int_distribution<int> distRest(1, (int)candidates.size() - 1);
            return { candidates[distRest(rng)].x, candidates[distRest(rng)].y };
        }
    }
    return { candidates[0].x, candidates[0].y };
}

SimStats SimulationEngine::GetGlobalStats() {
    PriorityLock lock(*this);
    m_Stats.TotalHumans = 0; for (const auto& h : Humans) if (h.IsActive) m_Stats.TotalHumans++;
    m_Stats.TotalZombies = 0; for (const auto& z : Zombies) if (z.IsActive) m_Stats.TotalZombies++;
    m_Stats.TotalBuildings = (long)m_Buildings.size();
    long destroyed = 0;
    for (const auto& b : m_Buildings) if (b.IsDestroyed) destroyed++;
    m_Stats.BuildingsDestroyed = destroyed;
    m_Stats.SimTime = m_Params.CurrentTimeOfDay;
    return m_Stats;
}

// FIXED: Restored Legacy Method for MainFrm.cpp
void SimulationEngine::GetEntitiesInRect(double minX, double minY, double maxX, double maxY, std::vector<Human>& outHumans, std::vector<Zombie>& outZombies, size_t maxResults) {
    PriorityLock lock(*this);
    outHumans.clear(); outZombies.clear();
    for (const auto& h : Humans) {
        if (outHumans.size() >= maxResults) break;
        if (h.IsActive && h.X >= minX && h.X <= maxX && h.Y >= minY && h.Y <= maxY)
            outHumans.push_back(h);
    }
    for (const auto& z : Zombies) {
        if (outHumans.size() + outZombies.size() >= maxResults) break;
        if (z.IsActive && z.X >= minX && z.X <= maxX && z.Y >= minY && z.Y <= maxY)
            outZombies.push_back(z);
    }
}

std::string SimulationEngine::GetDescriptionAt(double x, double y, double radius) {
    if (!m_bIsReady) return "";
    PriorityLock lock(*this);
    std::stringstream ss;
    ss << std::fixed << std::setprecision(1);
    for (const auto& z : Zombies) {
        if (z.IsActive && GetDistance(z.X, z.Y, x, y) < radius) {
            ss << "ZOMBIE " << z.ID << " HP:" << (int)z.Health << "\n";
            return ss.str();
        }
    }
    for (const auto& h : Humans) {
        if (h.IsActive && GetDistance(h.X, h.Y, x, y) < radius) {
            ss << "HUMAN " << h.ID << "\n";
            return ss.str();
        }
    }
    return "";
}

bool SimulationEngine::RectOverlap(double r1MinX, double r1MinY, double r1MaxX, double r1MaxY,
    double r2MinX, double r2MinY, double r2MaxX, double r2MaxY) {
    return !(r1MaxX < r2MinX || r1MinX > r2MaxX || r1MaxY < r2MinY || r1MinY > r2MaxY);
}

// What a person is heading for (for the selection panel) and where it is; false if they aren't going anywhere.
bool SimulationEngine::DescribeDestination(const Human& h, std::string& what, double& x, double& y) const {
    auto person = [&](int id) { return id >= 0 && id < (int)Humans.size() ? DisplayName(Humans[id]) : std::string("someone"); };
    if (h.Evasion == EVADE_RUN_TO_SHELTER || h.Evasion == EVADE_TO_BUILDING) {
        if (h.ShelterTarget >= 0 && h.ShelterTarget < (int)m_Buildings.size()) {
            const SimBuilding& b = m_Buildings[h.ShelterTarget];
            what = "Running for shelter (building " + std::to_string(b.ID) + ")"; x = b.DoorX; y = b.DoorY; return true;
        }
    }
    switch (h.Goal) {
    case GOAL_GO_HOME:
    case GOAL_GO_SHELTER: {
        BasePoint(h, x, y);
        const bool home = h.ShelterBuildingID < 0 || h.ShelterBuildingID == h.HomeBuildingID;
        if (!home) what = "Group shelter (building " + std::to_string(h.ShelterBuildingID) + ")";
        else if (h.HomeID >= 0 && h.HomeID < (int)m_Homes.size()) what = "Home, " + m_Homes[h.HomeID].Address;
        else what = "Home";
        return true;
    }
    case GOAL_TO_CACHE: {
        x = h.GoalX; y = h.GoalY;
        what = "Group cache";
        return true;
    }
    case GOAL_SCAVENGE: {
        x = h.GoalX; y = h.GoalY;
        const int b = IntactBuildingAt(x, y);
        what = b >= 0 ? "Scavenging at building " + std::to_string(m_Buildings[b].ID) : "Scavenging";
        return true;
    }
    case GOAL_FIND_FAMILY:
        if (h.GoalHumanID >= 0 && h.GoalHumanID < (int)Humans.size()) {
            const Human& o = Humans[h.GoalHumanID];
            const bool known = CommsUp() || h.KnownForID != h.GoalHumanID;
            x = known ? o.X : h.KnownX; y = known ? o.Y : h.KnownY;
            what = "Looking for " + person(h.GoalHumanID) + (known ? "" : " (last seen there)");
            return true;
        }
        what = "Looking for family"; return false;
    case GOAL_FOLLOW:
        if (h.GoalHumanID >= 0 && h.GoalHumanID < (int)Humans.size()) {
            x = Humans[h.GoalHumanID].X; y = Humans[h.GoalHumanID].Y;
            what = "Following " + person(h.GoalHumanID); return true;
        }
        what = "Following"; return false;
    case GOAL_AT_HOME: what = (h.ShelterBuildingID >= 0 && h.ShelterBuildingID != h.HomeBuildingID) ? "Staying at the group shelter" : "Staying at home"; return false;
    case GOAL_WAIT: what = "Waiting to be collected"; return false;
    default: what = "None (wandering)"; return false;
    }
}

// Metres still to walk to (x, y): along the planned route when it leads there, else straight.
double SimulationEngine::RemainingDistance(const Human& h, double x, double y) const {
    const double straight = FastHypot(x - h.X, y - h.Y);
    if (h.Route.empty() || h.RouteIndex >= (int)h.Route.size() || FastHypot(h.RouteGoalX - x, h.RouteGoalY - y) > 30.0) return -1.0;
    double d = FastHypot(h.Route[h.RouteIndex].x - h.X, h.Route[h.RouteIndex].y - h.Y);
    for (size_t k = h.RouteIndex + 1; k < h.Route.size(); ++k) d += FastHypot(h.Route[k].x - h.Route[k - 1].x, h.Route[k].y - h.Route[k - 1].y);
    d += FastHypot(x - h.Route.back().x, y - h.Route.back().y);
    return (std::max)(d, straight);
}

// "1.24 km by road (850 m straight)", or just the straight distance when there is no route (route < 0).
std::string SimulationEngine::DistanceText(double route, double straight) {
    auto m = [](double d) {
        char buf[32];
        if (d >= 1000.0) std::snprintf(buf, sizeof buf, "%.2f km", d / 1000.0);
        else std::snprintf(buf, sizeof buf, "%.0f m", d);
        return std::string(buf);
    };
    if (route < 0.0 || route < straight + 5.0) return m(straight) + (route < 0.0 ? " (straight line)" : "");
    return m(route) + " by route (" + m(straight) + " straight)";
}

std::vector<SelectedEntity> SimulationEngine::GetSelectionInRect(double minX, double minY, double maxX, double maxY) {
    PriorityLock lock(*this);
    std::vector<SelectedEntity> result;

    // Helpers for formatting
    auto to_s = [](double d) { std::stringstream ss; ss << std::fixed << std::setprecision(2) << d; return ss.str(); };

    auto HumanStateToString = [](HumanState s) -> std::string {
        switch (s) {
        case STATE_UNAWARE: return "Unaware";
        case STATE_HOME_STAY: return "Resting (Home)";
        case STATE_SCAVENGING: return "Scavenging";
        case STATE_FLEEING: return "Fleeing";
        case STATE_COMMUTING: return "Commuting";
        case STATE_RETURNING: return "Returning Home";
        case STATE_COMBAT: return "Fighting";
        case STATE_DEAD: return "Dead";
        case STATE_ROAMING: return "Roaming";
        case STATE_RESTING: return "Resting";
        case STATE_HIDING: return "Hiding";
        default: return "Unknown";
        }
        };

    auto ZombieStateToString = [](ZombieState s) -> std::string {
        switch (s) {
        case Z_WANDERING: return "Wandering";
        case Z_HUNTING: return "Hunting";
        case Z_FOLLOWING: return "Chasing";
        case Z_DORMANT: return "Dormant";
        case Z_WAITING: return "Sieging";
        default: return "Unknown";
        }
        };

    // 1. Humans
    for (const auto& h : Humans) {
        if (h.IsActive && h.X >= minX && h.X <= maxX && h.Y >= minY && h.Y <= maxY) {
            SelectedEntity sel;
            sel.Type = SEL_HUMAN; sel.ID = h.ID; sel.X = h.X; sel.Y = h.Y;
            sel.Name = DisplayName(h);

            // Attributes
            sel.Attributes["State"] = HumanStateToString(h.State);
            sel.Attributes["Health Status"] = h.IsInfected ? "Infected" : "Healthy";
            sel.Attributes["Food Supply"] = to_s(h.FoodDays) + " days";
            sel.Attributes["Water Supply"] = to_s(h.WaterDays) + " days";

            if (h.TimeWithoutFood > 0.0) sel.Attributes["Starving For"] = to_s(h.TimeWithoutFood) + " days";
            if (h.TimeWithoutWater > 0.0) sel.Attributes["Dehydrated For"] = to_s(h.TimeWithoutWater) + " days";

            sel.Attributes["Guns Carried"] = h.NumGuns > 0 ? std::to_string(h.NumGuns) + " (" + GunOf(h).Name + ")" : "0";
            sel.Attributes["Ammo"] = std::to_string(h.AmmoCount);
            if (h.Bows > 0) sel.Attributes["Bow"] = std::string(BowOf(h).Name) + ", " + std::to_string(h.Arrows) + " arrows";
            sel.Attributes["Hand Weapon"] = MELEE_SPECS[h.MeleeType < MW_TYPE_COUNT ? h.MeleeType : 0].Name;
            if (h.CraftItem != CRAFT_NONE) {
                const char* what = h.CraftItem == CRAFT_SPEAR ? "a spear" : h.CraftItem == CRAFT_BOW ? "a bow" : "arrows";
                sel.Attributes["Making"] = std::string(what) + " (" + to_s(h.CraftHours) + " h in)";
            }

            if (h.HomeID >= 0 && h.HomeID < (int)m_Homes.size())
                sel.Attributes["Home"] = m_Homes[h.HomeID].Address + (m_Homes[h.HomeID].GeneratedAddress ? " (number estimated)" : "");
            else sel.Attributes["Home"] = h.HasHome ? (to_s(h.HomeX) + ", " + to_s(h.HomeY)) : "Homeless";
            sel.Attributes["Age / Sex"] = std::to_string(h.Age) + (h.Sex == GENDER_FEMALE ? " F" : " M");
            sel.Attributes["ID"] = std::to_string(h.ID);
            if (h.TargetBuildingID != -1) sel.Attributes["Target Bld"] = std::to_string(h.TargetBuildingID);
            {
                std::string what, distKey = "Distance to Go";
                double gx = 0, gy = 0;
                bool going = DescribeDestination(h, what, gx, gy);
                if (going && h.Goal == GOAL_GO_HOME && (h.ShelterBuildingID < 0 || h.ShelterBuildingID == h.HomeBuildingID)) distKey = "Distance Home";
                sel.Attributes["Destination"] = what;
                if (going) sel.Attributes[distKey] = DistanceText(RemainingDistance(h, gx, gy), FastHypot(gx - h.X, gy - h.Y));
            }
            if (h.GroupID != -1) sel.Attributes["Group ID"] = std::to_string(h.GroupID);
            if (m_Params.UseGroupStanding) {
                const int tg = TopGroupOf(h);
                if (tg >= 0) {
                    const SimGroup& g = m_Groups[tg];
                    int hostile = 0, allied = 0;
                    for (const SimGroup::Contact& c : g.Contacts) { if (c.Standing <= STANDING_HOSTILE) ++hostile; else if (c.Standing >= STANDING_ALLIED) ++allied; }
                    sel.Attributes["Group Pressure"] = to_s(GroupPressure(g)) + " (group " + std::to_string(tg) + ")";
                    sel.Attributes["Group Knows"] = std::to_string(g.Contacts.size()) + " groups (" + std::to_string(hostile) + " hostile, " + std::to_string(allied) + " allied)";
                }
            }

            result.push_back(sel);
        }
    }

    // 2. Zombies
    for (const auto& z : Zombies) {
        if (z.IsActive && z.X >= minX && z.X <= maxX && z.Y >= minY && z.Y <= maxY) {
            SelectedEntity sel;
            sel.Type = SEL_ZOMBIE; sel.ID = z.ID; sel.X = z.X; sel.Y = z.Y;
            sel.Name = DisplayName(z);
            if (z.Name.Valid()) sel.Attributes["Was"] = std::string(z.FormerSex == GENDER_FEMALE ? "Woman" : "Man") + ", " + std::to_string(z.FormerAge) +
                                                    (z.OriginalHumanID >= 0 ? " (human " + std::to_string(z.OriginalHumanID) + ")" : " (among the first zombies)");

            // Attributes
            sel.Attributes["State"] = ZombieStateToString(z.State);
            sel.Attributes["Health"] = to_s(z.Health);
            if (z.TargetHumanID != -1) sel.Attributes["Target Human"] = std::to_string(z.TargetHumanID);

            result.push_back(sel);
        }
    }

    // 3. Resources
    for (const auto& r : m_Resources) {
        if (r.IsActive && r.X >= minX && r.X <= maxX && r.Y >= minY && r.Y <= maxY) {
            SelectedEntity sel;
            sel.Type = SEL_RESOURCE; sel.ID = r.ID; sel.X = r.X; sel.Y = r.Y;
            sel.Name = ItemName(r.Type, r.Kind);
            const char* what = r.Type == RES_GUN ? "Rounds With It" : r.Type == RES_BOW ? "Arrows With It" : "Amount";
            if (r.Type != RES_MELEE) sel.Attributes[what] = ItemAmountText(r.Type, r.Amount);
            if (r.Type == RES_MELEE && r.Kind < MW_TYPE_COUNT) sel.Attributes["Strength"] = to_s(MELEE_SPECS[r.Kind].Factor);
            result.push_back(sel);
        }
    }

    // 3b. Barriers, generators and substations
    {
        char buf[128];
        const double cx = (minX + maxX) * 0.5, cy = (minY + maxY) * 0.5, r = (std::max)(maxX - minX, maxY - minY) * 0.5;
        const int bi = BarrierNear(cx, cy, r);
        if (bi >= 0) {
            const SimBarrier& b = m_Barriers[bi];
            SelectedEntity sel;
            sel.Type = SEL_BARRIER; sel.ID = b.ID; sel.X = cx; sel.Y = cy;
            sel.Name = BarrierTypeName(b.Type);
            double len = 0, hp = 0; int breached = 0;
            for (size_t e = 0; e < b.EdgeHealth.size(); ++e) {
                const SimPoint& p = b.Points[e]; const SimPoint& q = b.Points[(e + 1) % b.Points.size()];
                len += FastHypot(q.x - p.x, q.y - p.y);
                hp += b.EdgeHealth[e];
                breached += b.EdgeHealth[e] <= 0 ? 1 : 0;
            }
            std::snprintf(buf, sizeof buf, "%.0f m%s, %d panels", len, b.Closed ? " (closed)" : "", (int)b.EdgeHealth.size());
            sel.Attributes["Length"] = buf;
            std::snprintf(buf, sizeof buf, "%.0f%%", 100.0 * hp / (std::max)(1.0, (double)b.MaxHealth * b.EdgeHealth.size()));
            sel.Attributes["Condition"] = buf;
            sel.Attributes["Breaches"] = std::to_string(breached);
            sel.Attributes["Blocks sight"] = BARRIER_OPAQUE[b.Type] ? "Yes" : "No";
            result.push_back(sel);
        }
        const int gi = GeneratorNear(cx, cy, (std::max)(r, 6.0));
        if (gi >= 0) {
            const SimGenerator& g = m_Generators[gi];
            SelectedEntity sel;
            sel.Type = SEL_GENERATOR; sel.ID = gi; sel.X = g.X; sel.Y = g.Y;
            sel.Name = GeneratorSizeName(g.Size);
            sel.Attributes["State"] = g.FuelHours <= 0 ? "Out of fuel" : g.Running ? (m_PowerUp ? "Running (grid still up)" : "Running") : "Stopped";
            std::snprintf(buf, sizeof buf, "%.0f of %.0f kW", g.LoadKW, g.CapacityKW);
            sel.Attributes["Load"] = buf;
            std::snprintf(buf, sizeof buf, "%.1f h at full load", g.FuelHours);
            sel.Attributes["Fuel"] = buf;
            sel.Attributes["Cables"] = std::to_string(g.Links.size());
            int lights = 0, buildings = 0;
            if (m_PowerLayout) for (int f : g.Powered) { lights += m_PowerLayout->Feeders[f].Lights; buildings += m_PowerLayout->Feeders[f].Buildings; }
            int own = 0;
            for (const auto& l : g.Links) own += (l.Building >= 0 && l.Building < (int)m_DirectPowered.size() && m_DirectPowered[l.Building]) ? 1 : 0;
            std::snprintf(buf, sizeof buf, "%d street sections, %d buildings, %d street lights", (int)g.Powered.size(), buildings + own, lights);
            sel.Attributes["Powering"] = buf;
            result.push_back(sel);
        }
        const int si = SubstationNear(cx, cy, (std::max)(r, 15.0));
        if (si >= 0) {
            const PowerSubstation& st = m_PowerLayout->Substations[si];
            SelectedEntity sel;
            sel.Type = SEL_SUBSTATION; sel.ID = si; sel.X = st.X; sel.Y = st.Y;
            sel.Name = st.Name;
            int feeders = 0, live = 0;
            for (int f = 0; f < (int)m_PowerLayout->Feeders.size(); ++f)
                if (m_PowerLayout->Feeders[f].Substation == si) { ++feeders; live += FeederPowered(f) ? 1 : 0; }
            sel.Attributes["Source"] = st.FromOsm ? "OpenStreetMap" : "Estimated (no power data in this pack)";
            std::snprintf(buf, sizeof buf, "%d of %d live", live, feeders);
            sel.Attributes["Street sections"] = buf;
            sel.Attributes["Joined by lines to"] = std::to_string(st.Linked.size()) + " substations";
            result.push_back(sel);
        }
    }

    // 4. Buildings (the people inside are listed below, in one pass over the humans)
    const size_t firstBuilding = result.size();
    std::vector<int> residents;
    for (const auto& b : m_Buildings) {
        if (b.geometry.empty()) continue;
        double bxMin = 1e9, byMin = 1e9, bxMax = -1e9, byMax = -1e9;
        for (const auto& p : b.geometry) {
            if (p.x < bxMin) bxMin = p.x;
            if (p.x > bxMax) bxMax = p.x;
            if (p.y < byMin) byMin = p.y;
            if (p.y > byMax) byMax = p.y;
        }
        if (RectOverlap(minX, minY, maxX, maxY, bxMin, byMin, bxMax, byMax)) {
            SelectedEntity sel;
            sel.Type = SEL_BUILDING; sel.ID = b.ID;
            sel.X = (bxMin + bxMax) / 2.0; sel.Y = (byMin + byMax) / 2.0;
            sel.Name = "Building " + std::to_string(b.ID);
            if (b.Besiegers > 0) sel.Attributes["Besieged by"] = std::to_string(b.Besiegers) + " zombies";
            {
                bool gen = false;
                const std::string addr = StreetAddress(b, b.DoorX, b.DoorY, gen);
                sel.Attributes["Address"] = addr + (gen ? " (number estimated)" : "");
            }
            if (b.Households > 0) sel.Attributes["Households"] = std::to_string(b.Households) + " of " + std::to_string(b.HouseholdCapacity);
            sel.Attributes["Health"] = to_s(b.Health);
            sel.Attributes["Destroyed"] = b.IsDestroyed ? "Yes" : "No";
            // Show Stored Resources
            sel.Attributes["Food Stored"] = to_s(b.FoodStoreDays);
            sel.Attributes["Water Stored"] = to_s(b.BottledWaterDays);
            sel.Attributes["Guns Stored"] = std::to_string(b.GunStore);
            sel.Attributes["Ammo Stored"] = std::to_string(b.AmmoStore);
            if (b.BowStore > 0 || b.ArrowStore > 0) sel.Attributes["Bows / Arrows Stored"] = std::to_string(b.BowStore) + " / " + std::to_string(b.ArrowStore);
            if (b.MeleeStore > 0) sel.Attributes["Hand Weapons Stored"] = std::to_string(b.MeleeStore);

            result.push_back(sel);
        }
    }

    if (result.size() > firstBuilding) {
        std::unordered_map<int, size_t> at;
        residents.assign(result.size(), 0);
        for (size_t k = firstBuilding; k < result.size(); ++k) at[result[k].ID] = k;
        for (const Human& h : Humans) {
            if (!h.IsActive) continue;
            const int b = m_Params.UseBuildingAccess ? (IsInside(h) ? h.InsideBuilding : -1) : IntactBuildingAt(h.X, h.Y);   // As CountOccupants
            auto it = b >= 0 ? at.find(b) : at.end();
            if (it == at.end()) continue;
            std::string line = DisplayName(h) + ", " + std::to_string(h.Age) + (h.Sex == GENDER_FEMALE ? " F" : " M") + " - " + HumanStateToString(h.State);
            const bool resident = b == h.HomeBuildingID || b == h.ShelterBuildingID;
            if (b == h.HomeBuildingID) line += " (lives here)";
            else if (b == h.ShelterBuildingID) line += " (shelters here)";
            if (h.IsInfected) line += ", infected";
            result[it->second].People.emplace_back(h.ID, line);
            if (resident) residents[it->second]++;
        }
    }
    for (size_t k = firstBuilding; k < result.size(); ++k) {   // Counted from the list, so they always agree
        const size_t n = result[k].People.size();
        std::string occ = std::to_string(n) + " inside";
        if (n > 0) occ += " (" + std::to_string(residents[k]) + " live or shelter here)";
        result[k].Attributes["Occupants"] = occ;
    }

    // 5. Roads
    for (const auto& r : m_Roads) {
        if (r.geometry.empty()) continue;
        double rxMin = 1e9, ryMin = 1e9, rxMax = -1e9, ryMax = -1e9;
        for (const auto& p : r.geometry) {
            if (p.x < rxMin) rxMin = p.x;
            if (p.x > rxMax) rxMax = p.x;
            if (p.y < ryMin) ryMin = p.y;
            if (p.y > ryMax) ryMax = p.y;
        }
        if (RectOverlap(minX, minY, maxX, maxY, rxMin, ryMin, rxMax, ryMax)) {
            SelectedEntity sel;
            sel.Type = SEL_ROAD; sel.ID = r.ID;
            sel.X = (rxMin + rxMax) / 2.0; sel.Y = (ryMin + ryMax) / 2.0;
            sel.Name = r.name.empty() ? ("Road " + std::to_string(r.ID)) : r.name;
            sel.Attributes["Type"] = std::to_string((int)r.type);
            result.push_back(sel);
        }
    }

    // Power to buildings and streets.
    for (auto& sel : result) {
        if (sel.Type == SEL_BUILDING && sel.ID >= 0 && sel.ID < (int)m_BuildingFeeder.size()) {
            const int f = m_BuildingFeeder[sel.ID];
            const unsigned char lit = sel.ID < (int)m_BuildingLights.size() ? m_BuildingLights[sel.ID] : 0;
            const bool direct = sel.ID < (int)m_DirectPowered.size() && m_DirectPowered[sel.ID];
            sel.Attributes["Power"] = (direct || FeederPowered(f)) ? ((lit & BUILDING_LIGHTS_ON) ? "On, lights on" : "On") + std::string(direct ? " (own generator)" : "")
                                    : f < 0 ? "Not on the grid" : "Off";
        } else if (sel.Type == SEL_ROAD && m_PowerLayout) {
            const int f = m_PowerLayout->FeederAt(sel.X, sel.Y);
            if (f >= 0) sel.Attributes["Street lights"] = std::string(FeederPowered(f) ? "Powered" : "Dark") + " (section " + std::to_string(f) + ", " +
                                                     m_PowerLayout->Substations[m_PowerLayout->Feeders[f].Substation].Name + ")";
        }
    }
    return result;
}
