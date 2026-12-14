#include "SimulationEngine.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <iostream>

// Family members and fellow members of h's groups (those whose strongest group is that group). These are the only people the
// protect and reunite checks can pick, so walking these short lists replaces a spatial query that, at a
// school or in a crowded home, returned hundreds or thousands of strangers.
template <class Fn>
void SimulationEngine::ForEachKin(const Human& h, int self, Fn&& fn) const {
    auto visit = [&](int j) {
        if (j == self || !BriefIsCurrent(j)) return;
        const HumanBrief& o = m_Brief[j];
        if (o.Flags & HB_ACTIVE) fn(j, o);
    };
    if (h.FamilyID >= 0 && h.FamilyID < (int)m_Families.size())
        for (int j : m_Families[h.FamilyID].Members) visit(j);
    for (int g = 0; g < h.NumGroups; ++g) {
        const int gid = h.Groups[g].GroupID;
        if (h.Groups[g].Allegiance <= 0.0 || gid < 0 || gid >= (int)m_Groups.size()) continue;
        for (int j : m_Groups[gid].Members)
            if (BriefIsCurrent(j) && m_Brief[j].TopGroup == gid && (m_Brief[j].FamilyID != h.FamilyID || h.FamilyID < 0)) visit(j);
    }
}

// --- SPAWNING & INTERACTION IMPLEMENTATIONS ---

void SimulationEngine::SpawnHumanAt(double x, double y) {
    PriorityLock lock(*this);
    Human h;
    h.ID = (int)Humans.size(); // Must equal the index: combat encounters look humans up by ID
    h.IsActive = true;
    h.X = x;
    h.Y = y;
    h.State = STATE_ROAMING;
    h.FoodDays = 3.0; // Default small amount
    h.WaterDays = 3.0;
    std::mt19937 rng((unsigned)Humans.size() * 7919u + 17u);
    InitCombatProfile(h, rng);
    {
        const int culture = SimNames::PickCulture(rng);
        NameHuman(h, culture, SimNames::PickFamily(culture, rng), rng);
    }
    Humans.push_back(h);
}

void SimulationEngine::SpawnZombieAt(double x, double y) {
    PriorityLock lock(*this);
    Zombie z;
    z.ID = (int)Zombies.size() + 50000; // Offset ID
    z.IsActive = true;
    z.X = x;
    z.Y = y;
    z.OriginX = x;
    z.OriginY = y;
    z.Health = 100.0;
    Zombies.push_back(z);
}

void SimulationEngine::RemoveNearestEntity(double x, double y, double radiusMeters, bool removeHuman) {
    PriorityLock lock(*this);

    // Previously both the nearest human AND the nearest zombie were removed, whichever menu item was used.
    if (removeHuman) {
        int bestH = -1;
        double minDH = radiusMeters;
        for (int i = 0; i < (int)Humans.size(); ++i) {
            if (!Humans[i].IsActive) continue;
            double d = GetDistance(x, y, Humans[i].X, Humans[i].Y);
            if (d < minDH) { minDH = d; bestH = i; }
        }
        if (bestH != -1) Humans[bestH].IsActive = false;
    }
    else {
        int bestZ = -1;
        double minDZ = radiusMeters;
        for (int i = 0; i < (int)Zombies.size(); ++i) {
            if (!Zombies[i].IsActive) continue;
            double d = GetDistance(x, y, Zombies[i].X, Zombies[i].Y);
            if (d < minDZ) { minDZ = d; bestZ = i; }
        }
        if (bestZ != -1) Zombies[bestZ].IsActive = false;
    }
}


// --- EXISTING UPDATE SLICES ---

