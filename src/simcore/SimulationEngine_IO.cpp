#include "SimulationEngine.h"
#include "SimWorldLoader.h"
#include <algorithm>

void SimulationEngine::Serialize(SimArchive& ar)
{
    PriorityLock lock(*this);
    if (ar.IsStoring()) {
        // Header
        std::string magic = "ZOMBIESIM_V14";   // V14 = + group names / chosen leaders, barriers, generators; V13 = + zombie pressure, groups' contacts and standing; V12 = + corpses, zombies indoors; V11 = + late stage, fieldcraft, decay rate; V10 = + group caches; V3 = V2 + start date, energy; V4 = V3 + society; V5 = + zombie targets; V6 = + building height/POI; V7 = + homes; V8 = + building access; V9 = + zombie heading, moans, siege drive
        HelperSerializeString(ar, magic);

        HelperSerializeParams(ar, m_Params);

        // Grid
        int gridSize = (int)WorldGrid.size();
        ar << gridSize;
        for (auto& n : WorldGrid) HelperSerializeGridNode(ar, n);

        // Buildings
        int bCount = (int)m_Buildings.size();
        ar << bCount;
        for (auto& b : m_Buildings) {
            ar << b.ID << b.Floors << b.IsSecure << b.IsDestroyed << b.Health << b.MaxHealth;
            ar << b.MaxOccupants << b.CurrentOccupants << b.ResidentGroupID;
            ar << (int)b.type;
            // NEW: Resources
            ar << b.FoodStoreDays << b.BottledWaterDays << b.GunStore << b.AmmoStore;
            HelperSerializePolygon(ar, b.geometry);
        }

        // Roads
        int rCount = (int)m_Roads.size();
        ar << rCount;
        for (auto& r : m_Roads) {
            ar << r.ID << (int)r.type;
            HelperSerializeString(ar, r.name);
            HelperSerializePolygon(ar, r.geometry);
        }

        // Humans
        int hCount = (int)Humans.size();
        ar << hCount;
        for (auto& h : Humans) HelperSerializeHuman(ar, h);

        // Zombies
        int zCount = (int)Zombies.size();
        ar << zCount;
        for (auto& z : Zombies) HelperSerializeZombie(ar, z);

        // NEW: Resources (Dropped items)
        int resCount = (int)m_Resources.size();
        ar << resCount;
        for (auto& r : m_Resources) {
            ar << r.ID << (int)r.Type << r.X << r.Y << r.Amount << r.IsActive;
        }

        // V3: appended so V2 files still load (missing values fall back to defaults).
        ar << m_Params.StartYear << m_Params.StartMonth << m_Params.StartDay;
        for (auto& h : Humans) ar << h.Energy << h.EnergyCapacity;

        // V4: building use, people's identity/goals/group memberships, and the groups.
        for (auto& b : m_Buildings) ar << b.SchoolLevel << b.IsShop << b.CenterX << b.CenterY << b.Area << b.HouseholdCapacity;
        for (auto& h : Humans) {
            ar << h.Age << h.Sex << h.FamilyID << h.HomeBuildingID << h.Loyalty << h.HealthHP;
            ar << h.Goal << h.GoalHumanID << h.GoalX << h.GoalY << h.ShelterBuildingID;
            ar << h.PlaceKey << h.PlaceDwellSeconds << h.NumGroups;
            for (int g = 0; g < h.NumGroups; ++g)
                ar << h.Groups[g].GroupID << h.Groups[g].Allegiance << h.Groups[g].JoinedDay << h.Groups[g].TenureDays << h.Groups[g].Order;
        }
        ar << (int)m_Groups.size();
        for (auto& g : m_Groups) ar << g.Active << g.FoundedDay;
        ar << m_LastShelterDay;
        // V5: where each hunting/following zombie last saw its target (without it, they all headed for (0,0) after loading).
        for (auto& z : Zombies) ar << z.LastSeenX << z.LastSeenY;
        // V6: region-pack building data (height drives the 3D view; POI kind marks real stores etc.).
        for (auto& b : m_Buildings) ar << b.HeightM << b.Poi;
        // V7: households' homes (point + address), each person's home, buildings' OSM address and household count.
        for (auto& b : m_Buildings) ar << b.HouseNumber << b.Street << b.Households;
        ar << (std::uint64_t)m_Homes.size();
        for (auto& hm : m_Homes) ar << hm.Building << hm.X << hm.Y << hm.Address << hm.GeneratedAddress;
        for (auto& h : Humans) ar << h.HomeID << h.OutingKind << h.OutingBuilding;
        // V8: building access (locks, broken doors, barricades) and who is indoors.
        for (auto& b : m_Buildings) ar << b.OpenToOutsiders << b.DoorBroken << b.BarricadeFamily << b.BarricadeGroup << b.BarricadeMinutes;
        for (auto& h : Humans) ar << h.InsideBuilding << h.LastZombieSeenSeconds;
        ar << (std::int64_t)m_BreakIns.load();   // 64-bit counters: the size of long on Linux, where V9 began
        // V9: zombie heading habit, moans and siege interest.
        for (auto& z : Zombies) ar << z.WanderSeconds << z.MoanWave << z.PendingMoanWave << z.FollowingSound << z.SiegeBuilding << z.SiegeDrive << z.SiegeBoredSeconds;
        ar << (int)m_NextMoanWave.load() << (std::int64_t)m_SiegesAbandoned.load();
        // V9 (cont.): weapons, noise lessons and combat skill.
        for (auto& z : Zombies) ar << z.StunSeconds;
        for (auto& h : Humans) ar << h.Bows << h.Arrows << h.MeleeType << h.Weapon << h.CombatSkill << h.NoiseAversion << h.ZombiesDrawn << h.SeenAtShot << h.LastShotSeconds
                                  << h.GunType << h.BowType << h.CraftItem << h.CraftHours
                                  << h.HeardX << h.HeardY << h.HeardSeconds << h.HeardKind;
        for (auto& b : m_Buildings) ar << b.BowStore << b.ArrowStore << b.MeleeStore;
        for (long v : { m_Stats.MeleeWins, m_Stats.MeleeLosses, m_Stats.KillsGun, m_Stats.KillsBow, m_Stats.KillsMelee })
            ar << (std::int64_t)v;
        ar << (std::int64_t)m_SpearsMade.load() << (std::int64_t)m_BowsMade.load() << (std::int64_t)m_ArrowsMade.load();
        // V9 (cont.): names, as text (zombies: who they were).
        for (auto& h : Humans) ar << SimNames::FirstText(h.Name) << SimNames::FamilyBase(h.Name) << SimNames::NickSaved(h.Name);
        for (auto& z : Zombies) ar << SimNames::FirstText(z.Name) << SimNames::FamilyBase(z.Name) << SimNames::NickSaved(z.Name) << z.FormerAge << z.FormerSex;
        // V9 (cont.): what each pile on the ground is (gun, bow or hand weapon type).
        for (auto& r : m_Resources) ar << r.Kind;
        // V10: each group's cache building and what has gone into caches.
        for (auto& g : m_Groups) ar << (std::int32_t)g.CacheBuildingID;
        ar << (std::int64_t)m_CacheDepositCentidays.load();
        // V11: late-stage world (days since the outbreak, decay rate) and each person's fieldcraft.
        ar << m_Params.LateStageDays << m_Params.ZombieDecayScale;
        for (auto& h : Humans) ar << h.Fieldcraft;
        // V12: zombies that rose indoors, and the dead not yet risen.
        for (auto& z : Zombies) ar << (std::int32_t)z.InsideBuilding;
        ar << (std::int32_t)m_Corpses.size();
        for (auto& c : m_Corpses) ar << c.X << c.Y << c.RiseDay << c.WorkSeconds << (std::int32_t)c.HumanID << (std::int32_t)c.Building;
        // V13: each group's zombie pressure and the groups it knows of, with its standing toward them.
        for (auto& g : m_Groups) {
            ar << g.Pressure << (std::int32_t)g.Contacts.size();
            for (auto& c : g.Contacts)
                ar << (std::int32_t)c.Group << c.FirstDay << c.LastDay << c.LastX << c.LastY << (std::int32_t)c.MostSeen << c.Saw << c.Standing;
        }
        // V14: group names, chosen leaders and who made each group; player-built barriers; generators and cables.
        for (auto& g : m_Groups) { HelperSerializeString(ar, g.Name); ar << g.LeaderFixed << g.PlayerMade << (std::int32_t)g.LeaderID; }
        SerializeBarriers(ar, false);
        SerializePower(ar, false);

    }
    else {
        // Loading
        std::string magic;
        HelperSerializeString(ar, magic);
        const bool isV14 = (magic == "ZOMBIESIM_V14");
        const bool isV13 = (magic == "ZOMBIESIM_V13") || isV14;
        const bool isV12 = (magic == "ZOMBIESIM_V12") || isV13;
        const bool isV11 = (magic == "ZOMBIESIM_V11") || isV12;
        const bool isV10 = (magic == "ZOMBIESIM_V10") || isV11;
        const bool isV9 = (magic == "ZOMBIESIM_V9") || isV10;
        const bool isV8 = (magic == "ZOMBIESIM_V8") || isV9;
        const bool isV7 = (magic == "ZOMBIESIM_V7") || isV8;
        const bool isV6 = (magic == "ZOMBIESIM_V6") || isV7;
        const bool isV5 = (magic == "ZOMBIESIM_V5") || isV6;
        const bool isV4 = (magic == "ZOMBIESIM_V4") || isV5;
        const bool isV3 = (magic == "ZOMBIESIM_V3") || isV4;   // Each version is a superset of the one before
        const bool isV2 = (magic == "ZOMBIESIM_V2") || isV3;   // V3 is a superset of V2

        HelperSerializeParams(ar, m_Params);

        // Grid
        int gridSize; ar >> gridSize;
        WorldGrid.resize(gridSize);
        UpdateGridGeometry();
        for (int i = 0; i < gridSize; i++) HelperSerializeGridNode(ar, WorldGrid[i]);

        // Buildings
        int bCount; ar >> bCount;
        m_Buildings.resize(bCount);
        for (int i = 0; i < bCount; i++) {
            ar >> m_Buildings[i].ID >> m_Buildings[i].Floors >> m_Buildings[i].IsSecure >> m_Buildings[i].IsDestroyed >> m_Buildings[i].Health >> m_Buildings[i].MaxHealth;
            ar >> m_Buildings[i].MaxOccupants >> m_Buildings[i].CurrentOccupants >> m_Buildings[i].ResidentGroupID;
            int type; ar >> type; m_Buildings[i].type = (BuildingType)type;

            if (isV2) {
                ar >> m_Buildings[i].FoodStoreDays >> m_Buildings[i].BottledWaterDays >> m_Buildings[i].GunStore >> m_Buildings[i].AmmoStore;
            }
            else {
                m_Buildings[i].FoodStoreDays = 0; m_Buildings[i].BottledWaterDays = 0; m_Buildings[i].GunStore = 0; m_Buildings[i].AmmoStore = 0;
            }
            HelperSerializePolygon(ar, m_Buildings[i].geometry);
        }

        // Roads
        int rCount;
        ar >> rCount;
        m_Roads.resize(rCount);
        for (int i = 0; i < rCount; i++) {
            ar >> m_Roads[i].ID;
            int type; ar >> type; m_Roads[i].type = (RoadType)type;
            HelperSerializeString(ar, m_Roads[i].name);
            HelperSerializePolygon(ar, m_Roads[i].geometry);
        }

        // Humans
        int hCount;
        ar >> hCount;
        Humans.resize(hCount);
        m_HumanGridsDirty = true;
        for (int i = 0; i < hCount; i++) HelperSerializeHuman(ar, Humans[i]);

        // Zombies
        int zCount; ar >> zCount;
        Zombies.resize(zCount);
        m_ZombieSepDirty = true;
        for (int i = 0; i < zCount; i++) HelperSerializeZombie(ar, Zombies[i]);

        // NEW: Resources
        m_Resources.clear(); m_ItemsDirty = true;
        if (isV2) {
            int resCount;
            ar >> resCount;
            m_Resources.resize(resCount);
            for (int i = 0; i < resCount; i++) {
                int rType;
                ar >> m_Resources[i].ID >> rType >> m_Resources[i].X >> m_Resources[i].Y >> m_Resources[i].Amount >> m_Resources[i].IsActive;
                m_Resources[i].Type = (ResourceType)rType;
            }
        }

        if (isV3) {
            ar >> m_Params.StartYear >> m_Params.StartMonth >> m_Params.StartDay;
            for (auto& h : Humans) ar >> h.Energy >> h.EnergyCapacity;
        }
        else {
            SimParams defaults;   // Older saves: assume today's date and fully rested people
            m_Params.StartYear = defaults.StartYear; m_Params.StartMonth = defaults.StartMonth; m_Params.StartDay = defaults.StartDay;
            for (auto& h : Humans) { h.Energy = 1.0; h.EnergyCapacity = 1.0; }
        }
        if (isV4) {
            for (auto& b : m_Buildings) ar >> b.SchoolLevel >> b.IsShop >> b.CenterX >> b.CenterY >> b.Area >> b.HouseholdCapacity;
            for (auto& h : Humans) {
                ar >> h.Age >> h.Sex >> h.FamilyID >> h.HomeBuildingID >> h.Loyalty >> h.HealthHP;
                ar >> h.Goal >> h.GoalHumanID >> h.GoalX >> h.GoalY >> h.ShelterBuildingID;
                ar >> h.PlaceKey >> h.PlaceDwellSeconds >> h.NumGroups;
                h.NumGroups = (std::min)((std::max)(h.NumGroups, 0), MAX_GROUPS_PER_HUMAN);
                for (int g = 0; g < h.NumGroups; ++g)
                    ar >> h.Groups[g].GroupID >> h.Groups[g].Allegiance >> h.Groups[g].JoinedDay >> h.Groups[g].TenureDays >> h.Groups[g].Order;
            }
            int groupCount = 0; ar >> groupCount;
            m_Groups.assign((std::max)(0, groupCount), SimGroup());
            for (int g = 0; g < (int)m_Groups.size(); ++g) { m_Groups[g].ID = g; ar >> m_Groups[g].Active >> m_Groups[g].FoundedDay; }
            ar >> m_LastShelterDay;
        }
        else {
            // Older saves have no households: everyone treats where they are now as home.
            m_Groups.clear();
            m_LastShelterDay = -1;
            for (auto& h : Humans) {
                h.FamilyID = -1; h.HomeBuildingID = -1; h.ShelterBuildingID = -1;
                h.HomeX = h.X; h.HomeY = h.Y; h.HasHome = true;
                h.Goal = GOAL_AT_HOME; h.GoalHumanID = -1; h.NumGroups = 0;
            }
        }
        if (isV5) {
            for (auto& z : Zombies) ar >> z.LastSeenX >> z.LastSeenY;
        } else {
            // Last-seen positions weren't saved: hunting/following zombies forget their target and wander.
            for (auto& z : Zombies) {
                if (z.State == Z_HUNTING || z.State == Z_FOLLOWING) { z.State = Z_WANDERING; z.TargetHumanID = -1; z.WaitTimer = 0; }
                z.LastSeenX = z.X; z.LastSeenY = z.Y;
            }
        }
        if (isV6) for (auto& b : m_Buildings) ar >> b.HeightM >> b.Poi;
        m_Homes.clear();
        if (isV7) {
            for (auto& b : m_Buildings) ar >> b.HouseNumber >> b.Street >> b.Households;
            std::uint64_t nh = 0; ar >> nh;
            if (nh > (1ull << 26)) throw std::runtime_error("Corrupt save (homes)");
            m_Homes.resize((size_t)nh);
            for (auto& hm : m_Homes) ar >> hm.Building >> hm.X >> hm.Y >> hm.Address >> hm.GeneratedAddress;
            for (auto& h : Humans) {
                ar >> h.HomeID >> h.OutingKind >> h.OutingBuilding;
                if (h.HomeID >= (int)m_Homes.size()) h.HomeID = -1;
                if (h.OutingBuilding >= (int)m_Buildings.size()) { h.OutingBuilding = -1; h.OutingKind = OUTING_NONE; }
            }
        } else {
            for (auto& h : Humans) h.HomeID = -1;   // Older saves: home is the building centre, no address
        }
        if (isV8) {
            for (auto& b : m_Buildings) ar >> b.OpenToOutsiders >> b.DoorBroken >> b.BarricadeFamily >> b.BarricadeGroup >> b.BarricadeMinutes;
            for (auto& h : Humans) { ar >> h.InsideBuilding >> h.LastZombieSeenSeconds; if (h.InsideBuilding >= (int)m_Buildings.size()) h.InsideBuilding = -1; }
            std::int64_t breakIns = 0; ar >> breakIns; m_BreakIns = (long)breakIns;
        } else {
            // Older saves: locks drawn now; people standing in a building count as having gone in.
            InitializeBuildingAccess();
            for (auto& h : Humans) h.InsideBuilding = IntactBuildingAt(h.X, h.Y);
        }
        if (isV9) {
            for (auto& z : Zombies) {
                ar >> z.WanderSeconds >> z.MoanWave >> z.PendingMoanWave >> z.FollowingSound >> z.SiegeBuilding >> z.SiegeDrive >> z.SiegeBoredSeconds;
                if (z.SiegeBuilding >= (int)m_Buildings.size()) z.SiegeBuilding = -1;
            }
            int wave = 0; std::int64_t abandoned = 0; ar >> wave >> abandoned;
            m_NextMoanWave = wave; m_SiegesAbandoned = (long)abandoned;
            for (auto& z : Zombies) ar >> z.StunSeconds;
            for (auto& h : Humans) ar >> h.Bows >> h.Arrows >> h.MeleeType >> h.Weapon >> h.CombatSkill >> h.NoiseAversion >> h.ZombiesDrawn >> h.SeenAtShot >> h.LastShotSeconds
                                      >> h.GunType >> h.BowType >> h.CraftItem >> h.CraftHours
                                      >> h.HeardX >> h.HeardY >> h.HeardSeconds >> h.HeardKind;
            for (auto& b : m_Buildings) ar >> b.BowStore >> b.ArrowStore >> b.MeleeStore;
            for (long* v : { &m_Stats.MeleeWins, &m_Stats.MeleeLosses, &m_Stats.KillsGun, &m_Stats.KillsBow, &m_Stats.KillsMelee }) {
                std::int64_t x = 0; ar >> x; *v = (long)x;
            }
            std::int64_t sp = 0, bw = 0, ar_ = 0; ar >> sp >> bw >> ar_;
            auto readName = [&](PersonName& n) {
                std::string f, fam, nick; ar >> f >> fam >> nick;
                n.First = SimNames::FindFirst(f); n.Family = SimNames::FindFamily(fam); n.Nick = SimNames::FindNick(nick, n);
                if (n.Family == PersonName::NONE) n.First = PersonName::NONE;   // Not in the tables any more: named again
            };
            for (auto& h : Humans) readName(h.Name);
            for (auto& z : Zombies) { readName(z.Name); ar >> z.FormerAge >> z.FormerSex; }
            m_SpearsMade = (long)sp; m_BowsMade = (long)bw; m_ArrowsMade = (long)ar_;
            for (auto& r : m_Resources) { ar >> r.Kind; if ((int)r.Type < 0 || (int)r.Type >= RES_TYPE_COUNT) r.IsActive = false; }
        } else {
            // Older saves: a fresh start for these (besiegers get full interest in the building they're at).
            m_NextMoanWave = 0; m_SiegesAbandoned = 0;
            // No weapons other than guns and no training recorded: everyone 13+ gets something improvised, as at spawn.
            std::mt19937 profileRng(12345u);
            for (auto& h : Humans) InitCombatProfile(h, profileRng);
            for (auto& z : Zombies) {
                z.WanderSeconds = ZOMBIE_HEADING_PERSIST_SECONDS; z.MoanWave = z.PendingMoanWave = -1; z.FollowingSound = false;
                z.SiegeBoredSeconds = 0.0; z.SiegeDrive = 0.0; z.SiegeBuilding = -1;
                if (z.State == Z_WAITING && z.TargetHumanID >= 0 && z.TargetHumanID < (int)Humans.size()) {
                    z.SiegeBuilding = ShelterBuildingOf(Humans[z.TargetHumanID]);
                    z.SiegeDrive = z.SiegeBuilding >= 0 ? 1.0 : 0.0;
                }
            }
        }
        if (isV10) {
            for (auto& g : m_Groups) { std::int32_t cb = -1; ar >> cb; g.CacheBuildingID = (cb >= 0 && cb < (int)m_Buildings.size()) ? cb : -1; }
            std::int64_t dep = 0; ar >> dep; m_CacheDepositCentidays = (long long)dep;
        } else {
            for (auto& g : m_Groups) g.CacheBuildingID = -1;   // Older saves: caches are chosen at the next social update
            m_CacheDepositCentidays = 0;
        }
        if (isV11) {
            ar >> m_Params.LateStageDays >> m_Params.ZombieDecayScale;
            for (auto& h : Humans) ar >> h.Fieldcraft;
        } else {
            m_Params.LateStageDays = 0.0; m_Params.ZombieDecayScale = 1.0;   // Older saves: a normal world, no fieldcraft yet
            for (auto& h : Humans) h.Fieldcraft = 0.0f;
        }
        m_Corpses.clear();
        m_IndoorZombieAt.clear();
        if (isV12) {
            for (auto& z : Zombies) { std::int32_t b = -1; ar >> b; z.InsideBuilding = (b >= 0 && b < (int)m_Buildings.size()) ? b : -1; }
            std::int32_t n = 0; ar >> n;
            for (std::int32_t k = 0; k < n; ++k) {
                Corpse c; std::int32_t hid = -1, cb = -1;
                ar >> c.X >> c.Y >> c.RiseDay >> c.WorkSeconds >> hid >> cb;
                c.HumanID = (hid >= 0 && hid < (int)Humans.size()) ? hid : -1;
                c.Building = (cb >= 0 && cb < (int)m_Buildings.size()) ? cb : -1;
                m_Corpses.push_back(c);
            }
        } else {
            for (auto& z : Zombies) z.InsideBuilding = -1;   // Older saves: nobody lies dead, no zombie is indoors
        }
        ForgetGroupStanding();   // Older saves: no pressure yet, no group knows another
        if (isV13) {
            for (auto& g : m_Groups) {
                std::int32_t n = 0;
                ar >> g.Pressure >> n;
                for (std::int32_t k = 0; k < n; ++k) {
                    SimGroup::Contact c; std::int32_t other = -1, most = 0;
                    ar >> other >> c.FirstDay >> c.LastDay >> c.LastX >> c.LastY >> most >> c.Saw >> c.Standing;
                    c.Group = other; c.MostSeen = most;
                    if (other >= 0 && other < (int)m_Groups.size() && other != g.ID) g.Contacts.push_back(c);
                }
            }
        }
        m_Barriers.clear(); m_NextBarrierID = 0; m_Generators.clear();
        if (isV14) {
            for (auto& g : m_Groups) {
                std::int32_t leader = -1;
                HelperSerializeString(ar, g.Name);
                ar >> g.LeaderFixed >> g.PlayerMade >> leader;
                g.LeaderID = (leader >= 0 && leader < (int)Humans.size()) ? leader : -1;
                if (g.LeaderID < 0) g.LeaderFixed = false;
            }
            SerializeBarriers(ar, true);
            SerializePower(ar, true);
        }
        RebuildBarrierIndex();
        m_BarriersChanged = true;
        m_HasElevation = std::any_of(WorldGrid.begin(), WorldGrid.end(), [](const GridNode& n) { return n.Elevation != 0.0; });
        LoadRegionExtras(GetFeatureSource());   // Census blocks / POIs (not saved; the pack has them)
        ComputeBuildingDoors();
        BuildCostGrid();
        BuildWallIndex();
        UpdateHomePointStats();
        BuildIntersectionCache();   // Encounter locations ("X & Y") were empty after loading a save
        BuildRoadGraph();
        LoadPower();               // Generators were read with the save; the layout is rebuilt
        RebuildFamilies();
        AssignNames();             // Anyone without a name (older saves)
        RebuildGroupMembers();
        ElectLeaders();
        ChooseCaches();
        ComputeSocialStats();
        m_SocialTimer = 0.0;
        m_StartHour = 0.0;   // Not saved: elapsed time is approximated from midnight of day 0
        InitializeWeather();

        // Land-cover outlines aren't saved; rebuild them from the environment file (the grid itself was loaded).
        m_LandCover.clear();
        SimWorldLoader::LoadEnvironment(GetFeatureSource(), m_Params, nullptr, &m_LandCover);

        // REBUILD TILES
        m_SimTiles.clear();
        // Recalculate tile sizing based on loaded params
        double worldWidth = m_Params.RadiusMeters * 2.0;
        m_SimTileSize = 1000.0;
        int cells = (int)std::ceil(worldWidth / m_SimTileSize);
        if (cells * cells > 4096) {
            m_SimTileSize = worldWidth / 64.0;
            cells = 64;
        }
        m_TileCols = cells; m_TileRows = cells;
        m_SimTiles.resize(m_TileCols * m_TileRows);

        m_TileMutexes.clear();
        m_TileMutexes.resize(m_SimTiles.size());
        for (size_t i = 0; i < m_TileMutexes.size(); ++i) m_TileMutexes[i] = std::make_unique<std::mutex>();

        for (auto& h : Humans) {
            h.CurrentTileID = -1;
            if (h.IsActive) UpdateEntityTile(h);
        }
        for (auto& z : Zombies) {
            z.CurrentTileID = -1;
            if (z.IsActive) UpdateEntityTile(z);
        }

        m_Stats.BuildingsDestroyed = 0;
        for (const auto& b : m_Buildings) if (b.IsDestroyed) m_Stats.BuildingsDestroyed++;

        m_bIsReady = true;
        PublishSnapshot();
    }
}

