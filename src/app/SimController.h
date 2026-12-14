#pragma once
// Owns the simulation engine for the app: loads a region pack (or a save) on a worker thread, builds the
// static world meshes, runs the paced simulation loop on its own thread (port of the MFC
// ThreadManager::SimLoop), and exposes everything the panels show as QML properties.
// The UI only reads published snapshots (GetSnapshot / GetCombatData) and never takes the engine lock
// to draw; actions that change the world (place/remove entities, select, save) use the engine's
// PriorityLock internally.
#include <QObject>
#include <QString>
#include <QUrl>
#include <QVariantList>
#include <QtQml/qqmlregistration.h>
#include <atomic>
#include <memory>
#include <mutex>
#include <thread>

#include "SimulationEngine.h"
#include "WorldMeshes.h"
#include "Avatars.h"
#include "PhotoWorld.h"

class SimController : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Created by main()")
    Q_PROPERTY(bool loaded READ loaded NOTIFY loadedChanged)
    Q_PROPERTY(bool busy READ busy NOTIFY progressChanged)
    Q_PROPERTY(bool running READ running NOTIFY runningChanged)
    Q_PROPERTY(QString status READ status NOTIFY statusChanged)
    Q_PROPERTY(QString progress READ progress NOTIFY progressChanged)
    Q_PROPERTY(QString worldInfo READ worldInfo NOTIFY loadedChanged)
    Q_PROPERTY(QString packDir READ packDir NOTIFY loadedChanged)
    Q_PROPERTY(double stepSeconds READ stepSeconds WRITE setStepSeconds NOTIFY settingsChanged)
    Q_PROPERTY(double speed READ speed WRITE setSpeed NOTIFY settingsChanged)
    Q_PROPERTY(bool slowMo READ slowMo WRITE setSlowMo NOTIFY settingsChanged)
    Q_PROPERTY(bool showAvatars READ showAvatars WRITE setShowAvatars NOTIFY settingsChanged)   // 3D people (off: sprites only)
    Q_PROPERTY(bool alwaysDaylight READ alwaysDaylight WRITE setAlwaysDaylight NOTIFY settingsChanged)   // Render night as day (View menu)
    Q_PROPERTY(bool photoreal READ photoreal WRITE setPhotoreal NOTIFY settingsChanged)   // Photo-realistic world (View menu)
    Q_PROPERTY(bool avatarsAvailable READ avatarsAvailable NOTIFY settingsChanged)              // A limit above 0 and the pack loaded
    Q_PROPERTY(bool slowMoActive READ slowMoActive NOTIFY statusChanged)
    Q_PROPERTY(bool combatInFocus READ combatInFocus NOTIFY statusChanged)
    Q_PROPERTY(QVariantList statGroups READ statGroups NOTIFY statusChanged)
    Q_PROPERTY(QVariantList encounters READ encounters NOTIFY combatDataChanged)
    Q_PROPERTY(QVariantList attackLog READ attackLog NOTIFY combatDataChanged)
    Q_PROPERTY(QVariantList selection READ selection NOTIFY selectionChanged)
    Q_PROPERTY(QVariantList editFields READ editFields NOTIFY selectionChanged)
    Q_PROPERTY(QVariantList tuningFields READ tuningFields NOTIFY tuningChanged)   // Tuning menu (zombies / people)
    Q_PROPERTY(int selectedHumanId READ selectedHumanId NOTIFY selectionChanged)
    Q_PROPERTY(int selectedZombieId READ selectedZombieId NOTIFY selectionChanged)
    Q_PROPERTY(int selectedGroupId READ selectedGroupId NOTIFY selectionChanged)
    Q_PROPERTY(int selectedGeneratorId READ selectedGeneratorId NOTIFY selectionChanged)
    Q_PROPERTY(QVariantList groups READ groups NOTIFY groupsChanged)              // Active groups, largest first
    Q_PROPERTY(int multiCount READ multiCount NOTIFY selectionChanged)            // People picked with the selection box
    // Map tools (Build menu, Assign Home): "" none, "barrier", "generator", "cable", "home".
    Q_PROPERTY(QString tool READ tool NOTIFY toolChanged)
    Q_PROPERTY(int toolType READ toolType WRITE setToolType NOTIFY toolChanged)   // Barrier type / generator size
    Q_PROPERTY(int toolPointCount READ toolPointCount NOTIFY toolChanged)
