#pragma once
// 3D map view drawn with Qt RHI (Vulkan / Metal / D3D12 / OpenGL, chosen at run time).
//
// MapItem lives on the GUI thread and owns the camera and mouse/keyboard input. MapRenderer lives on the
// render thread: it uploads the static world meshes once, then each frame uploads only the agent
// instances (when a new sim snapshot arrives), building status (when it changes) and a small uniform
// block. Positions between two sim steps are interpolated in the vertex shader.
#include <QElapsedTimer>
#include <QQuickRhiItem>
#include <QVector3D>
#include <rhi/qrhi.h>

#include <memory>
#include <vector>

#include "SimController.h"
#include "SimTypes.h"
#include "SnapshotTimeline.h"
#include "ViewMath.h"
#include "WorldMeshes.h"
#include "ItemModels.h"
#include "Avatars.h"
#include "PhotoRenderer.h"

class MapItem : public QQuickRhiItem {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(SimController* controller READ controller WRITE setController NOTIFY controllerChanged)
    Q_PROPERTY(QString backendName READ backendName NOTIFY statsChanged)
    Q_PROPERTY(QString renderStats READ renderStats NOTIFY statsChanged)
    Q_PROPERTY(double viewWidthMeters READ viewWidthMeters NOTIFY cameraChanged)
    Q_PROPERTY(double headingDeg READ headingDeg NOTIFY cameraChanged)       // Direction the view faces, 0 = north
    Q_PROPERTY(double pitchDeg READ pitchDeg NOTIFY cameraChanged)           // Overhead: 90 = straight down; street: look up/down
    Q_PROPERTY(double viewHeight READ viewHeight NOTIFY cameraChanged)       // Camera height above the ground (m)
    Q_PROPERTY(bool streetView READ streetView WRITE setStreetView NOTIFY cameraChanged)
    // Follow the selected person or zombie: the view re-centres on them once they leave it.
    Q_PROPERTY(bool following READ following WRITE setFollowing NOTIFY followingChanged)
    // Shift + left drag: the selection box being drawn (screen pixels; empty when none).
    Q_PROPERTY(QRectF selectionBox READ selectionBox NOTIFY selectionBoxChanged)
public:
    MapItem();
    QQuickRhiItemRenderer* createRenderer() override;

    SimController* controller() const { return m_Controller; }
    void setController(SimController* c);
    QString backendName() const { return m_Backend; }
    QString renderStats() const { return m_RenderStats; }
    double viewWidthMeters() const;
    double headingDeg() const { return m_Camera.yawDeg; }
    double pitchDeg() const { return m_Camera.street ? m_Camera.lookPitchDeg : m_Camera.pitchDeg; }
    double viewHeight() const;
    bool streetView() const { return m_Camera.street; }
    void setStreetView(bool on);
    Q_INVOKABLE void toggleStreetView() { setStreetView(!m_Camera.street); }
    Q_INVOKABLE void rotateBy(double degrees);       // Turn the view (both modes)
    Q_INVOKABLE void tiltBy(double degrees);         // Overhead: towards the horizon (-) / straight down (+); street: look up/down
    Q_INVOKABLE void zoomBy(double factor);          // Overhead: distance x factor; street: eye height x factor
    bool following() const { return m_Following; }
    void setFollowing(bool on);
    Q_INVOKABLE void faceNorth() { m_Camera.yawDeg = 0; CameraMoved(); }

    // yaw/pitch in degrees, distance in metres; negative values keep the current setting.
    Q_INVOKABLE void setCamera(double yawDeg, double pitchDeg, double distance);
    Q_INVOKABLE void resetCamera();
    // Centres the view on a world point; distance <= 0 keeps the current zoom.
    Q_INVOKABLE void flyTo(double x, double y, double distance = -1);

    const OrbitCamera& camera() const { return m_Camera; }
    ViewSetup guiView() const;                                      // For the overlay and picking
    bool GroundAt(const QPointF& px, float& x, float& y) const;     // Pixel -> terrain point
    float TerrainZ(float x, float y) const;
    void reportFrame(const QString& backend, const QString& stats); // From the renderer (in synchronize)

signals:
    void controllerChanged();
    void statsChanged();
    void cameraChanged();
    void followingChanged();
    // Left click without dragging: world point and a pick radius matching ~10 px on screen.
    void clicked(double worldX, double worldY, double radiusMeters);
    // Right click without dragging.
    void contextMenuRequested(double worldX, double worldY, double screenX, double screenY);
    void selectionBoxChanged();

protected:
    void mousePressEvent(QMouseEvent* e) override;
    void mouseMoveEvent(QMouseEvent* e) override;
    void mouseReleaseEvent(QMouseEvent* e) override;
    void wheelEvent(QWheelEvent* e) override;
    void keyPressEvent(QKeyEvent* e) override;
    void mouseDoubleClickEvent(QMouseEvent* e) override;
    void hoverMoveEvent(QHoverEvent* e) override;
public:
    QRectF selectionBox() const { return m_Box; }
protected:

private:
    void CameraMoved();
    void ClampTarget();
    bool FollowedPosition(float& x, float& y);     // Latest position of the selected person / zombie
    void FollowTick(bool force);
    bool m_Following = false;
    int m_FollowFrame = 0, m_FollowHint = -1;
    void MoveStreet(float forward, float right);   // Street view: walk (metres)
    OrbitCamera m_SavedOrbit;                       // Overhead camera to return to from street view

