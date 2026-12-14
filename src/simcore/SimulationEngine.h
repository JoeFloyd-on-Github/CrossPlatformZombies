#pragma once
#include <unordered_set>
#include <vector>
#include <unordered_map>
#include <string>
#include <thread>
#include <mutex>
#include <atomic>
#include <random>
#include <map>
#include <array>
#include <chrono>
#include <deque>
#include <memory>
#include <functional>
#include "SimTypes.h"
#include "SimArchive.h"
#include "SimWorkerPool.h"
#include "SimSpatialGrid.h"
#include "SimOccupancyGrid.h"
#include "SimLinearQuadtree.h"
#include "SimRoadGraph.h"
#include "SimDistanceField.h"

class SimulationEngine
{
public:
    SimulationEngine();
    ~SimulationEngine();

    int GetSimTileIdx(double x, double y);
    void UpdateEntityTile(Human& h);
    void UpdateEntityTile(Zombie& z);
    void UpdateEntityTile(SimResource& r);  // Resources may be picked up and moved by humans.  When humans die or turn into Zombies they drop any resources at their current location
    void UpdateEntityTiles(SimRoad& r);  // Roads can span multiple tiles
    void UpdateEntityTiles(SimBuilding& r);  // Buildings can span multiple tiles

    void InitializeWorld(const SimParams& params, ProgressCallback onProgress);
    void InitializeGrid(const SimParams& params);
    void InitializeBuildings(const SimParams& params);
    void Step(double dtSeconds);  // Advance the simulation by dtSeconds of sim time (normally SIM_SECONDS_PER_STEP)
    void Serialize(SimArchive& ar);

    void SetPaused(bool bPaused);
    bool IsPaused() const { return m_bPaused; }

    // --- RUNTIME CONTROLS (safe to call from the UI thread) ---
    // Runs one step if the simulation is running or a single step was requested; returns false otherwise.
    // Chooses the step size (user setting, or the combat slow-motion step) and publishes a new snapshot.
    bool TryRunStep();
    void RequestSingleStep() { m_PendingSingleSteps++; }
    void SetStepSeconds(double s) { m_StepSeconds = s; }
    double GetStepSeconds() const { return m_StepSeconds; }
    // Speed: simulated seconds per real second (0 = unlimited). The step size doesn't change it.
    void SetSpeedMultiplier(double x) { m_SpeedMultiplier = x; }
    double GetSpeedMultiplier() const { return m_SpeedMultiplier; }
    // Real seconds the sim loop should wait between the start of the last step and the next (0 = don't wait).
    double GetPacingSeconds() const { return m_PacingSeconds; }
    void SetAutoCombatSlowMo(bool b) { m_bAutoCombatSlowMo = b; }
    bool GetAutoCombatSlowMo() const { return m_bAutoCombatSlowMo; }
    bool IsCombatSlowMoActive() const { return m_bSlowMoActive; }
    // World rectangle currently visible in the map view; combat inside it triggers slow-motion.
    void SetFocusRect(double minX, double minY, double maxX, double maxY);

    // Latest render snapshot (never blocks on a running step). May be null before the first world load.
    std::shared_ptr<const RenderSnapshot> GetSnapshot() const;
    // Rebuilds the snapshot from current state; call after changing the world outside of a step.
    void PublishSnapshot();

    // Latest attack log tail / combat history (never blocks). Refreshed by PublishSnapshot when they change.
    std::shared_ptr<const CombatDataSnapshot> GetCombatData() const;
    bool IsWorldReady() const { return m_bIsReady; }
    std::recursive_mutex& GetMutex() { return m_Mutex; }

    // Engine lock for everything except the simulation loop. The mutex isn't fair: a step loop that
    // runs back-to-back (e.g. a Debug build that can't keep up with its pacing) re-acquires it
    // immediately and could starve the UI thread forever. A PriorityLock registers as a waiter first,
    // and TryRunStep() won't start another step while anyone is waiting, so a caller waits at most one step.
    class PriorityLock {
    public:
        explicit PriorityLock(SimulationEngine& engine) : m_Engine(engine) {
            ++m_Engine.m_LockWaiters;
            m_Engine.m_Mutex.lock();
            --m_Engine.m_LockWaiters;
        }
        ~PriorityLock() { m_Engine.m_Mutex.unlock(); }
        PriorityLock(const PriorityLock&) = delete;
        PriorityLock& operator=(const PriorityLock&) = delete;
    private:
        SimulationEngine& m_Engine;
    };

    SimStats GetGlobalStats();
    std::vector<AttackEvent> GetRecentAttacks();
    std::vector<CombatEncounter> GetCombatHistory();
    std::string GetDescriptionAt(double x, double y, double radius = 5.0);

    // NEW: Unified Selection
    std::vector<SelectedEntity> GetSelectionInRect(double minX, double minY, double maxX, double maxY);
    // Editable attributes of a selected person / zombie / building, and writing one back (SimulationEngine_Edit.cpp).
    std::vector<EditField> GetEditFields(int selType, int id);
    // Selection panel: where a person is heading, metres left along their route (-1: no route there), and both as text.
    bool DescribeDestination(const Human& h, std::string& what, double& x, double& y) const;
    double RemainingDistance(const Human& h, double x, double y) const;
    static std::string DistanceText(double route, double straight);
    bool SetEditField(int selType, int id, const std::string& key, double value);

    // RESTORED: Legacy method for MainFrm (Stats Pane)
    // maxResults caps the combined number of entities copied out (copying a Human is expensive: it owns a History deque).
    void GetEntitiesInRect(double minX, double minY, double maxX, double maxY, std::vector<Human>& outHumans, std::vector<Zombie>& outZombies, size_t maxResults = SIZE_MAX);

