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
}

std::vector<EditField> SimulationEngine::GetEditFields(int selType, int id) {
    PriorityLock lock(*this);
    std::vector<EditField> out;
    if (selType == SEL_HUMAN) {
        if (id < 0 || id >= (int)Humans.size() || !Humans[id].IsActive) return out;
        const Human& h = Humans[id];
        out.push_back(F("health", "Health", h.HealthHP, 0, 100));
        out.push_back(F("energy", "Energy", h.Energy, 0, 1, EditField::REAL, 0.1));
        out.push_back(F("food", "Food (days)", h.FoodDays, 0, 60));
        out.push_back(F("water", "Water (days)", h.WaterDays, 0, 60));
        out.push_back(F("guns", "Guns", h.NumGuns, 0, MAX_CARRY_GUNS, EditField::INT));
        out.push_back(F("ammo", "Ammunition", h.AmmoCount, 0, 1000, EditField::INT, 10));
        out.push_back(F("loyalty", "Loyalty", h.Loyalty, 0, 1, EditField::REAL, 0.1));
        out.push_back(F("age", "Age", h.Age, 0, 100, EditField::INT));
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
            else if (key == "age") h.Age = std::clamp((int)std::lround(v), 0, 110);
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