    SimController* m_Controller = nullptr;
    OrbitCamera m_Camera;
    QPointF m_PressPos, m_LastMouse;
    Qt::MouseButtons m_DragButtons;
    bool m_Dragged = false;
    QString m_Backend, m_RenderStats;
    QRectF m_Box;            // Selection box (screen)
    bool m_Boxing = false;   // Shift + left drag in progress
    void FinishBox(bool add);
};

class MapRenderer : public QQuickRhiItemRenderer {
public:
    void initialize(QRhiCommandBuffer* cb) override;
    void synchronize(QQuickRhiItem* item) override;
    void render(QRhiCommandBuffer* cb) override;

private:
    struct GpuMesh {
        std::unique_ptr<QRhiBuffer> vbuf, ibuf;
        quint32 indexCount = 0;
        std::vector<render::Chunk> chunks;
    };
    struct AgentInstance {   // 56 bytes, matches agent.vert
        float prevCur[4];    // previous x, y, current x, y
        float via[4];        // corners turned in between (copies of the ends when it went straight)
        float heightSize[4]; // previous z, current z, size (m), minimum size (px)
        quint8 color[4];     // clothing
        quint8 anim[4];      // AF_* flags, action + 16 x hand weapon, facing angle, seed
    };

    struct ItemInstance {    // 36 bytes, matches item.vert's per-instance inputs
        float posYaw[4];     // x, y, z, yaw
        float tiltScale[4];  // tilt about the model's x axis, scale, ground height under the pile, unused
        quint8 tint[4];
    };
    // A pile's objects are m_PileObjects[first, first + count) and its shadows m_PileShadows[shadowFirst, + shadowCount).
    struct Pile { float x, y, z, radius, height; quint32 first, count, shadowFirst, shadowCount; };

    void CreatePipelines();
    void CreateAvatarPipeline();
    void RebuildBindings();
    void BuildPiles();                                 // New snapshot: lay out every pile on the ground
    void BuildItemInstances(const ViewSetup& v);       // Each frame: the piles big enough to see, grouped by model
    void UploadWorld(QRhiResourceUpdateBatch* rub);
    void UploadMesh(QRhiResourceUpdateBatch* rub, GpuMesh& gm, const render::Mesh& m);
    void UploadBuildingStatus(QRhiResourceUpdateBatch* rub);
    void BuildInstances();
    // People's 3D bodies (render::AvatarLibrary): the nearest figures in view (up to SimController::avatarLimit),
    // posed on the CPU into a palette texture and skinned on the GPU; their sprites are hidden. Everyone else,
    // and everyone indoors, stays a sprite.
    struct AvatarInstance {   // 80 bytes, matches avatar.vert's per-instance inputs
        float posYaw[4];      // x, y, ground z, heading (radians)
        float scale[4];       // height scale, width scale, palette row, hip height (cm, bind pose)
        float top[4];         // clothes above the hips: hue turn, saturation, value; grey hair 0..1
        float bottom[4];      // below the hips: hue turn, saturation, value; zombie decay (-1: alive)
        float extra[4];       // seed 0..1, eye height (cm, bind pose), avatar index (not used by the shader), unused
    };
    struct AvatarDraw { quint32 avatar, first, count; };
    bool UploadAvatars(QRhiResourceUpdateBatch* rub);   // Once the library has loaded; false if it can't be shown
    void BuildAvatars(const ViewSetup& v);              // Each frame: choose, animate and pose the 3D figures
    void UploadSprites(QRhiResourceUpdateBatch* rub, bool full);   // Sprites, hiding those drawn in 3D

    QRhi* m_Rhi = nullptr;
    QRhiRenderPassDescriptor* m_RpDesc = nullptr;
    int m_SampleCount = 0;

    QRhiResourceUpdateBatch* m_PendingInit = nullptr;
    std::unique_ptr<QRhiBuffer> m_Ubuf, m_CornerBuf, m_InstanceBuf;
    std::unique_ptr<QRhiTexture> m_LandTex, m_StatusTex;
    std::unique_ptr<QRhiSampler> m_Sampler, m_NearestSampler;
    std::unique_ptr<QRhiShaderResourceBindings> m_TerrainSrb, m_MeshSrb, m_AgentSrb;
    std::unique_ptr<QRhiGraphicsPipeline> m_TerrainPipe, m_MeshPipe, m_RoadPipe, m_AgentPipe, m_IndoorPipe;
    GpuMesh m_Terrain, m_Buildings, m_Roads;
    // Photo-realistic view (View menu): drawn instead of the classic terrain, and of the classic roads and buildings
    // wherever its detailed chunks are loaded.
    PhotoRenderer m_Photo;
    std::shared_ptr<const render::PhotoSource> m_PhotoSource;
    bool m_AlwaysDay = false;   // View > Always Daylight: render night as day
    bool m_PhotoOn = false, m_PhotoActive = false;   // Switched on; drawing this frame (off while the textures are made)

