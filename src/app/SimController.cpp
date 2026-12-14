#include "SimController.h"
#include "RegionPack.h"

#include <QDate>
#include <QSettings>
#include <cstdio>
#include <QDir>
#include <QMetaObject>
#include <QTimer>
#include <chrono>
#include <map>
#include <algorithm>
#include <cmath>

namespace {

const char* kSaveMagic = "CPZ_SAVE_1";   // App header in front of the engine's ZOMBIESIM_V4 payload

QVariantMap Row(const QString& name, const QString& value, const QString& tip = QString()) {
    return { { "name", name }, { "value", value }, { "tip", tip } };
}
QString Num(double v, int decimals = 0) { return QString::number(v, 'f', decimals); }
QString Count(long v) { return QLocale().toString((qlonglong)v); }

// Global tuning (Tuning menu): SimConfig values the user may change for every world. Remembered under "tuning/<key>".
struct TuneDef { const char* key; const char* group; const char* label; const char* unit; double min, max, step; double SimConfig::* member; const char* tip; };
const TuneDef kTuning[] = {
    { "zSpeed", "zombies", "Walking speed", "m/s", 0.1, 6.0, 0.1, &SimConfig::ZombieSpeedMPS, "How fast zombies move on roads (slower over fields and in woods)" },
    { "zSight", "zombies", "Sight, open ground", "m", 10, 2000, 10, &SimConfig::ZombieDetect_Open, "How far a zombie sees a person in the open (also limited by light when that is on)" },
    { "zSightTrees", "zombies", "Sight, in woods", "m", 5, 1000, 5, &SimConfig::ZombieDetect_Tree, "How far a zombie in woods sees" },
    { "zSiege", "zombies", "Damage to buildings", "HP per zombie-hour", 0, 200, 1, &SimConfig::SiegeDamagePerZombiePerHour, "Building health each besieging zombie removes per hour, before floor defence and crowding" },
    { "hSightDay", "people", "Spotting zombies, open ground, day", "m", 10, 2000, 10, &SimConfig::HumanDetect_Open_Day, "How far people see zombies in the open by day" },
    { "hSightNight", "people", "Spotting zombies, open ground, night", "m", 5, 1000, 5, &SimConfig::HumanDetect_Open_Night, "How far people see zombies in the open at night" },
    { "hSightDayTrees", "people", "Spotting zombies, woods, day", "m", 5, 1000, 5, &SimConfig::HumanDetect_Tree_Day, "How far people in woods see by day" },
    { "hSightNightTrees", "people", "Spotting zombies, woods, night", "m", 1, 500, 1, &SimConfig::HumanDetect_Tree_Night, "How far people in woods see at night" },
    { "hRun", "people", "Running speed escaping zombies", "m/s", 0.5, 12.0, 0.1, &SimConfig::HumanRunSpeedMPS, "Top speed when fleeing, taking cover or running for shelter (tired people slow towards walking pace)" },
};


} // namespace

SimController::SimController(QObject* parent) : QObject(parent) {
    QSettings s;
    for (const TuneDef& d : kTuning) {
        const QVariant v = s.value(QString("tuning/") + d.key);
        if (v.isValid()) m_Tuning.*d.member = std::clamp(v.toDouble(), d.min, d.max);
    }
    auto* t = new QTimer(this);
    connect(t, &QTimer::timeout, this, &SimController::UpdateStatus);
    t->start(250);
    auto* sel = new QTimer(this);
    connect(sel, &QTimer::timeout, this, &SimController::RefreshSelection);
    sel->start(1000);
}

SimController::~SimController() {
    if (m_LoadThread.joinable()) m_LoadThread.join();
    if (m_AvatarThread.joinable()) m_AvatarThread.join();
    m_StopSim = true;
    if (m_SimThread.joinable()) m_SimThread.join();
}

std::shared_ptr<const render::WorldMeshes> SimController::meshes() const {
    std::lock_guard<std::mutex> lk(m_MeshMutex);
    return m_Loaded ? m_Meshes : nullptr;
}

std::shared_ptr<const render::PhotoSource> SimController::photoSource() const {
    std::lock_guard<std::mutex> lk(m_MeshMutex);
    return m_Loaded ? m_PhotoSource : nullptr;
}

void SimController::loadAvatars(const QString& path, int limit) {
    if (m_AvatarThread.joinable()) m_AvatarThread.join();
    m_AvatarLimit = limit;
    emit settingsChanged();
    if (limit <= 0) return;
    m_AvatarThread = std::thread([this, file = path.toStdString()] {
        auto lib = std::make_shared<render::AvatarLibrary>();
        std::string err;
        if (!lib->Load(file, err)) {
            std::fprintf(stderr, "3D people off: %s\n", err.c_str());
            return;
        }
        {
            std::lock_guard<std::mutex> lk(m_MeshMutex);
            m_Avatars = std::move(lib);
        }
        std::fprintf(stderr, "3D people: loaded %s\n", file.c_str());
        // Enable the View menu item (the destructor joins this thread, so `this` outlives the queued call).
        QMetaObject::invokeMethod(this, [this] { emit settingsChanged(); }, Qt::QueuedConnection);
    });
}

std::shared_ptr<const render::AvatarLibrary> SimController::avatars() const {
    std::lock_guard<std::mutex> lk(m_MeshMutex);
    return m_AvatarLimit > 0 ? m_Avatars : nullptr;
}

bool SimController::running() const { return m_Loaded && !m_Engine->IsPaused(); }

// ---------------------------------------------------------------- Loading

void SimController::Unload() {
    if (!m_Loaded) return;
    m_StopSim = true;
    if (m_SimThread.joinable()) m_SimThread.join();
    m_StopSim = false;
    m_Loaded = false;
    { std::lock_guard<std::mutex> lk(m_MeshMutex); m_Meshes.reset(); m_PhotoSource.reset(); }
    m_Engine.reset();   // The renderer only reaches the engine through engine(), now null
    m_Encounters.clear(); m_AttackLog.clear(); m_StatGroups.clear(); m_CombatVersion = 0;
    m_Selection.clear(); m_SelHuman = m_SelZombie = m_SelType = m_SelId = -1;
    emit loadedChanged(); emit runningChanged(); emit combatDataChanged(); emit selectionChanged();
}

