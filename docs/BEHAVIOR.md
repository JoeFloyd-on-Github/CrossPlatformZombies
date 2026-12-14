# Human and zombie behaviour: current model and requested changes

Status: **reference + open issues**, 2026-12-08.
- Part A describes what the engine does today (simcore, default settings).
- Part B lists the behaviour changes requested on 2026-12-08. Each has what the code did, why it fell short, a
  design and its status: B.2, B.7–B.9 and B.11–B.13 are built; the rest are open.

Keep this file current: when a behaviour changes, update Part A; when a Part B item is done, mark it and describe it
in Part A.

**Design reference.** The aim is people and zombies that behave the way Max Brooks's *The Zombie Survival Guide*
describes. Its themes:
- noise draws the dead from far around;
- quiet weapons (bows, crossbows, hand weapons) beat loud ones for everyday use, and guns are kept for emergencies;
- fitness, training and experience decide who survives a fight;
- a besieged house can hold out;
- people learn which tactics work.

Where the model departs from the book, say so here.

Related documents:
- `BEHAVIOR-MODEL.md`: proposed individual/group model (traits, leaders, orders, events). That is a separate
  proposal and is not implemented.
- `ARCHITECTURE.md` §11–§13: building access, cover, crowd dynamics, efficiency and scaling, with measured results.
- `ISSUES.md`: open issues of all kinds.
- MFC original: `~/GitHub/MFCApplication_Zombies/current_work.md`.

Line references are to `src/simcore/` as of commit `ad0781b`.

---

## Part A. Current behaviour

### A.1 Time and space
- **Tuning** (app: Tuning > Zombie / People Behaviour): zombie walking speed, sight (open, woods) and siege damage
  per zombie-hour; people's sight of zombies (open/woods, day/night) and running speed when escaping (fleeing,
  taking cover, running for shelter; walking paces don't change). Defaults are the values described here.
- **Ticks.** A sim step (often 60 s) is split into adaptive ticks. People and zombies near each other move every
  0.5 s ("fine"). Those within reach of a contact soon move every 5 s ("aware"). Everyone else moves on coarse or
  far ticks. A 60 s step has about 139 ticks. Each tick runs four phases in order: humans, zombies, body
  separation, combat (`RunPhases`, `RunAdaptive` in `SimulationEngine_Core.cpp`).
  - **Why:** an event at a distance threshold must not fall between two samples. A tick is the longest that
    cannot step over the threshold at the pair's top closing speed: (distance - range) / closing speed. The
    behaviour models still decide what happens there; nothing is precomputed.
  - **Other thresholds** (`UseThresholdSteps`, off with `--no-threshold-steps` or `--legacy`): the levels also
    sample people's thresholds that don't involve zombies. A person who could reach one during the step leaves
    the whole-step set, and each 10 s interval gives them the longest level whose tick is at most
    sqrt(3) x range / closing speed (`THRESHOLD_SAMPLE_FACTOR`: every path passing within half the range gets
    a sample inside it):
    - a pile they could notice (40 m by day, 10 m at night; the pile is still, so only their speed counts);
    - someone hiding (50 m; the passer-by may be running), for the hider and those who could pass;
    - the family member they are looking for (20 m; both moving), who joins the shorter ticks too;
    - family heading home together (30 m), only near the crossing: well inside or far apart needs no more.
    Calm people are taken at their purposeful walk with catching up (about 2.2 m/s with the margin), alarmed
    ones at full speed. Piles and hiders use 25 m distance fields (`m_FieldItems`, `m_FieldHide`). zsim CSV:
    `threshold_h`, people on a shorter tick for one of these (peak per step).
    Measured (3 km Fairfax, 10,000 people, 300 zombies, 1 day, 60 s steps, four runs each): infected 415, 447,
    255, 188 with it, 195, 351, 458, 300 without (both means 326); steps about 7% slower (404 vs 378 ms).
    Up to ~230 people at a time are on a shorter tick for one of these thresholds.
- **World grid.** The world is 10 m cells (`DEFAULT_GRID_RES`). Each cell records its road, land cover, water,
  elevation and the building that owns it (`GridNode::BuildingRefID`). Building footprints are rasterised onto
  these cells. The full polygon (`SimBuilding::geometry`) is kept but only used for drawing and doors.
- **Routing.** A cost grid on the same 10 m cells treats roads as cheap, terrain at its effort and building and
  water cells as blocked. Routes are planned in two levels: grid A* near the ends, the road graph in between
  (`SimulationEngine_Routing.cpp`). The start and goal buildings can be crossed, and destroyed buildings count as
  rubble.

### A.2 People: needs and survival
- **Food and water** are counted in days, and both fall by one per sim day (`UpdateHumanSlice`,
  `SimulationEngine_Entities.cpp:93`). A person with no water for 3 days, or no food for 10, dies **and turns into
  a zombie** (`DEATH_DAYS_NO_WATER`, `DEATH_DAYS_NO_FOOD`): at once, or 15-60 minutes later with `UseDeadRise` (A.15). The conversion happens in `Step`
  (`SimulationEngine_Core.cpp:415`).
- **Carrying limits** are 5 days of food, 5 days of water, 2 guns and 50 rounds (`MAX_CARRY_*`). Anyone standing
  in a building they are inside tops up from its stores to these limits, guns and ammo included. Until day 5
  (`WATER_PRESSURE_FAIL_DAY`) taps work and water is unlimited indoors; after that, only bottled water.
- **Supplies at spawn.** People who start at home start with 0 days carried; others start with up to 0.5 days.
  Homes hold random food and water stores. 5% of buildings start with a gun (`BUILDING_GUN_CHANCE`). Police
  stations and gun shops (OSM POIs) hold 15 guns and 600 rounds, and 40 guns and 2000 rounds.
- **Health.** `HealthHP` (0–100) is changed only by betrayal violence. A person killed that way rises like any other dead person
  (A.15), unless shot in the head; without `UseDeadRise` they stay dead. Health also slows people (`HumanSpeedFactor`) and marks them as vulnerable below 60.
- **Weather.** NOAA climate normals drive daily temperature, rain and wetness (`SimWeather.cpp`). Weather affects
  zombie decay (A.6) and, with `--light`, sight. **It has no effect on people.**
- **Energy.** Moving costs energy per metre, scaled by terrain effort; running costs 2.5×. People rest below
  `REST_START_ENERGY` and recover at rest or indoors.

### A.3 People: goals (calm behaviour, `PursueGoal`)
- **At home** (`GOAL_AT_HOME`): stay inside and recover. A person at home leaves only:
  - to escort a group leader who sets off to scavenge;
  - to fetch a missing family member, while phones work (`CommsUp`);
  - to scavenge, **only by day, at age 13 or over**, when one of these holds (`UseScavengeTrigger`, off with
    `--no-scavenge-trigger` or `--legacy`):
    - **Short:** supply under 2 days (`SCAVENGE_CRITICAL_DAYS`), rested or not, unless exhausted (energy under
      25%, `REST_START_ENERGY`);
    - **Rested** (energy at least 90%, `SCAVENGE_RESTED_ENERGY`) and supply under 4 days (`SCAVENGE_TOPUP_DAYS`:
      a full load less a day's margin, so someone back from a full trip doesn't set out again at once). Only when
      it's quiet:
      - no zombie seen in the last 30 minutes (`SCAVENGE_QUIET_SECONDS`, their own sightings while out);
      - and none in sight from where they are within the zombie sight range (300 m by default; Tuning), since
        such a zombie could spot them.
    - With a group cache (A.8), the supply also counts their share of it, and the target is 10 days instead of 4.
    - *Supply* is the days of food (and of water, once the taps fail on day 5) that they carry, plus their share
      of the base's store: the store divided by the residents inside.
    - Without the trigger (MFC rule): only with less than 1 day of food (or of water after day 5), and only if the
      base's store of what they lack is empty (`SCAVENGE_FOOD_DAYS`).
- **Scavenge** (`GOAL_SCAVENGE`): pick a random building within 800 m (`SCAVENGE_SEARCH_METERS`), using up to 25
  random probes. Skip barricaded buildings, and locked homes unless desperate (half a day without food or water).
  Walk in through the door. What the building holds is taken up to the carrying limits: food and water up to
  5 days each (`MAX_CARRY_*`), guns, ammunition, bows, arrows and hand weapons if it happens to have them.
  - **Rounds** (`UseScavengeRounds`, off with `--no-scavenge-rounds` or `--legacy`):
    - A trip tries to come back with full loads of food and water.
    - Each building is searched for 10 minutes (`SCAVENGE_BUILDING_SECONDS`). Then they go on to the next building:
      - It must be one they haven't tried on this trip, within 800 m of their base, and one they may enter. They
        force a locked home only when desperate, as before.
      - First choice: the nearest such building within 250 m (`SCAVENGE_NEXT_METERS`, 40 random probes).
      - Failing that: the nearest such shop, workplace or school, since most homes are locked.
      - A barricaded building is passed over in the same way.
    - They head home at once when full. Otherwise they head home when any of these happens:
      - the trip has lasted 4 hours (`SCAVENGE_TRIP_HOURS`);
      - it is an hour before dusk (`SCAVENGE_HOME_BEFORE_DUSK_HOURS`);
      - their energy falls below 40% (`SCAVENGE_MIN_ENERGY`);
      - they have tried 12 buildings (`SCAVENGE_MAX_BUILDINGS`);
      - no further building is found.
    - The list of buildings tried isn't saved.
    - The stats pane's Scavenging Trips row (zsim `scavenge_trips`, `scavenge_buildings_per_trip`,
      `scavenge_food_home`) counts finished trips, with the mean number of buildings tried on each and the food carried home.
  - **Without rounds** (the MFC behaviour): they stay up to 30 minutes, or until they carry 2.5 days of food and of
    water, then go home, even when the building held little or nothing.
- **Go home / to shelter**: walk the route home, join a group leader heading to the same shelter, keep pace with
  family. At the door: enter.
- **Commute and school** (`SimulationEngine_Population.cpp`, `OutingKind`): on day 0, adults go to work (LODES
  jobs) and children to school. When the outbreak starts, adults head home. Young children wait at school to be
  collected (`GOAL_WAIT`). After school ends they walk home with classmates going the same way.
- **Follow / find family**: children follow the adult who reached them. Adults look for missing family where they
  were last known to be.
- **Night**: `AssignNightShelters` (`SimulationEngine_Social.cpp:234`) sets each person's base to their home or to
  their group's shelter.

### A.4 People: reacting to zombies
- **Seeing.** Each person looks at the 32 nearest zombies within detection range: 500 m in the open by day, 25 m
  at night, less in forest. With line of sight, only the nearest few are checked
  (`SIGHT_CHECKS_PER_HUMAN`), and only zombies actually visible count.
- **Noticing.** A person who isn't already alert notices visible zombies at 0.05 per second, faster when they are
  close. A zombie hunting the person within 30 m is always noticed. Noticing sets `RefugeTimer` to 120 s
  (`HUMAN_ALERT_SECONDS`), and the person stays alert ("panicked", shown as Alarmed) while it runs.
- **Calming down** (`UseCalmDown`, off with `--no-calm-down` or `--legacy`):
  - Once alert, a person's alarm is renewed only by a threat: a zombie in sight close enough to notice them (half
    the zombie sight range, 150 m by default; `MOVE_ON_IGNORE_FRACTION`), or one hunting them.
  - Zombies merely in sight farther off let the 120 s run out. The person then goes back to their goal and, for
    10 minutes (`MOVE_ON_SECONDS`, as after hiding), ignores zombies too far off to notice them.
  - Without this, any zombie in sight renewed the alarm, so people fled for as long as one was visible, often
    for hours once zombies were about.
- **Sheltered** people (inside an intact building, at home or waiting) ignore zombies more than 15 m away and stay
  put. Armed sheltered people shoot.
- **Fight.** An armed person (gun and ammo) fights if a noticed zombie is within gun range (60 m), or within
  120 m while protecting someone. Fighting sets `STATE_COMBAT`, and only people in that state shoot.