    SimController* m_Controller = nullptr;
    std::shared_ptr<const render::WorldMeshes> m_World, m_UploadedWorld;
    SnapshotTimeline m_Timeline;
    std::shared_ptr<const std::vector<unsigned char>> m_UploadedStatus, m_UploadedLights;
    bool m_InstancesDirty = false;
    std::vector<AgentInstance> m_Instances;
    quint32 m_InstanceCapacity = 0, m_InstanceCount = 0, m_OutdoorCount = 0;   // Outdoor figures first, then indoor ones
    // Day and night (UpdateSkyLight, from the snapshot's sun and moon): light direction for shading, a higher one for
    // shadows, and the colours in Globals (sunLight, ambLight, skyColor).
    struct SkyLight { QVector3D dir{ -0.45f, 0.35f, 0.82f }, shadowDir{ -0.45f, 0.35f, 0.82f }; float sun[4]{ 1, 1, 1, 0 }, amb[4]{ 1, 1, 1, 1 }, sky[4]{ 0.72f, 0.80f, 0.88f, 1 }; };
    SkyLight m_Light;
    void UpdateSkyLight();
    QElapsedTimer m_AnimClock;   // Animation time for walk cycles and fights (Globals.world.w)
    std::vector<quint32> m_HumanSprite, m_ZombieSprite;   // Sprite instance of each snapshot human / zombie (~0u indoors)

    std::shared_ptr<const render::AvatarLibrary> m_AvatarLib, m_UploadedAvatarLib;
    bool m_AvatarsFailed = false, m_AvatarsOn = true;   // m_AvatarsOn: SimController::showAvatars
    int m_AvatarLimit = 0, m_PaletteRows = 0, m_PaletteWidth = 0;
    std::unique_ptr<QRhiBuffer> m_AvatarVbuf, m_AvatarIbuf, m_AvatarInstBuf;
    std::unique_ptr<QRhiTexture> m_AvatarColor, m_AvatarNormal, m_Palette;
    std::unique_ptr<QRhiSampler> m_AvatarSampler;
    std::unique_ptr<QRhiShaderResourceBindings> m_AvatarSrb;
    std::unique_ptr<QRhiGraphicsPipeline> m_AvatarPipe;
    render::FigureAnimator m_Animator;
    std::vector<AvatarInstance> m_AvatarInstances;
    std::vector<AvatarDraw> m_AvatarDraws;
    std::vector<float> m_PaletteData;
    std::vector<quint32> m_HiddenSprites, m_HiddenOnGpu;   // Sprite instances shown as 3D bodies (this frame / uploaded)
    std::vector<ItemInstance> m_AvatarShadows;             // Their shadows (drawn with the items' shadows)
    double m_LastAvatarTime = -1.0;
    // People near the camera (latest positions), gathered once per snapshot or when the camera moves far:
    // the per-frame choice only looks at these. Index i < humans: human i, else zombie i - humans.
    std::vector<quint32> m_NearPeople;
    const RenderSnapshot* m_NearSnapshot = nullptr;
    float m_NearX = 0, m_NearY = 0, m_NearReach = 0;

    // Things on the ground: 3D models (render::ItemModels) drawn per model with instancing, over soft shadows.
    std::unique_ptr<QRhiGraphicsPipeline> m_ItemPipe, m_ItemShadowPipe;
    std::unique_ptr<QRhiBuffer> m_ItemModelBuf, m_ItemInstBuf;
    quint32 m_ItemInstCapacity = 0;
    std::vector<Pile> m_Piles;
    std::vector<render::ItemPlacement> m_PileObjects;
    std::vector<ItemInstance> m_PileShadows;          // Soft contact shadows, ready to draw (world positions)
    std::vector<ItemInstance> m_ItemInstances;
    quint32 m_ItemFirst[render::IM_COUNT] = {}, m_ItemCount[render::IM_COUNT] = {};   // Instances of each model

    // Structures: street lights (lit at night on live feeders), substations, OSM power poles, generators and their
    // cables, player-built barriers. Built in 200 m cells when any of them changes; drawn with the items.
    struct StructItem { quint8 model; ItemInstance inst; };
    struct StructCell { float x = 0, y = 0, z = 0, r = 0; std::vector<StructItem> items; };
    std::vector<StructCell> m_StructCells;
    std::shared_ptr<const PowerLayout> m_PowerLayout;
    const void* m_StructKey[5] = {};
    bool m_StructLampsOn = false, m_StructPhoto = false;
    void BuildStructures();

    OrbitCamera m_Camera;
    QElapsedTimer m_FpsTimer;
    int m_Frames = 0;
    double m_Fps = 0;
    quint64 m_DrawnTriangles = 0;
};
