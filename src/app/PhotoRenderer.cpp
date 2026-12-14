#include "PhotoRenderer.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QtMath>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace {

QShader LoadShader(const QString& name) {
    QFile f(name);
    if (!f.open(QIODevice::ReadOnly)) qFatal("Missing shader %s", qPrintable(name));
    return QShader::fromSerialized(f.readAll());
}

// Must match the PhotoGlobals block in the photo shaders (std140).
struct PhotoGlobals {
    float shadowMat[16], lightViewProj[16], invViewProj[16];
    float photo[4], skyZenith[4], skyHorizon[4], sunColor[4], detail[4], ambient[4];
    float tiles[32];
};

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

float Dist2D(float x, float y, const render::Chunk& c) {
    const float dx = std::max({ c.minX - x, 0.0f, x - c.maxX }), dy = std::max({ c.minY - y, 0.0f, y - c.maxY });
    return std::sqrt(dx * dx + dy * dy);
}

constexpr int kTextureSize = 512;
constexpr float kTreeNear = 380.0f;          // Closer trees get their full leaf cards
constexpr int kMaxChunks = 64;
constexpr int kUploadsPerFrame = 2;
constexpr int kMaxPending = 6;

// Folders searched for replacement textures (<name>_albedo.png, <name>_surface.png).
QStringList TextureDirs() {
    QStringList dirs;
    const QByteArray env = qgetenv("CPZ_TEXTURES");
    if (!env.isEmpty()) dirs << QString::fromLocal8Bit(env);
    dirs << QCoreApplication::applicationDirPath() + "/textures" << QStringLiteral("data/textures");
    return dirs;
}

bool LoadLayer(const QString& path, int size, std::vector<std::uint8_t>& out) {
    if (!QFileInfo::exists(path)) return false;
    QImage img(path);
    if (img.isNull()) return false;
    img = img.convertToFormat(QImage::Format_RGBA8888);
    if (img.width() != size || img.height() != size) img = img.scaled(size, size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    out.resize((size_t)size * size * 4);
    for (int y = 0; y < size; ++y) std::memcpy(out.data() + (size_t)y * size * 4, img.constScanLine(y), (size_t)size * 4);
    return true;
}

std::shared_ptr<render::PhotoTextureSet> MakeTextures() {
    auto set = std::make_shared<render::PhotoTextureSet>(render::GeneratePhotoTextures(kTextureSize));
    const QStringList dirs = TextureDirs();
    std::vector<std::uint8_t> a, s;
    for (int m = 0; m < render::PM_COUNT; ++m) {
        const QString name = QString::fromLatin1(render::PhotoMaterialName(m));
        for (const QString& d : dirs) {
            const bool ha = LoadLayer(d + "/" + name + "_albedo.png", kTextureSize, a);
            const bool hs = LoadLayer(d + "/" + name + "_surface.png", kTextureSize, s);
            if (ha || hs) { render::SetPhotoTextureLayer(*set, m, ha ? a.data() : nullptr, hs ? s.data() : nullptr); break; }
        }
    }
    return set;
}

} // namespace

PhotoRenderer::PhotoRenderer() = default;

PhotoRenderer::~PhotoRenderer() {
    StopWorkers();
    if (m_TexThread.joinable()) m_TexThread.join();
}

int PhotoRenderer::WriteTextureFiles(const QString& dir, QString* error) {
    QDir().mkpath(dir);
    const render::PhotoTextureSet set = render::GeneratePhotoTextures(kTextureSize);
    const size_t lb = (size_t)set.size * set.size * 4;
    int written = 0;
    for (int m = 0; m < set.layers; ++m) {
        for (int map = 0; map < 2; ++map) {
            const std::uint8_t* p = (map == 0 ? set.albedo[0] : set.surface[0]).data() + lb * m;
            const QImage img = QImage(p, set.size, set.size, set.size * 4, QImage::Format_RGBA8888).copy();
            const QString path = dir + "/" + QString::fromLatin1(render::PhotoMaterialName(m)) + (map == 0 ? "_albedo.png" : "_surface.png");
            if (img.save(path)) ++written;
            else if (error) *error = "Can't write " + path;
        }
    }
    return written;
}

void PhotoRenderer::ReleaseResources() {
    StopWorkers();
    m_Chunks.clear(); m_Visible.clear(); m_Covered.clear(); m_Pending.clear(); m_DoneChunks.clear();
    m_DoneFort.reset(); m_FortBusy = false; m_FortStatus.reset();
    if (m_TexUploaded) {   // The set was dropped after upload: make it again for the new device
        if (m_TexThread.joinable()) m_TexThread.join();
        m_TexStarted = false;
    }
    m_Albedo.reset(); m_Surface.reset(); m_LandType.reset(); m_Shadow.reset(); m_DummyShadow.reset();
    m_Sampler.reset(); m_NearestSampler.reset(); m_ShadowSampler.reset();
    m_ShadowRt.reset(); m_ShadowRp.reset();
    m_PhotoUbo.reset(); m_TreeModelVbuf.reset(); m_TreeModelIbuf.reset(); m_WaterVbuf.reset(); m_WaterIbuf.reset();
    m_FortVbuf.reset(); m_FortIbuf.reset(); m_NearTreeBuf.reset(); m_NearTreeCapacity = 0; m_WaterIndices = m_FortIndices = 0;
    for (auto& srb : m_Srbs) srb.reset();
    m_SkyPipe.reset(); m_TerrainPipe.reset(); m_MeshPipe.reset(); m_WaterPipe.reset(); m_TreePipe.reset(); m_FarPipe.reset();
    m_ShadowMeshPipe.reset(); m_ShadowTreePipe.reset();
    m_BoundGlobals = nullptr; m_BoundStatus = nullptr;
    m_TexUploaded = false;
    m_Source.reset();
    m_Rhi = nullptr; m_RpDesc = nullptr; m_SampleCount = 0;
    m_TreeEyeX = m_TreeEyeY = 1e9f;
}

