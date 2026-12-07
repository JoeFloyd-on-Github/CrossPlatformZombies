#pragma once
// 3D map view drawn with Qt RHI (Vulkan / Metal / D3D12 / OpenGL, chosen at run time).
//
// MapItem lives on the GUI thread and owns the camera and mouse/keyboard input. MapRenderer lives on the
// render thread: it uploads the static world meshes once, then each frame uploads only the agent
// instances (when a new sim snapshot arrives) and a small uniform block. Positions between two sim steps
// are interpolated in the vertex shader.
#include <QElapsedTimer>
#include <QQuickRhiItem>
#include <QVector3D>
#include <rhi/qrhi.h>

#include <chrono>
#include <memory>
#include <vector>

#include "SimTypes.h"
#include "WorldMeshes.h"

#include "SimController.h"

struct OrbitCamera {
    float targetX = 0, targetY = 0;  // Ground point looked at (metres)
    float yawDeg = 20;               // Heading the camera looks towards, 0 = north, clockwise
    float pitchDeg = 50;             // 90 = straight down
    float distance = 2500;           // Metres from target
    float fovDeg = 40;
};

class MapItem : public QQuickRhiItem {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(SimController* controller READ controller WRITE setController NOTIFY controllerChanged)
    Q_PROPERTY(QString backendName READ backendName NOTIFY statsChanged)
    Q_PROPERTY(QString renderStats READ renderStats NOTIFY statsChanged)
public:
    MapItem();
    QQuickRhiItemRenderer* createRenderer() override;

    SimController* controller() const { return m_Controller; }
    void setController(SimController* c);
    QString backendName() const { return m_Backend; }
    QString renderStats() const { return m_RenderStats; }

    // yaw/pitch in degrees, distance in metres; negative values keep the current setting.
    Q_INVOKABLE void setCamera(double yawDeg, double pitchDeg, double distance);
    Q_INVOKABLE void resetCamera();

    const OrbitCamera& camera() const { return m_Camera; }
    void reportFrame(const QString& backend, const QString& stats);   // From the renderer (in synchronize)

signals:
    void controllerChanged();
    void statsChanged();

protected:
    void mousePressEvent(QMouseEvent* e) override;
    void mouseMoveEvent(QMouseEvent* e) override;
    void mouseReleaseEvent(QMouseEvent* e) override;
    void wheelEvent(QWheelEvent* e) override;
    void keyPressEvent(QKeyEvent* e) override;

private:
    SimController* m_Controller = nullptr;
    OrbitCamera m_Camera;
    QPointF m_LastMouse;
    Qt::MouseButtons m_DragButtons;
    QString m_Backend, m_RenderStats;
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
    struct AgentInstance {   // 36 bytes, matches agent.vert
        float prevCur[4];
        float heightSize[4];
        quint8 color[4];
    };

    void CreatePipelines();
    void UploadWorld(QRhiResourceUpdateBatch* rub);
    void UploadMesh(QRhiResourceUpdateBatch* rub, GpuMesh& gm, const render::Mesh& m);
    void BuildInstances();

    QRhi* m_Rhi = nullptr;
    QRhiRenderPassDescriptor* m_RpDesc = nullptr;
    int m_SampleCount = 0;

    QRhiResourceUpdateBatch* m_PendingInit = nullptr;
    std::unique_ptr<QRhiBuffer> m_Ubuf, m_CornerBuf, m_InstanceBuf;
    std::unique_ptr<QRhiTexture> m_LandTex;
    std::unique_ptr<QRhiSampler> m_Sampler;
    std::unique_ptr<QRhiShaderResourceBindings> m_TerrainSrb, m_MeshSrb;
    std::unique_ptr<QRhiGraphicsPipeline> m_TerrainPipe, m_MeshPipe, m_RoadPipe, m_AgentPipe;
    GpuMesh m_Terrain, m_Buildings, m_Roads;

    // World and snapshots (from synchronize)
    SimController* m_Controller = nullptr;
    std::shared_ptr<const render::WorldMeshes> m_World, m_UploadedWorld;
    std::shared_ptr<const RenderSnapshot> m_Cur, m_Prev;
    std::chrono::steady_clock::time_point m_CurArrival;
    double m_SnapInterval = 0.1;
    bool m_InstancesDirty = false;
    std::vector<AgentInstance> m_Instances;
    std::vector<int> m_PrevIndex;     // Entity ID -> index in m_Prev's vector (-1 = none)
    quint32 m_InstanceCapacity = 0, m_InstanceCount = 0;

    OrbitCamera m_Camera;
    QElapsedTimer m_FpsTimer;
    int m_Frames = 0;
    double m_Fps = 0;
    quint64 m_DrawnTriangles = 0;
};
