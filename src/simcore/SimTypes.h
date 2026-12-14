#pragma once
#include <vector>
#include <cmath>
#include <string>
#include <deque> 
#include <map>
#include <functional>
#include <ctime>
#include "SimConstants.h" 
#include "SimWeather.h"
#include "SimFeatureSource.h"
#include "SimNames.h"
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
enum HumanGoal { GOAL_NONE = 0, GOAL_GO_HOME, GOAL_AT_HOME, GOAL_FIND_FAMILY, GOAL_FOLLOW, GOAL_WAIT, GOAL_SCAVENGE, GOAL_GO_SHELTER, GOAL_TO_CACHE };
enum RoadType { LOCAL = 0, SERVICE, TERTIARY, SECONDARY, PRIMARY, TRUNK, INTERSTATE, PATH };   // PATH: footway, path, track, cycleway, steps
enum HumanState { STATE_UNAWARE, STATE_HOME_STAY, STATE_SCAVENGING, STATE_FLEEING, STATE_COMMUTING, STATE_RETURNING, STATE_COMBAT, STATE_DEAD, STATE_ROAMING, STATE_RESTING, STATE_HIDING };
enum ZombieState { Z_WANDERING, Z_HUNTING, Z_FOLLOWING, Z_DORMANT, Z_WAITING };
enum EvasionKind { EVADE_NONE = 0, EVADE_HIDING, EVADE_TO_COVER, EVADE_TO_BUILDING, EVADE_RUN_TO_SHELTER };
enum OutingKind { OUTING_NONE = 0, OUTING_WORK, OUTING_SCHOOL, OUTING_SHOP };
// Things on the ground (dropped by the user, or by people who died or turned). Amount: rounds loaded with a gun or in
// ammunition, arrows with a bow or in a bundle, person-days of water or food; 1 for a hand weapon. Kind: GunType,
// BowType or MeleeType for weapons.
enum ResourceType { RES_GUN = 0, RES_WATER = 1, RES_FOOD = 2, RES_AMMO = 3, RES_BOW = 4, RES_ARROWS = 5, RES_MELEE = 6, RES_TYPE_COUNT };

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
// A noise zombies can hear (moans relay through hordes; gunshots and break-ins stir up sieges).
enum SoundKind : unsigned char { SOUND_MOAN = 0, SOUND_GUNSHOT = 1, SOUND_BREAK_IN = 2, SOUND_LIGHT = 3 };   // LIGHT: lit windows at night (seen, not heard)
struct SoundEvent { float X = 0, Y = 0; float Radius = 0; unsigned char Kind = SOUND_MOAN; int Source = -1; int Wave = -1; };   // Source: zombie (moan) or person (gunshot) index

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
    long ChildCareShares = 0;
    long ScavengeTrips = 0;            // Scavenging trips ended since the world was loaded
    long GroupCaches = 0;              // Groups with a cache (UseGroupCaches)
    double CacheFoodDays = 0.0;        // Food in all caches (person-days)
    double CacheDaysPerMember = 0.0;   // Supply per cache user (food, or water after the taps fail): mean over caches...
    double CacheLowestDaysPerMember = 0.0;   // ...and the lowest
    double CacheDeposited = 0.0;       // Food and water put into caches since the world was loaded (person-days)
    double ScavengeBuildingsPerTrip = 0.0, ScavengeFoodHome = 0.0;   // Their mean buildings tried / food (days) carried home
    long ThresholdHumans = 0;   // People on a shorter tick for a threshold other than zombies (peak per step; UseThresholdSteps)   // Times an adult gave a child food or water from what they carried (UseChildCare)
    long ResourceShares = 0, Thefts = 0, Desertions = 0, Abandonments = 0, ViolentBetrayals = 0, KilledByHumans = 0;
    // Deaths and the risen dead (UseDeadRise). Deaths count every death by cause; DeadRisen: corpses that rose;
    // BodiesDealtWith: corpses someone made safe; HeadKills: deaths that left nothing to rise.
    long DeathsBitten = 0, DeathsThirst = 0, DeathsHunger = 0, DeathsByHumans = 0, DeathsOther = 0;
    long DeadRisen = 0, BodiesDealtWith = 0, HeadKills = 0;
    long CorpsesPending = 0;    // Lying dead now, not yet risen
    // Zombie pressure and standing between groups (UseGroupStanding)
    double WorldPressure = 0.0;      // World term of zombie pressure (zombie strength per survivor)
    double AvgGroupPressure = 0.0, MaxGroupPressure = 0.0;   // Member-weighted mean and highest (local + world)
    long CalmGroups = 0;             // Groups below PRESSURE_CALM
    long GroupContacts = 0;          // Groups known to another group (each direction counted)
    long HostileContacts = 0, AlliedContacts = 0;   // ...of which hostile / allied
    long GroupsKnowingOthers = 0;    // Groups that know of at least one other
    long ZombiesIndoors = 0;    // Zombies inside a standing building now (risen there)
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
    double ZombieSpacing = 0;        // Mean distance from a wandering zombie to its nearest wandering neighbour (m)
    long MoansLastStep = 0;          // Moans (first or relayed) in the last step
    long FollowingSounds = 0;        // Zombies heading for a moan or gunshot they heard
    long Besieging = 0;              // Zombies at the walls of a building with people inside
    long SiegesAbandoned = 0;        // Besiegers that lost interest and wandered off (since the start)
    long GunshotsLastStep = 0, BowShotsLastStep = 0;
    long ZombiesDrawnLastStep = 0;   // Zombies that set off towards a gunshot in the last step
    long MeleeWins = 0, MeleeLosses = 0;              // Close-contact fights won / lost (bitten), since the start
    long KillsGun = 0, KillsBow = 0, KillsMelee = 0;  // Zombies put down, by weapon, since the start
    long SpearsMade = 0, BowsMade = 0, ArrowsMade = 0;   // Since the start
    long HideBreaksLastStep = 0;     // People who stopped hiding because someone walked past
    long HeardLastStep = 0, SoundReplansLastStep = 0;   // People who heard a moan/gunshot; routes re-planned around one
    long ItemsOnGround = 0, ItemsPickedLastStep = 0;    // Piles lying about; items (or part of a pile) picked up
    long HumansInWalls = 0, ZombiesInWalls = 0;   // Standing inside an outline they haven't entered (CountWallIntrusions)
    long WallStuckHumans = 0, WallStuckZombies = 0;           // Outdoors, stopped by a wall and moved under 1 m this tick
    long WallFollowingHumans = 0, WallFollowingZombies = 0;   // Walking round a building now (UseWallFollowing)
    double MeanNoiseAversion = 0.0;  // Mean over active people 13+
    double MeanNoiseAversionArmed = 0.0;   // ...over those carrying a gun
    double MeanCombatSkill = 0.0;
    double MeanFieldcraft = 0.0;       // Mean fieldcraft of those old enough (UseFieldcraft)
    double LateStageDay = 0.0;         // Days since the outbreak began in a late-stage world (0: a normal world)
    long LateCollapsed = 0;            // Zombies left out of a late-stage world as fully decayed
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