void PhotoRenderer::StartWorkers() {
    if (!m_Workers.empty()) return;
    m_Stop = false;
    const int n = std::clamp((int)std::thread::hardware_concurrency() / 4, 1, 3);
    for (int i = 0; i < n; ++i)
        m_Workers.emplace_back([this] {
            for (;;) {
                Job j;
                {
                    std::unique_lock<std::mutex> lk(m_JobMutex);
                    m_JobCv.wait(lk, [&] { return m_Stop || !m_Jobs.empty(); });
                    if (m_Stop) return;
                    j = std::move(m_Jobs.front());
                    m_Jobs.pop_front();
                }
                if (j.fort) {
                    auto mesh = std::make_shared<render::PhotoMesh>(render::BuildFortifications(*j.source, *j.status, j.cx, j.cy, j.radius));
                    std::lock_guard<std::mutex> lk(m_JobMutex);
                    m_DoneFort = mesh; m_DoneFortSource = j.source;
                } else {
                    render::PhotoChunk c = render::BuildPhotoChunk(*j.source, j.chunk);
                    std::lock_guard<std::mutex> lk(m_JobMutex);
                    m_DoneChunks.push_back({ j.source, std::move(c) });
                }
            }
        });
}

void PhotoRenderer::StopWorkers() {
    {
        std::lock_guard<std::mutex> lk(m_JobMutex);
        m_Stop = true;
        m_Jobs.clear();
    }
    m_JobCv.notify_all();
    for (auto& t : m_Workers) t.join();
    m_Workers.clear();
    m_Stop = false;
}

void PhotoRenderer::Request(int chunk) {
    {
        std::lock_guard<std::mutex> lk(m_JobMutex);
        Job j; j.chunk = chunk; j.source = m_Source;
        m_Jobs.push_back(std::move(j));
    }
    m_Pending.push_back(chunk);
    m_JobCv.notify_one();
}

bool PhotoRenderer::Covers(const render::Chunk& c) const {
    if (!m_Source || m_Covered.empty()) return false;
    const int G = m_Source->chunkGrid;
    const int cx = int(std::floor(((c.minX + c.maxX) * 0.5f + m_Source->radius) / render::kChunkMeters));
    const int cy = int(std::floor(((c.minY + c.maxY) * 0.5f + m_Source->radius) / render::kChunkMeters));
    if (cx < 0 || cy < 0 || cx >= G || cy >= G) return false;
    return m_Covered[size_t(cy * G + cx)] != 0;
}

QString PhotoRenderer::Stats() const {
    size_t near = 0;
    for (int l = 0; l < 2; ++l) for (int s = 0; s < render::TREE_SPECIES_COUNT; ++s) near += m_NearCount[l][s];
    if (!m_TexUploaded) return QStringLiteral("photo: making textures...");
    return QString("photo: %1 chunks (%2 building), %3 trees near").arg(m_Chunks.size()).arg(m_Pending.size()).arg(near);
}

// ---------------------------------------------------------------------------------------------------- resources

void PhotoRenderer::UploadTextures(QRhi* rhi, QRhiResourceUpdateBatch* rub) {
    std::shared_ptr<render::PhotoTextureSet> set;
    {
        std::lock_guard<std::mutex> lk(m_TexMutex);
        set = m_TexReady;
        m_TexReady.reset();
    }
    if (!set) return;
    const QSize size(set->size, set->size);
    m_Albedo.reset(rhi->newTextureArray(QRhiTexture::RGBA8, set->layers, size, 1, QRhiTexture::MipMapped));
    m_Surface.reset(rhi->newTextureArray(QRhiTexture::RGBA8, set->layers, size, 1, QRhiTexture::MipMapped));
    m_Albedo->create(); m_Surface->create();
    for (int map = 0; map < 2; ++map) {
        QList<QRhiTextureUploadEntry> entries;
        for (int level = 0; level < set->mipCount(); ++level) {
            const int n = set->size >> level;
            const size_t lb = (size_t)n * n * 4;
            const auto& data = map == 0 ? set->albedo[level] : set->surface[level];
            for (int layer = 0; layer < set->layers; ++layer)
                entries.append(QRhiTextureUploadEntry(layer, level, QRhiTextureSubresourceUploadDescription(data.data() + lb * layer, quint32(lb))));
        }
        QRhiTextureUploadDescription desc;
        desc.setEntries(entries.cbegin(), entries.cend());
        rub->uploadTexture(map == 0 ? m_Albedo.get() : m_Surface.get(), desc);
    }
    m_TexUploaded = true;
    m_BoundGlobals = nullptr;   // Rebuild the bindings with the real textures
}

void PhotoRenderer::CreateShadowTarget(QRhi* rhi) {
    m_ShadowSize = 4096;
    QRhiTexture::Format fmt = rhi->isTextureFormatSupported(QRhiTexture::D32F) ? QRhiTexture::D32F : QRhiTexture::D16;
    m_Shadow.reset(rhi->newTexture(fmt, QSize(m_ShadowSize, m_ShadowSize), 1, QRhiTexture::RenderTarget));
    if (!m_Shadow->create()) { m_ShadowSize = 2048; m_Shadow.reset(rhi->newTexture(fmt, QSize(2048, 2048), 1, QRhiTexture::RenderTarget)); m_Shadow->create(); }
    QRhiTextureRenderTargetDescription desc;
    desc.setDepthTexture(m_Shadow.get());
    m_ShadowRt.reset(rhi->newTextureRenderTarget(desc));
    m_ShadowRp.reset(m_ShadowRt->newCompatibleRenderPassDescriptor());
    m_ShadowRt->setRenderPassDescriptor(m_ShadowRp.get());
    m_ShadowRt->create();
    m_ShadowSampler.reset(rhi->newSampler(QRhiSampler::Linear, QRhiSampler::Linear, QRhiSampler::None, QRhiSampler::ClampToEdge, QRhiSampler::ClampToEdge));
    m_ShadowSampler->setTextureCompareOp(QRhiSampler::LessOrEqual);
    m_ShadowSampler->create();
}