    const SimParams& GetParams() const { return m_Params; }
    // Global tuning from the UI: replaces the config between steps (takes the engine lock). Not saved with the world.
    void SetConfig(const SimConfig& c);
    // Escape running speed relative to the base speed (SimConfig::HumanRunSpeedMPS / HumanSpeedMPS).
    double RunFactor() const { return m_Params.Config.HumanSpeedMPS > 0 ? m_Params.Config.HumanRunSpeedMPS / m_Params.Config.HumanSpeedMPS : 1.0; }
    // Feature source for GIS data: m_Params.Source, or the CSV files named in the params.
    SimFeatureSource& GetFeatureSource();
    // Set before Serialize() to load a save against a region pack (sources aren't saved).
    void SetFeatureSource(std::shared_ptr<SimFeatureSource> source) { m_Params.Source = std::move(source); }
    bool HasElevation() const { return m_HasElevation; }
    const std::vector<SimCensusBlock>& GetCensusBlocks() const { return m_CensusBlocks; }
    const std::vector<SimPoi>& GetPois() const { return m_Pois; }
    // Households' homes (fixed once the population exists; safe to read from the UI after loading).
    const std::vector<SimHome>& GetHomes() const { return m_Homes; }
    const std::vector<SimGroup>& GetGroups() const { return m_Groups; }
    int StandingBuildingAt(double x, double y) const { return IntactBuildingAt(x, y); }   // -1 if none / destroyed
    // One line per data source in use, e.g. "Census: 30,512 of 31,020 housing units placed" (for the UI / zsim).
    const std::vector<std::string>& GetDataNotes() const { return m_DataNotes; }

    // World cache (SimulationEngine_Cache.cpp): the loader's output (grid, roads, buildings, land cover) for
    // a source + parameters, so later loads skip parsing and rasterising the GIS layers.
    std::string WorldCacheKey(SimFeatureSource& source) const;
    bool LoadWorldCache(const std::string& path, const std::string& key);
    bool SaveWorldCache(const std::string& path, const std::string& key) const;
    void InitializeWeather();       // (Re)starts the weather model for the current params (date, location)
    const std::vector<SimBuilding>& GetBuildings() const { return m_Buildings; }
    const std::vector<SimRoad>& GetRoads() const { return m_Roads; }
    const std::vector<GridNode>& GetGrid() const { return WorldGrid; }
    const std::vector<SimLandCover>& GetLandCover() const { return m_LandCover; }
    const std::vector<Human>& GetHumans() const { return Humans; }
    std::string DisplayName(const Human& h) const;    // First "Nick" Family (SimulationEngine_Names.cpp)
    std::string DisplayName(const Zombie& z) const;   // "Zombie: " + the person it was
    const std::vector<Zombie>& GetZombies() const { return Zombies; }
    const std::vector<SimResource>& GetResources() const { return m_Resources; }

    // --- INTERACTION ---
    void SpawnHumanAt(double x, double y);
    void SpawnZombieAt(double x, double y);
    // Removes the nearest active human (removeHuman = true) or zombie within radiusMeters of (x, y).
    void RemoveNearestEntity(double x, double y, double radiusMeters, bool removeHuman);
    // Drops a pile (ResourceType) at (x, y): kind is the GunType/BowType/MeleeType of a weapon, amount the rounds,
    // arrows or person-days (< 0: the default for the type). Safe to call from the UI thread.
    void PlaceResourceAt(double x, double y, int type, int kind = 0, double amount = -1.0);
    static std::string ItemName(int type, int kind);      // "Shotgun", "Ammunition", "Water"...
    static std::string ItemAmountText(int type, double amount);   // "50 rounds", "5.0 person-days"...
    // "TYPE[:KIND],X,Y[,AMOUNT]" (gun:shotgun,10,-5,30; water,0,0,20): TYPE gun|water|food|ammo|bow|arrows|melee,
    // KIND handgun|shotgun|rifle, homemade|hunting|crossbow, knife|hammer|bat|spear|crowbar|machete|axe; AMOUNT -1 if
    // left out (the default). For zsim's and the app's --drop.
    static bool ParseDrop(const std::string& text, int& type, int& kind, double& x, double& y, double& amount);

    // --- PLAYER COMMANDS (SimulationEngine_Command.cpp): groups, homes. All take the engine lock (PriorityLock). ---
    // Active people whose position lies inside the polygon (world metres), at most maxCount.
    std::vector<int> HumansInPolygon(const std::vector<SimPoint>& poly, size_t maxCount = 5000);
    // A new group of these people (at least two), named `name` (empty: made up). Returns its ID, or -1.
    int CreateGroup(const std::vector<int>& humans, const std::string& name);
    int AddToGroup(int groupID, const std::vector<int>& humans);         // Returns how many joined
    int RemoveFromGroup(int groupID, const std::vector<int>& humans);    // groupID < 0: from every group
    bool DisbandGroup(int groupID);
    bool RenameGroup(int groupID, const std::string& name);
    bool SetGroupLeader(int groupID, int human);   // human < 0: let the group choose again
    // A new home in building `building` for these people (one household); they go there to shelter. Returns how many moved.
    int SetHomes(const std::vector<int>& humans, int building);
    // Every member's night shelter and home base becomes this building (the group moves in together).
    bool SetGroupShelter(int groupID, int building);
    std::string GroupName(const SimGroup& g) const;   // Its name, or "Group 12 (Sager Avenue)"
    SelectedEntity DescribeGroup(int groupID);         // For the selection panel (Type SEL_GROUP); ID -1 if gone
    int BuildingAtPoint(double x, double y) const;     // Building whose outline holds (x, y), destroyed or not, or -1

    // --- BARRIERS (SimulationEngine_Barriers.cpp) ---
    // A barrier along `points` (closed: back to the first). Returns its ID, or -1 (fewer than 2 points).
    int AddBarrier(const std::vector<SimPoint>& points, int type, bool closed);
    bool RemoveBarrier(int id);
    bool RepairBarrier(int id);
    int BarrierNear(double x, double y, double radius) const;   // Index into the barrier list, or -1
    const std::vector<SimBarrier>& GetBarriers() const { return m_Barriers; }
    static const char* BarrierTypeName(int type);

