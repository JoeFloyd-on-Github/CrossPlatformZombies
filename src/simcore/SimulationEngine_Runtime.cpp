#include "SimulationEngine.h"
#include <algorithm>
#include <unordered_map>

// --- RUNTIME CONTROLS, RENDER SNAPSHOTS AND COMBAT FOCUS ---

bool SimulationEngine::TryRunStep() {
    if (!m_bIsReady) return false;
    if (m_LockWaiters.load() > 0) return false;  // Let a waiting PriorityLock (usually the UI) go first

    if (m_bPaused && m_bSnapshotStale) {
        // Paused right after a throttled step: show the state the simulation actually stopped in.
        std::lock_guard<std::recursive_mutex> lock(m_Mutex);
        m_PacingSeconds = 0.0;
        PublishSnapshot();
        m_LastPublish = std::chrono::steady_clock::now();
        m_bSnapshotStale = false;
    }

    if (m_bPaused) {
        // Paused: only run if a single step was requested.
        int pending = m_PendingSingleSteps.load();
        if (pending <= 0 || !m_PendingSingleSteps.compare_exchange_strong(pending, pending - 1)) return false;
    }

    {
        std::lock_guard<std::recursive_mutex> lock(m_Mutex);
        using clock = std::chrono::steady_clock;
        const auto t0 = clock::now();
        const double lastSnapshotMs = m_Phase.Snapshot;
        m_Phase = PhaseTimes();
        m_Phase.Snapshot = lastSnapshotMs;   // Previous step's, reported with this one
        const double dt = ChooseStepSeconds();
        // Pace to the Speed setting (slower while combat is in view, if enabled).
        double speed = m_SpeedMultiplier;
        if (m_bCombatSlow)
            speed = (speed > 0.0) ? (std::min)(speed, COMBAT_FOCUS_SPEED_MULTIPLIER) : COMBAT_FOCUS_SPEED_MULTIPLIER;
        m_PacingSeconds = (speed > 0.0 && !m_bPaused) ? dt / speed : 0.0;
        Step(dt);
        const auto t1 = clock::now();
        UpdateTiming(dt, t0, t1);
        // The UI draws at ~30 fps, so a snapshot per step is wasted work when steps are faster than that.
        if (m_bPaused || m_PacingSeconds >= SNAPSHOT_MIN_INTERVAL_SECONDS ||
            std::chrono::duration<double>(t1 - m_LastPublish).count() >= SNAPSHOT_MIN_INTERVAL_SECONDS) {
            PublishSnapshot();
            m_LastPublish = t1;
            m_bSnapshotStale = false;
            m_Phase.Snapshot = std::chrono::duration<double, std::milli>(clock::now() - t1).count();
        }
        else {
            m_bSnapshotStale = true;
            m_Phase.Snapshot = 0.0;
        }
        m_LastStepEnd = clock::now();
    }
    return true;
}

