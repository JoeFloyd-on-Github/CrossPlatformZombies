#include "SimulationEngine.h"

#include <algorithm>
#include <cmath>

// --- EDITING FROM THE UI ---
// The selection panel lists these fields for the selected person, zombie or building and writes them back.
// Changes take effect on the next step; a snapshot is published straight away so a paused view updates.

namespace {
EditField F(const char* key, const char* label, double v, double lo, double hi, int kind = EditField::REAL, double step = 1.0) {
    EditField f; f.Key = key; f.Label = label; f.Value = v; f.Min = lo; f.Max = hi; f.Kind = kind; f.Step = step;
    return f;
}
EditField Choice(const char* key, const char* label, int index, std::vector<std::string> options) {
    EditField f = F(key, label, index, 0, (double)options.size() - 1, EditField::CHOICE);
    f.Options = std::move(options);
    return f;
}
template <class Spec, size_t N> std::vector<std::string> Names(const Spec (&specs)[N], size_t first) {
    std::vector<std::string> out;
    for (size_t i = first; i < N; ++i) out.push_back(specs[i].Name);
    return out;
}
// Goals the panel can set (the others need a target: a person to find or follow, a place to scavenge).
const int kSettableGoals[] = { GOAL_NONE, GOAL_GO_HOME, GOAL_AT_HOME };
const char* GoalName(int g) {
    switch (g) {
    case GOAL_NONE: return "None (wander)"; case GOAL_GO_HOME: return "Go home"; case GOAL_AT_HOME: return "Stay at home";
    case GOAL_FIND_FAMILY: return "Find family (current)"; case GOAL_FOLLOW: return "Follow someone (current)";
    case GOAL_WAIT: return "Wait to be collected (current)"; case GOAL_SCAVENGE: return "Scavenge (current)";
    case GOAL_GO_SHELTER: return "Go to group shelter (current)"; case GOAL_TO_CACHE: return "Go to group cache (current)"; default: return "Other (current)";
    }
}
}

