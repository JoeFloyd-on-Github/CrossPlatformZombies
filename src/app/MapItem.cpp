#include "MapItem.h"
#include "SimController.h"

#include <QFile>
#include <QKeyEvent>
#include <QMatrix4x4>
#include <QMouseEvent>
#include <QQuickWindow>
#include <QTimer>
#include <QWheelEvent>
#include <algorithm>
#include <cmath>
#include <cstring>

namespace {

constexpr float kDegToRad = 3.14159265f / 180.0f;

QShader LoadShader(const QString& name) {
    QFile f(name);
    if (!f.open(QIODevice::ReadOnly)) qFatal("Missing shader %s", qPrintable(name));
    return QShader::fromSerialized(f.readAll());
}

// Must match the uniform block in the shaders.
struct Globals {
    float viewProj[16];
    float sunDir[4];
    float camPos[4];
    float params[4];
    float world[4];
    float skyColor[4];
};

const float kSky[4] = { 0.72f, 0.80f, 0.88f, 1.0f };

// View frustum from a view-projection matrix (Gribb/Hartmann); planes point inwards. The near plane is
// left out: clip-space depth conventions differ between backends, and the far plane is generous anyway.
struct Frustum {
    QVector4D planes[5];
    explicit Frustum(const QMatrix4x4& m) {
        const QVector4D r0 = m.row(0), r1 = m.row(1), r3 = m.row(3), r2 = m.row(2);
        planes[0] = r3 + r0; planes[1] = r3 - r0; planes[2] = r3 + r1; planes[3] = r3 - r1; planes[4] = r3 - r2;
    }
    bool Intersects(const render::Chunk& c) const {
        for (const QVector4D& p : planes) {
            // The box corner furthest along the plane normal.
            const float x = p.x() >= 0 ? c.maxX : c.minX, y = p.y() >= 0 ? c.maxY : c.minY, z = p.z() >= 0 ? c.maxZ : c.minZ;
            if (p.x() * x + p.y() * y + p.z() * z + p.w() < 0) return false;
        }
        return true;
    }
};

float DistanceToBox(const QVector3D& p, const render::Chunk& c) {
    const float dx = std::max({ c.minX - p.x(), 0.0f, p.x() - c.maxX });
    const float dy = std::max({ c.minY - p.y(), 0.0f, p.y() - c.maxY });
    const float dz = std::max({ c.minZ - p.z(), 0.0f, p.z() - c.maxZ });
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}

// Agent colours by state (humans) / decay (zombies).
void HumanColor(unsigned char state, quint8* c) {
    auto set = [c](int r, int g, int b) { c[0] = (quint8)r; c[1] = (quint8)g; c[2] = (quint8)b; c[3] = 255; };
    switch (state) {
    case STATE_FLEEING: set(0, 200, 255); break;
    case STATE_COMBAT: set(255, 150, 0); break;
    case STATE_HOME_STAY: set(60, 170, 80); break;
    case STATE_RESTING: set(150, 120, 200); break;
    case STATE_SCAVENGING: set(240, 220, 40); break;
    default: set(40, 90, 230); break;
    }
}

} // namespace

// =====================================================================================  MapItem (GUI thread)

MapItem::MapItem() {
    setSampleCount(4);
    setAcceptedMouseButtons(Qt::LeftButton | Qt::RightButton | Qt::MiddleButton);
    setFlag(ItemAcceptsInputMethod, false);
    setFocus(true);
    // Redraw continuously while a world is shown (agents move between steps). Cheap when nothing changes.
    auto* t = new QTimer(this);
    connect(t, &QTimer::timeout, this, [this] { if (m_Controller && m_Controller->loaded()) update(); });
    t->start(16);
}

QQuickRhiItemRenderer* MapItem::createRenderer() { return new MapRenderer; }

void MapItem::setController(SimController* c) {
    if (c == m_Controller) return;
    m_Controller = c;
    if (c) connect(c, &SimController::loadedChanged, this, [this] { resetCamera(); });
    emit controllerChanged();
    update();
}

void MapItem::setCamera(double yaw, double pitch, double distance) {
    if (yaw >= 0) m_Camera.yawDeg = (float)std::fmod(yaw, 360.0);
    if (pitch >= 0) m_Camera.pitchDeg = std::clamp((float)pitch, 5.0f, 89.5f);
    if (distance > 0) m_Camera.distance = (float)distance;
    update();
}

