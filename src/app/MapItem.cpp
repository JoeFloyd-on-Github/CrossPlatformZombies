#include "MapItem.h"

#include <QFile>
#include <QtMath>
#include <QHoverEvent>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QQuickWindow>
#include <QTimer>
#include <QWheelEvent>
#include <algorithm>
#include <iterator>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {

constexpr float kDegToRad = 3.14159265f / 180.0f;
constexpr int kStatusTexWidth = 1024;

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
    float sunLight[4];   // rgb: direct light, a: lit windows
    float ambLight[4];
};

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
    setAcceptHoverEvents(true);   // Map tools draw a rubber line to the pointer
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
    const int hid = m_Controller->selectedHumanId(), zid = m_Controller->selectedZombieId(), gid = m_Controller->selectedGroupId();
    if (gid >= 0) {   // A group: the middle of its members
        for (const RenderGroup& g : snap->Groups) if (g.ID == gid) { x = g.X; y = g.Y; return true; }
        return false;
    }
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
    m_Boxing = (e->button() == Qt::LeftButton) && (e->modifiers() & Qt::ShiftModifier) && !m_Camera.street && m_Controller && m_Controller->loaded();
    e->accept();
}

// The people inside the box: its outline sampled along every edge and projected to the ground (corners in the sky
// are dropped, so a box reaching over the horizon still works).
void MapItem::FinishBox(bool add) {
    const QRectF r = m_Box.normalized();
    m_Box = QRectF();
    emit selectionBoxChanged();
    if (!m_Controller || r.width() < 3 || r.height() < 3) return;
    QVariantList xy;
    const int n = 12;
    const QPointF corners[4] = { r.topLeft(), r.topRight(), r.bottomRight(), r.bottomLeft() };
    for (int e = 0; e < 4; ++e)
        for (int k = 0; k < n; ++k) {
            const QPointF p = corners[e] + (corners[(e + 1) % 4] - corners[e]) * (double(k) / n);
            float x, y;
            if (GroundAt(p, x, y)) xy << x << y;
        }
    if (xy.size() < 6) return;
    m_Controller->selectInPolygon(xy, add);
}

void MapItem::mouseDoubleClickEvent(QMouseEvent* e) {
    if (m_Controller && !m_Controller->tool().isEmpty() && e->button() == Qt::LeftButton) {
        m_Controller->toolFinish(false);   // The first click of the pair already added the last point
        e->accept();
        return;
    }
    QQuickRhiItem::mouseDoubleClickEvent(e);
}

void MapItem::hoverMoveEvent(QHoverEvent* e) {
    if (m_Controller && !m_Controller->tool().isEmpty()) {
        float x, y;
        if (GroundAt(e->position(), x, y)) m_Controller->setToolHover(x, y);
    }
    QQuickRhiItem::hoverMoveEvent(e);
}