void SimController::StartLoad(std::function<std::unique_ptr<SimulationEngine>(std::string&, QString&)> build) {
    if (m_LoadThread.joinable()) { emit message("Still loading the previous world"); return; }
    Unload();
    m_LoadThread = std::thread([this, build] {
        auto post = [this](auto fn) { QMetaObject::invokeMethod(this, fn, Qt::QueuedConnection); };
        std::string err;
        QString packDir;
        std::unique_ptr<SimulationEngine> engine;
        try { engine = build(err, packDir); } catch (const std::exception& e) { err = e.what(); }
        if (!engine) {
            post([this, e = QString::fromStdString(err)] {
                m_LoadThread.join();
                m_Progress = "Load failed: " + e;
                emit progressChanged();
                emit loadFailed(e);
            });
            return;
        }
        post([this] { m_Progress = "Building 3D world..."; emit progressChanged(); });
        auto meshes = std::make_shared<render::WorldMeshes>(render::BuildWorldMeshes(*engine));
        auto photo = render::MakePhotoSource(*engine, meshes);
        engine->SetPaused(true);
        post([this, e = engine.release(), meshes, photo, packDir]() mutable {
            m_LoadThread.join();
            m_Engine.reset(e);
            { std::lock_guard<std::mutex> lk(m_MeshMutex); m_Meshes = meshes; m_PhotoSource = photo; }
            m_PackDir = packDir;
            auto pack = std::dynamic_pointer_cast<gisdata::RegionPackSource>(m_Engine->GetParams().Source);
            m_WorldInfo = QString("%1  |  %2 buildings, %3 roads  |  %4k triangles")
                .arg(pack ? QString::fromStdString(pack->GetManifest().name) : QDir(packDir).dirName())
                .arg(m_Engine->GetBuildings().size()).arg(m_Engine->GetRoads().size()).arg(meshes->TriangleCount() / 1000);
            m_Loaded = true;
            ApplyTuning();
            m_Progress.clear();
            m_SimThread = std::thread([this] { SimLoop(); });
            emit progressChanged(); emit loadedChanged(); emit runningChanged(); emit settingsChanged();
            UpdateStatus();
        });
    });
    emit progressChanged();
}

void SimController::loadPack(const QString& packDirIn, int humans, int zombies, const QString& date, double hour, double gunRate, bool useRegionData, double lateDays) {
    const QString dir = QDir(packDirIn).absolutePath();
    m_Progress = "Opening " + dir;
    const QDate d = QDate::fromString(date, Qt::ISODate);
    StartLoad([this, dir, humans, zombies, d, hour, gunRate, useRegionData, lateDays](std::string& err, QString& packDir) -> std::unique_ptr<SimulationEngine> {
        auto pack = gisdata::RegionPackSource::Open(dir.toStdString(), &err);
        if (!pack) return nullptr;
        packDir = dir;
        SimParams p;
        const auto& m = pack->GetManifest();
        p.CenterLat = m.centerLat; p.CenterLon = m.centerLon; p.RadiusMeters = m.radiusMeters;
        if (humans > 0) p.HumanCount = humans;
        else if (humans < 0) p.HumanCount = 0;   // Census population
        if (!useRegionData)
            p.UseElevation = p.UseCensusPopulation = p.UseJobs = p.UsePoiSupplies = p.UseBuildingLevels = p.UsePackClimate = p.UseLineOfSight = p.UseBuildingAccess = p.UseCrowdDynamics = p.UseArmedContactRange = p.UseZombieHeading = p.UseMoans = p.UseSiegeDrive = p.UseSiegeCrowdDamage = p.UseWeaponTactics = p.UseMeleeDefense = p.UseCombatSkill = p.UseSolidWalls = p.UseHidingPasserby = p.UseKinAlignment = p.UseWeaponCrafting = p.UseHearingAvoidance = p.UseWallFollowing = p.UseGroundItems = p.UseChildCare = p.UseThresholdSteps = p.UseCalmDown = p.UseScavengeRounds = p.UseScavengeTrigger = p.UseGroupCaches = p.UseDecayWeakens = p.UseFieldcraft = p.UseRuins = p.UseLateScavenging = p.UseSlowDecay = p.UseDeadRise = p.UseGroupStanding = false;
        if (zombies > 0) p.ZombieCount = zombies;
        if (d.isValid()) { p.StartYear = d.year(); p.StartMonth = d.month(); p.StartDay = d.day(); }
        if (hour >= 0) p.CurrentTimeOfDay = hour;
        if (gunRate >= 0) p.Config.GunSpawnRate = gunRate;
        if (lateDays > 0) p.LateStageDays = lateDays;
        p.Source = pack;
        auto engine = std::make_unique<SimulationEngine>();
        engine->InitializeWorld(p, [this](int pct, const std::string& msg) {
            QMetaObject::invokeMethod(this, [this, s = QString("%1% %2").arg(pct).arg(QString::fromStdString(msg))] {
                m_Progress = s; emit progressChanged(); }, Qt::QueuedConnection);
        });
        return engine;
    });
}

void SimController::saveTo(const QString& path) {
    if (!m_Loaded) return;
    try {
        SimArchive ar(path.toStdString(), SimArchive::Store);
        ar << std::string(kSaveMagic) << m_PackDir.toStdString();
        m_Engine->Serialize(ar);   // Takes the engine lock itself
        emit message("Saved " + path);
    } catch (const std::exception& e) {
        emit message(QString("Save failed: %1").arg(e.what()));
    }
}

void SimController::loadSave(const QString& path) {
    m_Progress = "Loading " + path;
    StartLoad([path](std::string& err, QString& packDir) -> std::unique_ptr<SimulationEngine> {
        SimArchive ar(path.toStdString(), SimArchive::Load);
        std::string magic, dir;
        ar >> magic;
        if (magic != kSaveMagic) { err = "Not a CrossPlatformZombies save file"; return nullptr; }
        ar >> dir;
        // Saves store the world itself; the pack is needed for land-cover shapes and future reloads.
        auto pack = gisdata::RegionPackSource::Open(dir, &err);
        if (!pack) { err = "The save's region pack is missing (" + dir + "): " + err; return nullptr; }
        packDir = QString::fromStdString(dir);
        auto engine = std::make_unique<SimulationEngine>();
        engine->SetFeatureSource(pack);
        engine->Serialize(ar);
        return engine;
    });
}

// ---------------------------------------------------------------- Run controls

void SimController::run() { if (m_Loaded) { m_Engine->SetPaused(false); emit runningChanged(); } }
void SimController::pause() { if (m_Loaded) { m_Engine->SetPaused(true); emit runningChanged(); } }
void SimController::stepOnce() { if (m_Loaded) m_Engine->RequestSingleStep(); }

double SimController::stepSeconds() const { return m_Loaded ? m_Engine->GetStepSeconds() : 60.0; }
void SimController::setStepSeconds(double s) { if (m_Loaded && s > 0) { m_Engine->SetStepSeconds(s); emit settingsChanged(); } }
double SimController::speed() const { return m_Loaded ? m_Engine->GetSpeedMultiplier() : DEFAULT_SIM_RATE; }
void SimController::setSpeed(double x) { if (m_Loaded) { m_Engine->SetSpeedMultiplier(x); emit settingsChanged(); } }
bool SimController::slowMo() const { return m_Loaded ? m_Engine->GetAutoCombatSlowMo() : true; }
void SimController::setSlowMo(bool on) { if (m_Loaded) { m_Engine->SetAutoCombatSlowMo(on); emit settingsChanged(); } }

