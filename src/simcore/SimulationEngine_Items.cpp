#include "SimulationEngine.h"
#include <algorithm>
#include <cmath>
#include <cstdio>

// --- THINGS ON THE GROUND (UseGroundItems; docs/BEHAVIOR.md A.13) ---
// Piles of guns, ammunition, bows, arrows, hand weapons, water and food: dropped from the map's menu, left by
// people who die or turn, and the 50 scattered at the start. People outdoors take what they want from a pile
// within PICKUP_METERS (CollectGroundItems, serial, after each tick's combat); calm people go to get a pile they
// want that they can see (NearestWantedItem, from PursueGoal). Taking part of a pile leaves the rest.
// Anything left on a standing building (dropped from the menu, or by someone who falls indoors) goes into its
// stores instead, for the people inside to find; so piles are only ever outdoors (or on rubble).

namespace {
long long ItemCellKey(int cx, int cy) { return ((long long)cx << 32) ^ (unsigned int)cy; }
int ItemCell(double v) { return (int)std::floor(v / ITEM_INDEX_CELL_METERS); }
bool IsWeaponItem(int type) { return type == RES_GUN || type == RES_AMMO || type == RES_BOW || type == RES_ARROWS || type == RES_MELEE; }
} // namespace

std::string SimulationEngine::ItemName(int type, int kind) {
    switch (type) {
    case RES_GUN: return kind > GUN_NONE && kind < GUN_TYPE_COUNT ? GUN_SPECS[kind].Name : "Gun";
    case RES_AMMO: return "Ammunition";
    case RES_BOW: return kind > BOW_NONE && kind < BOW_TYPE_COUNT ? BOW_SPECS[kind].Name : "Bow";
    case RES_ARROWS: return "Arrows";
    case RES_MELEE: return kind > MW_NONE && kind < MW_TYPE_COUNT ? MELEE_SPECS[kind].Name : "Hand weapon";
    case RES_WATER: return "Water";
    case RES_FOOD: return "Food";
    default: return "Supplies";
    }
}

std::string SimulationEngine::ItemAmountText(int type, double amount) {
    char buf[64];
    switch (type) {
    case RES_GUN: case RES_AMMO: std::snprintf(buf, sizeof buf, "%d rounds", (int)amount); break;
    case RES_BOW: case RES_ARROWS: std::snprintf(buf, sizeof buf, "%d arrows", (int)amount); break;
    case RES_MELEE: return "1";
    default: std::snprintf(buf, sizeof buf, "%.1f person-days", amount); break;
    }
    return buf;
}

bool SimulationEngine::ParseDrop(const std::string& d, int& type, int& kind, double& x, double& y, double& amount) {
    static const char* types[RES_TYPE_COUNT] = { "gun", "water", "food", "ammo", "bow", "arrows", "melee" };
    static const char* kinds[RES_TYPE_COUNT][8] = { { "", "handgun", "shotgun", "rifle" }, {}, {}, {}, { "", "homemade", "hunting", "crossbow" }, {},
                                                    { "", "knife", "hammer", "bat", "spear", "crowbar", "machete", "axe" } };
    const size_t c1 = d.find(','), colon = d.find(':');
    if (c1 == std::string::npos) return false;
    const std::string typeText = d.substr(0, (std::min)(c1, colon));
    const std::string kindText = colon < c1 ? d.substr(colon + 1, c1 - colon - 1) : "";
    type = -1; kind = 0; amount = -1.0;
    for (int t = 0; t < RES_TYPE_COUNT; ++t) if (typeText == types[t]) type = t;
    if (type < 0) return false;
    if (!kindText.empty()) {
        for (int k = 1; k < 8; ++k) if (kinds[type][k] && kindText == kinds[type][k]) kind = k;
        if (kind == 0) return false;
    }
    return std::sscanf(d.c_str() + c1 + 1, "%lf,%lf,%lf", &x, &y, &amount) >= 2;
}

int SimulationEngine::AddGroundItem(double x, double y, ResourceType type, int kind, double amount) {
    SimResource res;
    res.ID = (int)m_Resources.size() + 200000;
    res.X = x; res.Y = y;
    res.Type = type;
    res.Kind = (unsigned char)kind;
    res.Amount = amount;
    res.IsActive = true;
    m_Resources.push_back(res);
    m_ItemsDirty = true;
    return (int)m_Resources.size() - 1;
}