void SimulationEngine::UpdateHumanSlice(int startIdx, int endIdx, double dtSeconds, int seedOffset) {
    static thread_local std::mt19937 t_rng(static_cast<unsigned int>(std::hash<std::thread::id>{}(std::this_thread::get_id()) + seedOffset));
    const double dtDays = dtSeconds / SECONDS_PER_DAY;

    for (int k = startIdx; k < endIdx; k++) {
        const int i = m_pHumanList ? (*m_pHumanList)[k] : k;
        Human& h = Humans[i];
        if (!h.IsActive || h.IsInfected) continue;
        SimProfile::Section_ secStart(SimProfile::S_H_START);

        // --- CONSUMPTION & SURVIVAL ---
        // Food
        if (h.FoodDays > 0) {
            h.FoodDays -= dtDays;
            if (h.FoodDays < 0) h.FoodDays = 0;
            h.TimeWithoutFood = 0;
        }
        else {
            h.TimeWithoutFood += dtDays;
            if (h.TimeWithoutFood >= DEATH_DAYS_NO_FOOD) {
                h.IsInfected = true; // Flag for death in main loop
                continue;
            }
        }

        // Water
        if (h.WaterDays > 0) {
            h.WaterDays -= dtDays;
            if (h.WaterDays < 0) h.WaterDays = 0;
            h.TimeWithoutWater = 0;
        }
        else {
            h.TimeWithoutWater += dtDays;
            if (h.TimeWithoutWater >= DEATH_DAYS_NO_WATER) {
                h.IsInfected = true; // Flag for death in main loop
                continue;
            }
        }

        h.History.push_front({ h.X, h.Y });
        if (h.History.size() > 100) h.History.pop_back();

        int currentGridIdx = GetGridIdx(h.X, h.Y);
        double currentSpeed = GetTerrainSpeed(currentGridIdx, false) * dtSeconds * HumanSpeedFactor(h); // metres this step (age/injury)
        // With line of sight, forest is handled along the sight line, so the range itself is the open-ground one.
        const bool los = m_Params.UseLineOfSight;
        double detectRange = GetDetectionRange(false, los ? -1 : currentGridIdx);

        // Walked out of the building they were in (or it fell): no longer indoors.
        if (h.InsideBuilding >= 0 && !IsInside(h)) h.InsideBuilding = -1;
        // Fieldcraft grows with time outdoors (UseFieldcraft).
        if (m_Params.UseFieldcraft && h.Age >= CHILD_AGE && h.InsideBuilding < 0 && h.State != STATE_HOME_STAY)
            h.Fieldcraft = (float)(h.Fieldcraft + FIELDCRAFT_GAIN_PER_HOUR * (dtSeconds / SECONDS_PER_HOUR) * (1.0 - h.Fieldcraft));

        // --- RESOURCE SCAVENGING FROM BUILDINGS ---
        // Only from the building they are in (with building access on, that means they went in through a door).
        if (currentGridIdx != -1) {
            const GridNode& n = WorldGrid[currentGridIdx];
            // A ruin can be searched by anyone standing in it, a third as fast (UseRuins).
            const bool rubble = IsRubble(n);
            if (n.BuildingRefID != -1 && (rubble || (!m_Buildings[n.BuildingRefID].IsDestroyed &&
                (!m_Params.UseBuildingAccess || n.BuildingRefID == h.InsideBuilding)))) {
                SimBuilding& b = m_Buildings[n.BuildingRefID];
                // Several slices can scavenge the same building in one step; serialize access to its stores.
                std::lock_guard<std::mutex> bLock(m_BuildingLocks[(size_t)n.BuildingRefID % BUILDING_LOCK_STRIPES]);

                const bool atCache = !rubble && m_Params.UseGroupCaches && n.BuildingRefID == CacheOf(i);
                // In rubble, at most this share of a full load turns up this tick; weapons with that chance.
                const double rubblePace = rubble ? (std::min)(1.0, dtSeconds / (RUBBLE_SEARCH_FACTOR * SCAVENGE_BUILDING_SECONDS)) : 1.0;
                const bool rubbleFind = !rubble || std::uniform_real_distribution<double>(0.0, 1.0)(t_rng) < rubblePace;
                if (atCache) {
                    // Their group's cache (UseGroupCaches): keep a little on them, put the rest in, and draw back up to
                    // that; when it runs low, the leader rations it.
                    const bool tapsOn = m_Params.TotalSimDays < WATER_PRESSURE_FAIL_DAY;
                    const double users = (std::max)(1, m_Groups[m_Brief[i].TopGroup].CacheUsers);
                    const double share = (tapsOn ? b.FoodStoreDays : (std::min)(b.FoodStoreDays, b.BottledWaterDays)) / users;
                    // Anything over CACHE_KEEP_DAYS goes in; rationing only lowers what they draw (so a cache at the ration
                    // line doesn't see the same day put in and taken out again every tick).
                    const double draw = share < CACHE_RATION_DAYS ? CACHE_RATION_KEEP_DAYS : CACHE_KEEP_DAYS;
                    double put = 0.0;
                    auto settle = [&](double& carried, double& store) {
                        if (carried > CACHE_KEEP_DAYS) { put += carried - CACHE_KEEP_DAYS; store += carried - CACHE_KEEP_DAYS; carried = CACHE_KEEP_DAYS; }
                        else if (carried < draw && store > 0.0) { const double take = (std::min)(draw - carried, store); carried += take; store -= take; }
                    };
                    settle(h.FoodDays, b.FoodStoreDays);
                    if (tapsOn) h.WaterDays = MAX_CARRY_WATER_DAYS;   // Taps still run
                    else settle(h.WaterDays, b.BottledWaterDays);
                    if (put > 0.0) m_CacheDepositCentidays += (long long)std::llround(put * 100.0);
                }

                // SCAVENGE FOOD
                if (!atCache && h.FoodDays < MAX_CARRY_FOOD_DAYS && b.FoodStoreDays > 0) {
                    double needed = (std::min)(MAX_CARRY_FOOD_DAYS - h.FoodDays, MAX_CARRY_FOOD_DAYS * rubblePace);
                    double take = (std::min)(needed, b.FoodStoreDays);
                    h.FoodDays += take;
                    b.FoodStoreDays -= take;
                }

                // SCAVENGE WATER
                double waterNeeded = MAX_CARRY_WATER_DAYS - h.WaterDays;
                if (!atCache && waterNeeded > 0) {
                    if (m_Params.TotalSimDays < WATER_PRESSURE_FAIL_DAY) {
                        // Unlimited Water in buildings
                        h.WaterDays = MAX_CARRY_WATER_DAYS;
                    }
                    else {
                        // Bottled Water Only
                        if (b.BottledWaterDays > 0) {
                            double take = (std::min)((std::min)(waterNeeded, MAX_CARRY_WATER_DAYS * rubblePace), b.BottledWaterDays);
                            h.WaterDays += take;
                            b.BottledWaterDays -= take;
                        }
                    }
                }

                // SCAVENGE GUNS
                if (rubbleFind && h.NumGuns < MAX_CARRY_GUNS && b.GunStore > 0) {
                    if (h.NumGuns == 0) h.GunType = FoundGunType(n.BuildingRefID, i);   // Handgun, shotgun or rifle
                    h.NumGuns++;
                    // Removed legacy bool assignment
                    b.GunStore--;
                }

                // SCAVENGE AMMO
                if (rubbleFind && h.AmmoCount < MAX_CARRY_AMMO && b.AmmoStore > 0) {
                    int needed = MAX_CARRY_AMMO - h.AmmoCount;
                    int take = (std::min)(needed, b.AmmoStore);
                    h.AmmoCount += take;
                    b.AmmoStore -= take;
                }

                // SCAVENGE SILENT WEAPONS: a bow or crossbow and arrows, a proper hand weapon
                if (rubbleFind && m_Params.UseWeaponTactics && h.Age >= CHILD_AGE) {
                    if ((h.Bows == 0 || h.BowType == BOW_HOMEMADE) && b.BowStore > 0) {   // A real bow beats a homemade one
                        h.Bows = 1; h.BowType = FoundBowType(n.BuildingRefID, i); b.BowStore--;
                    }
                    if (h.Bows > 0 && h.Arrows < MAX_CARRY_ARROWS && b.ArrowStore > 0) {
                        const int take = (std::min)(MAX_CARRY_ARROWS - h.Arrows, b.ArrowStore);
                        h.Arrows += take; b.ArrowStore -= take;
                    }
                    if (h.MeleeType < MW_CROWBAR && b.MeleeStore > 0) { h.MeleeType = FoundMeleeType(n.BuildingRefID, i); b.MeleeStore--; }
                }
            }
        }

        // --- AI: NOTICE ZOMBIES, THEN FLEE (unarmed) OR HOLD AND FIGHT (armed) ---
        secStart.Stop();
        SimProfile::Section_ secSee(SimProfile::S_H_SEE);
        // Zombies inside detection range. m_ZombieGrid was built before this phase and zombies don't
        // move during it, so parallel slices can read it safely.
        double awayX = 0.0, awayY = 0.0;
        double nearestSeen = 1e300;
        int seen = 0;
        bool huntedSeen = false;   // A zombie in sight is hunting this person
        // Zombies in range, nearest first; with line of sight only the nearest few are checked (and seen).
        std::pair<double, int> inRange[32];
        int nInRange = 0;
        // The 32 nearest, found nearest-first (a max-heap on distance; the search stops once a ring lies
        // beyond the farthest kept). m_ZombieOcc is synced between phases, so parallel slices can read it.
        m_ZombieOcc.ForEachNearest(h.X, h.Y, detectRange, [&](int zi, double d) {
            if (Zombies[zi].IsActive) {
                if (nInRange < 32) { inRange[nInRange++] = { d, zi }; std::push_heap(inRange, inRange + nInRange); }
                else if (d < inRange[0].first) { std::pop_heap(inRange, inRange + 32); inRange[31] = { d, zi }; std::push_heap(inRange, inRange + 32); }
            }
            return nInRange < 32 ? detectRange : inRange[0].first;
        }, SimProfile::Q_HUMAN_SEE_Z);
        std::sort(inRange, inRange + nInRange);
        int seenIdx[SIGHT_CHECKS_PER_HUMAN];
        int nSeenIdx = 0;
        // People sheltering in a standing building only react to a zombie at the door, and stay inside.
        const bool insideIntact = IsInside(h);   // Went in through a door (building access) and still inside
        const bool sheltered = insideIntact && (h.State == STATE_HOME_STAY || h.State == STATE_COMBAT ||
                                                h.Goal == GOAL_AT_HOME || h.Goal == GOAL_WAIT);
        // Sheltered and nothing at the door: whatever they could see is ignored below, so skip the sight lines.
        const int nLook = (sheltered && (nInRange == 0 || inRange[0].first > SHELTER_ALERT_METERS)) ? 0 : nInRange;
        const int myBuildingNow = los && nLook > 0 ? IntactBuildingAt(h.X, h.Y) : -1;
        for (int q = 0; q < nLook; ++q) {
            const Zombie& z = Zombies[inRange[q].second];
            const double d = inRange[q].first;
            if (los) {
                if (q >= SIGHT_CHECKS_PER_HUMAN) break;
                const double sd = SightDistance(h.X, h.Y, z.X, z.Y, myBuildingNow, -1);
                if (sd < 0 || sd > (std::min)(detectRange, LightRange(z.X, z.Y))) continue;
                seenIdx[nSeenIdx++] = inRange[q].second;
            }
            ++seen;
            if (d < nearestSeen) nearestSeen = d;
            if (z.State == Z_HUNTING && z.TargetHumanID == i) huntedSeen = true;
            const double dx = h.X - z.X, dy = h.Y - z.Y;
            if (d > 1e-6) {
                const double w = 1.0 / (std::max)(d, 1.0);   // Nearer zombies push harder
                awayX += dx / d * w; awayY += dy / d * w;
            }
        }

        if (sheltered && nearestSeen > SHELTER_ALERT_METERS) { seen = 0; awayX = awayY = 0.0; nearestSeen = 1e300; huntedSeen = false; }

        // Humans aren't always watching: an unalerted human notices zombies in range at a per-second rate,
        // so at night (25 m detection) a zombie can get close before it's seen. Alert humans keep tracking.
        if (seen > 0) h.LastZombieSeenSeconds = SimSeconds();
        const bool alreadyAlert = h.RefugeTimer > 0.0;
        bool noticed = false;
        if (seen > 0) {
            std::uniform_real_distribution<double> roll(0.0, 1.0);
            double rate = HUMAN_NOTICE_RATE_PER_SECOND;
            if (los) {
                // With buildings hiding zombies until they're close, closeness matters: a zombie at 10 m is
                // hard to miss, and one coming for you can be heard.
                const double k = NOTICE_CLOSE_METERS / (std::max)(5.0, nearestSeen);
                rate *= 1.0 + k * k;
                for (int q = 0; q < nSeenIdx; ++q) {
                    const Zombie& z = Zombies[seenIdx[q]];
                    if (z.State == Z_HUNTING && z.TargetHumanID == i && FastHypot(z.X - h.X, z.Y - h.Y) <= NOTICE_HUNTED_METERS) rate = 1e9;
                }
            }
            noticed = alreadyAlert || roll(t_rng) < 1.0 - std::exp(-rate * dtSeconds);
            // Calming down (UseCalmDown): once alarmed, only a threat keeps the alarm going: a zombie close enough to
            // notice them, or one hunting them. Zombies merely in sight far off let the alarm run out
            // (HUMAN_ALERT_SECONDS). Without this, any zombie in sight renewed it, and people fled for as long as one was visible.
            if (alreadyAlert && m_Params.UseCalmDown && !huntedSeen &&
                nearestSeen > m_Params.Config.ZombieDetect_Open * MOVE_ON_IGNORE_FRACTION) noticed = false;
        }
        if (!h.IsPanicked && h.Evasion != EVADE_NONE && h.RefugeTimer <= 0.0) { h.Evasion = EVADE_NONE; h.EvadeRoute.clear(); h.EvadeTimer = 0; }   // Calm again
        if (h.MoveOnSeconds > 0.0) {
            // Moving on after hiding: zombies too far off to notice them don't stop them again.
            h.MoveOnSeconds -= dtSeconds;
            if (noticed && nearestSeen > m_Params.Config.ZombieDetect_Open * MOVE_ON_IGNORE_FRACTION && !alreadyAlert) noticed = false;
        }
        if (noticed) h.RefugeTimer = HUMAN_ALERT_SECONDS;
        else if (h.RefugeTimer > 0.0) h.RefugeTimer = (std::max)(0.0, h.RefugeTimer - dtSeconds);
        const bool wasPanicked = h.IsPanicked;
        h.IsPanicked = h.RefugeTimer > 0.0;
        // Calmed down: carry on with what they were doing, not alarmed again at once by the same distant zombies
        // (as when moving on after hiding; MOVE_ON_SECONDS).
        if (wasPanicked && !h.IsPanicked && m_Params.UseCalmDown) h.MoveOnSeconds = MOVE_ON_SECONDS;

        // The lesson of gunfire: their shots drew zombies (DeliverSounds), and now more are about than when they
        // started shooting. Only within LESSON_WINDOW_SECONDS of the last shot; after that they don't connect the two.
        if (h.ZombiesDrawn > 0) {
            if (SimSeconds() - h.LastShotSeconds > LESSON_WINDOW_SECONDS) h.ZombiesDrawn = 0;
            else if (nInRange > h.SeenAtShot) {
                h.NoiseAversion += (float)((1.0 - h.NoiseAversion) * (1.0 - std::exp(-LEARN_PER_ZOMBIE_DRAWN * h.ZombiesDrawn)));
                h.ZombiesDrawn = 0;
            }
        }

        secSee.Stop();
        // --- FATIGUE ---
        // Energy is spent per metre moved, scaled by terrain effort (road 1x ... water max) and by running.
        // Calm humans stop to rest when low and get going again once mostly recovered.
        if (h.RoadSearchCooldown > 0.0) h.RoadSearchCooldown -= dtSeconds;
        double effortMeters = 0.0;          // metres x terrain effort travelled this step
        bool evadeMoved = false;
        double energyMultiplier = 1.0;      // FLEE_ENERGY_MULTIPLIER while running
        bool resting = (h.State == STATE_RESTING);
        if (resting && h.Energy >= REST_END_ENERGY) resting = false;
        if (!resting && h.Energy < REST_START_ENERGY) resting = true;

        // --- PROTECTION ---
        // When danger is about, look for someone nearby to look after: vulnerable family members (children,
        // the elderly, exhausted or injured), children for women, women for men; group members too, if loyal
        // enough to that group. Disloyal members abandon them instead. Read from the start-of-step briefs.
        int protectee = -1;
        double protecteeDist = 1e300;
        float protecteeSpeed = 1.0f;
        SimProfile::Section_ secProtect(SimProfile::S_H_PROTECT);
        if (h.IsPanicked || noticed) {
            bool abandoned = false;
            ForEachKin(h, i, [&](int j, const HumanBrief& o) {
                if (SimProfile::On()) SimProfile::CountQuery(SimProfile::Q_HUMAN_PROTECT, 0, 1);
                const double d = FastHypot(o.X - h.X, o.Y - h.Y);
                if (d > PROTECT_RADIUS_METERS) return;
                const bool needsMe = (o.Flags & HB_VULNERABLE) || (h.Sex == GENDER_MALE && (o.Flags & HB_FEMALE)) ||
                    (h.Sex == GENDER_FEMALE && (o.Flags & HB_CHILD));
                if (!needsMe) return;
                // Child care: an adult with a child of their family or group never leaves them, and looks after them first.
                const bool child = m_Params.UseChildCare && (o.Flags & HB_CHILD) && h.Age >= 18;
                if (o.FamilyID != h.FamilyID || h.FamilyID < 0) {
                    double myAllegiance = 0.0;
                    for (int g = 0; g < h.NumGroups; ++g) if (h.Groups[g].GroupID == o.TopGroup && o.TopGroup >= 0) myAllegiance = h.Groups[g].Allegiance;
                    if (myAllegiance <= 0.0) return;                                  // Stranger
                    if (myAllegiance < PROTECT_MIN_ALLEGIANCE && !child) { abandoned = true; return; }
                }
                const double rank = child ? d * CHILD_PROTECT_PREFERENCE : d;
                if (rank < protecteeDist || (rank == protecteeDist && j < protectee)) { protecteeDist = rank; protectee = j; protecteeSpeed = o.SpeedFactor; }
            });
            if (abandoned && protectee < 0) ++m_AbandonsThisStep;
        }

        secProtect.Stop();
        // Weapon (ChooseWeapon): a gun unless they've learned to fear the noise and aren't badly outnumbered, else a
        // bow; at home only against a siege. Zombies within LAST_RESORT_METERS count whether seen or not (heard).
        int nClose = 0, nMelee = 0;
        for (int q = 0; q < nInRange; ++q) {
            if (inRange[q].first <= LAST_RESORT_METERS) ++nClose;
            if (inRange[q].first <= MELEE_STAND_METERS) ++nMelee;
        }
        h.Weapon = WEAPON_NONE;
        const int weapon = noticed ? ChooseWeapon(h, i, nClose, sheltered) : WEAPON_NONE;
        const double weaponRange = weapon == WEAPON_GUN ? (std::min)(GunOf(h).Range, m_Params.Config.GunKillRange) :
                                   weapon == WEAPON_BOW ? BowOf(h).Range : 0.0;
        const bool fight = weapon != WEAPON_NONE &&
            (nearestSeen <= weaponRange || (protectee >= 0 && nearestSeen <= weaponRange * 2.0));
        // Hand weapons: stand against a few zombies when protecting someone or too tired to run (otherwise run).
        const bool meleeStand = !fight && noticed && m_Params.UseMeleeDefense && !sheltered && nMelee > 0 &&
            (protectee >= 0 || h.Energy < EXHAUSTED_FLEE_ENERGY) && nMelee <= MeleeCapacity(h);
        if (weapon == WEAPON_GUN && fight && h.ZombiesDrawn == 0) h.SeenAtShot = nInRange;   // For the lesson above
        if (fight || meleeStand) {
            // Cornered, or standing between a zombie and someone to protect: stand and fight
            // (ResolveCombat only lets humans in STATE_COMBAT shoot).
            h.State = STATE_COMBAT;
            h.Weapon = (unsigned char)(fight ? weapon : WEAPON_MELEE);
        }
        else if (h.IsPanicked && sheltered) {
            // Safer behind walls than outside: stay put (armed people above shoot from inside).
            h.State = STATE_HOME_STAY;
        }
        else if (h.IsPanicked && los && protectee < 0 &&
                 (effortMeters = Evade(h, i, seenIdx, nSeenIdx, currentSpeed * RunFactor(), currentSpeed * HUMAN_WALK_FRACTION, dtSeconds, evadeMoved)) >= 0.0) {
            // Took cover: keeping still where the zombies can't see them, slipping out of sight, or getting indoors.
            energyMultiplier = EVADE_ENERGY_MULTIPLIER;
        }
        else if (h.IsPanicked && effortMeters <= -1.5) {
            // Stopped hiding to move on (Evade returned -2): carry on with their goal this step.
            effortMeters = PursueGoal(h, i, currentSpeed, dtSeconds, t_rng);
        }
        else if (h.IsPanicked && m_Params.UseBuildingAccess && protectee < 0 &&
                 (effortMeters = RunToShelter(h, i, inRange, nInRange, currentSpeed * RunFactor(), dtSeconds)) >= 0.0) {
            // Running for a door they can get through (or forcing one, with the zombies far enough off).
            energyMultiplier = FLEE_ENERGY_MULTIPLIER;
        }
        else if (h.IsPanicked) {
            effortMeters = 0.0;
            h.Evasion = EVADE_NONE; h.EvadeRoute.clear();
            // Armed or not, people avoid a fight they can run from; zombies seen at a distance mean flee
            // (even from rest). Flee directly away from the zombies in sight, or keep running the same way.
            h.State = STATE_FLEEING;
            h.HasRoadTarget = false;   // Recomputed from wherever the flight ends
            double len = FastHypot(awayX, awayY);
            if (seen > 0 && len > 1e-9) { h.MoveDirX = awayX / len; h.MoveDirY = awayY / len; }
            // Tired people can't sprint: speed falls from full toward walking pace as energy runs out.
            const double sprint = currentSpeed * RunFactor(), walk = currentSpeed * HUMAN_WALK_FRACTION;
            const double fresh = (std::min)(1.0, (std::max)(0.0, h.Energy / EXHAUSTED_FLEE_ENERGY));
            double dist = walk + (sprint - walk) * fresh;
            FleeTogether(h, i, h.MoveDirX, h.MoveDirY, dist, sprint);   // Families and groups run together
            SteerFromSound(h, h.MoveDirX, h.MoveDirY);                  // ...and not towards moans or shooting they heard
            if (m_Params.UseCrowdDynamics) {
                // At the map edge: drop the outward part of the direction and run along the edge instead of piling up.
                const double R = m_Params.RadiusMeters - FLEE_EDGE_METERS;
                if ((h.X > R && h.MoveDirX > 0) || (h.X < -R && h.MoveDirX < 0)) h.MoveDirX = 0;
                if ((h.Y > R && h.MoveDirY > 0) || (h.Y < -R && h.MoveDirY < 0)) h.MoveDirY = 0;
                double l = FastHypot(h.MoveDirX, h.MoveDirY);
                if (l < 1e-6) { h.MoveDirX = h.Y >= 0 ? -1.0 : 1.0; h.MoveDirY = 0; l = 1; if (std::abs(h.X) > R) { h.MoveDirX = 0; h.MoveDirY = h.X >= 0 ? 1.0 : -1.0; } }
                h.MoveDirX /= l; h.MoveDirY /= l;
            }
            if (protectee >= 0) {
                // Stay with the person being protected: their pace, and close the gap first.
                const double mine = (std::max)(0.05, HumanSpeedFactor(h));
                dist = (std::min)(dist, sprint / mine * protecteeSpeed);
                const HumanBrief& o = m_Brief[protectee];
                if (protecteeDist > 10.0) {
                    double tx = (o.X - h.X) / protecteeDist, ty = (o.Y - h.Y) / protecteeDist;
                    double bx = h.MoveDirX + 2.0 * tx, by = h.MoveDirY + 2.0 * ty, bl = FastHypot(bx, by);
                    if (bl > 1e-9) { h.MoveDirX = bx / bl; h.MoveDirY = by / bl; }
                }
            }
            const double effortStart = GetTerrainEffort(currentGridIdx);
            dist = MoveWalled(h.X, h.Y, h.MoveDirX, h.MoveDirY, dist, h.InsideBuilding, &h.WallBuilding, &h.Track, -1, -1, true, &h.Follow);
            if (h.WallBuilding >= 0 && dist < 1e-6) {   // Cornered against a wall: run along it
                const double tx = -h.MoveDirY, ty = h.MoveDirX;
                h.MoveDirX = tx; h.MoveDirY = ty;
            }
            ClampToWorld(h.X, h.Y, &h.MoveDirX, &h.MoveDirY);
            effortMeters = dist * 0.5 * (effortStart + GetTerrainEffort(GetGridIdx(h.X, h.Y)));
            energyMultiplier = FLEE_ENERGY_MULTIPLIER;
        }
        else if (resting && h.Goal != GOAL_AT_HOME && h.Goal != GOAL_WAIT) {
            h.State = STATE_RESTING;
            h.Energy = (std::min)(1.0, h.Energy + REST_RECOVERY_PER_HOUR * dtSeconds / SECONDS_PER_HOUR);
        }
        else {
            if (h.State == STATE_FLEEING && m_Params.UseCalmDown) h.State = STATE_ROAMING;   // Not shown fleeing once calm
            effortMeters = PursueGoal(h, i, currentSpeed, dtSeconds, t_rng);
            energyMultiplier = 1.0;
        }

        if (effortMeters > 0.0) {
            h.Energy -= effortMeters * ENERGY_PER_ROAD_METER * energyMultiplier / (std::max)(0.1, h.EnergyCapacity);
            if (h.Energy < 0.0) h.Energy = 0.0;
        }
    }
}

