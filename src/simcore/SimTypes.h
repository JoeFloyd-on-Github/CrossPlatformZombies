#pragma once
#include <vector>
#include <string>
#include <deque> 
#include <map>
#include <functional>
#include <ctime>
#include "SimConstants.h" 
#include "SimWeather.h"
#include "SimFeatureSource.h"
#include <memory>

// --- MATH & GEOMETRY ---
struct SimPoint { double x, y; };
typedef std::vector<SimPoint> SimPolygon;

struct SimTile {
    std::vector<int> HumanIDs;
    std::vector<int> ZombieIDs;
    std::vector<int> SimResourceIDs;
    std::vector<int> SimRoadIDs;
    std::vector<int> SimBuildingIDs;
    // We will manage thread safety externally to keep this struct copyable/simple
};

enum TerrainType { FIELD, FOREST, WATER, GRASS, WETLAND, SAND, ROCK, URBAN, T_RESIDENTIAL, T_COMMERCIAL, T_INDUSTRIAL, T_CEMETERY, T_PARKING };
enum BuildingType { NONE, SINGLE_FAMILY, APARTMENT, COMMERCIAL, INDUSTRIAL, GOVERNMENT, SCHOOL, OUTBUILDING };
// School levels (SimBuilding::SchoolLevel). SCHOOL_ANY = a school whose name doesn't say which ages it serves.
enum SchoolLevel { SCHOOL_NONE = 0, SCHOOL_PRESCHOOL, SCHOOL_ELEMENTARY, SCHOOL_MIDDLE, SCHOOL_HIGH, SCHOOL_COLLEGE, SCHOOL_ANY };
enum Gender { GENDER_MALE = 0, GENDER_FEMALE = 1 };
// What a calm human is trying to do (fleeing / fighting override this temporarily).
enum HumanGoal { GOAL_NONE = 0, GOAL_GO_HOME, GOAL_AT_HOME, GOAL_FIND_FAMILY, GOAL_FOLLOW, GOAL_WAIT, GOAL_SCAVENGE, GOAL_GO_SHELTER };
enum RoadType { LOCAL = 0, SERVICE, TERTIARY, SECONDARY, PRIMARY, TRUNK, INTERSTATE, PATH };   // PATH: footway, path, track, cycleway, steps
enum HumanState { STATE_UNAWARE, STATE_HOME_STAY, STATE_SCAVENGING, STATE_FLEEING, STATE_COMMUTING, STATE_RETURNING, STATE_COMBAT, STATE_DEAD, STATE_ROAMING, STATE_RESTING, STATE_HIDING };
enum ZombieState { Z_WANDERING, Z_HUNTING, Z_FOLLOWING, Z_DORMANT, Z_WAITING };
enum EvasionKind { EVADE_NONE = 0, EVADE_HIDING, EVADE_TO_COVER, EVADE_TO_BUILDING, EVADE_RUN_TO_SHELTER };
enum OutingKind { OUTING_NONE = 0, OUTING_WORK, OUTING_SCHOOL, OUTING_SHOP };
enum ResourceType { RES_GUN = 0, RES_WATER = 1, RES_FOOD = 2 };

struct SimIntersection { 
    double X, Y;
    std::string Road1;
    std::string Road2;
    int TileID = -1;  // The Tile which contains this intersection
};

struct CombatEncounter {
    int EncounterID;
    bool IsActive; int HumanID; std::vector<int> ZombieIDs;
    double Lat, Lon; double X, Y; std::string NearestIntersection;
    double StartTime; double EndTime; int ShotsFired;
    int ShotsHit;
    int ZombiesDisabled; int ZombiesInjured; bool HumanTurned; bool HumanDied; double BuildingDamage;
};

struct AttackEvent { int HumanID; int ZombieID; double X, Y; bool HumanSurvived; std::string Description; };
struct SoundEvent { double X, Y; double SourceID; double Range; double TimeEmitted; };

