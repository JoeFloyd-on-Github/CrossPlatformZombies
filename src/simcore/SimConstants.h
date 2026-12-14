#pragma once
#include <cstdint>
#include <cmath>
#include "SimVersion.h"

// Euclidean length for map distances. std::hypot guards against overflow and underflow, which map coordinates
// (metres, under 1e5) never need, and it cost ~18% of a step's CPU. Same result to the last bit or two.
inline double FastHypot(double x, double y) { return std::sqrt(x * x + y * y); }

// --- MATH & GEOMETRY ---
const double PI = 3.14159265358979323846;
const double METERS_PER_DEG_LAT = 111132.0;
constexpr double EARTH_RADIUS = 6378137.0;

// --- TILE RENDERING ---
const int TILE_SIZE = 512;
const int TILE_COLOR_DEPTH = 24;
// Colours are 0x00BBGGRR, the same layout as Win32 COLORREF.
typedef std::uint32_t COLORREF;
constexpr COLORREF RGB(int r, int g, int b) { return (COLORREF)(r & 0xFF) | ((COLORREF)(g & 0xFF) << 8) | ((COLORREF)(b & 0xFF) << 16); }
constexpr int GetRValue(COLORREF c) { return c & 0xFF; }
constexpr int GetGValue(COLORREF c) { return (c >> 8) & 0xFF; }
constexpr int GetBValue(COLORREF c) { return (c >> 16) & 0xFF; }
#define CHROMA_KEY_COLOR RGB(0, 255, 0)

// --- WORLD CACHE ---
// Bump whenever SimWorldLoader's output changes (classification, rasterising, splines, elevation sampling)
// or the cache layout changes, so stale caches are rebuilt instead of loaded.
const int WORLD_CACHE_VERSION = 7;   // 2: building height, levels, shop tag, POI kind; 3: OSM address; 4: PATH roads;
                                       // 5: untyped buildings in residential land use are apartments; 6: Untyped flag;
                                       // 7: buildings rasterised at cell centres

// --- DEFAULTS ---
const double DEFAULT_CENTER_LAT = 38.8418;
const double DEFAULT_CENTER_LON = -77.3005;
const double DEFAULT_RADIUS = 20000.0;
const int DEFAULT_HUMAN_COUNT = 100000;
const int DEFAULT_ZOMBIE_COUNT = 10;
const double DEFAULT_SIM_RATE = 60.0;   // Default Speed: simulated seconds per real second (0 = unlimited)
const double DEFAULT_GRID_RES = 10.0;

// --- FILE PATHS ---
const char* const DEFAULT_FILE_ROADS = "d:/roads.csv";
const char* const DEFAULT_FILE_ENV = "d:/env.csv";
const char* const DEFAULT_FILE_BUILD = "d:/buildings.csv";
const char* const DEFAULT_FILE_CENSUS = "d:/census_data.csv";
#define ROAD_LABEL_FONT_SIZE 32 

// --- SURVIVAL CONSTANTS (NEW) ---
const double MAX_CARRY_FOOD_DAYS = 5.0;
const double MAX_CARRY_WATER_DAYS = 5.0;
const int MAX_CARRY_GUNS = 2;
const int MAX_CARRY_AMMO = 50;

const double DEATH_DAYS_NO_WATER = 3.0;
const double DEATH_DAYS_NO_FOOD = 10.0;
const double WATER_PRESSURE_FAIL_DAY = 5.0;

// --- COLORS ---
const COLORREF CLR_WATER = RGB(135, 206, 250);
const COLORREF CLR_FOREST = RGB(34, 139, 34);
const COLORREF CLR_GRASS = RGB(200, 230, 200);
const COLORREF CLR_WETLAND = RGB(47, 79, 79);
const COLORREF CLR_SAND = RGB(240, 230, 140);
const COLORREF CLR_ROCK = RGB(169, 169, 169);
const COLORREF CLR_RESIDENTIAL = RGB(245, 245, 245);
const COLORREF CLR_COMMERCIAL = RGB(230, 230, 250);
const COLORREF CLR_INDUSTRIAL = RGB(220, 220, 220);
const COLORREF CLR_CEMETERY = RGB(143, 188, 143);
const COLORREF CLR_PARKING = RGB(230, 230, 230);

const COLORREF CLR_ROAD_INTERSTATE = RGB(255, 140, 0);
const COLORREF CLR_ROAD_TRUNK = RGB(218, 165, 32);
const COLORREF CLR_ROAD_PRIMARY = RGB(255, 215, 0);
const COLORREF CLR_ROAD_SECONDARY = RGB(169, 169, 169);
const COLORREF CLR_ROAD_TERTIARY = RGB(192, 192, 192);
const COLORREF CLR_ROAD_LOCAL = RGB(150, 150, 150);
const COLORREF CLR_ROAD_SERVICE = RGB(200, 200, 200);

#define WIDTH_ROAD_INTERSTATE 20
#define WIDTH_ROAD_TRUNK      16
#define WIDTH_ROAD_PRIMARY    14
#define WIDTH_ROAD_SECONDARY  12
#define WIDTH_ROAD_TERTIARY   10
#define WIDTH_ROAD_LOCAL      8
#define WIDTH_ROAD_SERVICE    5

const COLORREF CLR_BLD_SINGLE = RGB(210, 180, 140);
const COLORREF CLR_BLD_APT = RGB(205, 133, 63);
const COLORREF CLR_BLD_COMM = RGB(70, 130, 180);
const COLORREF CLR_BLD_IND = RGB(112, 128, 144);
const COLORREF CLR_BLD_GOV = RGB(50, 50, 50);
const COLORREF CLR_BLD_SCHOOL = RGB(230, 150, 60);
const COLORREF CLR_BLD_OUTBUILDING = RGB(225, 210, 185);
const COLORREF CLR_BLD_DEF = RGB(150, 150, 150);
const COLORREF CLR_BLD_OUTLINE = RGB(50, 50, 50);
// --- RESOURCE DETECTION CONSTANTS ---
const double MAX_RESOURCE_DETECT_OPEN_DAY = 500.0;   // Maximum detection range for resources in open areas during day
const double MAX_RESOURCE_DETECT_TREE_DAY = 100.0;   // Maximum detection range for resources in forested areas during day
const double MAX_RESOURCE_DETECT_OPEN_NIGHT = 25.0;  // Maximum detection range for resources in open areas at night
const double MAX_RESOURCE_DETECT_TREE_NIGHT = 10.0;  // Maximum detection range for resources in forested areas at night

// --- SIMULATION TIME ---
// One constant drives the clock, survival needs, movement and siege damage, so they stay consistent.
const double SIM_SECONDS_PER_STEP = 60.0;
const double SECONDS_PER_HOUR = 3600.0;
const double SECONDS_PER_DAY = 86400.0;
const double SIEGE_DAMAGE_PER_ZOMBIE_PER_HOUR = 6.0;  // Building HP lost per besieging zombie per sim hour (before floor defense)

// --- RUNTIME CONTROLS ---
const double STEP_PRESETS_SECONDS[] = { 0.5, 1.0, 5.0, 15.0, 60.0, 300.0 };  // Simulation > Time Step menu
const int STEP_PRESET_COUNT = sizeof(STEP_PRESETS_SECONDS) / sizeof(STEP_PRESETS_SECONDS[0]);
// Simulation > Speed menu: simulated time per real time (0 = unlimited). Independent of the step size,
// which only sets how finely time is sliced (accuracy).
const double SPEED_PRESETS_MULTIPLIER[] = { 1.0, 10.0, 60.0, 600.0, 0.0 };
const int SPEED_PRESET_COUNT = sizeof(SPEED_PRESETS_MULTIPLIER) / sizeof(SPEED_PRESETS_MULTIPLIER[0]);
const double SNAPSHOT_MIN_INTERVAL_SECONDS = 0.015;  // Publish render snapshots at most ~66 times a second

// --- COMBAT FOCUS (auto slow-motion) ---
const double COMBAT_FOCUS_STEP_SECONDS = 0.5;      // Step size used while combat is in the current view
const double COMBAT_FOCUS_SPEED_MULTIPLIER = 3.0;  // Speed cap (x real time) while combat is in the current view
const double COMBAT_FOCUS_HOLD_SECONDS = 2.0;      // Real seconds to stay slowed after combat leaves the view
const double COMBAT_FOCUS_MAX_VIEW_METERS = 3000.0; // Wider views are too zoomed out to follow individual fights
const size_t MAX_COMBAT_LINKS = 400;
const size_t MAX_RECENT_COMBAT_EVENTS = 4000;
const unsigned long long COMBAT_EVENT_SNAPSHOT_STEPS = 240; // How many steps of events each snapshot carries