// Calm behaviour, driven by the human's goal. Reads other humans only through m_Brief (start of step).
// Returns effort-weighted metres moved. `fullSpeed` is this step's flat-out distance (terrain/age/injury).
double SimulationEngine::PursueGoal(Human& h, int self, double fullSpeed, double dtSeconds, std::mt19937& rng) {
    SimProfile::Section_ prof(SimProfile::S_H_GOAL);
    const double walk = fullSpeed * GOAL_WALK_FRACTION;
    auto setGoal = [&h](int goal, int who) {
        if (h.Goal != goal || h.GoalHumanID != who) { h.GoalBestDist = 1e18; h.GoalStuckSeconds = 0.0; h.CrossCountrySeconds = 0.0; }
        h.Goal = goal; h.GoalHumanID = who;
    };
    // Base: group shelter if assigned, otherwise home.
    const int baseIdx = (h.ShelterBuildingID >= 0) ? h.ShelterBuildingID : h.HomeBuildingID;
    double baseX, baseY;
    BasePoint(h, baseX, baseY);   // Own home point, or the group shelter's door
    const double toBase = FastHypot(baseX - h.X, baseY - h.Y);
    // Late-stage scavenging (UseLateScavenging): teams, steering clear of zombie crowds, farther and by night when short.
    const bool lateTrips = m_Params.LateStageDays > 0.0 && m_Params.UseLateScavenging;
    auto crowded = [&](double x, double y) {   // Zombies gathered at a door: not worth the risk
        int n = 0;
        m_ZombieOcc.ForEachNear(x, y, LATE_AVOID_METERS, [&](int zi) {
            const Zombie& z = Zombies[zi];
            if (z.IsActive && FastHypot(z.X - x, z.Y - y) <= LATE_AVOID_METERS) ++n;
        }, SimProfile::Q_OTHER);
        return n >= LATE_AVOID_ZOMBIES;
    };
    // Where to search a building: in through the door, or for a ruin, a spot in its rubble (UseRuins).
    auto searchPoint = [&](int bi, double& x, double& y) {
        const SimBuilding& b = m_Buildings[bi];
        x = b.DoorX; y = b.DoorY;
        if (b.IsDestroyed) RubbleSpot(bi, x, y);
    };
    auto searchable = [&](int bi) {   // Worth a look: standing, or a ruin (UseRuins); not their base, not a shed
        if (bi < 0 || bi == baseIdx || m_Buildings[bi].type == OUTBUILDING) return false;
        return !m_Buildings[bi].IsDestroyed || m_Params.UseRuins;
    };
    // Their group's cache, if within reach of their base (UseGroupCaches).
    int cache = CacheOf(self);
    if (cache >= 0 && FastHypot(m_Buildings[cache].DoorX - baseX, m_Buildings[cache].DoorY - baseY) > CACHE_MAX_METERS) cache = -1;
    auto stayInside = [&]() {
        h.State = STATE_HOME_STAY;
        h.Energy = (std::min)(1.0, h.Energy + REST_RECOVERY_PER_HOUR * dtSeconds / SECONDS_PER_HOUR);
        if (m_Params.UseWeaponCrafting && m_Params.UseWeaponTactics) Craft(h, self, dtSeconds);   // Spears, bows, arrows
        return 0.0;
    };
    auto walkTo = [&](double gx, double gy, double speed) {
        h.State = STATE_ROAMING;
        return MoveTowardGoal(h, gx, gy, speed, dtSeconds, rng);
    };
    // What a person knows about where others are: everything while phones work, afterwards only what they can see.
    const bool comms = CommsUp();
    const double sight = IsNight() ? SIGHT_RANGE_NIGHT_METERS : SIGHT_RANGE_DAY_METERS;
    // A leader of one of this person's groups (not themselves) within `range` whose goal passes `want`, or -1.
    auto nearbyLeader = [&](double range, auto want) {
        for (int s = 0; s < h.NumGroups; ++s) {
            const int gid = h.Groups[s].GroupID;
            if (gid < 0 || gid >= (int)m_Groups.size() || !m_Groups[gid].Active) continue;
            const int L = m_Groups[gid].LeaderID;
            if (L < 0 || L == self || L >= (int)m_Brief.size() || !(m_Brief[L].Flags & HB_ACTIVE)) continue;
            const HumanBrief& o = m_Brief[L];
            if (FastHypot(o.X - h.X, o.Y - h.Y) <= range && want(L, o)) return L;
        }
        return -1;
    };

    // Something they want lying in sight outdoors (a gun, ammunition, a better weapon, water, food): go and get it
    // on the way. It is picked up within reach (CollectGroundItems); then the goal carries on.
    if (m_Params.UseGroundItems && m_ActiveItems > 0 && h.Age >= CHILD_AGE && h.Goal != GOAL_AT_HOME && h.Goal != GOAL_WAIT && !IsInside(h)) {
        double ix = 0.0, iy = 0.0;
        if (NearestWantedItem(h, IsNight() ? ITEM_NOTICE_METERS_NIGHT : ITEM_NOTICE_METERS_DAY, ix, iy)) return walkTo(ix, iy, walk);
    }

    switch (h.Goal) {
    case GOAL_WAIT: {
        // A young child waiting to be collected: follow the family member who reaches them.
        int rescuer = -1;
        if (h.FamilyID >= 0 && h.FamilyID < (int)m_Families.size()) for (int j : m_Families[h.FamilyID].Members) {
            if (!BriefIsCurrent(j)) continue;
            if (SimProfile::On()) SimProfile::CountQuery(SimProfile::Q_HUMAN_REUNITE, 0, 1);
            const HumanBrief& o = m_Brief[j];
            if (j != self && (o.Flags & HB_ACTIVE) && o.FamilyID == h.FamilyID && o.Goal == GOAL_FIND_FAMILY && o.GoalHumanID == self &&
                FastHypot(o.X - h.X, o.Y - h.Y) <= REUNITE_METERS) rescuer = j;
        }
        if (rescuer >= 0) { setGoal(GOAL_FOLLOW, rescuer); return 0.0; }
        if (h.OutingKind == OUTING_SCHOOL && h.OutingBuilding >= 0) {
            // At school: wait for a parent until school lets out, then walk home with classmates going the same
            // way. Each group follows the child whose home is farthest; the others peel off near their homes.
            const bool schoolOut = m_Params.TotalSimDays >= 1.0 || m_Params.CurrentTimeOfDay >= SCHOOL_END_HOUR;
            if (!schoolOut) return stayInside();
            const SimBuilding& school = m_Buildings[h.OutingBuilding];
            const double myAng = std::atan2(h.HomeY - school.CenterY, h.HomeX - school.CenterX);
            const double myDist = FastHypot(h.HomeX - school.CenterX, h.HomeY - school.CenterY);
            const double maxDiff = CLASSMATE_BEARING_DEGREES * PI / 180.0;
            int leader = self; double leaderDist = myDist;
            m_HumanNearGrid.ForEachNear(h.X, h.Y, CLASSMATE_GATHER_METERS, [&](int j) {
                const HumanBrief& o = m_Brief[j];
                if (j == self || !(o.Flags & HB_ACTIVE) || o.Goal != GOAL_WAIT) return;
                const Human& c = Humans[j];   // Read-only: home and school never change during a step
                if (c.OutingBuilding != h.OutingBuilding || c.OutingKind != OUTING_SCHOOL) return;
                double diff = std::abs(std::atan2(c.HomeY - school.CenterY, c.HomeX - school.CenterX) - myAng);
                if (diff > PI) diff = 2 * PI - diff;
                if (diff > maxDiff) return;
                const double dist = FastHypot(c.HomeX - school.CenterX, c.HomeY - school.CenterY);
                if (dist > leaderDist + 1e-6 || (std::abs(dist - leaderDist) <= 1e-6 && j < leader)) { leader = j; leaderDist = dist; }
            }, SimProfile::Q_HUMAN_CLASSMATES);
            if (leader == self) setGoal(GOAL_GO_HOME, -1);   // Leads this group (or walks alone)
            else setGoal(GOAL_FOLLOW, leader);
            return 0.0;
        }
        h.GoalStuckSeconds += dtSeconds;
        if (h.GoalStuckSeconds > 4.0 * SECONDS_PER_HOUR) setGoal(GOAL_GO_HOME, -1);   // Nobody came: try to walk home
        return stayInside();
    }
    case GOAL_FOLLOW: {
        const int leader = h.GoalHumanID;
        if (leader < 0 || leader >= (int)m_Brief.size() || !(m_Brief[leader].Flags & HB_ACTIVE)) { setGoal(GOAL_GO_HOME, -1); return 0.0; }
        const HumanBrief& o = m_Brief[leader];
        if (o.Goal == GOAL_AT_HOME && toBase <= GOAL_ARRIVE_METERS * 2.0) { setGoal(GOAL_AT_HOME, -1); return stayInside(); }
        const double d = FastHypot(o.X - h.X, o.Y - h.Y);
        if (!comms && d > sight) { setGoal(GOAL_GO_HOME, -1); return 0.0; }   // Lost sight of them and can't call
        if (o.FamilyID != h.FamilyID || h.FamilyID < 0) {
            // Children walking home behind a classmate go the rest of the way alone once close to home.
            if (h.Age < 18 && h.OutingKind == OUTING_SCHOOL && toBase <= CLASSMATE_PEEL_OFF_METERS) { setGoal(GOAL_GO_HOME, -1); return 0.0; }
            // Following a group leader (escort or travelling together): stop once they're done or off on other business.
            if (o.Goal == GOAL_AT_HOME || (o.Goal != GOAL_SCAVENGE && o.Goal != GOAL_GO_HOME && o.Goal != GOAL_GO_SHELTER)) {
                setGoal(GOAL_GO_HOME, -1); return 0.0;
            }
        }
        if (d <= FOLLOW_GAP_METERS) { h.State = STATE_ROAMING; return 0.0; }
        return walkTo(o.X, o.Y, (std::min)(walk * 1.2, d - FOLLOW_GAP_METERS * 0.5));
    }
    case GOAL_FIND_FAMILY: {
        const int target = h.GoalHumanID;
        if (target < 0 || target >= (int)m_Brief.size() || !(m_Brief[target].Flags & HB_ACTIVE)) { setGoal(GOAL_GO_HOME, -1); return 0.0; }
        const HumanBrief& o = m_Brief[target];
        const double trueD = FastHypot(o.X - h.X, o.Y - h.Y);
        const bool informed = comms || trueD <= sight;
        if (informed) {
            h.KnownForID = target; h.KnownX = o.X; h.KnownY = o.Y;
            // They made it home, or someone else is already bringing them: head home too.
            if ((o.Flags & HB_HOME) || (o.Goal == GOAL_FOLLOW && o.GoalHumanID != self)) { setGoal(GOAL_GO_HOME, -1); return 0.0; }
            if (trueD <= REUNITE_METERS) { setGoal(GOAL_GO_HOME, -1); return 0.0; }   // Found: they'll follow us home
            return walkTo(o.X, o.Y, walk);
        }
        // No phones and not in sight: search where they were last known to be; give up if they aren't there.
        if (h.KnownForID != target) { setGoal(GOAL_GO_HOME, -1); return 0.0; }
        if (FastHypot(h.KnownX - h.X, h.KnownY - h.Y) <= REUNITE_METERS) { h.KnownForID = -1; setGoal(GOAL_GO_HOME, -1); return 0.0; }
        return walkTo(h.KnownX, h.KnownY, walk);
    }
    case GOAL_SCAVENGE: {
        const double d = FastHypot(h.GoalX - h.X, h.GoalY - h.Y);
        // With building access, supplies are only found indoors: get in through the door (forcing a locked house).
        const int target = m_Params.UseBuildingAccess ? IntactBuildingAt(h.GoalX, h.GoalY) : -1;
        // Looters force a locked door only when desperate (no food or water for a while).
        const bool desperate = h.TimeWithoutFood >= SCAVENGE_FORCE_AFTER_DAYS || h.TimeWithoutWater >= SCAVENGE_FORCE_AFTER_DAYS;
        // Scavenging rounds (UseScavengeRounds): each trip tries to come back with full loads of food and water, going on
        // from building to building until it does, or until time, daylight or energy runs short.
        const bool rounds = m_Params.UseScavengeRounds;
        int here = target >= 0 ? target : IntactBuildingAt(h.GoalX, h.GoalY);
        if (here < 0 && m_Params.UseRuins) { const int gi = GetGridIdx(h.GoalX, h.GoalY); if (gi >= 0) here = WorldGrid[gi].BuildingRefID; }
        const double searchSeconds = SCAVENGE_BUILDING_SECONDS * (here >= 0 && m_Buildings[here].IsDestroyed ? RUBBLE_SEARCH_FACTOR : 1.0);
        const double range = SCAVENGE_SEARCH_METERS * (h.ScavengeFar ? LATE_CRITICAL_SEARCH_FACTOR : 1.0);
        const double arrive = (here >= 0 && m_Buildings[here].IsDestroyed) ? RUBBLE_ARRIVE_METERS : GOAL_ARRIVE_METERS;   // Onto the rubble
        auto full = [&]() { return h.FoodDays >= MAX_CARRY_FOOD_DAYS - 0.25 && h.WaterDays >= MAX_CARRY_WATER_DAYS - 0.25; };
        auto remember = [&]() {
            if (here >= 0 && h.ScavengeVisitedCount < SCAVENGE_MAX_BUILDINGS) h.ScavengeVisited[h.ScavengeVisitedCount++] = here;
        };
        auto endTrip = [&]() {
            m_ScavengeTrips++; m_ScavengeBuildings += h.ScavengeVisitedCount;
            m_ScavengeFoodCentidays += (long long)std::llround(h.FoodDays * 100.0);
            h.ScavengeTripStart = -1.0; h.ScavengeVisitedCount = 0; h.ScavengeFar = false;
            setGoal(cache >= 0 && cache != baseIdx ? GOAL_TO_CACHE : GOAL_GO_HOME, -1);   // The haul goes into the group's cache
            return 0.0;
        };
        // Done with this building (searched, or barred): on to the nearest one round here not tried yet on this trip,
        // within reach of their base; home when the trip is over or there's none.
        auto moveOn = [&]() {
            remember();
            // Short of food or water in a late-stage world, they keep going after dark (ScavengeFar).
            const bool late = !h.ScavengeFar && (IsNight() || m_Params.CurrentTimeOfDay >= DUSK_HOUR - SCAVENGE_HOME_BEFORE_DUSK_HOURS);
            const bool longOut = h.ScavengeTripStart >= 0.0 && SimSeconds() - h.ScavengeTripStart > SCAVENGE_TRIP_HOURS * SECONDS_PER_HOUR;
            if (full() || late || longOut || h.Energy < SCAVENGE_MIN_ENERGY || h.ScavengeVisitedCount >= SCAVENGE_MAX_BUILDINGS) return endTrip();
            int best = -1;
            double bestD = 1e300;
            auto consider = [&](int bi) {
                if (bi == best || !searchable(bi)) return;
                const SimBuilding& b = m_Buildings[bi];
                const double bd = FastHypot(b.DoorX - h.X, b.DoorY - h.Y);
                if (bd >= bestD || FastHypot(b.DoorX - baseX, b.DoorY - baseY) > range) return;
                if (std::find(h.ScavengeVisited, h.ScavengeVisited + h.ScavengeVisitedCount, bi) != h.ScavengeVisited + h.ScavengeVisitedCount) return;
                if (!b.IsDestroyed) {
                    const AccessResult acc = AccessFor(h, bi);
                    if (acc == ACCESS_NO || (acc == ACCESS_BREAK_IN && !desperate)) return;
                }
                if (lateTrips && crowded(b.DoorX, b.DoorY)) return;
                bestD = bd; best = bi;
            };
            // Nearby first (any building they may enter: open homes too), by random probes round here.
            std::uniform_real_distribution<double> off(-SCAVENGE_NEXT_METERS, SCAVENGE_NEXT_METERS);
            for (int attempt = 0; attempt < 40; ++attempt) {
                const int gi = GetGridIdx(h.X + off(rng), h.Y + off(rng));
                if (gi >= 0) consider(WorldGrid[gi].BuildingRefID);
            }
            // None: homes are mostly locked, so look further, at the nearest shop, workplace or school (open until barricaded).
            if (best < 0) {
                for (int bi : m_ShopBuildings) consider(bi);
                for (int bi : m_WorkBuildings) consider(bi);
            }
            if (best < 0) return endTrip();
            searchPoint(best, h.GoalX, h.GoalY);
            h.GoalBestDist = 1e18; h.GoalStuckSeconds = 0.0; h.CrossCountrySeconds = 0.0;
            return 0.0;
        };
        if (target >= 0 && h.InsideBuilding != target) {
            if (d > DOOR_ENTER_METERS && h.WallBuilding != target) return walkTo(h.GoalX, h.GoalY, walk);   // Its wall is its door
            if (!TryEnter(h, target, dtSeconds, desperate)) {
                if (h.BreakInBuilding == target) { h.State = STATE_SCAVENGING; return 0.0; }   // Still forcing the door
                if (rounds) return moveOn();                                                   // Barricaded: try the next one
                remember(); return endTrip();                                                  // Barricaded: try elsewhere later
            }
        }
        if (rounds && (target >= 0 || d <= arrive)) {
            // Searching: what's here is taken as they stand in it (start of the step). Full: home; else search a
            // while, then on to the next building.
            h.GoalStuckSeconds += dtSeconds;
            h.State = STATE_SCAVENGING;
            if (full()) { remember(); return endTrip(); }
            if (h.GoalStuckSeconds >= searchSeconds) return moveOn();
            return 0.0;
        }
        if (target >= 0 || d <= arrive) {
            // Scavenging happens while standing in a building; give it a little time, then head back.
            h.GoalStuckSeconds += dtSeconds;
            if (h.GoalStuckSeconds > 1800.0 || (h.FoodDays >= SHARE_SPARE_FOOD_DAYS && h.WaterDays >= SHARE_SPARE_WATER_DAYS)) { remember(); endTrip(); }   // (counted for the stats only)
            h.State = STATE_SCAVENGING;
            return 0.0;
        }
        return walkTo(h.GoalX, h.GoalY, walk);
    }
    case GOAL_AT_HOME: {
        if (toBase > GOAL_ARRIVE_METERS * 2.0) { setGoal(GOAL_GO_HOME, -1); return 0.0; }   // Base moved (group shelter)
        if (m_Params.UseBuildingAccess && !IsInside(h)) { setGoal(GOAL_GO_HOME, -1); return 0.0; }   // Outside: go in first
        // Escort duty: able members go with a group leader who sets off to scavenge (armed ones always, others sometimes).
        if (h.Age >= 16 && !IsVulnerable(h)) {
            const bool armed = h.NumGuns > 0 && h.AmmoCount > 0;
            const int L = nearbyLeader(ESCORT_JOIN_METERS, [&](int who, const HumanBrief& o) {
                return o.Goal == GOAL_SCAVENGE && (armed || (self + who) % 3 == 0);
            });
            if (L >= 0) { setGoal(GOAL_FOLLOW, L); return 0.0; }
            // Late-stage worlds: nobody scavenges alone. Able members join any member of their group setting out from
            // close by, up to a team of LATE_TEAM_MAX (UseLateScavenging).
            const int top = self < (int)m_Brief.size() ? m_Brief[self].TopGroup : -1;
            if (lateTrips && top >= 0 && top < (int)m_Groups.size() && h.Energy >= SCAVENGE_MIN_ENERGY) {
                const std::vector<int>& members = m_Groups[top].Members;
                for (int j : members) {
                    if (j == self || j < 0 || j >= (int)m_Brief.size()) continue;
                    const HumanBrief& o = m_Brief[j];
                    if (!(o.Flags & HB_ACTIVE) || o.Goal != GOAL_SCAVENGE || FastHypot(o.X - h.X, o.Y - h.Y) > ESCORT_JOIN_METERS) continue;
                    int team = 1;
                    for (int k : members) if (k >= 0 && k < (int)m_Brief.size() && m_Brief[k].Goal == GOAL_FOLLOW && m_Brief[k].GoalHumanID == j) ++team;
                    if (team < LATE_TEAM_MAX) { setGoal(GOAL_FOLLOW, j); return 0.0; }
                }
            }
        }
        // Adults go back out for family members who are missing and not already on their way
        // (only while they can still find out where they are).
        if (comms && h.Age >= 18 && h.FamilyID >= 0 && h.FamilyID < (int)m_Families.size()) {
            int missing = -1;
            for (int m : m_Families[h.FamilyID].Members) {
                if (m == self || m < 0 || m >= (int)m_Brief.size()) continue;
                const HumanBrief& o = m_Brief[m];
                if (!(o.Flags & HB_ACTIVE) || (o.Flags & HB_HOME) || o.Goal == GOAL_GO_HOME || o.Goal == GOAL_GO_SHELTER || o.Goal == GOAL_FOLLOW) continue;
                bool beingFetched = false;
                for (int k : m_Families[h.FamilyID].Members)
                    if (k != self && k < (int)m_Brief.size() && m_Brief[k].Goal == GOAL_FIND_FAMILY && m_Brief[k].GoalHumanID == m) beingFetched = true;
                if (beingFetched) continue;
                const bool mine = (h.Sex == GENDER_FEMALE) ? (o.Flags & HB_CHILD) != 0 : ((o.Flags & HB_FEMALE) != 0 || (o.Flags & HB_CHILD) != 0);
                if (mine || (o.Flags & HB_VULNERABLE)) { missing = m; break; }
            }
            if (missing >= 0) { setGoal(GOAL_FIND_FAMILY, missing); return 0.0; }
        }
        const bool tapsOn = m_Params.TotalSimDays < WATER_PRESSURE_FAIL_DAY;
        // Sheltering away from the group's cache and down to their last half day with nothing here: fetch from it.
        if (cache >= 0 && cache != baseIdx && !IsNight() && h.Age >= CHILD_AGE) {
            const SimBuilding& c = m_Buildings[cache];
            const SimBuilding* b = baseIdx >= 0 ? &m_Buildings[baseIdx] : nullptr;
            const bool food = h.FoodDays < CACHE_FETCH_DAYS && c.FoodStoreDays > 0.0 && (!b || b->FoodStoreDays <= 0.0);
            const bool water = !tapsOn && h.WaterDays < CACHE_FETCH_DAYS && c.BottledWaterDays > 0.0 && (!b || b->BottledWaterDays <= 0.0);
            if (food || water) { setGoal(GOAL_TO_CACHE, -1); return 0.0; }
        }
        // Go scavenging (by day, teenagers and adults; in late-stage worlds also by night when short).
        bool goOut, critical = false;
        if (m_Params.UseScavengeTrigger) {
            // Rested, or short of something critical (UseScavengeTrigger). Supply counts what they carry, their share of
            // the base's store and their share of the group's cache; while the taps run, water is no concern.
            double food = h.FoodDays, water = tapsOn ? 1e9 : h.WaterDays;
            if (baseIdx >= 0 && baseIdx != cache) {
                const SimBuilding& b = m_Buildings[baseIdx];
                const double sharers = (std::max)(1, b.ResidentOccupants);
                food += b.FoodStoreDays / sharers;
                if (!tapsOn) water += b.BottledWaterDays / sharers;
            }
            if (cache >= 0) {
                const SimBuilding& c = m_Buildings[cache];
                const double users = (std::max)(1, m_Groups[m_Brief[self].TopGroup].CacheUsers);
                food += c.FoodStoreDays / users;
                if (!tapsOn) water += c.BottledWaterDays / users;
            }
            const double supply = (std::min)(food, water);
            critical = supply < SCAVENGE_CRITICAL_DAYS && h.Energy >= REST_START_ENERGY;   // Not when exhausted
            // Rested: top up their own load, or with a cache, stock it up for the group.
            const double target = cache >= 0 ? CACHE_TARGET_DAYS : SCAVENGE_TOPUP_DAYS;
            bool topUp = !critical && supply < target && h.Energy >= SCAVENGE_RESTED_ENERGY && !IsNight();
            // ...and only when it's quiet: no zombie seen lately, and none in sight from here that could spot them.
            if (topUp && SimSeconds() - h.LastZombieSeenSeconds <= SCAVENGE_QUIET_SECONDS) topUp = false;
            if (topUp) {
                const double range = m_Params.Config.ZombieDetect_Open;
                const int myBuilding = IntactBuildingAt(h.X, h.Y);   // Looking out of their own windows
                m_ZombieOcc.ForEachNearest(h.X, h.Y, range, [&](int zi, double) {
                    const Zombie& z = Zombies[zi];
                    if (!z.IsActive) return range;
                    if (!m_Params.UseLineOfSight || SightDistance(h.X, h.Y, z.X, z.Y, myBuilding, -1) >= 0.0) { topUp = false; return 0.0; }
                    return range;
                }, SimProfile::Q_OTHER);
            }
            goOut = critical || topUp;
        } else {
            // MFC rule: out of food or water and nothing left here.
            goOut = h.FoodDays < SCAVENGE_FOOD_DAYS || (h.WaterDays < SCAVENGE_FOOD_DAYS && !tapsOn);
            if (goOut && baseIdx >= 0) {
                const SimBuilding& b = m_Buildings[baseIdx];
                goOut = (h.FoodDays < SCAVENGE_FOOD_DAYS && b.FoodStoreDays <= 0.0) || (h.WaterDays < SCAVENGE_FOOD_DAYS && b.BottledWaterDays <= 0.0);
            }
        }
        const bool far = lateTrips && critical;   // Short in a late-stage world: farther, and after dark too
        if ((!IsNight() || far) && h.Age >= CHILD_AGE && goOut) {
            const double reach = SCAVENGE_SEARCH_METERS * (far ? LATE_CRITICAL_SEARCH_FACTOR : 1.0);
            std::uniform_real_distribution<double> off(-reach, reach);
            for (int attempt = 0; attempt < 25; ++attempt) {
                int gi = GetGridIdx(h.X + off(rng), h.Y + off(rng));
                if (gi < 0) continue;
                int bi = WorldGrid[gi].BuildingRefID;
                if (!searchable(bi)) continue;
                if (!m_Buildings[bi].IsDestroyed) {
                    const AccessResult acc = AccessFor(h, bi);
                    if (acc == ACCESS_NO) continue;   // Barricaded by others
                    if (acc == ACCESS_BREAK_IN && h.TimeWithoutFood < SCAVENGE_FORCE_AFTER_DAYS &&
                        h.TimeWithoutWater < SCAVENGE_FORCE_AFTER_DAYS) continue;   // Locked: only worth forcing when desperate
                }
                if (lateTrips && crowded(m_Buildings[bi].DoorX, m_Buildings[bi].DoorY)) continue;   // Zombies at the door
                searchPoint(bi, h.GoalX, h.GoalY);                                   // In through the front door (or into the rubble)
                h.ScavengeTripStart = SimSeconds(); h.ScavengeVisitedCount = 0;      // A new trip (UseScavengeRounds)
                h.ScavengeFar = far;
                setGoal(GOAL_SCAVENGE, -1);
                return 0.0;
            }
        }
        return stayInside();
    }
    case GOAL_TO_CACHE: {
        // To the group's cache, to put in what they found or draw what they need (as they stand in it), then back to base.
        if (cache < 0 || cache == baseIdx) { setGoal(GOAL_GO_HOME, -1); return 0.0; }
        const SimBuilding& c = m_Buildings[cache];
        const bool in = m_Params.UseBuildingAccess ? (h.InsideBuilding == cache && IsInside(h)) : IntactBuildingAt(h.X, h.Y) == cache;
        if (in) {
            h.GoalStuckSeconds += dtSeconds;
            if (h.GoalStuckSeconds >= CACHE_VISIT_SECONDS) { setGoal(GOAL_GO_HOME, -1); return 0.0; }
            return stayInside();
        }
        const double d = FastHypot(c.DoorX - h.X, c.DoorY - h.Y);
        if (m_Params.UseBuildingAccess && (d <= DOOR_ENTER_METERS || h.WallBuilding == cache)) {
            if (!TryEnter(h, cache, dtSeconds, false)) { setGoal(GOAL_GO_HOME, -1); return 0.0; }   // Can't get in
            h.GoalStuckSeconds = 0.0;
            return stayInside();
        }
        // In through the door; without building access, just into the building.
        h.GoalX = m_Params.UseBuildingAccess ? c.DoorX : c.CenterX; h.GoalY = m_Params.UseBuildingAccess ? c.DoorY : c.CenterY;
        return walkTo(h.GoalX, h.GoalY, walk);
    }
    case GOAL_GO_HOME:
    case GOAL_GO_SHELTER:
    default: {
        if (!m_Params.UseBuildingAccess && toBase <= GOAL_ARRIVE_METERS) { h.OutingKind = OUTING_NONE; h.OutingBuilding = -1; setGoal(GOAL_AT_HOME, -1); return stayInside(); }
        const int baseTarget = baseIdx >= 0 ? baseIdx : h.HomeBuildingID;
        if (m_Params.UseBuildingAccess && (toBase <= DOOR_ENTER_METERS || (baseTarget >= 0 && h.WallBuilding == baseTarget))) {
            // At the door: in they go (own home always; a group shelter if they're let in), else back to their own home.
            const int target = baseIdx >= 0 ? baseIdx : h.HomeBuildingID;
            if (target < 0 || TryEnter(h, target, dtSeconds, false)) {
                h.OutingKind = OUTING_NONE; h.OutingBuilding = -1; setGoal(GOAL_AT_HOME, -1); return stayInside();
            }
            if (h.ShelterBuildingID >= 0 && h.ShelterBuildingID != h.HomeBuildingID) { h.ShelterBuildingID = -1; return 0.0; }
        }
        if (h.Goal != GOAL_GO_HOME && h.Goal != GOAL_GO_SHELTER) setGoal(GOAL_GO_HOME, -1);
        // Family heading home together: everyone falls in behind one adult (the first in the family list), so they
        // take the same way instead of each their own route (UseKinAlignment).
        if (m_Params.UseKinAlignment && h.FamilyID >= 0 && h.FamilyID < (int)m_Families.size() && !IsInside(h)) {
            int lead = -1;
            const bool iLead = (h.Age >= 18 && !IsVulnerable(h));
            for (int j : m_Families[h.FamilyID].Members) {
                if (j < 0 || j >= (int)m_Brief.size()) continue;
                if (j == self) { if (iLead) break; continue; }   // I come first among the adults: I lead
                const HumanBrief& o = m_Brief[j];
                if ((o.Flags & (HB_ACTIVE | HB_LEADS)) != (HB_ACTIVE | HB_LEADS) || (o.Goal != GOAL_GO_HOME && o.Goal != GOAL_GO_SHELTER)) continue;
                if (FastHypot(o.X - h.X, o.Y - h.Y) > TRAVEL_COMPANION_METERS) continue;
                lead = j; break;
            }
            if (lead >= 0) { setGoal(GOAL_FOLLOW, lead); ++m_TogetherThisStep; return 0.0; }
        }
        // Travel as a unit: join a group leader nearby who is heading to the same shelter.
        if (baseIdx >= 0) {
            const int L = nearbyLeader(GROUP_TRAVEL_JOIN_METERS, [&](int who, const HumanBrief& o) {
                return (o.Goal == GOAL_GO_HOME || o.Goal == GOAL_GO_SHELTER) && Humans[who].ShelterBuildingID == baseIdx;
            });
            if (L >= 0) { setGoal(GOAL_FOLLOW, L); return 0.0; }
        }
        h.GoalX = baseX; h.GoalY = baseY;
        return walkTo(baseX, baseY, CompanionPace(h, self, baseX, baseY, walk));   // Together with family/group
    }
    }
}

