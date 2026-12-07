#pragma once
// GPU map view. M0: proves the RHI pipeline (Vulkan / Metal / D3D12 / OpenGL) by drawing a triangle
// that follows the camera rotation. M3 replaces the renderer with terrain, buildings, roads and agents.
#include <QQuickRhiItem>
#include <rhi/qrhi.h>
#include <memory>

class MapRenderer;

class MapItem : public QQuickRhiItem {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(float angle READ angle WRITE setAngle NOTIFY angleChanged)
    Q_PROPERTY(QString backendName READ backendName NOTIFY backendNameChanged)
public:
    MapItem();
    QQuickRhiItemRenderer* createRenderer() override;

    float angle() const { return m_Angle; }
    void setAngle(float a);
    QString backendName() const { return m_Backend; }
    void setBackendName(const QString& b);

signals:
    void angleChanged();
    void backendNameChanged();

private:
    float m_Angle = 0.0f;
    QString m_Backend;
};

class MapRenderer : public QQuickRhiItemRenderer {
public:
    void initialize(QRhiCommandBuffer* cb) override;
    void synchronize(QQuickRhiItem* item) override;
    void render(QRhiCommandBuffer* cb) override;

private:
    QRhi* m_Rhi = nullptr;
    std::unique_ptr<QRhiBuffer> m_Vbuf, m_Ubuf;
    std::unique_ptr<QRhiShaderResourceBindings> m_Srb;
    std::unique_ptr<QRhiGraphicsPipeline> m_Pipeline;
    QMatrix4x4 m_Projection;
    float m_Angle = 0.0f;
    QString m_Backend;
};