struct SimStats {
    long TotalHumans = 0; long TotalZombies = 0; long HumansInfected = 0;
    long ZombiesDisabled = 0;
    long HumansArmed = 0;    // Active humans carrying a gun with ammo
    long HumansFleeing = 0;  // Active humans currently fleeing zombies
    long HumansResting = 0;  // Active humans stopped to recover energy
    long ZombiesDecayed = 0; // Zombies that collapsed from decay and wear
    double AvgZombieDecay = 0.0; // Mean degradation (0..1) of active zombies
    // Society
    long FamiliesTotal = 0, FamiliesTogether = 0;   // Families with 2+ living members / all of them within 60 m
    long HumansAtHome = 0;
    long GroupsActive = 0, HumansInGroups = 0;
    double AvgGroupSize = 0.0;
    long ResourceShares = 0, Thefts = 0, Desertions = 0, Abandonments = 0, ViolentBetrayals = 0, KilledByHumans = 0;
    long HotEntities = 0;       // Entities on the "aware" (5 s) step level in the last step (peak over its sync intervals)
    long FineEntities = 0;      // Entities on the "fine" (0.5 s) step level in the last step (peak)
    long FortifiedBuildings = 0;
    long MaxPeoplePerHomePoint = 0;
    double RoadShare = 0;            // Share of goal-directed walking on roads/paths (since the start)
    double DetourRatio = 0;          // Planned route length / straight distance (mean since the start)
    long PlansLastStep = 0, ReplansLastStep = 0;
    long StillAtWork = 0, StillAtSchool = 0;   // Haven't left the workplace / school yet
    long CommutingHome = 0;          // Left work, school or a shop and on the way home
    long HumansHiding = 0;           // Keeping still in cover from zombies they've seen
    long HumansTakingCover = 0;      // Moving to a hiding spot or into a building
    long DetectionsAvoided = 0;
    long BarricadedBuildings = 0;    // Businesses barricaded by a family or group
    long BreakIns = 0;               // Doors forced (since the start)
    long RunningToShelter = 0;       // Fleeing towards a building they can get into
    long Indoors = 0;                // People inside a building (sheltered by its walls)
    long OverlapsResolved = 0;       // Body overlaps pushed apart in the last step
    long TravellingTogether = 0;     // People pacing themselves with family/group members in the last step
    double ZombieSpacing = 0;        // Mean distance from a wandering zombie to its nearest wandering neighbour (m)      // Zombie sightings blocked by buildings, terrain or forest (since the start)   // Trips planned / local re-plans around obstacles in the last step  // Most people sharing one home point (household size, unless homes overflowed)
    long TotalBuildings = 0; long BuildingsDestroyed = 0; double SimTime = 0.0; double StepSize = 0.0;
    // Performance (smoothed). Phase times are wall-clock ms per step on the simulation thread.
    double StepMs = 0.0;                     // Whole step including the snapshot
    double MaxStepMs = 0.0;                  // Slowest step in the last measuring window (~0.5 s)
    double GridsMs = 0.0, HumansMs = 0.0, ZombiesMs = 0.0, CombatMs = 0.0, PostMs = 0.0, SocialMs = 0.0, SnapshotMs = 0.0;
    double StepsPerSec = 0.0;                // Steps actually completed per real second
    double SimSpeed = 0.0;                   // Simulated seconds per real second
    double SimBusy = 0.0;                    // Fraction of real time the simulation thread spent stepping
};

// --- RENDER SNAPSHOT ---
// Published by the simulation thread after each step so the UI can draw without taking the engine lock.
enum CombatEventType { CEV_SHOT_MISS, CEV_SHOT_HIT, CEV_ZOMBIE_DOWN, CEV_BITE };

struct CombatEvent {
    unsigned long long StepNumber = 0;
    CombatEventType Type = CEV_SHOT_MISS;
    float FromX = 0, FromY = 0;   // Shooter (or bite location for CEV_BITE)
    float ToX = 0, ToY = 0;       // Target zombie (or biting zombie)
};

struct CombatLink {
    float HumanX = 0, HumanY = 0, ZombieX = 0, ZombieY = 0;
    bool Engaged = true;          // Armed human firing at this zombie (chase/flee are drawn from entity state)
};

struct RenderHuman { int ID; float X, Y; float FoodDays, WaterDays; unsigned char State; float DirX, DirY; float Energy;
                     unsigned char Age, Sex, Goal, IsLeader; int HomeID; };
struct RenderZombie { int ID; float X, Y; float Health; unsigned char State; float TargetX, TargetY; float Decay; };  // Target valid when hunting/following
struct RenderResource { float X, Y; unsigned char Type; };

// Attack log tail and combat history for the panes, republished only when they change.
struct CombatDataSnapshot {
    unsigned long long Version = 0;
    std::vector<AttackEvent> RecentAttacks;      // Newest last, capped
    std::vector<CombatEncounter> Encounters;     // History followed by active encounters
};