public:
    explicit SimController(QObject* parent = nullptr);
    ~SimController() override;

    struct WorldOptions {
        int humans = 0, zombies = 0;          // <= 0: engine defaults
        int year = 0, month = 0, day = 0;     // 0: today
        double hour = -1;                     // < 0: engine default (noon)
        double gunRate = -1;                  // < 0: engine default
    };

    // Starts loading in the background, replacing any loaded world.
    // humans: 0 = engine default, -1 = the census population (when the pack has census data).
    // useRegionData = false runs the MFC app's model (no census/jobs/POI supplies/levels/NOAA, flat terrain).
    Q_INVOKABLE void loadPack(const QString& packDir, int humans = 0, int zombies = 0,
                              const QString& date = QString(), double hour = -1, double gunRate = -1, bool useRegionData = true,
                              double lateDays = 0);   // > 0: a late-stage world that many days after the outbreak
    Q_INVOKABLE void saveTo(const QString& path);
    Q_INVOKABLE QString urlToPath(const QUrl& url) const { return url.isLocalFile() ? url.toLocalFile() : url.toString(); }
    Q_INVOKABLE void loadSave(const QString& path);

    Q_INVOKABLE void run();
    Q_INVOKABLE void pause();
    Q_INVOKABLE void toggleRun() { running() ? pause() : run(); }
    Q_INVOKABLE void stepOnce();
    Q_INVOKABLE void stepSizeUp();
    Q_INVOKABLE void stepSizeDown();
    Q_INVOKABLE QVariantList stepPresets() const;
    Q_INVOKABLE QVariantList speedPresets() const;

    // Map interactions (world metres).
    Q_INVOKABLE void selectAt(double x, double y, double radius);
    Q_INVOKABLE void clearSelection();
    // Global tuning (Tuning menu): applies to the world now and to every world loaded later; remembered between runs.
    QVariantList tuningFields() const;
    Q_INVOKABLE void setTuning(const QString& key, double value);
    Q_INVOKABLE void resetTuning(const QString& group);   // "" = everything
    Q_INVOKABLE void selectHuman(int id);
    void selectBuildingAt(double x, double y, double radius);   // Testing (--select-building): prefers one with people in   // By ID (a building's list of who is inside)
    // Writes one attribute of the selected person / zombie / building (keys from editFields).
    Q_INVOKABLE void setField(const QString& key, double value);
    Q_INVOKABLE void placeHuman(double x, double y);
    Q_INVOKABLE void placeZombie(double x, double y);
    Q_INVOKABLE void removeNearest(double x, double y, double radius, bool human);
    // ResourceType; kind = GunType/BowType/MeleeType of a weapon; amount = rounds, arrows or person-days (< 0: default).
    Q_INVOKABLE void placeResource(double x, double y, int type, int kind = 0, double amount = -1.0);

    // ---- Groups and box selection (SimulationEngine_Command.cpp)
    Q_INVOKABLE void selectGroup(int id);
    // People inside a world polygon (flat list x0, y0, x1, y1, ...): the selection box. add: keep those already picked.
    Q_INVOKABLE void selectInPolygon(const QVariantList& xy, bool add = false);
    Q_INVOKABLE void createGroupFromSelection(const QString& name);
    Q_INVOKABLE void addSelectionToGroup(int groupId);
    Q_INVOKABLE void removeSelectionFromGroups();
    Q_INVOKABLE void setGroupLeader(int groupId, int humanId);   // humanId < 0: let them choose
    Q_INVOKABLE void disbandGroup(int groupId);
    Q_INVOKABLE void renameGroup(int groupId, const QString& name);
    Q_INVOKABLE void unselectPerson(int humanId);                // Drop one person from the box selection
    // ---- Map tools
    Q_INVOKABLE void beginTool(const QString& tool, int type = -1);
    Q_INVOKABLE void cancelTool();
    Q_INVOKABLE void toolClick(double x, double y);
    Q_INVOKABLE void toolUndo();
    Q_INVOKABLE void toolFinish(bool closed);
    void setToolHover(double x, double y) { m_ToolHoverX = x; m_ToolHoverY = y; m_ToolHover = true; }
    bool toolHover(double& x, double& y) const { x = m_ToolHoverX; y = m_ToolHoverY; return m_ToolHover; }
    const std::vector<SimPoint>& toolPoints() const { return m_ToolPoints; }
    int toolGenerator() const { return m_ToolGenerator; }
    // ---- Barriers and generators (the selection panel's buttons)
    Q_INVOKABLE void repairBarrier(int id);
    Q_INVOKABLE void removeBarrier(int id);
    Q_INVOKABLE void refuelGenerator(int id);
    Q_INVOKABLE void setGeneratorRunning(int id, bool on);
    Q_INVOKABLE void disconnectGenerator(int id);
    Q_INVOKABLE void removeGenerator(int id);
    Q_INVOKABLE QStringList barrierTypes() const;
    Q_INVOKABLE QStringList generatorSizes() const;
    int selectedGroupId() const { return m_SelType == SEL_GROUP ? m_SelId : -1; }
    int selectedGeneratorId() const { return m_SelType == SEL_GENERATOR ? m_SelId : -1; }
    QVariantList groups() const { return m_Groups; }
    int multiCount() const { return (int)m_Multi.size(); }
    const std::vector<int>& multiSelection() const { return m_Multi; }
    const std::vector<int>& groupMembers() const { return m_GroupMembers; }   // Of the selected group
    QString tool() const { return m_Tool; }
    int toolType() const { return m_ToolType; }
    void setToolType(int t) { if (t != m_ToolType) { m_ToolType = t; emit toolChanged(); } }
    int toolPointCount() const { return (int)m_ToolPoints.size(); }

    bool loaded() const { return m_Loaded; }
    bool busy() const { return m_LoadThread.joinable(); }
    bool running() const;
    QString status() const { return m_Status; }
    QString progress() const { return m_Progress; }
    QString worldInfo() const { return m_WorldInfo; }
    QString packDir() const { return m_PackDir; }
    double stepSeconds() const;
    void setStepSeconds(double s);
    double speed() const;
    Q_INVOKABLE void setSpeed(double multiplier);   // Simulated seconds per real second, 0 = unlimited
    bool slowMo() const;
    void setSlowMo(bool on);
    bool slowMoActive() const { return m_Loaded && m_Engine->IsCombatSlowMoActive(); }
    bool combatInFocus() const { return m_CombatInFocus; }
    QVariantList statGroups() const { return m_StatGroups; }
    QVariantList encounters() const { return m_Encounters; }
    QVariantList attackLog() const { return m_AttackLog; }
    QVariantList selection() const { return m_Selection; }
    QVariantList editFields() const { return m_EditFields; }
    int selectedHumanId() const { return m_SelHuman; }
    int selectedZombieId() const { return m_SelZombie; }

    // Safe from the GUI thread (and the render thread during synchronize) while loaded().
    SimulationEngine* engine() const { return m_Loaded ? m_Engine.get() : nullptr; }
    std::shared_ptr<const render::WorldMeshes> meshes() const;
    // What the photo-realistic view builds its chunks from (render/PhotoWorld.h); null until a world has loaded.
    std::shared_ptr<const render::PhotoSource> photoSource() const;
    bool photoreal() const { return m_Photoreal; }
    bool alwaysDaylight() const { return m_AlwaysDaylight; }
    void setAlwaysDaylight(bool on) { if (m_AlwaysDaylight.exchange(on) != on) emit settingsChanged(); }
    void setPhotoreal(bool on) { if (m_Photoreal.exchange(on) != on) emit settingsChanged(); }
    // People's 3D bodies (render/Avatars.h): loaded in the background, null until then (or without a pack).
    // limit: most people drawn as 3D bodies at once (the nearest); 0 = sprites only.
    void loadAvatars(const QString& path, int limit);
    std::shared_ptr<const render::AvatarLibrary> avatars() const;
    int avatarLimit() const { return m_AvatarLimit; }           // Configured limit (sizes the GPU palette)
    bool showAvatars() const { return m_ShowAvatars; }          // View menu switch: draw the 3D bodies or only sprites
    void setShowAvatars(bool on) { if (m_ShowAvatars.exchange(on) != on) emit settingsChanged(); }
    bool avatarsAvailable() const { return avatars() != nullptr; }   // Greys out the View menu item until the pack has loaded
    // --avatar-count given on the command line: show them whatever the remembered menu setting says.
    Q_INVOKABLE bool avatarsRequested() const { return m_AvatarsRequested; }
    void setAvatarsRequested(bool on) { m_AvatarsRequested = on; }
    // --photo given on the command line: photo-realistic view whatever the remembered menu setting says.
    Q_INVOKABLE bool photorealRequested() const { return m_PhotoRequested; }
    Q_INVOKABLE bool daylightRequested() const { return m_DaylightRequested; }
    void setDaylightRequested(bool on) { m_DaylightRequested = on; }
    void setPhotorealRequested(bool on) { m_PhotoRequested = on; }