void MapItem::resetCamera() {
    m_Camera = OrbitCamera();
    if (m_Controller && m_Controller->meshes()) m_Camera.distance = m_Controller->meshes()->radius * 0.6f;
    update();
}

void MapItem::reportFrame(const QString& backend, const QString& stats) {
    if (backend == m_Backend && stats == m_RenderStats) return;
    m_Backend = backend;
    m_RenderStats = stats;
    // Emitted later on the GUI thread (we're inside synchronize, GUI blocked).
    QMetaObject::invokeMethod(this, [this] { emit statsChanged(); }, Qt::QueuedConnection);
}

void MapItem::mousePressEvent(QMouseEvent* e) {
    forceActiveFocus();
    m_LastMouse = e->position();
    m_DragButtons = e->buttons();
    e->accept();
}

void MapItem::mouseMoveEvent(QMouseEvent* e) {
    const QPointF d = e->position() - m_LastMouse;
    m_LastMouse = e->position();
    const bool rotate = (m_DragButtons & (Qt::RightButton | Qt::MiddleButton)) || (e->modifiers() & Qt::ControlModifier);
    if (rotate) {
        m_Camera.yawDeg = std::fmod(m_Camera.yawDeg - (float)d.x() * 0.3f + 360.0f, 360.0f);
        m_Camera.pitchDeg = std::clamp(m_Camera.pitchDeg + (float)d.y() * 0.25f, 5.0f, 89.5f);
    } else {
        // Pan: drag the ground under the cursor.
        const float mpp = 2.0f * m_Camera.distance * std::tan(m_Camera.fovDeg * 0.5f * kDegToRad) / std::max(1.0, height());
        const float yaw = m_Camera.yawDeg * kDegToRad;
        const float rx = std::cos(yaw), ry = -std::sin(yaw);       // Screen right on the ground
        const float fx = std::sin(yaw), fy = std::cos(yaw);        // Screen up (forward) on the ground
        const float fwdScale = 1.0f / std::max(0.3f, std::sin(m_Camera.pitchDeg * kDegToRad));
        m_Camera.targetX += (-(float)d.x() * rx + (float)d.y() * fx * fwdScale) * mpp;
        m_Camera.targetY += (-(float)d.x() * ry + (float)d.y() * fy * fwdScale) * mpp;
        if (m_Controller && m_Controller->meshes()) {
            const float r = m_Controller->meshes()->radius;
            m_Camera.targetX = std::clamp(m_Camera.targetX, -r, r);
            m_Camera.targetY = std::clamp(m_Camera.targetY, -r, r);
        }
    }
    update();
    e->accept();
}

void MapItem::mouseReleaseEvent(QMouseEvent* e) { m_DragButtons = e->buttons(); e->accept(); }

void MapItem::wheelEvent(QWheelEvent* e) {
    const float maxDist = m_Controller && m_Controller->meshes() ? m_Controller->meshes()->radius * 4.0f : 100000.0f;
    m_Camera.distance = std::clamp(m_Camera.distance * std::pow(0.9985f, (float)e->angleDelta().y()), 15.0f, maxDist);
    update();
    e->accept();
}

void MapItem::keyPressEvent(QKeyEvent* e) {
    if (!m_Controller) return;
    switch (e->key()) {
    case Qt::Key_Space: m_Controller->toggleRun(); break;
    case Qt::Key_Period: m_Controller->stepOnce(); break;
    case Qt::Key_Home: resetCamera(); break;
    case Qt::Key_T: setCamera(-1, m_Camera.pitchDeg > 80 ? 50 : 89.5, -1); break;   // Toggle top-down
    default: QQuickRhiItem::keyPressEvent(e); return;
    }
    e->accept();
}

// =====================================================================================  MapRenderer (render thread)

void MapRenderer::initialize(QRhiCommandBuffer* cb) {
    (void)cb;
    if (m_Rhi != rhi()) {
        m_TerrainPipe.reset(); m_MeshPipe.reset(); m_RoadPipe.reset(); m_AgentPipe.reset();
        m_UploadedWorld.reset();
        m_Terrain = {}; m_Buildings = {}; m_Roads = {};
        m_LandTex.reset(); m_InstanceBuf.reset(); m_InstanceCapacity = 0;
        m_Rhi = rhi();
    }
    if (!m_TerrainPipe || m_RpDesc != renderTarget()->renderPassDescriptor() || m_SampleCount != renderTarget()->sampleCount())
        CreatePipelines();
}