struct RenderSnapshot {
    unsigned long long StepNumber = 0;
    double StepSeconds = 0.0;     // Step size actually used for the most recent step
    double TotalSimDays = 0.0;    // Whole days elapsed (time of day is in Stats.SimTime)
    bool CombatInFocus = false;   // Combat detected in the view rectangle supplied by the UI
    double PacingSeconds = 0.0;   // Real seconds until the next step is due (0 = as fast as possible); for interpolation
    SimStats Stats;
    WeatherState Weather;
    std::vector<RenderHuman> Humans;      // Active humans only
    std::vector<RenderZombie> Zombies;    // Active zombies only
    std::vector<RenderResource> Resources;
    std::vector<CombatLink> Links;        // Current combat pairings
    std::vector<CombatEvent> Events;      // Recent combat events (several steps' worth, tagged by step)
    // One BUILDING_* status per building (index = building index). Shared between snapshots and replaced
    // only when a status changes, so the renderer can re-upload just when the pointer changes.
    std::shared_ptr<const std::vector<unsigned char>> BuildingStatus;
};
enum BuildingStatusCode : unsigned char { BUILDING_INTACT = 0, BUILDING_DAMAGED = 1, BUILDING_DESTROYED = 2, BUILDING_FORTIFIED = 3 };

struct SimConfig {
    double GunSpawnRate = 0.05;
    double ZombieSpeedMPS = 1.5; double HumanSpeedMPS = 4.0;
    double SpeedMult_Field_Human = 0.8; double SpeedMult_Field_Zombie = 0.6;
    double SpeedMult_Tree_Human = 0.5; double SpeedMult_Tree_Zombie = 0.2;
    double ZombieDetect_Open = 300.0; double ZombieDetect_Tree = 100.0;
    double HumanDetect_Open_Day = 500.0; double HumanDetect_Open_Night = 25.0;
    double HumanDetect_Tree_Day = 100.0; double HumanDetect_Tree_Night = 10.0;
    double LocalViewRadius = 30.48; double PackTriggerRadius = 10.0;
    double DegradationRate = 0.01; double RoadAttraction = 2.0;
    double WaterAvoidanceFactor = 0.95; double DoorOpenProb = 0.1;
    double StairClimbProb = 0.3; double FloorPenalty = 0.1;
    double ScavengeAmountDays = 30.0; double LowDensityThreshold = 100.0;
    double GunKillRange = 60.0; double MeleeRange = 1.52; double SurroundDist = 30.48;
    double GroupJoinRadius = 30.48;
};

struct SimResource {
    int ID; ResourceType Type; double X, Y; double Amount; bool IsActive = true;
    int CurrentTileID = -1;;  // The tile which contains this resource
};

struct SimBuilding {
    int ID; SimPolygon geometry; BuildingType type = NONE;
    int Floors = 1;
    bool IsSecure = true; bool IsDestroyed = false;
    double Health = 1000.0; double MaxHealth = 1000.0;
    int MaxOccupants = 0;
    int CurrentOccupants = 0; int ResidentGroupID = -1;

    // Resources in Building
    double FoodStoreDays = 0.0;
    double BottledWaterDays = 0.0;
    int GunStore = 0;
    int AmmoStore = 0;
    std::vector<int> TileIDList;  // The List of tiles which this road is part of

    // Use (derived from OSM building/amenity tags at load)
    int SchoolLevel = SCHOOL_NONE;   // For SCHOOL buildings
    bool IsShop = false;             // Retail/food/services people visit
    double CenterX = 0, CenterY = 0; // Centroid (m)
    double Area = 0;                 // Footprint (m^2)
    int HouseholdCapacity = 0;       // Homes: how many households can live here
    int Households = 0;              // Households assigned at spawn
    // From region-pack data (zero / -1 when unknown)
    double HeightM = 0;              // OSM height, or levels x 3.2 m
    int CensusBlock = -1;            // Index into the engine's census blocks
    int Poi = 0;                     // PoiKind of the main amenity/shop inside
    double JobWeight = 0;            // Share of its census block's jobs (LODES) located here
    std::string HouseNumber, Street; // OSM addr:housenumber / addr:street (often empty)
    bool Untyped = false;            // OSM building=yes with no amenity/shop: use guessed from size/land use
    // Main entrance: inside the footprint, on the edge facing the nearest road (centroid if no road nearby)
    double DoorX = 0, DoorY = 0;
    double DoorPerimeter = 0;        // Position of the door along the outline (metres from the first vertex)
    // Access (SimulationEngine_Access.cpp)
    bool OpenToOutsiders = false;    // Houses/apartments: unlocked to people who don't live there
    bool DoorBroken = false;         // Forced open: anyone can enter, and zombies get in faster
    int BarricadeFamily = -1, BarricadeGroup = -1;   // Barricaded business: only this family / group may enter
    double BarricadeMinutes = 0;     // Person-minutes of sheltering towards a barricade
};