double SimulationEngine::MoveTowardGoal(Human& h, double gx, double gy, double distance, double dtSeconds, std::mt19937& rng) {
    const double d = FastHypot(gx - h.X, gy - h.Y);
    if (d < 1e-6 || distance <= 0.0) return 0.0;
    (void)rng;
    auto dropRoute = [&h]() { h.Route.clear(); h.Route.shrink_to_fit(); h.RouteIndex = 0; };

    // Progress check: no progress for ROUTE_STUCK_SECONDS means something is in the way.
    bool stuck = false;
    if (d < h.GoalBestDist - 5.0) { h.GoalBestDist = d; h.GoalStuckSeconds = 0.0; }
    else if ((h.GoalStuckSeconds += dtSeconds) > ROUTE_STUCK_SECONDS) { stuck = true; h.GoalStuckSeconds = 0.0; h.GoalBestDist = d; }
    if (h.RouteReplanCooldown > 0.0) h.RouteReplanCooldown -= dtSeconds;

    // Straight-line movement between route points (the planner has already avoided obstacles; walls are checked
    // against the real outlines, which the 10 m grid only approximates).
    // The building the goal is in (the one that owns its grid cell if several outlines hold it), and any outline
    // enclosing it, which may be crossed on the way in.
    int goalBuilding = -1, goalPass = -1;
    if (SolidWalls()) {
        int outl[4];
        const int n = OutlinesAt(gx, gy, outl, 4), gridB = IntactBuildingAt(gx, gy);
        if (n > 0) goalBuilding = outl[0];
        for (int k = 0; k < n; ++k) if (outl[k] == gridB) goalBuilding = gridB;
        for (int k = 0; k < n; ++k) if (outl[k] != goalBuilding) { goalPass = outl[k]; break; }
    }
    long long roadCm = 0, totalCm = 0;
    double lastWent = 0.0;   // Metres the last straight() covered (less than asked: a wall)
    bool entered = false;
    auto straight = [&](double tx, double ty, double maxLen) {
        lastWent = 0.0;
        const double dd = FastHypot(tx - h.X, ty - h.Y);
        if (dd < 1e-6) return 0.0;
        const double stepLen = (std::min)(maxLen, dd);
        const int startIdx = GetGridIdx(h.X, h.Y);
        const double effortStart = GetTerrainEffort(startIdx);
        h.MoveDirX = (tx - h.X) / dd; h.MoveDirY = (ty - h.Y) / dd;
        int wall = -1;
        const SimPoint aim{ tx, ty };
        const double went = MoveWalled(h.X, h.Y, h.MoveDirX, h.MoveDirY, stepLen, h.InsideBuilding, &wall, &h.Track, goalBuilding, goalPass,
                                       true, &h.Follow, &aim);
        h.WallBuilding = wall;
        if (wall >= 0) {
            // At the wall of the building they're heading for: that's the door. In they go if they may (otherwise
            // the caller sees WallBuilding and knocks, forces the door or gives up).
            if (wall == goalBuilding && AccessFor(h, wall) == ACCESS_YES) {
                EnterBuilding(h, wall);
                entered = true;
                lastWent = stepLen;   // Arrived
                return went * effortStart;
            }
        }
        lastWent = went;
        ClampToWorld(h.X, h.Y, &h.MoveDirX, &h.MoveDirY);
        const int endIdx = GetGridIdx(h.X, h.Y);
        totalCm += (long long)(went * 100);
        if (startIdx >= 0 && WorldGrid[startIdx].IsRoad) roadCm += (long long)(went * 100);
        return went * 0.5 * (effortStart + GetTerrainEffort(endIdx));
    };
    auto finish = [&](double effort) {
        if (totalCm) { m_TravelCm.fetch_add(totalCm, std::memory_order_relaxed); m_RoadCm.fetch_add(roadCm, std::memory_order_relaxed); }
        return effort;
    };

    if (d <= distance) { dropRoute(); return finish(straight(gx, gy, distance)); }

    // (Re-)plan when there's no route or the goal has moved; around the obstacle when stuck.
    const bool haveRoute = !h.Route.empty() && h.RouteIndex < (int)h.Route.size();
    const double goalShift = FastHypot(gx - h.RouteGoalX, gy - h.RouteGoalY);
    const bool goalMoved = goalShift > (std::max)(ROUTE_REPLAN_METERS, 0.2 * d);
    if (stuck && haveRoute && !goalMoved) {
        if (!ReplanLocally(h, gx, gy)) { dropRoute(); h.RouteReplanCooldown = 0.0; }
    }
    if ((!haveRoute || goalMoved || h.Route.empty()) && h.RouteReplanCooldown <= 0.0) {
        bool deferred = false;
        if (PlanTrip(h, gx, gy, deferred)) h.RouteReplanCooldown = ROUTE_REPLAN_COOLDOWN_SECONDS;
        else if (deferred) h.RouteReplanCooldown = 1.0;                       // Planning budget used up: next step
        else { dropRoute(); h.RouteReplanCooldown = ROUTE_REPLAN_COOLDOWN_SECONDS; }   // Unreachable for now
    }
    if (h.Route.empty() || h.RouteIndex >= (int)h.Route.size()) {
        // No plan yet (waiting for the planner, or nothing connects): head straight for the goal.
        const double e = straight(gx, gy, distance);
        if (!entered && lastWent < 0.1 * (std::min)(distance, d)) h.RouteReplanCooldown = (std::min)(h.RouteReplanCooldown, WALL_STUCK_SECONDS);   // Walled off: ask the planner again soon
        return finish(e);
    }

    // Follow the route's waypoints.
    double remaining = distance, effort = 0.0;
    for (int guard = 0; remaining > 1e-6 && h.RouteIndex < (int)h.Route.size() && guard < 1024; ++guard) {
        const SimPoint wp = h.Route[h.RouteIndex];
        const double seg = FastHypot(wp.x - h.X, wp.y - h.Y);
        if (seg < 0.5) { h.RouteIndex++; continue; }
        const double stepLen = (std::min)(remaining, seg);
        effort += straight(wp.x, wp.y, stepLen);
        if (entered) break;
        if (m_Params.UseWallFollowing && SolidWalls()) {
            // Walking round a building spends the step without getting nearer: count what was walked, and pass the
            // waypoint only once there.
            remaining -= lastWent;
            if (FastHypot(wp.x - h.X, wp.y - h.Y) < WALL_FOLLOW_ARRIVE_METERS) { h.RouteIndex++; continue; }
            if (lastWent < stepLen - 1e-6) {   // Stopped (boxed in, or gave up going round): re-plan soon
                if (lastWent < 0.1 * stepLen) h.GoalStuckSeconds = (std::max)(h.GoalStuckSeconds, ROUTE_STUCK_SECONDS - WALL_STUCK_SECONDS);
                break;
            }
            continue;
        }
        remaining -= stepLen;
        if (lastWent < stepLen - 1e-6) {
            // A wall the route didn't know about: if it stops them dead, re-plan around it soon.
            if (lastWent < 0.1 * stepLen) h.GoalStuckSeconds = (std::max)(h.GoalStuckSeconds, ROUTE_STUCK_SECONDS - WALL_STUCK_SECONDS);
            break;
        }
        if (stepLen >= seg - 1e-6) h.RouteIndex++;
    }
    if (h.RouteIndex >= (int)h.Route.size()) dropRoute();
    return finish(effort);
}