void PhotoRenderer::RebuildBindings(QRhi* rhi, QRhiBuffer* globals, QRhiTexture* status) {
    if (m_Srbs[0] && m_BoundGlobals == globals && m_BoundStatus == status) return;
    const auto VF = QRhiShaderResourceBinding::VertexStage | QRhiShaderResourceBinding::FragmentStage;
    const auto F = QRhiShaderResourceBinding::FragmentStage, V = QRhiShaderResourceBinding::VertexStage;
    for (int k = 0; k < SRB_COUNT; ++k) {
        if (!m_Srbs[k]) m_Srbs[k].reset(rhi->newShaderResourceBindings());
        if (k == SRB_SHADOW_MESH || k == SRB_SHADOW_TREE)
            m_Srbs[k]->setBindings({
                QRhiShaderResourceBinding::uniformBuffer(0, VF, globals),
                QRhiShaderResourceBinding::sampledTexture(1, F, m_Albedo.get(), m_Sampler.get()),
                QRhiShaderResourceBinding::uniformBuffer(3, VF, m_PhotoUbo.get()),
                QRhiShaderResourceBinding::sampledTexture(5, V, status, m_NearestSampler.get()),
            });
        else
            m_Srbs[k]->setBindings({
                QRhiShaderResourceBinding::uniformBuffer(0, VF, globals),
                QRhiShaderResourceBinding::sampledTexture(1, F, m_Albedo.get(), m_Sampler.get()),
                QRhiShaderResourceBinding::sampledTexture(2, F, m_Surface.get(), m_Sampler.get()),
                QRhiShaderResourceBinding::uniformBuffer(3, VF, m_PhotoUbo.get()),
                QRhiShaderResourceBinding::sampledTexture(4, F, m_Shadow.get(), m_ShadowSampler.get()),
                QRhiShaderResourceBinding::sampledTexture(5, V, status, m_NearestSampler.get()),
                QRhiShaderResourceBinding::sampledTexture(6, F, m_LandType.get(), m_NearestSampler.get()),
            });
        m_Srbs[k]->create();
    }
    m_BoundGlobals = globals; m_BoundStatus = status;
}

void PhotoRenderer::CreatePipelines(QRhi* rhi, QRhiRenderPassDescriptor* rp, int sampleCount) {
    m_RpDesc = rp; m_SampleCount = sampleCount;
    QRhiVertexInputLayout photoLayout;
    photoLayout.setBindings({ { sizeof(render::PhotoVertex) } });
    photoLayout.setAttributes({
        { 0, 0, QRhiVertexInputAttribute::Float3, 0 }, { 0, 1, QRhiVertexInputAttribute::Float3, 12 },
        { 0, 2, QRhiVertexInputAttribute::Float2, 24 }, { 0, 3, QRhiVertexInputAttribute::Float, 32 },
        { 0, 4, QRhiVertexInputAttribute::Float, 36 }, { 0, 5, QRhiVertexInputAttribute::Float4, 40 },
        { 0, 6, QRhiVertexInputAttribute::UNormByte4, 56 },
    });
    QRhiVertexInputLayout treeLayout;
    treeLayout.setBindings({ { sizeof(render::PhotoVertex) }, { sizeof(render::TreeInstance), QRhiVertexInputBinding::PerInstance } });
    treeLayout.setAttributes({
        { 0, 0, QRhiVertexInputAttribute::Float3, 0 }, { 0, 1, QRhiVertexInputAttribute::Float3, 12 },
        { 0, 2, QRhiVertexInputAttribute::Float2, 24 }, { 0, 3, QRhiVertexInputAttribute::Float, 32 },
        { 0, 4, QRhiVertexInputAttribute::Float, 36 }, { 0, 5, QRhiVertexInputAttribute::Float4, 40 },
        { 0, 6, QRhiVertexInputAttribute::UNormByte4, 56 },
        { 1, 7, QRhiVertexInputAttribute::Float4, 0 }, { 1, 8, QRhiVertexInputAttribute::Float4, 16 },
    });
    QRhiVertexInputLayout classicLayout;   // render::Vertex (terrain, classic buildings)
    classicLayout.setBindings({ { sizeof(render::Vertex) } });
    classicLayout.setAttributes({
        { 0, 0, QRhiVertexInputAttribute::Float3, 0 }, { 0, 1, QRhiVertexInputAttribute::Float3, 12 },
        { 0, 2, QRhiVertexInputAttribute::UNormByte4, 24 }, { 0, 3, QRhiVertexInputAttribute::Float, 28 },
        { 0, 4, QRhiVertexInputAttribute::Float2, 32 },
    });
    auto make = [&](const char* vs, const char* fs, const QRhiVertexInputLayout* layout, QRhiShaderResourceBindings* srb,
                    QRhiRenderPassDescriptor* pass, int samples, bool depth, int bias, float slopeBias) {
        std::unique_ptr<QRhiGraphicsPipeline> p(rhi->newGraphicsPipeline());
        p->setShaderStages({ { QRhiShaderStage::Vertex, LoadShader(vs) }, { QRhiShaderStage::Fragment, LoadShader(fs) } });
        if (layout) p->setVertexInputLayout(*layout);
        p->setShaderResourceBindings(srb);
        p->setRenderPassDescriptor(pass);
        p->setSampleCount(samples);
        p->setDepthTest(depth); p->setDepthWrite(depth);
        p->setCullMode(QRhiGraphicsPipeline::None);
        if (bias || slopeBias != 0.0f) { p->setDepthBias(bias); p->setSlopeScaledDepthBias(slopeBias); }
        p->create();
        return p;
    };
    m_SkyPipe = make(":/shaders/sky.vert.qsb", ":/shaders/sky.frag.qsb", nullptr, m_Srbs[SRB_SKY].get(), rp, sampleCount, false, 0, 0);
    m_TerrainPipe = make(":/shaders/photo_terrain.vert.qsb", ":/shaders/photo_terrain.frag.qsb", &classicLayout, m_Srbs[SRB_TERRAIN].get(), rp, sampleCount, true, 0, 0);
    m_MeshPipe = make(":/shaders/photo_mesh.vert.qsb", ":/shaders/photo_mesh.frag.qsb", &photoLayout, m_Srbs[SRB_MESH].get(), rp, sampleCount, true, -2, -1.0f);
    m_WaterPipe = make(":/shaders/photo_mesh.vert.qsb", ":/shaders/photo_water.frag.qsb", &photoLayout, m_Srbs[SRB_WATER].get(), rp, sampleCount, true, -4, -2.0f);
    m_TreePipe = make(":/shaders/tree.vert.qsb", ":/shaders/tree.frag.qsb", &treeLayout, m_Srbs[SRB_TREE].get(), rp, sampleCount, true, 0, 0);
    m_FarPipe = make(":/shaders/photo_far.vert.qsb", ":/shaders/photo_far.frag.qsb", &classicLayout, m_Srbs[SRB_FAR].get(), rp, sampleCount, true, 0, 0);
    m_ShadowMeshPipe = make(":/shaders/photo_shadow.vert.qsb", ":/shaders/photo_shadow.frag.qsb", &photoLayout, m_Srbs[SRB_SHADOW_MESH].get(), m_ShadowRp.get(), 1, true, 2, 2.5f);
    m_ShadowTreePipe = make(":/shaders/tree_shadow.vert.qsb", ":/shaders/photo_shadow.frag.qsb", &treeLayout, m_Srbs[SRB_SHADOW_TREE].get(), m_ShadowRp.get(), 1, true, 2, 2.5f);
}