// One household's home: a point in its building (apartment units spread around the outline) and an address.
struct SimHome {
    int Building = -1;
    double X = 0, Y = 0;             // Home point: door of the unit, just inside the walls
    std::string Address;             // e.g. "4012 Chain Bridge Road, Apt 204"
    bool GeneratedAddress = false;   // Number (and maybe street) made up from the nearest named road
};

// Points of interest that matter for survival (from OSM amenity/shop/healthcare tags).
enum PoiKind { POI_NONE = 0, POI_GROCERY, POI_CONVENIENCE, POI_PHARMACY, POI_HOSPITAL, POI_POLICE, POI_FIRE, POI_GUN_SHOP, POI_FUEL };
struct SimPoi { int Kind = POI_NONE; double X = 0, Y = 0; std::string Name; };

// A 2020 Census block clipped to nothing: its outer rings in sim metres and its counts.
struct SimCensusBlock {
    std::string GeoID;
    double Population = 0, HousingUnits = 0, Jobs = 0;
    std::vector<SimPolygon> Rings;
    double MinX = 0, MinY = 0, MaxX = 0, MaxY = 0;
};

// A land-cover area (water, woods, grass, ...) prepared for rendering: every ring is a closed spline stored as
// cubic Bezier control points (3n+1 per ring: start point, then two controls + end point per segment).
// Ring 0 is the outer boundary; further rings are holes (drawn with even-odd fill).
struct SimLandCover {
    TerrainType Type = FIELD;
    int Priority = 0;                    // Draw order: higher draws later (on top)
    double MinX = 0, MinY = 0, MaxX = 0, MaxY = 0;
    std::vector<SimPoint> Bezier;        // All rings' control points, concatenated
    std::vector<int> RingCounts;         // Number of control points in each ring
};

struct SimRoad {
    int ID; 
    SimPolygon geometry; 
    RoadType type = LOCAL; 
    std::string name = "";
    std::vector<int> TileIDList;  // The List of tiles which this road is part of
};

struct ZombieMemory { int ID; double LastSeenTime; double LastDistance; };

struct Human {
    int ID = -1; bool IsActive = false;
    double X = 0, Y = 0;
    double PrevX = 0, PrevY = 0;    // Position at the start of the current tick (swept bite test)
    HumanState State = STATE_UNAWARE;

    // Resource Tracking
    double FoodDays = 0.0;
    double WaterDays = 0.0;
    double TimeWithoutFood = 0.0;
    double TimeWithoutWater = 0.0;

    // Inventory Tracking
    int NumGuns = 0;
    int AmmoCount = 0;

    double HomeX = 0, HomeY = 0; int TargetBuildingID = -1;
    double RealHomeX = 0, RealHomeY = 0; bool HasHome = false;
    double RefugeTimer = 0.0;
    std::vector<ZombieMemory> DetectedZombies;
    bool IsPanicked = false; double DistTraveledForFood = 0;
    int CurrentFloor = 0; bool IsInfected = false;
    int GroupID = -1; bool IsLeader = false;
    double MoveDirX = 0; double MoveDirY = 0;
    int CurrentEncounterID = -1;
    std::deque<SimPoint> History;
    int CurrentTileID = -1;

    // Fatigue
    double Energy = 1.0;            // Fraction of daily capacity remaining
    double EnergyCapacity = 1.0;    // Personal daily capacity relative to a standard person
    // Road following
    bool HasRoadTarget = false;     // Heading for the road cell at RoadTargetX/Y
    double RoadTargetX = 0, RoadTargetY = 0;
    double RoadSearchCooldown = 0;  // Seconds until an off-road human searches for a road again

