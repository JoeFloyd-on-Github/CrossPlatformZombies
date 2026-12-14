#include "SimulationEngine.h"
#include "SimWorldLoader.h"
#include <atomic>
#include <random>
#include <thread>
#include <algorithm>
#include <unordered_set>

// --- CORE IMPLEMENTATION ---

SimulationEngine::SimulationEngine()
    : rng(std::random_device{}())
    , m_bIsReady(false)
    , m_bPaused(true)
    , m_Callback(nullptr)
{
}

SimulationEngine::~SimulationEngine()
{
}

void SimulationEngine::SetPaused(bool bPaused) {
    m_bPaused = bPaused;
    if (bPaused) {
        PriorityLock lock(*this);
    }
}

void SimulationEngine::InitializeGrid(const SimParams& params) 
{
    double worldWidth = m_Params.RadiusMeters * 2.0;

    // Target 1000m, but ensure we don't exceed 4096 tiles
    m_SimTileSize = 1000.0;

    // Calculate potential count
    int cells = (int)std::ceil(worldWidth / m_SimTileSize);

    // If too many, scale up tile size
    if (cells * cells > 4096) {
        // Reverse calc: sqrt(4096) = 64
        // So max 64x64 grid
        m_SimTileSize = worldWidth / 64.0;
        cells = 64;
    }

    m_TileCols = cells;
    m_TileRows = cells;

    m_SimTiles.clear();
    m_SimTiles.resize(m_TileCols * m_TileRows);

    // Re-init mutexes (cannot be resized easily, so clear and rebuild)
    m_TileMutexes.clear();
    // std::vector<std::mutex> is not movable/copyable directly in some C++ versions
    // so we use a trick or just a fixed vector of ptrs. 
    // Ideally, we use a deque or vector of unique_ptr, but for simplicity in MFC/VS2019+
    // we will just construct them. 
    // actually std::vector<std::mutex> is problematic. 
    // Let's use a unique_ptr wrapper or just a fixed large array if stack allows, 
    // but dynamic is better.
    // Implementation: Since std::mutex is not movable, we CANNOT use std::vector<std::mutex> resize.
    // We will use a vector of unique_ptr.
    // FIX in Header (implied change to SimulationEngine.h declaration above):
    // std::vector<std::unique_ptr<std::mutex>> m_TileMutexes;
    m_TileMutexes.resize(m_SimTiles.size());
    for (auto& m : m_TileMutexes) m = std::make_unique<std::mutex>();
}


void SimulationEngine::InitializeBuildings(const SimParams& params)
{
    // --- INITIALIZE INFRASTRUCTURE & BUILDING RESOURCES ---
    std::normal_distribution<double> distFood(21.0, 5.0); // Avg 3 weeks (21 days)
    std::uniform_real_distribution<double> distProb(0.0, 1.0);

    for (size_t i = 0; i < m_Buildings.size(); ++i) {
        m_Buildings[i].ID = (int)i;
        double width = m_Buildings[i].geometry.empty() ? 10.0 : std::abs(m_Buildings[i].geometry[0].x - m_Buildings[i].geometry[1].x);
        if (width < 10.0) width = 10.0;
        m_Buildings[i].MaxHealth = 1000.0 + (width * 5.0);
        m_Buildings[i].Health = m_Buildings[i].MaxHealth;
        m_Buildings[i].IsDestroyed = false;

        m_Buildings[i].FoodStoreDays = distFood(rng);
        if (m_Buildings[i].FoodStoreDays < 0) m_Buildings[i].FoodStoreDays = 0;

        m_Buildings[i].BottledWaterDays = distFood(rng);
        if (m_Buildings[i].BottledWaterDays < 0) m_Buildings[i].BottledWaterDays = 0;

        m_Buildings[i].GunStore = 0;
        m_Buildings[i].AmmoStore = 0;
        m_Buildings[i].BowStore = m_Buildings[i].ArrowStore = m_Buildings[i].MeleeStore = 0;
        if (m_Params.UseWeaponTactics && (m_Buildings[i].type == SINGLE_FAMILY || m_Buildings[i].type == APARTMENT)) {
            // Homes: now and then a hunting bow or crossbow; often an axe, machete or crowbar in the garage.
            if (distProb(rng) < HOME_BOW_CHANCE) { m_Buildings[i].BowStore = 1; m_Buildings[i].ArrowStore = HOME_ARROWS; }
            if (distProb(rng) < HOME_MELEE_CHANCE) m_Buildings[i].MeleeStore = 1;
        }

        // Some buildings hold guns (BUILDING_GUN_CHANCE)
        if (distProb(rng) < BUILDING_GUN_CHANCE) {
            // Small percentage of those (e.g. 5%) have cache up to 10 guns
            if (distProb(rng) < 0.05) {
                m_Buildings[i].GunStore = 1 + (rng() % 10);
                m_Buildings[i].AmmoStore = 20 + (rng() % 80);
            }
            else {
                // Most have 1 gun, < 20 ammo
                m_Buildings[i].GunStore = 1;
                m_Buildings[i].AmmoStore = rng() % 20;
            }
        }
    }
    ApplyBuildingData();   // Region-pack data: building levels, stocks at real stores/police/hospitals
    InitializeBuildingAccess();   // Which houses are unlocked to outsiders
}

int SimulationEngine::GetSimTileIdx(double x, double y) {
    if (m_SimTiles.empty()) return -1;

    // Offset to 0,0
    double offX = x + m_Params.RadiusMeters;
    double offY = m_Params.RadiusMeters - y; // Top-down Y for grid logic usually, or just consistency
    // Note: SimTile logic doesn't strictly care about Y direction as long as it's consistent.
    // Using standard Cartesian (Y up) -> (Y - MinY).
    // Let's match GridNode logic:
    // int gy = (int)((y + m_Params.RadiusMeters) / cellSize); 
    // This assumes Y increases.

    int tx = (int)(offX / m_SimTileSize);
    int ty = (int)((y + m_Params.RadiusMeters) / m_SimTileSize);

    if (tx < 0) tx = 0;
    if (tx >= m_TileCols) tx = m_TileCols - 1;
    if (ty < 0) ty = 0;
    if (ty >= m_TileRows) ty = m_TileRows - 1;

    return ty * m_TileCols + tx;
}