    // --- POWER (SimulationEngine_Power.cpp) ---
    // Fixed after loading (rebuilt by LoadPower); safe to read from the UI and the render thread.
    std::shared_ptr<const PowerLayout> GetPowerLayout() const { return m_PowerLayout; }
    // Places a generator; returns its ID (index), or -1.
    int AddGenerator(double x, double y, int size);
    bool RemoveGenerator(int id);
    // Runs a cable from the generator to the street feeder or substation at (x, y) (within CABLE_CONNECT_METERS);
    // fails (false, why) when there is nothing to connect to there.
    bool ConnectGenerator(int id, double x, double y, std::string* why = nullptr);
    bool DisconnectGenerator(int id);   // Removes all its cables
    bool RefuelGenerator(int id);
    bool SetGeneratorRunning(int id, bool on);
    int GeneratorNear(double x, double y, double radius) const;
    int SubstationNear(double x, double y, double radius) const;
    const std::vector<SimGenerator>& GetGenerators() const { return m_Generators; }
    bool FeederPowered(int feeder) const { return feeder >= 0 && feeder < (int)m_FeederPowered.size() && m_FeederPowered[feeder]; }
    bool GridUp() const { return m_PowerUp; }
    static const char* GeneratorSizeName(int size);

private:
    void UpdateHumanSlice(int startIdx, int endIdx, double dtSeconds, int seedOffset);
    void UpdateZombieSlice(int startIdx, int endIdx, double dtSeconds, int seedOffset);
    void ClampToWorld(double& x, double& y, double* pDirX = nullptr, double* pDirY = nullptr) const;
    // Grids/briefs over a subset (index list) or everyone (nullptr).
    // Brings the persistent human grids up to date: `moved` lists humans that may have moved or died since
    // the last sync (nullptr: none, all = true: everyone). New humans are added; a full rebuild happens after
    // loading or spawning a population (m_HumanGridsDirty).
    void SyncHumanGrids(const std::vector<int>* moved, bool all = false);
    // Runs fn(begin, end, slice) over [0, count) split across the worker pool (serially if there is none).
    // Only for passes that write nothing shared, or only their own slots.
    void ParallelFor(int count, const std::function<void(int, int, unsigned)>& fn);
    void FortifyShelters(double elapsedSeconds);
    void RebuildZombieGrid(const std::vector<int>* subset = nullptr);
    void AddCombatEvent(CombatEventType type, double fromX, double fromY, double toX, double toY);
    bool DetectCombatInFocus();   // Also appends "threat" links for zombies near humans in the focus rect
    double ChooseStepSeconds();
    void UpdateTiming(double dtSeconds, std::chrono::steady_clock::time_point start, std::chrono::steady_clock::time_point end);
    // --- Society (SimulationEngine_Social.cpp): runs single-threaded every SOCIAL_UPDATE_SECONDS ---
    void RunSocialUpdate(double dtSeconds);
    void UpdatePlaces(double elapsedSeconds);
    void FormGroups();
    void UpdateAllegiances(double elapsedDays);
    void RebuildGroupMembers();
    void AssignNightShelters();
    void ShareResources();
    void ResolveBetrayals(double elapsedDays);
    void ComputeSocialStats();
    void ElectLeaders();
    void ChooseCaches();          // Each group's cache building (UseGroupCaches)
    // Late-stage worlds (SimulationEngine_LateStage.cpp)
    void GenerateLateStage();     // Survivors, groups, compounds, ruins and decayed zombies, LateStageDays after the outbreak
    void SettleLateStage();
    bool RubbleSpot(int bi, double& x, double& y) const;   // A point in a ruin's rubble near (x, y) (UseRuins)       // A day's unreported run before the start
    double LateSurvivorShare(double days) const;
    bool IsRubble(const GridNode& n) const { return m_Params.UseRuins && n.BuildingRefID >= 0 && m_Buildings[n.BuildingRefID].IsDestroyed; }
    int MaxGroupSize() const { return m_Params.LateStageDays > 0.0 ? LATE_MAX_GROUP_SIZE : MAX_GROUP_SIZE; }
    long m_LateCollapsed = 0;     // Zombies left out of a late-stage world as collapsed (decay reached 1)

    // Zombie decay rates (UseSlowDecay picks the slow set).
    double DecayPerDayAt20() const { return m_Params.UseSlowDecay ? SLOW_DECAY_PER_DAY_AT_20C : ZOMBIE_DECAY_PER_DAY_AT_20C; }
    double DecayTempFactor(double tempC) const {
        return tempC > 0.0 ? std::pow(ZOMBIE_DECAY_Q10, (tempC - 20.0) / 10.0) : (m_Params.UseSlowDecay ? SLOW_DECAY_FROZEN_FACTOR : ZOMBIE_DECAY_FROZEN_FACTOR);
    }
    double WearPerMeter() const { return m_Params.UseSlowDecay ? SLOW_WEAR_PER_METER : ZOMBIE_WEAR_PER_METER; }

    // Every death rises (UseDeadRise): the dead lie as corpses until they rise, unless someone deals with the body.
    struct Corpse {
        double X = 0, Y = 0;
        double RiseDay = 0;           // Sim day (TotalSimDays + time of day) when it rises
        double WorkSeconds = 0;       // Time someone has spent dealing with it
        int HumanID = -1;
        int Building = -1;            // Standing building it lies in (-1: outdoors)
        bool Active = true;
    };
    std::vector<Corpse> m_Corpses;
    double NowDay() const { return m_Params.TotalSimDays + m_Params.CurrentTimeOfDay / 24.0; }
    // A death. Bites turn at once (as before); any other death leaves a corpse that rises unless the brain was destroyed
    // (headChance) or someone deals with it. Drops what they carried.
    void KillHuman(Human& h, int cause, double headChance);
    void UpdateCorpses(double dtSeconds);
    // Zombie pressure, knowledge of other groups and standing (UseGroupStanding; SimulationEngine_Standing.cpp)
    struct HelpEvent { int Helped = -1, Helper = -1; };   // Helper put down a zombie that was after Helped
    std::vector<HelpEvent> m_HelpEvents;                 // Since the last social update (serial combat; not saved)
    long long m_StandingStamp = 0;                       // Social updates run (stamps contacts handled in one)
    int TopGroupOf(const Human& h) const;                // The group with their highest allegiance, or -1
    SimGroup::Contact& ContactOf(SimGroup& g, int other); // Found or added
    void NoteStanding(int fromGroup, int towardGroup, double delta, float x, float y);
    void UpdateGroupStanding(double elapsedSeconds);
    void ForgetGroupStanding();                          // Clear pressure and contacts (new world, older saves)
    double GroupPressure(const SimGroup& g) const { return g.Pressure + m_Stats.WorldPressure; }
    void ZombieFromHuman(const Human& h, double x, double y, int building);   // Spawns it, keeping their name
    std::vector<unsigned char> m_IndoorZombieAt;   // Per building: a zombie inside it now (people there aren't sheltered)
    void MarkIndoorZombies();
    int CacheOf(int self) const;  // The cache building of a person's strongest group (from their brief), or -1
    bool CommsUp() const;                            // Phones still working (first COMMS_FAIL_DAYS)
    void RebuildFamilies();
    bool JoinGroup(Human& h, int groupID, double allegiance);
    void LeaveGroup(Human& h, int slot);
    double TotalAllegiance(const Human& h) const;
    void LogSocialEvent(const Human& actor, const Human& victim, const std::string& text);

