#pragma once

#include "icosphere.h"
#include "wavesimulationstrategy.h"

#include <QByteArray>
#include <QString>
#include <QVector3D>

#include <array>
#include <cstdint>
#include <memory>
#include <limits>
#include <optional>
#include <vector>

class QRhi;
class QRhiBuffer;
class QRhiCommandBuffer;
class QRhiResourceUpdateBatch;
class QRhiSampler;
class QRhiTexture;

namespace wavesim {

inline constexpr int maximumMonolithicSubdivisionLevel = 11;
inline constexpr int maximumVisualizationSubdivisionLevel = 9;
inline constexpr std::size_t maximumScheduledSourceBlocks = 32;
inline constexpr std::uint32_t invalidCellIndex =
    std::numeric_limits<std::uint32_t>::max();
inline constexpr std::uint32_t globalCellIndexMask = 0x7fffffffU;

int visualizationSubdivisionForCalculation(
    int calculationSubdivision) noexcept;

struct alignas(16) CellGpu
{
    std::array<std::uint32_t, 4> neighboursAndFlags{};
    std::array<float, 4> centerAndDepth{};
};

struct EdgeMetricsGpu
{
    std::array<std::uint32_t, 2> packed{};
    std::array<std::uint32_t, 3> normals{};
};

static_assert(sizeof(CellGpu) == 32);
static_assert(alignof(CellGpu) == 16);
static_assert(sizeof(EdgeMetricsGpu) == 20);

enum CellFlag : std::uint32_t
{
    WetCell = 1U << 31U,
};

struct Upload
{
    std::vector<CellGpu> cells;
    std::vector<EdgeMetricsGpu> edgeMetrics;
    float edgeMetricUnit = 0.0f;
    std::vector<std::uint32_t> globalToCompact;
    std::uint32_t globalCellCount = 0;
    std::uint32_t wetCellCount = 0;
    float fixedTimeStepSeconds = 1.0f;
    int subdivisionLevel = 0;
    std::uint64_t bathymetryFingerprint = 0;
    WaveCalculationStrategyId calculationStrategyId =
        defaultWaveCalculationStrategyId;
};

struct ScheduledSourceInterval
{
    std::uint32_t startTimeSeconds = 0;
    std::uint32_t endTimeSeconds = 0;
    double displacementMeters = 0.0;
};

struct ScheduledSourceBlock
{
    std::array<QVector3D, 4> corners{};
    std::vector<ScheduledSourceInterval> intervals;
};

using ScheduledSourceSeedLists =
    std::vector<std::vector<std::uint32_t>>;

std::shared_ptr<const Upload> buildUpload(const globe::Icosphere &mesh);
std::shared_ptr<const Upload> buildUpload(
    const globe::Icosphere &mesh,
    const WaveCalculationStrategy &calculationStrategy);
std::shared_ptr<const ScheduledSourceSeedLists> buildScheduledSourceSeeds(
    const Upload &upload,
    const std::vector<ScheduledSourceBlock> &scheduledSources);

class WaveSimulationGpu final
{
public:
    enum class DisplayField
    {
        CurrentSurface,
        MaximumAbsoluteSurface,
    };

    static constexpr std::uint32_t invalidDisplaySampleCell =
        std::numeric_limits<std::uint32_t>::max();

    struct MaximumFieldReadback
    {
        std::uint64_t requestRevision = 0;
        std::uint64_t uploadRevision = 0;
        std::uint32_t cellCount = 0;
        double simulationTimeSeconds = 0.0;
        float maximumHeightMeters = 0.0f;
        std::shared_ptr<const std::vector<float>> values;
        QByteArray valueBytes;
        QString error;
    };

    struct MareographSample
    {
        std::uint64_t mareographRevision = 0;
        double simulationTimeSeconds = 0.0;
        std::vector<float> heightsMeters;
    };

    struct FieldSnapshot
    {
        std::uint64_t uploadRevision = 0;
        double simulationTimeSeconds = 0.0;
        float maximumAbsoluteHeightMeters = 0.0f;
        std::uint32_t cellLevelShift = 0;
        std::vector<std::uint32_t> cellIndices;
        std::vector<float> heightMeters;
        QString error;
    };

    WaveSimulationGpu();
    explicit WaveSimulationGpu(
        std::shared_ptr<const WaveCalculationStrategy> calculationStrategy);
    ~WaveSimulationGpu();

    WaveSimulationGpu(const WaveSimulationGpu &) = delete;
    WaveSimulationGpu &operator=(const WaveSimulationGpu &) = delete;

