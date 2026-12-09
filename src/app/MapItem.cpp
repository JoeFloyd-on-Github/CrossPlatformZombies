#include "MapItem.h"

#include <QFile>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QQuickWindow>
#include <QTimer>
#include <QWheelEvent>
#include <algorithm>
#include <cmath>
#include <cstring>

namespace {

constexpr float kDegToRad = 3.14159265f / 180.0f;
constexpr int kStatusTexWidth = 1024;

QShader LoadShader(const QString& name) {
    QFile f(name);
    if (!f.open(QIODevice::ReadOnly)) qFatal("Missing shader %s", qPrintable(name));
    return QShader::fromSerialized(f.readAll());
}

const QVector3D kSunDir(-0.45f, 0.35f, 0.82f);   // Towards the sun (normalised where used)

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

// View frustum (Gribb/Hartmann); planes point inwards. The near plane is left out: clip-space depth
// conventions differ between backends, and the far plane is generous anyway.
struct Frustum {
    QVector4D planes[5];
    explicit Frustum(const QMatrix4x4& m) {
        const QVector4D r0 = m.row(0), r1 = m.row(1), r2 = m.row(2), r3 = m.row(3);
        planes[0] = r3 + r0; planes[1] = r3 - r0; planes[2] = r3 + r1; planes[3] = r3 - r1; planes[4] = r3 - r2;
    }
    bool Intersects(const render::Chunk& c) const {
        for (const QVector4D& p : planes) {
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

void HumanColor(unsigned char state, quint8* c) {
    auto set = [c](int r, int g, int b) { c[0] = (quint8)r; c[1] = (quint8)g; c[2] = (quint8)b; c[3] = 255; };
    switch (state) {
    case STATE_FLEEING: set(0, 200, 255); break;
    case STATE_COMBAT: set(255, 150, 0); break;
    case STATE_HOME_STAY: set(60, 170, 80); break;
    case STATE_RESTING: set(150, 120, 200); break;
    case STATE_SCAVENGING: set(240, 220, 40); break;
    case STATE_HIDING: set(95, 115, 60); break;   // Olive: keeping out of sight
    default: set(40, 90, 230); break;
    }
}

} // namespace

// =====================================================================================  MapItem (GUI thread)

MapItem::MapItem() {
    setSampleCount(4);
    setAcceptedMouseButtons(Qt::LeftButton | Qt::RightButton | Qt::MiddleButton);
    setFocus(true);
    // Redraw continuously while a world is shown (agents move between steps), and keep the engine's
    // combat-focus rectangle in step with the camera.
    auto* t = new QTimer(this);
    connect(t, &QTimer::timeout, this, [this] {
        if (!m_Controller || !m_Controller->loaded()) return;
        if (m_Following && ++m_FollowFrame % 6 == 0) FollowTick(false);   // ~10 times a second
        update();
    });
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

float MapItem::TerrainZ(float x, float y) const {
    auto meshes = m_Controller ? m_Controller->meshes() : nullptr;
    return meshes ? meshes->height.At(x, y) : 0.0f;
}

ViewSetup MapItem::guiView() const {
    auto meshes = m_Controller ? m_Controller->meshes() : nullptr;
    const QSize sz(std::max(1, int(width())), std::max(1, int(height())));
    return ComputeView(m_Camera, sz, TerrainZ(m_Camera.targetX, m_Camera.targetY), meshes ? meshes->radius : 5000.0f, QMatrix4x4());
}

double MapItem::viewWidthMeters() const {
    if (m_Camera.street) return 150.0 + m_Camera.eyeHeight * 4.0;   // Roughly the street around the viewer
    return 2.0 * m_Camera.distance * std::tan(m_Camera.fovDeg * 0.5 * kDegToRad) * std::max(1.0, width() / std::max(1.0, height()));
}

bool MapItem::GroundAt(const QPointF& px, float& x, float& y) const {
    const ViewSetup v = guiView();
    QVector3D o, d;
    v.Ray(px, o, d);
    // March along the ray until it passes below the terrain, then refine by bisection.
    const float maxT = m_Camera.street ? 5000.0f : m_Camera.distance * 8.0f;
    float step = m_Camera.street ? 0.5f : std::max(2.0f, m_Camera.distance / 200.0f), t0 = 0;
    for (float t = step; t < maxT; t0 = t, t += step) {
        const QVector3D p = o + d * t;
        if (p.z() <= TerrainZ(p.x(), p.y())) {
            for (int i = 0; i < 20; ++i) {
                const float tm = 0.5f * (t0 + t);
                const QVector3D q = o + d * tm;
                (q.z() <= TerrainZ(q.x(), q.y()) ? t : t0) = tm;
            }
            const QVector3D hit = o + d * t;
            x = hit.x(); y = hit.y();
            return true;
        }
        step *= 1.02f;
    }
    return false;
}

void MapItem::CameraMoved() {
    emit cameraChanged();
    // Combat slow-motion watches the area in view. Use the ground rectangle around the target that the
    // view covers (the engine ignores views wider than COMBAT_FOCUS_MAX_VIEW_METERS).
    if (SimulationEngine* eng = m_Controller ? m_Controller->engine() : nullptr) {
        const float halfW = float(viewWidthMeters() * 0.5);
        const float halfH = halfW * float(height() / std::max(1.0, width())) / std::max(0.3f, std::sin(m_Camera.pitchDeg * kDegToRad));
        const float r = std::max(halfW, halfH);
        eng->SetFocusRect(m_Camera.targetX - r, m_Camera.targetY - r, m_Camera.targetX + r, m_Camera.targetY + r);
    }
    update();
}

double MapItem::viewHeight() const {
    return m_Camera.street ? m_Camera.eyeHeight : m_Camera.distance * std::sin(m_Camera.pitchDeg * kDegToRad);
}

void MapItem::ClampTarget() {
    if (m_Controller && m_Controller->meshes()) {
        const float r = m_Controller->meshes()->radius;
        m_Camera.targetX = std::clamp(m_Camera.targetX, -r, r);
        m_Camera.targetY = std::clamp(m_Camera.targetY, -r, r);
    }
}

void MapItem::setStreetView(bool on) {
    if (on == m_Camera.street) return;
    if (on) {
        m_SavedOrbit = m_Camera;
        m_Camera.street = true;
        m_Camera.eyeHeight = 1.7f;
        m_Camera.lookPitchDeg = -3.0f;
    } else {
        const float x = m_Camera.targetX, y = m_Camera.targetY, yaw = m_Camera.yawDeg;
        m_Camera = m_SavedOrbit;
        m_Camera.street = false;
        m_Camera.targetX = x; m_Camera.targetY = y; m_Camera.yawDeg = yaw;
        if (m_Camera.distance > 2000.0f) m_Camera.distance = 600.0f;   // Come back near where we were walking
    }
    CameraMoved();
}

void MapItem::rotateBy(double degrees) {
    m_Camera.yawDeg = (float)std::fmod(m_Camera.yawDeg + degrees + 360.0, 360.0);
    CameraMoved();
}

void MapItem::tiltBy(double degrees) {
    if (m_Camera.street) m_Camera.lookPitchDeg = std::clamp(m_Camera.lookPitchDeg + (float)degrees, -85.0f, 85.0f);
    else m_Camera.pitchDeg = std::clamp(m_Camera.pitchDeg + (float)degrees, 2.0f, 89.5f);
    CameraMoved();
}

void MapItem::zoomBy(double factor) {
    if (m_Camera.street) m_Camera.eyeHeight = std::clamp(m_Camera.eyeHeight * (float)factor, 1.7f, 400.0f);
    else {
        const float maxDist = m_Controller && m_Controller->meshes() ? m_Controller->meshes()->radius * 4.0f : 100000.0f;
        m_Camera.distance = std::clamp(m_Camera.distance * (float)factor, 15.0f, maxDist);
    }
    CameraMoved();
}

void MapItem::MoveStreet(float forward, float right) {
    const float yaw = m_Camera.yawDeg * kDegToRad;
    m_Camera.targetX += forward * std::sin(yaw) + right * std::cos(yaw);
    m_Camera.targetY += forward * std::cos(yaw) - right * std::sin(yaw);
    ClampTarget();
    CameraMoved();
}

bool MapItem::FollowedPosition(float& x, float& y) {
    if (!m_Controller || !m_Controller->engine()) return false;
    auto snap = m_Controller->engine()->GetSnapshot();
    if (!snap) return false;
    auto find = [&](const auto& list, int id) {
        // The previous index is usually still right (lists only shrink before it as others die).
        if (m_FollowHint >= 0 && m_FollowHint < (int)list.size() && list[m_FollowHint].ID == id) { x = list[m_FollowHint].X; y = list[m_FollowHint].Y; return true; }
        for (int i = 0; i < (int)list.size(); ++i)
            if (list[i].ID == id) { m_FollowHint = i; x = list[i].X; y = list[i].Y; return true; }
        return false;
    };
    const int hid = m_Controller->selectedHumanId(), zid = m_Controller->selectedZombieId();
    if (hid >= 0) return find(snap->Humans, hid);
    if (zid >= 0) return find(snap->Zombies, zid);
    return false;
}

void MapItem::setFollowing(bool on) {
    if (on == m_Following) return;
    m_Following = on;
    m_FollowHint = -1;
    emit followingChanged();
    if (on) FollowTick(true);
}

void MapItem::FollowTick(bool force) {
    float x, y;
    if (!FollowedPosition(x, y)) { setFollowing(false); return; }   // Nothing selected, or they died / turned
    const ViewSetup v = guiView();
    QPointF s;
    const QRectF inner(width() * 0.1, height() * 0.1, width() * 0.8, height() * 0.8);
    const bool inView = v.Project(QVector3D(x, y, TerrainZ(x, y) + 1.0f), s) && inner.contains(s);
    if (!force && inView) return;
    if (m_Camera.street) {
        // Turn to face them; walk up to ~25 m behind them if they are far off.
        const float dx = x - m_Camera.targetX, dy = y - m_Camera.targetY, d = std::hypot(dx, dy);
        if (d > 1e-3f) m_Camera.yawDeg = std::fmod(std::atan2(dx, dy) / kDegToRad + 360.0f, 360.0f);
        if (d > 150.0f || force) {
            const float keep = std::min(d, 25.0f);
            m_Camera.targetX = x - dx / std::max(d, 1e-3f) * keep;
            m_Camera.targetY = y - dy / std::max(d, 1e-3f) * keep;
        }
    } else {
        m_Camera.targetX = x; m_Camera.targetY = y;
    }
    ClampTarget();
    CameraMoved();
}

void MapItem::setCamera(double yaw, double pitch, double distance) {
    if (yaw >= 0) m_Camera.yawDeg = (float)std::fmod(yaw, 360.0);
    if (pitch >= 0) m_Camera.pitchDeg = std::clamp((float)pitch, 2.0f, 89.5f);
    if (distance > 0) m_Camera.distance = (float)distance;
    CameraMoved();
}

void MapItem::resetCamera() {
    m_Camera = OrbitCamera();
    if (m_Controller && m_Controller->meshes()) m_Camera.distance = m_Controller->meshes()->radius * 0.6f;
    CameraMoved();
}

void MapItem::flyTo(double x, double y, double distance) {
    m_Camera.targetX = (float)x;
    m_Camera.targetY = (float)y;
    if (distance > 0) m_Camera.distance = (float)distance;
    CameraMoved();
}

void MapItem::reportFrame(const QString& backend, const QString& stats) {
    if (backend == m_Backend && stats == m_RenderStats) return;
    m_Backend = backend;
    m_RenderStats = stats;
    QMetaObject::invokeMethod(this, [this] { emit statsChanged(); }, Qt::QueuedConnection);
}

void MapItem::mousePressEvent(QMouseEvent* e) {
    forceActiveFocus();
    m_PressPos = m_LastMouse = e->position();
    m_DragButtons = e->buttons();
    m_Dragged = false;
    e->accept();
}

void MapItem::mouseMoveEvent(QMouseEvent* e) {
    const QPointF d = e->position() - m_LastMouse;
    m_LastMouse = e->position();
    if ((e->position() - m_PressPos).manhattanLength() > 4) m_Dragged = true;
    if (!m_Dragged) { e->accept(); return; }
    const bool rotate = (m_DragButtons & (Qt::RightButton | Qt::MiddleButton)) || (e->modifiers() & Qt::ControlModifier);
    if (m_Camera.street) {
        // Street view: any drag looks around (the view follows the hand, like turning your head).
        m_Camera.yawDeg = std::fmod(m_Camera.yawDeg - (float)d.x() * 0.2f + 360.0f, 360.0f);
        m_Camera.lookPitchDeg = std::clamp(m_Camera.lookPitchDeg + (float)d.y() * 0.2f, -85.0f, 85.0f);
    } else if (rotate) {
        m_Camera.yawDeg = std::fmod(m_Camera.yawDeg - (float)d.x() * 0.3f + 360.0f, 360.0f);
        m_Camera.pitchDeg = std::clamp(m_Camera.pitchDeg + (float)d.y() * 0.25f, 2.0f, 89.5f);
    } else {
        // Pan: drag the ground under the cursor.
        const float mpp = 2.0f * m_Camera.distance * std::tan(m_Camera.fovDeg * 0.5f * kDegToRad) / std::max(1.0, height());
        const float yaw = m_Camera.yawDeg * kDegToRad;
        const float rx = std::cos(yaw), ry = -std::sin(yaw);
        const float fx = std::sin(yaw), fy = std::cos(yaw);
        const float fwdScale = 1.0f / std::max(0.3f, std::sin(m_Camera.pitchDeg * kDegToRad));
        m_Camera.targetX += (-(float)d.x() * rx + (float)d.y() * fx * fwdScale) * mpp;
        m_Camera.targetY += (-(float)d.x() * ry + (float)d.y() * fy * fwdScale) * mpp;
        ClampTarget();
    }
    CameraMoved();
    e->accept();
}

void MapItem::mouseReleaseEvent(QMouseEvent* e) {
    if (!m_Dragged && m_Controller && m_Controller->loaded()) {
        float x, y;
        if (GroundAt(e->position(), x, y)) {
            if (e->button() == Qt::LeftButton) {
                const float mpp = 2.0f * m_Camera.distance * std::tan(m_Camera.fovDeg * 0.5f * kDegToRad) / std::max(1.0, height());
                emit clicked(x, y, std::max(3.0f, mpp * 10.0f));
            } else if (e->button() == Qt::RightButton) {
                emit contextMenuRequested(x, y, e->position().x(), e->position().y());
            }
        }
    }
    m_DragButtons = e->buttons();
    e->accept();
}

void MapItem::wheelEvent(QWheelEvent* e) {
    zoomBy(std::pow(0.9985, (double)e->angleDelta().y()));   // Overhead: zoom; street: raise / lower the eye
    e->accept();
}

void MapItem::keyPressEvent(QKeyEvent* e) {
    if (!m_Controller) return;
    switch (e->key()) {
    case Qt::Key_Space: m_Controller->toggleRun(); break;
    case Qt::Key_Period: m_Controller->stepOnce(); break;
    case Qt::Key_R: m_Controller->run(); break;
    case Qt::Key_P: m_Controller->pause(); break;
    case Qt::Key_BracketLeft: m_Controller->stepSizeDown(); break;
    case Qt::Key_BracketRight: m_Controller->stepSizeUp(); break;
    case Qt::Key_Home: resetCamera(); break;
    case Qt::Key_T: if (!m_Camera.street) setCamera(-1, m_Camera.pitchDeg > 80 ? 50 : 89.5, -1); break;
    case Qt::Key_V: toggleStreetView(); break;
    case Qt::Key_F: setFollowing(!m_Following); break;
    case Qt::Key_N: faceNorth(); break;
    case Qt::Key_Q: rotateBy(-15); break;
    case Qt::Key_E: rotateBy(15); break;
    case Qt::Key_PageUp: zoomBy(1.0 / 1.25); break;    // Closer / lower
    case Qt::Key_PageDown: zoomBy(1.25); break;        // Further / higher
    case Qt::Key_Plus: case Qt::Key_Equal: zoomBy(1.0 / 1.25); break;
    case Qt::Key_Minus: zoomBy(1.25); break;
    case Qt::Key_Up: case Qt::Key_Down: case Qt::Key_Left: case Qt::Key_Right: {
        const bool shift = e->modifiers() & Qt::ShiftModifier;
        const int k = e->key();
        if (m_Camera.street) {
            // Walk forward / back (2 m a press, 10 m with Shift; held keys repeat) and turn.
            const float stepM = shift ? 10.0f : 2.0f, turn = shift ? 15.0f : 5.0f;
            if (k == Qt::Key_Up) MoveStreet(stepM, 0);
            else if (k == Qt::Key_Down) MoveStreet(-stepM, 0);
            else rotateBy(k == Qt::Key_Left ? -turn : turn);
        } else if (shift) {
            // Shift: rotate (left / right) and tilt (up / down).
            if (k == Qt::Key_Left) rotateBy(-5);
            else if (k == Qt::Key_Right) rotateBy(5);
            else tiltBy(k == Qt::Key_Up ? -3 : 3);
        } else {
            // Pan a tenth of the view, in screen directions.
            const float stepM = float(viewWidthMeters() * 0.1);
            const float yaw = m_Camera.yawDeg * kDegToRad;
            float f = 0, r = 0;
            if (k == Qt::Key_Up) f = stepM; else if (k == Qt::Key_Down) f = -stepM;
            else if (k == Qt::Key_Left) r = -stepM; else r = stepM;
            m_Camera.targetX += f * std::sin(yaw) + r * std::cos(yaw);
            m_Camera.targetY += f * std::cos(yaw) - r * std::sin(yaw);
            ClampTarget();
            CameraMoved();
        }
        break;
    }
    default: QQuickRhiItem::keyPressEvent(e); return;
    }
    e->accept();
}

// =====================================================================================  MapRenderer (render thread)

void MapRenderer::initialize(QRhiCommandBuffer* cb) {
    (void)cb;
    if (m_Rhi != rhi()) {
        m_TerrainPipe.reset(); m_MeshPipe.reset(); m_RoadPipe.reset(); m_AgentPipe.reset(); m_IndoorPipe.reset();
        m_ItemPipe.reset(); m_ItemShadowPipe.reset(); m_ItemModelBuf.reset(); m_ItemInstBuf.reset(); m_ItemInstCapacity = 0;
        m_UploadedWorld.reset(); m_UploadedStatus.reset();
        m_Terrain = {}; m_Buildings = {}; m_Roads = {};
        m_Ubuf.reset(); m_LandTex.reset(); m_StatusTex.reset(); m_InstanceBuf.reset(); m_InstanceCapacity = 0;
        m_Rhi = rhi();
    }
    if (!m_TerrainPipe || m_RpDesc != renderTarget()->renderPassDescriptor() || m_SampleCount != renderTarget()->sampleCount())
        CreatePipelines();
}

void MapRenderer::RebuildBindings() {
    const auto uboStages = QRhiShaderResourceBinding::VertexStage | QRhiShaderResourceBinding::FragmentStage;
    if (!m_TerrainSrb) m_TerrainSrb.reset(m_Rhi->newShaderResourceBindings());
    m_TerrainSrb->setBindings({
        QRhiShaderResourceBinding::uniformBuffer(0, uboStages, m_Ubuf.get()),
        QRhiShaderResourceBinding::sampledTexture(1, QRhiShaderResourceBinding::FragmentStage, m_LandTex.get(), m_Sampler.get()),
    });
    m_TerrainSrb->create();
    if (!m_MeshSrb) m_MeshSrb.reset(m_Rhi->newShaderResourceBindings());
    m_MeshSrb->setBindings({
        QRhiShaderResourceBinding::uniformBuffer(0, uboStages, m_Ubuf.get()),
        QRhiShaderResourceBinding::sampledTexture(2, QRhiShaderResourceBinding::VertexStage, m_StatusTex.get(), m_NearestSampler.get()),
    });
    m_MeshSrb->create();
    if (!m_AgentSrb) m_AgentSrb.reset(m_Rhi->newShaderResourceBindings());
    m_AgentSrb->setBindings({ QRhiShaderResourceBinding::uniformBuffer(0, uboStages, m_Ubuf.get()) });
    m_AgentSrb->create();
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
        // Placeholder textures until the world arrives.
        static const quint8 land[4] = { 200, 210, 180, 255 }, status[4] = { 0, 0, 0, 0 };
        m_LandTex.reset(m_Rhi->newTexture(QRhiTexture::RGBA8, QSize(1, 1)));
        m_LandTex->create();
        rub->uploadTexture(m_LandTex.get(), QRhiTextureUploadDescription({ 0, 0, QRhiTextureSubresourceUploadDescription(land, 4) }));
        m_StatusTex.reset(m_Rhi->newTexture(QRhiTexture::RGBA8, QSize(1, 1)));
        m_StatusTex->create();
        rub->uploadTexture(m_StatusTex.get(), QRhiTextureUploadDescription({ 0, 0, QRhiTextureSubresourceUploadDescription(status, 4) }));
        m_PendingInit = rub;   // Submitted with the next frame's pass
        m_Sampler.reset(m_Rhi->newSampler(QRhiSampler::Linear, QRhiSampler::Linear, QRhiSampler::Linear,
                                          QRhiSampler::ClampToEdge, QRhiSampler::ClampToEdge));
        m_Sampler->create();
        m_NearestSampler.reset(m_Rhi->newSampler(QRhiSampler::Nearest, QRhiSampler::Nearest, QRhiSampler::None,
                                                 QRhiSampler::ClampToEdge, QRhiSampler::ClampToEdge));
        m_NearestSampler->create();
    }
    RebuildBindings();

    QRhiVertexInputLayout meshLayout;
    meshLayout.setBindings({ { sizeof(render::Vertex) } });
    meshLayout.setAttributes({
        { 0, 0, QRhiVertexInputAttribute::Float3, 0 },
        { 0, 1, QRhiVertexInputAttribute::Float3, 12 },
        { 0, 2, QRhiVertexInputAttribute::UNormByte4, 24 },
        { 0, 3, QRhiVertexInputAttribute::Float, 28 },
        { 0, 4, QRhiVertexInputAttribute::Float2, 32 },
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

    // Figures: outdoors with the depth test (hidden behind buildings and hills); indoors without it, so people
    // inside show through the roof (the shader draws them pale and see-through).
    auto makeAgentPipe = [&](bool depthTest) {
        std::unique_ptr<QRhiGraphicsPipeline> p(m_Rhi->newGraphicsPipeline());
        p->setShaderStages({ { QRhiShaderStage::Vertex, LoadShader(":/shaders/agent.vert.qsb") },
                             { QRhiShaderStage::Fragment, LoadShader(":/shaders/agent.frag.qsb") } });
        QRhiVertexInputLayout agentLayout;
        agentLayout.setBindings({ { 2 * sizeof(float) }, { sizeof(AgentInstance), QRhiVertexInputBinding::PerInstance } });
        agentLayout.setAttributes({
            { 0, 0, QRhiVertexInputAttribute::Float2, 0 },
            { 1, 1, QRhiVertexInputAttribute::Float4, 0 },
            { 1, 2, QRhiVertexInputAttribute::Float4, 16 },
            { 1, 3, QRhiVertexInputAttribute::Float4, 32 },
            { 1, 4, QRhiVertexInputAttribute::UNormByte4, 48 },
            { 1, 5, QRhiVertexInputAttribute::UNormByte4, 52 },
        });
        p->setVertexInputLayout(agentLayout);
        p->setTopology(QRhiGraphicsPipeline::TriangleStrip);
        p->setShaderResourceBindings(m_AgentSrb.get());
        p->setRenderPassDescriptor(m_RpDesc);
        p->setSampleCount(m_SampleCount);
        p->setDepthTest(depthTest);
        p->setDepthWrite(false);   // Translucent shadows must not hide figures behind them
        QRhiGraphicsPipeline::TargetBlend blend;   // Antialiased figure edges and soft shadows blend over the map
        blend.enable = true;
        blend.srcColor = QRhiGraphicsPipeline::SrcAlpha; blend.dstColor = QRhiGraphicsPipeline::OneMinusSrcAlpha;
        blend.srcAlpha = QRhiGraphicsPipeline::One; blend.dstAlpha = QRhiGraphicsPipeline::OneMinusSrcAlpha;
        p->setTargetBlends({ blend });
        p->create();
        return p;
    };
    m_AgentPipe = makeAgentPipe(true);
    m_IndoorPipe = makeAgentPipe(false);

    // Things on the ground: lit 3D models, and the soft shadow discs under the piles (blended, drawn first).
    auto makeItemPipe = [&](bool shadow) {
        std::unique_ptr<QRhiGraphicsPipeline> p(m_Rhi->newGraphicsPipeline());
        p->setShaderStages({ { QRhiShaderStage::Vertex, LoadShader(":/shaders/item.vert.qsb") },
                             { QRhiShaderStage::Fragment, LoadShader(":/shaders/item.frag.qsb") } });
        QRhiVertexInputLayout layout;
        layout.setBindings({ { sizeof(render::ItemVertex) }, { sizeof(ItemInstance), QRhiVertexInputBinding::PerInstance } });
        layout.setAttributes({
            { 0, 0, QRhiVertexInputAttribute::Float3, 0 },
            { 0, 1, QRhiVertexInputAttribute::Float3, 12 },
            { 0, 2, QRhiVertexInputAttribute::UNormByte4, 24 },
            { 0, 3, QRhiVertexInputAttribute::Float2, 28 },
            { 1, 4, QRhiVertexInputAttribute::Float4, 0 },
            { 1, 5, QRhiVertexInputAttribute::Float4, 16 },
            { 1, 6, QRhiVertexInputAttribute::UNormByte4, 32 },
        });
        p->setVertexInputLayout(layout);
        p->setShaderResourceBindings(m_AgentSrb.get());
        p->setRenderPassDescriptor(m_RpDesc);
        p->setSampleCount(m_SampleCount);
        p->setDepthTest(true);
        p->setCullMode(QRhiGraphicsPipeline::None);
        if (shadow) {
            p->setDepthWrite(false);
            p->setDepthBias(-8); p->setSlopeScaledDepthBias(-4.0f);   // Over the terrain and road it lies on
            QRhiGraphicsPipeline::TargetBlend blend;
            blend.enable = true;
            blend.srcColor = QRhiGraphicsPipeline::SrcAlpha; blend.dstColor = QRhiGraphicsPipeline::OneMinusSrcAlpha;
            blend.srcAlpha = QRhiGraphicsPipeline::Zero; blend.dstAlpha = QRhiGraphicsPipeline::One;
            p->setTargetBlends({ blend });
        } else {
            p->setDepthWrite(true);
        }
        p->create();
        return p;
    };
    m_ItemPipe = makeItemPipe(false);
    m_ItemShadowPipe = makeItemPipe(true);
}

void MapRenderer::synchronize(QQuickRhiItem* rhiItem) {
    auto* item = static_cast<MapItem*>(rhiItem);
    m_Camera = item->camera();
    m_Controller = item->controller();
    m_World = m_Controller ? m_Controller->meshes() : nullptr;
    if (SimulationEngine* eng = m_Controller ? m_Controller->engine() : nullptr) {
        if (m_Timeline.Update(eng->GetSnapshot())) m_InstancesDirty = true;
    } else if (m_Timeline.Current()) {
        m_Timeline.Reset();
        m_InstancesDirty = true;
    }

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
    }
    m_UploadedStatus.reset();
    RebuildBindings();
    m_UploadedWorld = m_World;
}

// One texel per building (red channel = BUILDING_* code), read by mesh.vert with texelFetch.
void MapRenderer::UploadBuildingStatus(QRhiResourceUpdateBatch* rub) {
    const RenderSnapshot* snap = m_Timeline.Current();
    if (!snap || !snap->BuildingStatus || snap->BuildingStatus == m_UploadedStatus) return;
    const auto& st = *snap->BuildingStatus;
    const int rows = std::max(1, int((st.size() + kStatusTexWidth - 1) / kStatusTexWidth));
    const QSize size(kStatusTexWidth, rows);
    if (!m_StatusTex || m_StatusTex->pixelSize() != size) {
        m_StatusTex.reset(m_Rhi->newTexture(QRhiTexture::RGBA8, size));
        m_StatusTex->create();
        RebuildBindings();
    }
    std::vector<quint8> px(size_t(kStatusTexWidth) * rows * 4, 0);
    for (size_t i = 0; i < st.size(); ++i) px[i * 4] = st[i];
    QRhiTextureSubresourceUploadDescription sub(px.data(), quint32(px.size()));
    rub->uploadTexture(m_StatusTex.get(), QRhiTextureUploadDescription({ 0, 0, sub }));
    m_UploadedStatus = snap->BuildingStatus;
}

// Animation flags and actions (agent.vert / agent.frag).
enum : quint8 { AF_ZOMBIE = 1, AF_INSIDE = 2, AF_HIDING = 4, AF_FEMALE = 8, AF_ELDER = 16, AF_CHILD = 32, AF_FACE = 64, AF_RUN = 128 };
enum : quint8 { ACT_NONE = 0, ACT_MELEE = 1, ACT_GUN = 2, ACT_BOW = 3, ACT_BITE = 4, ACT_STUN = 5 };
enum : quint8 { DRAW_BARE = 0, DRAW_BLADE = 1, DRAW_BLUNT = 2, DRAW_AXE = 3, DRAW_SPEAR = 4 };

static quint8 DrawnWeapon(unsigned char meleeType) {
    switch (meleeType) {
    case MW_KNIFE: case MW_MACHETE: return DRAW_BLADE;
    case MW_HAMMER: case MW_BAT: case MW_CROWBAR: return DRAW_BLUNT;
    case MW_AXE: return DRAW_AXE;
    case MW_SPEAR: return DRAW_SPEAR;
    default: return DRAW_BARE;
    }
}

void MapRenderer::BuildInstances() {
    m_Instances.clear();
    m_OutdoorCount = 0;
    const RenderSnapshot* cur = m_Timeline.Current();
    if (!cur || !m_World) return;
    const render::HeightField& hf = m_World->height;
    std::vector<AgentInstance> indoor;
    m_Instances.reserve(cur->Humans.size() + cur->Zombies.size());
    auto add = [&](float px, float py, const RenderVia& v, float x, float y, float size, float minPx, const quint8* c, const quint8* anim) {
        AgentInstance a;
        a.prevCur[0] = px; a.prevCur[1] = py; a.prevCur[2] = x; a.prevCur[3] = y;
        a.via[0] = v.N > 0 ? v.X[0] : px; a.via[1] = v.N > 0 ? v.Y[0] : py;
        a.via[2] = v.N > 1 ? v.X[1] : (v.N > 0 ? v.X[0] : x); a.via[3] = v.N > 1 ? v.Y[1] : (v.N > 0 ? v.Y[0] : y);
        a.heightSize[0] = hf.At(px, py); a.heightSize[1] = hf.At(x, y);
        a.heightSize[2] = size; a.heightSize[3] = minPx;
        std::memcpy(a.color, c, 4);
        std::memcpy(a.anim, anim, 4);
        ((anim[0] & AF_INSIDE) ? indoor : m_Instances).push_back(a);
    };
    auto angleByte = [](float dx, float dy) {
        float ang = std::atan2(dy, dx);
        if (ang < 0) ang += 6.2831853f;
        return quint8(std::lround(ang / 6.2831853f * 255.0f) & 255);
    };
    auto seedByte = [](int id) { return quint8(((unsigned)id * 2654435761u) >> 24); };
    quint8 c[4], anim[4];
    for (const RenderHuman& h : cur->Humans) {
        float px, py;
        m_Timeline.PrevHuman(h, px, py);
        HumanColor(h.State, c);
        anim[0] = 0; anim[1] = ACT_NONE; anim[2] = 0; anim[3] = seedByte(h.ID);
        if (h.Flags & RF_INSIDE) anim[0] |= AF_INSIDE;
        if (h.Flags & RF_HIDING) anim[0] |= AF_HIDING;
        if (h.Sex == GENDER_FEMALE) anim[0] |= AF_FEMALE;
        if (h.Age >= 65) anim[0] |= AF_ELDER;
        if (h.Age < 13) anim[0] |= AF_CHILD;
        if (h.State == STATE_FLEEING) anim[0] |= AF_RUN;
        if (h.Flags & RF_MELEE) anim[1] = quint8(ACT_MELEE + 16 * DrawnWeapon(h.MeleeType));
        else if (h.Flags & RF_BOW) anim[1] = ACT_BOW;
        else if (h.Flags & RF_SHOOTING) anim[1] = ACT_GUN;
        if ((h.FaceX != 0.0f || h.FaceY != 0.0f) && anim[1] != ACT_NONE) { anim[0] |= AF_FACE; anim[2] = angleByte(h.FaceX, h.FaceY); }
        // Figure height by age (children are smaller); at least 7 px on screen. Indoors a little smaller.
        const float height = (h.Age < 6 ? 1.0f : h.Age < 13 ? 1.35f : 1.75f) * ((h.Flags & RF_INSIDE) ? 0.85f : 1.0f);
        add(px, py, h.Via, h.X, h.Y, height * 1.6f, h.Age < 13 ? 6.0f : 8.0f, c, anim);   // x1.6: readable at street scale
    }
    // Zombies last so they draw over humans at the same depth, and a little bigger.
    for (const RenderZombie& z : cur->Zombies) {
        float px, py;
        m_Timeline.PrevZombie(z, px, py);
        const float k = 1.0f - 0.5f * std::clamp(z.Decay, 0.0f, 1.0f);
        // Torn clothes: dark red, darker as the zombie decays.
        c[0] = quint8(150 * k); c[1] = quint8(30 * k); c[2] = quint8(35 * k); c[3] = 255;
        anim[0] = AF_ZOMBIE; anim[1] = ACT_NONE; anim[2] = 0; anim[3] = seedByte(z.ID + 7777);
        if (z.State == Z_HUNTING) anim[0] |= AF_RUN;
        if (z.Flags & RF_STUNNED) anim[1] = ACT_STUN;
        else if (z.Flags & RF_BITING) {
            anim[1] = ACT_BITE;
            const float dx = z.TargetX - z.X, dy = z.TargetY - z.Y;
            if (dx != 0.0f || dy != 0.0f) { anim[0] |= AF_FACE; anim[2] = angleByte(dx, dy); }
        }
        add(px, py, z.Via, z.X, z.Y, 1.8f * 1.6f, 10.0f, c, anim);
    }
    m_OutdoorCount = quint32(m_Instances.size());
    m_Instances.insert(m_Instances.end(), indoor.begin(), indoor.end());
}

// Every pile on the ground, laid out (render::LayoutPile) on the terrain or road surface where it lies, with a soft
// shadow round each object that touches the ground, stretched away from the sun by the height above it.
void MapRenderer::BuildPiles() {
    m_Piles.clear();
    m_PileObjects.clear();
    m_PileShadows.clear();
    const RenderSnapshot* cur = m_Timeline.Current();
    if (!cur || !m_World) return;
    const QVector3D sun = kSunDir.normalized();
    const float sunH = std::sqrt(sun.x() * sun.x() + sun.y() * sun.y()) / sun.z();   // Shadow length per metre of height
    std::vector<render::ItemFootprint> fp;
    for (const RenderResource& r : cur->Resources) {
        Pile p;
        p.x = r.X; p.y = r.Y; p.z = m_World->SurfaceAt(r.X, r.Y);
        p.first = quint32(m_PileObjects.size());
        render::LayoutPile(r.Type, r.Kind, r.Amount, unsigned(r.ID), m_PileObjects, p.radius, p.height);
        p.count = quint32(m_PileObjects.size()) - p.first;
        p.shadowFirst = quint32(m_PileShadows.size());
        fp.clear();
        for (quint32 i = 0; i < p.count; ++i) fp.push_back(render::FootprintOf(m_PileObjects[p.first + i]));
        for (quint32 i = 0; i < p.count; ++i) {
            const render::ItemFootprint& f = fp[i];
            if (f.bottom > 0.02f) continue;   // Resting on something else
            float top = f.top;                // The column standing on it
            for (const render::ItemFootprint& o : fp)
                if (std::fabs(o.cx - f.cx) < f.hx + f.hy && std::fabs(o.cy - f.cy) < f.hx + f.hy) top = std::max(top, o.top);
            const float len = std::min(top * sunH * 0.5f, 0.6f);
            const float yaw = m_PileObjects[p.first + i].yaw;
            ItemInstance s;
            s.posYaw[0] = p.x + f.cx - sun.x() / std::max(0.01f, std::hypot(sun.x(), sun.y())) * len * 0.5f;
            s.posYaw[1] = p.y + f.cy - sun.y() / std::max(0.01f, std::hypot(sun.x(), sun.y())) * len * 0.5f;
            s.posYaw[2] = p.z + 0.01f; s.posYaw[3] = yaw;
            s.tiltScale[0] = 0.0f; s.tiltScale[2] = p.z;
            s.tiltScale[1] = f.hx * 1.42f + 0.02f + len * 0.35f;
            s.tiltScale[3] = std::max(0.03f, f.hy * 1.42f + 0.02f + len * 0.35f);
            std::fill(std::begin(s.tint), std::end(s.tint), quint8(255));
            m_PileShadows.push_back(s);
        }
        p.shadowCount = quint32(m_PileShadows.size()) - p.shadowFirst;
        m_Piles.push_back(p);
    }
}

// The piles in view and big enough on screen to see (smaller ones are the overlay's markers), as instances grouped
// by model, each pile with a soft shadow cast away from the sun.
void MapRenderer::BuildItemInstances(const ViewSetup& v) {
    m_ItemInstances.clear();
    std::fill(std::begin(m_ItemCount), std::end(m_ItemCount), 0u);
    if (m_Piles.empty()) return;
    const QMatrix4x4& m = v.viewProj;
    const QVector4D r0 = m.row(0), r1 = m.row(1), r2 = m.row(2), r3 = m.row(3);
    const QVector4D planes[5] = { r3 + r0, r3 - r0, r3 + r1, r3 - r1, r3 - r2 };
    std::vector<const Pile*> shown;
    for (const Pile& p : m_Piles) {
        const QVector3D c(p.x, p.y, p.z + p.height * 0.5f);
        const float dist = (c - v.eye).length();
        if (p.radius * v.focalPx / std::max(dist, 0.1f) < 2.0f) continue;   // Under ~2 px: the overlay's marker shows it
        bool inside = true;
        for (const QVector4D& pl : planes)
            if (QVector3D::dotProduct(pl.toVector3D(), c) + pl.w() < -p.radius * pl.toVector3D().length()) { inside = false; break; }
        if (!inside) continue;
        shown.push_back(&p);
        m_ItemCount[render::IM_SHADOW] += p.shadowCount;
        for (quint32 i = 0; i < p.count; ++i) ++m_ItemCount[m_PileObjects[p.first + i].model];
    }
    quint32 total = 0;
    for (int k = 0; k < render::IM_COUNT; ++k) { m_ItemFirst[k] = total; total += m_ItemCount[k]; }
    m_ItemInstances.resize(total);
    quint32 next[render::IM_COUNT];
    std::copy(std::begin(m_ItemFirst), std::end(m_ItemFirst), next);
    for (const Pile* p : shown) {
        std::copy_n(m_PileShadows.begin() + p->shadowFirst, p->shadowCount, m_ItemInstances.begin() + next[render::IM_SHADOW]);
        next[render::IM_SHADOW] += p->shadowCount;
        for (quint32 i = 0; i < p->count; ++i) {
            const render::ItemPlacement& o = m_PileObjects[p->first + i];
            ItemInstance& it = m_ItemInstances[next[o.model]++];
            it.posYaw[0] = p->x + o.x; it.posYaw[1] = p->y + o.y; it.posYaw[2] = p->z + o.z; it.posYaw[3] = o.yaw;
            it.tiltScale[0] = o.tilt; it.tiltScale[1] = 1.0f; it.tiltScale[2] = p->z; it.tiltScale[3] = 0.0f;   // w 0: uniform scale
            std::memcpy(it.tint, o.tint, 4);
        }
    }
}

void MapRenderer::render(QRhiCommandBuffer* cb) {
    QRhiResourceUpdateBatch* rub = m_PendingInit ? m_PendingInit : m_Rhi->nextResourceUpdateBatch();
    m_PendingInit = nullptr;
    if (m_World && m_World != m_UploadedWorld) UploadWorld(rub);
    if (!m_World && m_UploadedWorld) { m_Terrain = {}; m_Buildings = {}; m_Roads = {}; m_UploadedWorld.reset(); }
    UploadBuildingStatus(rub);

    if (!m_ItemModelBuf) {   // The item models, once
        const render::ItemModels& im = render::GetItemModels();
        m_ItemModelBuf.reset(m_Rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::VertexBuffer, quint32(im.vertices.size() * sizeof(render::ItemVertex))));
        m_ItemModelBuf->create();
        rub->uploadStaticBuffer(m_ItemModelBuf.get(), im.vertices.data());
    }
    if (m_InstancesDirty) {
        BuildPiles();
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

    const QSize size = renderTarget()->pixelSize();
    const float radius = m_World ? m_World->radius : 5000.0f;
    const float targetZ = m_World ? m_World->height.At(m_Camera.targetX, m_Camera.targetY) : 0.0f;
    const ViewSetup v = ComputeView(m_Camera, size, targetZ, radius, m_Rhi->clipSpaceCorrMatrix());

    Globals g{};
    std::memcpy(g.viewProj, v.viewProj.constData(), sizeof g.viewProj);
    const QVector3D sun = kSunDir.normalized();
    g.sunDir[0] = sun.x(); g.sunDir[1] = sun.y(); g.sunDir[2] = sun.z();
    g.camPos[0] = v.eye.x(); g.camPos[1] = v.eye.y(); g.camPos[2] = v.eye.z();
    g.params[0] = float(m_Timeline.Alpha()); g.params[1] = float(size.width()); g.params[2] = float(size.height());
    g.params[3] = v.proj.constData()[5];   // proj[1][1]
    g.world[0] = radius; g.world[1] = std::max(4000.0f, m_Camera.distance * 3.0f); g.world[2] = 0.42f;
    if (!m_AnimClock.isValid()) m_AnimClock.start();
    g.world[3] = float(std::fmod(m_AnimClock.elapsed() / 1000.0, 3600.0));   // Walk cycles and fights
    std::memcpy(g.skyColor, kSky, sizeof kSky);
    rub->updateDynamicBuffer(m_Ubuf.get(), 0, sizeof g, &g);

    BuildItemInstances(v);
    if (!m_ItemInstances.empty()) {
        if (m_ItemInstances.size() > m_ItemInstCapacity || !m_ItemInstBuf) {
            m_ItemInstCapacity = std::max<quint32>(1024, quint32(m_ItemInstances.size() * 5 / 4));
            m_ItemInstBuf.reset(m_Rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::VertexBuffer, m_ItemInstCapacity * sizeof(ItemInstance)));
            m_ItemInstBuf->create();
        }
        rub->updateDynamicBuffer(m_ItemInstBuf.get(), 0, quint32(m_ItemInstances.size() * sizeof(ItemInstance)), m_ItemInstances.data());
    }

    cb->beginPass(renderTarget(), QColor::fromRgbF(kSky[0], kSky[1], kSky[2]), { 1.0f, 0 }, rub);
    cb->setViewport({ 0, 0, float(size.width()), float(size.height()) });

    // Draw the chunks in view and close enough for their features (featureSize metres) to cover ~1.5 px.
    // Neighbouring visible chunks are merged into one draw call.
    const Frustum frustum(v.viewProj);
    m_DrawnTriangles = 0;
    auto drawMesh = [&](QRhiGraphicsPipeline* pipe, const GpuMesh& m, float featureSize) {
        if (!m.indexCount) return;
        const float maxDist = featureSize > 0 ? featureSize * v.focalPx / 1.5f : 1e30f;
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
            const bool visible = frustum.Intersects(c) && DistanceToBox(v.eye, c) <= maxDist;
            if (visible && runCount && runStart + runCount == c.firstIndex) { runCount += c.indexCount; continue; }
            flush();
            if (visible) { runStart = c.firstIndex; runCount = c.indexCount; }
        }
        flush();
    };
    drawMesh(m_TerrainPipe.get(), m_Terrain, 0.0f);
    drawMesh(m_RoadPipe.get(), m_Roads, 7.0f);         // Typical road width
    drawMesh(m_MeshPipe.get(), m_Buildings, 10.0f);    // Typical house width
    if (!m_ItemInstances.empty()) {   // Things on the ground: shadows first, then the objects
        const render::ItemModels& im = render::GetItemModels();
        for (int pass = 0; pass < 2; ++pass) {
            cb->setGraphicsPipeline(pass == 0 ? m_ItemShadowPipe.get() : m_ItemPipe.get());
            cb->setShaderResources();
            for (int k = 0; k < render::IM_COUNT; ++k) {
                if (!m_ItemCount[k] || (pass == 0) != (k == render::IM_SHADOW)) continue;
                const QRhiCommandBuffer::VertexInput vins[] = { { m_ItemModelBuf.get(), 0 }, { m_ItemInstBuf.get(), quint32(m_ItemFirst[k] * sizeof(ItemInstance)) } };
                cb->setVertexInput(0, 2, vins);
                cb->draw(im.models[k].count, m_ItemCount[k], im.models[k].first, 0);
                m_DrawnTriangles += quint64(im.models[k].count / 3) * m_ItemCount[k];
            }
        }
    }
    if (m_OutdoorCount) {
        cb->setGraphicsPipeline(m_AgentPipe.get());
        cb->setShaderResources();
        const QRhiCommandBuffer::VertexInput vins[] = { { m_CornerBuf.get(), 0 }, { m_InstanceBuf.get(), 0 } };
        cb->setVertexInput(0, 2, vins);
        cb->draw(4, m_OutdoorCount);
    }
    if (m_InstanceCount > m_OutdoorCount) {   // People indoors, through the roofs
        cb->setGraphicsPipeline(m_IndoorPipe.get());
        cb->setShaderResources();
        const QRhiCommandBuffer::VertexInput vins[] = { { m_CornerBuf.get(), 0 }, { m_InstanceBuf.get(), quint32(m_OutdoorCount * sizeof(AgentInstance)) } };
        cb->setVertexInput(0, 2, vins);
        cb->draw(4, m_InstanceCount - m_OutdoorCount);
    }
    cb->endPass();
    ++m_Frames;
}
