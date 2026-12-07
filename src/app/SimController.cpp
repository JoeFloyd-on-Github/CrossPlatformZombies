#include "SimController.h"
#include "RegionPack.h"

#include <QMetaObject>
#include <QTimer>
#include <chrono>

SimController::SimController(QObject* parent) : QObject(parent) {
    auto* t = new QTimer(this);
    connect(t, &QTimer::timeout, this, &SimController::UpdateStatus);
    t->start(250);
}

SimController::~SimController() {
    m_Stop = true;
    if (m_LoadThread.joinable()) m_LoadThread.join();
    if (m_SimThread.joinable()) m_SimThread.join();
}

std::shared_ptr<const render::WorldMeshes> SimController::meshes() const {
    std::lock_guard<std::mutex> lk(m_MeshMutex);
    return m_Meshes;
}

bool SimController::running() const { return m_Loaded && !m_Engine->IsPaused(); }

void SimController::loadPack(const QString& packDir, int humans, int zombies) {
    if (m_LoadThread.joinable() || m_Loaded) return;   // One world per session for now (M4 adds reloading)
    m_Progress = "Opening " + packDir;
    emit progressChanged();
    const std::string dir = packDir.toStdString();
    m_LoadThread = std::thread([this, dir, humans, zombies] {
        auto post = [this](auto fn) { QMetaObject::invokeMethod(this, fn, Qt::QueuedConnection); };
        std::string err;
        auto pack = gisdata::RegionPackSource::Open(dir, &err);
        if (!pack) {
            post([this, e = QString::fromStdString(err)] { m_Progress = e; emit progressChanged(); emit loadFailed(e); });
            return;
        }
        SimParams p;
        const auto& m = pack->GetManifest();
        p.CenterLat = m.centerLat; p.CenterLon = m.centerLon; p.RadiusMeters = m.radiusMeters;
        if (humans > 0) p.HumanCount = humans;
        if (zombies > 0) p.ZombieCount = zombies;
        p.Source = pack;
        auto engine = std::make_unique<SimulationEngine>();
        engine->InitializeWorld(p, [&](int pct, const std::string& msg) {
            post([this, s = QString("%1% %2").arg(pct).arg(QString::fromStdString(msg))] { m_Progress = s; emit progressChanged(); });
            (void)m_Stop.load();
        });
        post([this] { m_Progress = "Building 3D world..."; emit progressChanged(); });
        auto meshes = std::make_shared<render::WorldMeshes>(render::BuildWorldMeshes(*engine));
        const QString info = QString("%1  |  %2 buildings, %3 roads, %4 humans  |  %5k triangles")
            .arg(QString::fromStdString(m.name)).arg(engine->GetBuildings().size()).arg(engine->GetRoads().size())
            .arg(engine->GetHumans().size()).arg(meshes->TriangleCount() / 1000);
        engine->SetPaused(true);
        post([this, e = engine.release(), meshes, info]() mutable {
            m_Engine.reset(e);
            { std::lock_guard<std::mutex> lk(m_MeshMutex); m_Meshes = meshes; }
            m_WorldInfo = info;
            m_Loaded = true;
            m_Progress.clear();
            m_SimThread = std::thread([this] { SimLoop(); });
            emit progressChanged();
            emit loadedChanged();
            emit runningChanged();
            UpdateStatus();
        });
    });
}

void SimController::run() { if (m_Loaded) { m_Engine->SetPaused(false); emit runningChanged(); } }
void SimController::pause() { if (m_Loaded) { m_Engine->SetPaused(true); emit runningChanged(); } }
void SimController::stepOnce() { if (m_Loaded) m_Engine->RequestSingleStep(); }
void SimController::setSpeed(double x) { if (m_Loaded) m_Engine->SetSpeedMultiplier(x); }

void SimController::UpdateStatus() {
    if (!m_Loaded) return;
    auto snap = m_Engine->GetSnapshot();
    if (!snap) return;
    const SimStats& s = snap->Stats;
    const SimParams& p = m_Engine->GetParams();
    const int hh = (int)p.CurrentTimeOfDay, mm = (int)((p.CurrentTimeOfDay - hh) * 60);
    const double speed = m_Engine->GetSpeedMultiplier();
    m_Status = QString("%1  Day %2 %3:%4  Step %5 s  Speed %6 (actual %7x, %8 ms/step)  |  Humans %9  Zombies %10  Infected %11  |  %12°C")
        .arg(running() ? "Running" : "Paused").arg((int)p.TotalSimDays + 1).arg(hh, 2, 10, QChar('0')).arg(mm, 2, 10, QChar('0'))
        .arg(m_Engine->GetStepSeconds()).arg(speed > 0 ? QString::number(speed) + "x" : QString("unlimited"))
        .arg(s.SimSpeed, 0, 'f', 1).arg(s.StepMs, 0, 'f', 1)
        .arg(s.TotalHumans).arg(s.TotalZombies).arg(s.HumansInfected).arg(snap->Weather.TempC, 0, 'f', 0);
    emit statusChanged();
}

// Same pacing as the MFC app: a step of dt sim-seconds is due dt / speed real seconds after the previous one.
void SimController::SimLoop() {
    using clock = std::chrono::steady_clock;
    auto nextStep = clock::now();
    while (!m_Stop) {
        if (!m_Engine->TryRunStep()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            nextStep = clock::now();
            continue;
        }
        const double pacing = m_Engine->GetPacingSeconds();
        if (pacing > 0.0) {
            nextStep += std::chrono::duration_cast<clock::duration>(std::chrono::duration<double>(pacing));
            const auto now = clock::now();
            if (nextStep < now - std::chrono::milliseconds(250)) nextStep = now;   // Behind: don't try to catch up
            const double speed = m_Engine->GetSpeedMultiplier(), step = m_Engine->GetStepSeconds();
            while (!m_Stop && clock::now() < nextStep) {
                if (m_Engine->IsPaused() || m_Engine->GetSpeedMultiplier() != speed || m_Engine->GetStepSeconds() != step) {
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