// --- COMBAT ---
const double HUMAN_FIRE_RATE_PER_SECOND = 1.0 / 3.0; // Shots per sim-second while a zombie is in range

// --- AI: DETECTION, CHASE, FLEE ---
// Rates are per sim-second so behaviour doesn't depend on the step size.
const double HUMAN_WALK_FRACTION = 0.3;          // Roaming humans walk at 30% of HumanSpeedMPS (~1.2 m/s); fleeing is full speed
const double HUMAN_NOTICE_RATE_PER_SECOND = 0.05; // Chance per second that a human notices zombies inside their detection range
const double HUMAN_ALERT_SECONDS = 120.0;       // How long a human keeps fleeing after last seeing a zombie
const double ZOMBIE_CHASE_MEMORY_SECONDS = 90.0; // How long a zombie follows a target's last known position after losing sight
const double ZOMBIE_ARRIVE_METERS = 2.0;        // A following zombie that reaches the last known position gives up

// --- COMBAT BALANCE ---
// Untrained shooters under stress: most shots miss, and it takes several hits to put a zombie down.
const double HIT_CHANCE_NEAR = 0.50;   // Target closer than 10 m
const double HIT_CHANCE_MID = 0.25;    // 10-30 m
const double HIT_CHANCE_FAR = 0.08;    // Beyond 30 m (up to GunKillRange)
const double ZOMBIE_HIT_DAMAGE = 25.0; // Zombies have 100 HP: four hits
const double BUILDING_GUN_CHANCE = 0.05; // Fraction of buildings that start with a gun (was 10%)

// --- TERRAIN EFFORT (energy per metre relative to walking on a road) ---
const double TERRAIN_EFFORT_ROAD = 1.0;
const double TERRAIN_EFFORT_OPEN = 1.4;            // Bare ground / lawn before vegetation
const double TERRAIN_EFFORT_PER_VEGETATION = 2.0;  // Added per unit of vegetation density (dense woods ~ +1.8)
const double TERRAIN_EFFORT_WETLAND_EXTRA = 1.5;
const double TERRAIN_EFFORT_SAND_EXTRA = 0.8;
const double TERRAIN_EFFORT_ROCK_EXTRA = 0.5;
const double TERRAIN_EFFORT_PER_GRADE = 10.0;      // Effort x (1 + 10 x grade); grade comes from GridNode::Elevation
const double TERRAIN_EFFORT_WATER = 8.0;           // Swimming: the maximum
const double HUMAN_SWIM_SPEED_FRACTION = 0.25;     // Speed multiplier in water

// --- HUMAN FATIGUE ---
// Energy is a fraction of a person's daily capacity (1.0 = fully rested).
const double ENERGY_PER_ROAD_METER = 1.0 / 30000.0; // A standard person can walk ~30 km of road on a full tank
const double ENERGY_CAPACITY_STDDEV = 0.15;         // Per-person capacity varies around 1.0 (clamped 0.6 - 1.4)
const double FLEE_ENERGY_MULTIPLIER = 2.5;          // Running costs more per metre than walking the same distance
const double WANDER_ENERGY_MULTIPLIER = 0.4;        // Ambling around costs little (minimal energy use while wandering)
const double REST_START_ENERGY = 0.25;              // Stop to rest below this
const double REST_END_ENERGY = 0.90;                // Resume once recovered to this
const double REST_RECOVERY_PER_HOUR = 0.12;         // While resting (empty to full in ~8 h)
const double EXHAUSTED_FLEE_ENERGY = 0.30;          // Below this, fleeing speed falls toward walking pace

// --- ROAD FOLLOWING ---
const double ROAD_TURN_CHANCE = 0.15;               // At a fork, chance of taking a side branch instead of going straight
const int ROAD_SEARCH_RADIUS_CELLS = 30;            // Off-road humans look this far (x10 m) for a road to rejoin
const double ROAD_SEARCH_COOLDOWN_SECONDS = 600.0;  // Wait before searching again if none was found

// --- ZOMBIE DECAY ---
// Degradation runs 0 (fresh) -> 1 (collapsed). Speed falls linearly to ZOMBIE_MIN_SPEED_FRACTION.
const double ZOMBIE_DECAY_PER_DAY_AT_20C = 1.0 / 60.0; // Environmental decay at 20 C, dry: ~2 months
const double ZOMBIE_DECAY_Q10 = 2.0;                // Decay rate doubles per 10 C warmer
const double ZOMBIE_DECAY_FROZEN_FACTOR = 0.05;     // At or below 0 C decay nearly stops
const double ZOMBIE_DECAY_WET_BONUS = 1.0;          // Fully wet doubles the decay rate
const double ZOMBIE_WEAR_PER_METER = 1.0 / 2000000.0; // Mechanical wear per metre (x terrain effort): ~2000 km of road
// Slow decay (UseSlowDecay, GROUP-POLITICS-DECISIONS.md Y): zombies last years. Full decay in 8 years at 20 C dry, so about
// 4 years in a hot, humid climate, 8-10 around Fairfax and about 30 in the subarctic, where frozen months count for little.
const double SLOW_DECAY_PER_DAY_AT_20C = 1.0 / (8.0 * 365.0);
const double SLOW_DECAY_FROZEN_FACTOR = 0.01;       // At or below 0 C
const double SLOW_WEAR_PER_METER = 1.0 / 20000000.0; // ~20,000 km of road

// --- THE DEAD RISE (UseDeadRise) ---
const double DEAD_RISE_MIN_MINUTES = 15.0, DEAD_RISE_MAX_MINUTES = 60.0;   // Corpses rise this long after death (bites: at once)
const double HEAD_KILL_CHANCE_GUN = 1.0 / 3.0;      // A person shot dead by a person: the brain is destroyed, nothing rises
const double HEAD_KILL_CHANCE_MELEE = 0.5;          // ...killed with a hand weapon
const double BODY_NOTICE_METERS = 20.0;             // Someone this near a corpse (same building, or both outdoors) deals with it...
const double BODY_DEAL_SECONDS = 60.0;              // ...in this long
const int BODY_DEAL_MIN_AGE = 16;
const double INDOOR_ZOMBIE_SEARCH_METERS = 80.0;    // A zombie that rose indoors looks for the people inside this far
const double INDOOR_ZOMBIE_EXIT_METERS = 1.5;       // ...and, with none left, is out once this near the door
const double ZOMBIE_WANDER_SPEED_FRACTION = 0.3;    // A zombie with no target shambles rather than striding
const double ZOMBIE_MIN_SPEED_FRACTION = 0.25;

// --- POPULATION ---
const double HOUSEHOLD_COUPLE_WITH_KIDS = 0.22;   // Household mix (remainder: shared adults)
const double HOUSEHOLD_COUPLE_NO_KIDS = 0.25;
const double HOUSEHOLD_SINGLE_PARENT = 0.08;
const double HOUSEHOLD_SINGLE = 0.28;
const double EMPLOYMENT_RATE = 0.75;              // Working-age adults with a job
const double STAY_AT_HOME_PARENT_RATE = 0.30;     // Couples with kids where one parent (usually the mother) stays home
const double COLLEGE_STUDENT_RATE = 0.5;          // Adults 18-22 in shared households who are at college
const double YARD_BUILDING_MAX_AREA = 300.0;      // Untyped ("yes") buildings smaller than this are treated as houses
const double COMMUTE_MAX_METERS = 15000.0;
const double SHOP_MAX_METERS = 3000.0;
const double NIGHT_SHIFT_RATE = 0.05;
const double WEEKEND_WORK_RATE = 0.15;