    // --- Population (SimulationEngine_Population.cpp) ---
    void BuildBuildingIndex();
    void GeneratePopulation();
    int PickHome(bool preferHouse);
    int NearestSchool(int level, double x, double y) const;
    int PickNearby(const std::vector<int>& candidates, double x, double y, double maxMeters);
    void AssignInitialGoals();

    // --- Human AI helpers ---
    void BuildHumanBriefs(const std::vector<int>* subset = nullptr); // Start-of-step copy read by the parallel human slices
    double HumanSpeedFactor(const Human& h) const;   // Age and injury
    bool IsVulnerable(const Human& h) const;
    int IntactBuildingAt(double x, double y) const;  // Building at a point if it still stands, else -1
    bool IsNight() const;
    int DayOfWeek() const;                           // 0 = Sunday, from the weather calendar
    void ResolveCombat(double dt, const std::vector<int>* humanSubset = nullptr);
    // Runs one (sub)step's movement and combat phases for the given humans/zombies (nullptr = everyone).
    // One update of the given humans/zombies (nullptr = all) over dt; grids and briefs are built from the
    // visible sets (nullptr = all), which must include the updated ones.
    void RunPhases(double dtSeconds, const std::vector<int>* humans, const std::vector<int>* zombies,
                   const std::vector<int>* visibleHumans, const std::vector<int>* visibleZombies);
    void RunAdaptive(double dtSeconds);   // Per-entity step levels for steps longer than FINE_STEP_SECONDS
    SimDistanceField m_FieldZ, m_FieldH;
    SimDistanceField m_FieldItems, m_FieldHide;   // Nearest pile on the ground / person hiding (UseThresholdSteps)  // Nearest zombie / nearest human, rebuilt per adaptive step
    SimSpatialGrid m_TmpGridH, m_TmpGridZ; // Fine-level entities, for choosing what fine ticks need to see
    void UpdateBuildings(double dt);

    // Helpers
    void BuildIntersectionCache();
    std::string FindNearestIntersection(double x, double y);
    void ConvertXYToLatLon(double x, double y, double& outLat, double& outLon);
    double GetDistance(double x1, double y1, double x2, double y2);
    void SpawnEntityOnRoad(double radius, double& outX, double& outY, double& outDirX, double& outDirY);
    void BuildSpawnRoadList();

    // Loot Drop
    void DropLoot(const Human& h);

    double GetTerrainSpeed(int gridIdx, bool isZombie);
    // Energy per metre relative to walking on a road (1.0); rises with vegetation, wet/soft ground and slope; water is the maximum.
    double GetTerrainEffort(int gridIdx) const;
    // Walks a calm human along the road raster for `distance` metres (heading for the nearest road first if off-road).
    // Returns the effort-weighted distance travelled (metres x terrain effort) for the energy model.
    double MoveAlongRoads(Human& h, double distance, std::mt19937& rng, const SimPoint* goal = nullptr);
    // Heads for (gx, gy): along roads (preferring branches that close the distance), straight across country
    // when close or when the road network isn't making progress. Returns effort-weighted metres.
    double MoveTowardGoal(Human& h, double gx, double gy, double distance, double dtSeconds, std::mt19937& rng);
    // Calm, goal-driven behaviour (wait, follow, find family, go home/shelter, stay home, scavenge).
    double PursueGoal(Human& h, int self, double fullSpeed, double dtSeconds, std::mt19937& rng);
    double GetDetectionRange(bool isZombie, int gridIdx);
    int GetGridIdx(double x, double y) const;
    std::pair<double, double> GetSmartRoadDir(double currX, double currY, double dx, double dy, const std::deque<SimPoint>& hist, std::mt19937& rng);
    bool RectOverlap(double r1MinX, double r1MinY, double r1MaxX, double r1MaxY, double r2MinX, double r2MinY, double r2MaxX, double r2MaxY);

    // Serialization
    void HelperSerializeString(SimArchive& ar, std::string& s);
    void HelperSerializeParams(SimArchive& ar, SimParams& p);
    void HelperSerializeHuman(SimArchive& ar, Human& h);
    void HelperSerializeZombie(SimArchive& ar, Zombie& z);
    void HelperSerializeGridNode(SimArchive& ar, GridNode& g);
    void HelperSerializePolygon(SimArchive& ar, SimPolygon& poly);
    void ReportProgress(int percent, const std::string& msg);

private:
    SimParams m_Params;
    bool m_bIsReady;
    std::atomic<bool> m_bPaused;