- **Protect.** Alert people look after vulnerable kin or group members within `PROTECT_RADIUS_METERS`: they run
  at that person's pace and steer toward them. Members with low allegiance abandon them instead.
  - **Children** (`UseChildCare`, off with `--no-child-care` or `--legacy`): an adult (18+) with a child of their
    family or group never abandons them, whatever their allegiance, and looks after a child before anyone else
    (a child counts as half as far away, `CHILD_PROTECT_PREFERENCE`).
- **Evade** (line-of-sight mode, `SimulationEngine_Cover.cpp:52`). Options are costed as "metres of exposure":
  - **Freeze**, if already out of sight. This costs nothing.
  - **Move to cover**: a concealed spot 10–35 m away that isn't closer to the zombies.
  - **Get into a building**: a door within 60 m that the person may enter; forcing a lock only with the zombies more
    than 80 m away.
  - **Run.** A zombie within 20 m, or one hunting this person, leaves only running.
- **Hiding.** A hide lasts up to `HIDE_MAX_SECONDS` (600 s). It ends early if:
  - the hiding place becomes visible;
  - no zombie has been seen for 15 minutes (`HIDE_SIGHTING_WINDOW_SECONDS`);
  - the person stops being alert;
  - someone else walks past within 50 m (`UseHidingPasserby`, `HIDE_PASSERBY_METERS`): another person outdoors,
    not hiding, who moved in their last tick (`HB_MOVING` in the brief). If they can be out and about, so can the
    one hiding, who comes out at once and moves on (zsim `hide_breaks`).

  After a hide ends, the person moves on for 600 s, ignoring zombies farther than half the zombie detection range.
- **Run to shelter** (building access): run to the nearest door they may use, away from the zombies (`FindShelter`,
  `RunToShelter`).
- **Flee.** Otherwise the person runs directly away from the zombies in sight, weighted by closeness, slowing as
  energy runs out, with family and group (`FleeTogether`). With `UseKinAlignment` they also steer toward the
  mean heading of companions within 25 m who are moving (adults count double), so a family runs one way instead
  of scattering. With `UseHearingAvoidance` they turn away from a moan or gunshot heard recently (A.10). Walls
  stop and deflect the run (A.11); cornered against one, they run along it.

### A.5 Buildings
- **Access** (`SimulationEngine_Access.cpp`):
  - People may always enter their own home.
  - Other homes are locked and must be forced: 120 s at the door, costing 35% of the building's strength.
  - Shops, offices and schools are open until a family or group barricades them.
  - `IsInside(h)` is true only for a person who went in through the door and is still standing in that building's
    cells (or, with solid walls, its outline). Walls protect only those people.
- **Occupants** (`CountOccupants`, every step): the people inside each building, and how many of them live or
  shelter there. The building panel shows them with the siege (zombies at the walls) and the stores of guns, ammo,
  bows, arrows and hand weapons, and refreshes once a second while the building is selected.
- **Strength.**
  - `MaxHealth = 1000 + 5 × width`.
  - People 13 and over who are sheltering inside repair and reinforce it at 25 HP per person-hour, up to 10
    workers, up to 3× normal strength (`FortifyShelters`).
- **Siege damage** (`UpdateBuildings`, `SimulationEngine_Combat.cpp`), once per step:
  - The besiegers of a building are the zombies in `Z_WAITING` at it (`Zombie::SiegeBuilding`).
  - With `UseSiegeCrowdDamage` (default), n besiegers do 6 HP per hour × n^1.4
    (`SIEGE_CROWD_EXPONENT`). Two zombies do 2.6× the damage of one, three 4.7×, ten 25×. n is capped at one
    zombie per 1.5 m of the building's outline (`SIEGE_WALL_METERS_PER_ZOMBIE`). Off: 6 HP per hour × n.
  - The damage is multiplied by a floors factor (1/floors; 0.2 above 5 floors) and by 3 if the door is broken.
  - At 0 HP the building is destroyed and the people inside can be bitten.

### A.6 Zombies
- **Detect.** A zombie looks for the nearest visible person within 300 m (100 m in forest):
  - It checks the nearest 4 by line of sight.
  - People sheltering indoors are seen at 0.2 of that range, or 0.6 behind a broken door.
  - People hiding are seen at 0.5 of that range.
- **Hunt.** The zombie heads straight for the person it sees (`Z_HUNTING`) and remembers the last seen position
  for 90 s (`Z_FOLLOWING`).
- **Besiege.** If the target is sheltering indoors and the zombie is within 15 m, the zombie stays at the walls
  (`Z_WAITING`, `SiegeBuilding` = that building).
  - With `UseSiegeDrive` (default), its interest (`SiegeDrive`) starts at 1 and halves every 30 minutes
    (`SimParams::SiegeDriveHalfLifeMinutes`, zsim `--siege-half-life`). Each second it gives up with probability
    (1 − interest) / 600 s (`SIEGE_QUIT_RATE_PER_SECOND`). Seeing the people inside no longer renews the siege.
  - Gunshots within 400 m and doors forced within 80 m reset the interest to 1 (A.10). Moans do not.
  - A zombie that gives up walks off, heading away from the building. For an hour (`SIEGE_BORED_SECONDS`) the
    people in that building don't draw it back, unless it hears a gunshot or a break-in. A person who comes out is
    seen and hunted as usual.
  - Off (MFC behaviour): the siege lasts as long as the zombie still detects its target from the door.
- **Wander** (`ZombieWander`, `SimulationEngine_Crowd.cpp`): it walks at 0.3 of its speed and keeps a heading
  (`RoadDirX/Y`).
  - With `UseZombieHeading` (default), the heading is the direction it last moved. Hunting and following update
    it, so after a chase or a moan it keeps going the same way.
  - The heading turns as a random walk in angle at `ZOMBIE_TURN_RATE` (0.025 rad² per second, SD 0.5 rad per
    10 s), so it is the same whatever the tick length.
  - Right after a purposeful move, turning is cut to 5% of that rate. The habit fades with time spent wandering
    (`WanderSeconds`), as e^(−t / 10 min).
  - At the map edge the heading is reflected.
  - Off: a fixed random turn of SD 0.5 rad per tick, whatever its length. Without crowd dynamics, a random jitter.
  - With crowd dynamics, zombies within 12 m push the heading away from them.
- **Decay.** Decay runs faster when warm (Q10), almost stops when frozen, and runs faster when wet. Wear grows
  with distance and terrain. At degradation 1 the zombie collapses.
  - With `UseSlowDecay` (default; `--no-slow-decay`), zombies last years: full decay takes 8 years at a constant 20 °C
    when dry (`SLOW_DECAY_PER_DAY_AT_20C`), frozen hours count 1% (`SLOW_DECAY_FROZEN_FACTOR`), and wear is full
    after 20,000 km (`SLOW_WEAR_PER_METER`). That is about 4 years in a hot, humid climate, 8-10 around Fairfax and
    about 30 in the subarctic. One rate for every world: late worlds no longer use `LATE_DECAY_SCALE`.
  - Off: full decay in about 60 days at 20 °C and wear over 2,000 km; late worlds decay a third as fast.
- **Risen indoors** (`UseDeadRise`, A.15): a zombie that rose inside a standing building (`InsideBuilding`) moves
  within its walls, hunts the people inside it (within 80 m) and can bite them. With nobody left inside, it walks to
  the door and steps out. People in a building with a zombie inside are not sheltered from it.
- **Moans** (`UseMoans`, default on):
  - A zombie that sees someone moans at most every 20 s (`MOAN_INTERVAL_SECONDS`). The person must be out in the
    open: not hiding, and not sheltered (besiegers are quiet). Each first moan starts a new wave.
  - Zombies within 200 m (`MOAN_HEAR_METERS`) that aren't hunting or besieging and haven't heard this wave head
    for the moan (`Z_FOLLOWING`, `FollowingMoan`) for up to 150 s. They switch only if the new moan is nearer
    than where they are already heading.
  - Each hearer relays the wave with probability 0.5 at its next update, from its own position, if its own
    20-second gap allows. The relay decision is a hash of zombie and wave.
  - A moan therefore spreads hop by hop through any horde denser than about two zombies per 200 m disc. It stops
    when the zombies stop seeing the person.

### A.7 Combat (`ResolveCombat`, `SimulationEngine_Combat.cpp`; weapons in `SimulationEngine_Weapons.cpp`)
- **Weapons a person can have** (types in `GUN_SPECS`, `BOW_SPECS`, `MELEE_SPECS`, `SimConstants.h`):

  | Gun | Range | Fire rate | Hit chance × (under 10 m / 10–30 m / beyond) | Damage | Heard within |
  |---|---|---|---|---|---|
  | Handgun | 40 m | 1.0× | 1.0 / 0.9 / 0.6 | 25 | 600 m |
  | Shotgun | 30 m | 0.6× | 1.5 / 1.2 / 0.3 | 50 | 700 m |
  | Hunting rifle | 60 m | 0.6× | 1.0 / 1.5 / 2.5 | 50 | 900 m |

  | Bow | Range | Shots per second | Hit chance × a gun's | Damage |
  |---|---|---|---|---|
  | Homemade bow | 20 m | 0.12 | 0.6 | 40 |
  | Hunting bow | 30 m | 0.15 | 0.8 | 50 |
  | Crossbow | 40 m | 0.08 | 1.0 | 70 |

  Hand weapons (melee weapon factor): bare hands 0.15, kitchen knife 0.45, hammer 0.55, baseball bat 0.6,
  homemade spear 0.75, crowbar 0.85, machete 0.95, axe 1.0. Everyone 13+ starts with a knife, hammer or bat; 20%
  of adults with a crowbar, machete or axe.

  Ammunition is counted in rounds for whatever gun the person carries. Without `UseWeaponTactics` every gun is
  the original one (range `GunKillRange`, 25 damage, heard 600 m) and every hand weapon counts as improvised.
- **Guns and ammunition can only be owned or found**: in homes' stores, police stations and gun shops (and
  passed between family members). What kind of gun is found depends on the place (police: mostly handguns and
  shotguns; homes: half handguns). Bows, arrows and good hand weapons are found the same way:
  - homes: 4% have a bow (30% of them crossbows) and 12 arrows, 30% a proper hand weapon;
  - gun shops, standing in for sporting goods: 10 bows (half crossbows) and 300 arrows;
  - fire stations: 6 axes and crowbars.

  A real bow replaces a homemade one. Weapons also lie on the ground where people died or where they were put
  down from the map, and people pick them up (A.13).
- **Making weapons** (`UseWeaponCrafting`, `Craft`): people 16 and over staying at home, calm and not resting,
  who know what is out there (have seen a zombie, or heard of the noise lesson), make one item at a time, faster
  with skill (× (1 + skill)):
  - a spear (1.5 h), if all they have is a knife, hammer or bat;
  - a bow (8 h), if they have none and either fear gunfire (`NoiseAversion` ≥ 0.2) or have no gun; only a quarter
    of adults know how (and anyone with skill ≥ 0.5);
  - arrows (45 min each) up to 24, once they have a bow.

  zsim reports `spears_made`, `bows_made` and `arrows_made`.
- **Choosing a weapon** (`ChooseWeapon`, each human update, once a zombie is noticed):
  - **A gun** if the person's fixed *boldness* (0..1, a hash of their index) is at least their `NoiseAversion`,
    or if they are badly outnumbered: 4 or more zombies within 25 m, seen or not (`LAST_RESORT_ZOMBIES`). At first
    aversion is 0, so everyone with a gun uses it, as they would against any other threat.
  - **Otherwise a bow**, if they have one and arrows.
  - **Sheltering at home**, they shoot only at a siege, and prefer the bow to thin it out silently. A gun is used
    then only by people who haven't learned to fear the noise, or when the building is below 30% strength.
  - They fight out to their weapon's range (above; guns at most `GunKillRange`), or twice that when protecting
    someone.
  - **Hand weapons:** with no ranged weapon in play, a person stands and fights only when protecting someone or too
    tired to run, and only against as many zombies within 8 m as they expect to beat (`MeleeCapacity`).
    Otherwise they run or hide, as in A.4.