// Smooths the per-phase times into m_Stats and measures throughput over ~0.5 s windows of continuous
// running (a gap of more than 0.5 s, e.g. a pause, starts a new window).
void SimulationEngine::UpdateTiming(double dtSeconds, std::chrono::steady_clock::time_point start, std::chrono::steady_clock::time_point end) {
    using namespace std::chrono;
    // Averages over windows of >= 0.5 s of running, so one unusual step (e.g. the first after Run, when
    // everyone plans a route) shows up as Slowest Step without distorting the averages for long.
    const double stepMs = duration<double, std::milli>(end - start).count() + m_Phase.Snapshot;   // Snapshot is the previous step's
    // A gap means the sim was paused. Paced steps can legitimately be further apart than 0.5 s (a 60 s step
    // at 60x runs once a second), so only a wait well beyond the pacing counts. (The MFC engine used a fixed
    // 0.5 s, so at its default settings every step looked like a resume and Sim Speed always read 0.)
    const double gapLimit = (std::max)(0.5, m_PacingSeconds * 1.5);
    const bool gap = m_LastStepEnd.time_since_epoch().count() == 0 || duration<double>(start - m_LastStepEnd).count() > gapLimit;
    if (gap) { m_RateWindowStart = start; m_RateSim = 0.0; m_RateBusy = 0.0; m_RateSteps = 0; m_WinPhase = PhaseTimes(); m_WinStepMs = 0.0; m_WinMaxMs = 0.0; }
    m_RateSim += dtSeconds;
    m_RateBusy += stepMs / 1000.0;
    m_RateSteps++;
    m_WinStepMs += stepMs;
    m_WinMaxMs = (std::max)(m_WinMaxMs, stepMs);
    m_WinPhase.Grids += m_Phase.Grids; m_WinPhase.Humans += m_Phase.Humans; m_WinPhase.Zombies += m_Phase.Zombies;
    m_WinPhase.Combat += m_Phase.Combat; m_WinPhase.Post += m_Phase.Post; m_WinPhase.Social += m_Phase.Social;
    m_WinPhase.Snapshot += m_Phase.Snapshot;
    const double wall = duration<double>(end - m_RateWindowStart).count();
    if (wall >= 0.5 || gap) {
        const double n = (double)m_RateSteps;
        m_Stats.StepMs = m_WinStepMs / n;
        m_Stats.MaxStepMs = m_WinMaxMs;
        m_Stats.GridsMs = m_WinPhase.Grids / n; m_Stats.HumansMs = m_WinPhase.Humans / n; m_Stats.ZombiesMs = m_WinPhase.Zombies / n;
        m_Stats.CombatMs = m_WinPhase.Combat / n; m_Stats.PostMs = m_WinPhase.Post / n; m_Stats.SocialMs = m_WinPhase.Social / n;
        m_Stats.SnapshotMs = m_WinPhase.Snapshot / n;
    }
    if (wall >= 0.5) {
        m_Stats.StepsPerSec = m_RateSteps / wall;
        m_Stats.SimSpeed = m_RateSim / wall;
        m_Stats.SimBusy = (std::min)(1.0, m_RateBusy / wall);
        m_RateWindowStart = end; m_RateSim = 0.0; m_RateBusy = 0.0; m_RateSteps = 0;
        m_WinPhase = PhaseTimes(); m_WinStepMs = 0.0; m_WinMaxMs = 0.0;
    }
    else if (gap) {
        m_Stats.StepsPerSec = 0.0; m_Stats.SimSpeed = 0.0; m_Stats.SimBusy = 0.0;   // Single step / just resumed
    }
}

double SimulationEngine::ChooseStepSeconds() {
    const double userStep = m_StepSeconds;
    bool slow = false;
    if (m_bAutoCombatSlowMo) {
        auto now = std::chrono::steady_clock::now();
        if (m_bCombatInFocus) m_LastCombatInFocus = now;
        slow = m_bCombatInFocus ||
            (m_LastCombatInFocus.time_since_epoch().count() != 0 &&
             std::chrono::duration<double>(now - m_LastCombatInFocus).count() < COMBAT_FOCUS_HOLD_SECONDS);
    }
    m_bSlowMoActive = slow && userStep > COMBAT_FOCUS_STEP_SECONDS;
    m_bCombatSlow = slow;
    return slow ? (std::min)(userStep, COMBAT_FOCUS_STEP_SECONDS) : userStep;
}

void SimulationEngine::SetFocusRect(double minX, double minY, double maxX, double maxY) {
    std::lock_guard<std::mutex> lock(m_FocusMutex);
    m_Focus.Valid = true;
    m_Focus.MinX = (std::min)(minX, maxX); m_Focus.MaxX = (std::max)(minX, maxX);
    m_Focus.MinY = (std::min)(minY, maxY); m_Focus.MaxY = (std::max)(minY, maxY);
}

void SimulationEngine::AddCombatEvent(CombatEventType type, double fromX, double fromY, double toX, double toY) {
    CombatEvent e;
    e.StepNumber = m_StepNumber;
    e.Type = type;
    e.FromX = (float)fromX; e.FromY = (float)fromY;
    e.ToX = (float)toX; e.ToY = (float)toY;
    m_RecentEvents.push_back(e);
    while (m_RecentEvents.size() > MAX_RECENT_COMBAT_EVENTS) m_RecentEvents.pop_front();
}