signals:
    void loadedChanged();
    void runningChanged();
    void statusChanged();
    void progressChanged();
    void settingsChanged();
    void tuningChanged();
    void combatDataChanged();
    void selectionChanged();
    void groupsChanged();
    void toolChanged();
    void loadFailed(const QString& error);
    void message(const QString& text);

private:
    void StartLoad(std::function<std::unique_ptr<SimulationEngine>(std::string& err, QString& packDir)> build);
    void Unload();
    void SimLoop();
    void UpdateStatus();
    void RefreshSelection();

    std::unique_ptr<SimulationEngine> m_Engine;
    std::shared_ptr<const render::WorldMeshes> m_Meshes;
    std::shared_ptr<const render::PhotoSource> m_PhotoSource;
    std::atomic<bool> m_Photoreal{ false }, m_AlwaysDaylight{ false };
    mutable std::mutex m_MeshMutex;
    std::thread m_LoadThread, m_SimThread, m_AvatarThread;
    std::shared_ptr<const render::AvatarLibrary> m_Avatars;
    std::atomic<int> m_AvatarLimit{ 0 };
    bool m_AvatarsRequested = false, m_PhotoRequested = false, m_DaylightRequested = false;
    std::atomic<bool> m_ShowAvatars{ false };   // Off by default (View menu; --avatar-count turns it on)
    std::atomic<bool> m_StopSim{ false };
    bool m_Loaded = false, m_CombatInFocus = false;
    QString m_Status = "No world loaded", m_Progress, m_WorldInfo, m_PackDir;
    QVariantList m_StatGroups, m_Encounters, m_AttackLog, m_Selection;
    unsigned long long m_CombatVersion = 0;
    int m_SelHuman = -1, m_SelZombie = -1, m_SelType = -1, m_SelId = -1;
    QVariantList m_EditFields;
    void RefreshEditFields();
    void ApplyTuning();
    SimConfig m_Tuning;   // Only the kTuning members are used
    void Select(const SelectedEntity* e, double radius);   // Make e (or nothing) the selection
    static QVariantList AttributesOf(const SelectedEntity& e);
    static QVariantList PeopleOf(const SelectedEntity& e);
    double m_SelRadius = 5;
    QVariantList m_Groups;
    std::vector<int> m_Multi, m_GroupMembers;
    QString m_Tool;
    int m_ToolType = 1, m_ToolGenerator = -1;
    std::vector<SimPoint> m_ToolPoints;
    double m_ToolHoverX = 0, m_ToolHoverY = 0;
    bool m_ToolHover = false;
    void RefreshGroups();
    void ShowGroup(int id);      // The selection panel for a group
    void ShowMulti();            // ...for the box selection
    void SelectById(int type, int id, double x, double y);   // Re-find and select an entity at (x, y)
};