// Calm humans follow the road raster (10 m cells). On a road: step cell to cell, keeping roughly the same
// heading and occasionally taking a side branch at forks; reverse only at dead ends. Off a road: head for
// the nearest road cell (searched once, then cached), or drift if none is nearby.
double SimulationEngine::MoveAlongRoads(Human& h, double distance, std::mt19937& rng, const SimPoint* goal) {
    if (WorldGrid.empty() || distance <= 0.0) return 0.0;
    const int gs = (int)std::sqrt((double)WorldGrid.size());
    const double cell = (m_Params.RadiusMeters * 2.0) / gs;
    const double R = m_Params.RadiusMeters;
    auto center = [&](int gx, int gy, double& x, double& y) { x = gx * cell - R + cell * 0.5; y = gy * cell - R + cell * 0.5; };
    auto isRoad = [&](int gx, int gy) { return gx >= 0 && gy >= 0 && gx < gs && gy < gs && WorldGrid[gy * gs + gx].IsRoad; };
    std::uniform_real_distribution<double> unit(0.0, 1.0);

    double remaining = distance, effortMeters = 0.0;
    for (int iter = 0; remaining > 1e-6 && iter < 256; ++iter) {
        const int idx = GetGridIdx(h.X, h.Y);
        if (idx < 0) break;
        const int gx = idx % gs, gy = idx / gs;
        double tx, ty;
        bool drifting = false;

        if (WorldGrid[idx].IsRoad) {
            h.HasRoadTarget = false;
            // Neighbouring road cells, scored by how well they continue the current heading.
            // With a goal, branches are scored mostly by how directly they head for it.
            double gdx = 0.0, gdy = 0.0;
            if (goal) {
                double cx0, cy0; center(gx, gy, cx0, cy0);
                double gl = FastHypot(goal->x - cx0, goal->y - cy0);
                if (gl > 1e-6) { gdx = (goal->x - cx0) / gl; gdy = (goal->y - cy0) / gl; }
            }
            // A moan or gunshot heard nearby: branches leading towards it score lower (UseHearingAvoidance).
            double hsx = 0.0, hsy = 0.0, hw = 0.0;
            const bool avoidSound = HeardDanger(h, hsx, hsy, hw);
            struct Cand { int gx, gy; double dot; double score; };
            Cand cands[8]; int nc = 0;
            for (int dy = -1; dy <= 1; ++dy)
                for (int dx = -1; dx <= 1; ++dx) {
                    if ((dx == 0 && dy == 0) || !isRoad(gx + dx, gy + dy)) continue;
                    double l = FastHypot((double)dx, (double)dy);
                    double heading = (dx * h.MoveDirX + dy * h.MoveDirY) / l;
                    double score = goal ? 0.75 * (dx * gdx + dy * gdy) / l + 0.25 * heading : heading;
                    if (avoidSound) score -= HEARD_ROAD_TURN_WEIGHT * hw * (dx * hsx + dy * hsy) / l;
                    cands[nc++] = { gx + dx, gy + dy, heading, score };
                }
            if (nc == 0) break;  // Isolated road cell: stay put
            // Forward options (no sharp U-turns); a dead end leaves only reversing.
            Cand fwd[8]; int nf = 0;
            for (int i = 0; i < nc; ++i) if (cands[i].dot > -0.5) fwd[nf++] = cands[i];
            // Walking straight at the sound: turning back is allowed.
            const bool turnBack = avoidSound && hw > 0.3 && h.MoveDirX * hsx + h.MoveDirY * hsy > 0.5;
            const Cand* pool = nf > 0 && !turnBack ? fwd : cands; const int np = nf > 0 && !turnBack ? nf : nc;
            int best = 0;
            for (int i = 1; i < np; ++i) if (pool[i].score > pool[best].score) best = i;
            if (np > 1 && unit(rng) < (goal ? ROAD_TURN_CHANCE * 0.2 : ROAD_TURN_CHANCE)) {
                int pick = std::uniform_int_distribution<int>(0, np - 2)(rng);
                best = (pick >= best) ? pick + 1 : pick;   // Any option other than straight on
            }
            center(pool[best].gx, pool[best].gy, tx, ty);
        }
        else {
            // Heading somewhere close: just go straight there.
            const bool direct = goal && FastHypot(goal->x - h.X, goal->y - h.Y) <= 3.0 * DIRECT_APPROACH_METERS;
            if (direct) {
                h.HasRoadTarget = false;
            }
            else if (!h.HasRoadTarget && h.RoadSearchCooldown <= 0.0) {
                // Ring search outwards for the nearest road cell.
                bool found = false;
                for (int r = 1; r <= ROAD_SEARCH_RADIUS_CELLS && !found; ++r) {
                    double bestD = 1e300; int bx = 0, by = 0;
                    for (int dy = -r; dy <= r; ++dy)
                        for (int dx = -r; dx <= r; ++dx) {
                            if ((std::abs(dx) != r && std::abs(dy) != r) || !isRoad(gx + dx, gy + dy)) continue;
                            double d = FastHypot((double)dx, (double)dy);
                            if (d < bestD) { bestD = d; bx = gx + dx; by = gy + dy; found = true; }
                        }
                    if (found) { center(bx, by, h.RoadTargetX, h.RoadTargetY); h.HasRoadTarget = true; }
                }
                if (!found) h.RoadSearchCooldown = ROAD_SEARCH_COOLDOWN_SECONDS;
            }
            if (direct) { tx = goal->x; ty = goal->y; }
            else if (!h.HasRoadTarget) {
                // No road nearby: cross country toward the goal if there is one, otherwise drift.
                if (goal) {
                    double gl = FastHypot(goal->x - h.X, goal->y - h.Y);
                    if (gl > 1e-6) { h.MoveDirX = (goal->x - h.X) / gl; h.MoveDirY = (goal->y - h.Y) / gl; }
                }
                else {
                    std::uniform_real_distribution<double> r(-0.2, 0.2);
                    double ang = std::atan2(h.MoveDirY, h.MoveDirX) + r(rng);
                    h.MoveDirX = std::cos(ang); h.MoveDirY = std::sin(ang);
                    SteerFromSound(h, h.MoveDirX, h.MoveDirY);
                    drifting = true;
                }
                tx = h.X + h.MoveDirX * remaining; ty = h.Y + h.MoveDirY * remaining;
            }
            else { tx = h.RoadTargetX; ty = h.RoadTargetY; }
        }

        double dx = tx - h.X, dy = ty - h.Y, d = FastHypot(dx, dy);
        if (d < 1e-6) { h.HasRoadTarget = false; continue; }
        const double stepLen = (std::min)(remaining, d);
        h.MoveDirX = dx / d; h.MoveDirY = dy / d;
        const SimPoint aim{ tx, ty };   // Drifting has only a direction
        const double went = MoveWalled(h.X, h.Y, h.MoveDirX, h.MoveDirY, stepLen, h.InsideBuilding, &h.WallBuilding, &h.Track, -1, -1, true,
                                       &h.Follow, drifting ? nullptr : &aim);
        remaining -= stepLen;
        effortMeters += went * GetTerrainEffort(GetGridIdx(h.X, h.Y));
        if (went < stepLen * 0.5) { h.HasRoadTarget = false; h.MoveDirX = -h.MoveDirX; h.MoveDirY = -h.MoveDirY; break; }   // Walled in: turn back
    }
    ClampToWorld(h.X, h.Y, &h.MoveDirX, &h.MoveDirY);
    return effortMeters;
}

