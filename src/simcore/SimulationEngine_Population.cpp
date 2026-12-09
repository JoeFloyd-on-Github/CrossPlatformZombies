#include "SimulationEngine.h"
#include <algorithm>
#include <cmath>
#include <ctime>

// --- POPULATION: households, homes, ages, gender, and where everyone is when the outbreak starts ---

namespace {
    enum Role { ROLE_CHILD, ROLE_WORKER, ROLE_HOMEMAKER, ROLE_RETIRED, ROLE_STUDENT, ROLE_UNEMPLOYED };
    struct Person { int Age; int Sex; int Role; };
}

bool SimulationEngine::IsNight() const {
    return m_Params.CurrentTimeOfDay >= DUSK_HOUR || m_Params.CurrentTimeOfDay < DAWN_HOUR;
}

int SimulationEngine::DayOfWeek() const {
    const WeatherState& w = m_Weather.Current();
    std::tm t = {};
    t.tm_year = w.Year - 1900; t.tm_mon = w.Month - 1; t.tm_mday = w.Day; t.tm_hour = 12; t.tm_isdst = -1;
    std::mktime(&t);
    return t.tm_wday;
}

double SimulationEngine::HumanSpeedFactor(const Human& h) const {
    double age = 1.0;
    if (h.Age < 8) age = 0.6;
    else if (h.Age < CHILD_AGE) age = 0.85;
    else if (h.Age >= 76) age = 0.6;
    else if (h.Age > 60) age = 0.8;
    double health = (std::max)(0.3, (std::min)(1.0, h.HealthHP / 100.0));
    return age * health;
}

bool SimulationEngine::IsVulnerable(const Human& h) const {
    return h.Age < CHILD_AGE || h.Age >= ELDERLY_AGE || h.Energy < REST_START_ENERGY || h.HealthHP < 60.0;
}

int SimulationEngine::IntactBuildingAt(double x, double y) const {
    const int gi = GetGridIdx(x, y);
    if (gi < 0) return -1;
    const int b = WorldGrid[gi].BuildingRefID;
    return (b >= 0 && b < (int)m_Buildings.size() && !m_Buildings[b].IsDestroyed) ? b : -1;
}

void SimulationEngine::BuildBuildingIndex() {
    m_HomeBuildings.clear(); m_WorkBuildings.clear(); m_ShopBuildings.clear(); m_SchoolBuildings.clear();
    const double R = m_Params.RadiusMeters;
    for (int i = 0; i < (int)m_Buildings.size(); ++i) {
        SimBuilding& b = m_Buildings[i];
        b.Households = 0;
        if (b.IsDestroyed || std::abs(b.CenterX) > R || std::abs(b.CenterY) > R) continue;
        switch (b.type) {
        case SINGLE_FAMILY: case APARTMENT: m_HomeBuildings.push_back(i); break;
        case COMMERCIAL: case INDUSTRIAL: case GOVERNMENT: m_WorkBuildings.push_back(i); break;
        case SCHOOL: m_SchoolBuildings.push_back(i); m_WorkBuildings.push_back(i); break;
        default: break;
        }
        if (b.IsShop) m_ShopBuildings.push_back(i);
    }
}

// A home with room for another household; prefers houses for families, apartments otherwise.
int SimulationEngine::PickHome(bool preferHouse) {
    if (!m_HomeSlots.empty()) {   // Census mode: the next housing unit (random order); then any unit again
        if (m_NextHomeSlot < m_HomeSlots.size()) return m_HomeSlots[m_NextHomeSlot++];
        return m_HomeSlots[std::uniform_int_distribution<size_t>(0, m_HomeSlots.size() - 1)(rng)];
    }
    if (m_HomeBuildings.empty()) return -1;
    std::uniform_int_distribution<size_t> pick(0, m_HomeBuildings.size() - 1);
    int fallback = -1;
    for (int attempt = 0; attempt < 60; ++attempt) {
        int idx = m_HomeBuildings[pick(rng)];
        const SimBuilding& b = m_Buildings[idx];
        if (b.Households >= (std::max)(1, b.HouseholdCapacity)) continue;
        if (fallback < 0) fallback = idx;
        const bool isHouse = (b.type == SINGLE_FAMILY);
        if (attempt < 40 && isHouse != preferHouse) continue;
        return idx;
    }
    return fallback >= 0 ? fallback : m_HomeBuildings[pick(rng)];
}

