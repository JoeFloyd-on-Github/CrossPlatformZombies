#pragma once
// The photo-realistic view (View > Photo-realistic World), drawn by MapRenderer on the render thread with Qt RHI.
//
// Owns the material texture arrays (render/PhotoTextures: generated on a worker thread the first time the view is
// turned on, or loaded from PNGs), streams the 1 km chunks of procedural world round the camera (render/PhotoWorld,
// built on worker threads and uploaded a couple per frame), rebuilds the barricades when building status changes,
// renders the sun's shadow map, and draws the sky, ground, water, buildings, roads and trees. People, zombies and
// things on the ground are still drawn by MapRenderer on top.
#include <QMatrix4x4>
#include <QString>
#include <rhi/qrhi.h>

#include <atomic>
#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <vector>

#include "PhotoWorld.h"
#include "SimTypes.h"
#include "ViewMath.h"

class PhotoRenderer {
public:
    PhotoRenderer();
    ~PhotoRenderer();

    // Everything the frame needs from MapRenderer.
    struct Frame {
        const ViewSetup* view = nullptr;
        const OrbitCamera* camera = nullptr;
        std::shared_ptr<const render::PhotoSource> source;
        const RenderSnapshot* snapshot = nullptr;
        QRhiBuffer* globals = nullptr;          // MapRenderer's Globals uniform buffer (binding 0)
        QRhiTexture* buildingStatus = nullptr;  // MapRenderer's status texture
        QVector3D lightDir{ 0, 0, 1 };          // Towards the sun (or moon)
        float sun[3]{ 1, 1, 1 }, amb[3]{ 1, 1, 1 }, sky[3]{ 0.7f, 0.8f, 0.9f };
        float animTime = 0;
        float fogDistance = 4000;
        bool alwaysDay = false;                 // Draw as daytime whatever the simulated hour
    };

    void ReleaseResources();                 // The QRhi changed or is going away
    // Uploads finished work and prepares this frame. False while the textures are still being made (draw the classic view).
    bool Prepare(QRhi* rhi, QRhiResourceUpdateBatch* rub, QRhiRenderPassDescriptor* rp, int sampleCount, const Frame& f);
    // The shadow pass, begun with rub when there is one; returns the batch still to submit (null once used).
    QRhiResourceUpdateBatch* RenderShadows(QRhiCommandBuffer* cb, QRhiResourceUpdateBatch* rub);
    void DrawSky(QRhiCommandBuffer* cb);
    // The ground: MapRenderer's terrain mesh (render::Vertex layout).
    void DrawTerrain(QRhiCommandBuffer* cb, QRhiBuffer* vbuf, QRhiBuffer* ibuf, const std::vector<render::Chunk>& chunks);
    void DrawWorld(QRhiCommandBuffer* cb);                 // Chunks, barricades, water, trees
    QRhiGraphicsPipeline* FarBuildingPipeline() const { return m_FarPipe.get(); }   // Classic blocks beyond the detail
    // Whether the classic mesh's 1 km chunk with this bounding box is replaced by a loaded photo chunk.
    bool Covers(const render::Chunk& classic) const;
    quint64 DrawnTriangles() const { return m_Triangles; }
    QString Stats() const;

    // Writes every generated material as <name>_albedo.png and <name>_surface.png into dir. Returns how many files.
    static int WriteTextureFiles(const QString& dir, QString* error = nullptr);

private:
    struct GpuChunk {
        std::unique_ptr<QRhiBuffer> vbuf, ibuf, treeBuf;
        quint32 indexCount = 0;
        std::vector<render::TreeInstance> trees;
        quint32 treeFirst[render::TREE_SPECIES_COUNT] = {}, treeCount[render::TREE_SPECIES_COUNT] = {};
        render::Chunk box;
        quint64 lastUsed = 0;
    };
    struct TreeList { std::vector<render::TreeInstance> lod[2][render::TREE_SPECIES_COUNT]; };

    void CreatePipelines(QRhi* rhi, QRhiRenderPassDescriptor* rp, int sampleCount);
    void CreateShadowTarget(QRhi* rhi);
    void RebuildBindings(QRhi* rhi, QRhiBuffer* globals, QRhiTexture* status);
    void UploadTextures(QRhi* rhi, QRhiResourceUpdateBatch* rub);
    void StartWorkers();
    void StopWorkers();
    void Request(int chunk);
    void UpdateChunks(QRhi* rhi, QRhiResourceUpdateBatch* rub, const Frame& f);
    void UpdateFortifications(QRhi* rhi, QRhiResourceUpdateBatch* rub, const Frame& f);
    void UpdateTrees(QRhi* rhi, QRhiResourceUpdateBatch* rub, const Frame& f);
    void UpdateShadowMatrix(QRhi* rhi, const Frame& f);
    void DrawTrees(QRhiCommandBuffer* cb, QRhiGraphicsPipeline* pipe, QRhiShaderResourceBindings* srb, bool shadow);