void SimulationEngine::UpdateZombieSlice(int startIdx, int endIdx, double dtSeconds, int seedOffset) {
    static thread_local std::mt19937 t_rng(static_cast<unsigned int>(std::hash<std::thread::id>{}(std::this_thread::get_id()) + seedOffset));
    const double dt = dtSeconds;

    for (int k = startIdx; k < endIdx; k++) {
        const int i = m_pZombieList ? (*m_pZombieList)[k] : k;
        Zombie& z = Zombies[i];
        if (!z.IsActive) continue;
        if (z.StunSeconds > 0.0) { z.StunSeconds = (std::max)(0.0, z.StunSeconds - dt); continue; }   // Knocked back in a melee fight
        const int wallBefore = z.WallBuilding;   // The wall that stopped it last tick
        z.WallBuilding = -1;
        int currentGridIdx = GetGridIdx(z.X, z.Y);
        // Zombies never tire, but decay and wear slow them down (to ZOMBIE_MIN_SPEED_FRACTION when fully degraded).
        const double decaySpeed = 1.0 - (1.0 - ZOMBIE_MIN_SPEED_FRACTION) * (std::min)(1.0, z.Degradation);
        double currentSpeed = GetTerrainSpeed(currentGridIdx, true) * dt * decaySpeed;
        // Decay dulls its senses (UseDecayWeakens); people's fieldcraft shortens the distance it spots them at.
        const double senses = m_Params.UseDecayWeakens ? (std::max)(0.0, 1.0 - z.Degradation) : 1.0;
        const double detectRange = GetDetectionRange(true, currentGridIdx) * senses;
        auto unseenFactor = [&](const Human& h) {
            return m_Params.UseFieldcraft ? 1.0 - FIELDCRAFT_DETECT_CUT * (std::min)(1.0f, (std::max)(0.0f, h.Fieldcraft)) : 1.0;
        };
        const double startX = z.X, startY = z.Y;
        // --- DECAY ---
        // Environmental decay: faster when warm (Q10 rule), nearly halted when frozen, faster when wet.
        // Wear and tear: distance moved weighted by how hard the ground was to cross. (UseSlowDecay: over years.)
        auto decay = [&]() {
            const WeatherState& wx = m_Weather.Current();
            const double environmental = DecayPerDayAt20() * DecayTempFactor(wx.TempC) * (1.0 + ZOMBIE_DECAY_WET_BONUS * wx.Wetness)
                * (dt / SECONDS_PER_DAY);
            const double moved = FastHypot(z.X - startX, z.Y - startY);
            const double wear = moved * WearPerMeter() *
                0.5 * (GetTerrainEffort(currentGridIdx) + GetTerrainEffort(GetGridIdx(z.X, z.Y)));
            z.Degradation += (environmental + wear) * m_Params.ZombieDecayScale;
            if (z.Degradation >= 1.0) {
                z.Degradation = 1.0;
                z.IsActive = false;          // Collapsed: too decayed to move
                ++m_ZombiesDecayedThisStep;
            }
        };

        // Rose indoors (UseDeadRise): it goes for the people in that building, and leaves by the door when none are left.
        if (z.InsideBuilding >= 0 && m_Buildings[z.InsideBuilding].IsDestroyed) z.InsideBuilding = -1;
        if (z.InsideBuilding >= 0) {
            const int b = z.InsideBuilding;
            const SimBuilding& sb = m_Buildings[b];
            int prey = -1;
            double best = INDOOR_ZOMBIE_SEARCH_METERS;
            m_HumanNearGrid.ForEachNearest(z.X, z.Y, best, [&](int hi, double d) {
                const Human& h = Humans[hi];
                if (h.IsActive && !h.IsInfected && h.InsideBuilding == b && d < best && IsInside(h)) { best = d; prey = hi; }
                return best;
            }, SimProfile::Q_ZOMBIE_SEE_H);
            double tx = sb.DoorX, ty = sb.DoorY;
            if (prey >= 0) {
                z.State = Z_HUNTING; z.TargetHumanID = prey;
                tx = Humans[prey].X; ty = Humans[prey].Y;
                z.LastSeenX = tx; z.LastSeenY = ty; z.WaitTimer = ZOMBIE_CHASE_MEMORY_SECONDS;
            } else {
                z.State = Z_WANDERING; z.TargetHumanID = -1;
            }
            const double dx = tx - z.X, dy = ty - z.Y, d = FastHypot(dx, dy);
            if (d > 1e-6) {
                const SimPoint aim{ tx, ty };
                MoveWalled(z.X, z.Y, dx / d, dy / d, (std::min)(currentSpeed, d), b, &z.WallBuilding, &z.Track, -1, -1, true, &z.Follow, &aim);
            }
            if (prey < 0 && FastHypot(sb.DoorX - z.X, sb.DoorY - z.Y) <= INDOOR_ZOMBIE_EXIT_METERS) {
                // Out through the door: just outside it, away from the middle of the building.
                const double ox = sb.DoorX - sb.CenterX, oy = sb.DoorY - sb.CenterY, ol = FastHypot(ox, oy);
                const double ux = ol > 1e-6 ? ox / ol : 1.0, uy = ol > 1e-6 ? oy / ol : 0.0;
                for (double s = 1.5; s <= 6.0; s += 1.5) {
                    const double nx = sb.DoorX + ux * s, ny = sb.DoorY + uy * s;
                    if (WallAt(nx, ny, -1, -1) < 0) { z.X = nx; z.Y = ny; break; }
                }
                z.InsideBuilding = -1;
                z.RoadDirX = ux; z.RoadDirY = uy; z.WanderSeconds = 0.0;
            }
            decay();
            continue;
        }
        SimProfile::Section_ secZSee(SimProfile::S_Z_SEE);

        // Detect: nearest human in range. m_HumanGrid was synced after the human phase, and humans
        // don't move during this phase, so parallel slices can read it safely.
        int target = -1;
        double targetDist = detectRange;
        if (!m_Params.UseLineOfSight) {
            // Nearest first: the search stops at the first ring beyond the best so far.
            m_HumanNearGrid.ForEachNearest(z.X, z.Y, detectRange, [&](int hi, double d) {
                const Human& h = Humans[hi];
                if (!h.IsActive) return targetDist;
                // People sheltering indoors are hard to spot: only at close range.
                if (h.State == STATE_HOME_STAY && d > detectRange * SHELTER_DETECT_FACTOR) return targetDist;
                if (d <= targetDist && d <= detectRange * unseenFactor(h)) { targetDist = d; target = hi; }
                return targetDist;
            }, SimProfile::Q_ZOMBIE_SEE_H);
        } else {
            // Nearest people in range who are actually visible: buildings, terrain and forest block or
            // shorten the sight line; people keeping still in cover are only seen up close.
            const double range = m_Params.Config.ZombieDetect_Open * senses;
            // Only the nearest SIGHT_CHECKS_PER_ZOMBIE are ever tested, so a k-nearest search finds them without
            // looking at everyone within range (hundreds in a busy area, and more as the population grows).
            constexpr int K = SIGHT_CHECKS_PER_ZOMBIE < 16 ? SIGHT_CHECKS_PER_ZOMBIE : 16;
            std::pair<double, int> cand[K];
            int nc = 0;
            m_HumanNearGrid.ForEachNearest(z.X, z.Y, range, [&](int hi, double d) {
                if (!Humans[hi].IsActive) return nc < K ? range : cand[0].first;
                if (nc < K) { cand[nc++] = { d, hi }; std::push_heap(cand, cand + nc); }
                else if (d < cand[0].first) { std::pop_heap(cand, cand + K); cand[K - 1] = { d, hi }; std::push_heap(cand, cand + K); }
                return nc < K ? range : cand[0].first;   // Max-heap: cand[0] is the farthest kept
            }, SimProfile::Q_ZOMBIE_SEE_H);
            std::sort(cand, cand + nc);
            bool blocked = false;
            for (int q = 0; q < nc && q < SIGHT_CHECKS_PER_ZOMBIE; ++q) {
                const Human& h = Humans[cand[q].second];
                const int inside = ShelterBuildingOf(h);
                double limit = range;
                if (h.State == STATE_HOME_STAY && inside >= 0)   // Indoors: walls (as before), less so behind a broken door
                    limit *= m_Buildings[inside].DoorBroken ? BROKEN_DOOR_DETECT_FACTOR : SHELTER_DETECT_FACTOR;
                else if (h.State == STATE_HIDING) limit *= HIDE_DETECT_FACTOR;
                limit *= unseenFactor(h);
                limit = (std::min)(limit, LightRange(h.X, h.Y) * senses);
                // Sight distance is never shorter than the straight line: too far is too far, no ray needed.
                if (cand[q].first > limit) { blocked = blocked || h.State == STATE_HIDING; continue; }
                const double sd = SightDistance(z.X, z.Y, h.X, h.Y, -1, inside);
                if (sd < 0 || sd > limit) { blocked = blocked || sd < 0 || h.State == STATE_HIDING; continue; }
                target = cand[q].second; targetDist = cand[q].first;
                break;
            }
            if (target < 0 && blocked) ++m_DetectionsAvoided;
        }

        bool pursue = false;
        bool besieging = false;
        // Target indoors behind intact walls and we're at the door: besiege the building (UpdateBuildings
        // wears it down; once breached, the people inside can be bitten).
        secZSee.Stop();
        SimProfile::Section_ secZMove(SimProfile::S_Z_MOVE);
        const bool siegeDrive = m_Params.UseSiegeDrive;
        if (z.SiegeBoredSeconds > 0.0) z.SiegeBoredSeconds -= dt;
        const int targetShelter = target >= 0 ? ShelterBuildingOf(Humans[target]) : -1;
        // Bored with that building: the people inside don't draw it back until a noise stirs it up (DeliverSounds).
        if (siegeDrive && targetShelter >= 0 && targetShelter == z.SiegeBuilding && z.SiegeBoredSeconds > 0.0) target = -1;
        // At the wall of the building they're in (or of a complex drawn around it) counts as at the door.
        const bool atTheirWall = target >= 0 && wallBefore >= 0 &&
            (wallBefore == targetShelter || InsideBuildingOutline(wallBefore, Humans[target].X, Humans[target].Y));
        if (target >= 0 && targetShelter >= 0 && (targetDist <= SIEGE_RANGE_METERS || atTheirWall)) {
            if (siegeDrive && (z.State != Z_WAITING || z.SiegeBuilding != targetShelter)) { z.SiegeBuilding = targetShelter; z.SiegeDrive = 1.0; }
            z.FollowingSound = false;
            z.State = Z_WAITING;
            z.TargetHumanID = target;
            z.LastSeenX = Humans[target].X; z.LastSeenY = Humans[target].Y;
            z.WaitTimer = ZOMBIE_CHASE_MEMORY_SECONDS;
            besieging = true;   // No movement this step
        }
        else if (target >= 0) {
            // Hunting: head straight for the human it can see.
            z.State = Z_HUNTING;
            z.TargetHumanID = target;
            z.LastSeenX = Humans[target].X; z.LastSeenY = Humans[target].Y;
            z.WaitTimer = ZOMBIE_CHASE_MEMORY_SECONDS;
            z.FollowingSound = false;
            pursue = true;
        }
        else if (siegeDrive && z.State == Z_WAITING && z.SiegeBuilding >= 0 && !m_Buildings[z.SiegeBuilding].IsDestroyed) {
            // Still at the walls with nobody in sight: seeing people inside no longer keeps a siege going, only
            // its fading interest (and noises) do.
            besieging = true;
        }
        else if ((z.State == Z_HUNTING || z.State == Z_FOLLOWING) && z.WaitTimer > 0.0) {
            // Lost sight: follow the last known position for a while.
            z.State = Z_FOLLOWING;
            z.WaitTimer -= dt;
            pursue = FastHypot(z.LastSeenX - z.X, z.LastSeenY - z.Y) > ZOMBIE_ARRIVE_METERS;
            if (!pursue) z.WaitTimer = 0.0;
        }
        if (besieging && siegeDrive && SiegeLosesInterest(z, dt, t_rng)) {
            // Gave up: shamble off, away from the building.
            besieging = false;
            const SimBuilding& sb = m_Buildings[z.SiegeBuilding];
            const double ax = z.X - sb.CenterX, ay = z.Y - sb.CenterY, al = FastHypot(ax, ay);
            if (al > 1e-6) { z.RoadDirX = ax / al; z.RoadDirY = ay / al; }
            z.WanderSeconds = 0.0;
            z.WaitTimer = 0.0;
        }
        if (!pursue && !besieging) {
            z.State = Z_WANDERING;
            z.TargetHumanID = -1;
            z.FollowingSound = false;
        }

        if (besieging) {
            // Stay at the door.
        }
        else if (pursue) {
            double dx = z.LastSeenX - z.X, dy = z.LastSeenY - z.Y, d = FastHypot(dx, dy);
            if (d > 1e-6) {
                double stepLen = (std::min)(currentSpeed, d);  // Don't overshoot the target
                const int targetIn = target >= 0 && IsInside(Humans[target]) ? Humans[target].InsideBuilding : -1;
                const SimPoint aim{ z.LastSeenX, z.LastSeenY };
                MoveWalled(z.X, z.Y, dx / d, dy / d, stepLen, -1, &z.WallBuilding, &z.Track, targetIn, -1, true, &z.Follow, &aim);   // Up to their walls
                if (m_Params.UseZombieHeading) { z.RoadDirX = dx / d; z.RoadDirY = dy / d; z.WanderSeconds = 0.0; }   // Keeps going this way afterwards
            }
        }
        else {
            std::uniform_real_distribution<double> r(-1.0, 1.0);
            const double shamble = currentSpeed * ZOMBIE_WANDER_SPEED_FRACTION;
            // Keep a heading (spreading out like a diffusing gas with crowd dynamics).
            if (m_Params.UseCrowdDynamics || m_Params.UseZombieHeading) ZombieWander(z, i, shamble, dt, t_rng);
            else { z.X += r(t_rng) * shamble; z.Y += r(t_rng) * shamble; }
        }
        // Player-built barriers stop it; one with somewhere to go pushes at the panel and wears it down.
        BlockZombieAtBarriers(z, startX, startY, dt, z.State != Z_WANDERING);
        if (m_Params.UseZombieHeading) ClampToWorld(z.X, z.Y, &z.RoadDirX, &z.RoadDirY);   // Turn back at the edge
        else ClampToWorld(z.X, z.Y);

        // --- MOANS ---
        // Seeing someone out in the open (not hiding, not sheltered: besiegers are quiet) makes a zombie moan; a
        // moan it heard may be passed on (PendingMoanWave, set by DeliverSounds). At most one per MOAN_INTERVAL.
        if (z.MoanTimer > 0.0) z.MoanTimer -= dt;
        if (m_Params.UseMoans) {
            const bool sees = z.State == Z_HUNTING && target >= 0 && Humans[target].State != STATE_HIDING;
            if ((sees || z.PendingMoanWave >= 0) && z.MoanTimer <= 0.0) {
                const int wave = sees ? m_NextMoanWave.fetch_add(1, std::memory_order_relaxed) : z.PendingMoanWave;
                z.MoanWave = wave;
                z.MoanTimer = MOAN_INTERVAL_SECONDS;
                SoundEvent e; e.X = (float)z.X; e.Y = (float)z.Y; e.Radius = (float)MOAN_HEAR_METERS; e.Kind = SOUND_MOAN; e.Source = i; e.Wave = wave;
                EmitSound((unsigned)seedOffset, e);
                m_MoansThisStep.fetch_add(1, std::memory_order_relaxed);
            }
            z.PendingMoanWave = -1;   // A relay that had to wait is dropped
        }

        decay();
    }
}