void MapRenderer::CreatePipelines() {
    m_RpDesc = renderTarget()->renderPassDescriptor();
    m_SampleCount = renderTarget()->sampleCount();

    if (!m_Ubuf) {
        m_Ubuf.reset(m_Rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, sizeof(Globals)));
        m_Ubuf->create();
        static const float corners[] = { -1, -1, 1, -1, -1, 1, 1, 1 };
        m_CornerBuf.reset(m_Rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::VertexBuffer, sizeof(corners)));
        m_CornerBuf->create();
        QRhiResourceUpdateBatch* rub = m_Rhi->nextResourceUpdateBatch();
        rub->uploadStaticBuffer(m_CornerBuf.get(), corners);
        // Placeholder land-cover texture until the world arrives.
        m_LandTex.reset(m_Rhi->newTexture(QRhiTexture::RGBA8, QSize(1, 1)));
        m_LandTex->create();
        const quint8 px[4] = { 200, 210, 180, 255 };
        rub->uploadTexture(m_LandTex.get(), QRhiTextureUploadDescription({ 0, 0, QRhiTextureSubresourceUploadDescription(px, 4) }));
        m_PendingInit = rub;   // Submitted with the next frame's pass
        m_Sampler.reset(m_Rhi->newSampler(QRhiSampler::Linear, QRhiSampler::Linear, QRhiSampler::Linear,
                                          QRhiSampler::ClampToEdge, QRhiSampler::ClampToEdge));
        m_Sampler->create();
    }
    const auto uboStages = QRhiShaderResourceBinding::VertexStage | QRhiShaderResourceBinding::FragmentStage;
    m_MeshSrb.reset(m_Rhi->newShaderResourceBindings());
    m_MeshSrb->setBindings({ QRhiShaderResourceBinding::uniformBuffer(0, uboStages, m_Ubuf.get()) });
    m_MeshSrb->create();
    m_TerrainSrb.reset(m_Rhi->newShaderResourceBindings());
    m_TerrainSrb->setBindings({
        QRhiShaderResourceBinding::uniformBuffer(0, uboStages, m_Ubuf.get()),
        QRhiShaderResourceBinding::sampledTexture(1, QRhiShaderResourceBinding::FragmentStage, m_LandTex.get(), m_Sampler.get()),
    });
    m_TerrainSrb->create();

    QRhiVertexInputLayout meshLayout;
    meshLayout.setBindings({ { sizeof(render::Vertex) } });
    meshLayout.setAttributes({
        { 0, 0, QRhiVertexInputAttribute::Float3, 0 },
        { 0, 1, QRhiVertexInputAttribute::Float3, 12 },
        { 0, 2, QRhiVertexInputAttribute::UNormByte4, 24 },
    });
    auto makeMeshPipe = [&](const char* vs, const char* fs, QRhiShaderResourceBindings* srb, bool depthBias) {
        std::unique_ptr<QRhiGraphicsPipeline> p(m_Rhi->newGraphicsPipeline());
        p->setShaderStages({ { QRhiShaderStage::Vertex, LoadShader(vs) }, { QRhiShaderStage::Fragment, LoadShader(fs) } });
        p->setVertexInputLayout(meshLayout);
        p->setShaderResourceBindings(srb);
        p->setRenderPassDescriptor(m_RpDesc);
        p->setSampleCount(m_SampleCount);
        p->setDepthTest(true);
        p->setDepthWrite(true);
        p->setCullMode(QRhiGraphicsPipeline::None);
        if (depthBias) { p->setDepthBias(-4); p->setSlopeScaledDepthBias(-2.0f); }   // Roads win over terrain
        p->create();
        return p;
    };
    m_TerrainPipe = makeMeshPipe(":/shaders/terrain.vert.qsb", ":/shaders/terrain.frag.qsb", m_TerrainSrb.get(), false);
    m_MeshPipe = makeMeshPipe(":/shaders/mesh.vert.qsb", ":/shaders/mesh.frag.qsb", m_MeshSrb.get(), false);
    m_RoadPipe = makeMeshPipe(":/shaders/mesh.vert.qsb", ":/shaders/mesh.frag.qsb", m_MeshSrb.get(), true);

    m_AgentPipe.reset(m_Rhi->newGraphicsPipeline());
    m_AgentPipe->setShaderStages({ { QRhiShaderStage::Vertex, LoadShader(":/shaders/agent.vert.qsb") },
                                   { QRhiShaderStage::Fragment, LoadShader(":/shaders/agent.frag.qsb") } });
    QRhiVertexInputLayout agentLayout;
    agentLayout.setBindings({ { 2 * sizeof(float) }, { sizeof(AgentInstance), QRhiVertexInputBinding::PerInstance } });
    agentLayout.setAttributes({
        { 0, 0, QRhiVertexInputAttribute::Float2, 0 },
        { 1, 1, QRhiVertexInputAttribute::Float4, 0 },
        { 1, 2, QRhiVertexInputAttribute::Float4, 16 },
        { 1, 3, QRhiVertexInputAttribute::UNormByte4, 32 },
    });
    m_AgentPipe->setVertexInputLayout(agentLayout);
    m_AgentPipe->setTopology(QRhiGraphicsPipeline::TriangleStrip);
    m_AgentPipe->setShaderResourceBindings(m_MeshSrb.get());
    m_AgentPipe->setRenderPassDescriptor(m_RpDesc);
    m_AgentPipe->setSampleCount(m_SampleCount);
    m_AgentPipe->setDepthTest(true);
    m_AgentPipe->setDepthWrite(true);
    m_AgentPipe->create();
}