    std::vector<Human> Humans;
    std::vector<Zombie> Zombies;
    std::vector<GridNode> WorldGrid;
    std::vector<SimRoad> m_Roads;
    std::vector<SimBuilding> m_Buildings;
    std::vector<SimResource> m_Resources;
    std::vector<SimIntersection> m_Intersections;
    SimSpatialGrid m_IntersectionGrid;   // Index into m_Intersections (built with them)
    std::vector<SimLandCover> m_LandCover;   // Spline outlines of land-cover areas, for rendering
    SimRoadGraph m_RoadGraph;                // Walking network for route planning (read-only during steps)
    std::vector<SimFamily> m_Families;
    std::vector<SimGroup> m_Groups;
    std::vector<HumanBrief> m_Brief;         // Indexed like Humans
    bool BriefIsCurrent(int j) const { return j >= 0 && j < (int)m_Brief.size(); }   // Briefs are kept current for everyone
    std::vector<int> m_HomeBuildings, m_WorkBuildings, m_ShopBuildings, m_SchoolBuildings;
    double m_SocialTimer = 0.0;
    double m_StartHour = 12.0;               // Time of day the simulation started (for elapsed time)
    long long m_LastShelterDay = -1;
    std::atomic<long> m_AbandonsThisStep{ 0 };
    const std::vector<int>* m_pHumanList = nullptr;   // Index lists the update slices iterate (nullptr = all)
    const std::vector<int>* m_pZombieList = nullptr;
    std::vector<int> m_SpawnRoads;   // Indices of roads with at least one point inside the world
    // Persistent occupancy grids of all humans (SyncHumanGrids), at two resolutions: detection-range cells for
    // zombies looking for people, HUMAN_NEAR_CELL_METERS cells for short social queries. Not changed during a
    // phase, so update slices may read them. They hold everyone, not only a tick's visible set: the adaptive
    // levels guarantee anyone left out of a tick is beyond detection range of the other kind, so the exact
    // distance tests callers make give the same answers.
    SimOccupancyGrid m_HumanGrid, m_HumanNearGrid;
    // Bodies for the overlap check: humans outdoors and zombies, in SEPARATION_CELL_METERS cells (kept in step
    // with the grids above by SyncHumanGrids / SyncZombieGrids).
    SimOccupancyGrid m_SepHumans, m_SepZombies;
    bool m_HumanGridsDirty = true, m_ZombieSepDirty = true;
    std::vector<int> m_SyncList, m_SyncCells;
    std::vector<double> m_SyncPos;
    void SyncZombieGrids(const std::vector<int>* moved, bool all = false);
    SimLinearQuadtree m_ZombieOcc;   // Few entries, many nearest-first queries: a Morton-sorted quadtree   // All zombies, ZOMBIE_OCC_CELL_METERS cells: nearest-first searches by people
    SimSpatialGrid m_ZombieGrid;     // Active zombies, rebuilt before the human phase and before combat
    SimWeather m_Weather;            // Advanced at the start of each step; read-only during the parallel phases
    std::atomic<long> m_ZombiesDecayedThisStep{ 0 };

    SimStats m_Stats;
    std::mt19937 rng;
    ProgressCallback m_Callback;
    bool m_HasElevation = false;
    int m_GridSide = 0;            // WorldGrid is m_GridSide x m_GridSide (set by UpdateGridGeometry)
    double m_GridInvCell = 0.0;    // Cells per metre
    void UpdateGridGeometry();
    // Region-pack extras (SimulationEngine_Data.cpp)
    std::vector<SimCensusBlock> m_CensusBlocks;
    std::vector<SimPoi> m_Pois;
    std::vector<int> m_HomeSlots;            // Census mode: one entry per housing unit (building index), shuffled
    size_t m_NextHomeSlot = 0;
    std::vector<double> m_WorkCdf;           // Jobs mode: cumulative job weight over m_WorkBuildings
    std::vector<std::string> m_DataNotes;
    void LoadRegionExtras(SimFeatureSource& source);   // Census blocks + POIs, matched to buildings
    void ApplyBuildingData();                          // Levels -> capacity/strength; POIs -> supplies
    void PrepareCensusHomes();                         // Housing-unit slots; may set HumanCount
    int PickWorkplace(double x, double y);             // Jobs-weighted when available
    void BuildRoadGraph();

    // Routing on the cost grid (SimulationEngine_Routing.cpp)
    std::vector<unsigned char> m_CostGrid;        // Walking cost x 20 per cell; 255 = blocked
    int m_CostGridSize = 0;
    double m_CostGridCell = 10.0;
    std::atomic<long long> m_PlanBudget{ 0 };     // Search expansions left this step
    std::atomic<long> m_PlansThisStep{ 0 }, m_ReplansThisStep{ 0 };
    std::atomic<long long> m_RoadCm{ 0 }, m_TravelCm{ 0 };       // Goal travel on roads / in total
    std::atomic<long long> m_DetourSumMilli{ 0 }, m_DetourCount{ 0 };
    void BuildCostGrid();
    double CellCost(int idx, int startBuilding, int goalBuilding) const;
    bool GridPath(double sx, double sy, double tx, double ty, int maxExpansions, std::vector<SimPoint>& out,
                  double& costOut, int& expansionsOut, const std::function<double(int)>* extraCost = nullptr,
                  double marginMeters = ROUTE_GRID_WINDOW_MARGIN_METERS) const;
    bool PlanTrip(Human& h, double gx, double gy, bool& deferred);
    bool ReplanLocally(Human& h, double gx, double gy);

    // Cover and concealment (SimulationEngine_Cover.cpp)
    std::atomic<long> m_DetectionsAvoided{ 0 };
    // Sight distance from observer to target (forest counts extra), or < 0 when buildings or terrain block it.
    // Cells of buildings `ignoreA` / `ignoreB` (where the two stand) don't block.
    double SightDistance(double ax, double ay, double bx, double by, int ignoreA = -1, int ignoreB = -1) const;
    double SightDistanceExact(double ax, double ay, double bx, double by, int ignoreA, int ignoreB) const;

    // Sight mask and light (SimulationEngine_Sight.cpp)
    // Per 10 m cell and SIGHT_MASK_DIRS directions: how far an eye-height viewer sees (walls, terrain) and the
    // mean forest penalty on the way. Built lazily per 1 km chunk on first use; terrain and buildings don't change.
    struct SightChunk { std::once_flag Once; std::unique_ptr<uint16_t[]> Data; };
    mutable std::unique_ptr<SightChunk[]> m_SightChunks;
    int m_SightChunkCount = 0;            // Chunks per side
    double m_SightMaskRange = 0.0;        // Furthest distance the mask was built for
    void InitSightMask();
    void BuildSightChunk(int chunk) const;
    double SightDistanceMask(double ax, double ay, double bx, double by) const;
    double m_AmbientSightMeters = 1e9;    // Natural light limit on sight now (sun, moon, rain); set each step
    double m_SunAltitudeDeg = 0.0, m_MoonLight = 0.0; bool m_PowerUp = true;
    double m_SunAzimuthDeg = 180.0, m_MoonAltitudeDeg = -90.0, m_MoonAzimuthDeg = 0.0;   // For drawing (RenderSnapshot)
    void UpdateAmbientLight();
    // How far away a person standing at (x, y) can be seen, given natural and artificial light there.
    double LightRange(double x, double y) const;
    // The furthest anyone can be seen anywhere right now (daylight: unlimited).
    double MaxLightRange() const { return (std::max)(m_AmbientSightMeters, m_PowerUp ? (std::max)(LIGHT_STREET_SIGHT_METERS, LIGHT_COMMERCIAL_SIGHT_METERS) : 0.0); }
public:
    size_t SightMaskBytes() const;
    // For tests: sight distance from the mask or the exact trace (< 0 blocked).
    double SightCheck(double ax, double ay, double bx, double by, bool mask) const {
        return mask && m_SightChunks ? SightDistanceMask(ax, ay, bx, by) : SightDistanceExact(ax, ay, bx, by, -1, -1);
    }
    int IntactBuildingAtPublic(double x, double y) const { return IntactBuildingAt(x, y); }
    // For tests: one outdoor move toward (tx, ty) through MoveWalled, with wall following state wf.
    double MoveOutdoorsForTest(double& x, double& y, double tx, double ty, double len, WallFollow& wf, MoveTrack& track, int& wall) const {
        const double d = FastHypot(tx - x, ty - y);
        if (d < 1e-9) return 0.0;
        const SimPoint aim{ tx, ty };
        return MoveWalled(x, y, (tx - x) / d, (ty - y) / d, (std::min)(len, d), -1, &wall, &track, -1, -1, true, &wf, &aim);
    }
    int WallAtPublic(double x, double y) const { return WallAt(x, y, -1, -1); }
    double SunAltitudeDeg() const { return m_SunAltitudeDeg; }
    double AmbientSightMeters() const { return m_AmbientSightMeters; }
private:
    // Picks and carries out an evasion for a panicked person; returns effort-metres moved, or < 0 to flee instead.
    double Evade(Human& h, int self, const int* seenZombies, int nSeen, double sprint, double walk, double dtSeconds, bool& moved);