void SimulationEngine::UpdateEntityTile(Human& h) {
    int newTile = GetSimTileIdx(h.X, h.Y);
    if (newTile == h.CurrentTileID) return;

    // Remove from old
    if (h.CurrentTileID != -1 && h.CurrentTileID < m_SimTiles.size()) {
        std::lock_guard<std::mutex> lock(*m_TileMutexes[h.CurrentTileID]);
        auto& ids = m_SimTiles[h.CurrentTileID].HumanIDs;
        // Swap and pop for O(1) removal
        for (size_t i = 0; i < ids.size(); ++i) {
            if (ids[i] == h.ID) {
                ids[i] = ids.back();
                ids.pop_back();
                break;
            }
        }
    }

    // Add to new
    if (newTile != -1 && newTile < m_SimTiles.size()) {
        std::lock_guard<std::mutex> lock(*m_TileMutexes[newTile]);
        m_SimTiles[newTile].HumanIDs.push_back(h.ID);
    }

    h.CurrentTileID = newTile;
}

void SimulationEngine::UpdateEntityTile(Zombie& z) {
    int newTile = GetSimTileIdx(z.X, z.Y);
    if (newTile == z.CurrentTileID) return;

    // Remove from old
    if (z.CurrentTileID != -1 && z.CurrentTileID < m_SimTiles.size()) {
        std::lock_guard<std::mutex> lock(*m_TileMutexes[z.CurrentTileID]);
        auto& ids = m_SimTiles[z.CurrentTileID].ZombieIDs;
        for (size_t i = 0; i < ids.size(); ++i) {
            if (ids[i] == z.ID) {
                ids[i] = ids.back();
                ids.pop_back();
                break;
            }
        }
    }

    // Add to new
    if (newTile != -1 && newTile < m_SimTiles.size()) {
        std::lock_guard<std::mutex> lock(*m_TileMutexes[newTile]);
        m_SimTiles[newTile].ZombieIDs.push_back(z.ID);
    }

    z.CurrentTileID = newTile;
}

// Determine which tile or tiles a building occupies.  
void SimulationEngine::UpdateEntityTiles(SimBuilding& b)
{
 
}


void SimulationEngine::UpdateEntityTile(SimResource& r) {
    int newTile = GetSimTileIdx(r.X, r.Y);
    if (newTile == r.CurrentTileID) return;

    // Remove from old
    if (r.CurrentTileID != -1 && r.CurrentTileID < m_SimTiles.size()) {
        std::lock_guard<std::mutex> lock(*m_TileMutexes[r.CurrentTileID]);
        auto& ids = m_SimTiles[r.CurrentTileID].SimResourceIDs;
        for (size_t i = 0; i < ids.size(); ++i) {
            if (ids[i] == r.ID) {
                ids[i] = ids.back();
                ids.pop_back();
                break;
            }
        }
    }

    // Add to new
    if (newTile != -1 && newTile < m_SimTiles.size()) {
        std::lock_guard<std::mutex> lock(*m_TileMutexes[newTile]);
        m_SimTiles[newTile].SimResourceIDs.push_back(r.ID);
    }

    r.CurrentTileID = newTile;
}

// Determine which tile or tiles a road occupies.  
void SimulationEngine::UpdateEntityTiles(SimRoad& r)
{

}