void SimulationEngine::PlaceResourceAt(double x, double y, int type, int kind, double amount) {
    PriorityLock lock(*this);  // Also called from the UI thread (context menu)
    if (type < 0 || type >= RES_TYPE_COUNT) return;
    // Defaults: a handgun with 50 rounds, a box of 50 rounds, a hunting bow with 12 arrows, a bundle of 12, five
    // person-days of water or food (the MFC app's gun, water and food drops).
    if (type == RES_GUN && (kind <= GUN_NONE || kind >= GUN_TYPE_COUNT)) kind = GUN_HANDGUN;
    if (type == RES_BOW && (kind <= BOW_NONE || kind >= BOW_TYPE_COUNT)) kind = BOW_HUNTING;
    if (type == RES_MELEE && (kind <= MW_NONE || kind >= MW_TYPE_COUNT)) kind = MW_BAT;
    if (type != RES_GUN && type != RES_BOW && type != RES_MELEE) kind = 0;
    if (amount < 0.0) {
        switch (type) {
        case RES_GUN: amount = DROP_GUN_ROUNDS; break;
        case RES_AMMO: amount = DROP_AMMO_ROUNDS; break;
        case RES_BOW: case RES_ARROWS: amount = DROP_BOW_ARROWS; break;
        case RES_MELEE: amount = 1.0; break;
        default: amount = DROP_SUPPLY_DAYS; break;
        }
    }
    // Dropped on a standing building: into its stores (the people inside find it when they scavenge).
    if (m_Params.UseGroundItems && m_bIsReady && StoreInBuilding(ItemBuildingAt(x, y), (ResourceType)type, amount)) return;
    AddGroundItem(x, y, (ResourceType)type, kind, amount);
}

int SimulationEngine::ItemBuildingAt(double x, double y) const {
    return SolidWalls() ? WallAt(x, y, -1, -1) : IntactBuildingAt(x, y);
}

bool SimulationEngine::StoreInBuilding(int bi, ResourceType type, double amount) {
    if (bi < 0 || bi >= (int)m_Buildings.size() || m_Buildings[bi].IsDestroyed) return false;
    SimBuilding& b = m_Buildings[bi];
    switch (type) {
    case RES_GUN: b.GunStore += 1; b.AmmoStore += (int)amount; break;
    case RES_AMMO: b.AmmoStore += (int)amount; break;
    case RES_BOW: b.BowStore += 1; b.ArrowStore += (int)amount; break;
    case RES_ARROWS: b.ArrowStore += (int)amount; break;
    case RES_MELEE: b.MeleeStore += 1; break;
    case RES_WATER: b.BottledWaterDays += amount; break;
    case RES_FOOD: b.FoodStoreDays += amount; break;
    default: return false;
    }
    return true;
}

void SimulationEngine::DropLoot(const Human& h) {
    if (!m_Params.UseGroundItems) {
        // MFC: the gun (with all their rounds), food and water, in one spot.
        if (h.NumGuns > 0) AddGroundItem(h.X, h.Y, RES_GUN, h.GunType ? h.GunType : GUN_HANDGUN, (double)h.AmmoCount);
        if (h.FoodDays > 0.1) AddGroundItem(h.X, h.Y, RES_FOOD, 0, h.FoodDays);
        if (h.WaterDays > 0.1) AddGroundItem(h.X, h.Y, RES_WATER, 0, h.WaterDays);
        return;
    }
    // Everything they carried, scattered a little round where they fell; indoors, into the building's stores.
    const int inside = IsInside(h) ? h.InsideBuilding : ItemBuildingAt(h.X, h.Y);
    int n = 0;
    auto drop = [&](ResourceType type, int kind, double amount) {
        if (StoreInBuilding(inside, type, amount)) return;
        const double a = (h.ID * 0.618 + n) * 2.39996, r = n == 0 ? 0.0 : 0.6 + 0.25 * n;   // Golden-angle spiral
        AddGroundItem(h.X + std::cos(a) * r, h.Y + std::sin(a) * r, type, kind, amount);
        ++n;
    };
    if (h.NumGuns > 0) drop(RES_GUN, h.GunType ? h.GunType : GUN_HANDGUN, (double)h.AmmoCount);
    else if (h.AmmoCount > 0) drop(RES_AMMO, 0, (double)h.AmmoCount);
    if (h.Bows > 0) drop(RES_BOW, h.BowType ? h.BowType : BOW_HUNTING, (double)h.Arrows);
    else if (h.Arrows > 0) drop(RES_ARROWS, 0, (double)h.Arrows);
    if (h.MeleeType > MW_NONE && h.MeleeType < MW_TYPE_COUNT) drop(RES_MELEE, h.MeleeType, 1.0);
    if (h.FoodDays > 0.1) drop(RES_FOOD, 0, h.FoodDays);
    if (h.WaterDays > 0.1) drop(RES_WATER, 0, h.WaterDays);
}