void MapItem::mouseMoveEvent(QMouseEvent* e) {
    const QPointF d = e->position() - m_LastMouse;
    m_LastMouse = e->position();
    if ((e->position() - m_PressPos).manhattanLength() > 4) m_Dragged = true;
    if (!m_Dragged) { e->accept(); return; }
    if (m_Boxing) {
        m_Box = QRectF(m_PressPos, e->position());
        emit selectionBoxChanged();
        e->accept();
        return;
    }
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
    if (m_Boxing) {
        m_Boxing = false;
        if (m_Dragged) { FinishBox(e->modifiers() & Qt::ControlModifier); m_DragButtons = e->buttons(); e->accept(); return; }
    }
    if (!m_Dragged && m_Controller && m_Controller->loaded()) {
        float x, y;
        if (GroundAt(e->position(), x, y)) {
            if (!m_Controller->tool().isEmpty()) {   // Map tools: left click places, right click finishes
                if (e->button() == Qt::LeftButton) m_Controller->toolClick(x, y);
                else if (e->button() == Qt::RightButton) m_Controller->toolFinish(false);
            } else if (e->button() == Qt::LeftButton) {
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
    if (!m_Controller->tool().isEmpty()) {   // Map tools
        switch (e->key()) {
        case Qt::Key_Escape: m_Controller->cancelTool(); e->accept(); return;
        case Qt::Key_Return: case Qt::Key_Enter: m_Controller->toolFinish(false); e->accept(); return;
        case Qt::Key_C: m_Controller->toolFinish(true); e->accept(); return;
        case Qt::Key_Backspace: m_Controller->toolUndo(); e->accept(); return;
        default: break;
        }
    }
    switch (e->key()) {
    case Qt::Key_Escape: m_Controller->clearSelection(); break;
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
        m_AvatarPipe.reset(); m_AvatarSrb.reset(); m_AvatarVbuf.reset(); m_AvatarIbuf.reset(); m_AvatarInstBuf.reset();
        m_AvatarColor.reset(); m_AvatarNormal.reset(); m_Palette.reset(); m_AvatarSampler.reset();
        m_UploadedAvatarLib.reset(); m_AvatarsFailed = false; m_HiddenOnGpu.clear();
        m_Photo.ReleaseResources();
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
    if (m_AvatarSrb) CreateAvatarPipeline();
}

void MapRenderer::CreateAvatarPipeline() {
    std::unique_ptr<QRhiGraphicsPipeline> p(m_Rhi->newGraphicsPipeline());
    p->setShaderStages({ { QRhiShaderStage::Vertex, LoadShader(":/shaders/avatar.vert.qsb") },
                         { QRhiShaderStage::Fragment, LoadShader(":/shaders/avatar.frag.qsb") } });
    QRhiVertexInputLayout layout;
    layout.setBindings({ { sizeof(render::AvatarVertex) }, { sizeof(AvatarInstance), QRhiVertexInputBinding::PerInstance } });
    layout.setAttributes({
        { 0, 0, QRhiVertexInputAttribute::Float3, 0 },
        { 0, 1, QRhiVertexInputAttribute::Float3, 12 },
        { 0, 2, QRhiVertexInputAttribute::Float4, 24 },
        { 0, 3, QRhiVertexInputAttribute::Float2, 40 },
        { 0, 4, QRhiVertexInputAttribute::UNormByte4, 48 },
        { 0, 5, QRhiVertexInputAttribute::UNormByte4, 52 },
        { 0, 6, QRhiVertexInputAttribute::UNormByte4, 56 },
        { 1, 7, QRhiVertexInputAttribute::Float4, 0 },
        { 1, 8, QRhiVertexInputAttribute::Float4, 16 },
        { 1, 9, QRhiVertexInputAttribute::Float4, 32 },
        { 1, 10, QRhiVertexInputAttribute::Float4, 48 },
        { 1, 11, QRhiVertexInputAttribute::Float4, 64 },
    });
    p->setVertexInputLayout(layout);
    p->setShaderResourceBindings(m_AvatarSrb.get());
    p->setRenderPassDescriptor(m_RpDesc);
    p->setSampleCount(m_SampleCount);
    p->setDepthTest(true);
    p->setDepthWrite(true);
    p->setCullMode(QRhiGraphicsPipeline::None);   // Hair cards are single sheets
    p->create();
    m_AvatarPipe = std::move(p);
}

// The avatar pack on the GPU: one vertex and index buffer for every body, colour and normal texture arrays (BC3 /
// BC5 as stored, or decoded from the second mip level where the GPU lacks them), and the pose palette texture.
bool MapRenderer::UploadAvatars(QRhiResourceUpdateBatch* rub) {
    const render::AvatarPack& pack = m_AvatarLib->Pack();
    if (!m_Rhi->isFeatureSupported(QRhi::TextureArrays) || !m_Rhi->isTextureFormatSupported(QRhiTexture::RGBA32F)) {
        std::fprintf(stderr, "3D people off: the GPU backend lacks texture arrays or float textures\n");
        return false;
    }
    if ((int)pack.layerCount > m_Rhi->resourceLimit(QRhi::TextureArraySizeMax)) {
        std::fprintf(stderr, "3D people off: %u texture layers, the GPU allows %d\n", pack.layerCount, m_Rhi->resourceLimit(QRhi::TextureArraySizeMax));
        return false;
    }
    m_AvatarVbuf.reset(m_Rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::VertexBuffer, quint32(pack.vertices.size() * sizeof(render::AvatarVertex))));
    m_AvatarVbuf->create();
    rub->uploadStaticBuffer(m_AvatarVbuf.get(), pack.vertices.data());
    m_AvatarIbuf.reset(m_Rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::IndexBuffer, quint32(pack.indices.size() * sizeof(quint32))));
    m_AvatarIbuf->create();
    rub->uploadStaticBuffer(m_AvatarIbuf.get(), pack.indices.data());

    const bool bc = m_Rhi->isTextureFormatSupported(QRhiTexture::BC3) && m_Rhi->isTextureFormatSupported(QRhiTexture::BC5);
    const int skip = bc ? 0 : 1;   // Decoded: from half size, to keep memory in bounds
    const int size = int(pack.texSize) >> skip, levels = int(pack.mipLevels) - skip;
    m_AvatarColor.reset(m_Rhi->newTextureArray(bc ? QRhiTexture::BC3 : QRhiTexture::RGBA8, int(pack.layerCount), QSize(size, size), 1, QRhiTexture::MipMapped));
    m_AvatarNormal.reset(m_Rhi->newTextureArray(bc ? QRhiTexture::BC5 : QRhiTexture::RG8, int(pack.layerCount), QSize(size, size), 1, QRhiTexture::MipMapped));
    if (!m_AvatarColor->create() || !m_AvatarNormal->create()) {
        std::fprintf(stderr, "3D people off: could not create the avatar textures\n");
        return false;
    }
    QList<QRhiTextureUploadEntry> colorEntries, normalEntries;
    std::vector<quint8> rgba, rg;
    for (quint32 l = 0; l < pack.layerCount; ++l) {
        size_t offset = l * pack.LayerBytes();
        for (int m = 0; m < int(pack.mipLevels); ++m) {
            const size_t bytes = pack.MipBytes(quint32(m));
            const quint8* c = pack.colorData.data() + offset;
            const quint8* n = pack.normalData.data() + offset;
            offset += bytes;
            if (m < skip) continue;
            if (bc) {
                colorEntries.append(QRhiTextureUploadEntry(int(l), m, QRhiTextureSubresourceUploadDescription(c, quint32(bytes))));
                normalEntries.append(QRhiTextureUploadEntry(int(l), m, QRhiTextureSubresourceUploadDescription(n, quint32(bytes))));
                continue;
            }
            const int s = std::max(1, int(pack.texSize) >> m), blocks = std::max(1, s / 4);
            rgba.assign(size_t(s) * s * 4, 0);
            rg.assign(size_t(s) * s * 2, 0);
            for (int by = 0; by < blocks; ++by)
                for (int bx = 0; bx < blocks; ++bx) {
                    quint8 cb[64], nb[32];
                    render::DecodeBC3Block(c + (size_t(by) * blocks + bx) * 16, cb);
                    render::DecodeBC5Block(n + (size_t(by) * blocks + bx) * 16, nb);
                    for (int y = 0; y < 4 && by * 4 + y < s; ++y)
                        for (int x = 0; x < 4 && bx * 4 + x < s; ++x) {
                            const size_t px = size_t(by * 4 + y) * s + bx * 4 + x;
                            std::memcpy(&rgba[px * 4], &cb[(y * 4 + x) * 4], 4);
                            std::memcpy(&rg[px * 2], &nb[(y * 4 + x) * 2], 2);
                        }
                }
            colorEntries.append(QRhiTextureUploadEntry(int(l), m - skip, QRhiTextureSubresourceUploadDescription(rgba.data(), quint32(rgba.size()))));
            normalEntries.append(QRhiTextureUploadEntry(int(l), m - skip, QRhiTextureSubresourceUploadDescription(rg.data(), quint32(rg.size()))));
        }
    }
    (void)levels;
    QRhiTextureUploadDescription colorDesc, normalDesc;
    colorDesc.setEntries(colorEntries.begin(), colorEntries.end());
    normalDesc.setEntries(normalEntries.begin(), normalEntries.end());
    rub->uploadTexture(m_AvatarColor.get(), colorDesc);
    rub->uploadTexture(m_AvatarNormal.get(), normalDesc);

    m_PaletteWidth = std::max(1, m_AvatarLib->MaxClusters() * 3);
    m_PaletteRows = std::max(1, m_AvatarLimit);
    m_Palette.reset(m_Rhi->newTexture(QRhiTexture::RGBA32F, QSize(m_PaletteWidth, m_PaletteRows)));
    m_Palette->create();
    m_PaletteData.assign(size_t(m_PaletteWidth) * m_PaletteRows * 4, 0.0f);
    m_AvatarInstBuf.reset(m_Rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::VertexBuffer, quint32(m_PaletteRows * sizeof(AvatarInstance))));
    m_AvatarInstBuf->create();
    m_AvatarSampler.reset(m_Rhi->newSampler(QRhiSampler::Linear, QRhiSampler::Linear, QRhiSampler::Linear, QRhiSampler::Repeat, QRhiSampler::Repeat));
    m_AvatarSampler->create();
    m_AvatarSrb.reset(m_Rhi->newShaderResourceBindings());
    const auto uboStages = QRhiShaderResourceBinding::VertexStage | QRhiShaderResourceBinding::FragmentStage;
    m_AvatarSrb->setBindings({
        QRhiShaderResourceBinding::uniformBuffer(0, uboStages, m_Ubuf.get()),
        QRhiShaderResourceBinding::sampledTexture(3, QRhiShaderResourceBinding::VertexStage, m_Palette.get(), m_NearestSampler.get()),
        QRhiShaderResourceBinding::sampledTexture(4, QRhiShaderResourceBinding::FragmentStage, m_AvatarColor.get(), m_AvatarSampler.get()),
        QRhiShaderResourceBinding::sampledTexture(5, QRhiShaderResourceBinding::FragmentStage, m_AvatarNormal.get(), m_AvatarSampler.get()),
    });
    m_AvatarSrb->create();
    CreateAvatarPipeline();
    m_UploadedAvatarLib = m_AvatarLib;
    std::fprintf(stderr, "3D people: %zu bodies, %u texture layers (%s), up to %d at once\n", pack.avatars.size(), pack.layerCount,
                 bc ? "BC3/BC5" : "decoded, half size", m_PaletteRows);
    return true;
}

// Day and night from the snapshot's sun and moon: full daylight with the sun up, a warm low light round sunrise
// and sunset, then dim blue moonlight (brighter near a full moon) with lit windows while the power lasts.
void MapRenderer::UpdateSkyLight() {
    const RenderSnapshot* cur = m_Timeline.Current();
    SkyLight L;
    if (!cur) { m_Light = L; return; }
    auto dirOf = [](float altDeg, float azDeg) {   // Towards it: x east, y north, z up
        const float alt = qDegreesToRadians(altDeg), az = qDegreesToRadians(azDeg);
        return QVector3D(std::sin(az) * std::cos(alt), std::cos(az) * std::cos(alt), std::sin(alt));
    };
    auto smooth = [](float a, float b, float x) { const float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f); return t * t * (3 - 2 * t); };
    // Always Daylight (View menu): drawn as at a fixed early afternoon sun; the simulation keeps its real night.
    const float alt = m_AlwaysDay ? 50.0f : cur->SunAltitudeDeg, sunAz = m_AlwaysDay ? 200.0f : cur->SunAzimuthDeg;
    const float moon = std::clamp(cur->MoonLight, 0.0f, 1.0f);
    const float day = smooth(-6.0f, 6.0f, alt);                                  // 0 night .. 1 day
    const float dusk = std::exp(-(alt - 2.0f) * (alt - 2.0f) / 50.0f);        // Sun near the horizon
    const bool moonUp = cur->MoonAltitudeDeg > 0.0f;
    // Light from the sun (kept a few degrees up so faces aren't lit from below), else the moon, else overhead.
    const QVector3D sunDir = dirOf(std::max(alt, 6.0f), sunAz);
    const QVector3D moonDir = moonUp ? dirOf(std::max(cur->MoonAltitudeDeg, 15.0f), cur->MoonAzimuthDeg) : QVector3D(0.2f, 0.3f, 0.93f);
    L.dir = (day > 0.5f ? sunDir : moonDir).normalized();
    // Shadows: never longer than at 25 degrees of height.
    L.shadowDir = dirOf(std::max(day > 0.5f ? alt : (moonUp ? cur->MoonAltitudeDeg : 70.0f), 25.0f), day > 0.5f ? cur->SunAzimuthDeg : cur->MoonAzimuthDeg).normalized();
    auto mix3 = [](const float* a, const float* b, float t, float* out) { for (int i = 0; i < 3; ++i) out[i] = a[i] + (b[i] - a[i]) * t; };
    const float white[3] = { 1, 1, 1 }, warm[3] = { 1.0f, 0.62f, 0.38f };
    const float moonLight[3] = { 0.26f * moon, 0.31f * moon, 0.44f * moon };
    float sunC[3]; mix3(white, warm, dusk, sunC);
    mix3(moonLight, sunC, day, L.sun);
    const float nightAmb[3] = { 0.24f + 0.08f * moon, 0.28f + 0.09f * moon, 0.42f + 0.1f * moon };
    const float duskAmb[3] = { 1.0f, 0.82f, 0.74f };
    float dayAmb[3]; mix3(white, duskAmb, dusk * 0.6f, dayAmb);
    mix3(nightAmb, dayAmb, day, L.amb);
    const float nightSky[3] = { 0.03f + 0.05f * moon, 0.05f + 0.06f * moon, 0.11f + 0.09f * moon };
    const float daySky[3] = { 0.72f, 0.80f, 0.88f }, duskSky[3] = { 0.86f, 0.56f, 0.42f };
    float skyDay[3]; mix3(daySky, duskSky, dusk * 0.75f, skyDay);
    mix3(nightSky, skyDay, day, L.sky);
    L.sun[3] = smooth(4.0f, -4.0f, alt);   // Lit windows from sunset (which buildings: BuildingLights, in the status texture's alpha)
    m_Light = L;
}