    bool initialize(QRhi *rhi);
    void releaseResources();

    void setUpload(std::shared_ptr<const Upload> upload,
                   std::uint64_t revision);
    std::uint64_t uploadRevision() const noexcept { return requestedRevision_; }
    void setCalculationStrategy(
        std::shared_ptr<const WaveCalculationStrategy> strategy);
    void setCoriolisEnabled(bool enabled) noexcept
    {
        coriolisEnabled_ = enabled;
    }
    bool coriolisEnabled() const noexcept { return coriolisEnabled_; }

    void resetSource(const QVector3D &unitDirection,
                     float amplitudeMeters = 1.0f,
                     float angularRadiusRadians = 0.04f);
    void resetScheduledSources(
        std::vector<ScheduledSourceBlock> scheduledSources,
        std::shared_ptr<const ScheduledSourceSeedLists> sourceSeeds = {});

    void setMareographCells(std::vector<std::uint32_t> globalCells,
                            std::uint64_t revision);
    std::vector<MareographSample> takeMareographSamples();
    bool mareographReadbackPending() const noexcept;

    void setSnapshotCaptureInterval(bool enabled,
                                    std::uint32_t seconds) noexcept;
    std::vector<FieldSnapshot> takeFieldSnapshots();
    bool fieldSnapshotReadbackPending() const noexcept;

    void setRunning(bool running) noexcept;
    bool running() const noexcept { return running_; }

    void setInteractionPaused(bool paused) noexcept
    {
        interactionPaused_ = paused;
    }

    void setEndTimeSeconds(bool enabled, double seconds) noexcept;
    bool endTimeEnabled() const noexcept { return endTimeEnabled_; }
    double endTimeSeconds() const noexcept { return endTimeSeconds_; }
    bool endTimeReached() const noexcept { return endTimeReached_; }

    void setDisplayField(DisplayField field) noexcept;
    DisplayField displayField() const noexcept { return displayField_; }

    void setMaximumFieldSnapshot(
        std::shared_ptr<const std::vector<float>> values,
        std::uint64_t revision) noexcept;
    bool maximumFieldSnapshotUploadPending() const noexcept;
    bool externalMaximumFieldActive() const noexcept
    {
        return static_cast<bool>(maximumFieldSnapshot_);
    }

    bool fieldStatisticsReady() const noexcept;
    float observedMaximumMeters(DisplayField field) const noexcept;
    bool statisticsRefreshPending() const noexcept;

    void requestDisplaySample(std::uint32_t cell,
                              std::uint64_t requestRevision) noexcept;
    bool displaySampleReady() const noexcept;
    float displaySampleMeters() const noexcept;
    std::uint32_t displaySampleCell() const noexcept;
    std::uint64_t displaySampleRevision() const noexcept;
    DisplayField displaySampleField() const noexcept;
    bool displaySampleRefreshPending() const noexcept;

    void requestMaximumFieldReadback(std::uint64_t requestRevision) noexcept;
    void cancelMaximumFieldReadback() noexcept;
    bool maximumFieldReadbackPending() const noexcept;
    std::optional<MaximumFieldReadback> takeMaximumFieldReadback();

    void recordBeforeGraphics(QRhiCommandBuffer *commandBuffer,
                              QRhiResourceUpdateBatch *resourceUpdates);

    QRhiTexture *displayTexture() const noexcept;
    QRhiSampler *displaySampler() const noexcept;
    QRhiBuffer *maximumBuffer() const noexcept;

    bool supported() const noexcept { return supported_; }
    bool ready() const noexcept { return ready_; }
    double timeSeconds() const noexcept { return timeSeconds_; }
    float fixedTimeStepSeconds() const noexcept;
    std::uint32_t cellCount() const noexcept;
    std::uint32_t wetCellCount() const noexcept;
    const WaveCalculationStrategy &calculationStrategy() const noexcept
    {
        return *calculationStrategy_;
    }
    QString errorString() const { return errorString_; }

private:
    struct Resources;
    struct ReadbackState;
    struct DisplaySampleReadbackState;
    struct MaximumFieldReadbackState;
    struct MareographReadbackState;
    struct FieldSnapshotReadbackState;