// Where a body turned since the previous snapshot (up to two corners: the first and the last), so it is drawn
// walking round buildings rather than through them. N = 0: straight from the previous position.
struct RenderVia { unsigned char N = 0; float X[2] = {}, Y[2] = {}; };
// RenderHuman/RenderZombie::Flags: what the figure is doing, for the renderer's poses.
const unsigned char RF_INSIDE = 1, RF_HIDING = 2, RF_MELEE = 4, RF_SHOOTING = 8, RF_BOW = 16, RF_STUNNED = 32, RF_BITING = 64;
// How someone looks (body, face, clothes: the renderer's avatar choice and variety), from who they are: a human's
// ID, or for a zombie the human it was (OriginalHumanID), so a zombie looks like the person it was. Not saved.
inline unsigned PersonLook(int key) {
    unsigned x = (unsigned)key * 0x9E3779B1u + 0x7F4A7C15u;
    x ^= x >> 16; x *= 0x85EBCA6Bu; x ^= x >> 13; x *= 0xC2B2AE35u; x ^= x >> 16;
    return x;
}
inline unsigned ZombieLook(int originalHumanId, int zombieId) { return PersonLook(originalHumanId >= 0 ? originalHumanId : 0x40000000 + zombieId); }

struct RenderHuman { int ID; float X, Y; float FoodDays, WaterDays; unsigned char State; float DirX, DirY; float Energy;
                     unsigned char Age, Sex, Goal, IsLeader; int HomeID;
                     int Group = -1;                           // Strongest group (SimGroup::ID), -1: none
                     unsigned char Flags = 0, MeleeType = 0;    // RF_*; hand weapon (MeleeType) for the swing
                     float FaceX = 0, FaceY = 0;               // Facing while fighting (0, 0: the way they move)
                     RenderVia Via; PersonName Name; unsigned Look = 0; };