// Nearest school of the given level; falls back to schools whose level is unknown, then any K-12 school.
int SimulationEngine::NearestSchool(int level, double x, double y) const {
    auto nearest = [&](auto accept) {
        int best = -1; double bestD = 1e300;
        for (int idx : m_SchoolBuildings) {
            const SimBuilding& b = m_Buildings[idx];
            if (!accept(b.SchoolLevel)) continue;
            double d = FastHypot(b.CenterX - x, b.CenterY - y);
            if (d < bestD) { bestD = d; best = idx; }
        }
        return std::make_pair(best, bestD);
    };
    auto exact = nearest([level](int l) { return l == level; });
    if (exact.first >= 0 && exact.second < COMMUTE_MAX_METERS) return exact.first;
    auto any = nearest([](int l) { return l == SCHOOL_ANY; });
    if (any.first >= 0) return (exact.first >= 0 && exact.second < any.second) ? exact.first : any.first;
    auto k12 = nearest([](int l) { return l != SCHOOL_COLLEGE && l != SCHOOL_NONE; });
    return k12.first >= 0 ? k12.first : exact.first;
}

// A random candidate within maxMeters of (x, y) (several tries), else the nearest one sampled.
int SimulationEngine::PickNearby(const std::vector<int>& candidates, double x, double y, double maxMeters) {
    if (candidates.empty()) return -1;
    std::uniform_int_distribution<size_t> pick(0, candidates.size() - 1);
    int best = -1; double bestD = 1e300;
    for (int attempt = 0; attempt < 40; ++attempt) {
        int idx = candidates[pick(rng)];
        double d = FastHypot(m_Buildings[idx].CenterX - x, m_Buildings[idx].CenterY - y);
        if (d <= maxMeters) return idx;
        if (d < bestD) { bestD = d; best = idx; }
    }
    return best;
}