    // Crowd dynamics (SimulationEngine_Crowd.cpp)
    SimSpatialGrid m_ZombieFineGrid;
    std::atomic<long> m_OverlapsThisStep{ 0 }, m_TogetherThisStep{ 0 };
    double m_SeparationClock[3] = { 0.0, 0.0, 0.0 };   // Per tick level (fine, aware, coarse)
    std::vector<unsigned> m_SepPassStamp;   // m_SepPass for bodies in the current separation pass
    unsigned m_SepPass = 0;
    void SeparateBodies(const std::vector<int>* movedH, const std::vector<int>* movedZ, double dtSeconds);
    void RebuildZombieFineGrid(const std::vector<int>* visZ);   // Start-of-tick positions, 15 m cells
    void ZombieWander(Zombie& z, int self, double distance, double dtSeconds, std::mt19937& rng);
    // Companions moving with h: family, and their strongest group's members if loyal enough; within maxMeters.
    template <class Fn> void ForEachCompanion(const Human& h, int self, double maxMeters, Fn&& fn) const;
    template <class Fn> void ForEachKin(const Human& h, int self, Fn&& fn) const;
    double CompanionPace(const Human& h, int self, double gx, double gy, double walk);   // Travelling together
    void FleeTogether(const Human& h, int self, double& dirX, double& dirY, double& dist, double sprint);
    void UpdateZombieSpacing();
public:
    long CountOverlaps() const;   // Bodies outdoors closer than their minimum separation now (a check for tests and --profile)
private:

    // Building access (SimulationEngine_Access.cpp)
    enum AccessResult { ACCESS_NO = 0, ACCESS_YES, ACCESS_BREAK_IN };
    std::atomic<long> m_BreakIns{ 0 };
    double SimSeconds() const { return m_Params.TotalSimDays * SECONDS_PER_DAY + m_Params.CurrentTimeOfDay * SECONDS_PER_HOUR; }
    void InitializeBuildingAccess();                         // Which houses are unlocked to outsiders
    AccessResult AccessFor(const Human& h, int b) const;
    bool IsInside(const Human& h) const;                     // Entered a standing building and still in it
    int ShelterBuildingOf(const Human& h) const { return IsInside(h) ? h.InsideBuilding : -1; }
    void EnterBuilding(Human& h, int b);
    bool MoveToOwnCell(int bi, double nearX, double nearY, double& x, double& y) const;                     // Step in at the door (or own home point)
    // At the door of b: enter if allowed, else force it (houses) over BREAK_IN_SECONDS. True once inside.
    bool TryEnter(Human& h, int b, double dtSeconds, bool allowBreakIn);
    // Nearest building whose door is within maxMeters, that h may enter (or break into), not towards the zombies.
    int FindShelter(const Human& h, double maxMeters, const int* seen, int nSeen, bool allowBreakIn) const;
    // Fleeing: run for an enterable building nearby (re-checked every FLEE_SHELTER_RECHECK_SECONDS) and go in.
    // Returns effort-metres, or < 0 when there's no way in and they should just run.
    double RunToShelter(Human& h, int self, const std::pair<double, int>* inRange, int nInRange, double sprint, double dtSeconds);
    void UpdateBarricades(const std::unordered_map<int, std::pair<int, int>>& workers, double elapsedSeconds);

    // Homes and addresses (SimulationEngine_Homes.cpp)
    std::vector<SimHome> m_Homes;
    long m_HomeOverflowUnits = 0;          // Census housing units with no home in range
    std::unordered_map<long long, std::vector<std::pair<int, int>>> m_RoadSegIndex;   // 50 m cell -> (road, segment)
    void BuildRoadSegmentIndex();
    bool NearestRoadPoint(double x, double y, double maxMeters, bool namedOnly, double& px, double& py, int& road, int& seg, double& t) const;
    void ComputeBuildingDoors();                 // DoorX/DoorY/DoorPerimeter for every building
    bool ClaimBuildingCell(int bi, double x, double y);
    int HomeCapacity(const SimBuilding& b) const;
    int CreateHome(int buildingIdx);             // Next household's home in this building -> index into m_Homes
    std::string StreetAddress(const SimBuilding& b, double x, double y, bool& generated) const;
    void UpdateHomePointStats();
    void BasePoint(const Human& h, double& x, double& y) const;   // Where "home" is now: own home point or shelter door
    std::shared_ptr<const std::vector<unsigned char>> m_pBuildingStatus;   // Last published (see RenderSnapshot)
    int m_NextEncounterID = 1;