void SimController::stepSizeUp() {
    for (double s : STEP_PRESETS_SECONDS) if (s > stepSeconds() + 1e-6) { setStepSeconds(s); return; }
}
void SimController::stepSizeDown() {
    for (int i = STEP_PRESET_COUNT - 1; i >= 0; --i) if (STEP_PRESETS_SECONDS[i] < stepSeconds() - 1e-6) { setStepSeconds(STEP_PRESETS_SECONDS[i]); return; }
}
QVariantList SimController::stepPresets() const { QVariantList l; for (double s : STEP_PRESETS_SECONDS) l << s; return l; }
QVariantList SimController::speedPresets() const { QVariantList l; for (double s : SPEED_PRESETS_MULTIPLIER) l << s; return l; }

// ---------------------------------------------------------------- Map actions

// Placing shows at once, even while paused.
void SimController::placeHuman(double x, double y) { if (m_Loaded) { m_Engine->SpawnHumanAt(x, y); m_Engine->PublishSnapshot(); } }
void SimController::placeZombie(double x, double y) { if (m_Loaded) { m_Engine->SpawnZombieAt(x, y); m_Engine->PublishSnapshot(); } }
void SimController::removeNearest(double x, double y, double r, bool human) { if (m_Loaded) m_Engine->RemoveNearestEntity(x, y, r, human); }
void SimController::placeResource(double x, double y, int type, int kind, double amount) {
    if (!m_Loaded) return;
    m_Engine->PlaceResourceAt(x, y, type, kind, amount);
    m_Engine->PublishSnapshot();   // Shows at once, even while paused
}

QVariantList SimController::AttributesOf(const SelectedEntity& e) {
    QVariantList attrs;
    for (const auto& [k, v] : e.Attributes) attrs << QVariantMap{ { "name", QString::fromStdString(k) }, { "value", QString::fromStdString(v) } };
    return attrs;
}

QVariantList SimController::PeopleOf(const SelectedEntity& e) {
    QVariantList people;
    for (const auto& [id, text] : e.People) people << QVariantMap{ { "id", id }, { "text", QString::fromStdString(text) } };
    return people;
}

void SimController::selectAt(double x, double y, double radius) {
    if (!m_Loaded) return;
    auto found = m_Engine->GetSelectionInRect(x - radius, y - radius, x + radius, y + radius);
    // Nearest entity, preferring zombies, then humans, then buildings/resources, then roads.
    auto rank = [](SelectableType t) { return t == SEL_ZOMBIE ? 0 : t == SEL_HUMAN ? 1 : t == SEL_ROAD ? 3 : 2; };
    const SelectedEntity* best = nullptr;
    double bestD = 1e30;
    for (const auto& e : found) {
        const double d = std::hypot(e.X - x, e.Y - y) + rank(e.Type) * radius * 2;
        if (d < bestD) { bestD = d; best = &e; }
    }
    Select(best, radius);
}

// The building nearest (x, y) within radius (testing: --select-building).
void SimController::selectBuildingAt(double x, double y, double radius) {
    if (!m_Loaded) return;
    auto found = m_Engine->GetSelectionInRect(x - radius, y - radius, x + radius, y + radius);
    const SelectedEntity* best = nullptr;
    double bestD = 1e30;
    for (const auto& e : found) {
        if (e.Type != SEL_BUILDING) continue;
        const double d = std::hypot(e.X - x, e.Y - y) - 1000.0 * (double)e.People.size();   // Prefer one with people in
        if (d < bestD) { bestD = d; best = &e; }
    }
    Select(best, 5.0);
}

// A person by ID (from a building's list of who is inside).
void SimController::selectHuman(int id) {
    if (!m_Loaded) return;
    auto snap = m_Engine->GetSnapshot();
    if (!snap) return;
    for (const auto& h : snap->Humans) {
        if (h.ID != id) continue;
        auto found = m_Engine->GetSelectionInRect(h.X - 2, h.Y - 2, h.X + 2, h.Y + 2);
        for (const auto& e : found) if (e.Type == SEL_HUMAN && e.ID == id) { Select(&e, 5.0); return; }
        return;
    }
}

void SimController::Select(const SelectedEntity* best, double radius) {
    if (best && best->Type == SEL_GROUP) { ShowGroup(best->ID); return; }
    m_Multi.clear(); m_GroupMembers.clear();
    m_SelType = best ? best->Type : -1;
    m_SelId = best ? best->ID : -1;
    m_SelRadius = radius;
    m_Selection.clear();
    if (best) {
        const QVariantList attrs = AttributesOf(*best);
        static const char* kinds[] = { "Human", "Zombie", "Building", "Road", "Resource", "Group", "Barrier", "Generator", "Substation" };
        m_Selection << QVariantMap{ { "kind", kinds[best->Type] }, { "id", best->ID }, { "name", QString::fromStdString(best->Name) },
                                    { "x", best->X }, { "y", best->Y }, { "attributes", attrs }, { "people", PeopleOf(*best) } };
    }
    m_SelHuman = m_SelType == SEL_HUMAN ? m_SelId : -1;
    m_SelZombie = m_SelType == SEL_ZOMBIE ? m_SelId : -1;
    RefreshEditFields();
    emit selectionChanged();
}

void SimController::RefreshEditFields() {
    m_EditFields.clear();
    if (!m_Loaded || m_SelType < 0) return;
    for (const EditField& f : m_Engine->GetEditFields(m_SelType, m_SelId))
        m_EditFields << QVariantMap{ { "key", QString::fromStdString(f.Key) }, { "label", QString::fromStdString(f.Label) },
                                     { "value", f.Value }, { "min", f.Min }, { "max", f.Max }, { "step", f.Step }, { "kind", f.Kind },
                                     { "options", [&f] { QStringList o; for (const auto& s : f.Options) o << QString::fromStdString(s); return o; }() } };
}

void SimController::setField(const QString& key, double value) {
    if (!m_Loaded || m_SelType < 0) return;
    if (!m_Engine->SetEditField(m_SelType, m_SelId, key.toStdString(), value)) return;
    // Re-read: attributes and fields reflect the change (or that the entity is gone).
    if (m_SelType == SEL_HUMAN || m_SelType == SEL_ZOMBIE) RefreshSelection();
    else if (!m_Selection.isEmpty()) {
        QVariantMap m = m_Selection[0].toMap();
        const double x = m["x"].toDouble(), y = m["y"].toDouble(), r = std::max(5.0, m_SelRadius);
        for (const auto& e : m_Engine->GetSelectionInRect(x - r, y - r, x + r, y + r)) {
            if (e.Type != m_SelType || e.ID != m_SelId) continue;
            const QVariantList attrs = AttributesOf(e);
            m["attributes"] = attrs; m["people"] = PeopleOf(e);
            m_Selection = { m };
            break;
        }
    }
    RefreshEditFields();
    emit selectionChanged();
}