std::vector<EditField> SimulationEngine::GetEditFields(int selType, int id) {
    PriorityLock lock(*this);
    std::vector<EditField> out;
    if (selType == SEL_HUMAN) {
        if (id < 0 || id >= (int)Humans.size() || !Humans[id].IsActive) return out;
        // Everything but name, age and ID (fixed).
        const Human& h = Humans[id];
        std::vector<std::string> goals;
        int goalIndex = -1;
        for (int k = 0; k < 3; ++k) { goals.push_back(GoalName(kSettableGoals[k])); if (kSettableGoals[k] == h.Goal) goalIndex = k; }
        if (goalIndex < 0) { goals.push_back(GoalName(h.Goal)); goalIndex = 3; }
        out.push_back(Choice("goal", "Goal", goalIndex, goals));
        out.push_back(Choice("sex", "Sex", h.Sex == GENDER_FEMALE ? 1 : 0, { "Male", "Female" }));
        out.push_back(F("health", "Health", h.HealthHP, 0, 100));
        out.push_back(F("energy", "Energy", h.Energy, 0, 1, EditField::REAL, 0.1));
        out.push_back(F("stamina", "Stamina (x normal)", h.EnergyCapacity, 0.3, 2, EditField::REAL, 0.1));
        out.push_back(F("food", "Food (days)", h.FoodDays, 0, 60));
        out.push_back(F("water", "Water (days)", h.WaterDays, 0, 60));
        out.push_back(F("hungry", "Days without food", h.TimeWithoutFood, 0, 60, EditField::REAL, 0.5));
        out.push_back(F("thirsty", "Days without water", h.TimeWithoutWater, 0, 10, EditField::REAL, 0.5));
        out.push_back(F("guns", "Guns", h.NumGuns, 0, MAX_CARRY_GUNS, EditField::INT));
        out.push_back(Choice("gunType", "Gun type", (std::max)(0, (int)h.GunType - 1), Names(GUN_SPECS, 1)));
        out.push_back(F("ammo", "Ammunition", h.AmmoCount, 0, 1000, EditField::INT, 10));
        out.push_back(F("bows", "Bows", h.Bows, 0, 1, EditField::INT));
        out.push_back(Choice("bowType", "Bow type", (std::max)(0, (int)h.BowType - 1), Names(BOW_SPECS, 1)));
        out.push_back(F("arrows", "Arrows", h.Arrows, 0, MAX_CARRY_ARROWS, EditField::INT, 4));
        out.push_back(Choice("melee", "Hand weapon", h.MeleeType < MW_TYPE_COUNT ? h.MeleeType : 0, Names(MELEE_SPECS, 0)));
        out.push_back(F("skill", "Combat skill", h.CombatSkill, 0, 1, EditField::REAL, 0.1));
        out.push_back(F("noise", "Wary of gunfire", h.NoiseAversion, 0, 1, EditField::REAL, 0.1));
        out.push_back(F("loyalty", "Loyalty", h.Loyalty, 0, 1, EditField::REAL, 0.1));
        out.push_back(F("panicked", "Alarmed", h.IsPanicked ? 1 : 0, 0, 1, EditField::BOOL));
        out.push_back(F("infected", "Infected", h.IsInfected ? 1 : 0, 0, 1, EditField::BOOL));
    } else if (selType == SEL_ZOMBIE) {
        const Zombie* z = nullptr;
        for (const Zombie& c : Zombies) if (c.ID == id && c.IsActive) { z = &c; break; }
        if (!z) return out;
        out.push_back(F("health", "Health", z->Health, 0, 100));
        out.push_back(F("decay", "Decay", z->Degradation, 0, 1, EditField::REAL, 0.1));
    } else if (selType == SEL_BUILDING) {
        if (id < 0 || id >= (int)m_Buildings.size()) return out;
        const SimBuilding& b = m_Buildings[id];
        out.push_back(F("health", "Structure", b.Health, 0, b.MaxHealth, EditField::REAL, std::max(1.0, std::round(b.MaxHealth / 10))));
        out.push_back(F("food", "Food store (days)", b.FoodStoreDays, 0, 10000, EditField::REAL, 10));
        out.push_back(F("water", "Water store (days)", b.BottledWaterDays, 0, 10000, EditField::REAL, 10));
        out.push_back(F("guns", "Guns", b.GunStore, 0, 1000, EditField::INT));
        out.push_back(F("ammo", "Ammunition", b.AmmoStore, 0, 100000, EditField::INT, 50));
        out.push_back(F("secure", "Secure (locked)", b.IsSecure ? 1 : 0, 0, 1, EditField::BOOL));
        out.push_back(F("destroyed", "Destroyed", b.IsDestroyed ? 1 : 0, 0, 1, EditField::BOOL));
    }
    return out;
}

void SimulationEngine::SetConfig(const SimConfig& c) {
    PriorityLock lock(*this);
    m_Params.Config = c;
}