struct RenderZombie { int ID; float X, Y; float Health; unsigned char State; float TargetX, TargetY; float Decay;  // Target valid when hunting/following
                      unsigned char Flags = 0; RenderVia Via; PersonName Name; unsigned char FormerSex = 0, FormerAge = 0;
                      unsigned Look = 0; };   // FormerSex/Age/Look: the person it was
struct RenderResource { float X, Y; unsigned char Type, Kind = 0; float Amount = 0; int ID = 0; };

// --- Player-built defences and power (SimulationEngine_Barriers.cpp, SimulationEngine_Power.cpp) ---
enum BarrierType : unsigned char {
    BARRIER_SANDBAGS = 0,   // Waist-high wall of sandbags
    BARRIER_CHAINLINK,      // Chain-link fence on posts (see-through)
    BARRIER_WOOD_FENCE,     // Board fence
    BARRIER_PALISADE,       // Sharpened logs
    BARRIER_SHEET_WALL,     // Corrugated sheet on posts, razor wire on top
    BARRIER_CONCRETE,       // Jersey barriers / concrete blocks
    BARRIER_TYPE_COUNT
};
// A barrier drawn by the player: a polyline (closed: back to the first point). Zombies can't pass an intact
// edge; pushing at it wears it down. People get through (gates, ladders).
struct SimBarrier {
    int ID = -1;
    unsigned char Type = BARRIER_CHAINLINK;
    bool Closed = false;
    std::vector<SimPoint> Points;
    std::vector<float> EdgeHealth;   // Per edge (Points[i] -> Points[i + 1], last -> first when closed); <= 0: breached
    float MaxHealth = 0;             // Per edge, when new
};
enum GeneratorSize : unsigned char { GENERATOR_PORTABLE = 0, GENERATOR_TRAILER, GENERATOR_PLANT, GENERATOR_SIZE_COUNT };
// A generator placed by the player, cabled to grid connection points (feeders or substations).
struct SimGenerator {
    int ID = -1;
    unsigned char Size = GENERATOR_TRAILER;
    float X = 0, Y = 0;
    float CapacityKW = 0;
    float LoadKW = 0;                // Demand of what it is powering now
    float FuelHours = 0;             // Left (refuel from the selection panel)
    bool Running = true;
    struct Link { int Feeder = -1; int Substation = -1; int Building = -1; float X = 0, Y = 0; };   // One of Feeder / Substation / Building; X, Y: where the cable lands
    std::vector<Link> Links;
    std::vector<int> Powered;        // Feeders it is actually powering (in link order, up to capacity)
};
// The power network (SimulationEngine_Power.cpp), fixed once the world has loaded: substations (from the pack's
// OSM power layer, or placed where the buildings are when it has none), feeder sections (stretches of street
// fed outward from a substation along the roads), street lights along them, and the OSM power lines (drawn only).
struct PowerSubstation { float X = 0, Y = 0; std::string Name; bool FromOsm = false; int Node = -1; std::vector<int> Linked; };   // Linked: substations joined by a power line
struct PowerFeeder {
    int Substation = -1;
    int Parent = -1;               // The section it is fed through (-1: straight from the substation)
    std::vector<int> Children;
    float X = 0, Y = 0;            // Middle of its streets
    float LoadKW = 0;              // Demand: buildings + street lights
    int Buildings = 0, Lights = 0;
};
struct StreetLight { float X = 0, Y = 0, Yaw = 0; int Feeder = -1; };   // Yaw: the arm points that way (radians from +x)
struct PowerLayout {
    std::vector<PowerSubstation> Substations;
    std::vector<PowerFeeder> Feeders;
    std::vector<StreetLight> Lights;
    std::vector<std::vector<SimPoint>> Lines;   // OSM power lines (lines on pylons / poles)
    bool Estimated = false;                     // No OSM substations: placed by building density
    // Feeder of each 25 m cell near a street (-1: none), for street lighting and picking.
    double CellSize = 25.0, MinX = 0, MinY = 0; int Cols = 0, Rows = 0;
    std::vector<int> CellFeeder;
    int FeederAt(double x, double y) const {
        if (Cols <= 0) return -1;
        const int cx = (int)std::floor((x - MinX) / CellSize), cy = (int)std::floor((y - MinY) / CellSize);
        if (cx < 0 || cy < 0 || cx >= Cols || cy >= Rows) return -1;
        return CellFeeder[(size_t)cy * Cols + cx];
    }
};