void SimulationEngine::HelperSerializeString(SimArchive& ar, std::string& s) {
    if (ar.IsStoring()) ar << s;
    else ar >> s;
}

void SimulationEngine::HelperSerializeParams(SimArchive& ar, SimParams& p) {
    if (ar.IsStoring()) {
        ar << p.CenterLat << p.CenterLon << p.RadiusMeters;
        ar << p.HumanCount << p.ZombieCount << p.SimStepsPerSecond;
        ar << p.CurrentTimeOfDay << p.TotalSimDays;
    }
    else {
        ar >> p.CenterLat >> p.CenterLon >> p.RadiusMeters;
        ar >> p.HumanCount >> p.ZombieCount >> p.SimStepsPerSecond;
        ar >> p.CurrentTimeOfDay >> p.TotalSimDays;
    }
}

void SimulationEngine::HelperSerializeGridNode(SimArchive& ar, GridNode& n) {
    if (ar.IsStoring()) {
        ar << n.ID << (int)n.Terrain << (int)n.Building << n.IsRoad << n.IsWater;
        ar << n.Elevation << n.VegetationDensity << n.BuildingRefID;
    }
    else {
        int t, b;
        ar >> n.ID >> t >> b >> n.IsRoad >> n.IsWater;
        n.Terrain = (TerrainType)t;
        n.Building = (BuildingType)b;
        ar >> n.Elevation >> n.VegetationDensity >> n.BuildingRefID;
    }
}