// ---------------------------------------------------------------- Tuning
QVariantList SimController::tuningFields() const {
    const SimConfig defaults;
    QVariantList out;
    for (const TuneDef& d : kTuning)
        out << QVariantMap{ { "key", d.key }, { "group", d.group }, { "label", d.label }, { "unit", d.unit }, { "tip", d.tip },
                            { "value", m_Tuning.*d.member }, { "default", defaults.*d.member },
                            { "min", d.min }, { "max", d.max }, { "step", d.step } };
    return out;
}

void SimController::setTuning(const QString& key, double value) {
    for (const TuneDef& d : kTuning) {
        if (key != d.key) continue;
        m_Tuning.*d.member = std::clamp(value, d.min, d.max);
        QSettings().setValue(QString("tuning/") + d.key, m_Tuning.*d.member);
        ApplyTuning();
        emit tuningChanged();
        return;
    }
}

void SimController::resetTuning(const QString& group) {
    const SimConfig defaults;
    QSettings s;
    for (const TuneDef& d : kTuning) {
        if (!group.isEmpty() && group != d.group) continue;
        m_Tuning.*d.member = defaults.*d.member;
        s.remove(QString("tuning/") + d.key);
    }
    ApplyTuning();
    emit tuningChanged();
}

// The tuned values into the running world's config (the rest of it is the world's own).
void SimController::ApplyTuning() {
    if (!m_Loaded) return;
    SimConfig c = m_Engine->GetParams().Config;
    for (const TuneDef& d : kTuning) c.*d.member = m_Tuning.*d.member;
    m_Engine->SetConfig(c);
}

void SimController::clearSelection() {
    m_Selection.clear();
    m_Multi.clear(); m_GroupMembers.clear();
    m_SelType = m_SelId = m_SelHuman = m_SelZombie = -1;
    m_EditFields.clear();
    emit selectionChanged();
}

// Re-reads the selection once a second so its attributes stay current (a building: occupants, siege, stores).
void SimController::RefreshSelection() {
    if (!m_Loaded) return;
    if (m_SelType == SEL_GROUP) { ShowGroup(m_SelId); return; }
    if (!m_Multi.empty()) { ShowMulti(); return; }
    if ((m_SelType == SEL_BUILDING || m_SelType == SEL_BARRIER || m_SelType == SEL_GENERATOR || m_SelType == SEL_SUBSTATION) && !m_Selection.isEmpty()) {   // Occupants, siege, stores change as it runs
        QVariantMap m = m_Selection[0].toMap();
        const double x = m["x"].toDouble(), y = m["y"].toDouble(), r = std::max(5.0, m_SelRadius);
        for (const auto& e : m_Engine->GetSelectionInRect(x - r, y - r, x + r, y + r)) {
            if (e.Type != m_SelType || e.ID != m_SelId) continue;
            const QVariantList attrs = AttributesOf(e);
            const QVariantList people = PeopleOf(e);
            if (attrs != m["attributes"].toList() || people != m["people"].toList()) { m["attributes"] = attrs; m["people"] = people; m_Selection = { m }; emit selectionChanged(); }
            break;
        }
        return;
    }
    if (m_SelHuman < 0 && m_SelZombie < 0) return;
    auto snap = m_Engine->GetSnapshot();
    if (!snap) return;
    double x = 0, y = 0;
    bool alive = false;
    if (m_SelHuman >= 0) for (const auto& h : snap->Humans) if (h.ID == m_SelHuman) { x = h.X; y = h.Y; alive = true; break; }
    if (m_SelZombie >= 0) for (const auto& z : snap->Zombies) if (z.ID == m_SelZombie) { x = z.X; y = z.Y; alive = true; break; }
    if (!alive) {   // Died, turned or decayed: keep the last attributes but mark them
        if (!m_Selection.isEmpty()) {
            QVariantMap m = m_Selection[0].toMap();
            if (!m["name"].toString().endsWith(" (gone)")) { m["name"] = m["name"].toString() + " (gone)"; m_Selection[0] = m; emit selectionChanged(); }
        }
        m_SelHuman = m_SelZombie = -1;
        m_EditFields.clear();
        emit selectionChanged();
        return;
    }
    const int type = m_SelType, id = m_SelId;
    auto found = m_Engine->GetSelectionInRect(x - 2, y - 2, x + 2, y + 2);
    for (const auto& e : found) {
        if (e.Type != type || e.ID != id) continue;
        const QVariantList attrs = AttributesOf(e);
        QVariantMap m = m_Selection.isEmpty() ? QVariantMap() : m_Selection[0].toMap();
        m["x"] = e.X; m["y"] = e.Y; m["attributes"] = attrs; m["name"] = QString::fromStdString(e.Name);
        m_Selection = { m };
        emit selectionChanged();   // Edit fields aren't refreshed here: it would reset a field being typed in
        return;
    }
}

// ---------------------------------------------------------------- Status and panels

