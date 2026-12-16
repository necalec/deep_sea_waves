#pragma once


#include "icosphereitem.h"

#include <QElapsedTimer>
#include <QPointer>

#include <rhi/qrhi.h>

#include <cstdint>
#include <deque>
#include <limits>
#include <memory>
#include <vector>

class IcosphereItemRenderer final : public QQuickRhiItemRenderer
{
public:
    void initialize(QRhiCommandBuffer *commandBuffer) override;
    void synchronize(QQuickRhiItem *item) override;
    void render(QRhiCommandBuffer *commandBuffer) override;

private:
    struct GpuStreamChunk
    {
        std::unique_ptr<QRhiBuffer> vertexBuffer;
        std::unique_ptr<QRhiBuffer> indexBuffer;
        quint32 vertexByteSize = 0;
        quint32 indexCount = 0;
        quint32 firstCell = 0;
        std::uint64_t readyGeneration = 0;
    };

    void resetResources();
    void createPipeline();
    void createWavePipeline();
    void buildPlaceholderGeometry();
    void buildGraticuleGeometry();

    QRhi *rhi_ = nullptr;
    int sampleCount_ = 1;
    QRhiTexture::Format textureFormat_ = QRhiTexture::RGBA8;
    std::unique_ptr<QRhiBuffer> vertexBuffer_;
    std::unique_ptr<QRhiBuffer> indexBuffer_;
    std::unique_ptr<QRhiBuffer> pendingVertexBuffer_;
    std::unique_ptr<QRhiBuffer> pendingIndexBuffer_;
    std::unique_ptr<QRhiBuffer> waveDisplayVertexBuffer_;
    std::unique_ptr<QRhiBuffer> waveDisplayIndexBuffer_;
    std::unique_ptr<QRhiBuffer> placeholderVertexBuffer_;
    std::unique_ptr<QRhiBuffer> placeholderIndexBuffer_;
    std::unique_ptr<QRhiBuffer> selectionVertexBuffer_;
    std::unique_ptr<QRhiBuffer> sourceBlockVertexBuffer_;
    std::unique_ptr<QRhiBuffer> graticuleVertexBuffer_;
    std::unique_ptr<QRhiBuffer> uniformBuffer_;
    std::unique_ptr<QRhiShaderResourceBindings> bindings_;
    std::unique_ptr<QRhiShaderResourceBindings> waveBindings_;
    std::unique_ptr<QRhiGraphicsPipeline> pipeline_;
    std::unique_ptr<QRhiGraphicsPipeline> selectionPipeline_;
    std::unique_ptr<QRhiGraphicsPipeline> wavePipeline_;
    std::unique_ptr<QRhiGraphicsPipeline> sourceBlockPipeline_;
    std::unique_ptr<QRhiGraphicsPipeline> gridPipeline_;
    std::unique_ptr<QRhiGraphicsPipeline> graticulePipeline_;
    std::vector<GpuStreamChunk> streamGpuChunks_;
    std::deque<std::shared_ptr<IcosphereItem::RenderChunk>> streamCpuChunks_;
    std::shared_ptr<const std::vector<IcosphereItem::RenderVertex>> vertices_;
    std::shared_ptr<const std::vector<std::uint32_t>> indices_;
    std::shared_ptr<const std::vector<IcosphereItem::RenderVertex>>
        waveDisplayVertices_;
    std::shared_ptr<const std::vector<std::uint32_t>> waveDisplayIndices_;
    std::shared_ptr<const std::vector<IcosphereItem::RenderVertex>>
        selectionVertices_;
    std::shared_ptr<const std::vector<IcosphereItem::RenderVertex>>
        sourceBlockVertices_;
    std::shared_ptr<const wavesim::Upload> waveSimulationUpload_;
    std::vector<IcosphereItem::RenderVertex> placeholderVertices_;
    std::vector<std::uint32_t> placeholderIndices_;
    std::vector<IcosphereItem::RenderVertex> graticuleVertices_;
    quint32 indexCount_ = 0;
    quint32 pendingIndexCount_ = 0;
    quint32 waveDisplayIndexCount_ = 0;
    quint32 placeholderIndexCount_ = 0;
    quint32 pendingTotalVertexBytes_ = 0;
    quint32 pendingTotalIndexBytes_ = 0;
    quint32 pendingVertexUploadBytes_ = 0;
    quint32 pendingIndexUploadBytes_ = 0;
    quint32 selectionVertexCount_ = 0;
    quint32 sourceBlockVertexCount_ = 0;
    qint64 pendingRevealDurationMs_ = 0;
    std::uint64_t meshRevision_ = 0;
    std::uint64_t selectionRevision_ = 0;
    std::uint64_t sourceBlockRevision_ = 0;
    std::uint64_t waveSimulationMeshRevision_ = 0;
    std::uint64_t waveSimulationResetRevision_ = 0;
    std::uint64_t waveSimulationControlRevision_ = 0;
    std::uint64_t waveSimulationParametersRevision_ =
        std::numeric_limits<std::uint64_t>::max();
    std::uint64_t mareographWaveRevision_ = 0;
    std::uint64_t waveResultRequestRevision_ = 0;
    std::uint64_t waveMaximumSnapshotRevision_ = 0;
    std::uint64_t streamGeneration_ = 0;
    std::uint64_t streamExpectedCells_ = 0;
    std::uint64_t streamUploadedCells_ = 0;
    std::uint64_t streamReadyNotifiedGeneration_ = 0;
    std::uint64_t streamReusedIndexChunks_ = 0;
    bool vertexBufferDirty_ = false;
    bool waveDisplayBufferDirty_ = false;
    bool pendingMeshUpload_ = false;
    bool pendingDataUploadComplete_ = false;
    bool streamBuildComplete_ = false;
    bool placeholderBufferDirty_ = true;
    bool selectionVertexBufferDirty_ = false;
    bool sourceBlockVertexBufferDirty_ = false;
    bool graticuleVertexBufferDirty_ = true;
    bool notifyGpuReady_ = false;
    bool waveVisualizationEnabled_ = false;
    bool interactionPaused_ = false;
    std::uint32_t waveDisplayChildLevelShift_ = 0;
    QElapsedTimer pendingRevealTimer_;
    QElapsedTimer waveStatusTimer_;
    QPointer<IcosphereItem> item_;
    QQuaternion orientation_;
    float zoom_ = 1.0f;
    IcosphereItem::GridMode gridMode_ = IcosphereItem::PolygonGrid;
    QVector3D waveSourceDirection_{1.0f, 0.0f, 0.0f};
    wavesim::WaveSimulationGpu waveSimulation_;
    QRhiTexture *boundWaveTexture_ = nullptr;
    double reportedWaveTimeSeconds_ = -1.0;
    float reportedWaveCurrentMaximumMeters_ = -1.0f;
    float reportedWaveHistoricalMaximumMeters_ = -1.0f;
    std::uint64_t waveHoverRequestRevision_ = 0;
    std::uint64_t reportedWaveHoverSampleRevision_ = 0;
    std::uint32_t reportedWaveHoverSampleCell_ =
        wavesim::WaveSimulationGpu::invalidDisplaySampleCell;
    wavesim::WaveSimulationGpu::DisplayField reportedWaveHoverSampleField_ =
        wavesim::WaveSimulationGpu::DisplayField::CurrentSurface;
    float reportedWaveHoverSampleMeters_ = 0.0f;
    QString reportedWaveError_;
    bool reportedWaveReady_ = false;
    bool reportedWaveRunning_ = false;
    bool waveResultReadbackRequested_ = false;
    bool waveUploadEnabled_ = false;
    std::shared_ptr<const std::vector<float>> waveMaximumSnapshotValues_;
    bool waveResourcesRecreated_ = true;
    bool waveGraphicsCreationFailed_ = false;
    QString waveGraphicsError_;
};