void SimulationEngine::HelperSerializeHuman(SimArchive& ar, Human& h) {
    if (ar.IsStoring()) {
        ar << h.ID << h.IsActive << h.X << h.Y << (int)h.State;
        // UPDATED: New resource fields
        ar << h.FoodDays << h.WaterDays << h.NumGuns << h.AmmoCount;
        ar << h.HomeX << h.HomeY << h.TargetBuildingID;
        ar << h.RealHomeX << h.RealHomeY << h.HasHome << h.RefugeTimer;
        ar << h.IsPanicked << h.DistTraveledForFood << h.CurrentFloor << h.IsInfected;
        ar << h.GroupID << h.IsLeader << h.MoveDirX << h.MoveDirY;
    }
    else {
        int state;
        ar >> h.ID >> h.IsActive >> h.X >> h.Y >> state;
        h.State = (HumanState)state;
        // UPDATED: New resource fields
        ar >> h.FoodDays >> h.WaterDays >> h.NumGuns >> h.AmmoCount;
        ar >> h.HomeX >> h.HomeY >> h.TargetBuildingID;
        ar >> h.RealHomeX >> h.RealHomeY >> h.HasHome >> h.RefugeTimer;
        ar >> h.IsPanicked >> h.DistTraveledForFood >> h.CurrentFloor >> h.IsInfected;
        ar >> h.GroupID >> h.IsLeader >> h.MoveDirX >> h.MoveDirY;

        // FIX: Removed h.HasGun logic
    }
}