bool SimulationEngine::SetEditField(int selType, int id, const std::string& key, double v) {
    bool ok = false;
    {
        PriorityLock lock(*this);
        if (selType == SEL_HUMAN && id >= 0 && id < (int)Humans.size() && Humans[id].IsActive) {
            Human& h = Humans[id];
            ok = true;
            if (key == "health") {
                h.HealthHP = std::clamp(v, 0.0, 100.0);
                if (h.HealthHP <= 0.0) { DropLoot(h); h.IsActive = false; h.State = STATE_DEAD; }   // Dead, doesn't turn
            }
            else if (key == "energy") h.Energy = std::clamp(v, 0.0, 1.0);
            else if (key == "food") { h.FoodDays = std::max(0.0, v); if (v > 0) h.TimeWithoutFood = 0; }
            else if (key == "water") { h.WaterDays = std::max(0.0, v); if (v > 0) h.TimeWithoutWater = 0; }
            else if (key == "guns") h.NumGuns = std::clamp((int)std::lround(v), 0, MAX_CARRY_GUNS);
            else if (key == "ammo") h.AmmoCount = std::max(0, (int)std::lround(v));
            else if (key == "loyalty") h.Loyalty = std::clamp(v, 0.0, 1.0);
            else if (key == "stamina") h.EnergyCapacity = std::clamp(v, 0.3, 2.0);
            else if (key == "hungry") h.TimeWithoutFood = std::max(0.0, v);
            else if (key == "thirsty") h.TimeWithoutWater = std::max(0.0, v);
            else if (key == "gunType") h.GunType = (unsigned char)std::clamp(1 + (int)std::lround(v), 1, (int)GUN_TYPE_COUNT - 1);
            else if (key == "bows") h.Bows = std::clamp((int)std::lround(v), 0, 1);
            else if (key == "bowType") h.BowType = (unsigned char)std::clamp(1 + (int)std::lround(v), 1, (int)BOW_TYPE_COUNT - 1);
            else if (key == "arrows") h.Arrows = std::clamp((int)std::lround(v), 0, MAX_CARRY_ARROWS);
            else if (key == "melee") h.MeleeType = (unsigned char)std::clamp((int)std::lround(v), 0, (int)MW_TYPE_COUNT - 1);
            else if (key == "skill") h.CombatSkill = (float)std::clamp(v, 0.0, 1.0);
            else if (key == "noise") h.NoiseAversion = (float)std::clamp(v, 0.0, 1.0);
            else if (key == "panicked") { h.IsPanicked = v >= 0.5; h.RefugeTimer = h.IsPanicked ? HUMAN_ALERT_SECONDS : 0.0; }
            else if (key == "sex") h.Sex = v >= 0.5 ? GENDER_FEMALE : GENDER_MALE;
            else if (key == "goal") {
                const int k = (int)std::lround(v);
                if (k < 0 || k >= 3) ok = false;   // The current, unsettable goal: no change
                else if (kSettableGoals[k] != h.Goal) {
                    h.Goal = kSettableGoals[k]; h.GoalHumanID = -1; h.GoalBestDist = 1e18; h.GoalStuckSeconds = 0.0; h.CrossCountrySeconds = 0.0;
                    h.Route.clear(); h.RouteIndex = 0;
                }
            }
            else if (key == "infected") h.IsInfected = v >= 0.5;   // Turns at the end of the next step
            else ok = false;
        } else if (selType == SEL_ZOMBIE) {
            for (Zombie& z : Zombies) {
                if (z.ID != id || !z.IsActive) continue;
                ok = true;
                if (key == "health") { z.Health = std::clamp(v, 0.0, 100.0); if (z.Health <= 0.0) { z.IsActive = false; m_Stats.ZombiesDisabled++; } }
                else if (key == "decay") z.Degradation = std::clamp(v, 0.0, 1.0);
                else ok = false;
                break;
            }
        } else if (selType == SEL_BUILDING && id >= 0 && id < (int)m_Buildings.size()) {
            SimBuilding& b = m_Buildings[id];
            ok = true;
            if (key == "health") { b.Health = std::clamp(v, 0.0, b.MaxHealth); b.IsDestroyed = b.Health <= 0.0; }
            else if (key == "food") b.FoodStoreDays = std::max(0.0, v);
            else if (key == "water") b.BottledWaterDays = std::max(0.0, v);
            else if (key == "guns") b.GunStore = std::max(0, (int)std::lround(v));
            else if (key == "ammo") b.AmmoStore = std::max(0, (int)std::lround(v));
            else if (key == "secure") b.IsSecure = v >= 0.5;
            else if (key == "destroyed") { b.IsDestroyed = v >= 0.5; b.Health = b.IsDestroyed ? 0.0 : b.MaxHealth; }
            else ok = false;
        }
    }
    if (ok) PublishSnapshot();
    return ok;
}