// Combat counts as "in focus" when, inside the visible rectangle, a fight is under way, a combat event
// happened this step, or a zombie is within gun range of a human (a fight is about to start).
// Views wider than COMBAT_FOCUS_MAX_VIEW_METERS are ignored: individual fights can't be followed there.
bool SimulationEngine::DetectCombatInFocus() {
    FocusRect f;
    {
        std::lock_guard<std::mutex> lock(m_FocusMutex);
        f = m_Focus;
    }
    if (!f.Valid) return false;
    if ((f.MaxX - f.MinX) > COMBAT_FOCUS_MAX_VIEW_METERS || (f.MaxY - f.MinY) > COMBAT_FOCUS_MAX_VIEW_METERS) return false;

    auto inFocus = [&f](double x, double y) { return x >= f.MinX && x <= f.MaxX && y >= f.MinY && y <= f.MaxY; };
    bool combat = false;

    for (const auto& link : m_StepLinks)
        if (inFocus(link.HumanX, link.HumanY) || inFocus(link.ZombieX, link.ZombieY)) { combat = true; break; }

    if (!combat) {
        for (auto it = m_RecentEvents.rbegin(); it != m_RecentEvents.rend() && it->StepNumber == m_StepNumber; ++it)
            if (inFocus(it->FromX, it->FromY) || inFocus(it->ToX, it->ToY)) { combat = true; break; }
    }

    if (combat) return true;

    // Imminent fight: a zombie in view within gun range of a human. m_HumanGrid holds positions from
    // this step's zombie phase (humans haven't moved since; anyone bitten is now inactive).
    const double range = m_Params.Config.GunKillRange;
    if (range <= 0) return false;
    for (const auto& z : Zombies) {
        if (!z.IsActive || !inFocus(z.X, z.Y)) continue;
        bool nearHuman = false;
        m_HumanGrid.ForEachNear(z.X, z.Y, range, [&](int hi) {
            const Human& h = Humans[hi];
            if (!nearHuman && h.IsActive && GetDistance(h.X, h.Y, z.X, z.Y) <= range) nearHuman = true;
        }, SimProfile::Q_FOCUS);
        if (nearHuman) return true;
    }
    return false;
}