void SimulationEngine::InitializeWorld(const SimParams& params, ProgressCallback onProgress) {
    PriorityLock lock(*this);
    m_bIsReady = false;
    m_bPaused = true;
    m_Params = params;
    m_Callback = onProgress;

    std::uniform_real_distribution<double> distProb(0.0, 1.0);

    Humans.clear();
    m_HumanGridsDirty = true;
    Zombies.clear();
    m_ZombieSepDirty = true;
    m_Corpses.clear();
    m_IndoorZombieAt.clear();
    m_HelpEvents.clear();
    WorldGrid.clear();
    m_Roads.clear();
    m_Buildings.clear();
    m_Resources.clear(); m_ItemsDirty = true;
    m_AttackLog.clear();
    m_ActiveEncounters.clear();
    m_HistoryEncounters.clear();
    m_Stats = SimStats();
    m_Sounds.clear();
    for (auto& v : m_SoundSlices) v.clear();
    m_NextMoanWave = 0; m_MoansThisStep = 0; m_SiegesAbandoned = 0;
    m_StepNumber = 0;
    m_LastStepSeconds = 0.0;
    m_StepLinks.clear();
    m_RecentEvents.clear();
    m_bCombatInFocus = false;
    m_bSlowMoActive = false;
    m_LastCombatInFocus = std::chrono::steady_clock::time_point();
    m_CombatDataSignature = (size_t)-1;   // Force the panes' combat data to republish for the new world
    if (m_Params.SimStepsPerSecond > 0) m_SpeedMultiplier = m_Params.SimStepsPerSecond;   // Dialog "Speed x" field

    // Initialize Grid
    int gridSize = (int)((m_Params.RadiusMeters * 2) / DEFAULT_GRID_RES);
    if (gridSize < 100) gridSize = 100;
    WorldGrid.resize(gridSize * gridSize);
    UpdateGridGeometry();
    for (int i = 0; i < WorldGrid.size(); i++) {
        WorldGrid[i].ID = i;
        WorldGrid[i].Terrain = FIELD;
        WorldGrid[i].VegetationDensity = 0.2;   // Open field default; land-cover polygons overwrite it
    }

    SimFeatureSource& source = GetFeatureSource();
    const std::string cacheKey = WorldCacheKey(source);
    const std::string cachePath = source.CachePath();
    if (!cachePath.empty() && LoadWorldCache(cachePath, cacheKey)) {
        ReportProgress(50, "Loaded world cache");
    } else {
    ReportProgress(10, "Loading Environment...");
    m_LandCover.clear();
    SimWorldLoader::LoadEnvironment(source, m_Params, &WorldGrid, &m_LandCover);

    ReportProgress(25, "Loading Elevation...");
    m_HasElevation = m_Params.UseElevation && source.FillElevation(m_Params, WorldGrid);

    ReportProgress(30, "Loading Roads...");
    SimWorldLoader::LoadRoads(source, m_Params, m_Roads, WorldGrid);

    ReportProgress(50, "Loading Buildings...");
    SimWorldLoader::LoadBuildings(source, m_Params, m_Buildings, WorldGrid);

    if (!cachePath.empty()) {
        ReportProgress(55, "Saving world cache...");
        SaveWorldCache(cachePath, cacheKey);
    }
    }

    ReportProgress(58, "Loading census blocks and points of interest...");
    LoadRegionExtras(source);

    ReportProgress(60, "Building GIS Cache...");
    BuildIntersectionCache();
    BuildRoadGraph();          // Climbing costs effort when elevation is loaded

    ReportProgress(65, "Initializing Spatial Grid...");
    InitializeGrid(params);
    ReportProgress(65, "Initializing Buildings...");
    InitializeBuildings(params);


    for (size_t i = 0; i < m_Roads.size(); ++i) {
        m_Roads[i].ID = (int)i;
    }

    BuildSpawnRoadList();
    ComputeBuildingDoors();   // Entrances facing the street; homes and routes use them
    BuildCostGrid();          // Walking cost per 10 m cell for route planning
    BuildWallIndex();         // Building outlines that bodies can't walk through
    m_Barriers.clear(); m_NextBarrierID = 0; RebuildBarrierIndex(); m_BarriersChanged = true;
    m_Generators.clear();
    LoadPower();              // Substations, street feeders and lights

    ReportProgress(80, "Spawning Humans...");
    if (m_Params.LateStageDays > 0.0) {
        // A late-stage world: the clock starts that many days on (less the settling day), so the date, the season, the
        // failed taps and phones all follow; without UseSlowDecay zombies decay more slowly (LATE_DECAY_SCALE).
        // Settling runs up to the start time on day T, so the clock starts that long before it.
        const double settle = m_Params.LateSettleDays >= 0.0 ? m_Params.LateSettleDays : LATE_SETTLE_DAYS;
        const double begin = (std::max)(0.0, std::floor(m_Params.LateStageDays) + m_Params.CurrentTimeOfDay / 24.0 - settle);
        m_Params.TotalSimDays = std::floor(begin);
        m_Params.CurrentTimeOfDay = (begin - std::floor(begin)) * 24.0;
        if (m_Params.ZombieDecayScale == 1.0 && !m_Params.UseSlowDecay) m_Params.ZombieDecayScale = LATE_DECAY_SCALE;   // Slow decay: one rate everywhere
    }
    InitializeWeather();      // Spawn locations depend on the calendar (weekday) and time of day
    m_StartHour = m_Params.CurrentTimeOfDay;
    GeneratePopulation();     // Households, homes, ages, gender, and where everyone is right now
    ComputeSocialStats();
    m_SocialTimer = 0.0;
    m_LastShelterDay = -1;

    ReportProgress(90, "Spawning Zombies...");
    if (m_Params.LateStageDays > 0.0) {
        ReportProgress(90, "Late stage: survivors, groups, ruins and zombies...");
        GenerateLateStage();
    }
    else for (int i = 0; i < m_Params.ZombieCount; i++) {
        Zombie z;
        z.ID = 10000 + i;
        z.IsActive = true;
        z.Health = 100.0;
        SpawnEntityOnRoad(m_Params.RadiusMeters, z.X, z.Y, z.RoadDirX, z.RoadDirY);
        z.OriginX = z.X;
        z.OriginY = z.Y;
        z.MoanTimer = std::uniform_real_distribution<>(0.0, 60.0)(rng);
        Zombies.push_back(z);
    }

    AssignNames();            // Everyone, and the first zombies (who were people too)

    ReportProgress(95, "Spawning Random Resources...");
    for (int i = 0; i < 50; i++) {
        double rx, ry, dx, dy;
        SpawnEntityOnRoad(m_Params.RadiusMeters, rx, ry, dx, dy);
        PlaceResourceAt(rx, ry, std::uniform_int_distribution<int>(0, 2)(rng));
    }

    if (m_Params.LateStageDays > 0.0) {
        ReportProgress(97, "Late stage: settling for a day...");
        m_bIsReady = true;
        SettleLateStage();
    }

    ReportProgress(100, "Simulation Ready");
    m_bIsReady = true;
    PublishSnapshot();
}