double SimulationEngine::ItemWanted(const Human& h, const SimResource& r) const {
    if (!r.IsActive || !h.IsActive || h.IsInfected) return 0.0;
    if (IsWeaponItem(r.Type) && h.Age < CHILD_AGE) return 0.0;   // Children leave weapons alone
    const bool silent = m_Params.UseWeaponTactics;
    switch (r.Type) {
    case RES_GUN:
        if (h.NumGuns < MAX_CARRY_GUNS) return 1.0;
        return h.AmmoCount < MAX_CARRY_AMMO ? (std::min)(r.Amount, double(MAX_CARRY_AMMO - h.AmmoCount)) : 0.0;
    case RES_AMMO:
        return h.NumGuns > 0 && h.AmmoCount < MAX_CARRY_AMMO ? (std::min)(r.Amount, double(MAX_CARRY_AMMO - h.AmmoCount)) : 0.0;
    case RES_BOW:
        if (!silent) return 0.0;
        if (h.Bows == 0 || (h.BowType == BOW_HOMEMADE && r.Kind != BOW_HOMEMADE)) return 1.0;   // A real bow beats a homemade one
        return h.Arrows < MAX_CARRY_ARROWS ? (std::min)(r.Amount, double(MAX_CARRY_ARROWS - h.Arrows)) : 0.0;
    case RES_ARROWS:
        return silent && h.Bows > 0 && h.Arrows < MAX_CARRY_ARROWS ? (std::min)(r.Amount, double(MAX_CARRY_ARROWS - h.Arrows)) : 0.0;
    case RES_MELEE:
        if (!silent || r.Kind <= MW_NONE || r.Kind >= MW_TYPE_COUNT || h.MeleeType >= MW_TYPE_COUNT) return 0.0;
        return MELEE_SPECS[r.Kind].Factor > MELEE_SPECS[h.MeleeType].Factor + 0.01 ? 1.0 : 0.0;
    case RES_FOOD:
        return h.FoodDays < MAX_CARRY_FOOD_DAYS - 0.25 ? (std::min)(r.Amount, MAX_CARRY_FOOD_DAYS - h.FoodDays) : 0.0;
    case RES_WATER:
        return h.WaterDays < MAX_CARRY_WATER_DAYS - 0.25 ? (std::min)(r.Amount, MAX_CARRY_WATER_DAYS - h.WaterDays) : 0.0;
    default:
        return 0.0;
    }
}

void SimulationEngine::TakeItem(Human& h, int ri) {
    SimResource& r = m_Resources[ri];
    auto takeRounds = [&]() {
        const int take = (int)(std::min)(std::floor(r.Amount), double(MAX_CARRY_AMMO - h.AmmoCount));
        if (take > 0) { h.AmmoCount += take; r.Amount -= take; }
    };
    auto takeArrows = [&]() {
        const int take = (int)(std::min)(std::floor(r.Amount), double(MAX_CARRY_ARROWS - h.Arrows));
        if (take > 0) { h.Arrows += take; r.Amount -= take; }
    };
    switch (r.Type) {
    case RES_GUN:
        if (h.NumGuns < MAX_CARRY_GUNS) {
            if (h.NumGuns == 0) h.GunType = r.Kind ? r.Kind : GUN_HANDGUN;
            h.NumGuns++;
            takeRounds();
            if (r.Amount >= 1.0) r.Type = RES_AMMO;   // The gun is gone; the rounds they couldn't carry stay
            else r.IsActive = false;
        } else {
            takeRounds();                              // Just the rounds; the empty gun stays for someone without one
        }
        break;
    case RES_AMMO:
        takeRounds();
        if (r.Amount < 1.0) r.IsActive = false;
        break;
    case RES_BOW:
        if (h.Bows == 0 || (h.BowType == BOW_HOMEMADE && r.Kind != BOW_HOMEMADE)) {
            const bool hadHomemade = h.Bows > 0;
            h.Bows = 1; h.BowType = r.Kind ? r.Kind : BOW_HUNTING;
            takeArrows();
            const double left = r.Amount >= 1.0 ? std::floor(r.Amount) : 0.0;
            const double x = r.X, y = r.Y;
            if (hadHomemade) {                         // Their homemade bow stays here instead
                r.Kind = BOW_HOMEMADE; r.Amount = 0.0;
                if (left > 0.0) AddGroundItem(x + 0.5, y, RES_ARROWS, 0, left);   // (r is invalid from here)
            } else if (left > 0.0) {
                r.Type = RES_ARROWS; r.Kind = 0; r.Amount = left;
            } else {
                r.IsActive = false;
            }
        } else {
            takeArrows();                              // Arrows only; the bow stays
        }
        break;
    case RES_ARROWS:
        takeArrows();
        if (r.Amount < 1.0) r.IsActive = false;
        break;
    case RES_MELEE: {
        const unsigned char old = h.MeleeType;
        h.MeleeType = r.Kind;
        if (old > MW_NONE && old < MW_TYPE_COUNT) r.Kind = old;   // Swapped: their old one stays
        else r.IsActive = false;
        break;
    }
    case RES_FOOD: {
        const double take = (std::min)(r.Amount, MAX_CARRY_FOOD_DAYS - h.FoodDays);
        h.FoodDays += take; r.Amount -= take;
        if (r.Amount < 0.05) r.IsActive = false;
        break;
    }
    case RES_WATER: {
        const double take = (std::min)(r.Amount, MAX_CARRY_WATER_DAYS - h.WaterDays);
        h.WaterDays += take; r.Amount -= take;
        if (r.Amount < 0.05) r.IsActive = false;
        break;
    }
    default:
        break;
    }
    ++m_ItemsPickedThisStep;
    m_ItemsDirty = true;
}