void SimController::UpdateStatus() {
    if (!m_Loaded) return;
    auto snap = m_Engine->GetSnapshot();
    if (!snap) return;
    RefreshGroups();
    const SimStats& s = snap->Stats;
    const WeatherState& w = snap->Weather;
    const SimParams& p = m_Engine->GetParams();
    const int hh = (int)p.CurrentTimeOfDay, mm = (int)((p.CurrentTimeOfDay - hh) * 60);
    const double spd = m_Engine->GetSpeedMultiplier();
    const QString clock = QString("Day %1 %2:%3").arg((int)p.TotalSimDays + 1).arg(hh, 2, 10, QChar('0')).arg(mm, 2, 10, QChar('0'));
    m_CombatInFocus = snap->CombatInFocus;
    const float sunAlt = snap->SunAltitudeDeg;
    const QString light = sunAlt >= 6.0f ? QString("Day") : sunAlt <= -6.0f ? QString("Night") :
                          QString(p.CurrentTimeOfDay < 12.0 ? "Dawn" : "Dusk");
    m_Status = QString("%1  Step %2 s  Speed %3 (actual %4x, %5 ms/step)%6  |  %7 (%9)  %8°C")
        .arg(running() ? "Running" : "Paused").arg(snap->StepSeconds > 0 ? snap->StepSeconds : m_Engine->GetStepSeconds())
        .arg(spd > 0 ? QString::number(spd) + "x" : QString("unlimited"))
        .arg(s.SimSpeed, 0, 'f', 1).arg(s.StepMs, 0, 'f', 1)
        .arg(m_Engine->IsCombatSlowMoActive() ? "  SLOW-MOTION" : "")
        .arg(clock).arg(w.TempC, 0, 'f', 0).arg(light);

    const double total = std::max<long>(1, s.TotalBuildings);
    m_StatGroups = {
        QVariantMap{ { "title", "Simulation" }, { "rows", QVariantList{
            Row("Time", clock), Row("Step Size", Num(snap->StepSeconds, 1) + " s", "Sim seconds in the last step") } } },
        QVariantMap{ { "title", "Population" }, { "rows", QVariantList{
            Row("Humans Active", Count(s.TotalHumans), "Number of surviving humans"),
            Row("Zombies Active", Count(s.TotalZombies), "Number of active zombies"),
            Row("Infected Total", Count(s.HumansInfected), "Cumulative humans turned"),
            Row("Zombies Disabled", Count(s.ZombiesDisabled), "Counter-attacks successful"),
            Row("Humans Armed", Count(s.HumansArmed), "Humans carrying a gun with ammo"),
            Row("Humans Fleeing", Count(s.HumansFleeing), "Humans currently running from zombies"),
            Row("Humans Resting", Count(s.HumansResting), "Humans stopped to recover energy"),
            Row("Hiding / Taking Cover", QString("%1 / %2").arg(Count(s.HumansHiding)).arg(Count(s.HumansTakingCover)), "Keeping still out of a zombie's sight / moving to cover or indoors"),
            Row("Moving Together", Count(s.TravellingTogether), "People keeping pace with family or group members (last step)"),
            Row("Zombie Spacing", Num(s.ZombieSpacing, 0) + " m", "Mean distance from a wandering zombie to its nearest wandering neighbour"),
            Row("Overlaps Resolved", Count(s.OverlapsResolved), "Bodies pushed apart in the last step (nobody shares a spot outdoors)"),
            Row("Indoors", Count(s.Indoors), "People inside a building, protected by its walls"),
            Row("Running to Shelter", Count(s.RunningToShelter), "Fleeing towards a building they can get into"),
            Row("Break-ins / Barricaded", QString("%1 / %2").arg(Count(s.BreakIns)).arg(Count(s.BarricadedBuildings)), "Doors forced (they weaken the building) / businesses barricaded by a family or group"),
            Row("Detections Avoided", Count(s.DetectionsAvoided), "Times a zombie in range couldn't see anyone because buildings, terrain, forest or stillness hid them"),
            Row("Zombies Decayed", Count(s.ZombiesDecayed), "Zombies that collapsed from decay and wear"),
            Row("Avg Zombie Decay", Num(s.AvgZombieDecay * 100) + "%", "Mean degradation of active zombies (slows them down, and with decay weakening dulls their senses, bite and siege)"),
            Row("Late Stage", s.LateStageDay > 0 ? QString("day %1  (%2 collapsed)").arg(Num(s.LateStageDay, 1), Count(s.LateCollapsed)) : QString("-"),
                "A late-stage world: days since the outbreak began, and zombies left out at the start as fully decayed"),
            Row("Fieldcraft", Num(s.MeanFieldcraft * 100) + "%", "Mean skill at moving unseen (cuts the distance zombies spot people at); grows outdoors") } } },
        QVariantMap{ { "title", "Infrastructure" }, { "rows", QVariantList{
            Row("Total Buildings", Count(s.TotalBuildings)),
            Row("Destroyed", QString("%1 (%2%)").arg(Count(s.BuildingsDestroyed)).arg(Num(100.0 * s.BuildingsDestroyed / total, 1)), "Collapsed structures"),
            Row("Fortified", Count(s.FortifiedBuildings), "Buildings reinforced beyond their normal strength"),
            Row("Max per Home Point", Count(s.MaxPeoplePerHomePoint), "Most people sharing one home point (a household, plus relatives when census homes run out)") } } },
        QVariantMap{ { "title", "Weather" }, { "rows", QVariantList{
            Row("Date", QDate(w.Year, w.Month, w.Day).toString("ddd d MMM yyyy"), "Current simulation date"),
            Row("Temperature", Num(w.TempC, 1) + " °C", "Air temperature now"),
            Row("High / Low", Num(w.TodayHighC) + " / " + Num(w.TodayLowC) + " °C", "Today's forecast high and low"),
            Row("Precipitation", (w.Raining ? Num(w.RainRateMMPerHour, 1) + " mm/h now, " : QString("Dry now, ")) + Num(w.TodayRainMM, 1) + " mm today", "Rain now and today's total"),
            Row("Ground", Num(w.Wetness * 100) + "% wet", "Wetness from recent rain (speeds zombie decay)"),
            Row("Climate Station", QString::fromStdString(w.Station), "Station whose normals drive the weather") } } },
        QVariantMap{ { "title", "Society" }, { "rows", QVariantList{
            Row("Families Together", QString("%1 / %2").arg(Count(s.FamiliesTogether)).arg(Count(s.FamiliesTotal)), "Families (2+ living members) all within 60 m"),
            Row("At Home / Shelter", Count(s.HumansAtHome), "People settled at home or their group shelter"),
            Row("Groups", Count(s.GroupsActive), "Active non-family groups"),
            Row("People in Groups", Count(s.HumansInGroups)),
            Row("Avg Group Size", Num(s.AvgGroupSize, 1)),
            Row("Resource Shares", Count(s.ResourceShares), "Times food, water, ammo or a gun was shared"),
            Row("Children Fed", Count(s.ChildCareShares), "Times an adult gave a child food or water from what they carried"),
            Row("Scavenging Trips", QString("%1  (%2 bldgs, %3 d food)").arg(Count(s.ScavengeTrips), Num(s.ScavengeBuildingsPerTrip, 1), Num(s.ScavengeFoodHome, 1)),
                "Scavenging trips ended since the world was loaded, with the mean number of buildings tried on each and the food (days) carried home"),
            Row("Group Caches", QString("%1  (%2 d/member, lowest %3)").arg(Count(s.GroupCaches), Num(s.CacheDaysPerMember, 1), Num(s.CacheLowestDaysPerMember, 1)),
                "Groups keeping their supplies in one building, with the mean supply per member (food, and water once the taps fail) and the lowest"),
            Row("Cache Stock", QString("%1 d food  (%2 put in)").arg(Num(s.CacheFoodDays, 0), Num(s.CacheDeposited, 0)),
                "Food in all group caches (person-days), and food and water put into caches since the world was loaded"),
            Row("Thefts", Count(s.Thefts), "Betrayals: supplies stolen from a group member"),
            Row("Desertions", Count(s.Desertions), "Betrayers who left their group"),
            Row("Violent Betrayals", Count(s.ViolentBetrayals), "Group members shot by another member"),
            Row("Killed by Humans", Count(s.KilledByHumans), "Deaths from violent betrayal"),
            Row("Deaths", QString("%1 bitten, %2 thirst, %3 hunger, %4 people").arg(Count(s.DeathsBitten), Count(s.DeathsThirst), Count(s.DeathsHunger), Count(s.DeathsByHumans)),
                "Every death by cause. Everyone carries the infection: any death with the brain intact makes a zombie"),
            Row("Risen Dead", QString("%1  (%2 lying dead)").arg(Count(s.DeadRisen), Count(s.CorpsesPending)),
                "Corpses that rose 15-60 minutes after death (bites turn at once), and those not yet risen"),
            Row("Bodies Dealt With", QString("%1  (+%2 head kills)").arg(Count(s.BodiesDealtWith), Count(s.HeadKills)),
                "Corpses someone made safe before they rose, and killings that destroyed the brain"),
            Row("Zombies Indoors", Count(s.ZombiesIndoors), "Zombies that rose inside a building: they hunt the people there, then leave by the door"),
            Row("Zombie Pressure", QString("%1 avg, %2 max  (world %3)").arg(Num(s.AvgGroupPressure, 2), Num(s.MaxGroupPressure, 2), Num(s.WorldPressure, 3)),
                "How much groups deal with zombies: members seeing them, besieged or bitten, smoothed over 3 days (1 = all members see zombies all the time), plus a world-wide term"),
            Row("Calm Groups", Count(s.CalmGroups), "Groups whose zombie pressure is below 0.1: where politics can take over (later steps)"),
            Row("Groups Known", QString("%1 groups know %2  (%3 hostile, %4 allied)").arg(Count(s.GroupsKnowingOthers), Count(s.GroupContacts), Count(s.HostileContacts), Count(s.AlliedContacts)),
                "Groups that have seen another group's people, shelter or cache; contacts counted each way; standing -0.3 or less is hostile, 0.3 or more allied"),
            Row("Abandoning Now", Count(s.Abandonments), "People leaving a group member unprotected this step"),
            Row("Still at Work / School", QString("%1 / %2").arg(Count(s.StillAtWork)).arg(Count(s.StillAtSchool)), "People who haven't left their workplace or school yet"),
            Row("Commuting Home", Count(s.CommutingHome), "Left work, school or a shop and on the way home"),
            Row("Road Share", Num(s.RoadShare * 100) + "%", "Share of goal-directed walking on roads and paths"),
            Row("Detour Ratio", Num(s.DetourRatio, 2), "Planned route length / straight-line distance"),
            Row("Plans / Re-plans", QString("%1 / %2 per step").arg(s.PlansLastStep).arg(s.ReplansLastStep), "Trips planned, and local re-plans around obstacles, in the last step"),
            Row("Sub-stepped", QString("%1 fine / %2 aware").arg(Count(s.FineEntities)).arg(Count(s.HotEntities)), "Entities on the 0.5 s / 5 s step levels (peak in the last step)") } } },
        QVariantMap{ { "title", "Data Sources" }, { "rows", [this] {
            QVariantList rows;
            for (const auto& note : m_Engine->GetDataNotes()) {
                const QString n = QString::fromStdString(note);
                const int colon = n.indexOf(": ");
                rows << Row(colon > 0 ? n.left(colon) : QString("Data"), colon > 0 ? n.mid(colon + 2) : n);
            }
            if (rows.isEmpty()) rows << Row("Region data", "Not used (legacy model or no pack data)");
            return rows; }() } },
        QVariantMap{ { "title", "Performance" }, { "rows", QVariantList{
            Row("Sim Speed", Num(s.SimSpeed, 1) + "x real time"),
            Row("Steps / s", Num(s.StepsPerSec, 1)),
            Row("Sim Thread Busy", Num(s.SimBusy * 100) + "%", "Share of real time spent stepping; the rest waits for the Speed setting"),
            Row("Step Time", Num(s.StepMs, 1) + " ms (max " + Num(s.MaxStepMs, 0) + ")"),
            Row("Phases (ms)", QString("grids %1, humans %2, zombies %3, combat %4, post %5, social %6, snapshot %7")
                .arg(Num(s.GridsMs, 1), Num(s.HumansMs, 1), Num(s.ZombiesMs, 1), Num(s.CombatMs, 1), Num(s.PostMs, 1), Num(s.SocialMs, 1), Num(s.SnapshotMs, 1))) } } },
    };
    emit statusChanged();

    // Combat history and attack log (republished by the engine only when they change).
    if (auto cd = m_Engine->GetCombatData(); cd && cd->Version != m_CombatVersion) {
        m_CombatVersion = cd->Version;
        m_Encounters.clear();
        std::vector<const CombatEncounter*> order;
        for (const auto& e : cd->Encounters) order.push_back(&e);
        std::sort(order.begin(), order.end(), [](auto* a, auto* b) { return a->EncounterID > b->EncounterID; });   // Newest first
        for (const CombatEncounter* ep : order) {
            const CombatEncounter& e = *ep;
            const int minutes = int(std::fmod(e.StartTime, 24.0) * 60.0);   // StartTime is the hour of day
            QString outcome = e.IsActive ? "Active" : e.HumanTurned ? "Turned" : e.HumanDied ? "Killed" : "Survived";
            m_Encounters << QVariantMap{
                { "id", e.EncounterID }, { "active", e.IsActive }, { "status", outcome },
                { "time", QString("%1:%2").arg(minutes / 60, 2, 10, QChar('0')).arg(minutes % 60, 2, 10, QChar('0')) },
                { "place", QString::fromStdString(e.NearestIntersection) },
                { "detail", QString("Human #%1 vs %2 zombie(s); shots %3, hits %4; zombies disabled %5")
                    .arg(e.HumanID).arg(e.ZombieIDs.size()).arg(e.ShotsFired).arg(e.ShotsHit).arg(e.ZombiesDisabled) },
                { "x", e.X }, { "y", e.Y } };
        }
        m_AttackLog.clear();
        for (auto it = cd->RecentAttacks.rbegin(); it != cd->RecentAttacks.rend(); ++it)
            m_AttackLog << QVariantMap{ { "text", QString("Human #%1, zombie #%2: %3%4").arg(it->HumanID).arg(it->ZombieID)
                                                      .arg(QString::fromStdString(it->Description)).arg(it->HumanSurvived ? " (survived)" : "") }, { "x", it->X }, { "y", it->Y }, { "survived", it->HumanSurvived } };
        emit combatDataChanged();
    }
}