// --- GOALS AND MOVEMENT WITH A PURPOSE ---
const double GOAL_WALK_FRACTION = 0.38;           // Purposeful walking (~1.5 m/s) vs ambling (HUMAN_WALK_FRACTION)
const double GOAL_ARRIVE_METERS = 25.0;           // Close enough to a building/destination
const double REUNITE_METERS = 20.0;               // Family members this close have found each other
const double FOLLOW_GAP_METERS = 6.0;             // Followers keep about this far behind their leader
const double DIRECT_APPROACH_METERS = 150.0;      // Leave the roads and go straight when this close
const double GOAL_STUCK_SECONDS = 1800.0;         // Legacy (MFC) movement only: no progress for this long, go cross-country
const double FAMILY_HOME_RADIUS_METERS = 60.0;    // A family member this close to home counts as home
const double SCAVENGE_FOOD_DAYS = 1.0;            // Leave shelter to scavenge below this much food or water
const double SCAVENGE_SEARCH_METERS = 800.0;
// Scavenging rounds (UseScavengeRounds): a trip goes from building to building until they carry full loads of food and
// water (MAX_CARRY_*), then heads back. It also ends at any of the limits below. Buildings already searched on this trip
// are skipped.
const double SCAVENGE_BUILDING_SECONDS = 600.0;    // Time spent searching each building
const double SCAVENGE_NEXT_METERS = 250.0;         // The next building is looked for this far round the last one
const double SCAVENGE_TRIP_HOURS = 4.0;            // Longest trip
const double SCAVENGE_HOME_BEFORE_DUSK_HOURS = 1.0; // Head back this long before dusk
const double SCAVENGE_MIN_ENERGY = 0.4;            // Head back when energy falls below this
// What starts a trip (UseScavengeTrigger). Supply = days carried + their share of the base's store.
const double SCAVENGE_CRITICAL_DAYS = 2.0;         // Below this much food or water: go, rested or not (unless exhausted)
const double SCAVENGE_RESTED_ENERGY = REST_END_ENERGY;   // Rested: go out to top up below SCAVENGE_TOPUP_DAYS
const double SCAVENGE_TOPUP_DAYS = 4.0;            // A full load (MAX_CARRY_*) less a day's margin
// Late-stage outbreak generator (SimParams::LateStageDays; SimulationEngine_LateStage.cpp; LATE-STAGE-DECISIONS.md B-F).
// Survivors after t days: LATE_SURVIVOR_FLOOR + (1 - floor) * exp(-t / LATE_CONVERSION_DAYS).
const double LATE_SURVIVOR_FLOOR = 0.03;           // Share of the population still alive long after the outbreak
const double LATE_CONVERSION_DAYS = 3.0;           // Time constant of the first wave: most turn in the first week
const double LATE_TURN_SHARE = 0.70;               // Of the dead, the share who became zombies (the rest eaten, shot, burned)
const double LATE_TRICKLE_SHARE = 0.05;            // Of the zombies, the share who turned at any time since (survivors dying)
// Zombies destroyed by survivors since: LATE_KILLED_MAX x (1 - e^(-T / LATE_KILLED_DAYS)). Calibrated from the model:
// a late world's survivors (3%) kill about half of 1,500 zombies in 12 hours, so the decisions doc's 10-20% left
// ~10,000 zombies on the 3 km pack, and compounds fell within the day.
const double LATE_KILLED_MAX = 0.85;
const double LATE_KILLED_DAYS = 15.0;
const double LATE_DECAY_SCALE = 1.0 / 3.0;         // Without UseSlowDecay: late worlds decay a third as fast (about 6 months at 20 C)
const double LATE_MEAN_WETNESS = 0.3;              // Mean ground wetness assumed for the decay before the run
const double LATE_WANDER_METERS_PER_DAY = 2000.0;  // How far a zombie shambles in a day, for wear before the run
const double LATE_DECAY_SPREAD = 0.15;             // Each zombie's decay varies by up to this share either way
const double LATE_ZOMBIES_AT_HOMES = 0.6;          // Where zombies are: round the homes of the people they were...
const double LATE_ZOMBIES_ON_ROADS = 0.3;          // ...along roads; the rest drawn to survivors' compounds:
const double LATE_COMPOUND_ZOMBIE_MIN_M = 100.0, LATE_COMPOUND_ZOMBIE_MAX_M = 400.0;
const double LATE_GROUP_SHARE = 0.85;              // Survivors in groups (whole families); the rest alone or as a family
const int LATE_MAX_GROUP_SIZE = 60;                // Groups may grow this large in late-stage worlds (MAX_GROUP_SIZE otherwise)
const double LATE_ALLEGIANCE_MIN = 0.5, LATE_ALLEGIANCE_MAX = 0.9;
const double LATE_COMPOUND_SEARCH_M = 300.0;       // A group's cache: the roomiest intact building this near its members
const double LATE_COMPOUND_RADIUS_M = 150.0;       // More room: intact homes this near the cache
const double LATE_SUPPLY_MIN_DAYS = 5.0, LATE_SUPPLY_MAX_DAYS = 20.0;   // In each cache, days per member
const double LATE_LONER_SUPPLY_MIN_DAYS = 1.0, LATE_LONER_SUPPLY_MAX_DAYS = 5.0;   // At the home of those on their own
const double LATE_OUTSIDE_STORE_MIN = 0.05, LATE_OUTSIDE_STORE_MAX = 0.10;   // What intact buildings outside compounds kept
const double LATE_RUBBLE_STORE = 0.3;              // What ruins kept, under the rubble
const double LATE_DESTROYED_SHARE = 0.75;          // Buildings in ruins: rising to this...
const double LATE_DESTROYED_FULL_DAYS = 90.0;      // ...by this many days
const double LATE_RUIN_WEIGHT_HOME = 1.2, LATE_RUIN_WEIGHT_STURDY = 0.6;   // Homes fall most; tall or commercial ones least
const double LATE_FORTIFY_MIN = 2.0, LATE_FORTIFY_MAX = 3.0;   // Compound buildings' strength, x normal
const double LATE_INJURED_SHARE = 0.15;            // Survivors carrying an injury (health 50-90)
const double LATE_SKILL_FULL_DAYS = 90.0;          // Skills reach their late-stage level after this long
const double LATE_CARRY_MIN_DAYS = 0.5, LATE_CARRY_MAX_DAYS = 2.0;   // Food and water on them
const double LATE_MELEE_CHANCE = 0.9, LATE_BOW_CHANCE = 0.4, LATE_GUN_CHANCE = 0.25;   // Adults' kit
const int LATE_ARROWS_MIN = 6, LATE_ARROWS_MAX = 24, LATE_AMMO_MAX = 15;
const double LATE_CLEAR_COMPOUND_M = 100.0;        // No zombie starts this close to a compound building...
const double LATE_CLEAR_LONER_M = 40.0;            // ...or to a loner's home
const double LATE_SETTLE_DAYS = 0.25;              // Run before the start (not reported), so routes, sieges and shelters settle (zombies gather within ~3 h)
const double LATE_SETTLE_STEP_SECONDS = 300.0;
// Late-stage scavenging (UseLateScavenging; late-stage worlds only)
const int LATE_TEAM_MAX = 4;                       // A trip: the one who sets out and up to 3 who go with them
const double LATE_CRITICAL_SEARCH_FACTOR = 2.0;    // Short of food or water: trips range this much farther
const int LATE_AVOID_ZOMBIES = 3;                  // Skip buildings with this many zombies...
const double LATE_AVOID_METERS = 60.0;             // ...this near the door
// Fieldcraft (UseFieldcraft)
const double FIELDCRAFT_DETECT_CUT = 0.5;          // At 1, zombies spot them at half the distance
const double FIELDCRAFT_GAIN_PER_HOUR = 0.002;     // Growth outdoors, toward 1
// Ruins (UseRuins)
const double RUBBLE_SPEED_FACTOR = 1.0 / 3.0;      // Crossing rubble (route planning: ROUTE_COST_RUBBLE)
const double RUBBLE_EFFORT_FACTOR = 3.0;
const double RUBBLE_SEARCH_FACTOR = 3.0;           // Searching a ruin takes this many times as long
const double RUBBLE_ARRIVE_METERS = 3.0;           // Searchers walk right onto the rubble
// Group caches (UseGroupCaches)
const double CACHE_KEEP_DAYS = 2.0;                // In the cache, members keep this much food and water on them; the rest goes in
const double CACHE_RATION_DAYS = 3.0;              // Below this per user the cache is rationed...
const double CACHE_RATION_KEEP_DAYS = 1.0;         // ...and members draw only this much
const double CACHE_FETCH_DAYS = 0.5;               // Members sheltering elsewhere fetch from the cache when down to this
const double CACHE_TARGET_DAYS = 10.0;             // Rested members scavenge until the cache holds this per user
const double CACHE_VISIT_SECONDS = 120.0;          // Time spent in the cache putting things in or taking them out
const double CACHE_MAX_METERS = 2000.0;            // Too far from someone's base to walk to: they don't use it
const double SCAVENGE_QUIET_SECONDS = 1800.0;      // Topping up waits until no zombie has been seen for this long, and none is
                                                   // in sight from home within the zombie sight range (SimConfig::ZombieDetect_Open)