// ---------------------------------------------------------------------------------------------------- per frame

bool PhotoRenderer::Prepare(QRhi* rhi, QRhiResourceUpdateBatch* rub, QRhiRenderPassDescriptor* rp, int sampleCount, const Frame& f) {
    if (rhi != m_Rhi) { ReleaseResources(); m_Rhi = rhi; }
    if (!m_TexStarted) {   // Make the textures in the background the first time the view is used
        m_TexStarted = true;
        m_TexThread = std::thread([this] {
            auto set = MakeTextures();
            std::lock_guard<std::mutex> lk(m_TexMutex);
            m_TexReady = std::move(set);
        });
    }
    if (!m_TexUploaded) {
        bool ready;
        { std::lock_guard<std::mutex> lk(m_TexMutex); ready = m_TexReady != nullptr; }
        if (!ready) return false;
        if (m_TexThread.joinable()) m_TexThread.join();
        if (!m_Sampler) {
            m_Sampler.reset(rhi->newSampler(QRhiSampler::Linear, QRhiSampler::Linear, QRhiSampler::Linear, QRhiSampler::Repeat, QRhiSampler::Repeat));
            m_Sampler->create();
            m_NearestSampler.reset(rhi->newSampler(QRhiSampler::Nearest, QRhiSampler::Nearest, QRhiSampler::None, QRhiSampler::ClampToEdge, QRhiSampler::ClampToEdge));
            m_NearestSampler->create();
        }
        UploadTextures(rhi, rub);
        if (!m_TexUploaded) return false;
    }
    if (!f.source || !f.globals || !f.buildingStatus) return false;
    StartWorkers();
    m_FrameNo++;
    m_Clock = f.animTime;

    if (!m_PhotoUbo) {
        m_PhotoUbo.reset(rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, sizeof(PhotoGlobals)));
        m_PhotoUbo->create();
        CreateShadowTarget(rhi);
        const render::TreeModels& tm = render::GetTreeModels();
        m_TreeModelVbuf.reset(rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::VertexBuffer, quint32(tm.vertices.size() * sizeof(render::PhotoVertex))));
        m_TreeModelVbuf->create();
        m_TreeModelIbuf.reset(rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::IndexBuffer, quint32(tm.indices.size() * sizeof(quint32))));
        m_TreeModelIbuf->create();
        rub->uploadStaticBuffer(m_TreeModelVbuf.get(), tm.vertices.data());
        rub->uploadStaticBuffer(m_TreeModelIbuf.get(), tm.indices.data());
    }
    // A new world: drop its chunks, upload its land-use texture and water.
    if (f.source != m_Source) {
        StopWorkers();
        m_Chunks.clear(); m_Visible.clear(); m_Covered.clear(); m_Pending.clear(); m_DoneChunks.clear();
        m_DoneFort.reset(); m_FortBusy = false; m_FortStatus.reset(); m_FortIndices = 0; m_FortVbuf.reset(); m_FortIbuf.reset();
        m_TreeEyeX = m_TreeEyeY = 1e9f;
        m_Source = f.source;
        StartWorkers();
        const render::PhotoSource& s = *m_Source;
        if (s.landTexSize > 0) {
            m_LandType.reset(rhi->newTexture(QRhiTexture::RGBA8, QSize(s.landTexSize, s.landTexSize)));
            m_LandType->create();
            rub->uploadTexture(m_LandType.get(), QRhiTextureUploadDescription({ 0, 0, QRhiTextureSubresourceUploadDescription(s.landTex.data(), quint32(s.landTex.size())) }));
        }
        m_WaterIndices = 0;
        if (!s.water.empty()) {
            m_WaterVbuf.reset(rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::VertexBuffer, quint32(s.water.vertices.size() * sizeof(render::PhotoVertex))));
            m_WaterVbuf->create();
            m_WaterIbuf.reset(rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::IndexBuffer, quint32(s.water.indices.size() * sizeof(quint32))));
            m_WaterIbuf->create();
            rub->uploadStaticBuffer(m_WaterVbuf.get(), s.water.vertices.data());
            rub->uploadStaticBuffer(m_WaterIbuf.get(), s.water.indices.data());
            m_WaterIndices = quint32(s.water.indices.size());
        }
        m_BoundGlobals = nullptr;
    }
    if (!m_LandType) {
        static const quint8 grass[4] = { 3, 128, 0, 0 };
        m_LandType.reset(rhi->newTexture(QRhiTexture::RGBA8, QSize(1, 1)));
        m_LandType->create();
        rub->uploadTexture(m_LandType.get(), QRhiTextureUploadDescription({ 0, 0, QRhiTextureSubresourceUploadDescription(grass, 4) }));
    }
    RebuildBindings(rhi, f.globals, f.buildingStatus);
    if (!m_SkyPipe || m_RpDesc != rp || m_SampleCount != sampleCount) CreatePipelines(rhi, rp, sampleCount);

    m_Eye = f.view->eye;
    m_ViewProj = f.view->viewProj;
    UpdateChunks(rhi, rub, f);
    UpdateFortifications(rhi, rub, f);
    UpdateTrees(rhi, rub, f);
    UpdateShadowMatrix(rhi, f);

    // ---- Uniforms
    PhotoGlobals g{};
    std::memcpy(g.shadowMat, m_ShadowMat.constData(), sizeof g.shadowMat);
    std::memcpy(g.lightViewProj, m_LightViewProj.constData(), sizeof g.lightViewProj);
    const QMatrix4x4 inv = f.view->viewProj.inverted();
    std::memcpy(g.invViewProj, inv.constData(), sizeof g.invViewProj);
    const RenderSnapshot* snap = f.snapshot;
    const float alt = f.alwaysDay ? 50.0f : (snap ? snap->SunAltitudeDeg : 45.0f);
    const float day = std::clamp((alt + 6.0f) / 12.0f, 0.0f, 1.0f);
    float cloud = 0.2f, rain = 0.0f, wet = 0.0f;
    if (snap) {
        const WeatherState& w = snap->Weather;
        wet = (float)std::clamp(w.Wetness, 0.0, 1.0);
        cloud = 0.12f + 0.35f * (float)((w.DayOfYear * 2654435761u >> 8) % 1000) / 1000.0f;
        if (w.TodayRainMM > 0) cloud = std::max(cloud, 0.55f);
        if (w.Raining) { cloud = 0.9f; rain = std::clamp(0.4f + (float)w.RainRateMMPerHour / 4.0f, 0.0f, 1.0f); }
    }
    g.photo[0] = m_ShadowsOn ? 1.0f : 0.0f; g.photo[1] = 1.0f / std::max(1, m_ShadowSize); g.photo[2] = f.animTime; g.photo[3] = wet;
    for (int i = 0; i < 3; ++i) {
        g.skyHorizon[i] = std::min(1.0f, f.sky[i] * 1.03f);
        static const float zen[3] = { 0.50f, 0.66f, 1.0f };
        g.skyZenith[i] = std::min(1.0f, f.sky[i] * zen[i]);
        g.sunColor[i] = f.sun[i] * 3.0f * (1.0f - 0.78f * cloud);
        static const float amb[3] = { 0.26f, 0.30f, 0.37f };
        g.ambient[i] = f.amb[i] * amb[i] * (1.0f + 0.5f * cloud);
    }
    if (cloud > 0.5f) for (int i = 0; i < 3; ++i) {   // Overcast: a grey, flatter sky
        const float grey = (g.skyHorizon[0] + g.skyHorizon[1] + g.skyHorizon[2]) / 3.0f;
        const float t = (cloud - 0.5f) * 1.6f;
        g.skyHorizon[i] += (grey * 0.95f - g.skyHorizon[i]) * t;
        g.skyZenith[i] += (grey * 0.8f - g.skyZenith[i]) * t;
    }
    g.sunColor[3] = cloud;
    g.ambient[3] = 1.0f + 1.6f * (1.0f - day);   // Exposure: eyes adapt at night
    g.detail[0] = m_DetailRadius + std::hypot(m_Eye.x() - m_CenterX, m_Eye.y() - m_CenterY);
    g.detail[1] = rain; g.detail[2] = 1.0f - day; g.detail[3] = m_ShadowReach;
    for (int m = 0; m < render::PM_COUNT && m < 32; ++m) g.tiles[m] = render::PhotoMaterialTileMeters(m);
    rub->updateDynamicBuffer(m_PhotoUbo.get(), 0, sizeof g, &g);
    return true;
}