void SimulationEngine::Step(double dtSeconds) {
    // Pause / single-step decisions are made by TryRunStep(); Step() always advances.
    if (!m_bIsReady) return;

    std::lock_guard<std::recursive_mutex> lock(m_Mutex);

    m_StepNumber++;
    m_LastStepSeconds = dtSeconds;
    m_StepLinks.clear();

    m_Params.CurrentTimeOfDay += (dtSeconds / SECONDS_PER_HOUR);
    if (m_Params.CurrentTimeOfDay >= 24.0) {
        m_Params.CurrentTimeOfDay -= 24.0;
        m_Params.TotalSimDays += 1.0;
    }
    m_Stats.StepSize = dtSeconds;
    m_Weather.Advance(m_Params.TotalSimDays, m_Params.CurrentTimeOfDay, dtSeconds);  // Read by the phases below
    UpdateAmbientLight();


    if (!m_pWorkers) {
        unsigned int numThreads = std::thread::hardware_concurrency();
        if (numThreads == 0) numThreads = 2;
        m_pWorkers = std::make_unique<SimWorkerPool>(numThreads);
    }
    // --- MOVEMENT AND COMBAT ---
    // At the finest step everyone moves together. Otherwise each entity gets the longest step in which it
    // cannot meet the other kind (RunAdaptive): far from any of them, one step; within reach of detection,
    // AWARE_STEP_SECONDS; within reach of contact, FINE_STEP_SECONDS. Accuracy no longer depends on dt.
    m_AbandonsThisStep = 0;
    m_ZombiesDecayedThisStep = 0;
    m_PlanBudget = ROUTE_PLAN_BUDGET_PER_STEP;
    m_PlansThisStep = 0; m_ReplansThisStep = 0;
    m_OverlapsThisStep = 0; m_TogetherThisStep = 0;
    m_MoansThisStep = 0;
    m_GunshotsThisStep = 0; m_BowShotsThisStep = 0; m_ZombiesDrawnThisStep = 0; m_HideBreaksThisStep = 0; m_HeardThisStep = 0; m_SoundReplansThisStep = 0; m_ItemsPickedThisStep = 0;
    // Everyone's brief once a step (catches changes made between ticks: deaths, social updates, edits);
    // after that each tick refreshes only those it updated.
    { SimProfile::Scope sp(SimProfile::T_BRIEFS); BuildHumanBriefs(nullptr); }
    MarkIndoorZombies();   // Zombies that rose indoors: the people in those buildings aren't sheltered from them
    if (dtSeconds <= FINE_STEP_SECONDS + 1e-9) {
        RunPhases(dtSeconds, nullptr, nullptr, nullptr, nullptr);
        m_Stats.HotEntities = 0; m_Stats.FineEntities = 0; m_Stats.ThresholdHumans = 0;
    }
    else {
        RunAdaptive(dtSeconds);
    }
    m_Stats.Abandonments = m_AbandonsThisStep.load();   // People abandoning someone right now (not cumulative)
    m_Stats.PlansLastStep = m_PlansThisStep.load();
    m_Stats.OverlapsResolved = m_OverlapsThisStep.load();
    m_Stats.TravellingTogether = m_TogetherThisStep.load();
    m_Stats.MoansLastStep = m_MoansThisStep.load();
    CountWallIntrusions();
    CountOccupants();
    m_Stats.GunshotsLastStep = m_GunshotsThisStep.load();
    m_Stats.BowShotsLastStep = m_BowShotsThisStep.load();
    m_Stats.ZombiesDrawnLastStep = m_ZombiesDrawnThisStep.load();
    m_Stats.HideBreaksLastStep = m_HideBreaksThisStep.load();
    m_Stats.HeardLastStep = m_HeardThisStep.load(); m_Stats.SoundReplansLastStep = m_SoundReplansThisStep.load();
    m_Stats.ItemsPickedLastStep = m_ItemsPickedThisStep;
    m_Stats.SpearsMade = m_SpearsMade.load(); m_Stats.BowsMade = m_BowsMade.load(); m_Stats.ArrowsMade = m_ArrowsMade.load();
    m_Stats.ScavengeTrips = m_ScavengeTrips.load();
    m_Stats.ScavengeBuildingsPerTrip = m_Stats.ScavengeTrips > 0 ? double(m_ScavengeBuildings.load()) / m_Stats.ScavengeTrips : 0.0;
    m_Stats.CacheDeposited = m_CacheDepositCentidays.load() / 100.0;
    m_Stats.ScavengeFoodHome = m_Stats.ScavengeTrips > 0 ? m_ScavengeFoodCentidays.load() / 100.0 / m_Stats.ScavengeTrips : 0.0;
    m_Stats.SiegesAbandoned = m_SiegesAbandoned.load();
    m_Stats.ReplansLastStep = m_ReplansThisStep.load();
    if (m_TravelCm.load() > 0) m_Stats.RoadShare = (double)m_RoadCm.load() / m_TravelCm.load();
    if (m_DetourCount.load() > 0) m_Stats.DetourRatio = m_DetourSumMilli.load() / 1000.0 / m_DetourCount.load();
    m_Stats.ZombiesDecayed += m_ZombiesDecayedThisStep.load();

    auto tPost = std::chrono::steady_clock::now();
    // --- POST-PROCESSING ---
    // Handle death conversions here to avoid threading issues with m_Resources vector.
    // Found by a parallel scan; converted serially (spawning and loot touch shared state).
    m_CombatScan.resize(m_pWorkers->Size());
    for (auto& v : m_CombatScan) v.clear();
    ParallelFor((int)Humans.size(), [&](int begin, int end, unsigned slice) {
        for (int i = begin; i < end; ++i) if (Humans[i].IsActive && Humans[i].IsInfected) m_CombatScan[slice].push_back(i);
    });
    std::vector<int> dying;
    for (const auto& v : m_CombatScan) dying.insert(dying.end(), v.begin(), v.end());
    for (int di : dying) {
        Human& h = Humans[di];
        {
            // Thirst or hunger. Turns at once without UseDeadRise; otherwise lies dead and rises later (UpdateCorpses).
            KillHuman(h, h.TimeWithoutWater >= DEATH_DAYS_NO_WATER ? DEATH_THIRST : DEATH_HUNGER, 0.0);

            AttackEvent ae;
            ae.HumanID = h.ID;
            ae.ZombieID = -1;
            ae.X = h.X; ae.Y = h.Y;
            ae.HumanSurvived = false;
            ae.Description = "Succumbed to elements or infection";
            m_AttackLog.push_back(ae);

            m_Stats.HumansInfected++;
        }
    }
    UpdateCorpses(dtSeconds);   // The dead rise, unless someone dealt with them

    UpdateBuildings(dtSeconds);
    if (SimProfile::On()) SimProfile::Get().Ms[SimProfile::T_POST] += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tPost).count();
    auto tSocial = std::chrono::steady_clock::now();
    RunSocialUpdate(dtSeconds);   // Groups, allegiance, night shelters, sharing, betrayal
    UpdatePower(dtSeconds);       // Generators, power flow, lit homes (SimulationEngine_Power.cpp)
    auto tFocus = std::chrono::steady_clock::now();
    if (SimProfile::On()) SimProfile::Get().Ms[SimProfile::T_SOCIAL] += std::chrono::duration<double, std::milli>(tFocus - tSocial).count();

    m_bCombatInFocus = DetectCombatInFocus();
    auto tEnd = std::chrono::steady_clock::now();
    m_Phase.Post += std::chrono::duration<double, std::milli>(tSocial - tPost).count() + std::chrono::duration<double, std::milli>(tEnd - tFocus).count();
    m_Phase.Social += std::chrono::duration<double, std::milli>(tFocus - tSocial).count();
}