// Same pacing as the MFC app: a step of dt sim-seconds is due dt / speed real seconds after the previous one.
void SimController::SimLoop() {
    using clock = std::chrono::steady_clock;
    SimulationEngine* eng = m_Engine.get();
    auto nextStep = clock::now();
    while (!m_StopSim) {
        if (!eng->TryRunStep()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            nextStep = clock::now();
            continue;
        }
        const double pacing = eng->GetPacingSeconds();
        if (pacing > 0.0) {
            nextStep += std::chrono::duration_cast<clock::duration>(std::chrono::duration<double>(pacing));
            const auto now = clock::now();
            if (nextStep < now - std::chrono::milliseconds(250)) nextStep = now;   // Behind: don't try to catch up
            const double speed = eng->GetSpeedMultiplier(), step = eng->GetStepSeconds();
            while (!m_StopSim && clock::now() < nextStep) {
                if (eng->IsPaused() || eng->GetSpeedMultiplier() != speed || eng->GetStepSeconds() != step) {
                    nextStep = clock::now();
                    break;
                }
                std::this_thread::sleep_for(std::min<clock::duration>(std::chrono::milliseconds(20), nextStep - clock::now()));
            }
        } else {
            std::this_thread::yield();
        }
    }
}

// ---------------------------------------------------------------- Groups, box selection, map tools