void PhotoRenderer::UpdateChunks(QRhi* rhi, QRhiResourceUpdateBatch* rub, const Frame& f) {
    const render::PhotoSource& src = *m_Source;
    const OrbitCamera& cam = *f.camera;
    const ViewSetup& v = *f.view;
    if (cam.street) {
        const float yaw = qDegreesToRadians(cam.yawDeg);
        m_CenterX = v.eye.x() + std::sin(yaw) * 450.0f; m_CenterY = v.eye.y() + std::cos(yaw) * 450.0f;
        m_DetailRadius = 1300.0f;
    } else {
        const float halfW = cam.distance * std::tan(qDegreesToRadians(cam.fovDeg) * 0.5f) * v.size.width() / float(std::max(1, v.size.height()));
        m_CenterX = cam.targetX; m_CenterY = cam.targetY;
        m_DetailRadius = std::clamp(halfW * 1.25f + 500.0f, 1100.0f, 2600.0f);
    }
    // Wanted chunks, nearest first
    std::vector<std::pair<float, int>> wanted;
    const int G = src.chunkGrid;
    for (int cy = 0; cy < G; ++cy)
        for (int cx = 0; cx < G; ++cx) {
            render::Chunk sq;
            sq.minX = -src.radius + cx * render::kChunkMeters; sq.maxX = sq.minX + render::kChunkMeters;
            sq.minY = -src.radius + cy * render::kChunkMeters; sq.maxY = sq.minY + render::kChunkMeters;
            const float d = Dist2D(m_CenterX, m_CenterY, sq);
            if (d <= m_DetailRadius) wanted.push_back({ d, cy * G + cx });
        }
    std::sort(wanted.begin(), wanted.end());
    auto isWanted = [&](int idx) { for (const auto& w : wanted) if (w.second == idx) return true; return false; };
    for (const auto& w : wanted) {
        if ((int)m_Pending.size() >= kMaxPending) break;
        if (m_Chunks.count(w.second) || std::find(m_Pending.begin(), m_Pending.end(), w.second) != m_Pending.end()) continue;
        Request(w.second);
    }
    // Finished chunks: upload a few per frame, nearest first
    std::vector<std::pair<std::shared_ptr<const render::PhotoSource>, render::PhotoChunk>> done;
    {
        std::lock_guard<std::mutex> lk(m_JobMutex);
        done.swap(m_DoneChunks);
    }
    std::vector<std::pair<std::shared_ptr<const render::PhotoSource>, render::PhotoChunk>> later;
    int uploads = 0;
    for (auto& d : done) {
        render::PhotoChunk& c = d.second;
        if (d.first != m_Source) continue;
        if (!isWanted(c.index)) { m_Pending.erase(std::remove(m_Pending.begin(), m_Pending.end(), c.index), m_Pending.end()); continue; }
        if (uploads >= kUploadsPerFrame) { later.push_back(std::move(d)); continue; }
        m_Pending.erase(std::remove(m_Pending.begin(), m_Pending.end(), c.index), m_Pending.end());
        GpuChunk g;
        if (!c.solid.empty()) {
            g.vbuf.reset(rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::VertexBuffer, quint32(c.solid.vertices.size() * sizeof(render::PhotoVertex))));
            g.vbuf->create();
            g.ibuf.reset(rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::IndexBuffer, quint32(c.solid.indices.size() * sizeof(quint32))));
            g.ibuf->create();
            rub->uploadStaticBuffer(g.vbuf.get(), c.solid.vertices.data());
            rub->uploadStaticBuffer(g.ibuf.get(), c.solid.indices.data());
            g.indexCount = quint32(c.solid.indices.size());
        }
        if (!c.trees.empty()) {
            g.treeBuf.reset(rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::VertexBuffer, quint32(c.trees.size() * sizeof(render::TreeInstance))));
            g.treeBuf->create();
            rub->uploadStaticBuffer(g.treeBuf.get(), c.trees.data());
        }
        std::memcpy(g.treeFirst, c.treeFirst, sizeof g.treeFirst);
        std::memcpy(g.treeCount, c.treeCount, sizeof g.treeCount);
        g.trees = std::move(c.trees);
        g.box.minX = c.minX; g.box.minY = c.minY; g.box.minZ = c.minZ; g.box.maxX = c.maxX; g.box.maxY = c.maxY; g.box.maxZ = c.maxZ;
        g.lastUsed = m_FrameNo;
        m_Chunks[c.index] = std::move(g);
        ++uploads;
    }
    if (!later.empty()) {
        std::lock_guard<std::mutex> lk(m_JobMutex);
        for (auto& l : later) m_DoneChunks.push_back(std::move(l));
    }
    // Drop chunks far outside the wanted area, and the least recently used beyond the cap
    for (auto it = m_Chunks.begin(); it != m_Chunks.end();) {
        if (!isWanted(it->first) && Dist2D(m_CenterX, m_CenterY, it->second.box) > m_DetailRadius + 900.0f) it = m_Chunks.erase(it);
        else ++it;
    }
    while ((int)m_Chunks.size() > kMaxChunks) {
        auto oldest = m_Chunks.end();
        for (auto it = m_Chunks.begin(); it != m_Chunks.end(); ++it)
            if (!isWanted(it->first) && (oldest == m_Chunks.end() || it->second.lastUsed < oldest->second.lastUsed)) oldest = it;
        if (oldest == m_Chunks.end()) break;
        m_Chunks.erase(oldest);
    }
    // In view this frame
    const Frustum frustum(v.viewProj);
    m_Visible.clear();
    m_Covered.assign(size_t(G * G), 0);
    for (auto& [idx, c] : m_Chunks) {
        if (!isWanted(idx)) continue;
        m_Covered[size_t(idx)] = 1;
        c.lastUsed = m_FrameNo;
        if (frustum.Intersects(c.box)) m_Visible.push_back(idx);
    }
    std::sort(m_Visible.begin(), m_Visible.end());
}

