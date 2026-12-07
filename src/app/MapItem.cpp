#include "MapItem.h"
#include <QFile>

static QShader LoadShader(const QString& name) {
    QFile f(name);
    return f.open(QIODevice::ReadOnly) ? QShader::fromSerialized(f.readAll()) : QShader();
}

MapItem::MapItem() {
    // Request 4x MSAA for smooth edges on buildings and roads.
    setSampleCount(4);
}

QQuickRhiItemRenderer* MapItem::createRenderer() { return new MapRenderer; }

void MapItem::setAngle(float a) {
    if (a == m_Angle) return;
    m_Angle = a;
    emit angleChanged();
    update();
}

void MapItem::setBackendName(const QString& b) {
    if (b == m_Backend) return;
    m_Backend = b;
    emit backendNameChanged();
}

// x, y, r, g, b
static const float kVertices[] = {
     0.0f,  0.5f,   0.90f, 0.20f, 0.20f,
    -0.5f, -0.5f,   0.20f, 0.80f, 0.30f,
     0.5f, -0.5f,   0.20f, 0.40f, 0.90f,
};

void MapRenderer::initialize(QRhiCommandBuffer* cb) {
    if (m_Rhi != rhi()) {
        m_Pipeline.reset();
        m_Rhi = rhi();
    }
    if (!m_Pipeline) {
        m_Vbuf.reset(m_Rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::VertexBuffer, sizeof(kVertices)));
        m_Vbuf->create();
        m_Ubuf.reset(m_Rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, 64));
        m_Ubuf->create();

        m_Srb.reset(m_Rhi->newShaderResourceBindings());
        m_Srb->setBindings({ QRhiShaderResourceBinding::uniformBuffer(0, QRhiShaderResourceBinding::VertexStage, m_Ubuf.get()) });
        m_Srb->create();

        m_Pipeline.reset(m_Rhi->newGraphicsPipeline());
        m_Pipeline->setShaderStages({
            { QRhiShaderStage::Vertex, LoadShader(":/shaders/color.vert.qsb") },
            { QRhiShaderStage::Fragment, LoadShader(":/shaders/color.frag.qsb") },
        });
        QRhiVertexInputLayout layout;
        layout.setBindings({ { 5 * sizeof(float) } });
        layout.setAttributes({
            { 0, 0, QRhiVertexInputAttribute::Float2, 0 },
            { 0, 1, QRhiVertexInputAttribute::Float3, 2 * sizeof(float) },
        });
        m_Pipeline->setSampleCount(renderTarget()->sampleCount());
        m_Pipeline->setVertexInputLayout(layout);
        m_Pipeline->setShaderResourceBindings(m_Srb.get());
        m_Pipeline->setRenderPassDescriptor(renderTarget()->renderPassDescriptor());
        m_Pipeline->create();

        QRhiResourceUpdateBatch* rub = m_Rhi->nextResourceUpdateBatch();
        rub->uploadStaticBuffer(m_Vbuf.get(), kVertices);
        cb->resourceUpdate(rub);
        m_Backend = QString::fromLatin1(m_Rhi->backendName());
    }
    const QSize size = renderTarget()->pixelSize();
    m_Projection = m_Rhi->clipSpaceCorrMatrix();
    m_Projection.perspective(45.0f, size.width() / float(size.height()), 0.01f, 100.0f);
    m_Projection.translate(0, 0, -2.5f);
}

void MapRenderer::synchronize(QQuickRhiItem* rhiItem) {
    auto* item = static_cast<MapItem*>(rhiItem);
    m_Angle = item->angle();
    if (!m_Backend.isEmpty()) item->setBackendName(m_Backend);
}

void MapRenderer::render(QRhiCommandBuffer* cb) {
    QRhiResourceUpdateBatch* rub = m_Rhi->nextResourceUpdateBatch();
    QMatrix4x4 mvp = m_Projection;
    mvp.rotate(m_Angle, 0, 1, 0);
    rub->updateDynamicBuffer(m_Ubuf.get(), 0, 64, mvp.constData());

    const QColor clear(28, 32, 36);
    cb->beginPass(renderTarget(), clear, { 1.0f, 0 }, rub);
    cb->setGraphicsPipeline(m_Pipeline.get());
    const QSize size = renderTarget()->pixelSize();
    cb->setViewport({ 0, 0, float(size.width()), float(size.height()) });
    cb->setShaderResources();
    const QRhiCommandBuffer::VertexInput vbufBinding(m_Vbuf.get(), 0);
    cb->setVertexInput(0, 1, &vbufBinding);
    cb->draw(3);
    cb->endPass();
}