void MapRenderer::synchronize(QQuickRhiItem* rhiItem) {
    auto* item = static_cast<MapItem*>(rhiItem);
    m_Camera = item->camera();
    m_Controller = item->controller();
    if (m_Controller) m_World = m_Controller->meshes();

    // Snapshot bookkeeping (same scheme as the MFC view's GetDisplaySnapshot).
    if (SimulationEngine* eng = m_Controller ? m_Controller->engine() : nullptr) {
        auto latest = eng->GetSnapshot();
        const auto now = std::chrono::steady_clock::now();
        if (latest && latest != m_Cur) {
            const bool advanced = m_Cur && latest->StepNumber > m_Cur->StepNumber;
            const double measured = m_Cur ? std::chrono::duration<double>(now - m_CurArrival).count() : 0.0;
            m_Prev = advanced ? m_Cur : nullptr;
            m_Cur = latest;
            m_CurArrival = now;
            m_SnapInterval = latest->PacingSeconds > 0.0 ? latest->PacingSeconds : std::min(0.25, measured);
            m_InstancesDirty = true;
        }
    }

    // FPS / stats back to the item.
    if (!m_FpsTimer.isValid()) m_FpsTimer.start();
    if (m_FpsTimer.elapsed() >= 1000) {
        m_Fps = m_Frames * 1000.0 / m_FpsTimer.restart();
        m_Frames = 0;
    }
    const QString stats = m_World ? QString("%1 fps  |  %2k of %3k tris drawn  |  %4 agents").arg(m_Fps, 0, 'f', 0)
                                        .arg(m_DrawnTriangles / 1000).arg(m_World->TriangleCount() / 1000).arg(m_InstanceCount)
                                  : QString("%1 fps").arg(m_Fps, 0, 'f', 0);
    item->reportFrame(m_Rhi ? QString::fromLatin1(m_Rhi->backendName()) : QString(), stats);
}

void MapRenderer::UploadMesh(QRhiResourceUpdateBatch* rub, GpuMesh& gm, const render::Mesh& m) {
    gm = {};
    if (m.empty()) return;
    gm.vbuf.reset(m_Rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::VertexBuffer, quint32(m.vertices.size() * sizeof(render::Vertex))));
    gm.vbuf->create();
    gm.ibuf.reset(m_Rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::IndexBuffer, quint32(m.indices.size() * sizeof(quint32))));
    gm.ibuf->create();
    rub->uploadStaticBuffer(gm.vbuf.get(), m.vertices.data());
    rub->uploadStaticBuffer(gm.ibuf.get(), m.indices.data());
    gm.indexCount = quint32(m.indices.size());
    gm.chunks = m.chunks;
}

void MapRenderer::UploadWorld(QRhiResourceUpdateBatch* rub) {
    const render::WorldMeshes& w = *m_World;
    UploadMesh(rub, m_Terrain, w.terrain);
    UploadMesh(rub, m_Buildings, w.buildings);
    UploadMesh(rub, m_Roads, w.roads);
    if (w.landTexSize > 0) {
        m_LandTex.reset(m_Rhi->newTexture(QRhiTexture::RGBA8, QSize(w.landTexSize, w.landTexSize), 1,
                                          QRhiTexture::MipMapped | QRhiTexture::UsedWithGenerateMips));
        m_LandTex->create();
        // Row 0 of the texture is the south edge; uv.y = 0 there too, so no flip is needed.
        QRhiTextureSubresourceUploadDescription sub(w.landTex.data(), quint32(w.landTex.size()));
        rub->uploadTexture(m_LandTex.get(), QRhiTextureUploadDescription({ 0, 0, sub }));
        rub->generateMips(m_LandTex.get());
        m_TerrainSrb->setBindings({
            QRhiShaderResourceBinding::uniformBuffer(0, QRhiShaderResourceBinding::VertexStage | QRhiShaderResourceBinding::FragmentStage, m_Ubuf.get()),
            QRhiShaderResourceBinding::sampledTexture(1, QRhiShaderResourceBinding::FragmentStage, m_LandTex.get(), m_Sampler.get()),
        });
        m_TerrainSrb->create();
    }
    m_UploadedWorld = m_World;
}