void SimulationEngine::GeneratePopulation() {
    BuildBuildingIndex();
    PrepareCensusHomes();   // Census housing units as homes (and the census head count) when available
    Humans.clear();
    m_HumanGridsDirty = true;
    m_Homes.clear();
    m_Families.clear();
    m_Groups.clear();
    if (m_HomeBuildings.empty()) return;

    std::uniform_real_distribution<double> unit(0.0, 1.0);
    auto uniformInt = [&](int lo, int hi) { return std::uniform_int_distribution<int>(lo, hi)(rng); };
    auto randomSex = [&]() { return unit(rng) < 0.5 ? GENDER_MALE : GENDER_FEMALE; };
    auto adultRole = [&](int age) {
        if (age >= 65) return (int)ROLE_RETIRED;
        return unit(rng) < EMPLOYMENT_RATE ? (int)ROLE_WORKER : (int)ROLE_UNEMPLOYED;
    };

    const double hour = m_Params.CurrentTimeOfDay;
    const int dow = DayOfWeek();
    const bool weekday = dow >= 1 && dow <= 5;
    const bool schoolHours = weekday && hour >= 8.0 && hour < 15.0;
    const bool night = hour >= 22.0 || hour < 6.0;

    while ((int)Humans.size() < m_Params.HumanCount) {
        // --- Household composition ---
        std::vector<Person> people;
        const double roll = unit(rng);
        if (roll < HOUSEHOLD_COUPLE_WITH_KIDS) {
            int a = uniformInt(26, 50);
            people.push_back({ a, GENDER_MALE, adultRole(a) });
            people.push_back({ (std::max)(22, a + uniformInt(-4, 3)), GENDER_FEMALE, adultRole(a) });
            if (unit(rng) < STAY_AT_HOME_PARENT_RATE)   // One parent stays home (mostly mothers)
                people[unit(rng) < 0.85 ? 1 : 0].Role = ROLE_HOMEMAKER;
            int kids = uniformInt(1, 3);
            for (int k = 0; k < kids; ++k) people.push_back({ (std::min)(17, uniformInt(0, (std::max)(1, a - 20))), randomSex(), ROLE_CHILD });
        }
        else if (roll < HOUSEHOLD_COUPLE_WITH_KIDS + HOUSEHOLD_COUPLE_NO_KIDS) {
            int a = uniformInt(24, 85);
            people.push_back({ a, GENDER_MALE, adultRole(a) });
            int b = (std::max)(20, a + uniformInt(-5, 3));
            people.push_back({ b, GENDER_FEMALE, adultRole(b) });
        }
        else if (roll < HOUSEHOLD_COUPLE_WITH_KIDS + HOUSEHOLD_COUPLE_NO_KIDS + HOUSEHOLD_SINGLE_PARENT) {
            int a = uniformInt(22, 50);
            int sex = unit(rng) < 0.8 ? GENDER_FEMALE : GENDER_MALE;
            people.push_back({ a, sex, unit(rng) < 0.85 ? (int)ROLE_WORKER : (int)ROLE_UNEMPLOYED });
            int kids = uniformInt(1, 2);
            for (int k = 0; k < kids; ++k) people.push_back({ (std::min)(17, uniformInt(0, (std::max)(1, a - 18))), randomSex(), ROLE_CHILD });
        }
        else if (roll < HOUSEHOLD_COUPLE_WITH_KIDS + HOUSEHOLD_COUPLE_NO_KIDS + HOUSEHOLD_SINGLE_PARENT + HOUSEHOLD_SINGLE) {
            int a = uniformInt(20, 90);
            people.push_back({ a, randomSex(), adultRole(a) });
        }
        else {
            int n = uniformInt(2, 3);
            for (int k = 0; k < n; ++k) {
                int a = uniformInt(18, 40);
                int role = (a <= 22 && unit(rng) < COLLEGE_STUDENT_RATE) ? (int)ROLE_STUDENT : adultRole(a);
                people.push_back({ a, randomSex(), role });
            }
        }
        const int remaining = m_Params.HumanCount - (int)Humans.size();
        if ((int)people.size() > remaining) people.resize(remaining);

        // --- Home ---
        const bool preferHouse = people.size() >= 3 || (people.size() == 2 && unit(rng) < 0.6) || unit(rng) < 0.4;
        // Census mode with every housing unit taken: these people move in with an existing household
        // (relatives / lodgers) instead of overfilling buildings, so caps hold and the head count matches.
        int joinFamily = -1;
        if (!m_HomeSlots.empty() && m_NextHomeSlot >= m_HomeSlots.size() && !m_Families.empty())
            joinFamily = std::uniform_int_distribution<int>(0, (int)m_Families.size() - 1)(rng);
        const int homeIdx = joinFamily >= 0 ? m_Families[joinFamily].HomeBuildingID : PickHome(preferHouse);
        SimBuilding& home = m_Buildings[homeIdx];
        int homeId;
        if (joinFamily >= 0) {
            homeId = Humans[m_Families[joinFamily].Members.front()].HomeID;
            for (Person& p : people) if (p.Role == ROLE_CHILD && p.Age >= 18) p.Role = ROLE_UNEMPLOYED;
        } else {
            home.Households++;
            homeId = CreateHome(homeIdx);   // This household's own home point and address
        }
        const SimHome& myHome = m_Homes[homeId];

        bool homemakerPresent = false;
        for (const Person& p : people) if (p.Role == ROLE_HOMEMAKER || p.Role == ROLE_RETIRED || p.Role == ROLE_UNEMPLOYED) homemakerPresent = true;

        SimFamily newFamily;
        newFamily.ID = (int)m_Families.size();
        newFamily.HomeBuildingID = homeIdx;
        SimFamily& family = joinFamily >= 0 ? m_Families[joinFamily] : newFamily;

        for (const Person& p : people) {
            // --- Where is this person right now? ---
            int at = homeIdx;
            int workAt = -1;   // Worker's workplace (they may be at a shop instead)
            if (p.Role == ROLE_CHILD) {
                if (p.Age < 5) {
                    if (schoolHours && !homemakerPresent) at = NearestSchool(SCHOOL_PRESCHOOL, home.CenterX, home.CenterY);
                }
                else if (schoolHours) {
                    int level = p.Age <= 10 ? SCHOOL_ELEMENTARY : (p.Age <= 13 ? SCHOOL_MIDDLE : SCHOOL_HIGH);
                    at = NearestSchool(level, home.CenterX, home.CenterY);
                }
                else if (!night && hour >= 15.0 && hour < 21.0 && p.Age >= 12 && unit(rng) < 0.25)
                    at = PickNearby(m_ShopBuildings, home.CenterX, home.CenterY, SHOP_MAX_METERS);
            }
            else if (p.Role == ROLE_STUDENT) {
                if (weekday && hour >= 9.0 && hour < 17.0) at = NearestSchool(SCHOOL_COLLEGE, home.CenterX, home.CenterY);
                else if (!night && hour >= 17.0 && unit(rng) < 0.25) at = PickNearby(m_ShopBuildings, home.CenterX, home.CenterY, SHOP_MAX_METERS);
            }
            else if (p.Role == ROLE_WORKER) {
                const int work = PickWorkplace(home.CenterX, home.CenterY);
                workAt = work;
                if (night) { if (unit(rng) < NIGHT_SHIFT_RATE) at = work; }
                else if (weekday && hour >= 8.0 && hour < 17.0) at = (unit(rng) < 0.92) ? work : PickNearby(m_ShopBuildings, home.CenterX, home.CenterY, SHOP_MAX_METERS);
                else if (!weekday && hour >= 9.0 && hour < 17.0 && unit(rng) < WEEKEND_WORK_RATE) at = work;
                else if (hour >= 9.0 && hour < 22.0 && unit(rng) < 0.3) at = PickNearby(m_ShopBuildings, home.CenterX, home.CenterY, SHOP_MAX_METERS);
            }
            else {   // Homemaker, retired, unemployed
                if (!night && hour >= 9.0 && hour < 20.0 && unit(rng) < 0.35) at = PickNearby(m_ShopBuildings, home.CenterX, home.CenterY, SHOP_MAX_METERS);
            }
            if (at < 0) at = homeIdx;
            unsigned char outing = OUTING_NONE;
            if (at != homeIdx) {
                if (m_Buildings[at].type == SCHOOL && (p.Role == ROLE_CHILD || p.Role == ROLE_STUDENT)) outing = OUTING_SCHOOL;
                else if (p.Role == ROLE_WORKER && at == workAt) outing = OUTING_WORK;
                else outing = OUTING_SHOP;
            }

            Human h;
            h.ID = (int)Humans.size();
            h.IsActive = true;
            h.Age = p.Age; h.Sex = p.Sex;
            h.FamilyID = family.ID;
            h.HomeBuildingID = homeIdx;
            h.HomeID = homeId;
            h.OutingKind = outing;
            h.OutingBuilding = at != homeIdx ? at : -1;
            h.HomeX = myHome.X; h.HomeY = myHome.Y; h.HasHome = true;
            h.Loyalty = (std::min)(1.0, (std::max)(0.0, std::normal_distribution<double>(0.75, 0.15)(rng)));
            const SimBuilding& place = m_Buildings[at];
            if (at == homeIdx) {   // At home: at the home point, just inside the walls
                h.X = myHome.X + std::uniform_real_distribution<double>(-0.5, 0.5)(rng);
                h.Y = myHome.Y + std::uniform_real_distribution<double>(-0.5, 0.5)(rng);
            } else {
                h.X = place.CenterX + std::uniform_real_distribution<double>(-4.0, 4.0)(rng);
                h.Y = place.CenterY + std::uniform_real_distribution<double>(-4.0, 4.0)(rng);
            }
            double ang = unit(rng) * 2.0 * PI;
            h.MoveDirX = std::cos(ang); h.MoveDirY = std::sin(ang);
            h.State = (at == homeIdx) ? STATE_HOME_STAY : STATE_ROAMING;
            if (m_Params.UseBuildingAccess) {   // Indoors at home, work, school or a shop
                // Keep their spot in the building; if the 10 m grid doesn't give that spot to the building (narrow,
                // L-shaped or courtyard buildings), move to its nearest own cell rather than piling onto the centroid.
                if (IntactBuildingAt(h.X, h.Y) != at) MoveToOwnCell(at, h.X, h.Y, h.X, h.Y);
                // Inside the real walls, not just the building's 10 m cells (IsInside accepts the outline; claiming
                // grid cells here would make the world depend on where people happened to spawn).
                if (SolidWalls()) {
                    double sx = h.X, sy = h.Y;
                    SnapIntoOutline(at, sx, sy);
                    if (IntactBuildingAt(sx, sy) == at || InsideBuildingOutline(at, sx, sy)) { h.X = sx; h.Y = sy; }
                }
                h.InsideBuilding = IntactBuildingAt(h.X, h.Y) == at || (SolidWalls() && InsideBuildingOutline(at, h.X, h.Y)) ? at : -1;
            }
            h.EnergyCapacity = (std::min)(1.4, (std::max)(0.6, std::normal_distribution<double>(1.0, ENERGY_CAPACITY_STDDEV)(rng)));
            h.Energy = std::uniform_real_distribution<double>(0.6, 1.0)(rng);
            // Out and about: a snack and a bottle of water at most; home stocks are picked up on arrival.
            h.FoodDays = (at == homeIdx) ? 0.0 : unit(rng) * 0.5;
            h.WaterDays = (at == homeIdx) ? 0.0 : unit(rng) * 0.5;
            h.ShelterBuildingID = homeIdx;
            InitCombatProfile(h, rng);   // Hand weapon, training
            family.Members.push_back(h.ID);
            Humans.push_back(h);
        }
        if (joinFamily < 0) m_Families.push_back(std::move(newFamily));
    }
    AssignInitialGoals();
    UpdateHomePointStats();
}