const int SCAVENGE_MAX_BUILDINGS = 12;             // Most buildings searched on one trip
const double DUSK_HOUR = 19.0, DAWN_HOUR = 7.0;   // Night shelter period

// --- SHELTER ---
const double SHELTER_DETECT_FACTOR = 0.2;         // Zombies detect sheltered humans at this fraction of normal range
const double SHELTER_ALERT_METERS = 15.0;         // Sheltered humans only react to zombies this close (at the door)
const double SIEGE_RANGE_METERS = 15.0;           // A zombie this close to someone sheltering indoors besieges the building
                                                   // (or one stopped by the wall of the building they're in: UseSolidWalls)
// Solid walls (SimulationEngine_Walls.cpp)
const double WALL_PROBE_METERS = 2.0;              // Moves are checked against building outlines every this many metres
const double TRACK_TURN_COS = 0.94;                // A turn sharper than ~20 degrees is kept for drawing the path
const double TRACK_MIN_LEG_METERS = 2.0;           // ...unless it is within this of the last turn kept
const double WALL_STUCK_SECONDS = 20.0;            // Stopped dead by a wall this long: re-plan the route
const double WALL_REPEL_METERS = 3.0;              // Buildings not being entered push bodies away within this distance...
const double WALL_REPEL_STRENGTH = 0.6;            // ...with strength * (1/d - 1/range) added to the unit direction
const double WALL_REPEL_MIN_METERS = 0.25;         // (d is not taken below this)
// Wall following (UseWallFollowing): a body that meets a building walks round it, the shorter way, keeping this far
// from the wall, until the line to where it was going is clear and it is closer than where it started.
const double WALL_FOLLOW_CLEARANCE = 0.8;          // Metres kept from the wall
const double WALL_FOLLOW_STEP = 0.5;               // Sub-step while following (corners become arcs)
const double WALL_FOLLOW_SEARCH = 3.0;             // The wall is followed while within this (farther: lost, carry on)
const double WALL_FOLLOW_LOOKAHEAD = 12.0;         // The way ahead must be clear this far (or to the target) to leave
const double WALL_FOLLOW_PROGRESS = 0.5;           // ...and the target this much closer than where following began
const double WALL_FOLLOW_VIRTUAL_TARGET = 50.0;    // Moves with only a direction (fleeing, wandering) aim this far ahead
const double WALL_FOLLOW_TURN_COS = 0.5;           // Such a move turning more than 60 degrees from that aim starts afresh
const double WALL_FOLLOW_LIMIT_FACTOR = 1.5;       // Give up after this many times the outline's perimeter...
const double WALL_FOLLOW_LIMIT_EXTRA = 30.0;       // ...plus this (then the stuck / re-plan logic takes over),
const double WALL_FOLLOW_LIMIT_MAX = 600.0;        // ...plus each further building in the way, up to this
const double WALL_FOLLOW_ARRIVE_METERS = 1.5;      // A waypoint is passed once this close (walls may push the body off it)
const int SHELTER_CAPACITY_HOUSE = 10;            // People a group packs into one house / apartment building at night
const int SHELTER_CAPACITY_APARTMENT = 40;

// --- PROTECTION ---
const double PROTECT_RADIUS_METERS = 50.0;        // Look out for vulnerable family/group members this close
const double PROTECT_MIN_ALLEGIANCE = 0.2;        // Group members below this abandon others instead of protecting them
const int CHILD_AGE = 13, ELDERLY_AGE = 70;

// --- GROUPS AND ALLEGIANCE ---
const int MAX_GROUPS_PER_HUMAN = 4;
const int MAX_GROUP_SIZE = 40;
const double SOCIAL_UPDATE_SECONDS = 600.0;       // Group/sharing/betrayal pass runs every 10 sim-minutes
const double GROUP_FORM_DWELL_SECONDS = 4.0 * 3600.0; // Unrelated people sharing a place this long form or join a group
const double GROUP_NEAR_METERS = 100.0;           // "With the group": another member within this distance
const double GROUP_JOIN_ALLEGIANCE = 0.05;
const double ALLEGIANCE_GROWTH_PER_DAY = 0.6;     // Waxing: fast while together (limited by free capacity)
const double ALLEGIANCE_HALF_LIFE_DAYS = 3.0;     // Waning: slow when apart...
const double ALLEGIANCE_TENURE_SCALE_DAYS = 2.0;  // ...and slower the longer you've been with the group...
const double FIRST_GROUP_HALF_LIFE_BONUS = 2.0;   // ...and slower still for your first group
const double GROUP_LEAVE_ALLEGIANCE = 0.03;

// --- SHARING ---
const double SHARE_NEED_FOOD_DAYS = 1.0, SHARE_NEED_WATER_DAYS = 1.0;
const double SHARE_SPARE_FOOD_DAYS = 2.5, SHARE_SPARE_WATER_DAYS = 2.5;
const int SHARE_NEED_AMMO = 6, SHARE_SPARE_AMMO = 20;
// Child care (UseChildCare): an adult (18+) with a child of their family or group gives food and water from whatever
// they carry when the child runs low: up to CHILD_SHARE_FRACTION of their own (keeping CHILD_DONOR_KEEP_DAYS),
// enough to bring the child to CHILD_FEED_TARGET_DAYS. Group members do it at least this often.
const double CHILD_FEED_BELOW_DAYS = 1.0, CHILD_FEED_TARGET_DAYS = 2.0;
const double CHILD_SHARE_FRACTION = 0.5, CHILD_DONOR_KEEP_DAYS = 0.1;
const double CHILD_CARE_WILLINGNESS = 0.9;
const double CHILD_PROTECT_PREFERENCE = 0.5;   // A child counts as this much nearer when choosing whom to protect

// --- BETRAYAL ---
const double BETRAYAL_RATE_PER_DAY = 0.15;        // Base rate for a disloyal, low-allegiance member (scaled down by loyalty/allegiance)
const double BETRAYAL_DESPERATION_MULTIPLIER = 4.0; // Out of food/water or injured
const double BETRAYAL_VIOLENCE_SHARE = 0.10;      // Fraction of betrayals that turn violent (armed, desperate, low allegiance)
const double BETRAYAL_DESPERATE_SUPPLY_DAYS = 1.0;  // Carrying less than this much food or water counts as desperate
const double BETRAYAL_VIOLENCE_MAX_ALLEGIANCE = 0.3; // Only members this weakly attached will shoot
const double BETRAYAL_VIOLENCE_CALM_FACTOR = 0.25;  // Violence share is scaled by this when the betrayer is not desperate
const double BETRAYAL_DESERT_CHANCE = 0.5;        // Betrayer leaves the group afterwards
const double BETRAYAL_VICTIM_ALLEGIANCE_FACTOR = 0.5;
const double BETRAYAL_WITNESS_PENALTY = 0.05;

// --- ROUTING (road graph + A*) ---
const double ROUTE_SNAP_METERS = 400.0;           // Join/leave the road network within this distance, else go cross-country
const double ROUTE_REPLAN_METERS = 75.0;          // Re-plan when the goal has moved this far (or 20% of the remaining distance)
const double ROUTE_REPLAN_COOLDOWN_SECONDS = 60.0;
const int ROUTE_MAX_EXPANSIONS = 400000;          // A* search budget per route
const double ROUTE_DETOUR_FACTOR = 3.0;           // A road route this many times longer than the straight line...
const double ROUTE_DETOUR_MAX_STRAIGHT_METERS = 2000.0; // ...to a goal this close: go cross-country instead
const double ROUTE_FAIL_CROSSCOUNTRY_SECONDS = 3600.0;  // No road route: head straight for the goal this long