void MapRenderer::BuildInstances() {
    m_Instances.clear();
    if (!m_Cur || !m_World) return;
    const render::HeightField& hf = m_World->height;
    const RenderSnapshot& cur = *m_Cur;

    // Previous positions are found through an ID index (humans and zombies have separate ID spaces).
    auto addAll = [&](const auto& items, const auto* prevItems, float size, float minPx, auto colorFn) {
        if (prevItems) {
            int maxId = -1;
            for (const auto& e : *prevItems) maxId = std::max(maxId, e.ID);
            m_PrevIndex.assign(size_t(maxId + 1), -1);
            for (int i = 0; i < (int)prevItems->size(); ++i) m_PrevIndex[(*prevItems)[i].ID] = i;
        }
        for (const auto& e : items) {
            float px = e.X, py = e.Y;
            if (prevItems && e.ID >= 0 && e.ID < (int)m_PrevIndex.size() && m_PrevIndex[e.ID] >= 0) {
                const auto& p = (*prevItems)[m_PrevIndex[e.ID]];
                px = p.X; py = p.Y;
            }
            AgentInstance a;
            a.prevCur[0] = px; a.prevCur[1] = py; a.prevCur[2] = e.X; a.prevCur[3] = e.Y;
            a.heightSize[0] = hf.At(px, py); a.heightSize[1] = hf.At(e.X, e.Y);
            a.heightSize[2] = size; a.heightSize[3] = minPx;
            colorFn(e, a.color);
            m_Instances.push_back(a);
        }
    };
    m_Instances.reserve(cur.Humans.size() + cur.Zombies.size());
    addAll(cur.Humans, m_Prev ? &m_Prev->Humans : nullptr, 3.0f, 2.5f,
           [](const RenderHuman& h, quint8* c) { HumanColor(h.State, c); });
    // Zombies last so they draw over humans at the same depth, and a little bigger.
    addAll(cur.Zombies, m_Prev ? &m_Prev->Zombies : nullptr, 4.0f, 4.0f, [](const RenderZombie& z, quint8* c) {
        const float k = 1.0f - 0.5f * std::clamp(z.Decay, 0.0f, 1.0f);
        c[0] = quint8(230 * k); c[1] = quint8(20 * k); c[2] = quint8(30 * k); c[3] = 255;
    });
}