void SimulationEngine::RunPhases(double dtSeconds, const std::vector<int>* humans, const std::vector<int>* zombies,
                                 const std::vector<int>* visH, const std::vector<int>* visZ) {
    const unsigned int numSlices = m_pWorkers->Size();
    // Splits [0, count) of the current list into slices and runs them on the persistent pool.
    // Splits the list across only as many threads as it needs: the adaptive ticks update a few dozen
    // entities at a time, and waking the whole pool for those would cost more than the work.
    // Dynamic scheduling: workers take chunks of `chunk` entities from a shared counter until none are left.
    // Fixed contiguous slices left most threads idle, because the costly entities (near zombies, or zombies
    // themselves with their sight checks) are bunched together in the lists. Only as many workers are woken
    // as there are chunks, so the small adaptive ticks don't pay to wake the whole pool.
    auto runSlices = [&](int count, void (SimulationEngine::* update)(int, int, double, int), int chunk) {
        if (count <= 0) return;
        const int chunks = (count + chunk - 1) / chunk;
        const unsigned workers = (std::min)(numSlices, (unsigned)chunks);
        if (workers <= 1) { (this->*update)(0, count, dtSeconds, 0); return; }
        std::atomic<int> next{ 0 };
        m_pWorkers->Run(workers, [&](unsigned w) {
            for (int c; (c = next.fetch_add(1, std::memory_order_relaxed)) < chunks;) {
                const int start = c * chunk, end = (std::min)(count, start + chunk);
                (this->*update)(start, end, dtSeconds, (int)w);
            }
        });
    };

    // Spatial grids give each phase cheap "who is near me" queries; each is rebuilt right before the
    // phase that reads it, from positions that don't change during that phase.
    using clock = std::chrono::steady_clock;
    auto ms = [](clock::time_point a, clock::time_point b) { return std::chrono::duration<double, std::milli>(b - a).count(); };
    const auto t0 = clock::now();
    if (SimProfile::On()) {
        SimProfile::Get().Ticks++;
        SimProfile::Get().TickEntities += (humans ? humans->size() : Humans.size()) + (zombies ? zombies->size() : Zombies.size());
    }
    { SimProfile::Scope sp(SimProfile::T_PREV);
    // Start-of-tick positions for the swept bite test (entities not updated this tick stay put).
    ParallelFor(visH ? (int)visH->size() : (int)Humans.size(), [&](int b, int e, unsigned) {
        for (int k = b; k < e; ++k) { Human& h = Humans[visH ? (*visH)[k] : k]; h.PrevX = h.X; h.PrevY = h.Y; }
    });
    ParallelFor(visZ ? (int)visZ->size() : (int)Zombies.size(), [&](int b, int e, unsigned) {
        for (int k = b; k < e; ++k) { Zombie& z = Zombies[visZ ? (*visZ)[k] : k]; z.PrevX = z.X; z.PrevY = z.Y; }
    });
    }
    { SimProfile::Scope sp(SimProfile::T_GRID_Z); RebuildZombieGrid(visZ); }
    { SimProfile::Scope sp(SimProfile::T_GRID_H); SyncHumanGrids(nullptr); SyncZombieGrids(nullptr); }
    RebuildItemIndex();   // Piles on the ground, for people looking for them (read by the human phase)        // Start-of-phase positions, paired with the briefs below
    const auto t1 = clock::now();
    m_pHumanList = humans;
    { SimProfile::Scope sp(SimProfile::T_HUMANS); runSlices(humans ? (int)humans->size() : (int)Humans.size(), &SimulationEngine::UpdateHumanSlice, HUMAN_UPDATE_CHUNK); }
    const auto t2 = clock::now();

    { SimProfile::Scope sp(SimProfile::T_GRID_H); SyncHumanGrids(humans, humans == nullptr); }   // Those who just moved
    { SimProfile::Scope sp(SimProfile::T_ZGRID_FINE); if (m_Params.UseCrowdDynamics) RebuildZombieFineGrid(visZ); }   // For wandering zombies spreading out
    const auto t3 = clock::now();
    m_pZombieList = zombies;
    if (m_SoundSlices.size() != numSlices) m_SoundSlices.resize(numSlices);
    { SimProfile::Scope sp(SimProfile::T_ZOMBIES); runSlices(zombies ? (int)zombies->size() : (int)Zombies.size(), &SimulationEngine::UpdateZombieSlice, ZOMBIE_UPDATE_CHUNK); }
    m_pHumanList = nullptr; m_pZombieList = nullptr;
    const auto t4 = clock::now();

    { SimProfile::Scope sp(SimProfile::T_SEPARATION);
      SyncZombieGrids(zombies, zombies == nullptr);   // Zombies that just moved
      SeparateBodies(humans, zombies, dtSeconds); }      // Bodies don't overlap outdoors
    { SimProfile::Scope sp(SimProfile::T_SOUND); DeliverSounds(); }   // Moans and noises of this tick (heard at the next)
    { SimProfile::Scope sp(SimProfile::T_GRID_Z); RebuildZombieGrid(visZ); }
    { SimProfile::Scope sp(SimProfile::T_COMBAT); ResolveCombat(dtSeconds, humans); }
    CollectGroundItems();   // People within reach of a pile take what they want
    // Briefs of those who changed this tick (moved, bitten, entered combat), for the next tick's readers.
    { SimProfile::Scope sp(SimProfile::T_BRIEFS); BuildHumanBriefs(humans); }
    const auto t5 = clock::now();
    m_Phase.Grids += ms(t0, t1) + ms(t2, t3);
    m_Phase.Humans += ms(t1, t2);
    m_Phase.Zombies += ms(t3, t4);
    m_Phase.Combat += ms(t4, t5);
}