    // Identity and family
    int Age = 30;
    int Sex = GENDER_MALE;          // Gender
    int FamilyID = -1;              // Everyone sharing a home address; the bond only ends at death
    int HomeBuildingID = -1;        // Home building
    int HomeID = -1;                // Index into the engine's homes (HomeX/HomeY is that home's point); -1 = none
    // Where they were when the outbreak began, until they get home (OUTING_*)
    unsigned char OutingKind = 0;
    int OutingBuilding = -1;
    // Evading a zombie they have spotted (EVADE_*): heading for cover along EvadeRoute, or hiding there
    unsigned char Evasion = 0;
    std::vector<SimPoint> EvadeRoute;
    int EvadeIndex = 0;
    double EvadeTimer = 0;           // Seconds until a decision to run is reconsidered / hiding time left
    double MoveOnSeconds = 0;        // Moving on after hiding: distant zombies are ignored while > 0
    // Being indoors (SimulationEngine_Access.cpp): walls protect only someone who has entered
    int InsideBuilding = -1;
    double LastZombieSeenSeconds = -1e18;   // Sim time of the last zombie sighting (hiding is allowed for 15 min after)
    int BreakInBuilding = -1;        // Forcing this building's door
    double BreakInSeconds = 0;
    int ShelterTarget = -1;          // Building being run / slipped to for shelter (EVADE_RUN_TO_SHELTER, EVADE_TO_BUILDING)
    double ShelterRecheck = 0;       // Seconds until a fleeing person looks for a way in again
    double Loyalty = 0.7;           // Personality: 0 = treacherous, 1 = never betrays
    double HealthHP = 100.0;        // Injuries (betrayal violence) slow and can kill

    // Goals
    int Goal = GOAL_NONE;           // HumanGoal
    int GoalHumanID = -1;           // Family member being sought / followed
    double GoalX = 0, GoalY = 0;    // Destination for GO_HOME / SCAVENGE / GO_SHELTER
    double GoalBestDist = 1e18;     // Closest approach so far (detects being stuck on the road network)
    double GoalStuckSeconds = 0;
    double CrossCountrySeconds = 0; // > 0: head straight for the goal instead of following roads
    int ShelterBuildingID = -1;     // Where to spend the night (group shelter, else home)
    // Planned road route (from SimRoadGraph) toward the current goal
    std::vector<SimPoint> Route;
    int RouteIndex = 0;
    double RouteGoalX = 0, RouteGoalY = 0;
    double RouteReplanCooldown = 0; // Seconds before another route may be planned (moving targets)
    // What this human knows about the family member they're looking for (after phones fail)
    int KnownForID = -1;
    double KnownX = 0, KnownY = 0;

    // Groups (non-family bonds). Total allegiance across groups is capped at 1.
    struct Membership { int GroupID = -1; double Allegiance = 0.0; double JoinedDay = 0.0; double TenureDays = 0.0; int Order = 0; };
    Membership Groups[MAX_GROUPS_PER_HUMAN];
    int NumGroups = 0;
    long long PlaceKey = -1;        // Where the human has been staying (building or 50 m cell)
    double PlaceDwellSeconds = 0;   // How long they've been there
};

// A household: everyone with the same home address.
struct SimFamily {
    int ID = -1;
    int HomeBuildingID = -1;
    std::vector<int> Members;       // Human indices (check IsActive: the dead stay listed)
};

// A non-family group formed by spending time together (usually sheltering in the same place).
struct SimGroup {
    int ID = -1;
    bool Active = true;
    double FoundedDay = 0.0;
    std::vector<int> Members;       // Rebuilt from memberships at each social update
    std::vector<int> Shelters;      // Buildings the group spreads across at night
    int LeaderID = -1;              // Elected at each social update (see ElectLeaders)
};

// Start-of-step copy of what other humans need to know about each human (read by parallel AI slices,
// which may not read other humans directly while those are being updated).
struct HumanBrief {
    float X = 0, Y = 0;
    int FamilyID = -1;
    int TopGroup = -1;              // Group with the highest allegiance
    float TopAllegiance = 0;
    int Goal = GOAL_NONE;
    int GoalHumanID = -1;
    float SpeedFactor = 1;          // Age/injury/fatigue speed multiplier
    unsigned char Flags = 0;        // HB_* bits
};
const unsigned char HB_ACTIVE = 1, HB_FEMALE = 2, HB_CHILD = 4, HB_VULNERABLE = 8, HB_HOME = 16;

