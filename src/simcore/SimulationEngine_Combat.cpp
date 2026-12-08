#include "SimulationEngine.h"
#include <algorithm>
#include <cmath>
#include <random>
#include <unordered_map>

void SimulationEngine::ResolveCombat(double dt, const std::vector<int>* humanSubset) {
    // 1. CLEANUP INACTIVE ENCOUNTERS
    // ---------------------------------------------------------
    for (auto it = m_ActiveEncounters.begin(); it != m_ActiveEncounters.end(); ) {
        CombatEncounter& enc = it->second;

        // Safety check
        if (enc.HumanID < 0 || enc.HumanID >= Humans.size()) { it = m_ActiveEncounters.erase(it); continue; }

        Human& h = Humans[enc.HumanID];

        // Criterion to keep encounter alive:
        // Human must be Active AND in STATE_COMBAT
        bool keepAlive = h.IsActive && (h.State == STATE_COMBAT);

        if (!keepAlive) {
            // End the encounter
            enc.IsActive = false;
            enc.EndTime = m_Params.CurrentTimeOfDay;
            m_HistoryEncounters.push_back(enc); // Archive it

            h.CurrentEncounterID = -1;
            // If human is still alive but combat ended, ensure state is roaming
            if (h.IsActive && h.State == STATE_COMBAT) {
                h.State = STATE_ROAMING;
            }
            it = m_ActiveEncounters.erase(it);
        }
        else {
            ++it;
        }
    }

    // 2. PROCESS COMBAT & SCANS
    // ---------------------------------------------------------
    // Each human only checks zombies near them (m_ZombieGrid is rebuilt after zombies move);
    // bites apply to every human, armed or not. Movement/state decisions belong to the human AI,
    // this pass only resolves bites and shooting.
    const double range = (std::max)(m_Params.Config.GunKillRange, 1.0);
    // Parallel scan (read-only) for the few humans with any zombie in range; results stay in index order,
    // so the serial pass below behaves exactly as a full loop would.
    const int count = humanSubset ? (int)humanSubset->size() : (int)Humans.size();
    m_CombatScan.resize(m_pWorkers ? m_pWorkers->Size() : 1);
    for (auto& v : m_CombatScan) v.clear();
    ParallelFor(count, [&](int begin, int end, unsigned slice) {
        for (int k = begin; k < end; ++k) {
            const int i = humanSubset ? (*humanSubset)[k] : k;
            const Human& h = Humans[i];
            if (!h.IsActive) continue;
            // Only a zombie within gun range now, or within bite range at the closest point of this tick's
            // movement, can matter below; the grid cells (250 m) hold many more that would just be skipped there.
            bool any = false;
            m_ZombieGrid.ForEachNear(h.X, h.Y, range, [&](int zi) {
                if (any) return;
                const Zombie& z = Zombies[zi];
                if (!z.IsActive) return;
                if (std::hypot(h.X - z.X, h.Y - z.Y) <= range) { any = true; return; }
                const double rx = h.PrevX - z.PrevX, ry = h.PrevY - z.PrevY;
                const double vx = (h.X - z.X) - rx, vy = (h.Y - z.Y) - ry, vv = vx * vx + vy * vy;
                const double t = (vv > 1e-12) ? (std::max)(0.0, (std::min)(1.0, -(rx * vx + ry * vy) / vv)) : 1.0;
                if (std::hypot(rx + t * vx, ry + t * vy) < 1.0) any = true;
            }, SimProfile::Q_COMBAT_SCAN);
            if (any) m_CombatScan[slice].push_back(i);
        }
    });
    std::vector<int> nearby, targets;
    for (const auto& sliceList : m_CombatScan) for (const int hIdx : sliceList) {
        Human& h = Humans[hIdx];
        if (!h.IsActive) continue;   // Sheltering indoors no longer makes people immune to bites

        nearby.clear();
        m_ZombieGrid.ForEachNear(h.X, h.Y, range, [&](int zi) { nearby.push_back(zi); }, SimProfile::Q_COMBAT_RESOLVE);
        if (nearby.empty()) continue;

        // Only a human who has noticed the threat and chosen to fight (human AI sets STATE_COMBAT) shoots,
        // and only at zombies they can actually see: at night detection range is far below gun range.
        const bool armed = (h.NumGuns > 0 && h.AmmoCount > 0) && h.State == STATE_COMBAT;
        const double shootRange = (std::min)(m_Params.Config.GunKillRange, GetDetectionRange(false, GetGridIdx(h.X, h.Y)));

        // Search for Targets (and bites)
        targets.clear();
        for (int i : nearby) {
            if (!Zombies[i].IsActive) continue;

            double d = GetDistance(h.X, h.Y, Zombies[i].X, Zombies[i].Y);

            // ZOMBIE BITE LOGIC
            // If zombie is extremely close, the human is bitten and turns immediately.
            // Closest approach during the tick (both moved in straight lines), so a fast pass doesn't skip a bite.
            const Zombie& zz = Zombies[i];
            const double rx = h.PrevX - zz.PrevX, ry = h.PrevY - zz.PrevY;
            const double vx = (h.X - zz.X) - rx, vy = (h.Y - zz.Y) - ry, vv = vx * vx + vy * vy;
            const double tMin = (vv > 1e-12) ? (std::max)(0.0, (std::min)(1.0, -(rx * vx + ry * vy) / vv)) : 1.0;
            const double sweptD = (std::min)(d, std::hypot(rx + tMin * vx, ry + tMin * vy));
            if (sweptD < 1.0 && !IsInside(h)) { // 1 meter bite range; walls protect people who went indoors until breached
                AddCombatEvent(CEV_BITE, h.X, h.Y, Zombies[i].X, Zombies[i].Y);

                AttackEvent ae;
                ae.HumanID = h.ID; ae.ZombieID = Zombies[i].ID;
                ae.X = h.X; ae.Y = h.Y;
                ae.HumanSurvived = false;
                ae.Description = "Bitten by Zombie";
                m_AttackLog.push_back(ae);
                m_Stats.HumansInfected++;

                // Previously the human was only flagged (IsActive=false + IsInfected) and Step()'s
                // conversion pass, which requires IsActive, never turned them. Convert here instead.
                h.IsActive = false;
                h.IsInfected = true;
                const double bx = h.X, by = h.Y;
                DropLoot(h);
                SpawnZombieAt(bx, by);  // May reallocate Zombies; nothing below uses zombie references
                break; // Human is done
            }

            if (armed && d <= shootRange) targets.push_back(i);
        }

        // If human died during target scan (bitten), skip
        if (!h.IsActive) continue;

        if (targets.empty()) continue;

        // If we are here, we have targets. ENTER COMBAT STATE.
        h.State = STATE_COMBAT;

        // 3. UPDATE/CREATE ENCOUNTER
        // ---------------------------------------------------------
        CombatEncounter* pEnc = nullptr;
        if (h.CurrentEncounterID != -1 && m_ActiveEncounters.count(h.CurrentEncounterID)) {
            pEnc = &m_ActiveEncounters[h.CurrentEncounterID];
        }
        else {
            // Start New Encounter
            CombatEncounter newEnc;
            newEnc.EncounterID = m_NextEncounterID++;
            newEnc.IsActive = true;
            newEnc.HumanID = h.ID;
            newEnc.StartTime = m_Params.CurrentTimeOfDay;
            newEnc.EndTime = -1;
            newEnc.X = h.X; newEnc.Y = h.Y;
            ConvertXYToLatLon(h.X, h.Y, newEnc.Lat, newEnc.Lon);
            newEnc.NearestIntersection = FindNearestIntersection(h.X, h.Y);
            newEnc.ShotsFired = 0;
            newEnc.ShotsHit = 0;
            newEnc.ZombiesDisabled = 0;
            newEnc.ZombiesInjured = 0;

            h.CurrentEncounterID = newEnc.EncounterID;
            m_ActiveEncounters[newEnc.EncounterID] = newEnc;
            pEnc = &m_ActiveEncounters[newEnc.EncounterID];
        }

        // Update Participants
        for (int tIdx : targets) {
            int zID = Zombies[tIdx].ID;
            bool exists = false;
            for (int ez : pEnc->ZombieIDs) if (ez == zID) { exists = true; break; }
            if (!exists) pEnc->ZombieIDs.push_back(zID);

            if (m_StepLinks.size() < MAX_COMBAT_LINKS) {
                CombatLink l;
                l.HumanX = (float)h.X; l.HumanY = (float)h.Y;
                l.ZombieX = (float)Zombies[tIdx].X; l.ZombieY = (float)Zombies[tIdx].Y;
                l.Engaged = true;
                m_StepLinks.push_back(l);
            }
        }

        // 4. SHOOTING LOGIC
        // ---------------------------------------------------------
        // Shots this step follow a Poisson distribution at HUMAN_FIRE_RATE_PER_SECOND, so a fight plays out
        // the same whatever the step size (a 60 s step can fire many shots; a 0.5 s step usually none or one).
        std::poisson_distribution<int> shotsDist(HUMAN_FIRE_RATE_PER_SECOND * dt);
        int shots = (std::min)(shotsDist(rng), h.AmmoCount);
        std::uniform_real_distribution<double> roll(0.0, 1.0);

        for (int s = 0; s < shots; ++s) {
            // Aim at the nearest target that is still standing.
            int targetIdx = -1;
            double targetDist = 1e9;
            for (int tIdx : targets) {
                if (!Zombies[tIdx].IsActive) continue;
                double d = GetDistance(h.X, h.Y, Zombies[tIdx].X, Zombies[tIdx].Y);
                if (d < targetDist) { targetDist = d; targetIdx = tIdx; }
            }
            if (targetIdx == -1) break;

            Zombie& z = Zombies[targetIdx];
            pEnc->ShotsFired++;
            h.AmmoCount--;

            // Hit Calculation: closer = higher chance.
            double hitChance = HIT_CHANCE_FAR;
            if (targetDist < 10.0) hitChance = HIT_CHANCE_NEAR;
            else if (targetDist < 30.0) hitChance = HIT_CHANCE_MID;

            if (roll(rng) < hitChance) {
                pEnc->ShotsHit++;
                z.Health -= ZOMBIE_HIT_DAMAGE;

                if (z.Health <= 0) {
                    z.IsActive = false;
                    pEnc->ZombiesDisabled++;
                    m_Stats.ZombiesDisabled++;
                    AddCombatEvent(CEV_ZOMBIE_DOWN, h.X, h.Y, z.X, z.Y);
                }
                else {
                    pEnc->ZombiesInjured++;
                    AddCombatEvent(CEV_SHOT_HIT, h.X, h.Y, z.X, z.Y);
                }
            }
            else {
                AddCombatEvent(CEV_SHOT_MISS, h.X, h.Y, z.X, z.Y);
            }
        }
    }
}

