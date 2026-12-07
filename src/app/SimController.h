#pragma once
// Owns the simulation engine for the app: loads a region pack on a worker thread, builds the static world
// meshes, and runs the paced simulation loop on its own thread (port of the MFC ThreadManager::SimLoop).
// The UI only reads published snapshots (engine.GetSnapshot()) and never takes the engine lock to draw.
#include <QObject>
#include <QString>
#include <QtQml/qqmlregistration.h>
#include <atomic>
#include <memory>
#include <mutex>
#include <thread>

#include "SimulationEngine.h"
#include "WorldMeshes.h"

class SimController : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Created by main()")
    Q_PROPERTY(bool loaded READ loaded NOTIFY loadedChanged)
    Q_PROPERTY(bool running READ running NOTIFY runningChanged)
    Q_PROPERTY(QString status READ status NOTIFY statusChanged)
    Q_PROPERTY(QString progress READ progress NOTIFY progressChanged)
    Q_PROPERTY(QString worldInfo READ worldInfo NOTIFY loadedChanged)
public:
    explicit SimController(QObject* parent = nullptr);
    ~SimController() override;

    // Starts loading in the background. humans/zombies <= 0 keep the engine defaults.
    Q_INVOKABLE void loadPack(const QString& packDir, int humans = 0, int zombies = 0);
    Q_INVOKABLE void run();
    Q_INVOKABLE void pause();
    Q_INVOKABLE void toggleRun() { running() ? pause() : run(); }
    Q_INVOKABLE void stepOnce();
    Q_INVOKABLE void setSpeed(double multiplier);   // Simulated seconds per real second, 0 = unlimited

    bool loaded() const { return m_Loaded; }
    bool running() const;
    QString status() const { return m_Status; }
    QString progress() const { return m_Progress; }
    QString worldInfo() const { return m_WorldInfo; }

    // Safe from any thread once loaded() (both are immutable after loading).
    SimulationEngine* engine() const { return m_Loaded ? m_Engine.get() : nullptr; }
    std::shared_ptr<const render::WorldMeshes> meshes() const;

signals:
    void loadedChanged();
    void runningChanged();
    void statusChanged();
    void progressChanged();
    void loadFailed(const QString& error);

private:
    void SimLoop();
    void UpdateStatus();

    std::unique_ptr<SimulationEngine> m_Engine;
    std::shared_ptr<const render::WorldMeshes> m_Meshes;
    mutable std::mutex m_MeshMutex;
    std::thread m_LoadThread, m_SimThread;
    std::atomic<bool> m_Stop{ false };
    bool m_Loaded = false;
    QString m_Status = "No world loaded", m_Progress, m_WorldInfo;
};