void SimController::RefreshGroups() {
    auto snap = m_Engine->GetSnapshot();
    if (!snap) return;
    std::vector<const RenderGroup*> order;
    for (const RenderGroup& g : snap->Groups) order.push_back(&g);
    std::sort(order.begin(), order.end(), [](const RenderGroup* a, const RenderGroup* b) { return a->Members != b->Members ? a->Members > b->Members : a->ID < b->ID; });
    const auto& humans = m_Engine->GetHumans();
    QVariantList list;
    for (const RenderGroup* g : order) {
        const QString leader = g->Leader >= 0 && g->Leader < (int)humans.size() ? QString::fromStdString(m_Engine->DisplayName(humans[g->Leader])) : QString("-");
        list << QVariantMap{ { "id", g->ID }, { "name", QString::fromStdString(g->Name) }, { "members", g->Members }, { "leader", leader },
                             { "x", g->X }, { "y", g->Y }, { "radius", g->Radius }, { "player", g->PlayerMade } };
    }
    if (list != m_Groups) { m_Groups = list; emit groupsChanged(); }
}

void SimController::ShowGroup(int id) {
    if (!m_Loaded) return;
    const SelectedEntity e = m_Engine->DescribeGroup(id);
    QVariantMap m;
    if (e.ID < 0) {   // Disbanded or died out
        if (m_SelType == SEL_GROUP && !m_Selection.isEmpty()) {
            m = m_Selection[0].toMap();
            if (!m["name"].toString().endsWith(" (gone)")) { m["name"] = m["name"].toString() + " (gone)"; m_Selection = { m }; }
        }
        m_SelType = -1; m_SelId = -1; m_GroupMembers.clear();
        emit selectionChanged();
        return;
    }
    m_Multi.clear();
    m_SelType = SEL_GROUP; m_SelId = id; m_SelHuman = m_SelZombie = -1;
    m_EditFields.clear();
    m_GroupMembers.clear();
    for (const auto& [hid, text] : e.People) m_GroupMembers.push_back(hid);
    m = QVariantMap{ { "kind", "Group" }, { "id", id }, { "name", QString::fromStdString(e.Name) }, { "x", e.X }, { "y", e.Y },
                     { "attributes", AttributesOf(e) }, { "people", PeopleOf(e) } };
    if (m_Selection.isEmpty() || m_Selection[0].toMap() != m) { m_Selection = { m }; emit selectionChanged(); }
}

void SimController::selectGroup(int id) { ShowGroup(id); }

void SimController::ShowMulti() {
    auto snap = m_Engine->GetSnapshot();
    const auto& humans = m_Engine->GetHumans();
    m_Multi.erase(std::remove_if(m_Multi.begin(), m_Multi.end(), [&](int i) { return i < 0 || i >= (int)humans.size() || !humans[i].IsActive; }), m_Multi.end());
    QVariantList people;
    double cx = 0, cy = 0;
    std::map<int, int> groupCount;
    int armed = 0, kids = 0;
    for (int i : m_Multi) {
        const Human& h = humans[i];
        cx += h.X; cy += h.Y;
        armed += h.NumGuns > 0 ? 1 : 0;
        kids += h.Age < 13 ? 1 : 0;
        for (int s = 0; s < h.NumGroups; ++s) groupCount[h.Groups[s].GroupID]++;
        if (people.size() < 400)
            people << QVariantMap{ { "id", i }, { "text", QString::fromStdString(m_Engine->DisplayName(h)) + QString(", %1%2%3").arg(h.Sex == GENDER_FEMALE ? 'F' : 'M').arg(h.Age)
                                                         .arg(h.IsLeader ? " (leader)" : "") } };
    }
    if (!m_Multi.empty()) { cx /= m_Multi.size(); cy /= m_Multi.size(); }
    QVariantList attrs;
    attrs << QVariantMap{ { "name", "People" }, { "value", QString::number(m_Multi.size()) } };
    attrs << QVariantMap{ { "name", "Armed" }, { "value", QString::number(armed) } };
    attrs << QVariantMap{ { "name", "Children" }, { "value", QString::number(kids) } };
    QString inGroups;
    int shown = 0;
    std::vector<std::pair<int, int>> gs(groupCount.begin(), groupCount.end());
    std::sort(gs.begin(), gs.end(), [](auto& a, auto& b) { return a.second > b.second; });
    for (auto& [gid, n] : gs) {
        if (shown++ >= 4) { inGroups += ", ..."; break; }
        QString name = QString("Group %1").arg(gid);
        for (const QVariant& g : m_Groups) if (g.toMap()["id"].toInt() == gid) name = g.toMap()["name"].toString();
        inGroups += (inGroups.isEmpty() ? "" : ", ") + QString("%1 (%2)").arg(name).arg(n);
    }
    attrs << QVariantMap{ { "name", "In groups" }, { "value", inGroups.isEmpty() ? QString("None") : inGroups } };
    QVariantMap m{ { "kind", "People" }, { "id", -1 }, { "name", QString("%1 people selected").arg(m_Multi.size()) }, { "x", cx }, { "y", cy },
                   { "attributes", attrs }, { "people", people } };
    if (m_Selection.isEmpty() || m_Selection[0].toMap() != m) { m_Selection = { m }; emit selectionChanged(); }
}

void SimController::selectInPolygon(const QVariantList& xy, bool add) {
    if (!m_Loaded || xy.size() < 6) return;
    std::vector<SimPoint> poly;
    for (int i = 0; i + 1 < xy.size(); i += 2) poly.push_back({ xy[i].toDouble(), xy[i + 1].toDouble() });
    std::vector<int> found = m_Engine->HumansInPolygon(poly);
    if (add) {
        for (int i : found) if (std::find(m_Multi.begin(), m_Multi.end(), i) == m_Multi.end()) m_Multi.push_back(i);
    } else {
        m_Multi = found;
    }
    m_SelType = m_SelId = m_SelHuman = m_SelZombie = -1;
    m_GroupMembers.clear();
    m_EditFields.clear();
    if (m_Multi.size() == 1) { const int id = m_Multi[0]; m_Multi.clear(); selectHuman(id); return; }
    if (m_Multi.empty()) { m_Selection.clear(); emit selectionChanged(); emit message("Nobody in the box"); return; }
    m_Selection.clear();
    ShowMulti();
    emit selectionChanged();
}

void SimController::unselectPerson(int humanId) {
    m_Multi.erase(std::remove(m_Multi.begin(), m_Multi.end(), humanId), m_Multi.end());
    if (m_Multi.empty()) { clearSelection(); return; }
    ShowMulti();
}