void SimulationEngine::ParallelFor(int count, const std::function<void(int, int, unsigned)>& fn) {
    if (count <= 0) return;
    const unsigned slices = (std::min)(m_pWorkers ? m_pWorkers->Size() : 1u, (unsigned)(std::max)(1, count / (4 * PARALLEL_MIN_ITEMS_PER_SLICE)));
    if (slices <= 1) { fn(0, count, 0); return; }
    const int chunk = (count + (int)slices - 1) / (int)slices;
    m_pWorkers->Run(slices, [&](unsigned s) {
        const int begin = (int)s * chunk, end = (std::min)(count, begin + chunk);
        if (begin < end) fn(begin, end, s);
    });
}

void SimulationEngine::SyncHumanGrids(const std::vector<int>* moved, bool all) {
    const double coarse = (std::max)(m_Params.Config.ZombieDetect_Open, 50.0);
    const double R = m_Params.RadiusMeters + 100.0;
    if (m_HumanGridsDirty || !m_HumanGrid.Ready() || m_HumanGrid.CellSize() < coarse || Humans.size() < m_HumanGrid.Tracked()) {
        m_HumanGrid.Init(coarse, -R, R);
        m_HumanNearGrid.Init(HUMAN_NEAR_CELL_METERS, -R, R);
        m_SepHumans.Init(SEPARATION_CELL_METERS, -R, R);
        m_HumanGridsDirty = false;
        all = true;
    }
    // Who to look at: everyone, or the movers plus anyone spawned since the last sync.
    m_SyncList.clear();
    if (all) { m_SyncList.resize(Humans.size()); for (int i = 0; i < (int)Humans.size(); ++i) m_SyncList[i] = i; }
    else {
        for (int i = (int)m_HumanGrid.Tracked(); i < (int)Humans.size(); ++i) m_SyncList.push_back(i);
        if (moved) m_SyncList.insert(m_SyncList.end(), moved->begin(), moved->end());
    }
    // New cells in parallel (reading the large Human records is the cost), then the few changes serially.
    const int n = (int)m_SyncList.size();
    m_SyncCells.resize((size_t)n * 3);
    m_SyncPos.resize((size_t)n * 2);
    const bool sep = m_Params.UseCrowdDynamics;
    ParallelFor(n, [&](int b, int e, unsigned) {
        for (int k = b; k < e; ++k) {
            const Human& h = Humans[m_SyncList[k]];
            int* c = &m_SyncCells[(size_t)k * 3];
            m_SyncPos[(size_t)k * 2] = h.X; m_SyncPos[(size_t)k * 2 + 1] = h.Y;
            if (!h.IsActive) { c[0] = c[1] = c[2] = -1; continue; }
            c[0] = m_HumanGrid.CellIndex(h.X, h.Y);
            c[1] = m_HumanNearGrid.CellIndex(h.X, h.Y);
            c[2] = (sep && !h.IsInfected && !IsInside(h)) ? m_SepHumans.CellIndex(h.X, h.Y) : -1;   // Bodies collide outdoors only
        }
    });
    for (int k = 0; k < n; ++k) {
        const int i = m_SyncList[k];
        const int* c = &m_SyncCells[(size_t)k * 3];
        const double x = m_SyncPos[(size_t)k * 2], y = m_SyncPos[(size_t)k * 2 + 1];
        m_HumanGrid.PlaceCell(i, c[0], x, y);
        m_HumanNearGrid.PlaceCell(i, c[1], x, y);
        m_SepHumans.PlaceCell(i, c[2], x, y);
    }
}