// --- SUB-STEPPING ---
// Adaptive per-entity time steps (see SimulationEngine::RunAdaptive). Each entity's step is the longest
// one in which it provably cannot meet the other kind, given the worst-case closing speed.
const double FINE_STEP_SECONDS = 0.5;             // Step for entities that could come into contact (bite/gun range)
const double AWARE_STEP_SECONDS = 5.0;            // Step for entities that could come within detection range
const double SYNC_INTERVAL_SECONDS = 10.0;        // Step levels are re-assigned at least this often (shorter = smaller safety margin, fewer fine entities)
const double ADAPTIVE_SPEED_MARGIN = 1.1;         // Safety factor on the human + zombie top speeds
const double ADAPTIVE_FIELD_CELL_METERS = 100.0;
// Thresholds sampled by the step levels besides human-zombie ones (UseThresholdSteps). For a disc of radius R and a
// closing speed v, ticks of THRESHOLD_SAMPLE_FACTOR * R / v put a sample inside the disc on every path that passes
// within half of R of its centre (sqrt(3): the chord at half the radius).
const double THRESHOLD_SAMPLE_FACTOR = 1.7320508;
const double ITEM_FIELD_CELL_METERS = 25.0;        // Distance fields for piles and hiding people (finer: their ranges are short)
const int HUMAN_UPDATE_CHUNK = 32;                 // Humans per work item in the parallel update (~10 us each near zombies)
const int ZOMBIE_UPDATE_CHUNK = 4;                 // Zombies per work item (~60 us each with line of sight)
const int PARALLEL_MIN_ITEMS_PER_SLICE = 256;      // Smaller batches run on fewer threads (waking the pool costs ~10 us/thread)  // Distance-field cell for the whole-step near/far test

// --- GROUP LEADERS ---
const double ESCORT_JOIN_METERS = 100.0;          // Members this close to a leader setting off to scavenge may escort them
const double GROUP_TRAVEL_JOIN_METERS = 150.0;    // Members this close to a leader heading to the same shelter travel with them

// --- FORTIFICATION ---
const double FORTIFY_HP_PER_PERSON_HOUR = 25.0;   // Each sheltering person (13+) reinforces/repairs their building
const double FORTIFY_MAX_FACTOR = 3.0;            // Up to this multiple of the building's normal strength
const int FORTIFY_MAX_WORKERS = 10;

// --- KNOWLEDGE ---
const double COMMS_FAIL_DAYS = 1.5;               // Phones work this long after the start; then only sight and last-known positions
const double SIGHT_RANGE_DAY_METERS = 300.0;
const double SIGHT_RANGE_NIGHT_METERS = 50.0;

// --- ZOMBIE PRESSURE, KNOWLEDGE OF OTHER GROUPS AND STANDING (UseGroupStanding; docs/GROUP-POLITICS-DECISIONS.md P1, P2,
// R3, T1; SimulationEngine_Standing.cpp). Measured at each social update; nothing acts on them yet.
// Pressure: per member and interval, the share who saw a zombie + the share inside a besieged building + bites per member
// per day x PRESSURE_BITE_WEIGHT, smoothed over PRESSURE_SMOOTH_DAYS. 1 = everyone sees zombies all the time.
const double PRESSURE_SMOOTH_DAYS = 3.0;
const double PRESSURE_SIEGE_WEIGHT = 1.0;
const double PRESSURE_BITE_WEIGHT = 5.0;        // One bite a day in a group of 10 adds 0.5
const double WORLD_PRESSURE_MAX = 0.1;          // World term: this x zombie strength / (zombie strength + survivors)
const double PRESSURE_CALM = 0.1;               // A group below this (local + world) counts as calm
// Standing of one group toward another: -1 hostile .. +1 allied; drifts back toward 0.
const double STANDING_DRIFT_DAYS = 21.0;        // e-folding time of the drift
const double STANDING_SHARED_DANGER_PER_DAY = 0.3;   // While a member in sight of the other group also sees zombies
const double STANDING_HELP = 0.15;              // One of theirs put down a zombie that was after one of ours
const double STANDING_THEFT = -0.2;             // One of theirs robbed one of ours
const double STANDING_WOUNDING = -0.35;
const double STANDING_KILLING = -0.6;
const double STANDING_TRESPASS = -0.05;         // Seen heading to scavenge our cache or a shelter (per social update; claimed
                                                // zones come with territory, step 4)
const double STANDING_HOSTILE = -0.3, STANDING_ALLIED = 0.3;   // Thresholds for the stats
const int GROUP_SIGHT_CHECKS = 8;               // Line-of-sight tests per member per social update


// --- REGION-PACK DATA (SimulationEngine_Data.cpp) ---
// Stocks at real points of interest (days of food/water for one person; guns and rounds).
const double POI_GROCERY_FOOD_DAYS = 3000.0, POI_GROCERY_WATER_DAYS = 2000.0;
const double POI_CONVENIENCE_FOOD_DAYS = 300.0, POI_CONVENIENCE_WATER_DAYS = 400.0;   // Also fuel stations
const double POI_PHARMACY_FOOD_DAYS = 60.0, POI_PHARMACY_WATER_DAYS = 200.0;
const double POI_HOSPITAL_FOOD_DAYS = 300.0, POI_HOSPITAL_WATER_DAYS = 600.0;
const double POI_FIRE_WATER_DAYS = 300.0;
const int POI_POLICE_GUNS = 15, POI_POLICE_AMMO = 600;
const int POI_GUN_SHOP_GUNS = 40, POI_GUN_SHOP_AMMO = 2000;
const double POI_SNAP_METERS = 40.0;                // A POI point attaches to a building within this distance
const double METERS_PER_FLOOR = 3.2;
const double FLOOR_AREA_PER_HOUSEHOLD = 90.0;       // m^2 of apartment floor per household
const double STRENGTH_PER_EXTRA_FLOOR = 0.25;       // Building HP x (1 + this x (floors - 1)), capped
const double STRENGTH_MAX_FACTOR = 4.0;

// --- HOMES AND ADDRESSES (SimulationEngine_Homes.cpp) ---
const double HOUSE_DUPLEX_MIN_AREA = 250.0;         // A house this big (m^2 footprint) holds 2 households, else 1
const int APARTMENT_DEFAULT_FLOORS = 3;             // When OSM has no levels/height
const double HOME_OVERFLOW_MAX_METERS = 3000.0;     // Census units with no room in their block go to homes this close
const double DOOR_INSET_METERS = 1.5;               // Door / home points sit this far inside the footprint (walls protect)
const double DOOR_ROAD_SEARCH_METERS = 300.0;       // A building's door faces the nearest road within this distance
const double ADDRESS_ROAD_SEARCH_METERS = 400.0;    // Generated addresses use the nearest named road within this distance
const double ADDRESS_METERS_PER_NUMBER_PAIR = 2.5;  // Generated house numbers: +2 per this many metres along the road
const int ADDRESS_FIRST_NUMBER = 100;

// --- ROUTING ON THE COST GRID (SimulationEngine_Routing.cpp) ---
// Walking cost per metre relative to a street; the grid also folds in slope (TERRAIN_EFFORT_PER_GRADE).
// Off-road cells use GetTerrainEffort (open ground ~1.4, forest up to ~3.2, wetland/sand/rock more).
const double ROUTE_COST_PATH = 1.15;               // Footways, paths, tracks
const double ROUTE_COST_RUBBLE = 3.0;              // A destroyed building can be crossed, slowly
const double ROUTE_COST_OWN_BUILDING = 2.0;        // Leaving/entering the start or goal building
const double ROUTE_GRID_DIRECT_MAX_METERS = 1500.0;  // Also try a direct off-road plan for trips up to this long
const double ROUTE_GRID_WINDOW_MARGIN_METERS = 300.0; // Grid searches stay inside the start/goal box plus this margin
const int ROUTE_GRID_MAX_WINDOW_CELLS = 400;       // ...and at most this many cells a side
const int ROUTE_GRID_MAX_EXPANSIONS = 120000;      // Per grid search
const int ROUTE_ACCESS_CANDIDATES = 4;             // Road nodes considered for joining / leaving the network
const double ROUTE_STUCK_SECONDS = 300.0;          // No progress for this long: re-plan around the obstacle
const double ROUTE_LOCAL_REPLAN_METERS = 200.0;    // A local re-plan aims this far along the route
const long long ROUTE_PLAN_BUDGET_PER_STEP = 3000000;   // Search expansions per step, all people together (spreads the start-up burst)