- **Shooting.**
  - Guns: Poisson at the gun fire rate × the gun's rate. Hit chance 50% under 10 m, 25% at 10–30 m, 8% beyond,
    times the gun's factor for that distance; the gun's damage per hit. Zombies have 100 HP.
  - Bows: Poisson at the bow's rate, hit chance the bow's factor × a gun's, its damage per hit, half the arrows
    picked up again.
  - With `UseCombatSkill`, hit chances are multiplied by (1 + skill), up to 95%.
- **Noise.** Every burst of gunfire is a sound heard as far as the gun carries (600–900 m, A.10). Zombies that hear
  it and aren't busy head for it for up to 400 s, and people keep away from it. Bows are silent.
- **Learning to keep quiet** (`NoiseAversion`, 0..1):
  - A shooter who sees zombies turn towards their shot (drawn zombies within the shooter's detection range)
    learns at once: aversion += (1 − aversion) × (1 − e^(−0.15 × zombies seen turning)).
  - Drawn zombies out of sight count if more zombies are about than when the person started shooting, within
    10 minutes.
  - Every 10 minutes, families and groups move halfway toward their most wary member (`ShareNoiseLessons`).
  - While phones work, the news spreads it to everyone at a rate proportional to the share who have learned it.
- **Contact is a fight** (`UseMeleeDefense`): a zombie reaching bite range (closest approach under 1 m in the tick)
  starts a melee round instead of a certain bite.
  - The person's strength is A = weapon × age × health × energy × (1 + 2 × skill):
    - weapon: the hand weapon's factor (above);
    - age: 1 from 18 to 50, minus 0.08 per year under 18 and 0.02 per year over 50, at least 0.2;
    - health: HealthHP / 100;
    - energy: 0.5–1.
  - With n zombies in contact (within 2 m, not stunned), the person wins the round with probability
    9A / (9A + n²). A fit adult aged 18–50 with an axe wins 90% against one zombie, 69% against two and 50% against
    three. A rested 75-year-old with a kitchen knife wins about 70% against one, and 40% against two.
  - A won round puts the zombie down with probability 0.4 × weapon × (1 + skill), at most 95%. Otherwise the zombie
    is knocked back and stunned for 3 s: it can't move or bite, and the person usually gets away.
  - A lost round is a bite.
- **Bites.** A bitten person turns at once. Walls protect people who went inside until the building falls.
- **Skill** (`CombatSkill`, 0..1, `UseCombatSkill`):
  - At spawn, 8% of adults aged 18–70 are trained (military service, police, hunters) at 0.5–0.9; others 13+ are at
    0–0.15.
  - Each zombie killed adds 5%, and each melee round won 3%, of the skill still to learn.
  - Skill raises hit chances, melee strength and the chance a melee win puts the zombie down.

### A.8 Groups and society (`SimulationEngine_Social.cpp`, every 10 sim-minutes)
- **Groups** form at places. Allegiance grows with time near members. Leaders are elected, and groups share
  supplies.
- **Feeding children** (`UseChildCare`): at each sharing pass, an adult (18+) near a child of their family or
  group gives them food and water from whatever they carry, not only their spare, when the child has under a
  day left (`CHILD_FEED_BELOW_DAYS`): up to half of their own (keeping 0.1 day), enough to bring the child to
  2 days. Family always; group members at least 90% of the time. zsim CSV: `child_care_shares`; the Statistics
  panel shows "Children Fed".
  Measured (3 km Fairfax, 10,000 people, 30 zombies, 3 days, two runs each): about 3,800 feedings a run; no clear
  effect on the outbreak (infected 43 and 18 with it, 56 and 19 without; runs vary more than that).
- **Betrayal** is rare and sometimes violent. Night shelters are assigned (A.3).
- Families or groups sheltering in shops or offices barricade them after 60 person-minutes (`UpdateBarricades`).
- **Moving as one** (`UseKinAlignment`):
  - Heading home: family members within 30 m fall in behind one adult (the first in the family list who is
    heading home too), as followers (`GOAL_FOLLOW`), so they take the same way instead of each their own route.
  - Running for shelter: someone picks the building a family member within 30 m is already running to, if they
    may get in there too.
  - Fleeing: companions steer toward each other's heading (A.4).
- **Group caches** (`UseGroupCaches`, off with `--no-group-caches` or `--legacy`; `ChooseCaches`). Each group of 2
  or more keeps its supplies in one building, its *cache*:
  - **Which building:** the one most of its users live or shelter in (ties go to the leader's home). *Users* are
    the members for whom it is their strongest group; each person uses only that group's cache. A cache stays put
    while it stands and some user still lives or shelters there. Two groups never share one. When a cache moves,
    what was in it stays behind in the old building. At dusk, night shelters fill the cache building first.
  - **Access:** members of the group may always go in, even when it is another member's locked home.
  - **In the cache,** members keep 2 days of food and water on them (`CACHE_KEEP_DAYS`), put the rest in and draw
    back up to that. Below 3 days per user (`CACHE_RATION_DAYS`) it is rationed: they draw only up to 1 day
    (`CACHE_RATION_KEEP_DAYS`), but still put in only what is over 2 days. (A first version also put in down to
    1 day when rationed. At the ration line the same day then went in and out every tick.) While the taps run, water isn't stored. Guns, ammunition and other weapons are
    still taken as from any building (issuing them is decision I in `LATE-STAGE-DECISIONS.md`).
  - **Scavenging** trips by users end at the cache, to put the haul in, then go to their base (`GOAL_TO_CACHE`).
  - **Fetching:** users sheltering elsewhere walk to the cache by day when down to half a day
    (`CACHE_FETCH_DAYS`) with nothing left at their base.
  - **What starts a trip** (A.3): their supply also counts their share of the cache (stock divided by users), and
    rested users go out until it reaches 10 days per user (`CACHE_TARGET_DAYS`), instead of 4.
  - A cache more than 2 km from someone's base (`CACHE_MAX_METERS`) isn't theirs to use.
  - Saved since `ZOMBIESIM_V10`. zsim CSV: `group_caches`, `cache_food_days`, `cache_days_per_member`,
    `cache_lowest_days_per_member`, `cache_deposited`; the Statistics panel shows "Group Caches" and "Cache Stock".

### A.9 Bodies
- **Separation.** With crowd dynamics, overlapping bodies are pushed apart outdoors (8 m grid; humans and zombies
  among themselves). A push never moves a body into a building or water cell.
- **Map edge.** Fleeing people slide along the map edge.

### A.10 Sounds (`SimulationEngine_Sound.cpp`)
- **Kinds.** `SoundEvent` has three kinds:
  - moans, from zombies (A.6);
  - gunshots, from anyone firing (`ResolveCombat`), heard within 600 m;
  - break-ins, when a door gives way (`TryEnter`), heard within 80 m.
- **What gunshots do.** They draw zombies with `UseWeaponTactics` (A.7) and stir up sieges with `UseSiegeDrive`.
  They are recorded when either is on. Break-ins only stir up sieges.
- **Delivery.** The zombie phase writes sounds to per-worker vectors, and serial code writes them under a mutex.
  After each tick's zombie phase, `DeliverSounds` gives every sound to the zombies within its radius: one radius
  query on the zombie quadtree per sound. Hearers act on it at their own next update.
- **People hear moans and gunfire** (`UseHearingAvoidance`). Everyone within a moan's or a gunshot's radius
  (people indoors too; not the shooter) remembers the nearest recent one for 15 minutes (`HeardX/Y`,
  `HEARD_MEMORY_SECONDS`); a later sound replaces it unless it is more than 50 m farther away. They keep away from
  where it came from:
  - **Routes** planned while they remember it cost up to 1 + 8 times more within 150 m of the sound (most at the
    source, less as the memory fades), on the grid and on the road graph (`PlanTrip`). Trips that end there are
    planned as before.
  - **A route under way** that passes within 150 m of a new sound (more than 50 m from the last one) is dropped and
    planned again (zsim `sound_replans`).
  - **Walking the roads** without a route, branches leading toward the sound score lower, and turning back is
    allowed when walking straight at it; drifting off-road and fleeing turn away from it (`SteerFromSound`: up to
    twice the part of the heading that points at it is removed, weighted by freshness × nearness within 400 m).

  zsim `heard` counts the people who heard something each step.

### A.11 Walls (`SimulationEngine_Walls.cpp`, `UseSolidWalls`, off with `--no-solid-walls` or `--legacy`)
- **Solid outlines.** Every move (`MoveWalled`: walking routes, fleeing, running to shelter, evading, zombies
  wandering and hunting, body separation) is checked against the buildings' real outlines in 2 m probes. A body
  stops at a wall and slides along it (turning 30°, 60° or 90° away from the building's centre); in a corner it
  stops. Exceptions: people may move about inside the building they are in, anyone may walk out of an outline they
  are already standing in, and an outline enclosing the destination may be crossed.
- **Repulsion.** Buildings that aren't being entered push bodies away within 3 m, more strongly the closer they
  are: a push of 0.6 × (1/d − 1/3) along the wall's outward normal (d in metres, at least 0.25). Movements are
  deflected round buildings before they touch them. **The building someone has decided to enter** (the goal
  they're walking to, the shelter they're running for, the building their prey is in, for a zombie) **doesn't
  push**: they walk straight up to it, and its wall counts as the door. With access, in they go; otherwise they
  knock, force the door or give up, as before.
- **Wall following** (`UseWallFollowing`, off with `--no-wall-follow` or `--legacy`; `WallFollow` on each body).
  Pushing and sliding alone made bodies bounce. At the point of a wall nearest where they were going, the slide
  flipped from one way to the other, and they shuffled back and forth there, sometimes for good. Now a body whose
  way is blocked by a building (a probe hits its outline, or the push would turn it back) walks round it:
  - **Which way:** the shorter way round the outline. That is measured from the point nearest the body to where
    the straight line to the target leaves the outline on the far side. If the two ways are about even, it goes
    the side the target lies towards. The choice is kept until the body is round: no flipping.
  - **How:** in 0.5 m steps along the wall, 0.8 m from it (`WALL_FOLLOW_CLEARANCE`), with no push meanwhile. It
    rounds outside corners in an arc and turns at inside corners. It follows one building at a time. If another
    building is in the way (a terrace, or a gap too narrow to pass), that one takes over, with the wall kept on
    the same hand. Boxed in one way, it turns back once.
  - **When it stops:** when the straight line ahead is clear of walls for 12 m (or to the target, if nearer) and
    the target is closer than where following began. That second rule is the one the Bug2 algorithm uses, so the
    body can't circle forever. Then it carries on: route walkers go on to the next waypoint (passed once within
    1.5 m), and fleeing and wandering bodies keep their heading. It also stops on reaching the door of the
    building being entered.
  - **Giving up:** after 1.5 × the outline's perimeter + 30 m (plus the perimeter of each further building, at
    most 600 m) it stops, and the stuck / re-plan logic takes over.
  - **What it aims for:** routes and trips give a target point (the waypoint, or a zombie's prey). Moves with only
    a direction (fleeing, wandering) aim 50 m ahead of where they met the wall. Turning more than 60° from that
    aim, or a target moving more than max(10 m, 30% of the distance), starts afresh.
  - Nobody follows walls indoors (inside the building they're in). Moving into cover doesn't either: a wall in the
    way is the cover.

  `tests/wallfollow_test` sends a body to the far side of 300 of the 3 km Fairfax pack's buildings, in 1.4 m moves
  (about a second of walking, as in the app):

  | Rule | Arrive | Reversals per case | Distance walked (× straight line) |
  |---|---|---|---|
  | Old (push and slide) | 76% | 201 | 10.4 |
  | Wall following | 100% | 0.09 | 1.47 |

  A reversal is a move that turns back on the last one. In neither case does any body end a move inside an
  outline. `data/screenshots/wall-following-paths.png` plots six of the cases (`data/runs/plot_wallfollow_paths.py`,
  from the test's `CPZ_WF_DUMP=file` output).

  In the simulation (`data/runs/run_wallfollow.sh` and `run_wallfollow_fine.sh`: 10,000 people, 300 zombies, two
  runs each, values per run), zsim `wall_stuck_h` / `wall_stuck_z` count bodies outdoors that a wall stopped
  (not at the door they want) and that got less than 1 m in the tick. `wall_following_h` / `_z` count those
  walking round a building:

  | Run | Rule | Stopped at a wall (people) | Zombies stopped | Walking round (people) | Re-plans | Infected | Step |
  |---|---|---|---|---|---|---|---|
  | 2 s steps, 90 min | Old | 84 / 95 | 0 / 0.2 | — | 5.4 / 5.9 | 72 / 95 | 66 / 62 ms |
  | 2 s steps, 90 min | Following | 4 / 11 | 0 / 0 | 507 / 452 | 3.4 / 4.2 | 52 / 54 | 59 / 60 ms |
  | 60 s steps, half a day | Old | 246 / 146 | 11 / 7 | — | 280 / 115 | 301 / 290 | 712 / 573 ms |
  | 60 s steps, half a day | Following | 11 / 17 | 0 / 0 | 451 / 600 | 59 / 56 | 294 / 295 | 606 / 613 ms |

  Stopped, walls, following and re-plans are means over the run's rows; infected is at the end. Over 90% fewer
  people end up stopped against a wall, and re-plans roughly halve. The outbreak is the same size within run-to-run
  variation, and step times show no cost (they were measured with other work sharing the CPU).
- **Routes** respect outlines too: the trip's start and goal buildings are found by outline, and straightened
  routes must stay clear of walls (`GridPath`). Someone stopped dead by a wall asks the planner again within 20 s.
- **Grid.** Buildings are rasterised at cell centres (`WORLD_CACHE_VERSION` 7).
- **Measure.** zsim `in_walls_h` / `in_walls_z`: bodies standing in an outline they don't belong in (people not
  inside it). Averaged over 0.5-day runs with 300 zombies: about 520 people and 34 zombies without solid walls,
  4–21 people and 0 zombies with them (B.15).
- **Drawing.** The renderer draws each body along the corners it turned since the last snapshot (`MoveTrack`,
  `RenderVia`), so figures go round buildings rather than through them between steps.

### A.12 Names (`SimNames.h/.cpp`, `SimulationEngine_Names.cpp`)
- **Households** share a naming tradition and a family name. Traditions and their shares (roughly the US
  population): English 60% (family names include Irish, German, Italian, Polish and Scandinavian ones), Spanish
  18%, Chinese, Indian, Arabic and Russian 4% each, Vietnamese and Korean 3% each.
- **First names** fit the person's sex and, for English names, their generation (55+, 30–54, under 30). Under
  30 in a household of another tradition, 35% have an English first name. Names are written the way they usually
  are in the US (given name first); Russian family names take the feminine form for women (Ivanov, Ivanova).
- **Unique**: no two people share first name, family name and age (another first name is drawn; in a crowded
  family a cousin's branch name).
- **Nicknames**, shown in quotes (`Robert "Bob" Smith`): about 25% of people (more among the young). From the
  name ("Bob", "Pepe", "Dima", "Lupe") or familiar initials ("AJ", "TJ", Min-jun → "MJ"), or for no particular
  reason: "Biscuit", "Hot Sauce", "Peanut" for children, "Pops" or "Nana" for the old, "Sarge" or "Deadeye" for
  the trained.
- **Zombies keep their name** (`Zombie: Mary "Sunny" Kim`), with who they were (age, sex); the first zombies get
  names too. Names are saved as text. zsim `--names N` prints a sample and checks uniqueness.

### A.13 Things on the ground (`SimulationEngine_Items.cpp`, `UseGroundItems`, off with `--no-ground-items` or `--legacy`)
- **What lies there**: piles (`SimResource`) of a gun, water, food, ammunition, a bow, arrows or a hand weapon.
  Each has a kind (handgun / shotgun / hunting rifle; homemade bow / hunting bow / crossbow; knife, hammer, bat,
  spear, crowbar, machete, axe) and an amount: rounds lying with a gun, arrows with a bow, rounds or arrows on
  their own, person-days of water or food.
- **Where piles come from**:
  - the 50 random supplies the MFC app puts on roads at the start;
  - **the dead**: someone who dies outdoors leaves everything they carried, spread a little: their gun with its
    rounds (or loose rounds), bow with its arrows (or arrows), hand weapon (not bare hands), food and water;
  - **the map**: right-click → Drop Weapon (every gun, bow and hand weapon), Drop Ammunition (50 to 5,000
    rounds, 12 to 100 arrows), Drop Water / Drop Food (1 to 100 person-days); zsim and the app take
    `--drop TYPE[:KIND],X,Y[,AMOUNT]` (repeatable).

  Anything dropped on a standing building, or by someone dying inside one, goes into that building's stores
  (guns, rounds, bows, arrows, hand weapons, bottled water, food), so piles lie only outdoors or on rubble.
  Without `UseGroundItems` the MFC rule holds: the dead leave a gun, food and water at one spot, and nobody
  picks anything up.
- **Picking up** (serial, after combat each step): anyone within 2.5 m (`PICKUP_METERS`) who is outdoors and not
  infected takes what they want, nearest person first:
  - children (under 13) leave weapons alone;
  - a gun if they carry fewer than 2, with as many of its rounds as they can carry (50); the rest stay as
    ammunition. With two guns already, only the rounds;
  - rounds only for someone with a gun;
  - bows, arrows and hand weapons need `UseWeaponTactics`. A bow if they have none, or only a homemade one
    (which is left on the pile), with arrows up to 24; arrows only for someone with a bow; a hand weapon if it
    is stronger than theirs (A.7 strengths), leaving their old one on the pile;
  - food and water up to the 5 days they can carry.
- **Going to get it**: people 13 and over going about their goals (not fleeing, hiding or resting), outdoors, not
  at home and not waiting, walk over to a pile they want that they can see. That means within 40 m by day or 10 m at night (`ITEM_NOTICE_METERS_*`), and in
  line of sight when `UseLineOfSight` is on. Then they carry on with what they were doing.
- **Drawn as 3D models** (`src/render/ItemModels`, `shaders/item.vert/.frag`), with the amount visible:
  - water: 1.5 litre bottles, 2 per person-day, up to 6 person-days (one may lie knocked over); above that,
    shrink-wrapped cases of 24 (4 person-days each) stacked 2 × 3 a layer, up to 5 layers, then another stack;
  - food: cans, 3 per person-day, up to 4 person-days, stacked in a pyramid; above that, taped cases of 12
    (4 person-days) stacked 2 × 2, up to 6 high;
  - ammunition: boxes of 50 (a box for at least 25 left over, else a few loose rounds), and from 1,000 rounds
    steel ammo cans of 500;
  - arrows: up to 60 drawn, roughly parallel;
  - a gun or bow lies with its rounds or arrows beside it.

  Materials (wood grain, card, printed labels, clear plastic, painted and bare steel, brass, fletching) are
  drawn by the shader, with a soft contact shadow under each object. Far away, where a pile would be under
  a few pixels, the overlay shows a marker instead (diamonds for weapons, squares for supplies, bigger for
  more), fading out as the model comes into view. Labels give the name and amount ("Shotgun, 150 rounds").
- zsim CSV: `items_on_ground` (piles), `items_picked` (pickups in the last step). Saved since `ZOMBIESIM_V9`
  (the kind; the amount was already saved).
- **Measured** (B.16): about half as many people infected in half a day with pickup on (183 vs 373, two runs
  each, runs without it varying widely).

---

### A.14 Late-stage worlds (`SimulationEngine_LateStage.cpp`, `--late DAYS`; decisions in `LATE-STAGE-DECISIONS.md`)
A world can start months into the outbreak instead of at its first hour. The population is generated as usual and
then turned into the state it would be in after T days; nothing of the months between is simulated.
- **Clock.** The date is the start date plus T, so the season, the failed taps and phones follow. Before the start,
  the world runs unreported for `LATE_SETTLE_DAYS` (6 hours) at 5-minute steps, ending at the start time on day T;
  the counters are then cleared.
- **Who is left.** A share 0.03 + 0.97 e^(-T/3) survives (`--late-survivors`), picked by age: 16-60 most likely,
  young children and the old least. Children under 13 with no adult of the family left are taken out too.
- **Groups.** 85% of survivors (`--late-groups`) are in groups, as whole families, near where they lived: 70% of
  groups have 4-10 members, 25% 11-20 and 5% 21-60 (groups may grow to 60 in late worlds). Allegiance 0.5-0.9,
  founded in the first week, long tenure; leaders and caches are chosen as usual.
- **Compounds.** Each group's cache is the roomiest standing building within 300 m of its members; more homes within
  150 m of it are added until everyone has a place (house 10, apartment 40). Members live there (their home and
  shelter), inside. The compound's buildings are fortified to 2-3 times their strength. The cache holds 5-20 days
  of food and water per member (`--late-supply`), varying by group. The rest live alone in their own home if it
  stands (else the nearest standing home) with 1-5 days there.
- **Ruins.** 0.75 x min(1, T/90) of buildings are destroyed (`--late-destroyed`), homes more often, tall and
  commercial buildings less, never compounds or loners' homes. Ruins keep 30% of their stores; standing buildings
  outside compounds keep 5-10%, and half of their doors are broken.
- **People.** 15% are injured (50-90 HP). Carried food and water 0.5-2 days. From 13: combat skill 0.3-0.8 and
  fieldcraft 0.3-0.8 (both scaled by min(1, T/90)), noise aversion 0.7-0.9. From 16: a proper hand weapon (90%), a
  bow with 6-24 arrows (40%), a gun with 0-15 rounds (25%).
- **Zombies.** 70% of the dead turned; of those, 0.85 x (1 - e^(-T/15)) have since been destroyed (`--late-zombies`
  sets the count). The killed share was calibrated from the model: a late world's survivors kill about half of
  1,500 zombies in 12 hours. Each turned at a day drawn from the conversion curve (5% at any day since) and has
  decayed by what the climate normals give from then to T (daily highs and lows, Q10, frozen days, mean wetness 0.3,
  2 km a day of wandering), times `ZombieDecayScale` (1/3 in late worlds) and 1 +/- 15%. Fully decayed ones are left
  out ("collapsed"). 60% stand round the homes of the dead, 30% on roads, 10% 100-400 m from compounds; none start
  within 100 m of a compound or 40 m of a loner's home (survivors have cleared round them). They keep the dead's age
  and sex.
- **Decay weakens** (`UseDecayWeakens`, all worlds): a zombie's sight and hearing ranges, its bite (a bite fails with
  probability = decay) and its share of siege damage are scaled by 1 - decay.
- **Fieldcraft** (`UseFieldcraft`, all worlds): zombies spot a person at up to 50% less distance, in proportion to
  their fieldcraft, which grows 0.002 an hour (towards 1) while they are outdoors and not sheltering.
- **Ruins** (`UseRuins`, all worlds): rubble is crossed at a third of the speed and three times the effort. Anyone
  standing in a ruin can search it at a third of the pace; ruins count as places to scavenge (they walk onto the
  rubble, and the search lasts 3 times as long).
- **Late scavenging** (`UseLateScavenging`, late worlds only): able members join a member of their group setting out
  from within 100 m, up to teams of 4; people short of food or water (under 2 days) go farther (2x the search range)
  and also after dark; buildings with 3 or more zombies within 60 m of the door are skipped.
- **Drawing.** Ruins are drawn as low, uneven heaps 1-2.5 m high (the building's ground level goes to `mesh.vert` in
  the status texture).

### A.15 Every death rises (`SimulationEngine_Dead.cpp`, `UseDeadRise`, off with `--no-dead-rise` or `--legacy`)
Decided 2026-12-13 (`GROUP-POLITICS-DECISIONS.md` P4): everyone carries the infection, and anyone who dies with an
intact brain becomes a zombie.
- **Deaths** all go through `KillHuman` and are counted by cause: bitten, thirst, hunger, killed by people, other
  (the editor).
- **A bite** turns its victim at once, as before.
- **Any other death** leaves a corpse that rises 15-60 minutes later (`DEAD_RISE_MIN/MAX_MINUTES`), keeping the
  person's name. A killing by a person destroys the brain with probability 1/3 for a gun (`HEAD_KILL_CHANCE_GUN`;
  today's only such killing is violent betrayal) and 1/2 for a hand weapon (for later use); then nothing rises.
- **Dealing with the body.** Someone 16 or older (`BODY_DEAL_MIN_AGE`), not fleeing, fighting or hiding, within 20 m
  of the corpse (`BODY_NOTICE_METERS`) and on the same side of the walls (in the same building, or both outdoors)
  makes it safe in a minute (`BODY_DEAL_SECONDS`). For now anyone nearby does it; group customs come later (P4).
- **Rising indoors.** A corpse in a standing building rises inside it (A.6, risen indoors): a death inside a
  compound puts a zombie among the people sheltering there.
- **Stats:** Deaths (by cause), Risen Dead (and lying dead now), Bodies Dealt With (and head kills), Zombies
  Indoors; zsim `deaths_bitten`, `deaths_thirst`, `deaths_hunger`, `deaths_by_humans`, `dead_risen`,
  `bodies_dealt`, `head_kills`, `corpses`, `zombies_indoors`.
- **Saved** (V12): corpses and each zombie's `InsideBuilding`.
- Off: the thirsty and the starving turn at once outdoors; people killed by people stay dead.

### A.16 Zombie pressure, knowledge of other groups and standing (`SimulationEngine_Standing.cpp`, `UseGroupStanding`, off with `--no-group-standing` or `--legacy`)
Step 2 of `GROUP-POLITICS-DECISIONS.md` (P1, P2, R3, T1). All three are updated at the 10-minute social update and
shown in the stats; **nothing acts on them yet**. Later steps (consolidation, territory, conflict) will.
- **Zombie pressure** (P1). Each update, for each group: the share of its members who saw a zombie since the last
  update, plus the share inside a besieged building (`PRESSURE_SIEGE_WEIGHT` 1), plus bites per member per day x 5
  (`PRESSURE_BITE_WEIGHT`: one bite a day in a group of 10 adds 0.5). That is smoothed exponentially over 3 days
  (`PRESSURE_SMOOTH_DAYS`). 1 means every member sees zombies all the time.
- **World pressure** (P2): 0.1 x zombie strength / (zombie strength + survivors), where strength is the sum of
  (1 - decay) over active zombies (`WORLD_PRESSURE_MAX`). It is added to every group's pressure when used, so groups
  stay a little wary in a world full of zombies. A group below 0.1 in total is *calm* (`PRESSURE_CALM`).
- **Knowledge of other groups** (R3). A person's group is their strongest one. A group learns of another only when
  one of its members, 13 or older, sees that group's people outdoors, one of its night shelters or its cache, within
  300 m by day and 50 m at night (`SIGHT_RANGE_*`), with a clear line of sight (`UseLineOfSight`; at most 8 sight
  tests per person per update, `GROUP_SIGHT_CHECKS`). It remembers when it first and last saw them, where, the most
  of their people seen at once, and what it has seen (people, shelters, cache). Contacts with groups that have
  dissolved are dropped.
- **Standing** (T1): -1 (hostile) to +1 (allied) toward each group it knows; it starts at 0 and decays toward 0 with
  an e-folding time of 21 days (`STANDING_DRIFT_DAYS`). It changes when:
  - a member in sight of the other group's people also sees zombies: +0.3 per day of it (shared danger);
  - one of theirs puts down a zombie that was after one of ours: +0.15 (`STANDING_HELP`);
  - one of theirs robs one of ours: -0.2; wounds: -0.35; kills: -0.6. Today these come only from violent betrayal
    and theft by someone whose strongest group isn't the victim's;
  - one of theirs is seen heading to scavenge our cache or one of our shelters: -0.05 per update
    (`STANDING_TRESPASS`). Claimed zones come with territory (step 4); a first version that counted any scavenging
    within 200 m of a group's buildings made neighbours in a suburb hostile within days (B.20).
  Being helped or robbed by a group also makes it known. -0.3 or less counts as hostile, 0.3 or more as allied.
- **Stats:** Zombie Pressure (member-weighted mean, highest, world term), Calm Groups, Groups Known (groups that
  know another, contacts each way, hostile, allied); zsim `world_pressure`, `group_pressure`, `group_pressure_max`,
  `calm_groups`, `groups_knowing`, `group_contacts`, `hostile_contacts`, `allied_contacts`. A selected person shows
  their group's pressure and how many groups it knows.
- **Saved** (V13): each group's pressure and contacts with their standing. Older saves start with none.

### A.17 Player structures and the street grid (`SimulationEngine_Barriers.cpp`, `SimulationEngine_Power.cpp`; ARCHITECTURE.md §16)
- **Barriers** drawn by the player: sandbags, chain-link, wood fence, log palisade, sheet metal with razor wire,
  concrete (Jersey) barriers. Zombies can't cross an intact panel; they slide along it. A zombie that is after
  someone claws at the panel in its way (20 HP an hour each), so a horde breaks through in time: chain-link 150 HP a
  panel, concrete 2,000. People pass freely (they use the gates). Wood, palisade and sheet metal block sight, so a
  zombie that can't see anyone behind them wanders off instead of clawing.
- **Power.** The grid runs for the first days (`POWER_FAIL_DAYS`). Afterwards only what generators feed has power:
  a portable set (8 kW, 10 h of fuel) runs a few homes; a trailer set (250 kW, 48 h) a few streets; a containerised
  plant (3 MW, 240 h) a neighbourhood. Fuel burns faster under load.
- **Street lights** come on at night on powered streets and extend how far people and zombies see there.
- **Lit homes:** at night most occupied homes with power have lights on, but not if anyone inside is being careful
  or a zombie is within 200 m. After the grid fails a lit doorway, and any running generator (noise), draws
  wandering zombies from a few hundred metres.
- **Player groups:** people picked on the map can be formed into a group, given a leader and a home. The player's
  group gets 0.6 allegiance (the others give way); a chosen leader stays leader until they die or leave.

## Part B. Requested changes (2026-12-08)

Each item has the request, what the code does now, a proposed design and open questions. Every change goes behind
a `SimParams` setting, which `--legacy` turns off and which has a zsim flag. Each change also gets named constants
in `SimConstants.h` and a zsim CSV column for its effect. Validate each one with two or more balance runs per
variant (CLAUDE.md).

### B.1 Nobody walks through buildings (except people inside them)
**Done** (2026-12-09): see A.11. The design below was the plan; the outline test runs on every move rather than
only at edge cells.

**Request.** Only people who are inside a building may occupy its footprint. Footprints can be complex.

**Now.** Only planned routes respect buildings: the cost grid blocks building cells. These moves are straight
lines that ignore footprints:

| Move | Where |
|---|---|
| Fleeing | `UpdateHumanSlice`, `SimulationEngine_Entities.cpp:368`; `FleeTogether` |
| Steering toward a protectee | `SimulationEngine_Entities.cpp:361` |
| Walking straight when no route exists yet (waiting for the planner, or no connection) | `MoveTowardGoal` |
| Zombies hunting and following | `SimulationEngine_Entities.cpp:881` |
| Zombie wandering | `ZombieWander` |

Body separation pushes already refuse to move anyone into a building or water cell (`SeparateBodies`).

Indoors, a person who is "inside" may walk out of the footprint (`IsInside` then turns false), so walls don't keep
people in either.

**Proposed design.**
1. **One movement primitive, `MoveBody(x, y, dx, dy, dist, allowedBuilding)`, used by every move.** It walks the
   segment cell by cell (DDA over the 10 m grid). On entering a cell owned by another standing building, it tests
   the segment against that building's polygon. If the segment hits the polygon, the body stops at the wall and
   **slides** along it: the remaining distance is projected onto the wall direction. `allowedBuilding` is the
   building the person is inside (it may be crossed) or −1. For people inside a building the rule is inverted: they
   may not leave the footprint except through the door cell.
2. **Footprint precision.** A whole 10 m cell is too coarse at street fronts and in narrow alleys. A cell owned by
   a building but only partly covered by it is marked as an "edge" cell, and only edge cells need the exact polygon
   test. Interior cells are solid. Polygons with holes (courtyards) are handled by the same test. The edge flag and
   a per-building bounding box are computed by the loader and cached in `world.bin`, so `WORLD_CACHE_VERSION` must
   be bumped.
3. **Zombies.** A hunting zombie whose straight line to the target is blocked follows the wall slide. If it is
   still blocked after N seconds, it plans a short grid path (the existing `GridPath` with a small window). A zombie
   whose target is inside the building goes to the door or nearest wall and besieges there (B.2, B.9).
4. **Fleeing people** choose a direction that is open. If "away" is blocked, the slide handles it, and running to
   a door (`RunToShelter`) is preferred near buildings.
5. **Separation pushes** already refuse blocked cells. They can use the same primitive for exact walls.
6. **Rubble.** Destroyed buildings stay passable, as now.

**Measure.** Add a `trespass` column: bodies outdoors, or zombies, standing in a building cell they aren't allowed
in. It should drop to about 0. Also measure the step-time change: one DDA per move, with polygon tests at edges
only.

**Open questions.**
- Should zombies get into a building once it is breached (health 0) and fight inside, or should breached buildings
  become rubble as now?
- Are doors the only way in? Windows could be a slower, noisier way to break in.

### B.2 Siege damage grows faster than the number of zombies
**Status: built** (`UseSiegeCrowdDamage`, `--no-siege-crowd`), as proposed. The exponent is 1.4, and n is capped at
one zombie per 1.5 m of outline. See A.5.

**Request.** Two zombies do more than twice the damage of one, and three do more than three times as much.

**Now.** Damage is linear in the number of besiegers: n × 6 HP/h × floors factor × broken-door factor
(`SimulationEngine_Combat.cpp:259`).

**Proposed design.** Make the damage rate superlinear in n:
```
damage per hour = SIEGE_DAMAGE_PER_ZOMBIE_PER_HOUR × n^SIEGE_CROWD_EXPONENT × floorsFactor × brokenFactor
```
With an exponent of 1.4:

| zombies | multiple of one zombie |
|---|---|
| 2 | 2.6× |
| 3 | 4.7× |
| 5 | 9.5× |
| 10 | 25× |
| 30 | 117× |

A cap on n is needed, since only so many bodies fit at a wall. `SIEGE_MAX_ATTACKERS` could be derived from the
building's perimeter, for example one zombie per 1.5 m of wall. An alternative is
n × (1 + SIEGE_CROWD_BONUS × (n − 1)), which is easier to tune for small n.

Who counts: zombies in `Z_WAITING` around the building. Once B.1 exists, that means zombies at the walls, not
only zombies targeting one person.

**Open questions.**
- Which exponent, or which bonus? It must be balanced against fortification (25 HP per person-hour, up to 3×
  strength).
- Should a broken door still multiply the damage by 3?

### B.3 Hiding is short, and lasts longer only with many zombies
**Request.** Hiding is a temporary state that gets harder to keep up, and should be minimised. Fewer zombies
within detection distance mean a shorter hide; a large number of zombies may force a longer one.

**Now.**
- A hide is a fixed maximum of 600 s, with no dependence on how many zombies are about.
- It can restart as soon as the move-on period ends, or when a zombie within half the detection range is noticed.
- Measured on the 8 km Fairfax map with 60k people and 300 zombies, at 16:00 on day 0: 2,671 people hiding plus
  99 taking cover, against 237 zombies. That is about 11 hiders per zombie.

**Proposed design.**
- **Hide budget.** When a hide starts, set its budget from the number of zombies within detection range, n:
  `HIDE_BASE_SECONDS + HIDE_SECONDS_PER_ZOMBIE × n`, capped at `HIDE_MAX_SECONDS`. For example 60 s + 45 s per
  zombie, capped at 20 min. Re-count n each tick. The budget may grow when a horde arrives, and it shrinks when
  zombies leave.
- **Strain.** On top of the budget, add a per-second chance of breaking cover that grows with time hidden, hunger,
  thirst, cold (B.6) and having dependants with them. This represents a hiding place becoming harder to hold.
- **No hiding from a single distant zombie.** With n ≤ 1 and the zombie farther than some distance (say
  `HIDE_MIN_THREAT_METERS`, 150 m), the person prefers to move on along a route out of its sight rather than freeze.
- **Moving on** works as now, but the period scales with the hide length. Re-hiding needs a new, closer sighting.
- **Measure** the `hiding` share and the average length of a hide (a new column).

**Open question.** Should hiding indoors be counted as sheltering rather than hiding? With building access it
already is.

### B.4 Much more effort on food and water: 10-day target, risk-taking under 3 days
**Request.** People try to keep at least 10 days of food and water and search at all times. Below 3 days they
take more risks and search for longer and farther from home.

**Now.**
- People carry at most 5 days of each.
- They leave home to scavenge only by day, with less than 1 day left, and only if the home store is already empty.
- They search one random building within 800 m (25 random probes) for up to 30 minutes.
- They start at home with 0 days carried. The household store is the only buffer.

**Proposed design.**
- **Supply** = days carried + the person's share of the base's store (home or group shelter). The target is
  `SUPPLY_TARGET_DAYS` = 10. A household or group stockpile in the base building can hold more than a person
  carries. People bring loot home and add it to the base store, and the 5-day carrying limit stays as a carrying
  limit.
- **Normal foraging** (supply between 3 and 10 days): one able adult per household or group is out foraging at a
  time.
  - Only by day.
  - Only when no zombie has been seen for `FORAGE_QUIET_SECONDS`.
  - Within `FORAGE_RADIUS_METERS` (800 m).
  - At most `FORAGE_TRIP_MINUTES` per trip.
  - Shops and groceries (POIs) are preferred over homes.
- **Desperate** (supply under 3 days, `SUPPLY_LOW_DAYS`):
  - search radius ×2.5 (2 km);
  - night trips allowed;
  - locked homes forced at once (not after half a day without food or water);
  - zombies tolerated nearer;
  - longer trips;
  - several members out at once.
- **Memory.** Each household or group remembers buildings found empty and where it found supplies, so searches
  don't revisit empties. This can be a small fixed array per family or group.
- **Search choice.** Today's random probes are replaced with the nearest unsearched candidate building, weighted
  by expected stores (shops > homes) and by risk (zombies known nearby).
- **Measure**:
  - supply days, mean and the share under 3 days;
  - foraging trips and the share of them that end in a bite;
  - deaths from thirst and hunger;
  - the "thirst wave" on day 4 (`ISSUES.md`).

**Open questions.**
- Should water from rain collection or rivers count after the taps fail?
- Should the household stockpile be visible to the group (sharing), and can it be stolen?

### B.5 Guns and ammunition become a priority once sheltered
**Request.** People try to find guns and ammunition, and this becomes a priority once they have found shelter.

**Now.**
- Guns and ammo are picked up only incidentally, in a building being scavenged.
- 5% of buildings start with a gun; police stations and gun shops hold large stores.
- Nobody goes looking for them.

**Proposed design.**
- **Arms trip.** Once sheltered, with supply at or above `SUPPLY_LOW_DAYS`, an unarmed adult, or one with fewer
  than `AMMO_LOW` rounds, plans an arms trip.
- **Targets**:
  1. known police stations, gun shops and sporting-goods POIs, within a larger radius (`ARMS_SEARCH_METERS`, for
     example 3 km);
  2. otherwise homes. Homes in rural and suburban census blocks could carry a higher gun chance.
- **Priority** when choosing what to do next: food and water first when supply is under 3 days, then arms, then
  routine foraging toward the 10-day target.
- **Sharing.** Spare guns and ammo go to the household or group (the sharing code exists:
  `SHARE_NEED_AMMO`, `SHARE_SPARE_AMMO`).
- **Measure**: share of people armed, rounds per armed person, and how much the gun stores are depleted.

**Open question.** What gun chance should homes have per region? US ownership rates vary widely, so it could be
set per state.

### B.6 Always seek shelter; cold and heat damage health; death by exposure turns people
**Request.** People always try to find shelter. Weather that is too cold makes people die and turn into zombies
when health reaches 0. Shelter moderates the effects of cold and heat on health.

**Now.**
- The weather has no effect on people.
- Health only changes through betrayal violence, and deaths from it don't turn.
- People without a usable home do look for shelter, but only while fleeing (`RunToShelter`) or at night (the base
  is home or the group shelter).
- People locked out of their base fall back to their own home, and otherwise wander.

**Proposed design.**
- **Exposure.** Compute an effective temperature each coarse tick:
  - outdoors: air temperature, minus a wind-chill/wetness term when wet;
  - indoors: moved toward a comfortable 18 °C by the building, fully while there is power (until
    `POWER_FAIL_DAYS`, day 3), and partly after. The amount could scale with insulation, crowding and fire.
- **Cold** below `COLD_SAFE_C`, for example 5 °C effective: HealthHP falls at a rate that grows with the deficit.
  It is faster for the old, children, the thin (with B-M profiles), the exhausted and the hungry.
- **Heat** above `HEAT_SAFE_C`, for example 32 °C: water use rises (×1.5 to ×2) and HealthHP falls when water is
  low.
- **Recovery.** When warm, fed and resting, HealthHP recovers at `HEALTH_RECOVERY_PER_DAY`.
- **HealthHP 0** from exposure, starvation or thirst: the person dies and turns, as starvation does now. Violence
  deaths stay as they are, dead and not turning, unless decided otherwise.
- **Seeking shelter** becomes a standing need. Anyone without a base they can enter keeps looking for one:
  - nearest open building first;
  - locked homes forced when cold or night makes it urgent;
  - joining a group's shelter if allowed.

  At night, or when the effective temperature outdoors is below `COLD_SAFE_C`, being outdoors raises the
  priority of getting in.
- **Measure**: deaths from exposure, HealthHP distribution, and the share of people without a base.

**Open questions.**
- What rates? A rough guide is hypothermia over hours at freezing when wet, and days in cool dry weather.
- Should fires or heating fuel be a resource?

### B.7 Zombies keep going the way they last moved, with decaying persistence
**Status: built** (`UseZombieHeading`, `--no-heading`), as proposed: a turn rate of 0.025 rad²/s, a 5% floor just
after a purposeful move, and τ = 10 min. See A.6.

**Request.** Zombies generally keep travelling in the direction they last moved, and this tendency decays over
time.

**Now.**
- Wandering keeps a heading but adds a random turn of SD 0.5 rad **per tick**. Over a 60 s step that means
  1 turn on a coarse tick but 120 turns on fine ticks, so heading persistence depends on the tick size.
- The heading isn't updated by hunting or following, so a zombie that loses its target turns back to its old
  wandering heading.
- Without crowd dynamics (`--no-crowd`), wandering is a random jitter.

**Proposed design.**
- **Heading = last movement direction**, updated by every move (hunting, following, moans, wandering).
- **Turn noise as a rate.** The heading angle is a random walk with diffusion `ZOMBIE_TURN_RATE`
  (rad²/s): turn ~ Normal(0, √(rate × dt)). This makes it independent of the tick size.
- **Persistence decays with time since the last purposeful move** (hunting, following, or heading for a moan). With
  t = time since then and τ = `ZOMBIE_HEADING_PERSIST_SECONDS` (for example 10 minutes), the turn rate is
  `rate × (1 − e^(−t/τ))` plus a small floor. A zombie that just lost its target keeps going straight, and after
  some minutes it meanders.
- **Measure**: mean squared displacement of wandering zombies over time (the diffusion test from the crowd work,
  ARCHITECTURE §11).

### B.8 Moans that spread through the horde
**Status: built** (`UseMoans`, `--no-moans`; `SimulationEngine_Sound.cpp`). Differences from the proposal:
- Hearing is 200 m, and buildings don't muffle sound.
- A relay comes from the relaying zombie's position, at its next update.
- No zombie moans more than once per 20 s, so a relay that has to wait is dropped.
- People don't hear moans yet.

See A.6 and A.10.

**Request.** A zombie moans whenever it becomes aware of a person. Other zombies nearby hear it and move in that
direction. A zombie that hears a moan has a 50% chance of moaning itself, so moans propagate through the
population. The moaning continues until the person hides or finds shelter.

**Now.** Not implemented: `MoanTimer` and `EmitMoan` are unused leftovers, in the MFC app too. Gunfire is silent
as well.

**Proposed design: a sound-event layer**, which B.9 and gunfire also use.
- **Event.** `struct SoundEvent { float X, Y; float Radius; uint8 Kind; int Source; double Time; int Wave; };`.
  Kinds: MOAN, GUNSHOT, BREAK_IN, and later DOOR or VOICE.
- **Emitting.** A zombie that **starts** hunting, or keeps hunting a person who is not hiding or sheltered, moans
  every `MOAN_INTERVAL_SECONDS` (for example 20 s, with jitter). The person must be visible, not `STATE_HIDING`
  and not sheltered. Each slice writes its own event vector, and the vectors are merged after the zombie phase,
  which keeps the rule that a slice writes only its own entity.
- **Hearing.** In the next tick, each moan finds the zombies within `MOAN_HEAR_METERS` (for example 150 m, less
  through dense buildings) with a radius query on the zombie quadtree.
  - A hearer that is not hunting turns toward the source and goes to `Z_FOLLOWING`, with `LastSeen` set to the
    source and the follow memory refreshed.
  - Each hearer re-moans with probability 0.5 (`MOAN_RELAY_CHANCE`), at most once per wave. The wave id is carried
    in the event and stored per zombie, so a horde doesn't echo the same moan forever.
- **Propagation.** If a moan has k hearers, about k/2 relay it. Wherever zombies are denser than about 2 per hearing
  disc, the wave spreads through the whole connected horde, one tick per hop. It moves at roughly
  `MOAN_HEAR_METERS` per tick, so it reaches across a city in seconds of sim time. If that is too fast, add a relay
  delay of 2–5 s.
- **Stopping.** A zombie stops moaning when its target is hidden, sheltered or lost. Relays end with the wave, and
  followers give up after the usual follow memory.
- **People** may hear moans too: a moan within range raises alertness without a sighting.
- **Cost.** One radius query per moan event, on the zombie quadtree (`ARCHITECTURE` §13.5). Waves can contain
  thousands of events at once, so the events of a tick can be bucketed by cell to query once per cell.
- **Measure**: moans per step, zombies following a moan, and how fast a horde converges on a contact.

**Open questions.**
- Hearing range, and whether buildings muffle sound (use the sight-ray traversal with a smaller penalty?).
- Should a relayed moan carry the original source position or the relaying zombie's? The relayer's makes waves
  travel hop by hop, and is more natural.

### B.9 Sieges lose interest unless stimulated
**Status: built** (`UseSiegeDrive`, `--no-siege-drive`, `--siege-half-life MIN`). Differences from the proposal:
- Moans don't top up a siege. In test runs, hunting zombies within 200 m kept every siege near them at full
  interest, so sieges never ended, and the request names only human noise.
- Gunshots (600 m) and break-ins (80 m) reset interest to 1.
- A person leaving is seen and hunted as usual, and a new siege starts at 1 when they go back in.
- After giving up, a zombie ignores that building's people for an hour unless it hears a noise.

The half-life is set at 30 min: a sweep from 15 to 120 min changed how often sieges end, but not the outcome
over one day (B.14). See A.6.

**Request.** Zombies in a siege slowly lose interest. Unless a person makes a noise, fires a weapon or tries to
leave to find resources, each zombie randomly decides to stop attacking the building. The decay rate is an open
question.

**Now.** A besieging zombie renews its siege every tick in which it still detects the target. People sheltering
indoors are detected at 0.2 of the range (60 m), so a zombie at the door (≤ 15 m) keeps detecting them and the
siege is effectively indefinite.

**Proposed design.**
- **Siege drive.** Each zombie has `SiegeDrive` (0..1), set to 1 when the siege starts. It decays exponentially
  with half-life `SIEGE_DRIVE_HALF_LIFE`. Each second, the zombie gives up with probability
  `SIEGE_GIVE_UP_RATE × (1 − drive)`. A zombie that gives up goes back to wandering, with its heading away from the
  building (B.7).
- **Stimuli reset the drive to 1**, using sound events (B.8):
  - a gunshot within hearing range, including people shooting from inside;
  - a person leaving or entering the building;
  - a break-in nearby;
  - a moan from another besieger, which could top the drive up by a fraction instead of resetting it, so a siege
    can't sustain itself forever on its own moans.
- **No detection renewal.** Seeing someone through the walls no longer renews the siege; only stimuli do. A person
  visible at a window could count as a weak stimulus.
- **Interplay with B.2.** Bigger sieges do disproportionate damage, so a decaying siege of 30 zombies matters a
  lot. The half-life decides whether a horde can break a fortified house before it loses interest.
- **Starting points**: half-life 30–60 min; a gunshot resets the drive; a moan adds +0.3. Then tune with balance
  runs.

**Open question.** The decay rate, as the request says. Proposed approach: run a parameter sweep (15, 30, 60, 120
min) and report sieges started, buildings breached, deaths in breached buildings and mean siege length. Then pick
the value that gives the intended feel.

### B.10 Suggested order
1. ~~**B.7** (heading) and **B.8** (sound events and moans).~~ Built.
2. ~~**B.9** (siege drive) and **B.2** (superlinear damage).~~ Built.
3. **B.3** (hiding).
4. **B.4** (supplies), **B.5** (arms) and **B.6** (exposure and shelter). These share the "what to do next" priority
   logic, so do them together.
5. **B.1** (walls). This is the largest change and touches every move; it needs a world-cache bump and step-time
   checks.

Each step gets:
- a setting;
- constants;
- CSV columns;
- two or more balance runs per variant;
- an update to Part A of this file.

### B.11 Guns early, then silent weapons: learning that noise draws zombies
**Request** (2026-12-08, second round):
- Guns are common at first. As people find out that sound attracts zombies, they switch to other ranged weapons
  such as crossbows and bows.
- Badly outnumbered people may still use guns as a last resort.
- At home and not under siege, people avoid guns. They may use silent ranged weapons to thin out a siege.
- The goal is people who learn which tactics work: guns first, as against any other threat, then quickly learning
  to avoid noise.

**Status: built** (`UseWeaponTactics`, `--no-weapon-tactics`). See A.7 (choice, learning) and A.10 (gunshots draw
zombies).
- **Before:** guns were silent to zombies, and the only weapons.
- **Now:** gunshots draw zombies within 600 m that aren't besieging or hunting. Bows and crossbows exist (homes,
  gun shops). Each person has a fixed boldness and a learned `NoiseAversion`, and fires a gun only while boldness
  is at least their aversion, or as a last resort.

**Open questions.**
- Should people hear moans and gunfire, too? A shot nearby could warn them, and teach them by watching others.
- Should learning fade if gunfire goes unpunished for days?
- Silencers? The book treats them as unreliable; not modelled.
- Should bows be made at home? Crafting is not modelled.

### B.12 Hand weapons and close combat, by age and health
**Request.** Melee weapons can be used in close combat. A healthy person with a melee weapon can defend against one
or two zombies. Outside the 18–50 age range, or in poor health, the ability to defend with a melee weapon
decreases.

**Status: built** (`UseMeleeDefense`, `--no-melee`). See A.7 ("Contact is a fight").
- **Before:** any zombie within 1 m was a certain bite.
- **Now:** contact starts a melee round, won with probability 9A / (9A + n²). Strength A falls outside ages 18–50,
  with poor health and with tiredness.

**Open question.** Calibration: with these numbers, the 3 km test (B.14) has people winning 69–74% of contact
rounds, which turns many former bites into escapes. Whether that is too forgiving has to be judged against
how the book portrays close combat.

### B.13 Combat training and experience
**Request.** Combat training, learned skills or measured success should give a much higher chance of surviving
an encounter with a zombie.

**Status: built** (`UseCombatSkill`, `--no-skill`). See A.7 ("Skill").
- 8% of adults start trained (0.5–0.9).
- Kills and melee wins raise skill.
- Skill multiplies hit chances by (1 + skill) and melee strength by (1 + 2 × skill).

Examples of a fight against one zombie, fought until the zombie is put down or the person bitten:

| Fighter | Chance of putting the zombie down before being bitten |
|---|---|
| Untrained adult with an axe | 78% |
| Trained adult with an axe (skill 0.7) | 94% |
| Untrained adult, bare hands | 7% |

People who flee after the first won round escape more often.

### B.14 Results (3 km Fairfax, 10,000 people, 300 zombies, 1 day, 60 s steps)

Each row is one run of `zsim --pack data/fairfax-3km-pack --humans 10000 --zombies 300 --step 60 --days 1`, with
the flags in the second column. Infected, zombies disabled and zombies are counts at the end of the day; besieging
is the mean over the day.

| Variant | Flags | Infected | Zombies disabled | Zombies at end | Besieging (mean) | Sieges given up | Buildings destroyed | Step (ms) |
|---|---|---|---|---|---|---|---|---|
| Old model (before this work) | `--no-heading --no-moans --no-siege-drive --no-siege-crowd --no-weapon-tactics --no-melee --no-skill` | 18 / 39 | 44 / 38 | 274 / 301 | 270 / 288 | 0 | 0 | 470 / 517 |
| Heading, moans, siege drive, crowd damage | weapons, melee and skill off | 907 / 692 | 75 / 72 | 1132 / 920 | 670 / 556 | 29k / 24k | 1 / 8 | 488 / 458 |
| ...without siege drive | + `--no-siege-drive` | 80 | 37 | 343 | 311 | 0 | 1 | 535 |
| ...without moans | + `--no-moans` | 1342 | 85 | 1557 | 764 | 32k | 0 | 631 |
| ...without heading | + `--no-heading` | 411 | 85 | 626 | 393 | 17k | 0 | 423 |
| **Everything on (defaults)** | — | **139 / 208** | **295 / 323** | **144 / 185** | 162 / 186 | 7.3k / 8.3k | 0 | 361 / 371 |

The everything-on runs, in more detail:

| | Run 1 | Run 2 |
|---|---|---|
| Melee rounds won / lost | 398 / 139 | 472 / 208 |
| Kills by gun / bow / melee | 76 / 77 / 142 | 61 / 86 / 176 |
| Mean noise aversion (13+) | 0.19 | 0.52 |
| Mean noise aversion (gun carriers) | 0.19 | 0.48 |

**What the numbers say.**
- **The old model's low infection count was an artefact.** About 93% of zombies spent the whole day parked at the
  doors of houses with people inside, because a siege lasted as long as the zombie could see through the walls.
  The siege drive (B.9) sets them loose. That alone turns 18–39 infections a day into 80, and with the other zombie
  changes into 400–1,300.
- **Moans and heading.**
  - Without moans, the outbreak was larger in this single run (1,342). Moans pull idle zombies toward fights where
    people are often armed, instead of letting them drift into people on errands. That is one run, not a
    conclusion.
  - Heading persistence spreads zombies further: 411 infections without it.
- **Fighting back changes the picture.**
  - With bows, hand weapons and skill, people put down 295–323 zombies in a day, against about 40 in the old model.
    Melee accounts for half of those kills.
  - Every infection in these runs came from a lost melee round: infected equals melee rounds lost.
  - People win 69–74% of contact rounds.
- **Learning.** Aversion among gun carriers reached 0.19 and 0.48 by the end of the day. The switch shows in the
  kills:
  - In the first 4 hours, guns killed 50 and 42 zombies, against 36 and 27 by bow.
  - In the next 20 hours, guns killed only 26 and 19 more, against 41 and 59 by bow.
- **Step time** fell, because there are fewer zombies to update.

**Siege half-life sweep** (`--siege-half-life MIN`, everything else on; two runs each):

| Half-life | Infected | Zombies disabled | Besieging (mean) | Sieges given up | Mean hiding |
|---|---|---|---|---|---|
| 15 min | 174 / 237 | 289 / 327 | 176 / 181 | 10.7k / 10.9k | 574 / 603 |
| 30 min (default) | 139 / 208 | 295 / 323 | 162 / 186 | 7.3k / 8.3k | 639 / 637 |
| 60 min | 129 / 178 | 274 / 263 | 158 / 204 | 5.1k / 6.6k | 612 / 752 |
| 120 min | 187 / 169 | 268 / 296 | 206 / 167 | 4.6k / 3.8k | 912 / 678 |

- The half-life sets how often sieges end: 2.5 times as many give up at 15 minutes as at 120.
- It barely changes how many zombies are besieging at a time, or the outcome. The differences in infections are
  smaller than the spread between two runs of the same setting.
- Over one day on this map, nothing argues for moving away from 30 minutes. A longer half-life may matter over
  several days, when food runs out and people must leave besieged homes (B.4); test it again then.

**Not yet checked.**
- Longer runs (several days), including the half-life again.
- The 8 km map at 60k people.

### B.15 Results: walls, hiding, families, crafting, hearing (2026-12-09)

Two runs per variant of `zsim --pack data/fairfax-3km-pack --humans 10000 --zombies 300 --step 60 --days 0.5`
(script `data/runs/run_final.sh`), all features on except the one named. Infected, zombies disabled and things made
are counts at 12:00 on day 0.5; hiding, in-walls and hearers are means over the run; hide breaks and sound re-plans
are totals. Per-run values, then the mean.

| Variant | Flag | Infected | Zombies disabled | Hiding | People in walls | Hide breaks | Sound re-plans | Step (ms) |
|---|---|---|---|---|---|---|---|---|
| **Everything on** | — | 283 / 383 (**333**) | 366 / 446 (406) | 163 | 13 | 4,162 | 1,861 | 799 |
| No hearing | `--no-hearing` | 615 / 434 (**524**) | 590 / 482 (536) | 171 | 4 | 5,076 | 0 | 757 |
| No passer-by rule | `--no-hide-passerby` | 206 / 298 (**252**) | 301 / 359 (330) | 890 | 7 | 0 | 2,553 | 754 |
| No family alignment | `--no-kin-align` | 249 / 377 (**313**) | 368 / 447 (408) | 170 | 11 | 4,910 | 1,189 | 734 |
| No crafting | `--no-crafting` | 344 / 698 (**521**) | 396 / 535 (466) | 163 | 4.5 | 4,163 | 2,305 | 842 |
| No solid walls | `--no-solid-walls` | 144 / 107 (**126**) | 282 / 259 (270) | 154 | 517 | 4,445 | 384 | 567 |

With everything on, people made 3,270 spears, 850 bows and 5,110 arrows in the half day (means), and killed
84 zombies with guns, 54 with bows and 268 hand to hand. Step times are from 6 runs sharing the CPU.

**What the numbers say.**
- **Hearing protects.** Without it the outbreak is 1.6 times larger (524 vs 333). About 13,000 people a step
  remember a recent moan or gunshot, and about 1,900 routes a half-day are re-planned around one.
- **Crafting protects**, though the two runs without it differ widely (344 and 698). Spears raise melee strength
  from 0.45–0.6 to 0.75, and most infections come from lost close fights.
- **Solid walls make the outbreak larger** (333 vs 126), probably because people fleeing can no longer cut
  straight through blocks, and someone cornered against a wall can't get away (not measured separately). The
  walls also cost about 230 ms a step.
- **The passer-by rule** cuts hiding from about 890 people to 160 (4,200 hides ended by someone walking past).
  Infections are a little higher with it (333 vs 252), and the runs overlap.
- **Family alignment** shows no clear effect on infections (313 without vs 333 with, runs overlapping). Its
  purpose is how families move (together and in one direction), not the count.


### B.16 Results: picking things up off the ground (2026-12-09)

Two runs each of `zsim --pack data/fairfax-3km-pack --humans 10000 --zombies 300 --step 60 --days 0.5` (script
`data/runs/run_items.sh`), with ground items (A.13) on and with `--no-ground-items`. The build includes wall
following (A.11) as it stood at the time, in both variants. Counts at 12:00 on day 0.5. Per-run values, then the
mean.

| Variant | Infected | Zombies disabled | Piles left on the ground | Step (ms) |
|---|---|---|---|---|
| **Picking up on** | 172 / 194 (**183**) | 297 / 320 (309) | 393 / 431 (412) | 371 / 286 |
| Off (`--no-ground-items`) | 485 / 261 (**373**) | 452 / 376 (414) | 947 / 539 (743) | 753 / 334 |

- **Fewer people infected with pickup on, in both runs** (172 and 194 against 261 and 485). One run without it
  was much larger than the other, so the size of the effect is uncertain; its direction is consistent.
  The likely reason is that the guns, rounds and better hand weapons of the dead are taken up by the
  living rather than left lying; this wasn't measured separately.
- **Piles still build up** with pickup on: someone who dies outdoors now leaves up to six piles (gun, rounds,
  bow, arrows, hand weapon, food and water), and a pile nobody wants stays (a kitchen knife among people who
  already carry one, rounds when nobody nearby has a gun).
- **The MFC's 50 random road supplies** are now taken by passers-by: with no zombies (from midnight, so 10 m
  notice range), 33 were gone in the first half hour and 39 in two hours; the other 11 lay where nobody who
  wanted them came by.
- **No measurable cost**: step times follow the size of the outbreak, not the feature.

### B.17 Results: calming down and scavenging rounds (2026-12-12, Windows)
Two runs per variant. "Before" means `--no-calm-down --no-scavenge-rounds`.

**Scavenging, 8 km Fairfax, 10,000 people, 5-minute steps, 4 days**

| | Trips | Buildings per trip | Food carried home |
|---|---|---|---|
| Rounds | 1,645 / 1,513 | 1.63 / 1.55 | 4.82 / 4.84 days |
| Before | 1,883 / 1,982 | 1.00 / 0.98 | 3.69 / 3.91 days |

**Scavenging, 3 km Fairfax, census population (about 64,000 people), 1-minute steps, 6 hours**

| | Trips | Buildings per trip | Food carried home |
|---|---|---|---|
| Rounds | 11,017 / 10,938 | 6.3 | 2.2 days |
| Before | 26,193 / 28,396 | 1.0 | 0.9 days |

- In the dense case, the buildings nearby are soon emptied, so trips go on from building to building.
- The first version of the rounds ended 40% of trips after one building: "no next building found" (most homes are
  locked) or "already tired". Two changes fixed that: the fallback to the nearest shop, workplace or school, and
  resting to 60% before setting out. After them, 96% of trips ended with full loads.

**Fleeing, 3 km Fairfax, 10,000 people, 300 zombies, 1-minute steps, 1 day** (hourly samples)

| | Mean fleeing | Peak fleeing |
|---|---|---|
| Calm down | 66 / 71 | 378 / 422 |
| Before | 86 / 95 | 485 / 548 |

Infections varied too much between runs to compare: 275 and 417 with calming down, 304 and 307 before.

**Step times:** no slowdown was seen. Eight runs shared the machine, so the timings are rough.
**The scavenging trigger** (`UseScavengeTrigger`), against `--no-scavenge-trigger`. Two runs each; rounds and
calming down are on in both.

| | Trips | Buildings per trip | Food carried home | Infected |
|---|---|---|---|---|
| 8 km, 10,000 people, 10 zombies, 4 days: trigger | 8,494 / 7,688 | 1.9 / 1.6 | 4.83 / 4.89 | 40 / 20 |
| 8 km: trigger with the quiet rule | 7,830 / 7,573 | 1.7 / 1.8 | 4.89 / 4.87 | 20 / 17 |
| 8 km: old trigger | 1,488 / 1,425 | 1.7 / 1.6 | 4.77 / 4.76 | 27 / 21 |
| 3 km, 10,000 people, 300 zombies, 2 days: trigger | 4,298 / 4,674 | 3.5 / 4.2 | 4.34 / 4.18 | 467 / 433 |
| 3 km: trigger with the quiet rule | 4,470 / 5,147 | 3.9 / 4.5 | 4.26 / 4.09 | 263 / 317 |
| 3 km: old trigger | 1,015 / 842 | 1.9 / 2.1 | 3.95 / 3.91 | 224 / 289 |

Rested people now go out to top up before they run short, so there are 4–5 times as many trips. With zombies
about, infections rise by about 70%: more people are outside. The quiet rule (topping up only when no zombie
has been seen for 30 minutes and none is in sight) brings infections back to the old level (263 / 317, against 224 / 289),
with as many trips as before.
**Group caches** (`UseGroupCaches`), against `--no-group-caches`. Two runs each; all the other changes above are on
in both. "Per member" is the mean over caches of the stock divided by its users.

| | Trips | Food carried home | Caches | Per member | Infected |
|---|---|---|---|---|---|
| 8 km, 10,000 people, 10 zombies, 6 days: caches | 21,044 / 21,271 | 4.52 / 4.53 | 692 / 713 | 8.8 / 8.9 days | 30 / 28 |
| 8 km: no caches | 16,493 / 16,000 | 4.85 / 4.82 | | | 36 / 53 |
| 3 km, 10,000 people, 300 zombies, 3 days: caches | 22,331 / 17,696 | 3.17 / 3.32 | 761 / 670 | 6.1 / 6.5 days | 400 / 393 |
| 3 km: no caches | 8,717 / 9,560 | 4.16 / 3.99 | | | 453 / 280 |

- 70-80% of groups keep a cache. The others have fewer than 2 members for whom it is their strongest group.
- Stocking caches to 10 days per member adds trips: 30% more on the 8 km pack, about twice as many on the denser
  3 km pack.
- The quiet rule keeps the outbreak where it was: infections overlap between the variants.
- Some caches are empty (lowest 0), so rationing applies to them.
- Food put in over 6 days: 65,000 person-days. It jumps on day 5, when the taps fail and water starts going in.

### B.18 Results: late-stage worlds (2026-12-12, Windows)
3 km Fairfax, 20,000 people before the outbreak, `--late 90` (start 10:00, mid-March), 5-minute steps.

**Zombie count.** With the decisions doc's killed share (10-20%), about 10,000 zombies faced 560 survivors and the
compounds fell within the day. Runs of 12 hours with the count set by `--late-zombies` (no settling):

| Zombies | People bitten | Zombies destroyed | Buildings destroyed since |
|---|---|---|---|
| 11,575 (10-20% killed) | 123 of 566 | 1,208 | 63 |
| 6,000 | 94 of 545 | 1,000 | 85 |
| 3,000 | 37 of 535 | 780 | 37 |
| 1,500 | 28 of 556 | 760 | 24 |

Turning moans off didn't help (193 bitten), so it is density, not moan waves: crowds of 20 at one house do about
300 HP an hour, about what 10 people repair. The killed share is now 0.85 x (1 - e^(-T/15)), about 2,000 zombies
at day 90 here.

**Two days, as built** (6 hours of settling first; two runs):

| | Start | Day 1 | Day 2 |
|---|---|---|---|
| People | 556 / 522 | 499 / 491 | 455 / 478 |
| Zombies | 1,624 / 1,488 | 927 / 1,036 | 741 / 783 |
| Groups with a cache | 43 / 47 | 40 / 45 | 37 / 43 |
| Cache stock per member | 11.4 / 10.5 days | 11.2 / 9.9 | 10.5 / 9.9 |

- Losses slow on day 2 as survivors thin out the zombies. In the 10,000-zombie test, most of those bitten were
  defending or fleeing a compound whose building had been breached; about a fifth were out scavenging.
- Mean zombie decay at day 90 is about 19-21% (a winter start), and mean fieldcraft about 55%.
- **Speed:** a late world always has fighting somewhere, so many entities are on the fine level: about 0.4 s per
  5-minute step with 1,500-3,000 zombies, 1.2-1.9 s with 10,000. Building the world and settling takes about 25 s.
**Normal worlds** are about unchanged by the new all-world rules (decay weakening, fieldcraft, ruins). 3 km, 10,000
people, 300 zombies, 2 days, 5-minute steps, against `--no-decay-weakens --no-fieldcraft --no-ruins
--no-late-scavenging`:

| | Infected | Zombies destroyed | Trips |
|---|---|---|---|
| New rules | 277 / 265 | 522 / 527 | 11,393 / 11,427 |
| Without | 248 / 297 | 498 / 555 | 11,901 / 12,481 |

Early zombies have decayed only about 2% and fieldcraft has grown to about 2%, so the rules hardly act yet.

### B.19 Results: slow decay and every death rising (2026-12-13, Windows)
Two runs per variant; 3 km Fairfax pack, 5-minute steps, 2 days.

**Normal worlds** (10,000 people, 300 zombies), bitten after 2 days:

| Variant | Run 1 | Run 2 |
|---|---|---|
| New rules (slow decay, dead rise) | 222 | 392 |
| Without (`--no-slow-decay --no-dead-rise`) | 369 | 261 |

No meaningful difference: in two days nobody died of thirst, hunger or betrayal, so no corpse rose, and decay over
two days is negligible either way (mean 0.001 against 0.016).

**Late worlds** (20,000 people), slow decay now applies to the history too:

| | Day 90 | Day 365 |
|---|---|---|
| Mean zombie decay at the start | 0.022 (was about 0.2) | 0.157 (nearly all collapsed before) |
| Zombies at the start | 1,562 / 1,407 | 1,427 / 1,551 (was 18) |
| Survivors: start, after 2 days | 537 → 450, 528 → 369 | 542 → 452, 544 → 465 |
| Bitten in 2 days | 87 / 159 | 90 / 79 |

A year-old world now keeps its zombies. Losses at day 90 are at or above the old runs (101 and 44 of about 540)
because the zombies are barely weakened; the killed share (`LATE_KILLED_MAX`) is unchanged and may need lowering
with barriers (`GROUP-POLITICS-DECISIONS.md` U).

**Rising** is covered by `tests/dead_test.cpp`: a body outdoors rises with the person's name where they fell; one
beside a resting person is dealt with; one alone indoors rises inside and leaves by the door; without
`UseDeadRise` nothing rises. A V12 save and load round trip works; it had no corpses lying at the time of saving.

### B.20 Results: zombie pressure, knowledge of other groups and standing (2026-12-13, Windows)
Two runs per variant; 5-minute steps. Nothing acts on these values yet (A.16), so survival is unchanged within run-to-run
variation.

**Normal worlds** (3 km pack, 10,000 people, 300 zombies, 3 days):

| | Run 1 | Run 2 |
|---|---|---|
| Groups at day 3 | 999 | 1,080 |
| Groups that know another | 895 | 947 |
| Contacts (each way) | 63,287 | 74,729 |
| Hostile / allied | 74 / 11 | 33 / 3 |
| Mean zombie pressure (calm groups) | 0.031 (942 calm) | 0.024 (1,033 calm) |

In a suburb almost every group sees its neighbours within a day. The zombies are few and mostly put down by day 3
(about 50 left), so pressure is low and nearly every group is calm. A first version counted any scavenging within
200 m of a group's buildings as trespass, at -0.02 per update; with it, 757 and 446 contacts were hostile by day 3,
neighbours turning hostile just for living on the same street. Trespass now needs a scavenger heading for one of the
group's own buildings.

**Late worlds** (8 km pack, 20,000 people, 7 days; about 45 groups and 530 survivors at the start):

| | Day 90, run 1 | Day 90, run 2 | Day 365, run 1 | Day 365, run 2 |
|---|---|---|---|---|
| Groups that know another: start, day 7 | 4, 16 | 0, 2 | 4, 14 | 1, 13 |
| Contacts at day 7 (hostile) | 21 (0) | 2 (0) | 20 (0) | 17 (3) |
| Mean pressure: start, day 7 | 0.15, 0.49 | 0.14, 0.70 | 0.14, 0.49 | 0.12, 0.41 |
| Calm groups at day 7 | 11 of 41 | 9 of 38 | 10 of 44 | 19 of 43 |
| World pressure | 0.075 → 0.064 | 0.075 → 0.064 | 0.073 → 0.058 | 0.072 → 0.058 |

These groups are about 2 km apart, so most still know no one after a week; they learn of each other slowly through
scavengers. Pressure rises over the week as the roughly 1,600 zombies find the compounds. (These runs used the first
trespass rule; there are too few contacts for that to matter.)

**Cost:** the social update averaged 2.8 and 2.7 ms in day-90 worlds against 2.5 ms with `--no-group-standing`, and
about 5 ms in the normal worlds. That is noise next to 150-250 ms steps.

**Tests:** `tests/standing_test.cpp` runs an 8 km normal world overnight (197 groups, 1,362 contacts). It checks that
every contact is another live group with a standing in -1..1, that pressure is finite and not negative, that the
stats match the groups, that a V13 save keeps pressure, contacts and standing, and that without `UseGroupStanding`
nothing is tracked.