void MapRenderer::synchronize(QQuickRhiItem* rhiItem) {
    auto* item = static_cast<MapItem*>(rhiItem);
    m_Camera = item->camera();
    m_Controller = item->controller();
    m_World = m_Controller ? m_Controller->meshes() : nullptr;
    m_AvatarLib = m_Controller ? m_Controller->avatars() : nullptr;
    m_AvatarLimit = m_Controller ? m_Controller->avatarLimit() : 0;
    m_AvatarsOn = m_Controller && m_Controller->showAvatars();
    m_PhotoOn = m_Controller && m_Controller->photoreal();
    const bool alwaysDay = m_Controller && m_Controller->alwaysDaylight();
    if (alwaysDay != m_AlwaysDay) { m_AlwaysDay = alwaysDay; UpdateSkyLight(); m_InstancesDirty = true; }
    m_PhotoSource = m_PhotoOn && m_Controller ? m_Controller->photoSource() : nullptr;
    if (SimulationEngine* eng = m_Controller ? m_Controller->engine() : nullptr) {
        m_PowerLayout = eng->GetPowerLayout();
        if (m_Timeline.Update(eng->GetSnapshot())) { m_InstancesDirty = true; UpdateSkyLight(); }
    } else if (m_Timeline.Current()) {
        m_Timeline.Reset(); UpdateSkyLight();
        m_InstancesDirty = true;
    }

    if (!m_FpsTimer.isValid()) m_FpsTimer.start();
    if (m_FpsTimer.elapsed() >= 1000) {
        m_Fps = m_Frames * 1000.0 / m_FpsTimer.restart();
        m_Frames = 0;
    }
    const QString stats = m_World ? QString("%1 fps  |  %2k of %3k tris drawn  |  %4 agents, %5 in 3D").arg(m_Fps, 0, 'f', 0)
                                        .arg(m_DrawnTriangles / 1000).arg(m_World->TriangleCount() / 1000).arg(m_InstanceCount)
                                        .arg(m_AvatarInstances.size()) + (m_PhotoOn ? "  |  " + m_Photo.Stats() : QString())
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

// One texel per building, read by mesh.vert with texelFetch: red = BUILDING_* code, green and blue = the building's
// ground level as 16 bits of decimetres above -100 m (a ruin is drawn as a low heap above it).
void MapRenderer::UploadBuildingStatus(QRhiResourceUpdateBatch* rub) {
    const RenderSnapshot* snap = m_Timeline.Current();
    if (!snap || !snap->BuildingStatus || (snap->BuildingStatus == m_UploadedStatus && snap->BuildingLights == m_UploadedLights)) return;
    const std::vector<unsigned char>* lights = snap->BuildingLights && snap->BuildingLights->size() == snap->BuildingStatus->size() ? snap->BuildingLights.get() : nullptr;
    const auto& st = *snap->BuildingStatus;
    const int rows = std::max(1, int((st.size() + kStatusTexWidth - 1) / kStatusTexWidth));
    const QSize size(kStatusTexWidth, rows);
    if (!m_StatusTex || m_StatusTex->pixelSize() != size) {
        m_StatusTex.reset(m_Rhi->newTexture(QRhiTexture::RGBA8, size));
        m_StatusTex->create();
        RebuildBindings();
    }
    std::vector<quint8> px(size_t(kStatusTexWidth) * rows * 4, 0);
    const std::vector<float>* base = m_World && m_World->buildingBase.size() == st.size() ? &m_World->buildingBase : nullptr;
    for (size_t i = 0; i < st.size(); ++i) {
        px[i * 4] = st[i];
        px[i * 4 + 3] = lights ? (*lights)[i] : quint8(BUILDING_LIGHTS_ON);
        if (base) {
            const int dm = std::clamp((int)std::lround(((*base)[i] + 100.0f) * 10.0f), 0, 65535);
            px[i * 4 + 1] = quint8(dm >> 8); px[i * 4 + 2] = quint8(dm & 255);
        }
    }
    QRhiTextureSubresourceUploadDescription sub(px.data(), quint32(px.size()));
    rub->uploadTexture(m_StatusTex.get(), QRhiTextureUploadDescription({ 0, 0, sub }));
    m_UploadedStatus = snap->BuildingStatus;
    m_UploadedLights = snap->BuildingLights;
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
    m_HumanSprite.clear();
    m_ZombieSprite.clear();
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
        a.heightSize[0] = m_World->SurfaceAt(px, py, m_PhotoActive); a.heightSize[1] = m_World->SurfaceAt(x, y, m_PhotoActive);   // On the road or sidewalk, not under it
        a.heightSize[2] = size; a.heightSize[3] = minPx;
        std::memcpy(a.color, c, 4);
        std::memcpy(a.anim, anim, 4);
        const quint32 index = (anim[0] & AF_INSIDE) ? ~0u : quint32(m_Instances.size());   // Outdoor ones may be drawn in 3D
        ((anim[0] & AF_INSIDE) ? indoor : m_Instances).push_back(a);
        return index;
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
        m_HumanSprite.push_back(add(px, py, h.Via, h.X, h.Y, height * 1.6f, h.Age < 13 ? 6.0f : 8.0f, c, anim));   // x1.6: readable at street scale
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
        m_ZombieSprite.push_back(add(px, py, z.Via, z.X, z.Y, 1.8f * 1.6f, 10.0f, c, anim));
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
    const QVector3D sun = m_Light.shadowDir;
    const float sunH = std::sqrt(sun.x() * sun.x() + sun.y() * sun.y()) / sun.z();   // Shadow length per metre of height
    std::vector<render::ItemFootprint> fp;
    for (const RenderResource& r : cur->Resources) {
        Pile p;
        p.x = r.X; p.y = r.Y; p.z = m_World->SurfaceAt(r.X, r.Y, m_PhotoActive);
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
    if (m_Piles.empty() && m_AvatarShadows.empty() && m_StructCells.empty()) return;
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
    m_ItemCount[render::IM_SHADOW] += quint32(m_AvatarShadows.size());   // Under the 3D people
    // Structure cells in view and near enough for an 8 m pole to show.
    std::vector<const StructCell*> cells;
    for (const StructCell& c : m_StructCells) {
        const QVector3D ctr(c.x, c.y, c.z + 4.0f);
        const float dist = std::max(0.0f, (ctr - v.eye).length() - c.r);
        if (dist > std::max(700.0f, v.focalPx * 8.0f / 1.5f)) continue;
        bool inside = true;
        for (const QVector4D& pl : planes)
            if (QVector3D::dotProduct(pl.toVector3D(), ctr) + pl.w() < -(c.r + 10.0f) * pl.toVector3D().length()) { inside = false; break; }
        if (!inside) continue;
        cells.push_back(&c);
        for (const StructItem& s : c.items) ++m_ItemCount[s.model];
    }
    quint32 total = 0;
    for (int k = 0; k < render::IM_COUNT; ++k) { m_ItemFirst[k] = total; total += m_ItemCount[k]; }
    m_ItemInstances.resize(total);
    quint32 next[render::IM_COUNT];
    std::copy(std::begin(m_ItemFirst), std::end(m_ItemFirst), next);
    std::copy(m_AvatarShadows.begin(), m_AvatarShadows.end(), m_ItemInstances.begin() + next[render::IM_SHADOW]);
    next[render::IM_SHADOW] += quint32(m_AvatarShadows.size());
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
    for (const StructCell* c : cells)
        for (const StructItem& s : c->items) m_ItemInstances[next[s.model]++] = s.inst;
}

// Street lights, power, generators and barriers as item instances, in 200 m cells (rebuilt when any changes: the
// power flow, the barriers, the generators, night falling, the photo view's ground).
void MapRenderer::BuildStructures() {
    const RenderSnapshot* cur = m_Timeline.Current();
    if (!cur || !m_World) { m_StructCells.clear(); return; }
    const bool lampsOn = !m_AlwaysDay && cur->SunAltitudeDeg < 1.0f;
    const void* key[5] = { m_PowerLayout.get(), cur->FeederPowered.get(), cur->Barriers.get(), cur->Generators.get(), m_World.get() };
    if (std::equal(std::begin(key), std::end(key), std::begin(m_StructKey)) && lampsOn == m_StructLampsOn && m_PhotoActive == m_StructPhoto) return;
    std::copy(std::begin(key), std::end(key), std::begin(m_StructKey));
    m_StructLampsOn = lampsOn; m_StructPhoto = m_PhotoActive;
    m_StructCells.clear();
    const float R = m_World->radius, cs = 200.0f;
    const int n = std::max(1, int(std::ceil(2 * R / cs)));
    std::vector<int> cellIndex(size_t(n) * n, -1);
    auto cellAt = [&](float x, float y) -> StructCell& {
        const int cx = std::clamp(int((x + R) / cs), 0, n - 1), cy = std::clamp(int((y + R) / cs), 0, n - 1);
        int& i = cellIndex[size_t(cy) * n + cx];
        if (i < 0) {
            i = int(m_StructCells.size());
            StructCell c; c.x = -R + (cx + 0.5f) * cs; c.y = -R + (cy + 0.5f) * cs; c.r = cs * 0.75f;
            c.z = m_World->SurfaceAt(c.x, c.y, m_PhotoActive);
            m_StructCells.push_back(std::move(c));
        }
        return m_StructCells[i];
    };
    auto add = [&](int model, float x, float y, float z, float yaw, float scale = 1.0f, float yScale = 0.0f, float tilt = 0.0f,
                   const quint8* tint = nullptr) {
        StructCell& c = cellAt(x, y);
        StructItem s;
        s.model = quint8(model);
        s.inst.posYaw[0] = x; s.inst.posYaw[1] = y; s.inst.posYaw[2] = z; s.inst.posYaw[3] = yaw;
        s.inst.tiltScale[0] = tilt; s.inst.tiltScale[1] = scale; s.inst.tiltScale[2] = z; s.inst.tiltScale[3] = yScale;
        static const quint8 white[4] = { 255, 255, 255, 255 };
        std::memcpy(s.inst.tint, tint ? tint : white, 4);
        const float reach = std::max(scale, yScale) * 0.5f + 3.0f;
        c.r = std::max(c.r, std::hypot(x - c.x, y - c.y) + reach);
        c.items.push_back(s);
    };
    auto surf = [&](float x, float y) { return m_World->SurfaceAt(x, y, m_PhotoActive); };
    // A run along the ground from a to b in pieces of at most `piece` metres (follows the terrain).
    auto run = [&](int model, float ax, float ay, float bx, float by, float piece, float lift, const quint8* tint, bool flat) {
        const float dx = bx - ax, dy = by - ay, len = std::hypot(dx, dy);
        if (len < 0.05f) return;
        const int parts = std::max(1, int(std::ceil(len / piece)));
        const float yaw = std::atan2(-dx, dy);
        for (int k = 0; k < parts; ++k) {
            const float x0 = ax + dx * k / parts, y0 = ay + dy * k / parts, x1 = ax + dx * (k + 1) / parts, y1 = ay + dy * (k + 1) / parts;
            const float z0 = surf(x0, y0), z1 = surf(x1, y1), seg = len / parts;
            const float tilt = flat ? 0.0f : std::atan2(z1 - z0, seg);
            add(model, (x0 + x1) * 0.5f, (y0 + y1) * 0.5f, std::min(z0, z1) + (flat ? 0.0f : std::fabs(z1 - z0) * 0.5f) + lift, yaw, 1.0f, seg / std::cos(tilt), tilt, tint);
        }
    };
    static const quint8 lampOn[4] = { 255, 214, 150, 255 }, lampOff[4] = { 70, 70, 74, 255 }, pool[4] = { 255, 196, 120, 255 };
    if (m_PowerLayout) {
        const PowerLayout& P = *m_PowerLayout;
        const auto* live = cur->FeederPowered.get();
        for (const StreetLight& l : P.Lights) {
            const bool on = lampsOn && live && l.Feeder >= 0 && l.Feeder < int(live->size()) && (*live)[l.Feeder];
            const float z = surf(l.X, l.Y);
            add(render::IM_STREET_LIGHT, l.X, l.Y, z, l.Yaw, 1.0f, 0.0f, 0.0f, on ? lampOn : lampOff);
            if (on) {
                const float hx = l.X + std::cos(l.Yaw) * 2.1f, hy = l.Y + std::sin(l.Yaw) * 2.1f;
                add(render::IM_LIGHT_POOL, hx, hy, surf(hx, hy) + 0.03f, 0.0f, 11.0f, 0.0f, 0.0f, pool);
            }
        }
        for (const PowerSubstation& s : P.Substations) add(render::IM_SUBSTATION, s.X, s.Y, surf(s.X, s.Y), 0.0f);
        for (const auto& line : P.Lines) {   // Poles every ~45 m, wires between their tops
            std::vector<QVector3D> poles;
            for (size_t i = 0; i + 1 < line.size(); ++i) {
                const float ax = float(line[i].x), ay = float(line[i].y), bx = float(line[i + 1].x), by = float(line[i + 1].y);
                const int parts = std::max(1, int(std::ceil(std::hypot(bx - ax, by - ay) / 45.0f)));
                for (int k = 0; k < parts; ++k) { const float x = ax + (bx - ax) * k / parts, y = ay + (by - ay) * k / parts; poles.push_back({ x, y, surf(x, y) }); }
            }
            poles.push_back({ float(line.back().x), float(line.back().y), surf(float(line.back().x), float(line.back().y)) });
            for (size_t i = 0; i < poles.size(); ++i) {
                const QVector3D& p = poles[i];
                const QVector3D d = i + 1 < poles.size() ? poles[i + 1] - p : (i > 0 ? p - poles[i - 1] : QVector3D(1, 0, 0));
                add(render::IM_UTILITY_POLE, p.x(), p.y(), p.z(), std::atan2(d.y(), d.x()));
                if (i + 1 < poles.size()) {
                    const QVector3D q = poles[i + 1];
                    const float h = std::hypot(q.x() - p.x(), q.y() - p.y()), tilt = std::atan2(q.z() - p.z(), h);
                    add(render::IM_CABLE, (p.x() + q.x()) * 0.5f, (p.y() + q.y()) * 0.5f, (p.z() + q.z()) * 0.5f + 9.75f, std::atan2(-(q.x() - p.x()), q.y() - p.y()),
                        0.5f, std::hypot(h, q.z() - p.z()), tilt);
                }
            }
        }
    }
    if (cur->Generators) {
        for (const SimGenerator& g : *cur->Generators) {
            add(render::IM_GENERATOR_PORTABLE + std::min<int>(g.Size, 2), g.X, g.Y, surf(g.X, g.Y), 0.3f);
            for (const auto& l : g.Links) run(render::IM_CABLE, g.X, g.Y, l.X, l.Y, 8.0f, 0.0f, nullptr, false);
        }
    }
    if (cur->Barriers) {
        for (const SimBarrier& b : *cur->Barriers) {
            const int model = render::IM_BARRIER_FIRST + std::min<int>(b.Type, BARRIER_TYPE_COUNT - 1);
            for (size_t e = 0; e < b.EdgeHealth.size(); ++e) {
                const SimPoint& p = b.Points[e]; const SimPoint& q = b.Points[(e + 1) % b.Points.size()];
                const float ax = float(p.x), ay = float(p.y), bx = float(q.x), by = float(q.y);
                const float len = std::hypot(bx - ax, by - ay);
                if (len < 0.05f) continue;
                const float mx = (ax + bx) * 0.5f, my = (ay + by) * 0.5f, yaw = std::atan2(-(bx - ax), by - ay);
                const float z = std::min(surf(ax, ay), std::min(surf(bx, by), surf(mx, my)));
                if (b.EdgeHealth[e] > 0) add(model, mx, my, z, yaw, 1.0f, len, 0.0f);
                else add(model, mx, my, z, yaw, 0.25f, len);   // Breached: a low wreck of the panel
            }
        }
    }
}

// The people near the camera as 3D bodies: everyone outdoors in view whose figure would stand at least
// kAvatarMinPx tall on screen, nearest first, up to the limit. Each is animated (render::FigureAnimator), posed into
// its palette row, given a soft shadow cast away from the sun, and its sprite is hidden.
// The sprites: all of them when a new snapshot arrives, else just those that started or stopped being drawn in
// 3D. A hidden sprite is uploaded with no size (agent.vert then draws nothing).
void MapRenderer::UploadSprites(QRhiResourceUpdateBatch* rub, bool full) {
    auto hidden = [](AgentInstance a) { a.heightSize[2] = 0.0f; a.heightSize[3] = 0.0f; return a; };
    std::sort(m_HiddenSprites.begin(), m_HiddenSprites.end());
    if (full) {
        m_InstanceCount = quint32(m_Instances.size());
        if (m_InstanceCount > m_InstanceCapacity || !m_InstanceBuf) {
            m_InstanceCapacity = std::max<quint32>(1024, m_InstanceCount + m_InstanceCount / 4);
            m_InstanceBuf.reset(m_Rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::VertexBuffer, m_InstanceCapacity * sizeof(AgentInstance)));
            m_InstanceBuf->create();
        }
        if (m_InstanceCount) {
            if (m_HiddenSprites.empty()) {
                rub->updateDynamicBuffer(m_InstanceBuf.get(), 0, m_InstanceCount * sizeof(AgentInstance), m_Instances.data());
            } else {
                std::vector<AgentInstance> copy = m_Instances;
                for (quint32 i : m_HiddenSprites) if (i < copy.size()) copy[i] = hidden(copy[i]);
                rub->updateDynamicBuffer(m_InstanceBuf.get(), 0, m_InstanceCount * sizeof(AgentInstance), copy.data());
            }
        }
    } else if (m_InstanceBuf) {
        std::vector<quint32> show, hide;
        std::set_difference(m_HiddenOnGpu.begin(), m_HiddenOnGpu.end(), m_HiddenSprites.begin(), m_HiddenSprites.end(), std::back_inserter(show));
        std::set_difference(m_HiddenSprites.begin(), m_HiddenSprites.end(), m_HiddenOnGpu.begin(), m_HiddenOnGpu.end(), std::back_inserter(hide));
        for (quint32 i : show)
            if (i < m_Instances.size()) rub->updateDynamicBuffer(m_InstanceBuf.get(), i * sizeof(AgentInstance), sizeof(AgentInstance), &m_Instances[i]);
        for (quint32 i : hide)
            if (i < m_Instances.size()) { const AgentInstance a = hidden(m_Instances[i]); rub->updateDynamicBuffer(m_InstanceBuf.get(), i * sizeof(AgentInstance), sizeof(AgentInstance), &a); }
    }
    m_HiddenOnGpu = m_HiddenSprites;
}

static const float kAvatarMinPx = 26.0f;

void MapRenderer::BuildAvatars(const ViewSetup& v) {
    QElapsedTimer cpu;
    cpu.start();
    struct Report {   // CPZ_AVATAR_DEBUG: CPU time of this pass (choosing, then animating and posing), once a second
        QElapsedTimer& t; size_t& n; double& select;
        ~Report() {
            static double sum = 0, sel = 0, frames = 0; static QElapsedTimer clock;
            if (!std::getenv("CPZ_AVATAR_DEBUG")) return;
            if (!clock.isValid()) clock.start();
            sum += t.nsecsElapsed() / 1e6; sel += select; ++frames;
            if (clock.elapsed() > 1000) {
                std::fprintf(stderr, "3D people: %zu, %.2f ms CPU per frame (choosing %.2f)\n", n, sum / frames, sel / frames);
                sum = sel = frames = 0; clock.restart();
            }
        }
    };
    size_t count = 0;
    double selectMs = 0;
    Report report{ cpu, count, selectMs };
    m_AvatarInstances.clear();
    m_AvatarDraws.clear();
    m_HiddenSprites.clear();
    m_AvatarShadows.clear();
    const RenderSnapshot* cur = m_Timeline.Current();
    if (!cur || !m_World || !m_UploadedAvatarLib || !m_AvatarPipe || m_AvatarLimit <= 0 || !m_AvatarsOn) { m_Animator.Clear(); return; }
    const render::AvatarLibrary& lib = *m_UploadedAvatarLib;
    if (!m_AnimClock.isValid()) m_AnimClock.start();
    const double now = m_AnimClock.elapsed() / 1000.0;
    const float dt = m_LastAvatarTime < 0 ? 0.0f : float(now - m_LastAvatarTime);
    m_LastAvatarTime = now;

    const QMatrix4x4& m = v.viewProj;
    const QVector4D r0 = m.row(0), r1 = m.row(1), r2 = m.row(2), r3 = m.row(3);
    const QVector4D planes[5] = { r3 + r0, r3 - r0, r3 + r1, r3 - r1, r3 - r2 };
    const float maxDist = 1.8f * v.focalPx / kAvatarMinPx;
    const render::HeightField& hf = m_World->height;
    struct Cand { float dist, x, y; int index; bool zombie; };
    std::vector<Cand> cands;
    auto consider = [&](float x, float y, int index, bool zombie) {
        const float dx = x - v.eye.x(), dy = y - v.eye.y();
        if (dx * dx + dy * dy > maxDist * maxDist) return;
        const QVector3D c(x, y, hf.At(x, y) + 0.9f);
        const float dist = (c - v.eye).length();
        if (dist > maxDist) return;
        for (const QVector4D& pl : planes)
            if (QVector3D::dotProduct(pl.toVector3D(), c) + pl.w() < -1.2f * pl.toVector3D().length()) return;
        cands.push_back({ dist, x, y, index, zombie });
    };
    // Cheap rejections first: nothing can be close enough when the camera is high. Otherwise only people whose
    // walk this step (previous position, corners, latest) passes within reach are looked at; they are gathered once
    // per snapshot, or again when the camera has moved 100 m.
    const bool lowCamera = v.eye.z() - hf.At(v.eye.x(), v.eye.y()) < maxDist;
    const size_t nh = std::min(cur->Humans.size(), m_HumanSprite.size()), nz = std::min(cur->Zombies.size(), m_ZombieSprite.size());
    if (lowCamera && (m_NearSnapshot != cur || std::fabs(v.eye.x() - m_NearX) > 100.0f || std::fabs(v.eye.y() - m_NearY) > 100.0f || m_NearReach < maxDist)) {
        m_NearPeople.clear();
        m_NearSnapshot = cur; m_NearX = v.eye.x(); m_NearY = v.eye.y(); m_NearReach = maxDist;
        const float r = maxDist + 100.0f;
        auto passes = [&](float px, float py, const RenderVia& via, float x, float y) {
            float lx = std::min(px, x), hx = std::max(px, x), ly = std::min(py, y), hy = std::max(py, y);
            for (int k = 0; k < via.N && k < 2; ++k) { lx = std::min(lx, via.X[k]); hx = std::max(hx, via.X[k]); ly = std::min(ly, via.Y[k]); hy = std::max(hy, via.Y[k]); }
            return hx >= m_NearX - r && lx <= m_NearX + r && hy >= m_NearY - r && ly <= m_NearY + r;
        };
        float px, py;
        for (size_t i = 0; i < nh; ++i) {
            const RenderHuman& h = cur->Humans[i];
            if (m_HumanSprite[i] == ~0u) continue;   // Indoors: sprites through the roof
            m_Timeline.PrevHuman(h, px, py);
            if (passes(px, py, h.Via, h.X, h.Y)) m_NearPeople.push_back(quint32(i));
        }
        for (size_t i = 0; i < nz; ++i) {
            const RenderZombie& z = cur->Zombies[i];
            m_Timeline.PrevZombie(z, px, py);
            if (passes(px, py, z.Via, z.X, z.Y)) m_NearPeople.push_back(quint32(nh + i));
        }
    }
    for (size_t k = 0; lowCamera && k < m_NearPeople.size(); ++k) {
        const quint32 i = m_NearPeople[k];
        float x, y;
        if (i < nh) { m_Timeline.Display(cur->Humans[i], x, y); consider(x, y, int(i), false); }
        else { m_Timeline.Display(cur->Zombies[i - nh], x, y); consider(x, y, int(i - nh), true); }
    }
    const size_t shown = std::min(cands.size(), size_t(std::min(m_AvatarLimit, m_PaletteRows)));
    std::partial_sort(cands.begin(), cands.begin() + shown, cands.end(), [](const Cand& a, const Cand& b) { return a.dist < b.dist; });
    selectMs = cpu.nsecsElapsed() / 1e6;

    auto pathLength = [](float px, float py, const RenderVia& via, float x, float y) {
        float len = 0, ax = px, ay = py;
        for (int k = 0; k < via.N && k < 2; ++k) { len += std::hypot(via.X[k] - ax, via.Y[k] - ay); ax = via.X[k]; ay = via.Y[k]; }
        return len + std::hypot(x - ax, y - ay);
    };
    const float step = float(std::max(cur->StepSeconds, 1e-3));
    const QVector3D sun = m_Light.shadowDir;
    const float sunLen = std::sqrt(sun.x() * sun.x() + sun.y() * sun.y()), sunH = sunLen / sun.z();
    const float awayX = -sun.x() / std::max(sunLen, 1e-3f), awayY = -sun.y() / std::max(sunLen, 1e-3f);
    const float shadowYaw = std::atan2(awayY, awayX);
    const char* decayTest = std::getenv("CPZ_DECAY");   // Screenshots: a fixed decay, or "spread" (by ID)
    for (size_t k = 0; k < shown; ++k) {
        const Cand& cd = cands[k];
        render::FigureFrame f;
        f.x = cd.x; f.y = cd.y;
        float px, py;
        float decay = -1.0f;
        if (!cd.zombie) {
            const RenderHuman& h = cur->Humans[cd.index];
            m_Timeline.PrevHuman(h, px, py);
            f.key = quint32(h.ID) * 2u;
            f.simSpeed = pathLength(px, py, h.Via, h.X, h.Y) / step;
            f.look = h.Look; f.female = h.Sex == GENDER_FEMALE; f.age = h.Age;
            f.hiding = (h.Flags & RF_HIDING) != 0;
            f.hurrying = h.State == STATE_FLEEING;
            f.action = (h.Flags & RF_MELEE) ? render::PA_MELEE : (h.Flags & RF_BOW) ? render::PA_BOW : (h.Flags & RF_SHOOTING) ? render::PA_GUN : render::PA_NONE;
            if (f.action != render::PA_NONE) { f.faceX = h.FaceX; f.faceY = h.FaceY; }
            m_HiddenSprites.push_back(m_HumanSprite[cd.index]);
        } else {
            const RenderZombie& z = cur->Zombies[cd.index];
            m_Timeline.PrevZombie(z, px, py);
            f.key = quint32(z.ID) * 2u + 1u;
            f.simSpeed = pathLength(px, py, z.Via, z.X, z.Y) / step;
            f.look = z.Look; f.female = z.FormerSex == GENDER_FEMALE; f.age = z.FormerAge ? z.FormerAge : 35;
            f.zombie = true;
            f.hurrying = z.State == Z_HUNTING;
            if (z.Flags & RF_STUNNED) f.action = render::PA_STUN;
            else if (z.Flags & RF_BITING) { f.action = render::PA_BITE; f.faceX = z.TargetX - z.X; f.faceY = z.TargetY - z.Y; }
            decay = std::clamp(z.Decay, 0.0f, 1.0f);
            if (decayTest) decay = decayTest[0] == 's' ? float(z.ID % 5) / 4.0f : float(std::atof(decayTest));   // Test aid
            m_HiddenSprites.push_back(m_ZombieSprite[cd.index]);
        }
        render::PoseInput pose;
        render::Appearance look;
        float yaw = 0;
        m_Animator.Update(lib, f, now, dt, pose, look, yaw);
        if (look.avatar < 0) { m_HiddenSprites.pop_back(); continue; }
        const quint32 row = quint32(m_AvatarInstances.size());
        lib.Pose(look.avatar, pose, &m_PaletteData[size_t(row) * m_PaletteWidth * 4]);
        const render::AvatarInfo& av = lib.Pack().avatars[look.avatar];
        float ground = m_World->SurfaceAt(cd.x, cd.y, m_PhotoActive);
        for (int k = 0; k < 4; ++k)   // Highest ground under the feet: on a slope (or a kerb) neither foot sinks
            ground = std::max(ground, m_World->SurfaceAt(cd.x + (k == 0 ? 0.3f : k == 1 ? -0.3f : 0.0f), cd.y + (k == 2 ? 0.3f : k == 3 ? -0.3f : 0.0f), m_PhotoActive));
        AvatarInstance a;
        a.posYaw[0] = cd.x; a.posYaw[1] = cd.y; a.posYaw[2] = ground; a.posYaw[3] = yaw;
        a.scale[0] = look.height / std::max(0.5f, av.height); a.scale[1] = look.width; a.scale[2] = float(row); a.scale[3] = av.rootHeight;
        a.top[0] = look.topHue; a.top[1] = look.topSat; a.top[2] = look.topValue; a.top[3] = look.grey;
        a.bottom[0] = look.bottomHue; a.bottom[1] = look.bottomSat; a.bottom[2] = look.bottomValue; a.bottom[3] = decay;
        a.extra[0] = float((f.look >> 8) & 1023) / 1023.0f; a.extra[1] = av.height * 93.3f; a.extra[2] = float(look.avatar); a.extra[3] = 0;   // z: which body (for grouping)
        m_AvatarInstances.push_back(a);
        // Shadow: a dark patch round the feet and a lighter ellipse away from the sun, as long as the figure's shadow.
        const float len = std::min(look.height * sunH, 3.0f);
        ItemInstance sh;
        std::fill(std::begin(sh.tint), std::end(sh.tint), quint8(255));
        sh.posYaw[0] = cd.x + awayX * 0.05f; sh.posYaw[1] = cd.y + awayY * 0.05f; sh.posYaw[2] = ground + 0.01f; sh.posYaw[3] = shadowYaw;
        sh.tiltScale[0] = 0.0f; sh.tiltScale[1] = 0.42f * look.width; sh.tiltScale[2] = ground; sh.tiltScale[3] = 0.34f * look.width;
        m_AvatarShadows.push_back(sh);
        sh.posYaw[0] = cd.x + awayX * len * 0.5f; sh.posYaw[1] = cd.y + awayY * len * 0.5f;
        sh.tiltScale[1] = len * 0.62f + 0.1f; sh.tiltScale[3] = 0.24f * look.width;
        m_AvatarShadows.push_back(sh);
    }
    // One instanced draw per body: instances sorted by avatar (each keeps its palette row).
    std::stable_sort(m_AvatarInstances.begin(), m_AvatarInstances.end(), [&](const AvatarInstance& a, const AvatarInstance& b) {
        return a.extra[2] < b.extra[2];
    });
    for (quint32 i = 0; i < quint32(m_AvatarInstances.size()); ++i) {
        const quint32 avatar = quint32(m_AvatarInstances[i].extra[2]);
        if (m_AvatarDraws.empty() || m_AvatarDraws.back().avatar != avatar) m_AvatarDraws.push_back({ avatar, i, 0 });
        ++m_AvatarDraws.back().count;
    }
    m_Animator.Expire(now);
    count = m_AvatarInstances.size();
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
    if (m_AvatarLib && m_AvatarLib != m_UploadedAvatarLib && !m_AvatarsFailed && !UploadAvatars(rub)) m_AvatarsFailed = true;

    const QSize size = renderTarget()->pixelSize();
    const float radius = m_World ? m_World->radius : 5000.0f;
    const float targetZ = m_World ? m_World->height.At(m_Camera.targetX, m_Camera.targetY) : 0.0f;
    const ViewSetup v = ComputeView(m_Camera, size, targetZ, radius, m_Rhi->clipSpaceCorrMatrix());

    const bool newSnapshot = m_InstancesDirty;
    if (m_InstancesDirty) {
        BuildPiles();
        BuildStructures();
        BuildInstances();
        m_InstancesDirty = false;
    }
    BuildAvatars(v);
    UploadSprites(rub, newSnapshot);
    if (!m_AvatarInstances.empty()) {
        rub->updateDynamicBuffer(m_AvatarInstBuf.get(), 0, quint32(m_AvatarInstances.size() * sizeof(AvatarInstance)), m_AvatarInstances.data());
        QRhiTextureSubresourceUploadDescription sub(m_PaletteData.data(), quint32(m_AvatarInstances.size() * m_PaletteWidth * 4 * sizeof(float)));
        sub.setSourceSize(QSize(m_PaletteWidth, int(m_AvatarInstances.size())));
        rub->uploadTexture(m_Palette.get(), QRhiTextureUploadDescription({ 0, 0, sub }));
    }

    Globals g{};
    std::memcpy(g.viewProj, v.viewProj.constData(), sizeof g.viewProj);
    const QVector3D sun = m_Light.dir;
    g.sunDir[0] = sun.x(); g.sunDir[1] = sun.y(); g.sunDir[2] = sun.z();
    g.camPos[0] = v.eye.x(); g.camPos[1] = v.eye.y(); g.camPos[2] = v.eye.z();
    g.params[0] = float(m_Timeline.Alpha()); g.params[1] = float(size.width()); g.params[2] = float(size.height());
    g.params[3] = v.proj.constData()[5];   // proj[1][1]
    g.world[0] = radius; g.world[1] = std::max(4000.0f, m_Camera.distance * 3.0f); g.world[2] = 0.42f;
    if (!m_AnimClock.isValid()) m_AnimClock.start();
    g.world[3] = float(std::fmod(m_AnimClock.elapsed() / 1000.0, 3600.0));   // Walk cycles and fights
    std::memcpy(g.skyColor, m_Light.sky, sizeof g.skyColor);
    std::memcpy(g.sunLight, m_Light.sun, sizeof g.sunLight);
    std::memcpy(g.ambLight, m_Light.amb, sizeof g.ambLight);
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

    // Photo-realistic view: prepare it (streams chunks, uniforms) and render its shadow map before the main pass.
    bool photo = false;
    if (m_PhotoOn && m_PhotoSource && m_World) {
        PhotoRenderer::Frame pf;
        pf.view = &v; pf.camera = &m_Camera; pf.source = m_PhotoSource; pf.snapshot = m_Timeline.Current();
        pf.globals = m_Ubuf.get(); pf.buildingStatus = m_StatusTex.get();
        pf.lightDir = m_Light.dir;
        for (int i = 0; i < 3; ++i) { pf.sun[i] = m_Light.sun[i]; pf.amb[i] = m_Light.amb[i]; pf.sky[i] = m_Light.sky[i]; }
        pf.animTime = g.world[3]; pf.fogDistance = g.world[1]; pf.alwaysDay = m_AlwaysDay;
        photo = m_Photo.Prepare(m_Rhi, rub, renderTarget()->renderPassDescriptor(), renderTarget()->sampleCount(), pf);
        if (photo) rub = m_Photo.RenderShadows(cb, rub);
    }
    if (photo != m_PhotoActive) { m_PhotoActive = photo; m_InstancesDirty = true; }   // Re-seat piles on the new surfaces

    cb->beginPass(renderTarget(), QColor::fromRgbF(m_Light.sky[0], m_Light.sky[1], m_Light.sky[2]), { 1.0f, 0 }, rub);
    cb->setViewport({ 0, 0, float(size.width()), float(size.height()) });

    // Draw the chunks in view and close enough for their features (featureSize metres) to cover ~1.5 px.
    // Neighbouring visible chunks are merged into one draw call.
    const Frustum frustum(v.viewProj);
    m_DrawnTriangles = 0;
    auto drawMesh = [&](QRhiGraphicsPipeline* pipe, const GpuMesh& m, float featureSize, bool skipPhoto = false) {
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
            const bool visible = frustum.Intersects(c) && DistanceToBox(v.eye, c) <= maxDist && !(skipPhoto && m_Photo.Covers(c));
            if (visible && runCount && runStart + runCount == c.firstIndex) { runCount += c.indexCount; continue; }
            flush();
            if (visible) { runStart = c.firstIndex; runCount = c.indexCount; }
        }
        flush();
    };
    if (photo) {   // Sky, textured ground and the detailed world; classic roads and plain blocks beyond it
        m_Photo.DrawSky(cb);
        m_Photo.DrawTerrain(cb, m_Terrain.vbuf.get(), m_Terrain.ibuf.get(), m_Terrain.chunks);
        m_Photo.DrawWorld(cb);
        m_DrawnTriangles += m_Photo.DrawnTriangles();
        drawMesh(m_RoadPipe.get(), m_Roads, 7.0f, true);
        drawMesh(m_Photo.FarBuildingPipeline(), m_Buildings, 10.0f, true);
    } else {
        drawMesh(m_TerrainPipe.get(), m_Terrain, 0.0f);
        drawMesh(m_RoadPipe.get(), m_Roads, 7.0f);         // Typical road width
        drawMesh(m_MeshPipe.get(), m_Buildings, 10.0f);    // Typical house width
    }
    if (!m_ItemInstances.empty()) {   // Things on the ground: shadows first, then the objects
        const render::ItemModels& im = render::GetItemModels();
        for (int pass = 0; pass < 2; ++pass) {
            cb->setGraphicsPipeline(pass == 0 ? m_ItemShadowPipe.get() : m_ItemPipe.get());
            cb->setShaderResources();
            for (int k = 0; k < render::IM_COUNT; ++k) {
                if (!m_ItemCount[k] || (pass == 0) != (k == render::IM_SHADOW || k == render::IM_LIGHT_POOL)) continue;
                const QRhiCommandBuffer::VertexInput vins[] = { { m_ItemModelBuf.get(), 0 }, { m_ItemInstBuf.get(), quint32(m_ItemFirst[k] * sizeof(ItemInstance)) } };
                cb->setVertexInput(0, 2, vins);
                cb->draw(im.models[k].count, m_ItemCount[k], im.models[k].first, 0);
                m_DrawnTriangles += quint64(im.models[k].count / 3) * m_ItemCount[k];
            }
        }
    }
    if (!m_AvatarDraws.empty()) {   // People near the camera as 3D bodies
        const render::AvatarPack& pack = m_UploadedAvatarLib->Pack();
        cb->setGraphicsPipeline(m_AvatarPipe.get());
        cb->setShaderResources(m_AvatarSrb.get());
        for (const AvatarDraw& d : m_AvatarDraws) {
            const render::AvatarInfo& av = pack.avatars[d.avatar];
            const QRhiCommandBuffer::VertexInput vins[] = { { m_AvatarVbuf.get(), 0 }, { m_AvatarInstBuf.get(), quint32(d.first * sizeof(AvatarInstance)) } };
            cb->setVertexInput(0, 2, vins, m_AvatarIbuf.get(), 0, QRhiCommandBuffer::IndexUInt32);
            cb->drawIndexed(av.indexCount, d.count, av.firstIndex);
            m_DrawnTriangles += quint64(av.indexCount / 3) * d.count;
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