// --- GETTING HOME FROM WORK AND SCHOOL ---
const double SCHOOL_END_HOUR = 15.0;               // Under-10s wait for a parent until school lets out
const double CLASSMATE_GATHER_METERS = 80.0;       // Waiting children this close form walking groups
const double CLASSMATE_BEARING_DEGREES = 35.0;     // ...with those whose homes lie in about the same direction
const double CLASSMATE_PEEL_OFF_METERS = 150.0;    // A child following a classmate goes alone this close to home
const double OUTING_NEAR_METERS = 50.0;            // "Still at work/school": within this of the building

// --- COVER AND CONCEALMENT (SimulationEngine_Cover.cpp) ---
const double SIGHT_EYE_HEIGHT_METERS = 1.7;        // Terrain blocks sight below the line between eye heights
const double SIGHT_FOREST_COST = 3.0;              // A metre of dense forest counts as this many metres of sight range
const double SIGHT_SAMPLE_METERS = 10.0;           // Sight lines are tested once per 10 m cell
// Sight mask (UseSightMask)
const int SIGHT_MASK_DIRS = 16;                    // Compass sectors per cell
const int SIGHT_MASK_RAYS = 3;                     // Rays per sector (centre and +-1/3 sector); the shortest wins
const int SIGHT_MASK_CHUNK_CELLS = 100;            // 1 km chunks of 10 m cells, built on first use
// Light (UseLight): how far a person can be made out
const double LIGHT_TWILIGHT_SUN_DEG = -6.0;        // Civil twilight: full daylight range fades to night below this
const double LIGHT_DAY_SIGHT_METERS = 1e9;         // Daylight: only the configured ranges limit sight
const double LIGHT_SUNSET_SIGHT_METERS = 500.0;    // Sun on the horizon; fades (geometrically) to the night range at -6 deg
const double LIGHT_STARLIGHT_SIGHT_METERS = 12.0;  // Moonless, clear night
const double LIGHT_FULL_MOON_SIGHT_METERS = 80.0;  // Full moon high in a clear sky
const double LIGHT_RAIN_FACTOR = 0.4;              // Overcast and rain cut natural light at night
const double LIGHT_STREET_SIGHT_METERS = 60.0;     // Under street lighting (road cells) while the power is on
const double LIGHT_COMMERCIAL_SIGHT_METERS = 45.0; // Lit commercial / industrial / parking areas while the power is on
const double POWER_FAIL_DAYS = 3.0;                // Grid power (street lights) fails this long after the outbreak

// --- Power network, generators and lit homes (SimulationEngine_Power.cpp) ---
const double POWER_UPDATE_SECONDS = 60.0;          // Power flow, lit homes and what the lights draw: once a sim minute
const double FEEDER_SECTION_METERS = 400.0;        // A feeder section spans this much road distance from its substation
const double FEEDER_CELL_METERS = 150.0;            // ...and split by map cells this size, so a section is a few streets
const double SUBSTATION_ESTIMATE_CELL_METERS = 2500.0;   // No OSM substations: one per this square of town
const int SUBSTATION_ESTIMATE_MIN_BUILDINGS = 40;  // ...that has at least this many buildings
const double SUBSTATION_LINE_SNAP_METERS = 200.0;  // A power line ending this close to a substation joins it
const double STREET_LIGHT_SPACING_METERS = 40.0;   // Along every street
const double STREET_LIGHT_OFFSET_METERS = 5.5;     // From the road's centre line
const double STREET_LIGHT_KW = 0.15;
const double HOME_LOAD_KW = 1.2;                   // Average demand per household
const double OTHER_LOAD_KW_PER_M2 = 0.01;          // Shops, offices, schools...
const double OTHER_LOAD_MAX_KW = 60.0;
const double GENERATOR_CAPACITY_KW[3] = { 8.0, 250.0, 3000.0 };    // Portable, trailer-mounted, power plant
const double GENERATOR_FUEL_HOURS[3] = { 10.0, 48.0, 240.0 };     // Running flat out on a full tank
const double GENERATOR_MIN_FUEL_FRACTION = 0.25;   // Fuel burn at no load, as a share of full-load burn
const double GENERATOR_NOISE_METERS[3] = { 150.0, 250.0, 400.0 }; // Zombies hear a running generator this far off
const double CABLE_CONNECT_METERS = 40.0;          // A cable must end this close to a powered street or substation
const double LIT_HOME_ATTRACT_METERS = 350.0;      // Wandering zombies see lit windows at night this far off
const double LIGHT_ATTRACT_FOLLOW_SECONDS = 600.0; // ...and head there for this long
const double LIT_HOME_ON_SHARE = 0.75;             // Share of occupied, powered homes that put lights on at night
const double LIGHTS_OFF_ZOMBIE_METERS = 200.0;     // Occupants who know of zombies this close turn the lights off
const double LIGHTS_OFF_AVERSION = 0.5;            // ...as do people who have learned that noise draws zombies (NoiseAversion)

// --- Player-built barriers (SimulationEngine_Barriers.cpp) ---
const double BARRIER_PANEL_METERS = 3.0;           // Barrier outlines are split into panels this long, each worn down on its own
const double BARRIER_PANEL_HP[6] = { 500.0, 150.0, 200.0, 400.0, 300.0, 2000.0 };   // BarrierType order
const bool BARRIER_OPAQUE[6] = { false, false, true, true, true, false };           // Blocks sight (sandbags and jersey barriers are low)
const double BARRIER_DAMAGE_PER_ZOMBIE_PER_HOUR = 20.0;  // A zombie pushing at a panel it can't get past
const double BARRIER_KEEP_OFF_METERS = 0.3;        // Zombies stopped this far short of a panel
const int SIGHT_CHECKS_PER_ZOMBIE = 4;             // Nearest candidates a zombie tests for line of sight per step
const int SIGHT_CHECKS_PER_HUMAN = 3;              // Nearest zombies a person tests for line of sight per step
const double HIDE_DETECT_FACTOR = 0.5;             // Someone keeping still in cover is spotted only within this share of the range
const double EVADE_TOO_CLOSE_METERS = 20.0;        // A zombie this close (or hunting you) leaves only running
const double EVADE_SEARCH_METERS = 35.0;           // Hiding spots are looked for this far around
const double EVADE_BUILDING_METERS = 60.0;         // Doors of standing buildings this close are an option
const double EVADE_FLEE_COST_METERS = 150.0;       // Fleeing is costed like walking this far (x closeness)
const double EVADE_BUILDING_PREFERENCE = 0.8;      // Walls beat bushes: building option cost x this
const double EVADE_VISIBLE_CELL_COST = 4.0;        // Cover-aware evasion: cells a zombie can see cost this much more
const double EVADE_MOVE_SPEED_FRACTION = 0.5;      // Moving to cover: between walking and sprinting
const double EVADE_ENERGY_MULTIPLIER = 1.5;
const double EVADE_REDECIDE_SECONDS = 30.0;       // After choosing to run, reconsider cover only this often
const double NOTICE_CLOSE_METERS = 50.0;           // Line-of-sight mode: a zombie this close is noticed faster:
                                                   //   rate x (1 + (50 / distance)^2), i.e. ~2x at 50 m, ~7x at 20 m, ~26x at 10 m
const double NOTICE_HUNTED_METERS = 30.0;          // A zombie hunting you this close is always noticed (you hear it)
const double HIDE_MAX_SECONDS = 600.0;             // After hiding this long with no zombie closing in, people move on...
const double MOVE_ON_SECONDS = 600.0;              // ...and for this long ignore zombies too far away to notice them
const double MOVE_ON_IGNORE_FRACTION = 0.5;        //    (farther than this share of the zombie detection range)