void SimulationEngine::RebuildItemIndex() {
    if (!m_ItemsDirty) return;
    m_ItemsDirty = false;
    m_ItemCells.clear();
    m_ActiveItems = 0;
    for (int i = 0; i < (int)m_Resources.size(); ++i) {
        const SimResource& r = m_Resources[i];
        if (!r.IsActive) continue;
        ++m_ActiveItems;
        m_ItemCells.push_back({ ItemCellKey(ItemCell(r.X), ItemCell(r.Y)), i });
    }
    std::sort(m_ItemCells.begin(), m_ItemCells.end());
}

bool SimulationEngine::NearestWantedItem(const Human& h, double range, double& x, double& y) const {
    if (m_ItemCells.empty()) return false;
    double best = range;
    bool found = false;
    for (int cy = ItemCell(h.Y - range); cy <= ItemCell(h.Y + range); ++cy)
        for (int cx = ItemCell(h.X - range); cx <= ItemCell(h.X + range); ++cx) {
            const long long key = ItemCellKey(cx, cy);
            auto it = std::lower_bound(m_ItemCells.begin(), m_ItemCells.end(), std::make_pair(key, -1));
            for (; it != m_ItemCells.end() && it->first == key; ++it) {
                const SimResource& r = m_Resources[it->second];
                const double d = FastHypot(r.X - h.X, r.Y - h.Y);
                if (d >= best || ItemWanted(h, r) <= 0.0) continue;
                if (m_Params.UseLineOfSight && d > PICKUP_METERS && SightDistance(h.X, h.Y, r.X, r.Y, h.InsideBuilding, -1) < 0.0) continue;
                best = d; x = r.X; y = r.Y; found = true;
            }
        }
    return found;
}

void SimulationEngine::CollectGroundItems() {
    if (!m_Params.UseGroundItems || m_ActiveItems == 0) return;
    std::vector<std::pair<double, int>> near;
    const int count = (int)m_Resources.size();   // Piles left behind by a swap are looked at next tick
    for (int i = 0; i < count; ++i) {
        if (!m_Resources[i].IsActive) continue;
        const double x = m_Resources[i].X, y = m_Resources[i].Y;
        near.clear();
        m_HumanNearGrid.ForEachNear(x, y, PICKUP_METERS, [&](int j) {
            const Human& h = Humans[j];
            if (!h.IsActive || h.IsInfected || IsInside(h)) return;
            const double d = FastHypot(h.X - x, h.Y - y);
            if (d <= PICKUP_METERS) near.push_back({ d, j });
        }, SimProfile::Q_HUMAN_OTHER);
        if (near.empty()) continue;
        std::sort(near.begin(), near.end());   // Nearest first
        for (const auto& [d, j] : near) {
            if (!m_Resources[i].IsActive) break;
            if (ItemWanted(Humans[j], m_Resources[i]) > 0.0) TakeItem(Humans[j], i);
        }
    }
}