// Fortification: people sheltering in a standing building (13+) reinforce it and repair siege damage,
// up to FORTIFY_MAX_FACTOR x its normal strength. Slow work, so it runs with the social update.
void SimulationEngine::FortifyShelters(double elapsedSeconds) {
    std::unordered_map<int, std::pair<int, int>> workers;   // building -> (people, one of them)
    for (const Human& h : Humans) {
        if (!h.IsActive || h.Age < CHILD_AGE || (h.State != STATE_HOME_STAY && h.State != STATE_COMBAT)) continue;
        const int b = ShelterBuildingOf(h);
        if (b >= 0) { auto& w = workers[b]; if (w.first++ == 0) w.second = h.ID; }
    }
    for (const auto& w : workers) {
        SimBuilding& b = m_Buildings[w.first];
        const double cap = b.MaxHealth * FORTIFY_MAX_FACTOR;
        if (b.Health < cap)
            b.Health = (std::min)(cap, b.Health + (std::min)(w.second.first, FORTIFY_MAX_WORKERS) * FORTIFY_HP_PER_PERSON_HOUR * (elapsedSeconds / SECONDS_PER_HOUR));
    }
    UpdateBarricades(workers, elapsedSeconds);   // Families/groups sheltering in shops and offices barricade them
}

void SimulationEngine::UpdateBuildings(double dt) {
    std::map<int, int> siegeCounts;
    for (const auto& z : Zombies) {
        // A besieging zombie batters the building its target is sheltering in.
        if (z.IsActive && z.State == Z_WAITING && z.TargetHumanID >= 0 && z.TargetHumanID < (int)Humans.size()) {
            const int b = ShelterBuildingOf(Humans[z.TargetHumanID]);
            if (b >= 0) siegeCounts[b]++;
        }
    }
    for (auto& p : siegeCounts) {
        if (p.first < 0 || p.first >= m_Buildings.size()) continue;
        SimBuilding& b = m_Buildings[p.first];
        if (b.IsDestroyed) continue;
        double defense = (b.Floors > 5) ? 0.2 : (1.0 / b.Floors);
        const double broken = b.DoorBroken ? BROKEN_DOOR_SIEGE_FACTOR : 1.0;   // A forced door gives way faster
        b.Health -= (p.second * SIEGE_DAMAGE_PER_ZOMBIE_PER_HOUR * (dt / SECONDS_PER_HOUR) * defense * broken);
        if (b.Health <= 0) { b.IsDestroyed = true; m_Stats.BuildingsDestroyed++; }
    }
}

// Thread-safe accessors
std::vector<AttackEvent> SimulationEngine::GetRecentAttacks() {
    PriorityLock lock(*this);
    return m_AttackLog;
}

std::vector<CombatEncounter> SimulationEngine::GetCombatHistory() {
    PriorityLock lock(*this);
    std::vector<CombatEncounter> combined = m_HistoryEncounters;
    for (auto const& pair : m_ActiveEncounters) combined.push_back(pair.second);
    return combined;
}