// --- BUILDING ACCESS (SimulationEngine_Access.cpp) ---
// Residents always get into their own home; other houses (and apartment buildings) are open to outsiders with
// this chance (fixed per building at the start). Retail and office buildings are open until barricaded; then
// only the barricading family / group gets in. Walls protect only people who have actually entered.
const double HOUSE_OPEN_TO_OUTSIDERS_CHANCE = 0.10;
const double DOOR_ENTER_METERS = 1.5;              // This close to a door/home point: step inside (if allowed)
const double BREAK_IN_SECONDS = 120.0;             // Forcing a locked door takes this long at the door
const double BREAK_IN_DAMAGE_FRACTION = 0.35;      // ...and costs the building this share of its normal strength
const double BREAK_IN_SAFE_METERS = 80.0;          // Only tried when no zombie seen is closer than this
const int BREAK_IN_MIN_AGE = 14;                   // Younger children don't force doors
const double BREAK_IN_COST_METERS = 150.0;         // Forcing a door is weighed like this much extra exposure (a last resort)
const double BROKEN_DOOR_SIEGE_FACTOR = 3.0;       // Zombies batter a building with a broken door this much faster
const double BROKEN_DOOR_DETECT_FACTOR = 0.6;      // ...and notice people inside at this share of their range (vs SHELTER_DETECT_FACTOR)
const double BARRICADE_PERSON_MINUTES = 60.0;      // Person-minutes of sheltering for a family/group to barricade a business
const double FLEE_SHELTER_SEARCH_METERS = 120.0;   // People running from zombies look for a way in this far around
const double FLEE_SHELTER_RECHECK_SECONDS = 10.0;  // ...this often
// Order of preference when fleeing: own home / group shelter within FLEE_HOME_PREFER_METERS, then an open building
// within FLEE_OPEN_SEARCH_METERS, and only then forcing a locked door - and that only while a zombie is between
// BREAK_IN_SAFE_METERS and FLEE_FORCE_DANGER_METERS away (real danger, but time to work the door).
const double SCAVENGE_FORCE_AFTER_DAYS = 0.5;     // Scavengers force locked doors only after this long without food or water
const double FLEE_HOME_PREFER_METERS = 400.0;
const double FLEE_OPEN_SEARCH_METERS = 200.0;
const double FLEE_FORCE_DANGER_METERS = 200.0;
const double HIDE_SIGHTING_WINDOW_SECONDS = 900.0; // People hide only if they've seen a zombie within this time
// Hearing (UseHearingAvoidance): people hear moans within MOAN_HEAR_METERS and gunshots as far as the gun carries
// (GUN_SPECS HearMeters) and remember the nearest recent one for HEARD_MEMORY_SECONDS. A route planned in that time
// costs up to 1 + HEARD_ROUTE_COST times more within HEARD_AVOID_METERS of the sound (most at the source, less as
// the memory fades); a route already under way that passes that close is planned again. Walking without a route
// (along roads, drifting) and fleeing turn away from the sound's direction, more the nearer and fresher it is.
const double HEARD_MEMORY_SECONDS = 900.0;
const double HEARD_AVOID_METERS = 150.0;
const double HEARD_ROUTE_COST = 8.0;
const double HEARD_STEER_METERS = 400.0;            // Turning away fades to nothing at this distance from the sound
const double HEARD_ROAD_TURN_WEIGHT = 1.5;          // Walking the roads: score lost by a branch leading straight at it
const double HEARD_SAME_METERS = 50.0;              // A sound this close to the remembered one is the same danger (no re-plan)
const double HIDE_PASSERBY_METERS = 50.0;
// Drawing (PublishSnapshot): a melee round or shot this recently (or in the last step) is drawn as one.
const double RENDER_ACTION_SECONDS = 4.0;
const double RENDER_BITE_METERS = 2.5;              // A hunting zombie this close to its target is drawn lunging          // Someone moving past this close ends hiding (UseHidingPasserby)

// --- CROWD DYNAMICS (SimulationEngine_Crowd.cpp) ---
// Bodies don't overlap outdoors: after each tick's movement, people and zombies closer than these are pushed apart.
// (Indoors floor space isn't modelled, so people inside buildings are left alone.)
const double SEPARATION_HUMAN_METERS = 0.6;        // Centre-to-centre minimum, person-person
const double SEPARATION_ZOMBIE_METERS = 0.7;       // zombie-zombie
const double SEPARATION_MIXED_METERS = 0.65;       // person-zombie (bites reach 1 m, so contact still bites)
const double SEPARATION_MAX_PUSH_METERS = 0.5;     // Largest correction per tick
const double ZOMBIE_OCC_CELL_METERS = 8.0;          // Finest cell of the zombie linear quadtree (nearest-first searches out to 500 m)
const double HUMAN_NEAR_CELL_METERS = 32.0;          // Cell of the fine human grid for short social queries (20-80 m)
const double SEPARATION_CELL_METERS = 8.0;           // Grid cell for overlap checks (the grid is dense over the occupied area, so not too small)
const int SEPARATION_MAX_NEIGHBOURS = 16;
const double SEPARATION_INTERVAL_SECONDS = 2.0;    // Overlaps are resolved at most this often (sim time; fine ticks are 0.5 s)
const double FLEE_EDGE_METERS = 50.0;              // Fleeing this close to the map edge: run along it, not into it          // Overlaps handled per body per tick (bounds the cost of dense piles)
// Wandering zombies: a correlated random walk with a gentle push away from zombies nearby, so a crowd spreads out
// like a diffusing gas instead of drifting as a clump.
const double ZOMBIE_WANDER_TURN_SD = 0.5;          // Heading change per step (radians, normal)
const double ZOMBIE_SPREAD_METERS = 12.0;          // Zombies closer than this push each other apart...
const double ZOMBIE_SPREAD_WEIGHT = 1.5;           // ...this strongly (relative to the random heading)

// --- ZOMBIE HEADING, MOANS AND SIEGES (docs/BEHAVIOR.md B.2, B.7-B.9) ---
// Heading (UseZombieHeading): the wandering heading turns as a random walk in angle, so a 60 s step turns as much
// as 120 half-second ticks. Right after a purposeful move (hunting, following) the turning is cut to the floor
// share, and the habit of going straight fades over ZOMBIE_HEADING_PERSIST_SECONDS.
const double ZOMBIE_TURN_RATE = 0.025;              // rad^2 per second once the habit has gone (SD 0.5 rad per 10 s)
const double ZOMBIE_TURN_FLOOR = 0.05;              // Share of that rate just after a purposeful move
const double ZOMBIE_HEADING_PERSIST_SECONDS = 600.0;
// Moans (UseMoans): a zombie that sees someone (not hiding, not sheltered) moans every MOAN_INTERVAL_SECONDS.
// Zombies within earshot head for the sound and relay it with MOAN_RELAY_CHANCE (once per wave), so a moan
// spreads through a horde one hop per tick.
const double MOAN_INTERVAL_SECONDS = 20.0;          // Also the shortest gap between two moans (first or relayed) of one zombie
const double MOAN_HEAR_METERS = 200.0;
const double MOAN_RELAY_CHANCE = 0.5;
const double MOAN_FOLLOW_SECONDS = 150.0;           // How long a hearer heads for the moan (about its hearing range at full speed)
// Sieges (UseSiegeDrive): a besieger's interest starts at 1 and halves every SimParams::SiegeDriveHalfLifeMinutes;
// it gives up at SIEGE_QUIT_RATE_PER_SECOND x (1 - interest). Gunshots and break-ins within earshot reset it to 1
// (moans don't: hunting zombies nearby would keep every siege going).
const double SIEGE_QUIT_RATE_PER_SECOND = 1.0 / 600.0;
const double SIEGE_BORED_SECONDS = 3600.0;          // After giving up, its people don't draw this zombie back for this long (unless a noise does)
const double GUNSHOT_HEAR_METERS = 600.0;             // Gunshots carry far (zombies come; sieges stir)
const double BREAK_IN_HEAR_METERS = 80.0;
// Siege damage (UseSiegeCrowdDamage): per hour, SIEGE_DAMAGE_PER_ZOMBIE_PER_HOUR x n^SIEGE_CROWD_EXPONENT, with n
// at most one zombie per SIEGE_WALL_METERS_PER_ZOMBIE of the building's outline (2 zombies: 2.6x one, 3: 4.7x).
const double SIEGE_CROWD_EXPONENT = 1.4;
const double SIEGE_WALL_METERS_PER_ZOMBIE = 1.5;