    QRhi* m_Rhi = nullptr;
    QRhiRenderPassDescriptor* m_RpDesc = nullptr;
    int m_SampleCount = 0;

    // Textures (generated off the render thread)
    std::thread m_TexThread;
    std::mutex m_TexMutex;
    std::shared_ptr<render::PhotoTextureSet> m_TexReady;   // Made, not yet uploaded
    bool m_TexStarted = false, m_TexUploaded = false;
    std::unique_ptr<QRhiTexture> m_Albedo, m_Surface, m_LandType, m_Shadow, m_DummyShadow;
    std::unique_ptr<QRhiSampler> m_Sampler, m_NearestSampler, m_ShadowSampler;
    std::unique_ptr<QRhiTextureRenderTarget> m_ShadowRt;
    std::unique_ptr<QRhiRenderPassDescriptor> m_ShadowRp;
    std::unique_ptr<QRhiBuffer> m_PhotoUbo, m_TreeModelVbuf, m_TreeModelIbuf, m_WaterVbuf, m_WaterIbuf, m_FortVbuf, m_FortIbuf, m_NearTreeBuf;
    quint32 m_WaterIndices = 0, m_FortIndices = 0, m_NearTreeCapacity = 0;
    // One binding set per pipeline, all alike (the shadow ones without the shadow map and land use): D3D11 resolves a
    // set's registers against the pipeline it is first bound with, and doesn't redo it when the same set is bound again.
    enum SrbKind { SRB_SKY, SRB_TERRAIN, SRB_MESH, SRB_WATER, SRB_TREE, SRB_FAR, SRB_SHADOW_MESH, SRB_SHADOW_TREE, SRB_COUNT };
    std::unique_ptr<QRhiShaderResourceBindings> m_Srbs[SRB_COUNT];
    std::unique_ptr<QRhiGraphicsPipeline> m_SkyPipe, m_TerrainPipe, m_MeshPipe, m_WaterPipe, m_TreePipe, m_FarPipe, m_ShadowMeshPipe, m_ShadowTreePipe;
    QRhiBuffer* m_BoundGlobals = nullptr;
    QRhiTexture* m_BoundStatus = nullptr;
    int m_ShadowSize = 0;
    bool m_ShadowsOn = false;

    // Streaming
    std::shared_ptr<const render::PhotoSource> m_Source;
    std::unordered_map<int, GpuChunk> m_Chunks;
    std::vector<int> m_Visible;                     // Chunks drawn this frame
    std::vector<char> m_Covered;                    // Per chunk index: loaded and within the detailed area
    struct Job { int chunk = -1; bool fort = false; std::shared_ptr<const render::PhotoSource> source;
                 std::shared_ptr<const std::vector<unsigned char>> status; float cx = 0, cy = 0, radius = 0; };
    std::vector<std::thread> m_Workers;
    std::mutex m_JobMutex;
    std::condition_variable m_JobCv;
    std::deque<Job> m_Jobs;
    std::vector<std::pair<std::shared_ptr<const render::PhotoSource>, render::PhotoChunk>> m_DoneChunks;
    std::shared_ptr<render::PhotoMesh> m_DoneFort;
    std::shared_ptr<const render::PhotoSource> m_DoneFortSource;
    std::vector<int> m_Pending;
    bool m_Stop = false, m_FortBusy = false;
    std::shared_ptr<const std::vector<unsigned char>> m_FortStatus;
    float m_FortX = 1e9f, m_FortY = 1e9f;
    double m_FortTime = -10;
    quint64 m_FrameNo = 0;
    float m_DetailRadius = 1500, m_CenterX = 0, m_CenterY = 0;

    // Trees near the camera (per-tree level of detail), rebuilt when the camera moves
    TreeList m_NearTrees;
    quint32 m_NearFirst[2][render::TREE_SPECIES_COUNT] = {}, m_NearCount[2][render::TREE_SPECIES_COUNT] = {};
    float m_TreeEyeX = 1e9f, m_TreeEyeY = 1e9f;
    size_t m_TreeChunkSig = 0;
    std::vector<int> m_FarTreeChunks;               // Chunks whose trees are all far: drawn whole from their own buffers
    QVector3D m_Eye;
    QMatrix4x4 m_ViewProj;

    QMatrix4x4 m_LightViewProj, m_ShadowMat;
    float m_ShadowReach = 300;
    quint64 m_Triangles = 0;
    double m_Clock = 0;
};
