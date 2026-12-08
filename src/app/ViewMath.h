#pragma once
// Camera maths shared by the 3D renderer (render thread) and the 2D overlay (GUI thread), so overlay
// lines and labels land exactly on the rendered agents.
#include <QMatrix4x4>
#include <QSize>
#include <QVector3D>
#include <algorithm>
#include <cmath>

struct OrbitCamera {
    float targetX = 0, targetY = 0;  // Ground point looked at (metres)
    float yawDeg = 20;               // Heading the camera looks towards, 0 = north, clockwise
    float pitchDeg = 50;             // 90 = straight down
    float distance = 2500;           // Metres from target
    float fovDeg = 40;
    // Street view: eye at (targetX, targetY) eyeHeight above the ground, looking along yawDeg, tilted by lookPitchDeg.
    bool street = false;
    float eyeHeight = 1.7f;          // Metres above the ground
    float lookPitchDeg = 0;          // + up, - down
};

struct ViewSetup {
    QMatrix4x4 proj, view, viewProj;
    QVector3D eye, target;
    float focalPx = 1;               // Pixels per unit of (size / distance)
    QSize size;

    // World point -> pixel position (top-left origin). Returns false when behind the camera.
    bool Project(const QVector3D& p, QPointF& out) const {
        const QVector4D c = viewProjNoCorr * QVector4D(p, 1.0f);
        if (c.w() <= 1e-4f) return false;
        out = QPointF((c.x() / c.w() * 0.5f + 0.5f) * size.width(), (0.5f - c.y() / c.w() * 0.5f) * size.height());
        return true;
    }
    // Pixel -> ray (origin, direction) in world space.
    void Ray(const QPointF& px, QVector3D& origin, QVector3D& dir) const {
        const float nx = float(px.x() / size.width() * 2.0 - 1.0), ny = float(1.0 - px.y() / size.height() * 2.0);
        const QMatrix4x4 inv = viewProjNoCorr.inverted();
        const QVector4D a = inv * QVector4D(nx, ny, -1, 1), b = inv * QVector4D(nx, ny, 1, 1);
        origin = a.toVector3DAffine();
        dir = (b.toVector3DAffine() - origin).normalized();
    }
    QMatrix4x4 viewProjNoCorr;       // Without the backend's clip-space correction (OpenGL convention)
};

// clipCorr: QRhi::clipSpaceCorrMatrix() for drawing, identity for picking/overlay.
inline ViewSetup ComputeView(const OrbitCamera& cam, QSize size, float targetZ, float worldRadius, const QMatrix4x4& clipCorr) {
    constexpr float kDeg = 3.14159265f / 180.0f;
    ViewSetup v;
    v.size = size;
    const float yaw = cam.yawDeg * kDeg, pitch = cam.pitchDeg * kDeg;
    float nearZ, farZ;
    if (cam.street) {
        const float lp = cam.lookPitchDeg * kDeg;
        v.eye = QVector3D(cam.targetX, cam.targetY, targetZ + cam.eyeHeight);
        v.target = v.eye + 100.0f * QVector3D(std::cos(lp) * std::sin(yaw), std::cos(lp) * std::cos(yaw), std::sin(lp));
        nearZ = std::max(0.2f, cam.eyeHeight * 0.1f); farZ = worldRadius * 3.0f + cam.eyeHeight * 4.0f;
    } else {
        v.target = QVector3D(cam.targetX, cam.targetY, targetZ);
        v.eye = v.target + cam.distance * QVector3D(-std::cos(pitch) * std::sin(yaw), -std::cos(pitch) * std::cos(yaw), std::sin(pitch));
        nearZ = std::max(0.5f, cam.distance * 0.02f); farZ = cam.distance * 4.0f + worldRadius * 3.0f;
    }
    QMatrix4x4 persp;
    persp.perspective(cam.fovDeg, size.width() / float(std::max(1, size.height())), nearZ, farZ);
    v.view.lookAt(v.eye, v.target, QVector3D(0, 0, 1));
    v.proj = clipCorr * persp;
    v.viewProj = v.proj * v.view;
    v.viewProjNoCorr = persp * v.view;
    v.focalPx = persp.constData()[5] * 0.5f * size.height();
    return v;
}