void MapRenderer::render(QRhiCommandBuffer* cb) {
    QRhiResourceUpdateBatch* rub = m_PendingInit ? m_PendingInit : m_Rhi->nextResourceUpdateBatch();
    m_PendingInit = nullptr;
    if (m_World && m_World != m_UploadedWorld) UploadWorld(rub);

    if (m_InstancesDirty) {
        BuildInstances();
        m_InstancesDirty = false;
        m_InstanceCount = quint32(m_Instances.size());
        if (m_InstanceCount > m_InstanceCapacity || !m_InstanceBuf) {
            m_InstanceCapacity = std::max<quint32>(1024, m_InstanceCount + m_InstanceCount / 4);
            m_InstanceBuf.reset(m_Rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::VertexBuffer, m_InstanceCapacity * sizeof(AgentInstance)));
            m_InstanceBuf->create();
        }
        if (m_InstanceCount)
            rub->updateDynamicBuffer(m_InstanceBuf.get(), 0, m_InstanceCount * sizeof(AgentInstance), m_Instances.data());
    }

    // Camera.
    const QSize size = renderTarget()->pixelSize();
    const float radius = m_World ? m_World->radius : 5000.0f;
    const float targetZ = m_World ? m_World->height.At(m_Camera.targetX, m_Camera.targetY) : 0.0f;
    const float yaw = m_Camera.yawDeg * kDegToRad, pitch = m_Camera.pitchDeg * kDegToRad;
    const QVector3D target(m_Camera.targetX, m_Camera.targetY, targetZ);
    const QVector3D eye = target + m_Camera.distance * QVector3D(-std::cos(pitch) * std::sin(yaw), -std::cos(pitch) * std::cos(yaw), std::sin(pitch));
    QMatrix4x4 proj = m_Rhi->clipSpaceCorrMatrix();
    const float nearZ = std::max(0.5f, m_Camera.distance * 0.02f), farZ = m_Camera.distance * 4.0f + radius * 3.0f;
    proj.perspective(m_Camera.fovDeg, size.width() / float(std::max(1, size.height())), nearZ, farZ);
    QMatrix4x4 view;
    view.lookAt(eye, target, QVector3D(0, 0, 1));
    const QMatrix4x4 vp = proj * view;

    Globals g{};
    std::memcpy(g.viewProj, vp.constData(), sizeof g.viewProj);
    const QVector3D sun = QVector3D(-0.45f, 0.35f, 0.82f).normalized();
    g.sunDir[0] = sun.x(); g.sunDir[1] = sun.y(); g.sunDir[2] = sun.z();
    g.camPos[0] = eye.x(); g.camPos[1] = eye.y(); g.camPos[2] = eye.z();
    double alpha = 1.0;
    if (m_Prev && m_SnapInterval > 1e-4)
        alpha = std::clamp(std::chrono::duration<double>(std::chrono::steady_clock::now() - m_CurArrival).count() / m_SnapInterval, 0.0, 1.0);
    g.params[0] = float(alpha); g.params[1] = float(size.width()); g.params[2] = float(size.height());
    g.params[3] = proj.constData()[5];   // proj[1][1]: focal length in NDC units
    g.world[0] = radius; g.world[1] = std::max(4000.0f, m_Camera.distance * 3.0f); g.world[2] = 0.42f;
    std::memcpy(g.skyColor, kSky, sizeof kSky);
    rub->updateDynamicBuffer(m_Ubuf.get(), 0, sizeof g, &g);

    cb->beginPass(renderTarget(), QColor::fromRgbF(kSky[0], kSky[1], kSky[2]), { 1.0f, 0 }, rub);
    cb->setViewport({ 0, 0, float(size.width()), float(size.height()) });
    // Draw the chunks that are in view and close enough to cover at least ~1.5 px (featureSize metres
    // across). Neighbouring visible chunks are merged into one draw call.
    const Frustum frustum(vp);
    const float focalPx = proj.constData()[5] * 0.5f * size.height();
    m_DrawnTriangles = 0;
    auto drawMesh = [&](QRhiGraphicsPipeline* pipe, const GpuMesh& m, float featureSize) {
        if (!m.indexCount) return;
        const float maxDist = featureSize > 0 ? featureSize * focalPx / 1.5f : 1e30f;
        bool bound = false;
        quint32 runStart = 0, runCount = 0;
        auto flush = [&] {
            if (!runCount) return;
            if (!bound) {
                cb->setGraphicsPipeline(pipe);
                cb->setShaderResources();
                const QRhiCommandBuffer::VertexInput vin(m.vbuf.get(), 0);
                cb->setVertexInput(0, 1, &vin, m.ibuf.get(), 0, QRhiCommandBuffer::IndexUInt32);
                bound = true;
            }
            cb->drawIndexed(runCount, 1, runStart);
            m_DrawnTriangles += runCount / 3;
            runCount = 0;
        };
        for (const render::Chunk& c : m.chunks) {
            const bool visible = frustum.Intersects(c) && DistanceToBox(eye, c) <= maxDist;
            if (visible && runCount && runStart + runCount == c.firstIndex) { runCount += c.indexCount; continue; }
            flush();
            if (visible) { runStart = c.firstIndex; runCount = c.indexCount; }
        }
        flush();
    };
    drawMesh(m_TerrainPipe.get(), m_Terrain, 0.0f);
    drawMesh(m_RoadPipe.get(), m_Roads, 7.0f);         // Typical road width
    drawMesh(m_MeshPipe.get(), m_Buildings, 10.0f);    // Typical house width
    if (m_InstanceCount) {
        cb->setGraphicsPipeline(m_AgentPipe.get());
        cb->setShaderResources();
        const QRhiCommandBuffer::VertexInput vins[] = { { m_CornerBuf.get(), 0 }, { m_InstanceBuf.get(), 0 } };
        cb->setVertexInput(0, 2, vins);
        cb->draw(4, m_InstanceCount);
    }
    cb->endPass();
    ++m_Frames;
}