void SimulationEngine::SyncZombieGrids(const std::vector<int>* moved, bool all) {
    const double R = m_Params.RadiusMeters + 100.0;
    if (m_ZombieSepDirty || !m_ZombieOcc.Ready() || Zombies.size() < m_ZombieOcc.Tracked()) {
        m_ZombieOcc.Init(ZOMBIE_OCC_CELL_METERS, -R, R);
        m_SepZombies.Init(SEPARATION_CELL_METERS, -R, R);
        m_ZombieSepDirty = false;
        all = true;
    }
    const bool sep = m_Params.UseCrowdDynamics;
    auto place = [&](int j) {
        const Zombie& z = Zombies[j];
        m_ZombieOcc.Place(j, z.X, z.Y, z.IsActive);
        if (sep) m_SepZombies.Place(j, z.X, z.Y, z.IsActive);
    };
    if (all) { for (int j = 0; j < (int)Zombies.size(); ++j) place(j); }
    else {
        for (int j = (int)m_ZombieOcc.Tracked(); j < (int)Zombies.size(); ++j) place(j);
        if (moved) for (int j : *moved) place(j);
    }
    m_ZombieOcc.Commit();
}

void SimulationEngine::RebuildZombieGrid(const std::vector<int>* subset) {
    m_ZombieGrid.Reset(250.0);
    auto add = [&](int i) { if (Zombies[i].IsActive) m_ZombieGrid.Insert(i, Zombies[i].X, Zombies[i].Y); };
    if (subset) for (int i : *subset) add(i);
    else for (int i = 0; i < (int)Zombies.size(); ++i) add(i);
    m_ZombieGrid.Finalize();
}