    std::vector<AttackEvent> m_AttackLog;
    // Noises (SimulationEngine_Sound.cpp). Parallel slices write their own vector (index = worker); serial code
    // writes m_Sounds. DeliverSounds() hands them to the zombies in earshot after each tick's zombie phase.
    std::vector<std::vector<SoundEvent>> m_SoundSlices;
    std::vector<SoundEvent> m_Sounds;
    std::atomic<int> m_NextMoanWave{ 0 };
    std::atomic<long> m_MoansThisStep{ 0 };
    std::atomic<long> m_SiegesAbandoned{ 0 };
    std::mutex m_SoundMutex;   // For m_Sounds from parallel code (rare: break-ins)
    void EmitSound(unsigned slice, const SoundEvent& e) { m_SoundSlices[slice].push_back(e); }   // Zombie phase
    void EmitSoundSerial(const SoundEvent& e) { std::lock_guard<std::mutex> lock(m_SoundMutex); m_Sounds.push_back(e); }
    void DeliverSounds();
    // Updates a besieger's interest and decides whether it gives up (true = wanders off this tick).
    bool SiegeLosesInterest(Zombie& z, double dt, std::mt19937& rng);

    // Solid walls (SimulationEngine_Walls.cpp)
    std::vector<std::pair<int, int>> m_WallCells;   // (grid cell, building) for every cell a building's box covers, sorted
    std::vector<unsigned char> m_WallFlag;          // Per grid cell: 1 if any building box covers it
    void BuildWallIndex();
    bool InsideBuildingOutline(int bi, double x, double y) const;
    void SnapIntoOutline(int bi, double& x, double& y) const;
    void CountWallIntrusions();   // m_Stats.HumansInWalls / ZombiesInWalls
    void CountOccupants();        // SimBuilding::CurrentOccupants / ResidentOccupants, every step
    int WallAt(double x, double y, int own, int except) const;   // Intact building whose outline holds (x, y), other than own/except
    // Moves (x, y) up to len along unit (dx, dy), stopping at or sliding along building outlines (other than own's);
    // returns the distance moved. *wall = the building that stopped it (-1 if none); turns are noted on track.
    // enter: the building being headed into (its wall is the door: it stops the move but doesn't push); pass: an
    // outline enclosing the destination, which may be crossed; repel: buildings near the path push it aside.
    // follow (UseWallFollowing): the mover's wall-following state; a building in the way is walked round (the
    // shorter way, at WALL_FOLLOW_CLEARANCE) until the way to target is clear. target: where the move is going
    // (null: only a direction, e.g. fleeing). While following, *wall is set only when the move is stopped.
    double MoveWalled(double& x, double& y, double dx, double dy, double len, int own, int* wall, MoveTrack* track,
                      int enter = -1, int pass = -1, bool repel = true, WallFollow* follow = nullptr,
                      const SimPoint* target = nullptr) const;
    template <class F> void ForEachWallNear(double x, double y, double r, F&& fn) const;   // Buildings whose box is near (x, y)
    bool WallLineClear(double x, double y, double ux, double uy, double len, int own, const int* skip, int nSkip) const;
    signed char WallFollowSide(int bi, double x, double y, double tx, double ty) const;   // The shorter way round bi
    double OutlinePerimeter(int bi) const;
    int WallAtSkip(double x, double y, int own, const int* skip, int nSkip) const;
    int OutlinesAt(double x, double y, int* out, int maxOut) const;   // Intact buildings whose outline holds (x, y)
    bool SolidWalls() const { return m_Params.UseSolidWalls && m_Params.UseBuildingAccess && !m_WallCells.empty(); }

    // Barriers (SimulationEngine_Barriers.cpp)
    std::vector<SimBarrier> m_Barriers;
    int m_NextBarrierID = 0;
    std::unordered_map<long long, std::vector<std::pair<int, int>>> m_BarrierCells;   // 10 m cell -> (barrier, panel)
    mutable std::mutex m_BarrierMutex;   // Panel damage from the parallel zombie slices
    std::atomic<bool> m_BarriersChanged{ true };   // Republish them (and their status) with the next snapshot
    std::shared_ptr<const std::vector<SimBarrier>> m_BarrierSnap;
    double m_BarrierBox[4] = { 0, 0, 0, 0 };   // Bounding box of every barrier (quick reject)
    void RebuildBarrierIndex();
    // The first intact panel the move (ax, ay) -> (bx, by) crosses: (barrier, panel), or false.
    bool BarrierCrossed(double ax, double ay, double bx, double by, int& barrier, int& panel, bool opaqueOnly = false) const;
    // Stops a zombie's move at intact panels (sliding along them); damage: it pushes at the panel (has a target).
    void BlockZombieAtBarriers(Zombie& z, double startX, double startY, double dt, bool damage);
    void SerializeBarriers(SimArchive& ar, bool loading);

    // Power (SimulationEngine_Power.cpp)
    std::shared_ptr<const PowerLayout> m_PowerLayout;
    std::vector<unsigned char> m_FeederPowered;
    std::vector<int> m_BuildingFeeder;            // Per building: the feeder it is on (-1: none)
    std::vector<unsigned char> m_BuildingLights;  // Per building: BuildingLightFlags
    std::vector<unsigned char> m_DirectPowered;   // Per building: cabled straight to a running generator
    double BuildingLoadKW(int bi) const;
    std::vector<SimGenerator> m_Generators;
    double m_PowerTimer = 0.0;
    bool m_PowerChanged = true;                   // Republish lights / feeders with the next snapshot
    std::shared_ptr<const std::vector<unsigned char>> m_FeederSnap, m_LightSnap;
    std::shared_ptr<const std::vector<SimGenerator>> m_GeneratorSnap;
    void LoadPower();                             // Builds m_PowerLayout (after the roads graph and buildings)
    void UpdatePower(double dtSeconds);           // Generators' fuel, power flow, lit homes, lights drawing zombies
    void FlowPower();
    void SerializePower(SimArchive& ar, bool loading);