// Adaptive per-entity time steps. The worst case is a human and a zombie running straight at each other
// at top speed (closing speed V), so an entity whose nearest opposite is d metres away cannot get within
// range R of it for (d - R) / V seconds. Each entity is stepped at the longest level that respects that:
//   - far:   can't reach detection range during the whole step -> one step of dt;
//   - then, in sync intervals of <= SYNC_INTERVAL_SECONDS, the rest are re-levelled from exact distances:
//     coarse (no detection possible this interval) one step; aware (detection possible) AWARE_STEP_SECONDS;
//     fine (contact possible) FINE_STEP_SECONDS.
// Neighbour queries in a tick see the entities on that tick's levels; anyone left out is provably out of
// detection range of the other kind (same-kind neighbours on other levels can be missed).
void SimulationEngine::RunAdaptive(double dt) {
    const SimConfig& c = m_Params.Config;
    const double vHumanTop = c.HumanSpeedMPS * (std::max)(1.0, RunFactor());   // Escape running is the fastest a person goes
    const double V = (vHumanTop + c.ZombieSpeedMPS) * ADAPTIVE_SPEED_MARGIN;
    double Rdet = (std::max)(c.ZombieDetect_Open, (std::max)(c.HumanDetect_Open_Day, c.HumanDetect_Open_Night));
    // In the dark nobody sees further than the light allows, so far fewer entities need the short aware step.
    if (m_Params.UseLight) Rdet = (std::min)(Rdet, MaxLightRange());
    const double Rcon = (std::max)(c.GunKillRange, 1.0) + 1.0;
    // Contact range per person: gun range for the armed, arm's reach otherwise (UseArmedContactRange). Unarmed
    // people only interact with a zombie at bite range, and the bite test is swept over each tick's movement.
    const double Rmelee = c.MeleeRange + 1.0;
    const bool byArms = m_Params.UseArmedContactRange;
    const double Rbow = (std::min)(Rcon, BOW_RANGE_METERS + 1.0);
    auto contactOf = [&](const Human& h) {
        if (!byArms || (h.NumGuns > 0 && h.AmmoCount > 0)) return Rcon;
        if (m_Params.UseWeaponTactics && h.Bows > 0 && h.Arrows > 0) return Rbow;   // Silent, shorter range
        return Rmelee;
    };
    const double R = m_Params.RadiusMeters;
    const double inf = std::numeric_limits<double>::infinity();

    // 1. Whole-step near/far test from distance fields (linear cost, conservative).
    auto spFields = std::make_unique<SimProfile::Scope>(SimProfile::T_FIELDS);
    m_FieldZ.Reset(-R, -R, R, R, ADAPTIVE_FIELD_CELL_METERS);
    m_FieldH.Reset(-R, -R, R, R, ADAPTIVE_FIELD_CELL_METERS);
    for (const Zombie& z : Zombies) if (z.IsActive) m_FieldZ.Seed(z.X, z.Y);
    for (const Human& h : Humans) if (h.IsActive) m_FieldH.Seed(h.X, h.Y);
    m_FieldZ.Propagate();
    m_FieldH.Propagate();
    std::vector<char> hNear(Humans.size(), 0), zNear(Zombies.size(), 0);
    ParallelFor((int)Humans.size(), [&](int b, int e, unsigned) {
        for (int i = b; i < e; ++i) {
            const Human& h = Humans[i];
            if (h.IsActive) hNear[i] = (m_FieldZ.LowerBound(h.X, h.Y) - V * dt <= Rdet) ? 1 : 2;
        }
    });
    ParallelFor((int)Zombies.size(), [&](int b, int e, unsigned) {
        for (int i = b; i < e; ++i) {
            const Zombie& z = Zombies[i];
            if (z.IsActive) zNear[i] = (m_FieldH.LowerBound(z.X, z.Y) - V * dt <= Rdet) ? 1 : 2;
        }
    });

    // Other thresholds a person's step must sample (UseThresholdSteps): a pile they could notice, someone hiding
    // they could pass (or, hiding, be passed by), family they are looking for or travelling home with.
    // thresholdStep(i, horizon): the longest tick that samples them over the next `horizon` seconds (inf: none in reach).
    const bool thresholds = m_Params.UseThresholdSteps;
    const bool itemsOn = thresholds && m_Params.UseGroundItems && m_ActiveItems > 0;
    bool hidersOn = false;
    if (itemsOn) {
        m_FieldItems.Reset(-R, -R, R, R, ITEM_FIELD_CELL_METERS);
        for (const SimResource& r : m_Resources) if (r.IsActive) m_FieldItems.Seed(r.X, r.Y);
        m_FieldItems.Propagate();
    }
    if (thresholds && m_Params.UseHidingPasserby) {
        m_FieldHide.Reset(-R, -R, R, R, ITEM_FIELD_CELL_METERS);
        for (const Human& h : Humans) if (h.IsActive && h.Evasion == EVADE_HIDING) { m_FieldHide.Seed(h.X, h.Y); hidersOn = true; }
        if (hidersOn) m_FieldHide.Propagate();
    }
    const double vRun = vHumanTop * ADAPTIVE_SPEED_MARGIN;
    const double vWalk = c.HumanSpeedMPS * GOAL_WALK_FRACTION * TRAVEL_CATCH_UP * ADAPTIVE_SPEED_MARGIN;   // Calm, catching up
    const double notice = IsNight() ? ITEM_NOTICE_METERS_NIGHT : ITEM_NOTICE_METERS_DAY;
    auto thresholdStep = [&](int i, double horizon) {
        double step = inf;
        if (!thresholds) return step;
        const Human& h = Humans[i];
        if (!h.IsActive) return step;
        const double v = h.IsPanicked ? vRun : vWalk;
        // A pile doesn't move: only the walker closes on it. (Noticing is for calm people outdoors, teenagers up.)
        if (itemsOn && h.Age >= CHILD_AGE && m_FieldItems.LowerBound(h.X, h.Y) - v * horizon <= notice)
            step = (std::min)(step, THRESHOLD_SAMPLE_FACTOR * notice / v);
        // Someone hiding comes out when a person moves past within HIDE_PASSERBY_METERS: the passer-by may run.
        if (hidersOn) {
            const double d = h.Evasion == EVADE_HIDING ? 0.0 : m_FieldHide.LowerBound(h.X, h.Y);
            if (d - vRun * horizon <= HIDE_PASSERBY_METERS) step = (std::min)(step, THRESHOLD_SAMPLE_FACTOR * HIDE_PASSERBY_METERS / vRun);
        }
        // Family: looking for someone (found within REUNITE_METERS), or heading home together (TRAVEL_COMPANION_METERS).
        // Both may be moving, towards each other.
        if (h.Goal == GOAL_FIND_FAMILY && h.GoalHumanID >= 0 && h.GoalHumanID < (int)Humans.size() && Humans[h.GoalHumanID].IsActive) {
            const Human& o = Humans[h.GoalHumanID];
            const double vo = o.IsPanicked ? vRun : vWalk;
            if (FastHypot(o.X - h.X, o.Y - h.Y) - (v + vo) * horizon <= REUNITE_METERS) step = (std::min)(step, THRESHOLD_SAMPLE_FACTOR * REUNITE_METERS / (v + vo));
        }
        if (m_Params.UseKinAlignment && (h.Goal == GOAL_GO_HOME || h.Goal == GOAL_GO_SHELTER) && h.FamilyID >= 0 && h.FamilyID < (int)m_Families.size()) {
            for (int j : m_Families[h.FamilyID].Members) {
                if (j == i || j < 0 || j >= (int)Humans.size() || !Humans[j].IsActive) continue;
                const Human& o = Humans[j];
                const double vo = o.IsPanicked ? vRun : vWalk;
                const double d = FastHypot(o.X - h.X, o.Y - h.Y);
                // Only the crossing matters: already together (well inside) or far apart, a longer tick is fine.
                if (std::fabs(d - TRAVEL_COMPANION_METERS) <= (v + vo) * horizon) {
                    step = (std::min)(step, THRESHOLD_SAMPLE_FACTOR * TRAVEL_COMPANION_METERS / (v + vo));
                    break;
                }
            }
        }
        return step;
    };
    // Whole step: anyone who needs a shorter tick for one of them joins the near set (with the person they look for).
    if (thresholds) {
        std::vector<char> extra(Humans.size(), 0);
        ParallelFor((int)Humans.size(), [&](int b, int e, unsigned) {
            for (int i = b; i < e; ++i) if (hNear[i] == 2 && thresholdStep(i, dt) < dt) extra[i] = 1;
        });
        for (int i = 0; i < (int)Humans.size(); ++i) {
            if (!extra[i]) continue;
            hNear[i] = 1;
            const Human& h = Humans[i];
            if (h.Goal == GOAL_FIND_FAMILY && h.GoalHumanID >= 0 && h.GoalHumanID < (int)hNear.size() && hNear[h.GoalHumanID] == 2) hNear[h.GoalHumanID] = 1;
        }
    }

    std::vector<int> farH, nearH, farZ, nearZ;
    for (int i = 0; i < (int)hNear.size(); ++i) if (hNear[i]) (hNear[i] == 1 ? nearH : farH).push_back(i);
    for (int i = 0; i < (int)zNear.size(); ++i) if (zNear[i]) (zNear[i] == 1 ? nearZ : farZ).push_back(i);

    // Runs one tick; zombies created during it (bitten humans) join the given lists.
    auto tick = [&](double tdt, const std::vector<int>& uH, const std::vector<int>& uZ, const std::vector<int>& vH, const std::vector<int>& vZ,
                    std::initializer_list<std::vector<int>*> newZombieLists) {
        if (uH.empty() && uZ.empty()) return;
        const size_t before = Zombies.size();
        RunPhases(tdt, &uH, &uZ, &vH, &vZ);
        for (size_t z = before; z < Zombies.size(); ++z)
            for (std::vector<int>* l : newZombieLists) l->push_back((int)z);
    };
    spFields.reset();
    tick(dt, farH, farZ, farH, farZ, { &nearZ });

    // 2. Sync intervals for the near set.
    long peakAware = 0, peakFine = 0, peakThreshold = 0;
    std::vector<double> tStep;
    const int intervals = (std::max)(1, (int)std::ceil(dt / SYNC_INTERVAL_SECONDS - 1e-9));
    const double S = dt / intervals;
    const int awareTicks = (std::max)(1, (int)std::ceil(S / AWARE_STEP_SECONDS - 1e-9));
    const double awareDt = S / awareTicks;
    const int fineTicks = (std::max)(1, (int)std::ceil(awareDt / FINE_STEP_SECONDS - 1e-9));   // Per aware tick
    const double fineDt = awareDt / fineTicks;
    std::vector<double> dH, dZ, dZExposed;
    std::vector<char> sheltered;
    std::vector<int> coarseH, awareH, fineH, coarseZ, awareZ, fineZ, visH, visZ, visFineH, visFineZ;
    for (int m = 0; m < intervals && (!nearH.empty() || !nearZ.empty()); ++m) {
        nearH.erase(std::remove_if(nearH.begin(), nearH.end(), [&](int i) { return !Humans[i].IsActive; }), nearH.end());
        nearZ.erase(std::remove_if(nearZ.begin(), nearZ.end(), [&](int i) { return !Zombies[i].IsActive; }), nearZ.end());

        auto spClassify = std::make_unique<SimProfile::Scope>(SimProfile::T_CLASSIFY);
        // Exact distance to the nearest opposite within this interval's reach.
        const double reach = Rdet + V * S;
        SyncHumanGrids(nullptr);
        SyncZombieGrids(nullptr);
        dH.assign(nearH.size(), inf);
        dZ.assign(nearZ.size(), inf);
        dZExposed.assign(nearZ.size(), inf);
        // People staying inside a standing building can't be bitten (walls) and shoot at a fixed rate, so they
        // never need the fine level; zombies need it only near someone exposed. Buildings only fall at the end
        // of a step, so this holds for the interval unless someone walks out. Buildings only fall at the
        // end of a step, so this holds for the whole interval unless someone walks out.
        sheltered.assign(Humans.size(), 0);
        ParallelFor((int)nearH.size(), [&](int b, int e, unsigned) {
            for (int k = b; k < e; ++k) {
                const Human& h = Humans[nearH[k]];
                sheltered[nearH[k]] = (h.State == STATE_HOME_STAY && IsInside(h) &&   // Staying in, not passing through,
                    !(h.InsideBuilding < (int)m_IndoorZombieAt.size() && m_IndoorZombieAt[h.InsideBuilding])) ? 1 : 0;   // and no zombie inside
                double best = inf;
                m_ZombieOcc.ForEachNearest(h.X, h.Y, reach, [&](int zi, double d) {
                    if (Zombies[zi].IsActive) best = (std::min)(best, d);
                    return (std::min)(reach, best);
                }, SimProfile::Q_ADAPT_H);
                dH[k] = best;
            }
        });
        ParallelFor((int)nearZ.size(), [&](int b, int e, unsigned) {
            for (int k = b; k < e; ++k) {
                const Zombie& z = Zombies[nearZ[k]];
                double best = inf, bestExposed = inf;
                // Nearest first. The exposed measure is never below the plain distance, so once a ring lies beyond
                // the best exposed value nothing further can improve either; past `reach` the answer is "far" anyway.
                m_HumanNearGrid.ForEachNearest(z.X, z.Y, reach, [&](int hi, double d) {
                    if (Humans[hi].IsActive) {
                        best = (std::min)(best, d);
                        // Measured against the person's own contact range (see contactOf), relative to Rcon.
                        if (!sheltered[hi]) bestExposed = (std::min)(bestExposed, d - contactOf(Humans[hi]) + Rcon);
                    }
                    return (std::min)(reach, bestExposed);
                }, SimProfile::Q_ADAPT_Z);
                dZ[k] = best;
                dZExposed[k] = bestExposed;
            }
        });
        coarseH.clear(); awareH.clear(); fineH.clear(); coarseZ.clear(); awareZ.clear(); fineZ.clear();
        tStep.assign(nearH.size(), inf);
        if (thresholds) ParallelFor((int)nearH.size(), [&](int b, int e, unsigned) { for (int k = b; k < e; ++k) tStep[k] = thresholdStep(nearH[k], S); });
        long onThreshold = 0;
        // d - V*S: the nearest the two could get during the interval.
        for (size_t k = 0; k < nearH.size(); ++k) {
            const double closest = dH[k] - V * S;
            const int i = nearH[k];
            // Sheltered people can't be bitten and shoot at a fixed rate, so they don't need the fine level. They
            // still need the aware level: they bolt from zombies at the walls (on the coarse 10 s level that
            // carried them 40 m into the besiegers and roughly 30x'd the outbreak).
            int level = (closest <= contactOf(Humans[i]) && !sheltered[i]) ? 2 : closest <= Rdet ? 1 : 0;
            // Other thresholds: the longest level whose tick samples them.
            const int need = tStep[k] >= S ? 0 : tStep[k] >= awareDt ? 1 : 2;
            if (need > level) { level = need; ++onThreshold; }
            (level == 2 ? fineH : level == 1 ? awareH : coarseH).push_back(i);
        }
        peakThreshold = (std::max)(peakThreshold, onThreshold);
        for (size_t k = 0; k < nearZ.size(); ++k) {
            const int i = nearZ[k];
            (dZExposed[k] - V * S <= Rcon ? fineZ : dZ[k] - V * S <= Rdet ? awareZ : coarseZ).push_back(i);
        }
        peakAware = (std::max)(peakAware, (long)(awareH.size() + awareZ.size()));
        peakFine = (std::max)(peakFine, (long)(fineH.size() + fineZ.size()));

        spClassify.reset();
        tick(S, coarseH, coarseZ, nearH, nearZ, { &nearZ });
        visH = fineH; visH.insert(visH.end(), awareH.begin(), awareH.end());
        visZ = fineZ; visZ.insert(visZ.end(), awareZ.begin(), awareZ.end());
        // Fine ticks only need the aware entities that could see a fine one of the other kind; the rest
        // (usually most of them, spread over the map) would just make every fine tick re-read them.
        visFineH = fineH; visFineZ = fineZ;
        if (!fineH.empty() || !fineZ.empty()) {
            const double seeReach = Rdet + V * S;
            m_TmpGridH.Reset(seeReach); for (int i : fineH) m_TmpGridH.Insert(i, Humans[i].X, Humans[i].Y); m_TmpGridH.Finalize();
            m_TmpGridZ.Reset(seeReach); for (int i : fineZ) m_TmpGridZ.Insert(i, Zombies[i].X, Zombies[i].Y); m_TmpGridZ.Finalize();
            for (int i : awareH) {
                bool seen = false;
                m_TmpGridZ.ForEachNear(Humans[i].X, Humans[i].Y, seeReach, [&](int zi) { if (!seen && FastHypot(Zombies[zi].X - Humans[i].X, Zombies[zi].Y - Humans[i].Y) <= seeReach) seen = true; }, SimProfile::Q_FINE_VIS_H);
                if (seen) visFineH.push_back(i);
            }
            for (int i : awareZ) {
                bool seen = false;
                m_TmpGridH.ForEachNear(Zombies[i].X, Zombies[i].Y, seeReach, [&](int hi) { if (!seen && FastHypot(Humans[hi].X - Zombies[i].X, Humans[hi].Y - Zombies[i].Y) <= seeReach) seen = true; }, SimProfile::Q_FINE_VIS_Z);
                if (seen) visFineZ.push_back(i);
            }
        }
        for (int a = 0; a < awareTicks; ++a) {
            for (int f = 0; f < fineTicks; ++f) tick(fineDt, fineH, fineZ, visFineH, visFineZ, { &fineZ, &visFineZ, &visZ, &nearZ });
            tick(awareDt, awareH, awareZ, visH, visZ, { &fineZ, &visFineZ, &visZ, &nearZ });
        }
    }
    m_Stats.HotEntities = peakAware;
    m_Stats.FineEntities = peakFine;
    m_Stats.ThresholdHumans = peakThreshold;
}