// A group as the UI sees it.
struct RenderGroup { int ID = -1; std::string Name; int Leader = -1; int Members = 0; float X = 0, Y = 0; float Radius = 0; bool PlayerMade = false; };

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
    // Sky for drawing day and night (UpdateAmbientLight): degrees above the horizon / clockwise from north;
    // MoonLight 0..1 (phase and height); PowerUp: street and window lights still on.
    float SunAltitudeDeg = 45.0f, SunAzimuthDeg = 180.0f, MoonAltitudeDeg = -90.0f, MoonAzimuthDeg = 0.0f, MoonLight = 0.0f;
    bool PowerUp = true;
    std::vector<RenderHuman> Humans;      // Active humans only
    std::vector<RenderZombie> Zombies;    // Active zombies only
    std::vector<RenderResource> Resources;
    std::vector<CombatLink> Links;        // Current combat pairings
    std::vector<CombatEvent> Events;      // Recent combat events (several steps' worth, tagged by step)
    // One BUILDING_* status per building (index = building index). Shared between snapshots and replaced
    // only when a status changes, so the renderer can re-upload just when the pointer changes.
    std::shared_ptr<const std::vector<unsigned char>> BuildingStatus;
    // One byte per building: BUILDING_LIGHTS_ON (lit windows) and BUILDING_POWERED. Replaced when any changes.
    std::shared_ptr<const std::vector<unsigned char>> BuildingLights;
    // One byte per power feeder (SimPowerGrid): 1 = powered (street lights on at night). Replaced when any changes.
    std::shared_ptr<const std::vector<unsigned char>> FeederPowered;
    // Player-built barriers and generators; replaced when one is added, removed, breached or repaired.
    std::shared_ptr<const std::vector<SimBarrier>> Barriers;
    std::shared_ptr<const std::vector<SimGenerator>> Generators;
    std::vector<RenderGroup> Groups;      // Active groups, for the Groups list and the map's group markers
    bool NightNow = false;                // Sun below the horizon (lights on)
};
enum BuildingLightFlags : unsigned char { BUILDING_LIGHTS_ON = 1, BUILDING_POWERED = 2 };
enum BuildingStatusCode : unsigned char { BUILDING_INTACT = 0, BUILDING_DAMAGED = 1, BUILDING_DESTROYED = 2, BUILDING_FORTIFIED = 3 };
// RenderSnapshot::BuildingStatus bytes: the code in the low 2 bits, then flags, and the fortification level in the top 4
// bits (1..15 while BUILDING_FORTIFIED: strength above normal as a share of the most it can be fortified to).
enum BuildingStatusFlags : unsigned char { BUILDING_CODE_MASK = 3, BUILDING_BARRICADED = 4, BUILDING_DOOR_BROKEN = 8, BUILDING_LEVEL_SHIFT = 4 };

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
    // Tuning (the app's Zombies / People settings): escape running speed (HumanSpeedMPS stays the base that walking
    // paces are fractions of) and siege damage. Defaults reproduce the fixed values used before.
    double HumanRunSpeedMPS = 4.0;
    double SiegeDamagePerZombiePerHour = SIEGE_DAMAGE_PER_ZOMBIE_PER_HOUR;   // Building HP per besieging zombie per sim hour (SIEGE_DAMAGE_PER_ZOMBIE_PER_HOUR)
};

struct SimResource {
    int ID; ResourceType Type; double X, Y; double Amount; bool IsActive = true;
    int CurrentTileID = -1;  // The tile which contains this resource
    unsigned char Kind = 0;  // GunType, BowType or MeleeType (weapons)
};

struct SimBuilding {
    int ID; SimPolygon geometry; BuildingType type = NONE;
    int Floors = 1;
    bool IsSecure = true; bool IsDestroyed = false;
    double Health = 1000.0; double MaxHealth = 1000.0;
    int MaxOccupants = 0;
    int CurrentOccupants = 0; int ResidentGroupID = -1;   // CurrentOccupants: people inside now (CountOccupants)
    int ResidentOccupants = 0;     // ...of whom live there or shelter there (not saved)