    // Weapons, noise and combat skill (SimulationEngine_Weapons.cpp)
    std::atomic<long> m_GunshotsThisStep{ 0 }, m_BowShotsThisStep{ 0 }, m_ZombiesDrawnThisStep{ 0 };
    std::atomic<long> m_HideBreaksThisStep{ 0 };
    double Boldness(int self) const;                  // 0..1, fixed per person: fires a gun while above their NoiseAversion
    double MeleeWeaponFactor(const Human& h) const;
    const GunSpec& GunOf(const Human& h) const;       // The gun they carry (a handgun if not recorded)
    const BowSpec& BowOf(const Human& h) const;
    unsigned char FoundGunType(int bi, int who) const;
    unsigned char FoundBowType(int bi, int who) const;
    unsigned char FoundMeleeType(int bi, int who) const;
    void Craft(Human& h, int self, double dtSeconds);  // Making spears, bows and arrows at home
    // Things on the ground (SimulationEngine_Items.cpp, UseGroundItems)
    int AddGroundItem(double x, double y, ResourceType type, int kind, double amount);   // Serial code; returns the index
    int ItemBuildingAt(double x, double y) const;                      // Standing building whose outline holds (x, y), or -1
    bool StoreInBuilding(int bi, ResourceType type, double amount);     // Into building bi's stores (false: no building)
    double ItemWanted(const Human& h, const SimResource& r) const;   // How much of the pile they'd take (0: none)
    bool NearestWantedItem(const Human& h, double range, double& x, double& y) const;     // Reads m_ItemCells
    void TakeItem(Human& h, int ri);                                  // Serial: takes what they want from pile ri
    void CollectGroundItems();                                         // Serial, after each tick's combat
    void RebuildItemIndex();                                           // Serial, before the human phase
    std::vector<std::pair<long long, int>> m_ItemCells;                // (cell key, resource index), sorted
    bool m_ItemsDirty = true;
    int m_ActiveItems = 0;
    long m_ItemsPickedThisStep = 0;
    // Names (SimulationEngine_Names.cpp): everyone without a name gets one; first+family+age is unique.
    void AssignNames();
    void NameHuman(Human& h, int culture, unsigned short family, std::mt19937& rng);
    std::unordered_set<std::uint64_t> m_NameKeys;
    // Hearing (SimulationEngine_Sound.cpp): the direction towards the remembered moan/gunshot and how much it
    // matters now (0-1: nearer and fresher is more); false if nothing worth avoiding.
    bool HeardDanger(const Human& h, double& towardX, double& towardY, double& weight) const;
    void SteerFromSound(const Human& h, double& dirX, double& dirY) const;   // Drop (part of) the heading towards it
    std::atomic<long> m_HeardThisStep{ 0 }, m_SoundReplansThisStep{ 0 };
    std::atomic<long> m_SpearsMade{ 0 }, m_BowsMade{ 0 }, m_ArrowsMade{ 0 };
    // Scavenging trips since the world was loaded (not saved): trips ended, buildings tried on them,
    // food (hundredths of a day) carried when they turned for home
    std::atomic<long> m_ScavengeTrips{ 0 }, m_ScavengeBuildings{ 0 };
    std::atomic<long long> m_ScavengeFoodCentidays{ 0 };
    std::atomic<long long> m_CacheDepositCentidays{ 0 };   // Food + water put into caches (UseGroupCaches), person-days x 100
    double MeleeStrength(const Human& h) const;       // Weapon x age x health x energy x skill
    int MeleeCapacity(const Human& h) const;          // Zombies at once they expect to beat
    int ChooseWeapon(const Human& h, int self, int nClose, bool sheltered) const;
    void InitCombatProfile(Human& h, std::mt19937& rng);
    void LearnFromFight(Human& h, double amount);
    void ShareNoiseLessons(double elapsedSeconds);
    std::map<int, CombatEncounter> m_ActiveEncounters;
    std::vector<CombatEncounter> m_HistoryEncounters;

    std::vector<SimTile> m_SimTiles;
    std::vector<std::unique_ptr<std::mutex>> m_TileMutexes; // One mutex per tile for thread-safe moves
    double m_SimTileSize;
    int m_TileRows;
    int m_TileCols;

    std::recursive_mutex m_Mutex;

    // Persistent workers for the per-step human/zombie updates (created on first Step).
    std::unique_ptr<SimWorkerPool> m_pWorkers;

    // Runtime controls
    std::atomic<double> m_StepSeconds{ SIM_SECONDS_PER_STEP };
    std::atomic<double> m_SpeedMultiplier{ DEFAULT_SIM_RATE };
    std::atomic<double> m_PacingSeconds{ 0.0 };
    std::chrono::steady_clock::time_point m_LastPublish{};
    bool m_bSnapshotStale = false;   // A step ran whose snapshot was skipped (throttled)
    bool m_bCombatSlow = false;      // Combat in view (or recently): slow-motion step and speed apply
    std::atomic<bool> m_bAutoCombatSlowMo{ true };
    std::atomic<bool> m_bSlowMoActive{ false };
    std::atomic<int> m_PendingSingleSteps{ 0 };
    std::atomic<int> m_LockWaiters{ 0 };   // Threads blocked in PriorityLock
    std::chrono::steady_clock::time_point m_LastCombatInFocus;  // Sim thread only
    double m_LastStepSeconds = 0.0;
    std::vector<std::vector<int>> m_CombatScan;   // Per-slice results of ResolveCombat's parallel scan
    // Step timing: raw ms for the step in progress, then smoothed into m_Stats by TryRunStep.
    struct PhaseTimes { double Grids = 0, Humans = 0, Zombies = 0, Combat = 0, Post = 0, Social = 0, Snapshot = 0; } m_Phase;
    std::chrono::steady_clock::time_point m_RateWindowStart{}, m_LastStepEnd{};
    double m_RateSim = 0.0, m_RateBusy = 0.0; long m_RateSteps = 0;
    PhaseTimes m_WinPhase; double m_WinStepMs = 0.0, m_WinMaxMs = 0.0;   // Sums over the current window
    unsigned long long m_StepNumber = 0;

    struct FocusRect { bool Valid = false; double MinX = 0, MinY = 0, MaxX = 0, MaxY = 0; };
    FocusRect m_Focus;
    mutable std::mutex m_FocusMutex;

    // Combat visualisation data, rebuilt each step under m_Mutex
    std::vector<CombatLink> m_StepLinks;
    std::deque<CombatEvent> m_RecentEvents;
    bool m_bCombatInFocus = false;

    std::shared_ptr<const RenderSnapshot> m_pSnapshot;
    std::shared_ptr<const CombatDataSnapshot> m_pCombatData;
    size_t m_CombatDataSignature = (size_t)-1;   // Changes whenever the attack log or encounter lists change
    std::chrono::steady_clock::time_point m_LastCombatDataPublish;
    mutable std::mutex m_SnapshotMutex;

    // Striped locks guarding building stores while human update slices scavenge in parallel.
    static const size_t BUILDING_LOCK_STRIPES = 256;
    std::array<std::mutex, BUILDING_LOCK_STRIPES> m_BuildingLocks;
};