void SimulationEngine::HelperSerializeZombie(SimArchive& ar, Zombie& z) {
    if (ar.IsStoring()) {
        ar << z.ID << z.IsActive << z.X << z.Y << (int)z.State;
        ar << z.OriginX << z.OriginY << z.Degradation << z.Health;
        ar << z.TargetHumanID << z.OriginalHumanID << z.MoanTimer;
        ar << z.RoadDirX << z.RoadDirY << z.WaitTimer;
    }
    else {
        int state;
        ar >> z.ID >> z.IsActive >> z.X >> z.Y >> state;
        z.State = (ZombieState)state;
        ar >> z.OriginX >> z.OriginY >> z.Degradation >> z.Health;
        ar >> z.TargetHumanID >> z.OriginalHumanID >> z.MoanTimer;
        ar >> z.RoadDirX >> z.RoadDirY >> z.WaitTimer;
    }
}

void SimulationEngine::HelperSerializePolygon(SimArchive& ar, SimPolygon& poly) {
    if (ar.IsStoring()) {
        ar << (int)poly.size();
        for (const auto& p : poly) ar << p.x << p.y;
    }
    else {
        int count; ar >> count;
        poly.resize(count);
        for (int i = 0; i < count; i++) ar >> poly[i].x >> poly[i].y;
    }
}