struct Zombie {
    int ID = -1; bool IsActive = false;
    double X = 0, Y = 0;
    double PrevX = 0, PrevY = 0;    // Position at the start of the current tick (swept bite test)
    ZombieState State = Z_WANDERING;
    double OriginX = 0, OriginY = 0;
    double Degradation = 0.0; double Health = 100.0;
    int TargetHumanID = -1; int OriginalHumanID = -1;
    double MoanTimer = 0.0;
    double RoadDirX = 0; double RoadDirY = 0;
    double WaitTimer = 0.0; std::deque<SimPoint> History;
    int CurrentTileID = -1;
    double LastSeenX = 0, LastSeenY = 0;   // Target's last known position (Z_HUNTING / Z_FOLLOWING); WaitTimer = memory left
};

struct GridNode {
    int ID = -1; TerrainType Terrain = FIELD; BuildingType Building = NONE;
    bool IsRoad = false; bool IsWater = false; double Elevation = 0.0;
    double VegetationDensity = 0.0;
    int BuildingRefID = -1;
};

struct SimParams {
    double CenterLat, CenterLon; double RadiusMeters;
    int HumanCount, ZombieCount; double SimStepsPerSecond;
    double CurrentTimeOfDay = 12.0; double TotalSimDays = 0.0;
    int StartYear = 2026, StartMonth = 1, StartDay = 1;   // Calendar date of sim day 0 (drives the weather)
    SimConfig Config;
    std::string FileRoads; std::string FileEnv; std::string FileBuildings; std::string FileCensus;
    // GIS features for the world. Null = the CSV files above. Not saved: set it again before loading a save.
    std::shared_ptr<SimFeatureSource> Source;
    // Load terrain elevation from the source (when it has any) into GridNode::Elevation; slope then
    // raises walking effort. Off = flat world, as in the MFC app.
    bool UseElevation = true;
    // Region-pack data in the simulation (each is a no-op when the source lacks the data). Turning all of them
    // off (plus UseElevation) reproduces the MFC app's model on the same GIS data.
    bool UseCensusPopulation = true;  // Homes filled from 2020 Census housing units; HumanCount <= 0 = census population
    bool UseJobs = true;              // Workplaces weighted by LODES jobs per census block
    bool UsePoiSupplies = true;       // Food/water/guns stocked at real stores, police stations, hospitals...
    bool UseBuildingLevels = true;    // OSM levels/height set apartment capacity and building strength
    bool UsePackClimate = true;       // NOAA normals of the station nearest the region drive the weather
    bool UseSightMask = false;        // Line of sight from a precomputed per-cell sight mask (off = trace every sight line)
    bool UseLight = false;            // Sight limited by sun, moon, rain and street lighting (off = fixed day/night ranges)
    bool UseArmedContactRange = true;  // Only armed people get the 0.5 s contact step out to gun range; unarmed only at bite range (off = everyone)
    bool UseCrowdDynamics = true;     // No overlapping bodies, zombies spread out, families/groups move together
    bool UseBuildingAccess = true;    // Locked houses, break-ins, barricades; walls protect only people who went in
    bool UseLineOfSight = true;       // Detection needs line of sight; people take cover (off = MFC detection and fleeing)

    SimParams() {
        CenterLat = DEFAULT_CENTER_LAT; CenterLon = DEFAULT_CENTER_LON;
        RadiusMeters = DEFAULT_RADIUS; HumanCount = DEFAULT_HUMAN_COUNT;
        ZombieCount = DEFAULT_ZOMBIE_COUNT; SimStepsPerSecond = DEFAULT_SIM_RATE;
        FileRoads = DEFAULT_FILE_ROADS; FileEnv = DEFAULT_FILE_ENV;
        FileBuildings = DEFAULT_FILE_BUILD; FileCensus = DEFAULT_FILE_CENSUS;
        std::time_t now = std::time(nullptr); std::tm local = {};
#ifdef _WIN32
        localtime_s(&local, &now);
#else
        localtime_r(&now, &local);
#endif
        StartYear = local.tm_year + 1900; StartMonth = local.tm_mon + 1; StartDay = local.tm_mday;
    }
};

enum SelectableType { SEL_HUMAN, SEL_ZOMBIE, SEL_BUILDING, SEL_ROAD, SEL_RESOURCE };
// One editable attribute of the selected entity (SimulationEngine::GetEditFields).
struct EditField {
    enum { REAL = 0, INT = 1, BOOL = 2 };
    std::string Key, Label; double Value = 0, Min = 0, Max = 1, Step = 1; int Kind = REAL;
};

struct SelectedEntity {
    SelectableType Type; int ID; double X, Y; std::string Name;
    std::map<std::string, std::string> Attributes;
};

typedef std::function<void(int, const std::string&)> ProgressCallback;