void PhotoRenderer::UpdateFortifications(QRhi* rhi, QRhiResourceUpdateBatch* rub, const Frame& f) {
    std::shared_ptr<render::PhotoMesh> done;
    {
        std::lock_guard<std::mutex> lk(m_JobMutex);
        if (m_DoneFort) {
            if (m_DoneFortSource == m_Source) done = m_DoneFort;
            m_DoneFort.reset();
            m_FortBusy = false;
        }
    }
    if (done) {
        m_FortIndices = 0;
        if (!done->empty()) {
            m_FortVbuf.reset(rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::VertexBuffer, quint32(done->vertices.size() * sizeof(render::PhotoVertex))));
            m_FortVbuf->create();
            m_FortIbuf.reset(rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::IndexBuffer, quint32(done->indices.size() * sizeof(quint32))));
            m_FortIbuf->create();
            rub->uploadStaticBuffer(m_FortVbuf.get(), done->vertices.data());
            rub->uploadStaticBuffer(m_FortIbuf.get(), done->indices.data());
            m_FortIndices = quint32(done->indices.size());
        }
    }
    const RenderSnapshot* snap = f.snapshot;
    if (!snap || !snap->BuildingStatus || m_FortBusy) return;
    const bool moved = std::hypot(m_CenterX - m_FortX, m_CenterY - m_FortY) > 300.0f;
    const bool changed = snap->BuildingStatus != m_FortStatus && m_Clock - m_FortTime > 1.5;
    if (!moved && !changed && m_FortStatus) return;
    Job j;
    j.fort = true; j.source = m_Source; j.status = snap->BuildingStatus;
    j.cx = m_CenterX; j.cy = m_CenterY; j.radius = m_DetailRadius + 300.0f;
    m_FortStatus = snap->BuildingStatus; m_FortX = m_CenterX; m_FortY = m_CenterY; m_FortTime = m_Clock;
    m_FortBusy = true;
    {
        std::lock_guard<std::mutex> lk(m_JobMutex);
        m_Jobs.push_front(std::move(j));
    }
    m_JobCv.notify_one();
}