void SimController::createGroupFromSelection(const QString& name) {
    if (!m_Loaded) return;
    std::vector<int> who = m_Multi;
    if (who.empty() && m_SelType == SEL_GROUP) who = m_GroupMembers;
    if (who.size() < 2) { emit message("Select at least two people (Shift + drag on the map)"); return; }
    const int id = m_Engine->CreateGroup(who, name.trimmed().toStdString());
    if (id < 0) { emit message("Could not form the group"); return; }
    RefreshGroups();
    emit message(QString("Formed %1 with %2 people").arg(QString::fromStdString(m_Engine->GroupName(m_Engine->GetGroups()[id]))).arg(who.size()));
    ShowGroup(id);
}

void SimController::addSelectionToGroup(int groupId) {
    if (!m_Loaded || m_Multi.empty()) return;
    const int n = m_Engine->AddToGroup(groupId, m_Multi);
    RefreshGroups();
    emit message(QString("%1 joined").arg(n));
    ShowMulti();
}

void SimController::removeSelectionFromGroups() {
    if (!m_Loaded || m_Multi.empty()) return;
    const int n = m_Engine->RemoveFromGroup(-1, m_Multi);
    RefreshGroups();
    emit message(QString("Left %1 group memberships").arg(n));
    ShowMulti();
}

void SimController::setGroupLeader(int groupId, int humanId) {
    if (!m_Loaded) return;
    if (!m_Engine->SetGroupLeader(groupId, humanId)) { emit message("They aren't a member"); return; }
    RefreshGroups();
    ShowGroup(groupId);
}

void SimController::disbandGroup(int groupId) {
    if (!m_Loaded) return;
    m_Engine->DisbandGroup(groupId);
    RefreshGroups();
    clearSelection();
}

void SimController::renameGroup(int groupId, const QString& name) {
    if (!m_Loaded) return;
    m_Engine->RenameGroup(groupId, name.trimmed().toStdString());
    RefreshGroups();
    ShowGroup(groupId);
}

QStringList SimController::barrierTypes() const {
    QStringList out;
    for (int t = 0; t < BARRIER_TYPE_COUNT; ++t) out << SimulationEngine::BarrierTypeName(t);
    return out;
}

QStringList SimController::generatorSizes() const {
    QStringList out;
    for (int s = 0; s < GENERATOR_SIZE_COUNT; ++s) out << QString("%1 (%2 kW)").arg(SimulationEngine::GeneratorSizeName(s)).arg(GENERATOR_CAPACITY_KW[s]);
    return out;
}

void SimController::beginTool(const QString& tool, int type) {
    if (!m_Loaded) return;
    m_Tool = tool;
    if (type >= 0) m_ToolType = type;
    m_ToolPoints.clear();
    m_ToolHover = false;
    if (tool == "cable") {
        m_ToolGenerator = selectedGeneratorId();
        if (m_ToolGenerator < 0) { m_Tool.clear(); emit message("Select a generator first"); }
    } else {
        m_ToolGenerator = -1;
    }
    if (tool == "home" && m_Multi.empty() && m_SelHuman < 0 && selectedGroupId() < 0) { m_Tool.clear(); emit message("Select people or a group first"); }
    emit toolChanged();
}

void SimController::cancelTool() {
    m_Tool.clear(); m_ToolPoints.clear(); m_ToolGenerator = -1; m_ToolHover = false;
    emit toolChanged();
}

void SimController::toolUndo() {
    if (!m_ToolPoints.empty()) { m_ToolPoints.pop_back(); emit toolChanged(); }
}

void SimController::toolClick(double x, double y) {
    if (!m_Loaded || m_Tool.isEmpty()) return;
    if (m_Tool == "barrier") {
        // A click on the first point closes the outline.
        if (m_ToolPoints.size() >= 3 && std::hypot(m_ToolPoints[0].x - x, m_ToolPoints[0].y - y) < 4.0) { toolFinish(true); return; }
        m_ToolPoints.push_back({ x, y });
        emit toolChanged();
    } else if (m_Tool == "generator") {
        const int id = m_Engine->AddGenerator(x, y, m_ToolType);
        emit message(QString("%1 placed: now click a street, building or substation to run a cable to").arg(SimulationEngine::GeneratorSizeName(m_ToolType)));
        auto found = m_Engine->GetSelectionInRect(x - 3, y - 3, x + 3, y + 3);
        for (const auto& e : found) if (e.Type == SEL_GENERATOR && e.ID == id) { Select(&e, 5.0); break; }
        m_Tool = "cable"; m_ToolGenerator = id; m_ToolPoints.clear();
        emit toolChanged();
    } else if (m_Tool == "cable") {
        std::string why;
        if (m_Engine->ConnectGenerator(m_ToolGenerator, x, y, &why)) {
            emit message(m_Engine->GridUp() ? "Connected. It takes over when the grid fails." : "Connected");
            cancelTool();
            RefreshSelection();
        } else {
            emit message(QString::fromStdString(why));
        }
    } else if (m_Tool == "home") {
        const int b = m_Engine->BuildingAtPoint(x, y);
        if (b < 0) { emit message("Click a building"); return; }
        const int gid = selectedGroupId();
        if (gid >= 0) {
            if (m_Engine->SetGroupShelter(gid, b)) emit message("The group's new home: they head there to shelter");
            else emit message("They can't live there (destroyed?)");
            ShowGroup(gid);
        } else {
            std::vector<int> who = m_Multi;
            if (who.empty() && m_SelHuman >= 0) who.push_back(m_SelHuman);
            const int n = m_Engine->SetHomes(who, b);
            emit message(QString("New home for %1 %2").arg(n).arg(n == 1 ? "person" : "people"));
            RefreshSelection();
        }
        cancelTool();
    }
}

void SimController::toolFinish(bool closed) {
    if (m_Tool == "barrier") {
        if (m_ToolPoints.size() < 2) { emit message("Click at least two points along the barrier"); return; }
        const int id = m_Engine->AddBarrier(m_ToolPoints, m_ToolType, closed);
        if (id >= 0) emit message(QString("%1 built").arg(SimulationEngine::BarrierTypeName(m_ToolType)));
        m_ToolPoints.clear();
        emit toolChanged();   // Stay in the tool: draw another
        return;
    }
    cancelTool();
}

void SimController::repairBarrier(int id) { if (m_Loaded && m_Engine->RepairBarrier(id)) RefreshSelection(); }
void SimController::removeBarrier(int id) { if (m_Loaded && m_Engine->RemoveBarrier(id)) clearSelection(); }
void SimController::refuelGenerator(int id) { if (m_Loaded && m_Engine->RefuelGenerator(id)) RefreshSelection(); }
void SimController::setGeneratorRunning(int id, bool on) { if (m_Loaded && m_Engine->SetGeneratorRunning(id, on)) RefreshSelection(); }
void SimController::disconnectGenerator(int id) { if (m_Loaded && m_Engine->DisconnectGenerator(id)) RefreshSelection(); }
void SimController::removeGenerator(int id) { if (m_Loaded && m_Engine->RemoveGenerator(id)) clearSelection(); }