    // Resources in Building
    double FoodStoreDays = 0.0;
    double BottledWaterDays = 0.0;
    int GunStore = 0;
    int AmmoStore = 0;
    int BowStore = 0, ArrowStore = 0, MeleeStore = 0;   // Bows/crossbows, arrows/bolts, proper melee weapons (UseWeaponTactics)
    int Besiegers = 0;               // Zombies besieging it at the end of the last step (not saved)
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
    int CacheGroup = -1;           // The group whose cache this is (UseGroupCaches; from SimGroup::CacheBuildingID, not saved)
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

// Where a body turned during the step(s) since the last render snapshot, so the renderer can draw the path it
// took instead of a straight line through buildings (MoveWalled records them; PublishSnapshot clears them).
struct MoveTrack {
    static const int MAX = 4;
    float X[MAX] = {}, Y[MAX] = {};
    float DirX = 0, DirY = 0;     // Direction of the leg being walked
    unsigned char N = 0;
    void Clear() { N = 0; DirX = DirY = 0; }
    void Note(double x, double y, double dx, double dy);   // About to move from (x, y) along (dx, dy)
};

// Walking round a building that is in the way (UseWallFollowing, MoveWalled): which way round, and enough to know
// when the way to the target is clear again. Not saved: an episode starts afresh after loading.
struct WallFollow {
    int Building = -1;                 // The outline first met (-1: not following)
    signed char Side = 0;              // +1: wall on the left (anticlockwise round it), -1: on the right
    bool Flipped = false;              // Already turned back once (blocked both ways: give up)
    float HitDist = 0;                 // Distance to the target where it started (leave only closer than this)
    float TargetX = 0, TargetY = 0;    // The target then (one far from it starts a new episode)
    float Walked = 0, Limit = 0;       // Metres walked round so far; give up after Limit
    float LastX = 0, LastY = 0;        // Where the last follow move ended (moved elsewhere since: start afresh)
    void Stop() { Building = -1; Side = 0; Flipped = false; Walked = 0; }
};

struct Human {
    int ID = -1; bool IsActive = false;
    double X = 0, Y = 0;
    double PrevX = 0, PrevY = 0;    // Position at the start of the current tick (swept bite test)
    MoveTrack Track;                // Turns since the last render snapshot (not saved)
    int WallBuilding = -1;          // Building whose wall stopped their last move this tick (not saved)
    WallFollow Follow;              // Walking round a building in the way (not saved)
    HumanState State = STATE_UNAWARE;

    // Resource Tracking
    double FoodDays = 0.0;
    double WaterDays = 0.0;
    double TimeWithoutFood = 0.0;
    double TimeWithoutWater = 0.0;

    // Inventory Tracking
    int NumGuns = 0;
    int AmmoCount = 0;
    // Weapons and fighting (UseWeaponTactics / UseMeleeDefense / UseCombatSkill; docs/BEHAVIOR.md B.11-B.13)
    int Bows = 0, Arrows = 0;           // Bow or crossbow: silent, shorter range
    unsigned char MeleeType = 0;        // MeleeType (MELEE_SPECS): bare hands, knife, hammer, bat, spear, crowbar, machete, axe
    unsigned char GunType = 0;          // GunType of the gun carried (GUN_SPECS), if NumGuns > 0
    unsigned char BowType = 0;          // BowType (BOW_SPECS), if Bows > 0
    unsigned char CraftItem = 0;        // CraftKind being made at home, and hours put in so far
    float CraftHours = 0;
    double LastMeleeSeconds = -1e9;     // Sim time of their last melee round (drawn as a swing; not saved)
    float FaceX = 0, FaceY = 0;         // Towards the zombie they last shot at or fought (drawn; not saved)
    double LastBowSeconds = -1e9;       // Sim time of their last arrow (drawn; not saved)
    unsigned char Weapon = 0;           // WEAPON_*: what they chose to fight with this tick
    float CombatSkill = 0.0f;           // 0..1: training at the start, then grows with kills and fights survived
    float NoiseAversion = 0.0f;         // 0..1: learned reluctance to fire guns (they draw zombies)
    int ZombiesDrawn = 0;               // Zombies their last gunshots drew in, not yet noticed
    int SeenAtShot = 0;                 // Zombies in sight when they last fired
    double LastShotSeconds = -1e9;      // Sim time of their last gunshot
    // The nearest recent moan or gunshot they heard (UseHearingAvoidance): where, when, which
    float HeardX = 0, HeardY = 0;
    double HeardSeconds = -1e18;
    unsigned char HeardKind = 0;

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
    PersonName Name;                // First name, family name (shared with the family), nickname (SimNames.h)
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
    float Fieldcraft = 0.0f;        // 0..1: skill at not being noticed by zombies (UseFieldcraft)