    bool ensureGpuResources(QRhiResourceUpdateBatch *resourceUpdates);
    bool ensureMareographResources(QRhiResourceUpdateBatch *resourceUpdates);
    void resetFieldStatistics();
    void releaseFieldStatisticsReadback();
    void resetDisplaySampleReadback();
    void releaseDisplaySampleReadback();
    void resetMaximumFieldReadback();
    void releaseMaximumFieldReadback();
    void resetMareographReadback();
    void releaseMareographReadback();
    void resetFieldSnapshotReadback();
    void releaseFieldSnapshotReadback();
    void resetActiveCells();
    void rebuildSourceSeeds();
    void activatePointSource();
    void activateScheduledSource(std::size_t sourceIndex);
    void expandActiveCells(std::uint32_t rings);
    void invalidateGpuUpload();
    void setError(const QString &message);
    void setUploadError(const QString &message);

    std::unique_ptr<Resources> resources_;
    std::shared_ptr<const WaveCalculationStrategy> calculationStrategy_;
    std::shared_ptr<ReadbackState> readbackState_;
    std::shared_ptr<DisplaySampleReadbackState> displaySampleReadbackState_;
    std::shared_ptr<MaximumFieldReadbackState> maximumFieldReadbackState_;
    std::shared_ptr<MareographReadbackState> mareographReadbackState_;
    std::shared_ptr<FieldSnapshotReadbackState> fieldSnapshotReadbackState_;
    std::shared_ptr<const Upload> upload_;
    std::shared_ptr<const std::vector<float>> maximumFieldSnapshot_;
    float maximumFieldSnapshotMaximumMeters_ = 0.0f;
    std::uint64_t requestedRevision_ = 0;
    std::uint64_t gpuRevision_ = 0;
    std::uint64_t requestedMaximumFieldSnapshotRevision_ = 0;
    std::uint64_t appliedMaximumFieldSnapshotRevision_ = 0;
    QVector3D sourceDirection_{1.0f, 0.0f, 0.0f};
    float sourceAmplitudeMeters_ = 0.0f;
    float sourceAngularRadiusRadians_ = 0.04f;
    std::vector<ScheduledSourceBlock> scheduledSources_;
    std::shared_ptr<const ScheduledSourceSeedLists> scheduledSourceSeeds_;
    std::vector<std::uint8_t> scheduledSourceActivated_;
    std::vector<std::uint32_t> pointSourceSeeds_;
    std::vector<std::uint32_t> activeCells_;
    std::vector<std::uint32_t> activeFrontier_;
    std::vector<std::uint8_t> activeCellMask_;
    std::vector<std::uint32_t> mareographGlobalCells_;
    std::vector<std::uint32_t> mareographCompactCells_;
    std::size_t uploadedActiveCellCount_ = 0;
    DisplayField displayField_ = DisplayField::CurrentSurface;
    double timeSeconds_ = 0.0;
    double endTimeSeconds_ = 0.0;
    bool running_ = false;
    bool interactionPaused_ = false;
    bool endTimeEnabled_ = false;
    bool endTimeReached_ = false;
    bool coriolisEnabled_ = false;
    bool supported_ = false;
    bool ready_ = false;
    bool gpuUploadValid_ = false;
    bool uploadFailed_ = false;
    bool initializePending_ = true;
    bool displayDirty_ = true;
    std::uint32_t solverStepsSinceDisplayPack_ = 0;
    bool fieldStatisticsReadbackSupported_ = false;
    bool forceFieldStatisticsReadback_ = false;
    std::uint64_t fieldStatisticsGeneration_ = 0;
    std::uint32_t packedFramesSinceStatisticsReadback_ = 0;
    std::uint32_t requestedDisplaySampleCell_ = invalidDisplaySampleCell;
    std::uint64_t requestedDisplaySampleRevision_ = 0;
    std::uint64_t displaySampleGeneration_ = 0;
    std::uint32_t packedFramesSinceDisplaySampleReadback_ = 0;
    bool displaySampleReadbackRequested_ = false;
    bool displaySampleReadbackSupported_ = false;
    std::uint64_t maximumFieldReadbackGeneration_ = 0;
    std::uint64_t requestedMaximumFieldReadbackRevision_ = 0;
    bool maximumFieldReadbackRequested_ = false;
    std::uint64_t mareographRevision_ = 0;
    std::uint64_t gpuMareographRevision_ = 0;
    std::uint64_t mareographReadbackGeneration_ = 0;
    bool mareographSampleDue_ = false;
    bool uiReadbackSinceMareograph_ = false;
    std::uint64_t fieldSnapshotReadbackGeneration_ = 0;
    std::uint32_t snapshotCaptureIntervalSeconds_ = 0;
    double nextSnapshotTimeSeconds_ = 0.0;
    bool snapshotCaptureEnabled_ = false;
    bool fieldSnapshotDue_ = false;
    std::uint64_t failedRevision_ = 0;
    QString errorString_;
};

}
