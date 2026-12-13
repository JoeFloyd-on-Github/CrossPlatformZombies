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
                if (FastHypot(h.X - z.X, h.Y - z.Y) <= range) { any = true; return; }
                const double rx = h.PrevX - z.PrevX, ry = h.PrevY - z.PrevY;
                const double vx = (h.X - z.X) - rx, vy = (h.Y - z.Y) - ry, vv = vx * vx + vy * vy;
                const double t = (vv > 1e-12) ? (std::max)(0.0, (std::min)(1.0, -(rx * vx + ry * vy) / vv)) : 1.0;
                if (FastHypot(rx + t * vx, ry + t * vy) < 1.0) any = true;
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

        // Only a human who has noticed the threat and chosen to fight (human AI sets STATE_COMBAT and the weapon)
        // shoots, and only at zombies they can actually see: at night detection range is far below gun range.
        const bool hasGun = h.NumGuns > 0 && h.AmmoCount > 0, hasBow = h.Bows > 0 && h.Arrows > 0;
        const int weapon = !m_Params.UseWeaponTactics ? (hasGun ? WEAPON_GUN : WEAPON_NONE) : h.Weapon;
        const bool armed = h.State == STATE_COMBAT && ((weapon == WEAPON_GUN && hasGun) || (weapon == WEAPON_BOW && hasBow));
        const GunSpec& gunSpec = GunOf(h);
        const BowSpec& bowSpec = BowOf(h);
        const double weaponRange = weapon == WEAPON_BOW ? bowSpec.Range :
                                   m_Params.UseWeaponTactics ? (std::min)(gunSpec.Range, m_Params.Config.GunKillRange) : m_Params.Config.GunKillRange;
        const double shootRange = (std::min)(weaponRange, GetDetectionRange(false, GetGridIdx(h.X, h.Y)));
        // Melee (UseMeleeDefense): zombies in contact this tick (at their nearest), counted once per person.
        auto sweptDist = [&](const Zombie& zz) {
            const double rx = h.PrevX - zz.PrevX, ry = h.PrevY - zz.PrevY;
            const double vx = (h.X - zz.X) - rx, vy = (h.Y - zz.Y) - ry, vv = vx * vx + vy * vy;
            const double tMin = (vv > 1e-12) ? (std::max)(0.0, (std::min)(1.0, -(rx * vx + ry * vy) / vv)) : 1.0;
            return (std::min)(FastHypot(h.X - zz.X, h.Y - zz.Y), FastHypot(rx + tMin * vx, ry + tMin * vy));
        };
        int inContact = -1;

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
            const double sweptD = (std::min)(d, FastHypot(rx + tMin * vx, ry + tMin * vy));
            // Same side of the walls: both outdoors, or a zombie that rose inside the building the person is in.
            const bool inH = IsInside(h);
            const bool sameSide = zz.InsideBuilding >= 0 ? (inH && h.InsideBuilding == zz.InsideBuilding) : !inH;
            if (sweptD < 1.0 && sameSide && m_Params.UseMeleeDefense) {
                // A fight, not a certain bite: weapon, age, health, energy and skill against the number in contact.
                Zombie& zm = Zombies[i];
                if (zm.StunSeconds > 0.0) continue;   // Knocked back: can't bite yet
                if (inContact < 0) {
                    inContact = 0;
                    for (int j : nearby) if (Zombies[j].IsActive && Zombies[j].StunSeconds <= 0.0 && sweptDist(Zombies[j]) < MELEE_CONTACT_METERS) ++inContact;
                    inContact = (std::max)(1, inContact);
                }
                const double A = MeleeStrength(h) * MELEE_WIN_K;
                h.LastMeleeSeconds = SimSeconds();
                if (d > 1e-6) { h.FaceX = (float)((zm.X - h.X) / d); h.FaceY = (float)((zm.Y - h.Y) / d); }
                std::uniform_real_distribution<double> r01(0.0, 1.0);
                if (r01(rng) < A / (A + (double)inContact * inContact)) {
                    m_Stats.MeleeWins++;
                    LearnFromFight(h, SKILL_PER_MELEE_WIN);
                    const double skill = m_Params.UseCombatSkill ? h.CombatSkill : 0.0;
                    if (r01(rng) < (std::min)(0.95, MELEE_KILL_BASE * MeleeWeaponFactor(h) * (1.0 + skill))) {
                        zm.IsActive = false;
                        m_Stats.ZombiesDisabled++; m_Stats.KillsMelee++;
                        if (m_Params.UseGroupStanding && zm.TargetHumanID >= 0 && zm.TargetHumanID != hIdx) m_HelpEvents.push_back({ zm.TargetHumanID, hIdx });
                        LearnFromFight(h, SKILL_PER_KILL);
                        AddCombatEvent(CEV_ZOMBIE_DOWN, h.X, h.Y, zm.X, zm.Y);
                    } else {
                        zm.StunSeconds = MELEE_STUN_SECONDS;
                        AddCombatEvent(CEV_SHOT_HIT, h.X, h.Y, zm.X, zm.Y);
                    }
                    --inContact;
                    if (inContact < 1) inContact = 1;
                    continue;
                }
                m_Stats.MeleeLosses++;
            }
            if (sweptD < 1.0 && sameSide) { // 1 meter bite range; walls protect people who went indoors until breached
                // A decayed zombie's bite often fails to break the skin (UseDecayWeakens).
                if (m_Params.UseDecayWeakens && std::uniform_real_distribution<double>(0.0, 1.0)(rng) < Zombies[i].Degradation) continue;
                AddCombatEvent(CEV_BITE, h.X, h.Y, Zombies[i].X, Zombies[i].Y);

                AttackEvent ae;
                ae.HumanID = h.ID; ae.ZombieID = Zombies[i].ID;
                ae.X = h.X; ae.Y = h.Y;
                ae.HumanSurvived = false;
                ae.Description = "Bitten by Zombie";
                m_AttackLog.push_back(ae);
                m_Stats.HumansInfected++;

                // Turns at once, keeping their name (indoors, inside the building, with UseDeadRise).
                KillHuman(h, DEATH_BITE, 0.0);   // May reallocate Zombies; nothing below uses zombie references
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
        const bool bow = weapon == WEAPON_BOW;
        const bool typed = m_Params.UseWeaponTactics;   // Weapon types (otherwise every gun is the original one)
        std::poisson_distribution<int> shotsDist((bow ? bowSpec.RatePerSecond : HUMAN_FIRE_RATE_PER_SECOND * (typed ? gunSpec.RateFactor : 1.0)) * dt);
        int shots = (std::min)(shotsDist(rng), bow ? h.Arrows : h.AmmoCount);
        if (shots > 0 && !bow) {
            m_GunshotsThisStep += shots;
            if (m_Params.UseSiegeDrive || m_Params.UseWeaponTactics) {   // Gunfire is heard: it draws zombies and stirs up sieges (DeliverSounds)
                SoundEvent e; e.X = (float)h.X; e.Y = (float)h.Y; e.Radius = (float)(typed ? gunSpec.HearMeters : GUNSHOT_HEAR_METERS); e.Kind = SOUND_GUNSHOT; e.Source = hIdx;
                EmitSoundSerial(e);
            }
        }
        if (shots > 0 && bow) m_BowShotsThisStep += shots;   // Silent
        const double skill = m_Params.UseCombatSkill ? h.CombatSkill : 0.0;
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
            if (targetDist > 1e-6) { h.FaceX = (float)((z.X - h.X) / targetDist); h.FaceY = (float)((z.Y - h.Y) / targetDist); }
            (bow ? h.LastBowSeconds : h.LastShotSeconds) = SimSeconds();   // LastShotSeconds: gunshots (the noise lesson)
            if (!bow) h.AmmoCount--;
            else if (roll(rng) >= ARROW_RECOVER_CHANCE) h.Arrows--;   // Some arrows are picked up again

            // Hit Calculation: closer = higher chance; bows a little less; training and experience more.
            double hitChance = HIT_CHANCE_FAR * (typed && !bow ? gunSpec.HitFar : 1.0);
            if (targetDist < 10.0) hitChance = HIT_CHANCE_NEAR * (typed && !bow ? gunSpec.HitNear : 1.0);
            else if (targetDist < 30.0) hitChance = HIT_CHANCE_MID * (typed && !bow ? gunSpec.HitMid : 1.0);
            if (bow) hitChance *= bowSpec.HitFactor;
            hitChance = (std::min)(0.95, hitChance * (1.0 + skill));

            if (roll(rng) < hitChance) {
                pEnc->ShotsHit++;
                z.Health -= bow ? bowSpec.Damage : (typed ? gunSpec.Damage : ZOMBIE_HIT_DAMAGE);

                if (z.Health <= 0) {
                    z.IsActive = false;
                    pEnc->ZombiesDisabled++;
                    m_Stats.ZombiesDisabled++;
                    if (bow) m_Stats.KillsBow++; else m_Stats.KillsGun++;
                    if (m_Params.UseGroupStanding && z.TargetHumanID >= 0 && z.TargetHumanID != hIdx) m_HelpEvents.push_back({ z.TargetHumanID, hIdx });
                    LearnFromFight(h, SKILL_PER_KILL);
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

namespace {
double PolygonPerimeter(const SimPolygon& p) {
    double s = 0.0;
    for (size_t i = 0; i < p.size(); ++i) { const SimPoint& a = p[i]; const SimPoint& b = p[(i + 1) % p.size()]; s += FastHypot(b.x - a.x, b.y - a.y); }
    return s;
}
}

void SimulationEngine::UpdateBuildings(double dt) {
    std::map<int, int> siegeCounts;
    std::map<int, double> siegeStrength;   // Sum of the besiegers' strength (1 - decay with UseDecayWeakens)
    long besieging = 0;
    for (const auto& z : Zombies) {
        if (!z.IsActive || z.State != Z_WAITING) continue;
        const double strength = m_Params.UseDecayWeakens ? (std::max)(0.0, 1.0 - z.Degradation) : 1.0;
        if (m_Params.UseSiegeDrive) {
            // The building it is besieging (it stays at the walls whether or not it still sees anyone inside).
            if (z.SiegeBuilding >= 0) { siegeCounts[z.SiegeBuilding]++; siegeStrength[z.SiegeBuilding] += strength; ++besieging; }
        } else if (z.TargetHumanID >= 0 && z.TargetHumanID < (int)Humans.size()) {
            // A besieging zombie batters the building its target is sheltering in.
            const int b = ShelterBuildingOf(Humans[z.TargetHumanID]);
            if (b >= 0) { siegeCounts[b]++; siegeStrength[b] += strength; ++besieging; }
        }
    }
    m_Stats.Besieging = besieging;
    for (SimBuilding& b : m_Buildings) b.Besiegers = 0;
    for (const auto& p : siegeCounts) if (p.first >= 0 && p.first < (int)m_Buildings.size()) m_Buildings[p.first].Besiegers = p.second;
    for (auto& p : siegeCounts) {
        if (p.first < 0 || p.first >= m_Buildings.size()) continue;
        SimBuilding& b = m_Buildings[p.first];
        if (b.IsDestroyed) continue;
        double defense = (b.Floors > 5) ? 0.2 : (1.0 / b.Floors);
        const double broken = b.DoorBroken ? BROKEN_DOOR_SIEGE_FACTOR : 1.0;   // A forced door gives way faster
        double attackers = p.second;
        if (m_Params.UseSiegeCrowdDamage) {
            // Zombies piling against the walls do more together than apart: n^SIEGE_CROWD_EXPONENT, with n capped by
            // how many fit along the building's outline.
            const double outline = b.geometry.size() >= 3 ? PolygonPerimeter(b.geometry) : 4.0 * std::sqrt((std::max)(b.Area, 1.0));
            const double fit = (std::max)(2.0, outline / SIEGE_WALL_METERS_PER_ZOMBIE);
            attackers = std::pow((std::min)(attackers, fit), SIEGE_CROWD_EXPONENT);
        }
        attackers *= siegeStrength[p.first] / (std::max)(1, p.second);   // Their mean strength
        b.Health -= (attackers * m_Params.Config.SiegeDamagePerZombiePerHour * (dt / SECONDS_PER_HOUR) * defense * broken);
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