void PhotoRenderer::UpdateTrees(QRhi* rhi, QRhiResourceUpdateBatch* rub, const Frame& f) {
    (void)f;
    size_t sig = m_Visible.size();
    for (int i : m_Visible) sig = sig * 1000003u + (size_t)i;
    const float ex = m_Eye.x(), ey = m_Eye.y();
    if (sig == m_TreeChunkSig && std::hypot(ex - m_TreeEyeX, ey - m_TreeEyeY) < 20.0f) return;
    m_TreeChunkSig = sig; m_TreeEyeX = ex; m_TreeEyeY = ey;
    for (auto& l : m_NearTrees.lod) for (auto& s : l) s.clear();
    m_FarTreeChunks.clear();
    for (int idx : m_Visible) {
        const GpuChunk& c = m_Chunks[idx];
        if (c.trees.empty()) continue;
        if (Dist2D(ex, ey, c.box) > kTreeNear) { m_FarTreeChunks.push_back(idx); continue; }
        for (const render::TreeInstance& t : c.trees) {
            const float d = std::hypot(t.x - ex, t.y - ey);
            m_NearTrees.lod[d < kTreeNear ? 0 : 1][(int)t.species].push_back(t);
        }
    }
    std::vector<render::TreeInstance> all;
    for (int l = 0; l < 2; ++l)
        for (int s = 0; s < render::TREE_SPECIES_COUNT; ++s) {
            m_NearFirst[l][s] = quint32(all.size());
            m_NearCount[l][s] = quint32(m_NearTrees.lod[l][s].size());
            all.insert(all.end(), m_NearTrees.lod[l][s].begin(), m_NearTrees.lod[l][s].end());
        }
    if (all.empty()) return;
    if (all.size() > m_NearTreeCapacity || !m_NearTreeBuf) {
        m_NearTreeCapacity = quint32(all.size() * 3 / 2 + 1024);
        m_NearTreeBuf.reset(rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::VertexBuffer, m_NearTreeCapacity * sizeof(render::TreeInstance)));
        m_NearTreeBuf->create();
    }
    rub->updateDynamicBuffer(m_NearTreeBuf.get(), 0, quint32(all.size() * sizeof(render::TreeInstance)), all.data());
}

void PhotoRenderer::UpdateShadowMatrix(QRhi* rhi, const Frame& f) {
    const OrbitCamera& cam = *f.camera;
    const ViewSetup& v = *f.view;
    QVector3D L = f.lightDir.normalized();
    if (L.z() < 0.17f) { L.setZ(0.17f); L.normalize(); }
    QVector3D c;
    if (cam.street) {
        m_ShadowReach = 160.0f;
        const float yaw = qDegreesToRadians(cam.yawDeg);
        c = QVector3D(v.eye.x() + std::sin(yaw) * 100.0f, v.eye.y() + std::cos(yaw) * 100.0f, v.eye.z() - cam.eyeHeight);
    } else {
        m_ShadowReach = std::clamp(cam.distance * 0.75f, 120.0f, 900.0f);
        c = v.target;
    }
    const float S = m_ShadowReach;
    QMatrix4x4 view;
    view.lookAt(c + L * 3000.0f, c, std::abs(L.z()) < 0.99f ? QVector3D(0, 0, 1) : QVector3D(0, 1, 0));
    QMatrix4x4 ortho;
    ortho.ortho(-S, S, -S, S, 100.0f, 6000.0f);
    QMatrix4x4 vp = ortho * view;
    // Snap to whole texels so shadow edges don't crawl as the camera moves
    const QVector4D o = vp * QVector4D(0, 0, 0, 1);
    const float half = m_ShadowSize * 0.5f;
    const float tx = o.x() * half, ty = o.y() * half;
    QMatrix4x4 snap;
    snap.translate((std::round(tx) - tx) / half, (std::round(ty) - ty) / half, 0);
    vp = snap * vp;
    m_LightViewProj = rhi->clipSpaceCorrMatrix() * vp;
    const float s = (rhi->isYUpInNDC() && !rhi->isYUpInFramebuffer()) ? -1.0f : 1.0f;
    QMatrix4x4 bias(0.5f, 0, 0, 0.5f,
                    0, 0.5f * s, 0, 0.5f,
                    0, 0, 1, 0,
                    0, 0, 0, 1);
    m_ShadowMat = bias * m_LightViewProj;
    m_ShadowsOn = true;
}

// ---------------------------------------------------------------------------------------------------- drawing

QRhiResourceUpdateBatch* PhotoRenderer::RenderShadows(QRhiCommandBuffer* cb, QRhiResourceUpdateBatch* rub) {
    if (!m_ShadowRt) return rub;
    cb->beginPass(m_ShadowRt.get(), QColor(0, 0, 0, 0), { 1.0f, 0 }, rub);
    cb->setViewport({ 0, 0, float(m_ShadowSize), float(m_ShadowSize) });
    const float cx = m_CenterX, cy = m_CenterY;
    (void)cx; (void)cy;
    // Everything within reach of the shadow box (a little beyond it, for long shadows)
    render::Chunk box;
    const QVector4D c = m_LightViewProj.inverted() * QVector4D(0, 0, 0.5f, 1);
    const float reach = m_ShadowReach * 1.6f + 200.0f;
    box.minX = c.x() / c.w() - reach; box.maxX = c.x() / c.w() + reach;
    box.minY = c.y() / c.w() - reach; box.maxY = c.y() / c.w() + reach;
    cb->setGraphicsPipeline(m_ShadowMeshPipe.get());
    cb->setShaderResources();
    for (auto& [idx, ch] : m_Chunks) {
        if (!ch.indexCount || ch.box.maxX < box.minX || ch.box.minX > box.maxX || ch.box.maxY < box.minY || ch.box.minY > box.maxY) continue;
        const QRhiCommandBuffer::VertexInput vin(ch.vbuf.get(), 0);
        cb->setVertexInput(0, 1, &vin, ch.ibuf.get(), 0, QRhiCommandBuffer::IndexUInt32);
        cb->drawIndexed(ch.indexCount);
    }
    if (m_FortIndices) {
        const QRhiCommandBuffer::VertexInput vin(m_FortVbuf.get(), 0);
        cb->setVertexInput(0, 1, &vin, m_FortIbuf.get(), 0, QRhiCommandBuffer::IndexUInt32);
        cb->drawIndexed(m_FortIndices);
    }
    DrawTrees(cb, m_ShadowTreePipe.get(), nullptr, true);
    cb->endPass();
    return nullptr;
}