// Keeps a position inside the square world [-Radius, Radius]. When a direction is supplied,
// the component pointing out of the world is reflected so the entity turns back.
void SimulationEngine::InitializeWeather() {
    SimClimateNormals normals;
    const bool packClimate = m_Params.UsePackClimate && m_Params.Source && m_Params.Source->GetClimateNormals(normals);
    m_Weather.SetStationNormals(packClimate ? &normals : nullptr);
    m_Weather.Initialize(m_Params.CenterLat, m_Params.CenterLon, m_Params.StartYear, m_Params.StartMonth, m_Params.StartDay,
                         (unsigned)rng());
    // Catch up to the current sim time (e.g. after loading a saved world).
    m_Weather.Advance(m_Params.TotalSimDays, m_Params.CurrentTimeOfDay, 0.0);
}

void SimulationEngine::ClampToWorld(double& x, double& y, double* pDirX, double* pDirY) const {
    const double r = m_Params.RadiusMeters;
    if (x < -r) { x = -r; if (pDirX && *pDirX < 0) *pDirX = -*pDirX; }
    else if (x > r) { x = r; if (pDirX && *pDirX > 0) *pDirX = -*pDirX; }
    if (y < -r) { y = -r; if (pDirY && *pDirY < 0) *pDirY = -*pDirY; }
    else if (y > r) { y = r; if (pDirY && *pDirY > 0) *pDirY = -*pDirY; }
}

void SimulationEngine::ReportProgress(int percent, const std::string& msg) {
    if (m_Callback) m_Callback(percent, msg);
}

SimFeatureSource& SimulationEngine::GetFeatureSource() {
    if (!m_Params.Source)
        m_Params.Source = std::make_shared<SimCsvFeatureSource>(m_Params.FileRoads, m_Params.FileEnv, m_Params.FileBuildings);
    return *m_Params.Source;
}