void SimulationEngine::PublishSnapshot() {
    auto snap = std::make_shared<RenderSnapshot>();
    {
        PriorityLock lock(*this);

        snap->StepNumber = m_StepNumber;
        snap->StepSeconds = m_LastStepSeconds;
        snap->TotalSimDays = m_Params.TotalSimDays;
        snap->CombatInFocus = m_bCombatInFocus;
        snap->PacingSeconds = m_PacingSeconds;

        // Humans in parallel: each slice fills its own part, then the parts are joined in index order.
        long armed = 0, fleeing = 0, resting = 0;
        const unsigned slices = m_pWorkers ? m_pWorkers->Size() : 1u;
        std::vector<std::vector<RenderHuman>> parts(slices);
        std::vector<long> armedP(slices, 0), fleeingP(slices, 0), restingP(slices, 0), workP(slices, 0), schoolP(slices, 0), commuteP(slices, 0), hideP(slices, 0), coverP(slices, 0), runP(slices, 0), indoorP(slices, 0);
        const double simNow = SimSeconds(), recent = (std::max)(RENDER_ACTION_SECONDS, m_LastStepSeconds);
        auto via = [](MoveTrack& t) {
            RenderVia v;
            if (t.N > 0) { v.N = t.N > 1 ? 2 : 1; v.X[0] = t.X[0]; v.Y[0] = t.Y[0]; v.X[1] = t.X[t.N - 1]; v.Y[1] = t.Y[t.N - 1]; }
            t.Clear();   // The next snapshot starts from here
            return v;
        };
        ParallelFor((int)Humans.size(), [&](int begin, int end, unsigned s) {
            auto& out = parts[s];
            out.reserve(end - begin);
            for (int i = begin; i < end; ++i) {
                Human& h = Humans[i];
                if (!h.IsActive) continue;
                if (h.NumGuns > 0 && h.AmmoCount > 0) armedP[s]++;
                if (h.State == STATE_FLEEING) fleeingP[s]++;
                if (h.State == STATE_RESTING) restingP[s]++;
                if (h.Evasion == EVADE_RUN_TO_SHELTER) runP[s]++;
                if (IsInside(h)) indoorP[s]++;
                if (h.Evasion == EVADE_HIDING) hideP[s]++;
                else if (h.Evasion == EVADE_TO_COVER || h.Evasion == EVADE_TO_BUILDING) coverP[s]++;
                if (h.OutingKind != OUTING_NONE && h.OutingBuilding >= 0) {
                    const SimBuilding& ob = m_Buildings[h.OutingBuilding];
                    const bool there = FastHypot(ob.CenterX - h.X, ob.CenterY - h.Y) <= OUTING_NEAR_METERS + std::sqrt(ob.Area) * 0.5;
                    if (there && h.OutingKind == OUTING_WORK) workP[s]++;
                    else if (there && h.OutingKind == OUTING_SCHOOL) schoolP[s]++;
                    else if (!there) commuteP[s]++;
                }
                out.push_back({ h.ID, (float)h.X, (float)h.Y, (float)h.FoodDays, (float)h.WaterDays, (unsigned char)h.State,
                                (float)h.MoveDirX, (float)h.MoveDirY, (float)h.Energy,
                                (unsigned char)(std::min)(h.Age, 255), (unsigned char)h.Sex, (unsigned char)h.Goal,
                                (unsigned char)(h.IsLeader ? 1 : 0) , h.HomeID});
                RenderHuman& r = out.back();
                {   // Strongest group, for the map's group markers
                    double best = -1.0;
                    for (int g = 0; g < h.NumGroups; ++g) if (h.Groups[g].Allegiance > best) { best = h.Groups[g].Allegiance; r.Group = h.Groups[g].GroupID; }
                }
                const bool inside = IsInside(h);
                if (inside) r.Flags |= RF_INSIDE;
                if (h.Evasion == EVADE_HIDING) r.Flags |= RF_HIDING;
                if (!inside) {
                    if (simNow - h.LastMeleeSeconds <= recent) r.Flags |= RF_MELEE;
                    else if (simNow - h.LastBowSeconds <= recent) r.Flags |= RF_SHOOTING | RF_BOW;
                    else if (simNow - h.LastShotSeconds <= recent) r.Flags |= RF_SHOOTING;
                    if (r.Flags & (RF_MELEE | RF_SHOOTING)) { r.FaceX = h.FaceX; r.FaceY = h.FaceY; }
                }
                r.MeleeType = h.MeleeType;
                r.Name = h.Name;
                r.Look = PersonLook(h.ID);
                r.Via = via(h.Track);
            }
        });
        size_t total = 0;
        long atWork = 0, atSchool = 0, commuting = 0;
        for (unsigned s = 0; s < slices; ++s) {
            total += parts[s].size(); armed += armedP[s]; fleeing += fleeingP[s]; resting += restingP[s];
            atWork += workP[s]; atSchool += schoolP[s]; commuting += commuteP[s];
        }
        long hiding = 0, cover = 0, running = 0, indoors = 0;
        for (unsigned s = 0; s < slices; ++s) { hiding += hideP[s]; cover += coverP[s]; running += runP[s]; indoors += indoorP[s]; }
        UpdateZombieSpacing();
        m_Stats.RunningToShelter = running; m_Stats.Indoors = indoors; m_Stats.BreakIns = m_BreakIns.load();
        m_Stats.HumansHiding = hiding; m_Stats.HumansTakingCover = cover;
        m_Stats.DetectionsAvoided = m_DetectionsAvoided.load();
        m_Stats.StillAtWork = atWork; m_Stats.StillAtSchool = atSchool; m_Stats.CommutingHome = commuting;
        snap->Humans.reserve(total);
        for (auto& p : parts) snap->Humans.insert(snap->Humans.end(), p.begin(), p.end());
        snap->Zombies.reserve(Zombies.size());
        double decaySum = 0.0;
        long followingMoans = 0;
        for (auto& z : Zombies) {
            if (!z.IsActive) { z.Track.Clear(); continue; }
            decaySum += z.Degradation;
            if (z.State == Z_FOLLOWING && z.FollowingSound) ++followingMoans;
            snap->Zombies.push_back({ z.ID, (float)z.X, (float)z.Y, (float)z.Health, (unsigned char)z.State,
                                      (float)z.LastSeenX, (float)z.LastSeenY, (float)z.Degradation });
            RenderZombie& r = snap->Zombies.back();
            if (z.StunSeconds > 0.0) r.Flags |= RF_STUNNED;
            else if (z.State == Z_HUNTING && FastHypot(z.LastSeenX - z.X, z.LastSeenY - z.Y) <= RENDER_BITE_METERS) r.Flags |= RF_BITING;
            r.Via = via(z.Track);
            r.Name = z.Name; r.FormerSex = z.FormerSex; r.FormerAge = z.FormerAge;
            r.Look = ZombieLook(z.OriginalHumanID, z.ID);
        }
        m_Stats.FollowingSounds = followingMoans;
        long onGround = 0;
        for (const auto& r : m_Resources) {
            if (!r.IsActive) continue;
            snap->Resources.push_back({ (float)r.X, (float)r.Y, (unsigned char)r.Type, r.Kind, (float)r.Amount, r.ID });
            ++onGround;
        }
        m_Stats.ItemsOnGround = onGround;

        snap->Links = m_StepLinks;
        const unsigned long long firstStep = (m_StepNumber > COMBAT_EVENT_SNAPSHOT_STEPS) ? m_StepNumber - COMBAT_EVENT_SNAPSHOT_STEPS : 0;
        for (const auto& e : m_RecentEvents) if (e.StepNumber > firstStep) snap->Events.push_back(e);

        const long destroyed = m_Stats.BuildingsDestroyed;   // Counted as buildings fall (UpdateBuildings)
        m_Stats.TotalHumans = (long)snap->Humans.size();
        m_Stats.HumansArmed = armed;
        m_Stats.HumansFleeing = fleeing;
        m_Stats.HumansResting = resting;
        m_Stats.AvgZombieDecay = snap->Zombies.empty() ? 0.0 : decaySum / snap->Zombies.size();
        snap->Weather = m_Weather.Current();
        snap->SunAltitudeDeg = (float)m_SunAltitudeDeg; snap->SunAzimuthDeg = (float)m_SunAzimuthDeg;
        snap->MoonAltitudeDeg = (float)m_MoonAltitudeDeg; snap->MoonAzimuthDeg = (float)m_MoonAzimuthDeg;
        snap->MoonLight = (float)m_MoonLight; snap->PowerUp = m_PowerUp;
        m_Stats.TotalZombies = (long)snap->Zombies.size();
        m_Stats.TotalBuildings = (long)m_Buildings.size();
        m_Stats.BuildingsDestroyed = destroyed;
        m_Stats.SimTime = m_Params.CurrentTimeOfDay;
        snap->Stats = m_Stats;

        // Building status for the map (cheap: one byte per building, compared against the last one).
        {
            std::vector<unsigned char> status(m_Buildings.size());
            for (size_t i = 0; i < m_Buildings.size(); ++i) {
                const SimBuilding& b = m_Buildings[i];
                unsigned char st = b.IsDestroyed ? BUILDING_DESTROYED
                          : b.Health > b.MaxHealth * 1.05 ? BUILDING_FORTIFIED
                          : b.Health < b.MaxHealth * 0.95 ? BUILDING_DAMAGED : BUILDING_INTACT;
                if (!b.IsDestroyed) {
                    if (b.BarricadeFamily >= 0 || b.BarricadeGroup >= 0) st |= BUILDING_BARRICADED;
                    if (b.DoorBroken) st |= BUILDING_DOOR_BROKEN;
                    if (st == BUILDING_FORTIFIED || (st & BUILDING_CODE_MASK) == BUILDING_FORTIFIED) {
                        const double f = (b.Health / std::max(1e-9, b.MaxHealth) - 1.0) / (FORTIFY_MAX_FACTOR - 1.0);
                        st |= (unsigned char)(std::clamp((int)std::lround(f * 15.0), 1, 15) << BUILDING_LEVEL_SHIFT);
                    }
                }
                status[i] = st;
            }
            if (!m_pBuildingStatus || *m_pBuildingStatus != status)
                m_pBuildingStatus = std::make_shared<const std::vector<unsigned char>>(std::move(status));
            snap->BuildingStatus = m_pBuildingStatus;
        }

        // Power, barriers and generators: shared until they change.
        snap->NightNow = m_SunAltitudeDeg < 0.0;
        if (m_PowerChanged || !m_FeederSnap) {
            m_FeederSnap = std::make_shared<const std::vector<unsigned char>>(m_FeederPowered);
            m_LightSnap = std::make_shared<const std::vector<unsigned char>>(m_BuildingLights);
            m_GeneratorSnap = std::make_shared<const std::vector<SimGenerator>>(m_Generators);
            m_PowerChanged = false;
        }
        snap->FeederPowered = m_FeederSnap; snap->BuildingLights = m_LightSnap; snap->Generators = m_GeneratorSnap;
        if (m_BarriersChanged.exchange(false) || !m_BarrierSnap) {
            std::lock_guard<std::mutex> lock(m_BarrierMutex);
            m_BarrierSnap = std::make_shared<const std::vector<SimBarrier>>(m_Barriers);
        }
        snap->Barriers = m_BarrierSnap;
        // Groups: where each is (members' middle) and how spread out.
        snap->Groups.clear();
        for (const SimGroup& g : m_Groups) {
            if (!g.Active) continue;
            RenderGroup rg;
            rg.ID = g.ID; rg.Name = GroupName(g); rg.Leader = g.LeaderID; rg.PlayerMade = g.PlayerMade;
            double sx = 0, sy = 0; int n = 0;
            for (int i : g.Members) if (i >= 0 && i < (int)Humans.size() && Humans[i].IsActive) { sx += Humans[i].X; sy += Humans[i].Y; ++n; }
            if (n == 0) continue;
            rg.Members = n; rg.X = (float)(sx / n); rg.Y = (float)(sy / n);
            double r = 0;
            for (int i : g.Members) if (Humans[i].IsActive) r = (std::max)(r, FastHypot(Humans[i].X - rg.X, Humans[i].Y - rg.Y));
            rg.Radius = (float)r;
            snap->Groups.push_back(std::move(rg));
        }

        // Pane data (attack log tail + encounters) changes far less often than positions and can be large,
        // so copy it only when it changed, and at most a few times a second while running.
        const size_t signature = m_AttackLog.size() * 1000003u + m_HistoryEncounters.size() * 7919u
            + m_ActiveEncounters.size() * 131u + (size_t)m_NextEncounterID;
        const auto now = std::chrono::steady_clock::now();
        const bool throttled = !m_bPaused && m_pCombatData &&
            std::chrono::duration<double>(now - m_LastCombatDataPublish).count() < 0.25;
        if (signature != m_CombatDataSignature && !throttled) {
            auto data = std::make_shared<CombatDataSnapshot>();
            data->Version = (m_pCombatData ? m_pCombatData->Version : 0) + 1;
            const size_t maxAttacks = 50;
            size_t first = (m_AttackLog.size() > maxAttacks) ? m_AttackLog.size() - maxAttacks : 0;
            data->RecentAttacks.assign(m_AttackLog.begin() + first, m_AttackLog.end());
            data->Encounters = m_HistoryEncounters;
            for (const auto& pair : m_ActiveEncounters) data->Encounters.push_back(pair.second);

            m_CombatDataSignature = signature;
            m_LastCombatDataPublish = now;
            std::lock_guard<std::mutex> lock(m_SnapshotMutex);
            m_pCombatData = std::move(data);
        }
    }

    std::lock_guard<std::mutex> lock(m_SnapshotMutex);
    m_pSnapshot = std::move(snap);
}

std::shared_ptr<const RenderSnapshot> SimulationEngine::GetSnapshot() const {
    std::lock_guard<std::mutex> lock(m_SnapshotMutex);
    return m_pSnapshot;
}

std::shared_ptr<const CombatDataSnapshot> SimulationEngine::GetCombatData() const {
    std::lock_guard<std::mutex> lock(m_SnapshotMutex);
    return m_pCombatData;
}