void PhotoRenderer::DrawSky(QRhiCommandBuffer* cb) {
    m_Triangles = 0;
    cb->setGraphicsPipeline(m_SkyPipe.get());
    cb->setShaderResources();
    cb->draw(3);
}

void PhotoRenderer::DrawTerrain(QRhiCommandBuffer* cb, QRhiBuffer* vbuf, QRhiBuffer* ibuf, const std::vector<render::Chunk>& chunks) {
    if (!vbuf || !ibuf) return;
    cb->setGraphicsPipeline(m_TerrainPipe.get());
    cb->setShaderResources();
    const QRhiCommandBuffer::VertexInput vin(vbuf, 0);
    cb->setVertexInput(0, 1, &vin, ibuf, 0, QRhiCommandBuffer::IndexUInt32);
    const Frustum frustum(m_ViewProj);
    quint32 runStart = 0, runCount = 0;
    auto flush = [&] { if (runCount) { cb->drawIndexed(runCount, 1, runStart); m_Triangles += runCount / 3; runCount = 0; } };
    for (const render::Chunk& c : chunks) {
        const bool visible = frustum.Intersects(c);
        if (visible && runCount && runStart + runCount == c.firstIndex) { runCount += c.indexCount; continue; }
        flush();
        if (visible) { runStart = c.firstIndex; runCount = c.indexCount; }
    }
    flush();
}

void PhotoRenderer::DrawTrees(QRhiCommandBuffer* cb, QRhiGraphicsPipeline* pipe, QRhiShaderResourceBindings* srb, bool shadow) {
    const render::TreeModels& tm = render::GetTreeModels();
    bool bound = false;
    auto bind = [&] { if (!bound) { cb->setGraphicsPipeline(pipe); cb->setShaderResources(srb); bound = true; } };
    for (int l = 0; l < 2; ++l)
        for (int s = 0; s < render::TREE_SPECIES_COUNT; ++s) {
            if (!m_NearCount[l][s] || !m_NearTreeBuf) continue;
            bind();
            const QRhiCommandBuffer::VertexInput vins[] = { { m_TreeModelVbuf.get(), 0 }, { m_NearTreeBuf.get(), quint32(m_NearFirst[l][s] * sizeof(render::TreeInstance)) } };
            cb->setVertexInput(0, 2, vins, m_TreeModelIbuf.get(), 0, QRhiCommandBuffer::IndexUInt32);
            cb->drawIndexed(tm.lod[l][s].indexCount, m_NearCount[l][s], tm.lod[l][s].firstIndex);
            if (!shadow) m_Triangles += quint64(tm.lod[l][s].indexCount / 3) * m_NearCount[l][s];
        }
    for (int idx : m_FarTreeChunks) {
        auto it = m_Chunks.find(idx);
        if (it == m_Chunks.end() || !it->second.treeBuf) continue;
        const GpuChunk& c = it->second;
        if (shadow && Dist2D(m_Eye.x(), m_Eye.y(), c.box) > m_ShadowReach * 2.0f) continue;
        for (int s = 0; s < render::TREE_SPECIES_COUNT; ++s) {
            if (!c.treeCount[s]) continue;
            bind();
            const QRhiCommandBuffer::VertexInput vins[] = { { m_TreeModelVbuf.get(), 0 }, { c.treeBuf.get(), quint32(c.treeFirst[s] * sizeof(render::TreeInstance)) } };
            cb->setVertexInput(0, 2, vins, m_TreeModelIbuf.get(), 0, QRhiCommandBuffer::IndexUInt32);
            cb->drawIndexed(tm.lod[1][s].indexCount, c.treeCount[s], tm.lod[1][s].firstIndex);
            if (!shadow) m_Triangles += quint64(tm.lod[1][s].indexCount / 3) * c.treeCount[s];
        }
    }
}

void PhotoRenderer::DrawWorld(QRhiCommandBuffer* cb) {
    cb->setGraphicsPipeline(m_MeshPipe.get());
    cb->setShaderResources();
    for (int idx : m_Visible) {
        const GpuChunk& c = m_Chunks[idx];
        if (!c.indexCount) continue;
        const QRhiCommandBuffer::VertexInput vin(c.vbuf.get(), 0);
        cb->setVertexInput(0, 1, &vin, c.ibuf.get(), 0, QRhiCommandBuffer::IndexUInt32);
        cb->drawIndexed(c.indexCount);
        m_Triangles += c.indexCount / 3;
    }
    if (m_FortIndices) {
        const QRhiCommandBuffer::VertexInput vin(m_FortVbuf.get(), 0);
        cb->setVertexInput(0, 1, &vin, m_FortIbuf.get(), 0, QRhiCommandBuffer::IndexUInt32);
        cb->drawIndexed(m_FortIndices);
        m_Triangles += m_FortIndices / 3;
    }
    if (m_WaterIndices) {
        cb->setGraphicsPipeline(m_WaterPipe.get());
        cb->setShaderResources();
        const QRhiCommandBuffer::VertexInput vin(m_WaterVbuf.get(), 0);
        cb->setVertexInput(0, 1, &vin, m_WaterIbuf.get(), 0, QRhiCommandBuffer::IndexUInt32);
        cb->drawIndexed(m_WaterIndices);
        m_Triangles += m_WaterIndices / 3;
    }
    DrawTrees(cb, m_TreePipe.get(), nullptr, false);
}