// --- WEAPONS, NOISE AND COMBAT SKILL (docs/BEHAVIOR.md B.11-B.13) ---
// Guns are loud: with UseWeaponTactics a gunshot draws zombies within GUNSHOT_HEAR_METERS that aren't busy with
// someone else, and the shooter learns from the zombies it drew (NoiseAversion). People keep guns for when they are
// badly outnumbered, use bows and crossbows (silent) where they can, and hand weapons up close.
const double GUNSHOT_FOLLOW_SECONDS = 400.0;        // How long a zombie heads for a gunshot (about its hearing range at full speed)
// Weapon types (indexed by GunType / BowType / MeleeType in SimTypes.h). Guns and ammunition can only be owned or
// found; bows, arrows and spears can also be made at home (UseWeaponCrafting). Ammunition is counted as rounds of
// whatever the person's gun takes.
struct GunSpec { const char* Name; double Range, RateFactor, HitNear, HitMid, HitFar, Damage, HearMeters; };
const GunSpec GUN_SPECS[] = {
    // Name             range  rate  hit x (under 10 m / 10-30 m / beyond)  damage  heard within
    { "None",            0.0,  0.0,  0.0, 0.0, 0.0,   0.0,   0.0 },
    { "Handgun",        40.0,  1.0,  1.0, 0.9, 0.6,  25.0, 600.0 },
    { "Shotgun",        30.0,  0.6,  1.5, 1.2, 0.3,  50.0, 700.0 },
    { "Hunting rifle",  60.0,  0.6,  1.0, 1.5, 2.5,  50.0, 900.0 },   // Range capped by SimConfig::GunKillRange
};
struct BowSpec { const char* Name; double Range, RatePerSecond, HitFactor, Damage; };
const BowSpec BOW_SPECS[] = {
    // Name             range  shots/s  hit x gun's  damage
    { "None",            0.0,  0.0,   0.0,  0.0 },
    { "Homemade bow",   20.0,  0.12,  0.6, 40.0 },
    { "Hunting bow",    30.0,  0.15,  0.8, 50.0 },
    { "Crossbow",       40.0,  0.08,  1.0, 70.0 },   // Slow to reload, accurate, hits hard
};
struct MeleeSpec { const char* Name; double Factor; };   // Factor: the weapon part of melee strength (axe = 1)
const MeleeSpec MELEE_SPECS[] = {
    { "Bare hands", 0.15 }, { "Kitchen knife", 0.45 }, { "Hammer", 0.55 }, { "Baseball bat", 0.6 },
    { "Homemade spear", 0.75 }, { "Crowbar", 0.85 }, { "Machete", 0.95 }, { "Axe", 1.0 },
};
const double BOW_RANGE_METERS = 40.0;               // Longest bow range (crossbow); per type in BOW_SPECS
const double ARROW_RECOVER_CHANCE = 0.5;            // Share of arrows picked up again
const int MAX_CARRY_ARROWS = 24;
// Things on the ground (UseGroundItems; SimulationEngine_Items.cpp).
const double PICKUP_METERS = 2.5;                  // Within this, people outdoors take what they want from a pile
const double ITEM_NOTICE_METERS_DAY = 40.0;        // Calm people outdoors see a pile they want this far away and go to get it...
const double ITEM_NOTICE_METERS_NIGHT = 10.0;      // ...at night
const double ITEM_INDEX_CELL_METERS = 50.0;        // Cells of the index of piles (sized to the notice range)
const double DROP_GUN_ROUNDS = 50.0;               // Defaults for things dropped from the map's menu: rounds with a gun (as MFC)...
const double DROP_AMMO_ROUNDS = 50.0;              // ...a box of ammunition...
const double DROP_BOW_ARROWS = 12.0;               // ...arrows with a bow, and a bundle of arrows...
const double DROP_SUPPLY_DAYS = 5.0;               // ...person-days of water or food (as MFC)
const int LAST_RESORT_ZOMBIES = 4;                  // This many zombies within LAST_RESORT_METERS: noise no longer matters
const double LAST_RESORT_METERS = 25.0;
const double LESSON_WINDOW_SECONDS = 600.0;         // Zombies arriving this soon after a gunshot teach the shooter
const double LEARN_PER_ZOMBIE_DRAWN = 0.15;         // Aversion gained: 1 - exp(-0.15 x zombies drawn) of what is left to learn
const double FAMILY_SHARE_PER_UPDATE = 0.5;         // Each social update, aversion moves this share toward the family's/group's most wary member
const double NEWS_SHARE_PER_DAY = 2.0;              // While phones work: aversion moves toward 1 at this rate x the share who have learned (> 0.5)
// Spawn and stores
const double PROPER_MELEE_ADULT_CHANCE = 0.2;       // Adults who start with an axe, machete, crowbar... (everyone 13+ has something improvised)
const double HOME_BOW_CHANCE = 0.04, HOME_MELEE_CHANCE = 0.3;
const int HOME_ARROWS = 12;
const int POI_GUN_SHOP_BOWS = 10, POI_GUN_SHOP_ARROWS = 300;   // Gun shops stand in for sporting goods
const int POI_FIRE_MELEE = 6;                       // Axes and pry bars at fire stations
const double HOME_CROSSBOW_SHARE = 0.3;             // Bows found in homes: crossbows, the rest hunting bows
// Making weapons at home (UseWeaponCrafting): people 16+ at home and calm work on one item at a time, faster with
// skill (x (1 + skill)). A spear first if all they have is a knife, hammer or bat; then a bow if they have none
// and either fear gunfire (NoiseAversion >= CRAFT_BOW_AVERSION) or have no gun; then arrows up to MAX_CARRY_ARROWS.
const double CRAFT_SPEAR_HOURS = 1.5, CRAFT_BOW_HOURS = 8.0, CRAFT_ARROW_HOURS = 0.75;
const double CRAFT_BOW_AVERSION = 0.2;
const double CRAFT_BOW_KNOWHOW_SHARE = 0.25;        // Adults who know how to make a working bow (fixed per person)
const int CRAFT_MIN_AGE = 16;
// Melee: a fight at contact. A defender's strength A = weapon x age x health x energy x (1 + 2 skill); against n
// zombies in contact a round is won with A x MELEE_WIN_K / (A x MELEE_WIN_K + n^2): a fit 18-50 adult with a proper
// weapon wins 90% against one, 69% against two, 50% against three. A won round puts the zombie down with
// MELEE_KILL_BASE x weapon x (1 + skill), otherwise knocks it back for MELEE_STUN_SECONDS. A lost round is a bite.
const double MELEE_WIN_K = 9.0;
const double MELEE_CONTACT_METERS = 2.0;            // Zombies this close (at their nearest this tick) join the fight
const double MELEE_WEAPON_IMPROVISED = 0.6;         // Weapon factor without UseWeaponTactics (whatever is at hand)
const double MELEE_KILL_BASE = 0.4;
const double MELEE_STUN_SECONDS = 3.0;
const double MELEE_PRIME_MIN_AGE = 18.0, MELEE_PRIME_MAX_AGE = 50.0;
const double MELEE_YOUTH_LOSS_PER_YEAR = 0.08;      // Below 18: strength x (1 - 0.08 per year), at least 0.2
const double MELEE_AGE_LOSS_PER_YEAR = 0.02;        // Above 50: strength x (1 - 0.02 per year), at least 0.2
const double MELEE_STAND_METERS = 8.0;              // Stand and fight with a hand weapon (protecting someone, or too tired to run) when zombies are this close
// Skill (UseCombatSkill): trained people (service, police, hunters) start at 0.5-0.9, others at 0-0.15; each kill adds
// SKILL_PER_KILL and each melee round won SKILL_PER_MELEE_WIN of what is left. Hit chances x (1 + skill).
const double TRAINED_ADULT_CHANCE = 0.08;
const double SKILL_PER_KILL = 0.05, SKILL_PER_MELEE_WIN = 0.03;
// Families and groups move together: companions are family members, and members of their strongest group if
// loyal enough (PROTECT_MIN_ALLEGIANCE), within these distances.
const double TRAVEL_COMPANION_METERS = 30.0;       // Travelling to the same home/shelter: keep together
const double TRAVEL_LEAD_METERS = 6.0;             // Someone this far ahead of the companions' centre waits
const double TRAVEL_CATCH_UP = 1.3;                // ...someone this far behind walks this much faster
const double FLEE_COMPANION_METERS = 25.0;         // Fleeing: keep with companions this close...
const double KIN_ALIGN_WEIGHT = 1.0;               // ...and steer this much toward their mean heading (UseKinAlignment)
const double FLEE_REGROUP_METERS = 8.0;            // ...steering back towards them when more than this from their centre