// Everyone's first aim is home. Mothers first fetch children who aren't with them; men first go to the
// women of their family; young children away from home wait to be collected.
void SimulationEngine::AssignInitialGoals() {
    auto nearHome = [&](const Human& h) { return FastHypot(h.X - h.HomeX, h.Y - h.HomeY) <= FAMILY_HOME_RADIUS_METERS; };
    auto together = [&](const Human& a, const Human& b) { return FastHypot(a.X - b.X, a.Y - b.Y) <= REUNITE_METERS * 2.0; };

    for (const SimFamily& f : m_Families) {
        for (int id : f.Members) {
            Human& h = Humans[id];
            h.GoalHumanID = -1;
            h.GoalX = h.HomeX; h.GoalY = h.HomeY;
            h.Goal = nearHome(h) ? GOAL_AT_HOME : GOAL_GO_HOME;
            if (h.Age < 10 && !nearHome(h)) h.Goal = GOAL_WAIT;
            if (h.Age < 18) continue;

            // Children who are neither home nor with this adult (youngest first).
            int missingChild = -1;
            for (int other : f.Members) {
                const Human& c = Humans[other];
                if (other == id || c.Age >= 18 || nearHome(c) || together(h, c)) continue;
                if (missingChild < 0 || c.Age < Humans[missingChild].Age) missingChild = other;
            }
            int missingWoman = -1;
            bool womanInFamily = false;
            for (int other : f.Members) {
                const Human& w = Humans[other];
                if (other == id || w.Age < 18 || w.Sex != GENDER_FEMALE) continue;
                womanInFamily = true;
                if (!nearHome(w) && !together(h, w)) missingWoman = other;
            }

            if (h.Sex == GENDER_FEMALE && missingChild >= 0) { h.Goal = GOAL_FIND_FAMILY; h.GoalHumanID = missingChild; }
            else if (h.Sex == GENDER_MALE && missingWoman >= 0) { h.Goal = GOAL_FIND_FAMILY; h.GoalHumanID = missingWoman; }
            else if (h.Sex == GENDER_MALE && missingChild >= 0 && !womanInFamily) { h.Goal = GOAL_FIND_FAMILY; h.GoalHumanID = missingChild; }
        }
    }
}