    // Goals
    int Goal = GOAL_NONE;           // HumanGoal
    int GoalHumanID = -1;           // Family member being sought / followed
    double GoalX = 0, GoalY = 0;    // Destination for GO_HOME / SCAVENGE / GO_SHELTER
    double GoalBestDist = 1e18;     // Closest approach so far (detects being stuck on the road network)
    double GoalStuckSeconds = 0;
    double CrossCountrySeconds = 0; // > 0: head straight for the goal instead of following roads
    // The scavenging trip under way (UseScavengeRounds). Not saved: after loading, a trip carries on with an empty list.
    double ScavengeTripStart = -1;  // Sim seconds the trip began
    int ScavengeVisited[SCAVENGE_MAX_BUILDINGS] = {};   // Buildings searched (or found barred) on this trip
    int ScavengeVisitedCount = 0;
    bool ScavengeFar = false;       // A late-stage trip by someone short: ranges farther and goes on after dark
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
    std::string Name;               // Shown in the Groups list; made up when the group forms, or set by the player
    bool LeaderFixed = false;       // Leader chosen by the player: kept while they live and stay a member
    bool PlayerMade = false;        // Formed with the Group command (SimulationEngine_Command.cpp)
    double FoundedDay = 0.0;
    std::vector<int> Members;       // Rebuilt from memberships at each social update
    std::vector<int> Shelters;      // Buildings the group spreads across at night
    int LeaderID = -1;              // Elected at each social update (see ElectLeaders)
    int CacheBuildingID = -1;       // Where the group keeps its supplies (UseGroupCaches; ChooseCaches)
    int CacheUsers = 0;             // Members for whom this is their strongest group: those who use the cache (not saved)
    // Zombie pressure and what it knows of other groups (UseGroupStanding; SimulationEngine_Standing.cpp)
    double Pressure = 0.0;          // Local zombie pressure, smoothed over about 3 days (P1); the world term is added on use
    int BitesSinceUpdate = 0;       // Members bitten since the last social update (not saved)
    enum { SAW_PEOPLE = 1, SAW_COMPOUND = 2, SAW_CACHE = 4 };
    struct Contact {
        int Group = -1;             // The other group
        double FirstDay = 0, LastDay = 0;   // When first and last seen (sim days)
        float LastX = 0, LastY = 0; // Where last seen
        int MostSeen = 0;           // Most of its members seen at once
        unsigned char Saw = 0;      // SAW_* bits: what has been seen of it
        double Standing = 0.0;      // -1 hostile .. +1 allied (T1)
        long long Stamp = -1;       // Social update in which it was last handled (not saved)
    };
    std::vector<Contact> Contacts;  // Groups this one knows of (R3)
};

// Start-of-step copy of what other humans need to know about each human (read by parallel AI slices,
// which may not read other humans directly while those are being updated).
// Causes of death (SimulationEngine::KillHuman).
enum DeathCause { DEATH_BITE = 0, DEATH_THIRST, DEATH_HUNGER, DEATH_HUMAN, DEATH_OTHER };

struct HumanBrief {
    float X = 0, Y = 0;
    int FamilyID = -1;
    int TopGroup = -1;              // Group with the highest allegiance
    float TopAllegiance = 0;
    int Goal = GOAL_NONE;
    int GoalHumanID = -1;
    float SpeedFactor = 1;          // Age/injury/fatigue speed multiplier
    unsigned char Flags = 0;        // HB_* bits
    float DirX = 0, DirY = 0;       // Heading (MoveDirX/Y)
    int Shelter = -1;               // Building they are running to for shelter, if any
};
const unsigned char HB_ACTIVE = 1, HB_FEMALE = 2, HB_CHILD = 4, HB_VULNERABLE = 8, HB_HOME = 16;
const unsigned char HB_MOVING = 32;    // Outdoors, not hiding, and moved in their last tick (seen passing by)
const unsigned char HB_LEADS = 64;     // A party's natural leader: an adult (BuildHumanBriefs)

struct Zombie {
    int ID = -1; bool IsActive = false;
    double X = 0, Y = 0;
    double PrevX = 0, PrevY = 0;    // Position at the start of the current tick (swept bite test)
    MoveTrack Track;                // Turns since the last render snapshot (not saved)
    int WallBuilding = -1;          // Building whose wall stopped it last tick (not saved)
    WallFollow Follow;              // Walking round a building in the way (not saved)
    ZombieState State = Z_WANDERING;
    double OriginX = 0, OriginY = 0;
    double Degradation = 0.0; double Health = 100.0;
    int TargetHumanID = -1; int OriginalHumanID = -1;   // OriginalHumanID: who it was (-1: a zombie from the start)
    PersonName Name;                // Its name as a person (kept when someone turns)
    unsigned char FormerAge = 0, FormerSex = GENDER_MALE;
    double MoanTimer = 0.0;         // Seconds until it can moan again (counts down)
    double RoadDirX = 0; double RoadDirY = 0;   // Heading: the direction it last moved (wandering keeps it, turning slowly)
    double WaitTimer = 0.0; std::deque<SimPoint> History;
    int CurrentTileID = -1;
    double LastSeenX = 0, LastSeenY = 0;   // Target's last known position (Z_HUNTING / Z_FOLLOWING); WaitTimer = memory left
    // Heading persistence (UseZombieHeading): seconds since it last moved with a purpose (hunting or following).
    double WanderSeconds = 0.0;
    // Moans (UseMoans): last wave heard or relayed, a wave to relay at its next update (-1 none), and whether
    // the place it is following is a moan rather than a person it saw.
    int MoanWave = -1; int PendingMoanWave = -1; bool FollowingSound = false;
    // Siege drive (UseSiegeDrive): the building besieged (or last given up on), interest 0..1 (decays), and how
    // long it stays bored with that building after giving up.
    int SiegeBuilding = -1; double SiegeDrive = 0.0; double SiegeBoredSeconds = 0.0;
    int InsideBuilding = -1;        // Rose inside this standing building (UseDeadRise): moves within it and bites those inside
    double StunSeconds = 0.0;       // Knocked back in a melee fight: can't move or bite for this long
};
enum WeaponKind : unsigned char { WEAPON_NONE = 0, WEAPON_MELEE = 1, WEAPON_BOW = 2, WEAPON_GUN = 3 };
enum GunType : unsigned char { GUN_NONE = 0, GUN_HANDGUN, GUN_SHOTGUN, GUN_RIFLE, GUN_TYPE_COUNT };
enum BowType : unsigned char { BOW_NONE = 0, BOW_HOMEMADE, BOW_HUNTING, BOW_CROSSBOW, BOW_TYPE_COUNT };
enum MeleeType : unsigned char { MW_NONE = 0, MW_KNIFE, MW_HAMMER, MW_BAT, MW_SPEAR, MW_CROWBAR, MW_MACHETE, MW_AXE, MW_TYPE_COUNT };
enum CraftKind : unsigned char { CRAFT_NONE = 0, CRAFT_SPEAR, CRAFT_BOW, CRAFT_ARROWS };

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
    bool UseHearingAvoidance = true;  // People hear moans and gunshots and keep away from where they came from
    bool UseThresholdSteps = true;    // Step levels also sample people's other distance thresholds (noticing a pile, someone
                                      // passing a hiding place, family finding / keeping with each other), not only
                                      // human-zombie ones (off = those are sampled at whatever level zombies set)
    bool UseChildCare = true;         // Adults never abandon a child of their family or group they are with, and feed
                                      // them from what they carry (BEHAVIOR.md A.4)
    bool UseCalmDown = true;          // Once alarmed, only a zombie near enough to notice them (or hunting them) keeps
                                      // the alarm going; calm again, distant zombies are ignored for a while (BEHAVIOR.md A.1;
                                      // off = any zombie in sight renews the alarm)
    // Late-stage outbreak (docs/LATE-STAGE-DECISIONS.md B, C, D, F; BEHAVIOR.md A.14). Above 0: the world starts this many
    // days after the outbreak began; it is generated in that state, then settled for a day before the run. 0 = normal.
    double LateStageDays = 0.0;
    double LateSurvivorShare = -1.0;  // Overrides; -1 = from the days. Survivors, as a share of the starting population
    int LateZombies = -1;             // ...active zombies
    double LateDestroyedShare = -1.0; // ...buildings in ruins
    double LateSupplyDays = -1.0;     // ...food and water in each group cache, days per member (-1 = 5-20, varying by group)
    double LateGroupShare = -1.0;     // ...survivors in groups
    double LateSettleDays = -1;       // < 0: LATE_SETTLE_DAYS; the unreported run before a late-stage world starts
    double ZombieDecayScale = 1.0;    // Multiplies zombies' decay rate (late-stage worlds: LATE_DECAY_SCALE, about 6 months)
    bool UseSlowDecay = true;         // Zombies decay over years (8 at 20 C), frozen months barely count, and wear builds over
                                      // 20,000 km (BEHAVIOR.md A.6; off = about 60 days at 20 C, 6 months in late worlds)
    bool UseGroupStanding = true;     // Each group measures zombie pressure, learns of other groups by seeing their people,
                                      // compound or cache, and keeps a standing (-1..1) toward each; nothing acts on them yet
                                      // (BEHAVIOR.md A.16; off = none of this is tracked)
    bool UseDeadRise = true;          // Everyone carries the infection: anyone who dies with their brain intact rises 15-60
                                      // minutes later, unless someone deals with the body; bites still turn at once. A zombie
                                      // that rises indoors is inside that building (BEHAVIOR.md A.15; off = only the bitten,
                                      // the thirsty and the starving turn, at once)
    bool UseDecayWeakens = true;      // Decay also dulls zombies' sight and hearing and weakens bites and siege damage, by
                                      // (1 - decay) (BEHAVIOR.md A.6; off = decay only slows them)
    bool UseFieldcraft = true;        // People's fieldcraft skill (0-1) cuts the distance at which zombies spot them, by up to
                                      // half; it grows with time outdoors (BEHAVIOR.md A.4)
    bool UseRuins = true;             // Destroyed buildings are rubble: slow to cross, searchable at a third of the pace
                                      // (BEHAVIOR.md A.5; off = a ruin is open ground with nothing in it)
    bool UseLateScavenging = true;    // Late-stage worlds only: teams of 2-4, avoiding zombie crowds, going farther and at
                                      // night when short (BEHAVIOR.md A.14)
    bool UseGroupCaches = true;       // Each group keeps its supplies in one building (a member's home): members bring loot
                                      // there, keep 2 days on them and draw from it; rested members stock it up to 10 days per
                                      // member (BEHAVIOR.md A.8; off = everyone keeps what they find)
    bool UseScavengeTrigger = true;   // People set out to scavenge when short (under 2 days' supply, unless exhausted) or rested
                                      // (90%+) and under 4 days; supply includes their share of the base's store (BEHAVIOR.md A.3;
                                      // off = only when out of food or water with the base's store empty)
    bool UseScavengeRounds = true;    // A scavenging trip goes from building to building until they carry full loads of
                                      // food and water, or time, daylight or energy runs out (BEHAVIOR.md A.13; off = one building)
    bool UseGroundItems = true;       // People pick up what lies on the ground (and go to get what they see); the fallen drop all they carry
    bool UseWeaponCrafting = true;    // People at home make spears, bows and arrows (needs UseWeaponTactics; B.11)
    bool UseKinAlignment = true;      // Families/groups near each other head the same way: flee together, walk home behind
                                      // one adult, run for the same door (BEHAVIOR.md A.8)
    bool UseHidingPasserby = true;    // Someone hiding comes out when another person moves past within 50 m (BEHAVIOR.md B.3)
    bool UseSolidWalls = true;        // Bodies can't walk through building outlines (needs UseBuildingAccess; BEHAVIOR.md A.11)
    bool UseWallFollowing = true;     // A body that meets a building walks round it at a steady distance, then carries on
                                      // (needs UseSolidWalls; off = pushed aside and sliding along walls)
    bool UseLineOfSight = true;       // Detection needs line of sight; people take cover (off = MFC detection and fleeing)
    bool UseZombieHeading = true;     // Wandering zombies keep the direction they last moved; the habit fades over minutes (off = fixed turn per tick)
    bool UseMoans = true;             // Zombies that see someone moan; zombies that hear head that way and may relay it
    bool UseSiegeDrive = true;        // Besiegers lose interest unless stirred by noise (off = a siege lasts while the target is seen)
    bool UseSiegeCrowdDamage = true;  // Siege damage grows faster than the number of zombies at the walls (off = linear)
    double SiegeDriveHalfLifeMinutes = 30.0;   // Half-life of a besieger's interest without stimuli (UseSiegeDrive)
    bool UseWeaponTactics = true;     // Bows and melee weapons; gunshots draw zombies; people learn to keep guns for last resorts
    bool UseMeleeDefense = true;      // Close contact is a fight (weapon, age, health, skill), not a certain bite
    bool UseCombatSkill = true;       // Training and experience raise hit and melee chances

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

enum SelectableType { SEL_HUMAN, SEL_ZOMBIE, SEL_BUILDING, SEL_ROAD, SEL_RESOURCE, SEL_GROUP, SEL_BARRIER, SEL_GENERATOR, SEL_SUBSTATION };
// One editable attribute of the selected entity (SimulationEngine::GetEditFields).
struct EditField {
    enum { REAL = 0, INT = 1, BOOL = 2, CHOICE = 3 };   // CHOICE: Value is an index into Options
    std::string Key, Label; double Value = 0, Min = 0, Max = 1, Step = 1; int Kind = REAL;
    std::vector<std::string> Options;
};

struct SelectedEntity {
    SelectableType Type; int ID; double X, Y; std::string Name;
    std::map<std::string, std::string> Attributes;
    std::vector<std::pair<int, std::string>> People;   // A building: the humans inside (ID, "name, age, what they're doing")
};

typedef std::function<void(int, const std::string&)> ProgressCallback;
