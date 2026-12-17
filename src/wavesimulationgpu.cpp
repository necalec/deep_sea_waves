#include "wavesimulationgpu.h"
#include "wavesimulationregistry.h"
#include "waveabsfile.h"

#include <QDebug>
#include <QFile>
#include <QSize>

#include <rhi/qrhi.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <deque>
#include <limits>
#include <memory>
#include <new>
#include <utility>

namespace wavesim {
namespace {

constexpr quint32 fieldStatisticsBufferBytes = 4U * sizeof(std::uint32_t);
constexpr quint32 fieldStatisticsReadbackBytes = 2U * sizeof(std::uint32_t);
constexpr std::uint32_t fieldStatisticsReadbackPeriod = 6U;
constexpr std::uint32_t displaySampleReadbackPeriod = 2U;
constexpr std::size_t mareographReadbackSlotCount = 1U;

struct alignas(16) SourceGpu
{
    std::array<std::array<float, 4>, 4> corners{};
    std::array<float, 4> parameters{};
    std::array<float, 4> boundingCone{};
};

static_assert(sizeof(SourceGpu) == 96);
static_assert(alignof(SourceGpu) == 16);

struct alignas(16) SimulationUniforms
{
    std::array<std::uint32_t, 4> counts{};
    std::array<float, 4> physics{};
    std::array<float, 4> source{};
    std::array<float, 4> sourceShape{};
    std::array<std::uint32_t, 4> routing{};
    std::array<float, 4> geometry{};
};

static_assert(sizeof(SimulationUniforms) == 96);
static_assert(alignof(SimulationUniforms) == 16);

struct alignas(16) SnapshotUniforms
{
    std::array<std::uint32_t, 4> routing{};
};

static_assert(sizeof(SnapshotUniforms) == 16);

QShader loadShader(const QString &resourcePath)
{
    QFile file(resourcePath);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    return QShader::fromSerialized(file.readAll());
}

bool isWet(const CellGpu &cell)
{
    return (cell.neighboursAndFlags[3] & WetCell) != 0U;
}

float edgeMetric(const EdgeMetricsGpu &metrics,
                 std::size_t edge,
                 float unit) noexcept
{
    const std::uint32_t word = metrics.packed[edge / 2U];
    const std::uint32_t quantized = edge % 2U == 0U
        ? word & 0xffffU
        : word >> 16U;
    return static_cast<float>(quantized) * unit;
}

double dot(const globe::Vec3 &first, const globe::Vec3 &second) noexcept
{
    return first.x * second.x
           + first.y * second.y
           + first.z * second.z;
}

globe::Vec3 cross(const globe::Vec3 &first,
                  const globe::Vec3 &second) noexcept
{
    return {
        first.y * second.z - first.z * second.y,
        first.z * second.x - first.x * second.z,
        first.x * second.y - first.y * second.x,
    };
}

double length(const globe::Vec3 &value) noexcept
{
    return std::sqrt(dot(value, value));
}

std::uint32_t packEdgeNormal(const globe::Vec3 &normal)
{
    const double scale = std::abs(normal.x) + std::abs(normal.y) + std::abs(normal.z);
    const double x = normal.x / scale;
    const double y = normal.y / scale;
    const auto quantize = [](double value) {
        return static_cast<std::uint32_t>(std::lround((value + 1.0) * 32767.5));
    };
    const double u = normal.z < 0.0 ? std::copysign(1.0 - std::abs(y), x) : x;
    const double v = normal.z < 0.0 ? std::copysign(1.0 - std::abs(x), y) : y;
    return quantize(u) | (quantize(v) << 16U);
}

double sphericalTriangleAreaSteradians(const globe::Vec3 &first,
                                       const globe::Vec3 &second,
                                       const globe::Vec3 &third) noexcept
{
    const double determinant = dot(first, cross(second, third));
    const double denominator = 1.0
                               + dot(first, second)
                               + dot(second, third)
                               + dot(third, first);
    return 2.0 * std::atan2(std::abs(determinant), denominator);
}

double centralAngle(const globe::Vec3 &first,
                    const globe::Vec3 &second) noexcept
{
    return std::atan2(length(cross(first, second)), dot(first, second));
}

bool insideSphericalTriangle(const QVector3D &point,
                             const QVector3D &first,
                             const QVector3D &second,
                             const QVector3D &third) noexcept
{
    const float firstOrientation = QVector3D::dotProduct(
        QVector3D::crossProduct(first, second), third);
    const float secondOrientation = QVector3D::dotProduct(
        QVector3D::crossProduct(second, third), first);
    const float thirdOrientation = QVector3D::dotProduct(
        QVector3D::crossProduct(third, first), second);
    if (std::abs(firstOrientation) < 1.0e-10f
        || std::abs(secondOrientation) < 1.0e-10f
        || std::abs(thirdOrientation) < 1.0e-10f) {
        return false;
    }

    const auto accepted = [point](const QVector3D &firstCorner,
                                  const QVector3D &secondCorner,
                                  float orientation) {
        constexpr float tolerance = 2.0e-6f;
        const float side = QVector3D::dotProduct(
            QVector3D::crossProduct(firstCorner, secondCorner), point);
        return std::copysign(1.0f, orientation) * side >= -tolerance;
    };
    return accepted(first, second, firstOrientation)
           && accepted(second, third, secondOrientation)
           && accepted(third, first, thirdOrientation);
}

bool insideSourceBlock(const QVector3D &point,
                       const ScheduledSourceBlock &source) noexcept
{
    return insideSphericalTriangle(point,
                                   source.corners[0],
                                   source.corners[1],
                                   source.corners[2])
           || insideSphericalTriangle(point,
                                      source.corners[0],
                                      source.corners[2],
                                      source.corners[3]);
}

double intervalDisplacementForStep(
    const ScheduledSourceInterval &interval,
    double stepStart,
    double stepEnd) noexcept
{
    const double start = interval.startTimeSeconds;
    const double end = interval.endTimeSeconds;
    if (start == end) {
        return stepStart <= start && start < stepEnd
                   ? interval.displacementMeters
                   : 0.0;
    }
    const double overlapStart = std::max(stepStart, start);
    const double overlapEnd = std::min(stepEnd, end);
    if (overlapEnd <= overlapStart)
        return 0.0;
    return interval.displacementMeters
           * ((overlapEnd - overlapStart) / (end - start));
}

struct ActiveSourceBatch
{
    std::vector<SourceGpu> gpuSources;
    std::vector<std::size_t> scheduledIndices;
};

ActiveSourceBatch activeSourcesForStep(
    const std::vector<ScheduledSourceBlock> &scheduledSources,
    double stepStart,
    double stepEnd)
{
    ActiveSourceBatch active;
    active.gpuSources.reserve(scheduledSources.size());
    active.scheduledIndices.reserve(scheduledSources.size());
    for (std::size_t sourceIndex = 0;
         sourceIndex < scheduledSources.size();
         ++sourceIndex) {
        const ScheduledSourceBlock &source = scheduledSources[sourceIndex];
        double displacement = 0.0;
        for (const ScheduledSourceInterval &interval : source.intervals) {
            displacement += intervalDisplacementForStep(interval,
                                                        stepStart,
                                                        stepEnd);
        }
        if (!std::isfinite(displacement)
            || std::abs(displacement) <= 1.0e-12) {
            continue;
        }

        SourceGpu gpuSource;
        QVector3D coneAxis;
        for (std::size_t corner = 0; corner < source.corners.size(); ++corner) {
            QVector3D direction = source.corners[corner];
            if (direction.lengthSquared() > 1.0e-12f)
                direction.normalize();
            gpuSource.corners[corner] = {
                direction.x(), direction.y(), direction.z(), 0.0f};
            coneAxis += direction;
        }
        gpuSource.parameters[0] = static_cast<float>(displacement);
        float minimumDot = -1.0f;
        if (coneAxis.lengthSquared() > 1.0e-12f) {
            coneAxis.normalize();
            minimumDot = 1.0f;
            for (const auto &corner : gpuSource.corners) {
                minimumDot = std::min(
                    minimumDot,
                    QVector3D::dotProduct(
                        coneAxis,
                        QVector3D(corner[0], corner[1], corner[2])));
            }
            if (minimumDot <= 0.0f)
                minimumDot = -1.0f;
        }
        gpuSource.boundingCone = {
            coneAxis.x(), coneAxis.y(), coneAxis.z(), minimumDot - 1.0e-6f};
        active.gpuSources.push_back(gpuSource);
        active.scheduledIndices.push_back(sourceIndex);
    }
    return active;
}

}

std::shared_ptr<const ScheduledSourceSeedLists> buildScheduledSourceSeeds(
    const Upload &upload,
    const std::vector<ScheduledSourceBlock> &scheduledSources)
{
    auto seedLists = std::make_shared<ScheduledSourceSeedLists>();
    seedLists->resize(scheduledSources.size());
    if (upload.wetCellCount == 0U)
        return seedLists;

    for (std::size_t sourceIndex = 0;
         sourceIndex < scheduledSources.size();
         ++sourceIndex) {
        const ScheduledSourceBlock &source = scheduledSources[sourceIndex];
        std::vector<std::uint32_t> &seeds = (*seedLists)[sourceIndex];
        QVector3D coneAxis;
        std::array<QVector3D, 4> normalizedCorners{};
        for (std::size_t corner = 0; corner < source.corners.size(); ++corner) {
            normalizedCorners[corner] = source.corners[corner];
            if (normalizedCorners[corner].lengthSquared() > 1.0e-12f)
                normalizedCorners[corner].normalize();
            coneAxis += normalizedCorners[corner];
        }
        float minimumDot = -1.0f;
        if (coneAxis.lengthSquared() > 1.0e-12f) {
            coneAxis.normalize();
            minimumDot = 1.0f;
            for (const QVector3D &corner : normalizedCorners) {
                minimumDot = std::min(
                    minimumDot,
                    QVector3D::dotProduct(coneAxis, corner));
            }
            if (minimumDot <= 0.0f)
                minimumDot = -1.0f;
        }
        for (std::uint32_t compactIndex = 0;
             compactIndex < upload.wetCellCount;
             ++compactIndex) {
            const CellGpu &cell = upload.cells[compactIndex];
            const QVector3D point(cell.centerAndDepth[0],
                                  cell.centerAndDepth[1],
                                  cell.centerAndDepth[2]);
            if (minimumDot > -1.0f
                && QVector3D::dotProduct(point, coneAxis)
                       < minimumDot - 2.0e-6f) {
                continue;
            }
            if (insideSourceBlock(point, source))
                seeds.push_back(compactIndex);
        }
    }
    return seedLists;
}

int visualizationSubdivisionForCalculation(
    int calculationSubdivision) noexcept
{
    bool configuredOk = false;
    const int configured = qEnvironmentVariableIntValue(
        "DSW_WAVE_VISUALIZATION_LEVEL", &configuredOk);
    const int maximumSubdivision = configuredOk
        ? std::clamp(configured,
                     0,
                     maximumVisualizationSubdivisionLevel)
        : maximumVisualizationSubdivisionLevel;
    const int calculation = std::max(0, calculationSubdivision);
    return std::max(std::max(0, calculation - 2),
                    std::min(calculation, maximumSubdivision));
}

struct WaveSimulationGpu::Resources
{
    QRhi *rhi = nullptr;
    std::unique_ptr<QRhiBuffer> geometryBuffer;
    std::unique_ptr<QRhiBuffer> edgeMetricBuffer;
    std::unique_ptr<QRhiBuffer> stateBuffer;
    std::unique_ptr<QRhiBuffer> stageBuffer;
    std::unique_ptr<QRhiBuffer> maximumBuffer;
    std::unique_ptr<QRhiBuffer> fieldStatisticsBuffer;
    std::unique_ptr<QRhiBuffer> uniformBuffer;
    std::unique_ptr<QRhiBuffer> snapshotUniformBuffer;
    std::unique_ptr<QRhiBuffer> sourceBuffer;
    std::unique_ptr<QRhiBuffer> activeCellBuffer;
    std::unique_ptr<QRhiBuffer> globalToCompactBuffer;
    std::unique_ptr<QRhiBuffer> mareographCellBuffer;
    std::unique_ptr<QRhiTexture> mareographSampleTexture;
    std::unique_ptr<QRhiTexture> displayTexture;
    std::unique_ptr<QRhiTexture> snapshotTexture;
    std::unique_ptr<QRhiTexture> displaySampleTexture;
    std::unique_ptr<QRhiSampler> displaySampler;
    std::vector<float> clearedMaximumField;

    std::unique_ptr<QRhiShaderResourceBindings> initBindings;
    std::unique_ptr<QRhiShaderResourceBindings> stageOneBindings;
    std::unique_ptr<QRhiShaderResourceBindings> stageTwoBindings;
    std::unique_ptr<QRhiShaderResourceBindings> sourceBindings;
    std::unique_ptr<QRhiShaderResourceBindings> coriolisBindings;
    std::unique_ptr<QRhiShaderResourceBindings> packBindings;
    std::unique_ptr<QRhiShaderResourceBindings> mareographBindings;
    std::unique_ptr<QRhiShaderResourceBindings> snapshotBindings;

    std::unique_ptr<QRhiComputePipeline> initPipeline;
    std::unique_ptr<QRhiComputePipeline> stageOnePipeline;
    std::unique_ptr<QRhiComputePipeline> stageTwoPipeline;
    std::unique_ptr<QRhiComputePipeline> sourcePipeline;
    std::unique_ptr<QRhiComputePipeline> coriolisPipeline;
    std::unique_ptr<QRhiComputePipeline> packPipeline;
    std::unique_ptr<QRhiComputePipeline> mareographPipeline;
    std::unique_ptr<QRhiComputePipeline> snapshotPipeline;

    int dispatchStrideX = 0;
    int displayWidth = 0;
    int displayHeight = 0;
    int snapshotWidth = 0;
    int snapshotHeight = 0;
    std::uint32_t snapshotCellCount = 0;
    std::uint32_t snapshotCellLevelShift = 0;

    void clearSimulationObjects()
    {
        mareographPipeline.reset();
        snapshotPipeline.reset();
        packPipeline.reset();
        coriolisPipeline.reset();
        sourcePipeline.reset();
        stageTwoPipeline.reset();
        stageOnePipeline.reset();
        initPipeline.reset();
        mareographBindings.reset();
        snapshotBindings.reset();
        packBindings.reset();
        coriolisBindings.reset();
        sourceBindings.reset();
        stageTwoBindings.reset();
        stageOneBindings.reset();
        initBindings.reset();
        displaySampler.reset();
        displaySampleTexture.reset();
        displayTexture.reset();
        snapshotTexture.reset();
        clearedMaximumField.clear();
        mareographSampleTexture.reset();
        mareographCellBuffer.reset();
        uniformBuffer.reset();
        snapshotUniformBuffer.reset();
        sourceBuffer.reset();
        activeCellBuffer.reset();
        globalToCompactBuffer.reset();
        fieldStatisticsBuffer.reset();
        maximumBuffer.reset();
        stageBuffer.reset();
        stateBuffer.reset();
        edgeMetricBuffer.reset();
        geometryBuffer.reset();
        dispatchStrideX = 0;
        displayWidth = 0;
        displayHeight = 0;
        snapshotWidth = 0;
        snapshotHeight = 0;
        snapshotCellCount = 0;
        snapshotCellLevelShift = 0;
    }
};

struct WaveSimulationGpu::MareographReadbackState
{
    struct Slot
    {
        std::shared_ptr<QRhiReadbackResult> result;
        bool pending = false;
    };

    std::array<Slot, mareographReadbackSlotCount> entries;
    std::deque<MareographSample> completed;
    std::uint64_t generation = 0;
};

struct WaveSimulationGpu::FieldSnapshotReadbackState
{
    std::shared_ptr<QRhiReadbackResult> result;
    std::deque<FieldSnapshot> completed;
    std::uint64_t generation = 0;
    bool pending = false;
};

struct WaveSimulationGpu::ReadbackState
{
    std::shared_ptr<QRhiReadbackResult> result;
    std::uint64_t generation = 0;
    float currentMaximumMeters = 0.0f;
    float historicalMaximumMeters = 0.0f;
    bool ready = false;
    bool pending = false;
    bool forcedRefreshPending = false;
};

struct WaveSimulationGpu::DisplaySampleReadbackState
{
    std::shared_ptr<QRhiReadbackResult> result;
    std::uint64_t generation = 0;
    std::uint64_t requestedRevision = 0;
    std::uint64_t completedRevision = 0;
    std::uint32_t requestedCell = invalidDisplaySampleCell;
    std::uint32_t completedCell = invalidDisplaySampleCell;
    DisplayField requestedField = DisplayField::CurrentSurface;
    DisplayField completedField = DisplayField::CurrentSurface;
    float valueMeters = 0.0f;
    bool ready = false;
    bool pending = false;
};

struct WaveSimulationGpu::MaximumFieldReadbackState
{
    QRhiReadbackResult *result = nullptr;
    MaximumFieldReadback completed;
    std::uint64_t generation = 0;
    bool ready = false;
    bool pending = false;
};

std::shared_ptr<const Upload> buildUpload(const globe::Icosphere &mesh)
{
    const std::shared_ptr<const WaveCalculationStrategy> strategy =
        defaultWaveCalculationStrategy();
    return strategy ? buildUpload(mesh, *strategy) : nullptr;
}

std::shared_ptr<const Upload> buildUpload(
    const globe::Icosphere &mesh,
    const WaveCalculationStrategy &calculationStrategy)
{
    if (mesh.subdivisionLevel() > maximumMonolithicSubdivisionLevel)
        return {};

    const WavePhysicalParameters physical =
        calculationStrategy.physicalParameters();
    if (!(physical.gravityMetresPerSecondSquared > 0.0f)
        || !(physical.earthRadiusMetres > 0.0f)
        || !(physical.earthAngularVelocityRadiansPerSecond >= 0.0f)
        || !(physical.cflNumber > 0.0f)
        || !(physical.minimumTimeStepSeconds > 0.0f)
        || !(physical.minimumWaterDepthMetres > 0.0f)
        || physical.maximumTimeStepSeconds < physical.minimumTimeStepSeconds) {
        return {};
    }

    const std::size_t cellCount = mesh.cells().size();
    if (cellCount > globalCellIndexMask)
        return {};

    auto upload = std::make_shared<Upload>();
    upload->subdivisionLevel = mesh.subdivisionLevel();
    upload->calculationStrategyId = calculationStrategy.id();
    upload->globalCellCount = static_cast<std::uint32_t>(cellCount);
    upload->globalToCompact.assign(cellCount, invalidCellIndex);
    waveabs::BathymetryFingerprintBuilder bathymetryFingerprint;

    std::vector<std::uint32_t> wetGlobalCells;
    wetGlobalCells.reserve(cellCount);
    for (std::size_t globalIndex = 0; globalIndex < cellCount; ++globalIndex) {
        const globe::IcosphereCell &cell = mesh.cells()[globalIndex];
        bathymetryFingerprint.appendSignedHeight(mesh.signedHeight(cell));
        if (mesh.isLand(cell) || !(mesh.depth(cell) > 0.0f))
            continue;
        const std::uint32_t compactIndex =
            static_cast<std::uint32_t>(wetGlobalCells.size());
        upload->globalToCompact[globalIndex] = compactIndex;
        wetGlobalCells.push_back(static_cast<std::uint32_t>(globalIndex));
    }
    upload->wetCellCount =
        static_cast<std::uint32_t>(wetGlobalCells.size());
    upload->cells.resize(upload->wetCellCount);
    upload->edgeMetrics.resize(upload->wetCellCount);

    constexpr double pi = 3.14159265358979323846;
    constexpr double sqrtThree = 1.7320508075688772935;
    constexpr double maximumPackedEdgeMetric = 65535.0;
    const double averageAreaSteradians =
        4.0 * pi / static_cast<double>(cellCount);
    const double equilateralEdgeAngle =
        std::sqrt(4.0 * averageAreaSteradians / sqrtThree);
    const double packedMetricRange =
        8.0 * equilateralEdgeAngle
        / (static_cast<double>(physical.earthRadiusMetres)
           * averageAreaSteradians);
    upload->edgeMetricUnit = static_cast<float>(
        packedMetricRange / maximumPackedEdgeMetric);
    if (!(upload->edgeMetricUnit > 0.0f)
        || !std::isfinite(upload->edgeMetricUnit)) {
        return {};
    }

    std::vector<std::uint32_t> globalToGeometry = upload->globalToCompact;
    const auto ensureCoastlineGhost = [&](std::uint32_t globalIndex) {
        std::uint32_t &geometryIndex = globalToGeometry[globalIndex];
        if (geometryIndex != invalidCellIndex)
            return geometryIndex;
        geometryIndex = static_cast<std::uint32_t>(upload->cells.size());
        upload->cells.emplace_back();
        CellGpu &ghost = upload->cells.back();
        const globe::IcosphereCell &cell = mesh.cells()[globalIndex];
        const globe::Vec3 center = mesh.cellCenter(cell);
        ghost.neighboursAndFlags[3] = globalIndex;
        ghost.centerAndDepth = {
            static_cast<float>(center.x),
            static_cast<float>(center.y),
            static_cast<float>(center.z),
            0.0f,
        };
        return geometryIndex;
    };

    for (std::size_t compactIndex = 0;
         compactIndex < wetGlobalCells.size();
         ++compactIndex) {
        const std::uint32_t globalIndex = wetGlobalCells[compactIndex];
        const globe::IcosphereCell &cell = mesh.cells()[globalIndex];
        CellGpu gpuCell;
        for (std::size_t edge = 0; edge < cell.neighbours.size(); ++edge) {
            const std::uint32_t neighbour = cell.neighbours[edge];
            if (neighbour >= cellCount) {
                gpuCell.neighboursAndFlags[edge] =
                    static_cast<std::uint32_t>(compactIndex);
                continue;
            }
            const std::uint32_t wetNeighbour =
                upload->globalToCompact[neighbour];
            gpuCell.neighboursAndFlags[edge] =
                wetNeighbour != invalidCellIndex
                    ? wetNeighbour
                    : ensureCoastlineGhost(neighbour);
        }
        gpuCell.neighboursAndFlags[3] = WetCell | globalIndex;

        const globe::Vec3 center = mesh.cellCenter(cell);
        gpuCell.centerAndDepth = {
            static_cast<float>(center.x),
            static_cast<float>(center.y),
            static_cast<float>(center.z),
            mesh.depth(cell),
        };

        const globe::Vec3 &first = mesh.vertices()[cell.vertices[0]];
        const globe::Vec3 &second = mesh.vertices()[cell.vertices[1]];
        const globe::Vec3 &third = mesh.vertices()[cell.vertices[2]];
        const double areaSteradians =
            sphericalTriangleAreaSteradians(first, second, third);
        const std::array<const globe::Vec3 *, 3> vertices = {
            &first,
            &second,
            &third,
        };
        std::array<std::uint32_t, 3> quantizedMetrics{};
        auto &packedMetrics = upload->edgeMetrics[compactIndex];
        for (std::size_t edge = 0; edge < cell.neighbours.size(); ++edge) {
            const auto next = (edge + 1U) % vertices.size();
            const bool ordered = cell.vertices[edge] < cell.vertices[next];
            const auto normal = cross(*vertices[ordered ? edge : next],
                                      *vertices[ordered ? next : edge]);
            if (!(length(normal) > 0.0))
                return {};
            packedMetrics.normals[edge] = packEdgeNormal(normal);
            if (dot(normal, center) > 0.0)
                packedMetrics.packed[1] |= 1U << (16U + edge);
            const double edgeAngle = centralAngle(
                *vertices[edge], *vertices[(edge + 1U) % vertices.size()]);
            const double metric = areaSteradians > 1.0e-15
                ? edgeAngle
                      / (physical.earthRadiusMetres * areaSteradians)
                : 0.0;
            const double scaled = metric / upload->edgeMetricUnit;
            if (!std::isfinite(scaled)
                || scaled < 0.0
                || scaled > maximumPackedEdgeMetric + 0.5) {
                return {};
            }
            quantizedMetrics[edge] = static_cast<std::uint32_t>(
                std::clamp(std::llround(scaled),
                           0LL,
                           static_cast<long long>(
                               maximumPackedEdgeMetric)));
        }
        packedMetrics.packed[0] = quantizedMetrics[0]
                                  | (quantizedMetrics[1] << 16U);
        packedMetrics.packed[1] |= quantizedMetrics[2];
        upload->cells[compactIndex] = gpuCell;
    }

    double maximumRate = 0.0;
    for (std::size_t index = 0; index < upload->wetCellCount; ++index) {
        const CellGpu &cell = upload->cells[index];
        double localRate = 0.0;
        const double leftDepth = cell.centerAndDepth[3];
        for (std::size_t edge = 0; edge < 3; ++edge) {
            const CellGpu &neighbour =
                upload->cells[cell.neighboursAndFlags[edge]];
            const double edgeLengthOverArea = edgeMetric(
                upload->edgeMetrics[index],
                edge,
                upload->edgeMetricUnit);
            const double rightDepth = isWet(neighbour)
                                          ? neighbour.centerAndDepth[3]
                                          : leftDepth;
            const double waveSpeed = std::sqrt(
                physical.gravityMetresPerSecondSquared
                * std::max(leftDepth, rightDepth));
            localRate += edgeLengthOverArea * waveSpeed;
        }
        maximumRate = std::max(maximumRate, localRate);
    }

    upload->fixedTimeStepSeconds =
        maximumRate > 0.0
            ? static_cast<float>(std::clamp(
                  static_cast<double>(physical.cflNumber) / maximumRate,
                  static_cast<double>(physical.minimumTimeStepSeconds),
                  static_cast<double>(physical.maximumTimeStepSeconds)))
            : physical.maximumTimeStepSeconds;
    upload->bathymetryFingerprint = bathymetryFingerprint.value();
    return upload;
}

WaveSimulationGpu::WaveSimulationGpu()
    : WaveSimulationGpu(defaultWaveCalculationStrategy())
{
}

WaveSimulationGpu::WaveSimulationGpu(
    std::shared_ptr<const WaveCalculationStrategy> calculationStrategy)
    : calculationStrategy_(std::move(calculationStrategy))
{
    if (!calculationStrategy_)
        calculationStrategy_ = defaultWaveCalculationStrategy();
}

WaveSimulationGpu::~WaveSimulationGpu() = default;

bool WaveSimulationGpu::initialize(QRhi *rhi)
{
    if (resources_ && resources_->rhi == rhi)
        return supported_;

    releaseResources();
    if (!rhi) {
        setError(QStringLiteral("Wave solver received a null QRhi"));
        return false;
    }

    resources_ = std::make_unique<Resources>();
    resources_->rhi = rhi;
    if (!rhi->isFeatureSupported(QRhi::Compute)) {
        setError(QStringLiteral("The active QRhi backend has no compute support"));
        return false;
    }
    const std::uint32_t localWorkgroupSize =
        calculationStrategy_->physicalParameters().localWorkgroupSize;
    if (localWorkgroupSize == 0U
        || rhi->resourceLimit(QRhi::MaxThreadsPerThreadGroup)
               < static_cast<int>(localWorkgroupSize)
        || rhi->resourceLimit(QRhi::MaxThreadGroupX)
               < static_cast<int>(localWorkgroupSize)) {
        setError(QStringLiteral(
                     "The GPU cannot run %1-thread compute groups")
                     .arg(localWorkgroupSize));
        return false;
    }
    if (!rhi->isTextureFormatSupported(QRhiTexture::R32F,
                                       QRhiTexture::UsedWithLoadStore)) {
        setError(QStringLiteral("R32F storage images are unavailable"));
        return false;
    }

    supported_ = true;
    fieldStatisticsReadbackSupported_ =
        rhi->isFeatureSupported(QRhi::ReadBackNonUniformBuffer);
    errorString_.clear();
    gpuRevision_ = 0;
    ready_ = false;
    gpuUploadValid_ = false;
    initializePending_ = true;
    displayDirty_ = true;
    solverStepsSinceDisplayPack_ = 0;
    resetFieldStatistics();
    resetDisplaySampleReadback();
    resetMaximumFieldReadback();
    resetMareographReadback();
    resetFieldSnapshotReadback();
    return true;
}

void WaveSimulationGpu::releaseResources()
{
    ++fieldStatisticsGeneration_;
    forceFieldStatisticsReadback_ = false;
    if (readbackState_) {
        readbackState_->generation = fieldStatisticsGeneration_;
        readbackState_->ready = false;
        readbackState_->forcedRefreshPending = false;
    }
    releaseFieldStatisticsReadback();
    ++displaySampleGeneration_;
    displaySampleReadbackRequested_ = false;
    if (displaySampleReadbackState_) {
        displaySampleReadbackState_->generation = displaySampleGeneration_;
        displaySampleReadbackState_->ready = false;
    }
    releaseDisplaySampleReadback();
    ++maximumFieldReadbackGeneration_;
    maximumFieldReadbackRequested_ = false;
    if (maximumFieldReadbackState_) {
        maximumFieldReadbackState_->generation =
            maximumFieldReadbackGeneration_;
        maximumFieldReadbackState_->ready = false;
    }
    releaseMaximumFieldReadback();
    ++mareographReadbackGeneration_;
    releaseMareographReadback();
    ++fieldSnapshotReadbackGeneration_;
    releaseFieldSnapshotReadback();
    resources_.reset();
    gpuRevision_ = 0;
    failedRevision_ = 0;
    timeSeconds_ = 0.0;
    nextSnapshotTimeSeconds_ = snapshotCaptureEnabled_
        ? static_cast<double>(snapshotCaptureIntervalSeconds_)
        : 0.0;
    endTimeReached_ = endTimeEnabled_
                      && timeSeconds_ >= endTimeSeconds_;
    supported_ = false;
    ready_ = false;
    running_ = false;
    gpuUploadValid_ = false;
    uploadFailed_ = false;
    initializePending_ = true;
    displayDirty_ = true;
    solverStepsSinceDisplayPack_ = 0;
    fieldStatisticsReadbackSupported_ = false;
    packedFramesSinceStatisticsReadback_ = 0;
    displaySampleReadbackSupported_ = false;
    packedFramesSinceDisplaySampleReadback_ = 0;
    appliedMaximumFieldSnapshotRevision_ = 0;
    gpuMareographRevision_ = 0;
    mareographSampleDue_ = false;
    fieldSnapshotDue_ = false;
    nextSnapshotTimeSeconds_ = snapshotCaptureEnabled_
        ? static_cast<double>(snapshotCaptureIntervalSeconds_)
        : 0.0;
}

void WaveSimulationGpu::setUpload(std::shared_ptr<const Upload> upload,
                                  std::uint64_t revision)
{
    if (upload_ == upload && requestedRevision_ == revision)
        return;
    upload_ = std::move(upload);
    requestedRevision_ = revision;
    resetActiveCells();
    rebuildSourceSeeds();
    if (sourceAmplitudeMeters_ != 0.0f)
        activatePointSource();
    maximumFieldSnapshot_.reset();
    maximumFieldSnapshotMaximumMeters_ = 0.0f;
    requestedMaximumFieldSnapshotRevision_ = 0;
    appliedMaximumFieldSnapshotRevision_ = 0;
    resetFieldStatistics();
    resetDisplaySampleReadback();
    resetMaximumFieldReadback();
    resetFieldSnapshotReadback();
    mareographCompactCells_.clear();
    if (upload_) {
        mareographCompactCells_.reserve(mareographGlobalCells_.size());
        for (const std::uint32_t globalCell : mareographGlobalCells_) {
            const std::uint32_t compactCell =
                globalCell < upload_->globalToCompact.size()
                    ? upload_->globalToCompact[globalCell]
                    : invalidCellIndex;
            mareographCompactCells_.push_back(compactCell);
        }
    }
    gpuMareographRevision_ = 0;
    mareographSampleDue_ = false;
    resetMareographReadback();
    gpuUploadValid_ = false;
    uploadFailed_ = false;
    failedRevision_ = 0;
    timeSeconds_ = 0.0;
    nextSnapshotTimeSeconds_ = snapshotCaptureEnabled_
        ? static_cast<double>(snapshotCaptureIntervalSeconds_)
        : 0.0;
    endTimeReached_ = endTimeEnabled_
                      && timeSeconds_ >= endTimeSeconds_;
    ready_ = false;
    initializePending_ = true;
    displayDirty_ = true;
    solverStepsSinceDisplayPack_ = 0;
    if (supported_)
        errorString_.clear();
    if (!upload_)
        invalidateGpuUpload();
}

void WaveSimulationGpu::setCalculationStrategy(
    std::shared_ptr<const WaveCalculationStrategy> strategy)
{
    if (!strategy)
        strategy = defaultWaveCalculationStrategy();
    if (!strategy)
        return;
    if (calculationStrategy_
        && calculationStrategy_->id() == strategy->id()) {
        return;
    }

    calculationStrategy_ = std::move(strategy);
    invalidateGpuUpload();
}

void WaveSimulationGpu::resetSource(const QVector3D &unitDirection,
                                    float amplitudeMeters,
                                    float angularRadiusRadians)
{
    QVector3D normalized = unitDirection;
    if (normalized.lengthSquared() < 1.0e-12f)
        normalized = QVector3D(1.0f, 0.0f, 0.0f);
    else
        normalized.normalize();

    sourceDirection_ = normalized;
    sourceAmplitudeMeters_ = std::isfinite(amplitudeMeters)
                                 ? amplitudeMeters
                                 : 0.0f;
    sourceAngularRadiusRadians_ =
        std::clamp(std::isfinite(angularRadiusRadians)
                       ? angularRadiusRadians
                       : 0.04f,
                   1.0e-5f,
                   static_cast<float>(3.14159265358979323846));
    scheduledSources_.clear();
    scheduledSourceSeeds_.reset();
    resetActiveCells();
    activatePointSource();
    maximumFieldSnapshot_.reset();
    maximumFieldSnapshotMaximumMeters_ = 0.0f;
    requestedMaximumFieldSnapshotRevision_ = 0;
    appliedMaximumFieldSnapshotRevision_ = 0;
    timeSeconds_ = 0.0;
    endTimeReached_ = endTimeEnabled_
                      && timeSeconds_ >= endTimeSeconds_;
    resetFieldStatistics();
    resetDisplaySampleReadback();
    resetMaximumFieldReadback();
    resetMareographReadback();
    resetFieldSnapshotReadback();
    mareographSampleDue_ = false;
    ready_ = false;
    initializePending_ = true;
    displayDirty_ = true;
}

void WaveSimulationGpu::resetScheduledSources(
    std::vector<ScheduledSourceBlock> scheduledSources,
    std::shared_ptr<const ScheduledSourceSeedLists> sourceSeeds)
{
    if (scheduledSources.size() > maximumScheduledSourceBlocks) {
        scheduledSources.resize(maximumScheduledSourceBlocks);
        if (sourceSeeds
            && sourceSeeds->size() > maximumScheduledSourceBlocks) {
            auto truncated = std::make_shared<ScheduledSourceSeedLists>(
                sourceSeeds->begin(),
                sourceSeeds->begin()
                    + static_cast<std::ptrdiff_t>(
                        maximumScheduledSourceBlocks));
            sourceSeeds = std::move(truncated);
        }
    }
    scheduledSources_ = std::move(scheduledSources);
    resetActiveCells();
    const bool sourceSeedsValid = sourceSeeds && upload_
        && sourceSeeds->size() == scheduledSources_.size();
    if (sourceSeedsValid) {
        scheduledSourceSeeds_ = std::move(sourceSeeds);
        scheduledSourceActivated_.assign(scheduledSources_.size(), 0U);
    } else {
        rebuildSourceSeeds();
    }
    maximumFieldSnapshot_.reset();
    maximumFieldSnapshotMaximumMeters_ = 0.0f;
    requestedMaximumFieldSnapshotRevision_ = 0;
    appliedMaximumFieldSnapshotRevision_ = 0;
    sourceAmplitudeMeters_ = 0.0f;
    timeSeconds_ = 0.0;
    endTimeReached_ = endTimeEnabled_
                      && timeSeconds_ >= endTimeSeconds_;
    resetFieldStatistics();
    resetDisplaySampleReadback();
    resetMaximumFieldReadback();
    resetMareographReadback();
    resetFieldSnapshotReadback();
    mareographSampleDue_ = false;
    ready_ = false;
    initializePending_ = true;
    displayDirty_ = true;
}

void WaveSimulationGpu::setMareographCells(
    std::vector<std::uint32_t> globalCells,
    std::uint64_t revision)
{
    if (mareographRevision_ == revision
        && mareographGlobalCells_ == globalCells) {
        return;
    }

    mareographGlobalCells_ = std::move(globalCells);
    mareographRevision_ = revision;
    mareographCompactCells_.clear();
    mareographCompactCells_.reserve(mareographGlobalCells_.size());
    for (const std::uint32_t globalCell : mareographGlobalCells_) {
        const std::uint32_t compactCell =
            upload_ && globalCell < upload_->globalToCompact.size()
                ? upload_->globalToCompact[globalCell]
                : invalidCellIndex;
        mareographCompactCells_.push_back(compactCell);
    }
    gpuMareographRevision_ = 0;
    mareographSampleDue_ = false;
    resetMareographReadback();
    if (resources_) {
        resources_->mareographPipeline.reset();
        resources_->mareographBindings.reset();
        resources_->mareographSampleTexture.reset();
        resources_->mareographCellBuffer.reset();
    }
}

std::vector<WaveSimulationGpu::MareographSample>
WaveSimulationGpu::takeMareographSamples()
{
    std::vector<MareographSample> samples;
    if (!mareographReadbackState_)
        return samples;
    auto &completed = mareographReadbackState_->completed;
    samples.reserve(completed.size());
    while (!completed.empty()) {
        samples.push_back(std::move(completed.front()));
        completed.pop_front();
    }
    return samples;
}

bool WaveSimulationGpu::mareographReadbackPending() const noexcept
{
    if (mareographSampleDue_)
        return true;
    if (!mareographReadbackState_)
        return false;
    if (!mareographReadbackState_->completed.empty())
        return true;
    return std::any_of(
        mareographReadbackState_->entries.begin(),
        mareographReadbackState_->entries.end(),
        [](const MareographReadbackState::Slot &slot) {
            return slot.pending;
        });
}

void WaveSimulationGpu::setSnapshotCaptureInterval(
    bool enabled,
    std::uint32_t seconds) noexcept
{
    enabled = enabled && seconds > 0U;
    if (!enabled)
        seconds = 0U;
    if (snapshotCaptureEnabled_ == enabled
        && snapshotCaptureIntervalSeconds_ == seconds) {
        return;
    }

    snapshotCaptureEnabled_ = enabled;
    snapshotCaptureIntervalSeconds_ = seconds;
    resetFieldSnapshotReadback();
}

std::vector<WaveSimulationGpu::FieldSnapshot>
WaveSimulationGpu::takeFieldSnapshots()
{
    std::vector<FieldSnapshot> snapshots;
    if (!fieldSnapshotReadbackState_)
        return snapshots;
    auto &completed = fieldSnapshotReadbackState_->completed;
    snapshots.reserve(completed.size());
    while (!completed.empty()) {
        snapshots.push_back(std::move(completed.front()));
        completed.pop_front();
    }
    return snapshots;
}

bool WaveSimulationGpu::fieldSnapshotReadbackPending() const noexcept
{
    return fieldSnapshotDue_
           || (fieldSnapshotReadbackState_
               && (fieldSnapshotReadbackState_->pending
                   || !fieldSnapshotReadbackState_->completed.empty()));
}

void WaveSimulationGpu::resetActiveCells()
{
    const std::size_t wetCount = upload_ ? upload_->wetCellCount : 0U;
    activeCellMask_.assign(wetCount, 0U);
    activeCells_.clear();
    activeFrontier_.clear();
    pointSourceSeeds_.clear();
    scheduledSourceActivated_.assign(scheduledSources_.size(), 0U);
    uploadedActiveCellCount_ = 0;
}

void WaveSimulationGpu::rebuildSourceSeeds()
{
    scheduledSourceActivated_.assign(scheduledSources_.size(), 0U);
    if (!upload_) {
        scheduledSourceSeeds_.reset();
        return;
    }
    scheduledSourceSeeds_ =
        buildScheduledSourceSeeds(*upload_, scheduledSources_);
}

void WaveSimulationGpu::activatePointSource()
{
    if (!upload_ || upload_->wetCellCount == 0U
        || sourceAmplitudeMeters_ == 0.0f) {
        return;
    }

    pointSourceSeeds_.clear();
    const float minimumDot = std::cos(sourceAngularRadiusRadians_);
    for (std::uint32_t compactIndex = 0;
         compactIndex < upload_->wetCellCount;
         ++compactIndex) {
        const CellGpu &cell = upload_->cells[compactIndex];
        const QVector3D point(cell.centerAndDepth[0],
                              cell.centerAndDepth[1],
                              cell.centerAndDepth[2]);
        if (QVector3D::dotProduct(point, sourceDirection_) + 1.0e-6f
            >= minimumDot) {
            pointSourceSeeds_.push_back(compactIndex);
        }
    }

    for (const std::uint32_t compactIndex : pointSourceSeeds_) {
        if (activeCellMask_[compactIndex] != 0U)
            continue;
        activeCellMask_[compactIndex] = 1U;
        activeCells_.push_back(compactIndex);
        activeFrontier_.push_back(compactIndex);
    }
}

void WaveSimulationGpu::activateScheduledSource(std::size_t sourceIndex)
{
    if (!scheduledSourceSeeds_
        || sourceIndex >= scheduledSourceSeeds_->size()
        || sourceIndex >= scheduledSourceActivated_.size()
        || scheduledSourceActivated_[sourceIndex] != 0U) {
        return;
    }
    scheduledSourceActivated_[sourceIndex] = 1U;
    for (const std::uint32_t compactIndex :
         (*scheduledSourceSeeds_)[sourceIndex]) {
        if (compactIndex >= activeCellMask_.size()
            || activeCellMask_[compactIndex] != 0U) {
            continue;
        }
        activeCellMask_[compactIndex] = 1U;
        activeCells_.push_back(compactIndex);
        activeFrontier_.push_back(compactIndex);
    }
}

void WaveSimulationGpu::expandActiveCells(std::uint32_t rings)
{
    if (!upload_ || activeFrontier_.empty() || rings == 0U)
        return;

    for (std::uint32_t ring = 0; ring < rings; ++ring) {
        std::vector<std::uint32_t> nextFrontier;
        nextFrontier.reserve(activeFrontier_.size() * 2U + 16U);
        for (const std::uint32_t compactIndex : activeFrontier_) {
            const CellGpu &cell = upload_->cells[compactIndex];
            for (std::size_t edge = 0; edge < 3U; ++edge) {
                const std::uint32_t neighbour =
                    cell.neighboursAndFlags[edge];
                if (neighbour >= upload_->wetCellCount
                    || activeCellMask_[neighbour] != 0U) {
                    continue;
                }
                activeCellMask_[neighbour] = 1U;
                activeCells_.push_back(neighbour);
                nextFrontier.push_back(neighbour);
            }
        }
        activeFrontier_ = std::move(nextFrontier);
        if (activeFrontier_.empty())
            break;
    }
}

void WaveSimulationGpu::setRunning(bool running) noexcept
{
    if (running && maximumFieldSnapshot_)
        running = false;
    if (running && endTimeEnabled_
        && timeSeconds_ >= endTimeSeconds_) {
        endTimeReached_ = true;
        running = false;
    }
    if (running_ == running)
        return;

    const bool wasRunning = running_;
    running_ = running;
    if (wasRunning && !running_) {
        displayDirty_ = true;
        forceFieldStatisticsReadback_ = fieldStatisticsReadbackSupported_;
        if (requestedDisplaySampleCell_ != invalidDisplaySampleCell)
            displaySampleReadbackRequested_ = displaySampleReadbackSupported_;
    }
}

void WaveSimulationGpu::setMaximumFieldSnapshot(
    std::shared_ptr<const std::vector<float>> values,
    std::uint64_t revision) noexcept
{
    if (maximumFieldSnapshot_ == values
        && requestedMaximumFieldSnapshotRevision_ == revision) {
        return;
    }

    maximumFieldSnapshot_ = std::move(values);
    maximumFieldSnapshotMaximumMeters_ = 0.0f;
    if (maximumFieldSnapshot_) {
        for (const float value : *maximumFieldSnapshot_) {
            if (std::isfinite(value)) {
                maximumFieldSnapshotMaximumMeters_ = std::max(
                    maximumFieldSnapshotMaximumMeters_, std::abs(value));
            }
        }
    }
    requestedMaximumFieldSnapshotRevision_ = revision;
    appliedMaximumFieldSnapshotRevision_ = 0;
    if (!maximumFieldSnapshot_)
        return;

    running_ = false;
    scheduledSources_.clear();
    sourceAmplitudeMeters_ = 0.0f;
    timeSeconds_ = 0.0;
    endTimeReached_ = false;
    resetFieldStatistics();
    forceFieldStatisticsReadback_ = fieldStatisticsReadbackSupported_;
    resetDisplaySampleReadback();
    resetMaximumFieldReadback();
    ready_ = false;
    initializePending_ = true;
    displayField_ = DisplayField::MaximumAbsoluteSurface;
    displayDirty_ = true;
}

bool WaveSimulationGpu::maximumFieldSnapshotUploadPending() const noexcept
{
    return supported_ && maximumFieldSnapshot_
           && requestedMaximumFieldSnapshotRevision_ != 0
           && appliedMaximumFieldSnapshotRevision_
                  != requestedMaximumFieldSnapshotRevision_;
}

void WaveSimulationGpu::setEndTimeSeconds(bool enabled,
                                          double seconds) noexcept
{
    enabled = enabled && std::isfinite(seconds) && seconds >= 0.0;
    if (!enabled)
        seconds = 0.0;

    if (endTimeEnabled_ == enabled
        && (!enabled || endTimeSeconds_ == seconds)) {
        return;
    }

    endTimeEnabled_ = enabled;
    endTimeSeconds_ = seconds;
    endTimeReached_ = enabled && timeSeconds_ >= seconds;
    if (endTimeReached_)
        setRunning(false);
}

void WaveSimulationGpu::setDisplayField(DisplayField field) noexcept
{
    if (maximumFieldSnapshot_)
        field = DisplayField::MaximumAbsoluteSurface;
    if (displayField_ == field)
        return;
    displayField_ = field;
    displayDirty_ = true;
    solverStepsSinceDisplayPack_ = std::numeric_limits<std::uint32_t>::max();
    if (requestedDisplaySampleCell_ != invalidDisplaySampleCell) {
        displaySampleReadbackRequested_ = displaySampleReadbackSupported_;
        if (displaySampleReadbackState_) {
            displaySampleReadbackState_->requestedField = field;
            displaySampleReadbackState_->ready = false;
        }
    }
}

bool WaveSimulationGpu::fieldStatisticsReady() const noexcept
{
    return maximumFieldSnapshot_
           || (readbackState_ && readbackState_->ready
               && readbackState_->generation == fieldStatisticsGeneration_);
}

float WaveSimulationGpu::observedMaximumMeters(DisplayField field) const noexcept
{
    if (maximumFieldSnapshot_) {
        return field == DisplayField::MaximumAbsoluteSurface
                   ? maximumFieldSnapshotMaximumMeters_
                   : 0.0f;
    }
    if (!fieldStatisticsReady())
        return 0.0f;
    return field == DisplayField::MaximumAbsoluteSurface
               ? readbackState_->historicalMaximumMeters
               : readbackState_->currentMaximumMeters;
}

bool WaveSimulationGpu::statisticsRefreshPending() const noexcept
{
    return forceFieldStatisticsReadback_
           || (readbackState_ && readbackState_->forcedRefreshPending);
}

void WaveSimulationGpu::requestDisplaySample(
    std::uint32_t cell,
    std::uint64_t requestRevision) noexcept
{
    if (requestedDisplaySampleCell_ == cell
        && requestedDisplaySampleRevision_ == requestRevision) {
        return;
    }

    requestedDisplaySampleCell_ = cell;
    requestedDisplaySampleRevision_ = requestRevision;
    packedFramesSinceDisplaySampleReadback_ = 0;
    if (!displaySampleReadbackState_)
        displaySampleReadbackState_ =
            std::make_shared<DisplaySampleReadbackState>();

    DisplaySampleReadbackState &state = *displaySampleReadbackState_;
    state.generation = displaySampleGeneration_;
    state.requestedRevision = requestRevision;
    state.requestedCell = cell;
    state.requestedField = displayField_;
    state.ready = false;

    const bool snapshotSample = maximumFieldSnapshot_
                                && displayField_
                                       == DisplayField::MaximumAbsoluteSurface
                                && cell < maximumFieldSnapshot_->size()
                                && upload_
                                && cell < upload_->globalToCompact.size()
                                && upload_->globalToCompact[cell]
                                       != invalidCellIndex;
    if (snapshotSample) {
        const float value = (*maximumFieldSnapshot_)[cell];
        if (std::isfinite(value) && value >= 0.0f) {
            state.valueMeters = value;
            state.completedRevision = requestRevision;
            state.completedCell = cell;
            state.completedField = displayField_;
            state.ready = true;
        }
        displaySampleReadbackRequested_ = false;
        return;
    }

    const bool validCell = cell != invalidDisplaySampleCell
                           && cell < cellCount();
    displaySampleReadbackRequested_ =
        validCell && displaySampleReadbackSupported_;
}

bool WaveSimulationGpu::displaySampleReady() const noexcept
{
    if (!displaySampleReadbackState_)
        return false;
    const DisplaySampleReadbackState &state = *displaySampleReadbackState_;
    return state.ready
           && state.generation == displaySampleGeneration_
           && state.completedRevision == requestedDisplaySampleRevision_
           && state.completedCell == requestedDisplaySampleCell_
           && state.completedField == displayField_;
}

float WaveSimulationGpu::displaySampleMeters() const noexcept
{
    return displaySampleReady()
               ? displaySampleReadbackState_->valueMeters
               : 0.0f;
}

std::uint32_t WaveSimulationGpu::displaySampleCell() const noexcept
{
    return displaySampleReady()
               ? displaySampleReadbackState_->completedCell
               : invalidDisplaySampleCell;
}

std::uint64_t WaveSimulationGpu::displaySampleRevision() const noexcept
{
    return displaySampleReady()
               ? displaySampleReadbackState_->completedRevision
               : 0;
}

WaveSimulationGpu::DisplayField WaveSimulationGpu::displaySampleField() const noexcept
{
    return displaySampleReady()
               ? displaySampleReadbackState_->completedField
               : displayField_;
}

bool WaveSimulationGpu::displaySampleRefreshPending() const noexcept
{
    return displaySampleReadbackRequested_
           || (displaySampleReadbackState_
               && displaySampleReadbackState_->pending);
}

void WaveSimulationGpu::requestMaximumFieldReadback(
    std::uint64_t requestRevision) noexcept
{
    if (requestRevision == 0)
        return;
    if (requestedMaximumFieldReadbackRevision_ == requestRevision
        && (maximumFieldReadbackRequested_
            || (maximumFieldReadbackState_
                && (maximumFieldReadbackState_->pending
                    || (maximumFieldReadbackState_->ready
                        && maximumFieldReadbackState_->completed.requestRevision
                               == requestRevision))))) {
        return;
    }

    requestedMaximumFieldReadbackRevision_ = requestRevision;
    ++maximumFieldReadbackGeneration_;
    maximumFieldReadbackRequested_ = true;
    if (!maximumFieldReadbackState_)
        maximumFieldReadbackState_ =
            std::make_shared<MaximumFieldReadbackState>();
    MaximumFieldReadbackState &state = *maximumFieldReadbackState_;
    if (!state.pending && state.result) {
        state.result->completed = nullptr;
        delete state.result;
        state.result = nullptr;
    }
    state.generation = maximumFieldReadbackGeneration_;
    state.completed = {};
    state.ready = false;
}

void WaveSimulationGpu::cancelMaximumFieldReadback() noexcept
{
    ++maximumFieldReadbackGeneration_;
    requestedMaximumFieldReadbackRevision_ = 0;
    maximumFieldReadbackRequested_ = false;
    if (!maximumFieldReadbackState_)
        return;
    MaximumFieldReadbackState &state = *maximumFieldReadbackState_;
    state.generation = maximumFieldReadbackGeneration_;
    state.completed = {};
    state.ready = false;
}

bool WaveSimulationGpu::maximumFieldReadbackPending() const noexcept
{
    return maximumFieldReadbackRequested_
           || (maximumFieldReadbackState_
               && maximumFieldReadbackState_->pending);
}

std::optional<WaveSimulationGpu::MaximumFieldReadback>
WaveSimulationGpu::takeMaximumFieldReadback()
{
    if (!maximumFieldReadbackState_
        || !maximumFieldReadbackState_->ready) {
        return std::nullopt;
    }
    MaximumFieldReadback result =
        std::move(maximumFieldReadbackState_->completed);
    maximumFieldReadbackState_->completed = {};
    maximumFieldReadbackState_->ready = false;
    return result;
}

void WaveSimulationGpu::recordBeforeGraphics(
    QRhiCommandBuffer *commandBuffer,
    QRhiResourceUpdateBatch *resourceUpdates)
{
    if (!commandBuffer)
        return;

    if (!resources_ || !resources_->rhi || !supported_) {
        if (resourceUpdates)
            commandBuffer->resourceUpdate(resourceUpdates);
        if (maximumFieldReadbackRequested_
            && maximumFieldReadbackState_
            && !maximumFieldReadbackState_->pending) {
            MaximumFieldReadbackState &state =
                *maximumFieldReadbackState_;
            state.completed = {};
            state.completed.requestRevision =
                requestedMaximumFieldReadbackRevision_;
            state.completed.uploadRevision = gpuRevision_;
            state.completed.cellCount = cellCount();
            state.completed.simulationTimeSeconds = timeSeconds_;
            state.completed.error = QStringLiteral(
                "The GPU backend is unavailable for maximum-field readback");
            state.ready = true;
            maximumFieldReadbackRequested_ = false;
        }
        return;
    }
    if (!resourceUpdates)
        resourceUpdates = resources_->rhi->nextResourceUpdateBatch();
    if (maximumFieldReadbackState_
        && !maximumFieldReadbackState_->pending
        && maximumFieldReadbackState_->result) {
        maximumFieldReadbackState_->result->completed = nullptr;
        delete maximumFieldReadbackState_->result;
        maximumFieldReadbackState_->result = nullptr;
    }

    const double stepStartSeconds = timeSeconds_;
    double stepEndSeconds = stepStartSeconds
                            + static_cast<double>(fixedTimeStepSeconds());
    float effectiveTimeStepSeconds = fixedTimeStepSeconds();
    const bool fieldSnapshotTransferPending =
        fieldSnapshotReadbackState_
        && (fieldSnapshotReadbackState_->pending
            || !fieldSnapshotReadbackState_->completed.empty());
    if (running_ && interactionPaused_) {
        stepEndSeconds = stepStartSeconds;
        effectiveTimeStepSeconds = 0.0f;
    }
    if (running_ && (fieldSnapshotDue_ || fieldSnapshotTransferPending
                     || mareographSampleDue_)) {
        stepEndSeconds = stepStartSeconds;
        effectiveTimeStepSeconds = 0.0f;
    }
    bool reachesEndTime = false;
    if (running_ && endTimeEnabled_) {
        const double remainingSeconds = endTimeSeconds_ - stepStartSeconds;
        if (remainingSeconds <= 0.0) {
            endTimeReached_ = true;
            setRunning(false);
            stepEndSeconds = stepStartSeconds;
            effectiveTimeStepSeconds = 0.0f;
        } else if (remainingSeconds
                   <= static_cast<double>(effectiveTimeStepSeconds)) {
            effectiveTimeStepSeconds =
                static_cast<float>(remainingSeconds);
            stepEndSeconds = endTimeSeconds_;
            reachesEndTime = true;
        }
    }
    bool reachesSnapshotTime = false;
    if (running_ && snapshotCaptureEnabled_
        && snapshotCaptureIntervalSeconds_ > 0U
        && !fieldSnapshotDue_ && !fieldSnapshotTransferPending) {
        const double remainingSeconds =
            nextSnapshotTimeSeconds_ - stepStartSeconds;
        if (remainingSeconds <= 1.0e-9) {
            fieldSnapshotDue_ = true;
            stepEndSeconds = stepStartSeconds;
            effectiveTimeStepSeconds = 0.0f;
        } else if (remainingSeconds
                   <= static_cast<double>(effectiveTimeStepSeconds) + 1.0e-9) {
            effectiveTimeStepSeconds = static_cast<float>(remainingSeconds);
            stepEndSeconds = nextSnapshotTimeSeconds_;
            reachesSnapshotTime = true;
            reachesEndTime = endTimeEnabled_
                             && std::abs(stepEndSeconds - endTimeSeconds_)
                                    <= 1.0e-9;
        }
    }

    ActiveSourceBatch activeSourceBatch;
    if (running_ && !scheduledSources_.empty()) {
        activeSourceBatch = activeSourcesForStep(
            scheduledSources_, stepStartSeconds, stepEndSeconds);
        for (const std::size_t sourceIndex :
             activeSourceBatch.scheduledIndices) {
            activateScheduledSource(sourceIndex);
        }
    }
    if (running_ && effectiveTimeStepSeconds > 0.0f
        && !activeCells_.empty()) {
        expandActiveCells(2U);
    }

    const bool resourcesReady = ensureGpuResources(resourceUpdates);
    const bool mareographResourcesReady =
        resourcesReady && ensureMareographResources(resourceUpdates);
    const bool snapshotUploadPending =
        maximumFieldSnapshotUploadPending();
    const bool snapshotPackThisFrame = fieldSnapshotDue_
                                       || reachesSnapshotTime;
    const bool snapshotUsesReduction = upload_
        && upload_->subdivisionLevel
               > visualizationSubdivisionForCalculation(
                   upload_->subdivisionLevel);
    const bool initializeThisFrame = resourcesReady && initializePending_;
    const bool packFullField = initializeThisFrame || snapshotUploadPending
                               || (snapshotPackThisFrame
                                   && !snapshotUsesReduction);
    const bool packExpected = resourcesReady
                              && (initializePending_ || snapshotUploadPending
                                  || snapshotPackThisFrame || displayDirty_
                                  || (running_ && ready_));
    if (packExpected && resources_->fieldStatisticsBuffer) {
        constexpr std::array<std::uint32_t, 4> clearedStatistics{};
        resourceUpdates->uploadStaticBuffer(
            resources_->fieldStatisticsBuffer.get(),
            0,
            fieldStatisticsBufferBytes,
            clearedStatistics.data());
    }
    if (resourcesReady) {
        if (initializeThisFrame && resources_->maximumBuffer
            && !resources_->clearedMaximumField.empty()) {
            resourceUpdates->uploadStaticBuffer(
                resources_->maximumBuffer.get(),
                0,
                static_cast<quint32>(resources_->clearedMaximumField.size()
                                     * sizeof(float)),
                resources_->clearedMaximumField.data());
        }
        if (uploadedActiveCellCount_ < activeCells_.size()) {
            const std::size_t appendedCount =
                activeCells_.size() - uploadedActiveCellCount_;
            resourceUpdates->uploadStaticBuffer(
                resources_->activeCellBuffer.get(),
                static_cast<quint32>(uploadedActiveCellCount_
                                     * sizeof(std::uint32_t)),
                static_cast<quint32>(appendedCount
                                     * sizeof(std::uint32_t)),
                activeCells_.data() + uploadedActiveCellCount_);
            uploadedActiveCellCount_ = activeCells_.size();
        }
        const WavePhysicalParameters physical =
            calculationStrategy_->physicalParameters();
        SimulationUniforms uniforms;
        uniforms.counts = {
            wetCellCount(),
            static_cast<std::uint32_t>(resources_->dispatchStrideX),
            static_cast<std::uint32_t>(resources_->displayWidth),
            snapshotPackThisFrame
                    || displayField_ == DisplayField::CurrentSurface
                ? 0U
                : 1U,
        };
        uniforms.physics = {
            effectiveTimeStepSeconds,
            physical.gravityMetresPerSecondSquared,
            physical.earthRadiusMetres,
            physical.linearDampingCoefficient,
        };
        uniforms.source = {
            sourceDirection_.x(),
            sourceDirection_.y(),
            sourceDirection_.z(),
            sourceAmplitudeMeters_,
        };
        uniforms.sourceShape = {
            sourceAngularRadiusRadians_,
            static_cast<float>(activeSourceBatch.gpuSources.size()),
            physical.earthAngularVelocityRadiansPerSecond,
            physical.minimumWaterDepthMetres,
        };
        uniforms.routing = {
            cellCount(),
            static_cast<std::uint32_t>(activeCells_.size()),
            packFullField ? 1U : 0U,
            mareographResourcesReady
                ? static_cast<std::uint32_t>(mareographCompactCells_.size())
                : 0U,
        };
        uniforms.geometry = {
            upload_ ? upload_->edgeMetricUnit : 0.0f,
            0.0f,
            0.0f,
            0.0f,
        };
        resourceUpdates->updateDynamicBuffer(resources_->uniformBuffer.get(),
                                             0,
                                             sizeof(uniforms),
                                             &uniforms);
        if (snapshotPackThisFrame
            && resources_->snapshotUniformBuffer
            && resources_->snapshotCellLevelShift > 0U) {
            SnapshotUniforms snapshotUniforms;
            snapshotUniforms.routing = {
                resources_->snapshotCellCount,
                static_cast<std::uint32_t>(resources_->dispatchStrideX),
                static_cast<std::uint32_t>(resources_->snapshotWidth),
                resources_->snapshotCellLevelShift,
            };
            resourceUpdates->updateDynamicBuffer(
                resources_->snapshotUniformBuffer.get(),
                0,
                sizeof(snapshotUniforms),
                &snapshotUniforms);
        }
        if (!activeSourceBatch.gpuSources.empty()) {
            resourceUpdates->uploadStaticBuffer(
                resources_->sourceBuffer.get(),
                0,
                static_cast<quint32>(activeSourceBatch.gpuSources.size()
                                     * sizeof(SourceGpu)),
                activeSourceBatch.gpuSources.data());
        }
    }
    commandBuffer->resourceUpdate(resourceUpdates);
    if (initializeThisFrame && resourcesReady
        && !resources_->clearedMaximumField.empty()) {
        std::vector<float>().swap(resources_->clearedMaximumField);
    }
    if (!resourcesReady) {
        if (snapshotUploadPending) {
            appliedMaximumFieldSnapshotRevision_ =
                requestedMaximumFieldSnapshotRevision_;
        }
        if (maximumFieldReadbackRequested_
            && maximumFieldReadbackState_
            && !maximumFieldReadbackState_->pending) {
            MaximumFieldReadbackState &state =
                *maximumFieldReadbackState_;
            state.completed = {};
            state.completed.requestRevision =
                requestedMaximumFieldReadbackRevision_;
            state.completed.uploadRevision = gpuRevision_;
            state.completed.cellCount = cellCount();
            state.completed.simulationTimeSeconds = timeSeconds_;
            state.completed.error = errorString_.isEmpty()
                                        ? QStringLiteral(
                                              "The maximum field is unavailable")
                                        : errorString_;
            state.ready = true;
            maximumFieldReadbackRequested_ = false;
        }
        return;
    }

    const std::uint32_t localWorkgroupSize =
        calculationStrategy_->physicalParameters().localWorkgroupSize;
    const auto dispatch = [this,
                           commandBuffer,
                           localWorkgroupSize](
                              QRhiComputePipeline *pipeline,
                              QRhiShaderResourceBindings *bindings,
                              std::uint32_t itemCount) {
        if (!pipeline || !bindings || itemCount == 0U)
            return false;
        const std::uint64_t totalGroups =
            (static_cast<std::uint64_t>(itemCount)
             + localWorkgroupSize - 1U)
            / localWorkgroupSize;
        const int dispatchX = static_cast<int>(
            std::min<std::uint64_t>(totalGroups,
                                    resources_->dispatchStrideX));
        const int dispatchY = static_cast<int>(
            (totalGroups + dispatchX - 1U) / dispatchX);
        commandBuffer->beginComputePass();
        commandBuffer->setComputePipeline(pipeline);
        commandBuffer->setShaderResources(bindings);
        commandBuffer->dispatch(dispatchX, dispatchY, 1);
        commandBuffer->endComputePass();
        return true;
    };
    const auto dispatchPass = [this,
                               &dispatch,
                               packFullField](WaveComputePass pass) {
        switch (pass) {
        case WaveComputePass::Initialize:
            return dispatch(resources_->initPipeline.get(),
                            resources_->initBindings.get(),
                            wetCellCount());
        case WaveComputePass::ApplySources:
            return dispatch(resources_->sourcePipeline.get(),
                            resources_->sourceBindings.get(),
                            static_cast<std::uint32_t>(activeCells_.size()));
        case WaveComputePass::ApplyCoriolisHalfStep:
            return dispatch(resources_->coriolisPipeline.get(),
                            resources_->coriolisBindings.get(),
                            static_cast<std::uint32_t>(activeCells_.size()));
        case WaveComputePass::StageOne:
            return dispatch(resources_->stageOnePipeline.get(),
                            resources_->stageOneBindings.get(),
                            static_cast<std::uint32_t>(activeCells_.size()));
        case WaveComputePass::StageTwo:
            return dispatch(resources_->stageTwoPipeline.get(),
                            resources_->stageTwoBindings.get(),
                            static_cast<std::uint32_t>(activeCells_.size()));
        case WaveComputePass::PackDisplay:
            return dispatch(resources_->packPipeline.get(),
                            resources_->packBindings.get(),
                            packFullField
                                ? cellCount()
                                : static_cast<std::uint32_t>(
                                      activeCells_.size()));
        }
        return false;
    };
    const auto dispatchSequence = [&dispatchPass](
                                      const WavePassSequence &sequence) {
        bool recorded = false;
        for (const WaveComputePass pass : sequence)
            recorded = dispatchPass(pass) || recorded;
        return recorded;
    };

    if (initializePending_) {
        dispatchSequence(calculationStrategy_->initializationPasses());
        initializePending_ = false;
        ready_ = true;
        displayDirty_ = true;
    }

    if (snapshotUploadPending && ready_ && resources_->maximumBuffer) {
        const std::size_t valueCount = maximumFieldSnapshot_->size();
        const std::size_t expectedCount = static_cast<std::size_t>(cellCount());
        const std::size_t byteCount = valueCount * sizeof(float);
        if (valueCount != expectedCount
            || byteCount > std::numeric_limits<quint32>::max()) {
            maximumFieldSnapshot_.reset();
            maximumFieldSnapshotMaximumMeters_ = 0.0f;
            requestedMaximumFieldSnapshotRevision_ = 0;
            appliedMaximumFieldSnapshotRevision_ = 0;
            setError(QStringLiteral(
                "Loaded maximum field does not match the GPU mesh"));
        } else {
            QRhiResourceUpdateBatch *snapshotUpdates =
                resources_->rhi->nextResourceUpdateBatch();
            snapshotUpdates->uploadStaticBuffer(
                resources_->maximumBuffer.get(),
                0,
                static_cast<quint32>(byteCount),
                maximumFieldSnapshot_->data());
            commandBuffer->resourceUpdate(snapshotUpdates);
            appliedMaximumFieldSnapshotRevision_ =
                requestedMaximumFieldSnapshotRevision_;
            displayDirty_ = true;
        }
    }

    if (running_ && ready_ && effectiveTimeStepSeconds > 0.0f) {
        const bool firstStep = timeSeconds_ <= 0.0;
        dispatchSequence(calculationStrategy_->timeStepPasses({
            !activeSourceBatch.gpuSources.empty(),
            coriolisEnabled_ && calculationStrategy_->supportsCoriolis(),
        }));
        timeSeconds_ = stepEndSeconds;
        if (solverStepsSinceDisplayPack_
            != std::numeric_limits<std::uint32_t>::max()) {
            ++solverStepsSinceDisplayPack_;
        }
        if (mareographResourcesReady)
            mareographSampleDue_ = true;
        displayDirty_ = true;
        if (reachesSnapshotTime) {
            fieldSnapshotDue_ = true;
            const double interval =
                static_cast<double>(snapshotCaptureIntervalSeconds_);
            do {
                nextSnapshotTimeSeconds_ += interval;
            } while (nextSnapshotTimeSeconds_ <= timeSeconds_ + 1.0e-9);
        }
        if (reachesEndTime) {
            endTimeReached_ = true;
            setRunning(false);
        }
        if (firstStep) {
            qInfo().noquote()
                << "Wave GPU solver completed its first step:"
                << activeCells_.size() << "active of"
                << wetCellCount() << "wet cells, dt"
                << effectiveTimeStepSeconds << "s";
        }
    }

    const bool displayPackExpectedThisFrame = displayDirty_ && ready_;
    const bool maximumTransferPending =
        maximumFieldReadbackState_
        && maximumFieldReadbackState_->pending;
    const bool fieldStatisticsReadbackDue =
        displayPackExpectedThisFrame
        && fieldStatisticsReadbackSupported_
        && resources_->fieldStatisticsBuffer
        && readbackState_
        && !readbackState_->pending
        && !maximumTransferPending
        && !snapshotPackThisFrame
        && (forceFieldStatisticsReadback_
            || packedFramesSinceStatisticsReadback_ == 0U);
    const bool validDisplaySampleRequest =
        requestedDisplaySampleCell_ != invalidDisplaySampleCell
        && requestedDisplaySampleCell_ < cellCount();
    const bool displaySampleReadbackDue =
        ready_
        && displaySampleReadbackSupported_
        && validDisplaySampleRequest
        && resources_->displayTexture
        && resources_->displaySampleTexture
        && displaySampleReadbackState_
        && !displaySampleReadbackState_->pending
        && !snapshotPackThisFrame
        && (displaySampleReadbackRequested_
            || (displayPackExpectedThisFrame && running_
                && packedFramesSinceDisplaySampleReadback_ == 0U));
    const bool prioritizeStatistics = fieldStatisticsReadbackDue
                                      && forceFieldStatisticsReadback_;
    if (fieldStatisticsReadbackDue && displaySampleReadbackDue) {
        forceFieldStatisticsReadback_ = true;
    }
    const bool reserveReadbackForUi =
        fieldStatisticsReadbackDue || displaySampleReadbackDue;
    const bool mareographTransferPending =
        mareographReadbackState_
        && std::any_of(
            mareographReadbackState_->entries.begin(),
            mareographReadbackState_->entries.end(),
            [](const MareographReadbackState::Slot &slot) {
                return slot.pending;
            });

    bool mareographReadbackScheduled = false;
    const bool otherReadbackPending =
        (readbackState_ && readbackState_->pending)
        || (displaySampleReadbackState_
            && displaySampleReadbackState_->pending)
        || (maximumFieldReadbackState_
            && maximumFieldReadbackState_->pending)
        || (fieldSnapshotReadbackState_
            && fieldSnapshotReadbackState_->pending);
    if (mareographSampleDue_ && mareographResourcesReady
        && !otherReadbackPending
        && (!reserveReadbackForUi || uiReadbackSinceMareograph_)
        && !snapshotPackThisFrame
        && mareographReadbackState_
        && resources_->mareographSampleTexture) {
        auto &readbackEntries = mareographReadbackState_->entries;
        const auto freeSlot = std::find_if(
            readbackEntries.begin(), readbackEntries.end(),
            [](const MareographReadbackState::Slot &slot) {
                return !slot.pending;
            });
        if (freeSlot != readbackEntries.end()) {
            if (freeSlot->result) {
                freeSlot->result->completed = nullptr;
                freeSlot->result.reset();
            }
            const std::size_t slotIndex = static_cast<std::size_t>(
                std::distance(readbackEntries.begin(), freeSlot));
            dispatch(resources_->mareographPipeline.get(),
                     resources_->mareographBindings.get(),
                     static_cast<std::uint32_t>(
                         mareographCompactCells_.size()));

            const std::shared_ptr<MareographReadbackState> sharedState =
                mareographReadbackState_;
            const std::uint64_t generation =
                mareographReadbackGeneration_;
            const std::uint64_t revision = mareographRevision_;
            const double sampleTimeSeconds = timeSeconds_;
            const std::size_t sampleCount =
                mareographCompactCells_.size();
            const std::shared_ptr<QRhiReadbackResult> result =
                std::make_shared<QRhiReadbackResult>();
            freeSlot->pending = true;
            freeSlot->result = result;
            result->completed = [sharedState,
                                 generation,
                                 revision,
                                 sampleTimeSeconds,
                                 sampleCount,
                                 slotIndex] {
                auto &slot = sharedState->entries[slotIndex];
                const std::shared_ptr<QRhiReadbackResult> completedResult =
                    slot.result;
                if (sharedState->generation == generation
                    && completedResult
                    && completedResult->data.size()
                           >= static_cast<qsizetype>(
                               sampleCount * sizeof(float))) {
                    MareographSample sample;
                    sample.mareographRevision = revision;
                    sample.simulationTimeSeconds = sampleTimeSeconds;
                    sample.heightsMeters.resize(sampleCount);
                    std::memcpy(sample.heightsMeters.data(),
                                completedResult->data.constData(),
                                sampleCount * sizeof(float));
                    sharedState->completed.push_back(std::move(sample));
                }
                slot.pending = false;
            };

            QRhiResourceUpdateBatch *mareographUpdates =
                resources_->rhi->nextResourceUpdateBatch();
            mareographUpdates->readBackTexture(
                QRhiReadbackDescription(
                    resources_->mareographSampleTexture.get()),
                result.get());
            commandBuffer->resourceUpdate(mareographUpdates);
            mareographReadbackScheduled = true;
            uiReadbackSinceMareograph_ = false;
            mareographSampleDue_ = false;
        }
    }

    const std::uint32_t displayStepInterval =
        upload_ && upload_->subdivisionLevel >= 11
            ? 4U
            : upload_ && upload_->subdivisionLevel == 10 ? 2U : 1U;
    const bool displayCadenceDue =
        solverStepsSinceDisplayPack_ >= displayStepInterval;
    const bool forceDisplayPack = initializeThisFrame
                                  || snapshotUploadPending
                                  || snapshotPackThisFrame
                                  || !running_
                                  || interactionPaused_
                                  || forceFieldStatisticsReadback_;
    bool packedDisplay = false;
    if (displayDirty_ && ready_
        && (forceDisplayPack || displayCadenceDue)) {
        packedDisplay = dispatchSequence(
            calculationStrategy_->displayPasses());
        displayDirty_ = false;
        solverStepsSinceDisplayPack_ = 0;
    }

    const bool reducedSnapshotReady = resources_->snapshotCellLevelShift > 0U
        && resources_->snapshotTexture && resources_->snapshotPipeline
        && resources_->snapshotBindings
        && resources_->snapshotCellCount > 0U;
    if (fieldSnapshotDue_ && ready_
        && (reducedSnapshotReady || resources_->displayTexture)
        && fieldSnapshotReadbackState_
        && !fieldSnapshotReadbackState_->pending
        && fieldSnapshotReadbackState_->completed.empty()
        && !(readbackState_ && readbackState_->pending)
        && !(displaySampleReadbackState_
             && displaySampleReadbackState_->pending)
        && !(maximumFieldReadbackState_
             && maximumFieldReadbackState_->pending)
        && !mareographReadbackScheduled
        && !mareographTransferPending) {
        FieldSnapshotReadbackState &state = *fieldSnapshotReadbackState_;
        if (state.result) {
            state.result->completed = nullptr;
            state.result.reset();
        }
        const std::uint64_t generation = fieldSnapshotReadbackGeneration_;
        const std::uint64_t uploadRevision = gpuRevision_;
        const double snapshotTimeSeconds = timeSeconds_;
        const std::uint32_t count = reducedSnapshotReady
            ? resources_->snapshotCellCount
            : cellCount();
        const std::uint32_t cellLevelShift = reducedSnapshotReady
            ? resources_->snapshotCellLevelShift
            : 0U;
        QRhiTexture *snapshotTexture = reducedSnapshotReady
            ? resources_->snapshotTexture.get()
            : resources_->displayTexture.get();
        if (reducedSnapshotReady) {
            dispatch(resources_->snapshotPipeline.get(),
                     resources_->snapshotBindings.get(),
                     count);
        }
        const std::shared_ptr<FieldSnapshotReadbackState> sharedState =
            fieldSnapshotReadbackState_;
        const std::shared_ptr<QRhiReadbackResult> result =
            std::make_shared<QRhiReadbackResult>();
        state.pending = true;
        state.result = result;
        fieldSnapshotDue_ = false;
        result->completed = [sharedState,
                             generation,
                             uploadRevision,
                             snapshotTimeSeconds,
                             count,
                             cellLevelShift] {
            const std::shared_ptr<QRhiReadbackResult> completedResult =
                sharedState->result;
            if (sharedState->generation == generation) {
                FieldSnapshot snapshot;
                snapshot.uploadRevision = uploadRevision;
                snapshot.simulationTimeSeconds = snapshotTimeSeconds;
                snapshot.cellLevelShift = cellLevelShift;
                try {
                    const std::size_t requiredBytes =
                        static_cast<std::size_t>(count) * sizeof(float);
                    if (!completedResult
                        || completedResult->data.size()
                               < static_cast<qsizetype>(requiredBytes)) {
                        snapshot.error = QStringLiteral(
                            "The GPU returned an incomplete wave snapshot");
                    } else {
                        for (std::uint32_t cell = 0; cell < count; ++cell) {
                            float value = 0.0f;
                            std::memcpy(
                                &value,
                                completedResult->data.constData()
                                    + static_cast<qsizetype>(cell)
                                          * static_cast<qsizetype>(sizeof(float)),
                                sizeof(value));
                            if (!std::isfinite(value)) {
                                snapshot.error = QStringLiteral(
                                    "The GPU wave snapshot contains a non-finite value");
                                break;
                            }
                            if (std::abs(value) > 1.0e20f || value == 0.0f)
                                continue;
                            if (std::abs(value)
                                > waveabs::maximumStoredHeightMeters) {
                                snapshot.error = QStringLiteral(
                                    "The GPU wave snapshot exceeds the supported range");
                                break;
                            }
                            snapshot.cellIndices.push_back(cell);
                            snapshot.heightMeters.push_back(value);
                            snapshot.maximumAbsoluteHeightMeters = std::max(
                                snapshot.maximumAbsoluteHeightMeters,
                                std::abs(value));
                        }
                        if (!snapshot.error.isEmpty()) {
                            snapshot.cellIndices.clear();
                            snapshot.heightMeters.clear();
                        }
                    }
                } catch (const std::bad_alloc &) {
                    snapshot.error = QStringLiteral(
                        "There is not enough memory to retain the wave snapshot");
                } catch (...) {
                    snapshot.error = QStringLiteral(
                        "The wave snapshot could not be prepared");
                }
                sharedState->completed.push_back(std::move(snapshot));
            }
            sharedState->pending = false;
        };

        QRhiResourceUpdateBatch *snapshotUpdates =
            resources_->rhi->nextResourceUpdateBatch();
        snapshotUpdates->readBackTexture(
            QRhiReadbackDescription(snapshotTexture),
            result.get());
        commandBuffer->resourceUpdate(snapshotUpdates);
        if (displayField_ != DisplayField::CurrentSurface)
            displayDirty_ = true;
        const double interval =
            static_cast<double>(snapshotCaptureIntervalSeconds_);
        while (interval > 0.0
               && nextSnapshotTimeSeconds_ <= timeSeconds_ + 1.0e-9) {
            nextSnapshotTimeSeconds_ += interval;
        }
    }

    if (packedDisplay && fieldStatisticsReadbackSupported_
        && resources_->fieldStatisticsBuffer && readbackState_) {
        const bool forcedReadback = forceFieldStatisticsReadback_;
        const bool readbackDue = forcedReadback
                                 || packedFramesSinceStatisticsReadback_ == 0U;
        packedFramesSinceStatisticsReadback_ =
            (packedFramesSinceStatisticsReadback_ + 1U)
            % fieldStatisticsReadbackPeriod;

        ReadbackState &state = *readbackState_;
        if (!state.pending && state.result) {
            state.result->completed = nullptr;
            state.result.reset();
        }
        if (readbackDue && !state.pending && !maximumTransferPending
            && !(fieldSnapshotReadbackState_
                 && fieldSnapshotReadbackState_->pending)
            && (!displaySampleReadbackDue || prioritizeStatistics)
            && !(displaySampleReadbackState_
                 && displaySampleReadbackState_->pending)
            && !mareographReadbackScheduled
            && !mareographTransferPending) {
            const bool forcedRefresh = forcedReadback;
            const std::shared_ptr<ReadbackState> sharedState = readbackState_;
            const std::uint64_t generation = fieldStatisticsGeneration_;
            const std::shared_ptr<QRhiReadbackResult> result =
                std::make_shared<QRhiReadbackResult>();
            state.pending = true;
            state.forcedRefreshPending = forcedRefresh;
            state.result = result;
            result->completed = [sharedState, generation, forcedRefresh] {
                const std::shared_ptr<QRhiReadbackResult> completedResult =
                    sharedState->result;
                if (sharedState->generation == generation
                    && completedResult
                    && completedResult->data.size()
                           >= static_cast<qsizetype>(
                               fieldStatisticsReadbackBytes)) {
                    std::array<std::uint32_t, 2> bits{};
                    std::memcpy(bits.data(),
                                completedResult->data.constData(),
                                fieldStatisticsReadbackBytes);
                    std::array<float, 2> maxima{};
                    std::memcpy(maxima.data(), bits.data(), sizeof(maxima));
                    if (std::isfinite(maxima[0]) && maxima[0] >= 0.0f
                        && std::isfinite(maxima[1]) && maxima[1] >= 0.0f) {
                        sharedState->currentMaximumMeters = maxima[0];
                        sharedState->historicalMaximumMeters = maxima[1];
                        sharedState->ready = true;
                    }
                }
                if (forcedRefresh)
                    sharedState->forcedRefreshPending = false;
                sharedState->pending = false;
            };

            QRhiResourceUpdateBatch *readbackUpdates =
                resources_->rhi->nextResourceUpdateBatch();
            readbackUpdates->readBackBuffer(
                resources_->fieldStatisticsBuffer.get(),
                0,
                fieldStatisticsReadbackBytes,
                result.get());
            commandBuffer->resourceUpdate(readbackUpdates);
            uiReadbackSinceMareograph_ = true;
            if (forcedRefresh)
                forceFieldStatisticsReadback_ = false;
        }

        if (forceFieldStatisticsReadback_)
            displayDirty_ = true;
    }

    if (ready_ && displaySampleReadbackSupported_
        && validDisplaySampleRequest
        && resources_->displayTexture
        && resources_->displaySampleTexture
        && displaySampleReadbackState_) {
        const bool forcedReadback = displaySampleReadbackRequested_;
        const bool readbackDue =
            forcedReadback
            || (packedDisplay && running_
                && packedFramesSinceDisplaySampleReadback_ == 0U);
        if (packedDisplay) {
            packedFramesSinceDisplaySampleReadback_ =
                (packedFramesSinceDisplaySampleReadback_ + 1U)
                % displaySampleReadbackPeriod;
        }

        DisplaySampleReadbackState &state =
            *displaySampleReadbackState_;
        if (!state.pending && state.result) {
            state.result->completed = nullptr;
            state.result.reset();
        }
        if (readbackDue && !state.pending
            && !(readbackState_ && readbackState_->pending)
            && !maximumTransferPending
            && !(fieldSnapshotReadbackState_
                 && fieldSnapshotReadbackState_->pending)
            && !mareographReadbackScheduled
            && !mareographTransferPending) {
            const std::shared_ptr<DisplaySampleReadbackState> sharedState =
                displaySampleReadbackState_;
            const std::uint64_t generation = displaySampleGeneration_;
            const std::uint64_t requestRevision =
                requestedDisplaySampleRevision_;
            const std::uint32_t requestedCell =
                requestedDisplaySampleCell_;
            const DisplayField requestedField = displayField_;
            const std::shared_ptr<QRhiReadbackResult> result =
                std::make_shared<QRhiReadbackResult>();
            state.pending = true;
            state.result = result;
            result->completed = [sharedState,
                                 generation,
                                 requestRevision,
                                 requestedCell,
                                 requestedField] {
                const std::shared_ptr<QRhiReadbackResult> completedResult =
                    sharedState->result;
                const bool stillRequested =
                    sharedState->generation == generation
                    && sharedState->requestedRevision == requestRevision
                    && sharedState->requestedCell == requestedCell
                    && sharedState->requestedField == requestedField;
                if (stillRequested && completedResult
                    && completedResult->data.size()
                           >= static_cast<qsizetype>(sizeof(float))) {
                    float value = 0.0f;
                    std::memcpy(&value,
                                completedResult->data.constData(),
                                sizeof(value));
                    if (std::isfinite(value) && std::abs(value) <= 1.0e20f) {
                        sharedState->valueMeters = value;
                        sharedState->completedRevision = requestRevision;
                        sharedState->completedCell = requestedCell;
                        sharedState->completedField = requestedField;
                        sharedState->ready = true;
                    } else {
                        sharedState->ready = false;
                    }
                }
                sharedState->pending = false;
            };

            QRhiTextureCopyDescription copyDescription;
            copyDescription.setPixelSize(QSize(1, 1));
            copyDescription.setSourceTopLeft(
                QPoint(static_cast<int>(requestedCell
                                        % static_cast<std::uint32_t>(
                                            resources_->displayWidth)),
                       static_cast<int>(requestedCell
                                        / static_cast<std::uint32_t>(
                                            resources_->displayWidth))));
            QRhiResourceUpdateBatch *sampleUpdates =
                resources_->rhi->nextResourceUpdateBatch();
            sampleUpdates->copyTexture(
                resources_->displaySampleTexture.get(),
                resources_->displayTexture.get(),
                copyDescription);
            sampleUpdates->readBackTexture(
                QRhiReadbackDescription(
                    resources_->displaySampleTexture.get()),
                result.get());
            commandBuffer->resourceUpdate(sampleUpdates);
            uiReadbackSinceMareograph_ = true;
            displaySampleReadbackRequested_ = false;
        } else if (readbackDue) {
            displaySampleReadbackRequested_ = true;
        }

    }

    if (maximumFieldReadbackRequested_ && maximumFieldReadbackState_) {
        MaximumFieldReadbackState &state = *maximumFieldReadbackState_;
        if (!state.pending) {
            const std::uint64_t requestRevision =
                requestedMaximumFieldReadbackRevision_;
            const auto completeWithError = [this,
                                            &state,
                                            requestRevision](QString error) {
                state.completed = {};
                state.completed.requestRevision = requestRevision;
                state.completed.uploadRevision = gpuRevision_;
                state.completed.cellCount = cellCount();
                state.completed.simulationTimeSeconds = timeSeconds_;
                state.completed.error = std::move(error);
                state.ready = true;
                maximumFieldReadbackRequested_ = false;
            };

            if (!fieldStatisticsReadbackSupported_) {
                completeWithError(QStringLiteral(
                    "The active GPU backend cannot read storage buffers"));
            } else if (running_) {
                completeWithError(QStringLiteral(
                    "The maximum field can only be exported while paused"));
            } else if (!ready_ || !resources_->maximumBuffer) {
                completeWithError(QStringLiteral(
                    "The maximum field is not ready for export"));
            } else if ((readbackState_ && readbackState_->pending)
                       || mareographReadbackPending()
                       || fieldSnapshotReadbackPending()) {
            } else {
                const std::uint32_t count = cellCount();
                const quint32 byteCount = static_cast<quint32>(
                    static_cast<std::uint64_t>(count) * sizeof(float));
                const std::uint64_t generation =
                    maximumFieldReadbackGeneration_;
                const std::uint64_t uploadRevision = gpuRevision_;
                const double simulationTimeSeconds = timeSeconds_;
                const std::shared_ptr<MaximumFieldReadbackState> sharedState =
                    maximumFieldReadbackState_;
                QRhiReadbackResult *const result =
                    new (std::nothrow) QRhiReadbackResult;
                if (!result) {
                    completeWithError(QStringLiteral(
                        "There is not enough memory to start the maximum-field readback"));
                    return;
                }
                state.result = result;
                state.pending = true;
                maximumFieldReadbackRequested_ = false;
                result->completed = [sharedState,
                                     generation,
                                     requestRevision,
                                     uploadRevision,
                                     count,
                                     byteCount,
                                     simulationTimeSeconds,
                                     result] {
                    const bool current =
                        sharedState->generation == generation;
                    MaximumFieldReadback completed;
                    completed.requestRevision = requestRevision;
                    completed.uploadRevision = uploadRevision;
                    completed.cellCount = count;
                    completed.simulationTimeSeconds = simulationTimeSeconds;
                    if (current) {
                        if (result->data.size()
                            < static_cast<qsizetype>(byteCount)) {
                            completed.error = QStringLiteral(
                                "The GPU returned an incomplete maximum field");
                        } else {
                            completed.valueBytes = std::move(result->data);
                        }
                        sharedState->completed = std::move(completed);
                        sharedState->ready = true;
                    }
                    sharedState->pending = false;
                    if (sharedState->result == result)
                        sharedState->result = nullptr;
                    delete result;
                };

                QRhiResourceUpdateBatch *maximumUpdates =
                    resources_->rhi->nextResourceUpdateBatch();
                maximumUpdates->readBackBuffer(resources_->maximumBuffer.get(),
                                               0,
                                               byteCount,
                                               result);
                commandBuffer->resourceUpdate(maximumUpdates);
            }
        }
    }
}

QRhiTexture *WaveSimulationGpu::displayTexture() const noexcept
{
    return resources_ ? resources_->displayTexture.get() : nullptr;
}

QRhiSampler *WaveSimulationGpu::displaySampler() const noexcept
{
    return resources_ ? resources_->displaySampler.get() : nullptr;
}

QRhiBuffer *WaveSimulationGpu::maximumBuffer() const noexcept
{
    return resources_ ? resources_->maximumBuffer.get() : nullptr;
}

float WaveSimulationGpu::fixedTimeStepSeconds() const noexcept
{
    return upload_ ? upload_->fixedTimeStepSeconds : 0.0f;
}

std::uint32_t WaveSimulationGpu::cellCount() const noexcept
{
    return upload_ ? upload_->globalCellCount : 0U;
}

std::uint32_t WaveSimulationGpu::wetCellCount() const noexcept
{
    return upload_ ? upload_->wetCellCount : 0U;
}

bool WaveSimulationGpu::ensureGpuResources(
    QRhiResourceUpdateBatch *resourceUpdates)
{
    if (uploadFailed_ && failedRevision_ == requestedRevision_)
        return false;
    if (!upload_ || upload_->cells.empty()) {
        setUploadError(QStringLiteral("Wave solver has no simulation mesh"));
        return false;
    }
    if (!calculationStrategy_
        || upload_->calculationStrategyId != calculationStrategy_->id()) {
        setUploadError(QStringLiteral(
            "Wave mesh was prepared for a different calculation strategy"));
        return false;
    }
    const int snapshotVisualizationSubdivision =
        visualizationSubdivisionForCalculation(upload_->subdivisionLevel);
    const std::uint32_t expectedSnapshotShift = static_cast<std::uint32_t>(
        2 * std::max(0, upload_->subdivisionLevel
                            - snapshotVisualizationSubdivision));
    const bool snapshotReductionReady = expectedSnapshotShift == 0U
        || (resources_->snapshotUniformBuffer
            && resources_->snapshotTexture
            && resources_->snapshotBindings
            && resources_->snapshotPipeline
            && resources_->snapshotCellLevelShift
                   == expectedSnapshotShift);
    if (gpuUploadValid_
        && gpuRevision_ == requestedRevision_
        && resources_->geometryBuffer
        && resources_->edgeMetricBuffer
        && resources_->stateBuffer
        && resources_->stageBuffer
        && resources_->maximumBuffer
        && resources_->fieldStatisticsBuffer
        && resources_->uniformBuffer
        && resources_->sourceBuffer
        && resources_->activeCellBuffer
        && resources_->globalToCompactBuffer
        && resources_->displayTexture
        && resources_->displaySampler
        && resources_->initPipeline
        && resources_->stageOnePipeline
        && resources_->stageTwoPipeline
        && resources_->sourcePipeline
        && (!calculationStrategy_->supportsCoriolis()
            || resources_->coriolisPipeline)
        && resources_->packPipeline) {
        return snapshotReductionReady;
    }

    resources_->clearSimulationObjects();
    gpuMareographRevision_ = 0;
    mareographSampleDue_ = false;
    resetMareographReadback();
    resetFieldStatistics();
    displaySampleReadbackSupported_ = false;
    resetDisplaySampleReadback();
    ready_ = false;
    initializePending_ = true;
    displayDirty_ = true;
    gpuRevision_ = 0;
    gpuUploadValid_ = false;

    const std::uint64_t geometryCount = upload_->cells.size();
    const std::uint64_t simulationCount = upload_->wetCellCount;
    const std::uint64_t globalCount = upload_->globalCellCount;
    if (geometryCount > std::numeric_limits<std::uint32_t>::max()
        || simulationCount == 0U || globalCount == 0U
        || upload_->globalToCompact.size() != globalCount
        || upload_->edgeMetrics.size() != simulationCount
        || !(upload_->edgeMetricUnit > 0.0f)) {
        setUploadError(QStringLiteral("Wave mesh exceeds 32-bit cell indexing"));
        return false;
    }
    const std::uint64_t geometryBytes = geometryCount * sizeof(CellGpu);
    const std::uint64_t edgeMetricBytes =
        simulationCount * sizeof(EdgeMetricsGpu);
    const std::uint64_t stateBytes =
        simulationCount * sizeof(std::array<float, 4>);
    const std::uint64_t maximumBytes = globalCount * sizeof(float);
    const std::uint64_t activeCellBytes =
        simulationCount * sizeof(std::uint32_t);
    const std::uint64_t globalMapBytes =
        globalCount * sizeof(std::uint32_t);
    if (geometryBytes > std::numeric_limits<quint32>::max()
        || edgeMetricBytes > std::numeric_limits<quint32>::max()
        || stateBytes > std::numeric_limits<quint32>::max()
        || maximumBytes > std::numeric_limits<quint32>::max()
        || activeCellBytes > std::numeric_limits<quint32>::max()
        || globalMapBytes > std::numeric_limits<quint32>::max()) {
        setUploadError(QStringLiteral("A wave GPU buffer exceeds the QRhi 4 GiB limit"));
        return false;
    }
    try {
        resources_->clearedMaximumField.assign(
            static_cast<std::size_t>(globalCount), 0.0f);
    } catch (const std::bad_alloc &) {
        resources_->clearSimulationObjects();
        setUploadError(QStringLiteral(
            "There is not enough memory to initialize the maximum field"));
        return false;
    }

    QRhi *rhi = resources_->rhi;
    const auto createBuffer = [rhi](QRhiBuffer::Type type,
                                    QRhiBuffer::UsageFlags usage,
                                    quint32 byteSize)
        -> std::unique_ptr<QRhiBuffer> {
        std::unique_ptr<QRhiBuffer> buffer(
            rhi->newBuffer(type, usage, byteSize));
        if (!buffer || !buffer->create())
            return {};
        return buffer;
    };

    resources_->geometryBuffer = createBuffer(
        QRhiBuffer::Static,
        QRhiBuffer::StorageBuffer,
        static_cast<quint32>(geometryBytes));
    resources_->edgeMetricBuffer = createBuffer(
        QRhiBuffer::Static,
        QRhiBuffer::StorageBuffer,
        static_cast<quint32>(edgeMetricBytes));
    resources_->stateBuffer = createBuffer(
        QRhiBuffer::Static,
        QRhiBuffer::StorageBuffer,
        static_cast<quint32>(stateBytes));
    resources_->stageBuffer = createBuffer(
        QRhiBuffer::Static,
        QRhiBuffer::StorageBuffer,
        static_cast<quint32>(stateBytes));
    resources_->maximumBuffer = createBuffer(
        QRhiBuffer::Static,
        QRhiBuffer::StorageBuffer,
        static_cast<quint32>(maximumBytes));
    resources_->fieldStatisticsBuffer = createBuffer(
        QRhiBuffer::Static,
        QRhiBuffer::StorageBuffer,
        fieldStatisticsBufferBytes);
    resources_->uniformBuffer = createBuffer(
        QRhiBuffer::Dynamic,
        QRhiBuffer::UniformBuffer,
        sizeof(SimulationUniforms));
    if (expectedSnapshotShift > 0U) {
        resources_->snapshotUniformBuffer = createBuffer(
            QRhiBuffer::Dynamic,
            QRhiBuffer::UniformBuffer,
            sizeof(SnapshotUniforms));
    }
    resources_->sourceBuffer = createBuffer(
        QRhiBuffer::Static,
        QRhiBuffer::StorageBuffer,
        static_cast<quint32>(maximumScheduledSourceBlocks
                             * sizeof(SourceGpu)));
    resources_->activeCellBuffer = createBuffer(
        QRhiBuffer::Static,
        QRhiBuffer::StorageBuffer,
        static_cast<quint32>(activeCellBytes));
    resources_->globalToCompactBuffer = createBuffer(
        QRhiBuffer::Static,
        QRhiBuffer::StorageBuffer,
        static_cast<quint32>(globalMapBytes));
    if (!resources_->geometryBuffer
        || !resources_->edgeMetricBuffer
        || !resources_->stateBuffer
        || !resources_->stageBuffer
        || !resources_->maximumBuffer
        || !resources_->fieldStatisticsBuffer
        || !resources_->uniformBuffer
        || (expectedSnapshotShift > 0U
            && !resources_->snapshotUniformBuffer)
        || !resources_->sourceBuffer
        || !resources_->activeCellBuffer
        || !resources_->globalToCompactBuffer) {
        resources_->clearSimulationObjects();
        setUploadError(QStringLiteral("Failed to create a wave GPU buffer"));
        return false;
    }

    const int maximumTextureSize = rhi->resourceLimit(QRhi::TextureSizeMax);
    if (maximumTextureSize <= 0) {
        resources_->clearSimulationObjects();
        setUploadError(QStringLiteral("The GPU reported an invalid texture size limit"));
        return false;
    }
    int displayWidth = std::min(2048, maximumTextureSize);
    int displayHeight = static_cast<int>((globalCount + displayWidth - 1U)
                                         / displayWidth);
    if (displayHeight > maximumTextureSize) {
        displayWidth = maximumTextureSize;
        displayHeight = static_cast<int>((globalCount + displayWidth - 1U)
                                         / displayWidth);
    }
    if (displayWidth <= 0 || displayHeight <= 0
        || displayHeight > maximumTextureSize) {
        resources_->clearSimulationObjects();
        setUploadError(QStringLiteral("Wave display texture exceeds GPU limits"));
        return false;
    }

    resources_->displayTexture.reset(rhi->newTexture(
        QRhiTexture::R32F,
        QSize(displayWidth, displayHeight),
        1,
        QRhiTexture::UsedWithLoadStore
            | QRhiTexture::UsedAsTransferSource));
    if (!resources_->displayTexture
        || !resources_->displayTexture->create()) {
        resources_->clearSimulationObjects();
        setUploadError(QStringLiteral("Failed to create the wave display texture"));
        return false;
    }
    if (expectedSnapshotShift > 0U) {
        const std::uint64_t reducedCount = globalCount >> expectedSnapshotShift;
        int snapshotWidth = std::min(2048, maximumTextureSize);
        int snapshotHeight = static_cast<int>(
            (reducedCount + static_cast<std::uint64_t>(snapshotWidth) - 1U)
            / static_cast<std::uint64_t>(snapshotWidth));
        if (snapshotHeight > maximumTextureSize) {
            snapshotWidth = maximumTextureSize;
            snapshotHeight = static_cast<int>(
                (reducedCount + static_cast<std::uint64_t>(snapshotWidth) - 1U)
                / static_cast<std::uint64_t>(snapshotWidth));
        }
        if (reducedCount == 0U
            || reducedCount > std::numeric_limits<std::uint32_t>::max()
            || snapshotWidth <= 0 || snapshotHeight <= 0
            || snapshotHeight > maximumTextureSize) {
            resources_->clearSimulationObjects();
            setUploadError(QStringLiteral(
                "Reduced wave snapshot texture exceeds GPU limits"));
            return false;
        }
        resources_->snapshotTexture.reset(rhi->newTexture(
            QRhiTexture::R32F,
            QSize(snapshotWidth, snapshotHeight),
            1,
            QRhiTexture::UsedWithLoadStore
                | QRhiTexture::UsedAsTransferSource));
        if (!resources_->snapshotTexture
            || !resources_->snapshotTexture->create()) {
            resources_->clearSimulationObjects();
            setUploadError(QStringLiteral(
                "Failed to create the reduced wave snapshot texture"));
            return false;
        }
        resources_->snapshotWidth = snapshotWidth;
        resources_->snapshotHeight = snapshotHeight;
        resources_->snapshotCellCount = static_cast<std::uint32_t>(reducedCount);
        resources_->snapshotCellLevelShift = expectedSnapshotShift;
    }
    resources_->displaySampleTexture.reset(rhi->newTexture(
        QRhiTexture::R32F,
        QSize(1, 1),
        1,
        QRhiTexture::UsedAsTransferSource));
    displaySampleReadbackSupported_ =
        resources_->displaySampleTexture
        && resources_->displaySampleTexture->create();
    if (!displaySampleReadbackSupported_) {
        resources_->displaySampleTexture.reset();
        qWarning().noquote()
            << "Exact wave hover sampling is unavailable on this GPU backend";
    } else if (requestedDisplaySampleCell_ != invalidDisplaySampleCell) {
        displaySampleReadbackRequested_ = true;
    }
    resources_->displaySampler.reset(rhi->newSampler(
        QRhiSampler::Nearest,
        QRhiSampler::Nearest,
        QRhiSampler::None,
        QRhiSampler::ClampToEdge,
        QRhiSampler::ClampToEdge));
    if (!resources_->displaySampler
        || !resources_->displaySampler->create()) {
        resources_->clearSimulationObjects();
        setUploadError(QStringLiteral("Failed to create the wave display sampler"));
        return false;
    }

    const auto createBindings = [rhi](
                                    std::initializer_list<QRhiShaderResourceBinding>
                                        bindings)
        -> std::unique_ptr<QRhiShaderResourceBindings> {
        std::unique_ptr<QRhiShaderResourceBindings> result(
            rhi->newShaderResourceBindings());
        if (!result)
            return {};
        result->setBindings(bindings);
        if (!result->create())
            return {};
        return result;
    };
    constexpr auto computeStage = QRhiShaderResourceBinding::ComputeStage;
    resources_->initBindings = createBindings({
        QRhiShaderResourceBinding::uniformBuffer(
            0, computeStage, resources_->uniformBuffer.get()),
        QRhiShaderResourceBinding::bufferLoad(
            1, computeStage, resources_->geometryBuffer.get()),
        QRhiShaderResourceBinding::bufferStore(
            2, computeStage, resources_->stateBuffer.get()),
        QRhiShaderResourceBinding::bufferStore(
            3, computeStage, resources_->stageBuffer.get()),
        QRhiShaderResourceBinding::bufferStore(
            4, computeStage, resources_->maximumBuffer.get()),
    });
    resources_->stageOneBindings = createBindings({
        QRhiShaderResourceBinding::uniformBuffer(
            0, computeStage, resources_->uniformBuffer.get()),
        QRhiShaderResourceBinding::bufferLoad(
            1, computeStage, resources_->geometryBuffer.get()),
        QRhiShaderResourceBinding::bufferLoad(
            2, computeStage, resources_->stateBuffer.get()),
        QRhiShaderResourceBinding::bufferStore(
            3, computeStage, resources_->stageBuffer.get()),
        QRhiShaderResourceBinding::bufferLoad(
            4, computeStage, resources_->activeCellBuffer.get()),
        QRhiShaderResourceBinding::bufferLoad(
            5, computeStage, resources_->edgeMetricBuffer.get()),
    });
    resources_->stageTwoBindings = createBindings({
        QRhiShaderResourceBinding::uniformBuffer(
            0, computeStage, resources_->uniformBuffer.get()),
        QRhiShaderResourceBinding::bufferLoad(
            1, computeStage, resources_->geometryBuffer.get()),
        QRhiShaderResourceBinding::bufferLoadStore(
            2, computeStage, resources_->stateBuffer.get()),
        QRhiShaderResourceBinding::bufferLoad(
            3, computeStage, resources_->stageBuffer.get()),
        QRhiShaderResourceBinding::bufferLoadStore(
            4, computeStage, resources_->maximumBuffer.get()),
        QRhiShaderResourceBinding::bufferLoad(
            5, computeStage, resources_->activeCellBuffer.get()),
        QRhiShaderResourceBinding::bufferLoad(
            6, computeStage, resources_->edgeMetricBuffer.get()),
    });
    resources_->sourceBindings = createBindings({
        QRhiShaderResourceBinding::uniformBuffer(
            0, computeStage, resources_->uniformBuffer.get()),
        QRhiShaderResourceBinding::bufferLoad(
            1, computeStage, resources_->geometryBuffer.get()),
        QRhiShaderResourceBinding::bufferLoadStore(
            2, computeStage, resources_->stateBuffer.get()),
        QRhiShaderResourceBinding::bufferLoad(
            3, computeStage, resources_->sourceBuffer.get()),
        QRhiShaderResourceBinding::bufferLoadStore(
            4, computeStage, resources_->maximumBuffer.get()),
        QRhiShaderResourceBinding::bufferLoad(
            5, computeStage, resources_->activeCellBuffer.get()),
    });
    if (calculationStrategy_->supportsCoriolis()) {
        resources_->coriolisBindings = createBindings({
            QRhiShaderResourceBinding::uniformBuffer(
                0, computeStage, resources_->uniformBuffer.get()),
            QRhiShaderResourceBinding::bufferLoad(
                1, computeStage, resources_->geometryBuffer.get()),
            QRhiShaderResourceBinding::bufferLoadStore(
                2, computeStage, resources_->stateBuffer.get()),
            QRhiShaderResourceBinding::bufferLoad(
                3, computeStage, resources_->activeCellBuffer.get()),
        });
    }
    resources_->packBindings = createBindings({
        QRhiShaderResourceBinding::uniformBuffer(
            0, computeStage, resources_->uniformBuffer.get()),
        QRhiShaderResourceBinding::bufferLoad(
            1, computeStage, resources_->stateBuffer.get()),
        QRhiShaderResourceBinding::bufferLoad(
            2, computeStage, resources_->maximumBuffer.get()),
        QRhiShaderResourceBinding::imageStore(
            3, computeStage, resources_->displayTexture.get(), 0),
        QRhiShaderResourceBinding::bufferLoad(
            4, computeStage, resources_->geometryBuffer.get()),
        QRhiShaderResourceBinding::bufferLoadStore(
            5, computeStage, resources_->fieldStatisticsBuffer.get()),
        QRhiShaderResourceBinding::bufferLoad(
            6, computeStage, resources_->activeCellBuffer.get()),
        QRhiShaderResourceBinding::bufferLoad(
            7, computeStage, resources_->globalToCompactBuffer.get()),
    });
    if (expectedSnapshotShift > 0U) {
        resources_->snapshotBindings = createBindings({
            QRhiShaderResourceBinding::uniformBuffer(
                0, computeStage, resources_->snapshotUniformBuffer.get()),
            QRhiShaderResourceBinding::bufferLoad(
                1, computeStage, resources_->stateBuffer.get()),
            QRhiShaderResourceBinding::bufferLoad(
                2, computeStage, resources_->globalToCompactBuffer.get()),
            QRhiShaderResourceBinding::imageStore(
                3, computeStage, resources_->snapshotTexture.get(), 0),
        });
    }
    if (!resources_->initBindings
        || !resources_->stageOneBindings
        || !resources_->stageTwoBindings
        || !resources_->sourceBindings
        || (calculationStrategy_->supportsCoriolis()
            && !resources_->coriolisBindings)
        || !resources_->packBindings
        || (expectedSnapshotShift > 0U
            && !resources_->snapshotBindings)) {
        resources_->clearSimulationObjects();
        setUploadError(QStringLiteral("Failed to create wave shader bindings"));
        return false;
    }

    const auto createPipeline = [rhi](
                                    const QString &shaderPath,
                                    QRhiShaderResourceBindings *bindings)
        -> std::unique_ptr<QRhiComputePipeline> {
        const QShader shader = loadShader(shaderPath);
        if (!shader.isValid())
            return {};
        std::unique_ptr<QRhiComputePipeline> pipeline(
            rhi->newComputePipeline());
        if (!pipeline)
            return {};
        pipeline->setShaderStage({QRhiShaderStage::Compute, shader});
        pipeline->setShaderResourceBindings(bindings);
        if (!pipeline->create())
            return {};
        return pipeline;
    };
    const WaveShaderSet shaders = calculationStrategy_->shaders();
    resources_->initPipeline = createPipeline(
        shaders.initialize,
        resources_->initBindings.get());
    resources_->stageOnePipeline = createPipeline(
        shaders.stageOne,
        resources_->stageOneBindings.get());
    resources_->stageTwoPipeline = createPipeline(
        shaders.stageTwo,
        resources_->stageTwoBindings.get());
    resources_->sourcePipeline = createPipeline(
        shaders.applySources,
        resources_->sourceBindings.get());
    if (calculationStrategy_->supportsCoriolis()) {
        resources_->coriolisPipeline = createPipeline(
            shaders.applyCoriolis,
            resources_->coriolisBindings.get());
    }
    resources_->packPipeline = createPipeline(
        shaders.packDisplay,
        resources_->packBindings.get());
    if (expectedSnapshotShift > 0U) {
        resources_->snapshotPipeline = createPipeline(
            QStringLiteral(
                ":/deep_sea_waves/shaders/wave_snapshot_reduce.comp.qsb"),
            resources_->snapshotBindings.get());
    }
    if (!resources_->initPipeline
        || !resources_->stageOnePipeline
        || !resources_->stageTwoPipeline
        || !resources_->sourcePipeline
        || (calculationStrategy_->supportsCoriolis()
            && !resources_->coriolisPipeline)
        || !resources_->packPipeline
        || (expectedSnapshotShift > 0U
            && !resources_->snapshotPipeline)) {
        resources_->clearSimulationObjects();
        setUploadError(QStringLiteral("Failed to load or create a wave compute pipeline"));
        return false;
    }

    const std::uint32_t localWorkgroupSize =
        calculationStrategy_->physicalParameters().localWorkgroupSize;
    const std::uint64_t totalGroups =
        (globalCount + localWorkgroupSize - 1U) / localWorkgroupSize;
    const int maximumGroups = rhi->resourceLimit(
        QRhi::MaxThreadGroupsPerDimension);
    if (maximumGroups <= 0) {
        resources_->clearSimulationObjects();
        setUploadError(QStringLiteral("The GPU reported an invalid compute dispatch limit"));
        return false;
    }
    const int dispatchX = static_cast<int>(
        std::min<std::uint64_t>(totalGroups, maximumGroups));
    const int dispatchY = static_cast<int>(
        (totalGroups + dispatchX - 1U) / dispatchX);
    if (dispatchX <= 0 || dispatchY <= 0 || dispatchY > maximumGroups) {
        resources_->clearSimulationObjects();
        setUploadError(QStringLiteral("Wave dispatch exceeds GPU workgroup limits"));
        return false;
    }

    resources_->dispatchStrideX = dispatchX;
    resources_->displayWidth = displayWidth;
    resources_->displayHeight = displayHeight;
    resourceUpdates->uploadStaticBuffer(resources_->geometryBuffer.get(),
                                        upload_->cells.data());
    resourceUpdates->uploadStaticBuffer(resources_->edgeMetricBuffer.get(),
                                        upload_->edgeMetrics.data());
    resourceUpdates->uploadStaticBuffer(
        resources_->globalToCompactBuffer.get(),
        upload_->globalToCompact.data());
    uploadedActiveCellCount_ = 0U;
    gpuRevision_ = requestedRevision_;
    gpuUploadValid_ = true;
    uploadFailed_ = false;
    failedRevision_ = 0;
    ready_ = false;
    initializePending_ = true;
    displayDirty_ = true;
    errorString_.clear();
    qInfo().noquote() << "Wave GPU buffers ready:"
                      << globalCount << "global cells,"
                      << simulationCount << "wet cells,"
                      << (geometryCount - simulationCount)
                      << "coast ghosts, dt"
                      << fixedTimeStepSeconds() << "s, strategy"
                      << calculationStrategy_->stableId();
    return true;
}

bool WaveSimulationGpu::ensureMareographResources(
    QRhiResourceUpdateBatch *resourceUpdates)
{
    if (!resources_ || !resources_->rhi || !gpuUploadValid_)
        return false;
    if (mareographCompactCells_.empty()) {
        resources_->mareographPipeline.reset();
        resources_->mareographBindings.reset();
        resources_->mareographSampleTexture.reset();
        resources_->mareographCellBuffer.reset();
        gpuMareographRevision_ = mareographRevision_;
        return false;
    }
    if (gpuMareographRevision_ == mareographRevision_
        && resources_->mareographCellBuffer
        && resources_->mareographSampleTexture
        && resources_->mareographBindings
        && resources_->mareographPipeline) {
        return true;
    }

    resources_->mareographPipeline.reset();
    resources_->mareographBindings.reset();
    resources_->mareographSampleTexture.reset();
    resources_->mareographCellBuffer.reset();
    resetMareographReadback();

    QRhi *rhi = resources_->rhi;
    const std::uint64_t byteCount =
        mareographCompactCells_.size() * sizeof(std::uint32_t);
    if (byteCount == 0U
        || byteCount > std::numeric_limits<quint32>::max()
        || mareographCompactCells_.size()
               > static_cast<std::size_t>(
                   std::max(0, rhi->resourceLimit(QRhi::TextureSizeMax)))) {
        qWarning().noquote() << "Mareograph list exceeds the GPU buffer limit";
        return false;
    }

    resources_->mareographCellBuffer.reset(rhi->newBuffer(
        QRhiBuffer::Static,
        QRhiBuffer::StorageBuffer,
        static_cast<quint32>(byteCount)));
    resources_->mareographSampleTexture.reset(rhi->newTexture(
        QRhiTexture::R32F,
        QSize(static_cast<int>(mareographCompactCells_.size()), 1),
        1,
        QRhiTexture::UsedWithLoadStore
            | QRhiTexture::UsedAsTransferSource));
    if (!resources_->mareographCellBuffer
        || !resources_->mareographCellBuffer->create()
        || !resources_->mareographSampleTexture
        || !resources_->mareographSampleTexture->create()) {
        resources_->mareographCellBuffer.reset();
        resources_->mareographSampleTexture.reset();
        qWarning().noquote() << "Failed to create mareograph GPU buffers";
        return false;
    }

    resources_->mareographBindings.reset(rhi->newShaderResourceBindings());
    if (!resources_->mareographBindings)
        return false;
    constexpr auto computeStage = QRhiShaderResourceBinding::ComputeStage;
    resources_->mareographBindings->setBindings({
        QRhiShaderResourceBinding::uniformBuffer(
            0, computeStage, resources_->uniformBuffer.get()),
        QRhiShaderResourceBinding::bufferLoad(
            1, computeStage, resources_->stateBuffer.get()),
        QRhiShaderResourceBinding::bufferLoad(
            2, computeStage, resources_->mareographCellBuffer.get()),
        QRhiShaderResourceBinding::imageStore(
            3, computeStage, resources_->mareographSampleTexture.get(), 0),
    });
    if (!resources_->mareographBindings->create()) {
        resources_->mareographBindings.reset();
        return false;
    }

    const QShader shader = loadShader(
        QStringLiteral(":/deep_sea_waves/shaders/wave_mareographs.comp.qsb"));
    resources_->mareographPipeline.reset(rhi->newComputePipeline());
    if (!shader.isValid() || !resources_->mareographPipeline) {
        resources_->mareographPipeline.reset();
        return false;
    }
    resources_->mareographPipeline->setShaderStage(
        {QRhiShaderStage::Compute, shader});
    resources_->mareographPipeline->setShaderResourceBindings(
        resources_->mareographBindings.get());
    if (!resources_->mareographPipeline->create()) {
        resources_->mareographPipeline.reset();
        qWarning().noquote() << "Failed to create mareograph compute pipeline";
        return false;
    }

    resourceUpdates->uploadStaticBuffer(
        resources_->mareographCellBuffer.get(),
        mareographCompactCells_.data());
    gpuMareographRevision_ = mareographRevision_;
    return true;
}

void WaveSimulationGpu::resetFieldStatistics()
{
    ++fieldStatisticsGeneration_;
    forceFieldStatisticsReadback_ = false;
    packedFramesSinceStatisticsReadback_ = 0;
    if (!readbackState_)
        readbackState_ = std::make_shared<ReadbackState>();

    ReadbackState &state = *readbackState_;
    if (!state.pending && state.result) {
        state.result->completed = nullptr;
        state.result.reset();
    }
    state.generation = fieldStatisticsGeneration_;
    state.currentMaximumMeters = 0.0f;
    state.historicalMaximumMeters = 0.0f;
    state.ready = false;
    state.forcedRefreshPending = false;
}

void WaveSimulationGpu::resetMaximumFieldReadback()
{
    ++maximumFieldReadbackGeneration_;
    requestedMaximumFieldReadbackRevision_ = 0;
    maximumFieldReadbackRequested_ = false;
    if (!maximumFieldReadbackState_)
        maximumFieldReadbackState_ =
            std::make_shared<MaximumFieldReadbackState>();

    MaximumFieldReadbackState &state = *maximumFieldReadbackState_;
    if (!state.pending && state.result) {
        state.result->completed = nullptr;
        delete state.result;
        state.result = nullptr;
    }
    state.generation = maximumFieldReadbackGeneration_;
    state.completed = {};
    state.ready = false;
}

void WaveSimulationGpu::releaseMaximumFieldReadback()
{
    maximumFieldReadbackRequested_ = false;
    const std::shared_ptr<MaximumFieldReadbackState> state =
        maximumFieldReadbackState_;
    if (!state)
        return;

    QRhi *rhi = resources_ ? resources_->rhi : nullptr;
    if (state->pending && rhi && !rhi->isRecordingFrame())
        rhi->finish();
    if (!state->pending && state->result) {
        state->result->completed = nullptr;
        delete state->result;
        state->result = nullptr;
    }
    maximumFieldReadbackState_.reset();
}

void WaveSimulationGpu::releaseFieldStatisticsReadback()
{
    forceFieldStatisticsReadback_ = false;
    const std::shared_ptr<ReadbackState> state = readbackState_;
    if (!state)
        return;

    QRhi *rhi = resources_ ? resources_->rhi : nullptr;
    if (state->pending && rhi && !rhi->isRecordingFrame())
        rhi->finish();

    if (!state->pending && state->result) {
        state->result->completed = nullptr;
        state->result.reset();
    }
    readbackState_.reset();
}

void WaveSimulationGpu::resetDisplaySampleReadback()
{
    ++displaySampleGeneration_;
    packedFramesSinceDisplaySampleReadback_ = 0;
    if (!displaySampleReadbackState_)
        displaySampleReadbackState_ =
            std::make_shared<DisplaySampleReadbackState>();

    DisplaySampleReadbackState &state = *displaySampleReadbackState_;
    if (!state.pending && state.result) {
        state.result->completed = nullptr;
        state.result.reset();
    }
    state.generation = displaySampleGeneration_;
    state.requestedRevision = requestedDisplaySampleRevision_;
    state.requestedCell = requestedDisplaySampleCell_;
    state.requestedField = displayField_;
    state.completedRevision = 0;
    state.completedCell = invalidDisplaySampleCell;
    state.valueMeters = 0.0f;
    state.ready = false;
    displaySampleReadbackRequested_ =
        displaySampleReadbackSupported_
        && requestedDisplaySampleCell_ != invalidDisplaySampleCell
        && requestedDisplaySampleCell_ < cellCount();
}

void WaveSimulationGpu::releaseDisplaySampleReadback()
{
    displaySampleReadbackRequested_ = false;
    const std::shared_ptr<DisplaySampleReadbackState> state =
        displaySampleReadbackState_;
    if (!state)
        return;

    QRhi *rhi = resources_ ? resources_->rhi : nullptr;
    if (state->pending && rhi && !rhi->isRecordingFrame())
        rhi->finish();

    if (!state->pending && state->result) {
        state->result->completed = nullptr;
        state->result.reset();
    }
    displaySampleReadbackState_.reset();
}

void WaveSimulationGpu::resetMareographReadback()
{
    ++mareographReadbackGeneration_;
    uiReadbackSinceMareograph_ = false;
    if (mareographReadbackState_)
        mareographReadbackState_->generation = mareographReadbackGeneration_;

    mareographReadbackState_ =
        std::make_shared<MareographReadbackState>();
    mareographReadbackState_->generation = mareographReadbackGeneration_;
}

void WaveSimulationGpu::releaseMareographReadback()
{
    const std::shared_ptr<MareographReadbackState> state =
        mareographReadbackState_;
    if (!state)
        return;

    const bool pending = std::any_of(
        state->entries.begin(), state->entries.end(),
        [](const MareographReadbackState::Slot &slot) {
            return slot.pending;
        });
    QRhi *rhi = resources_ ? resources_->rhi : nullptr;
    if (pending && rhi && !rhi->isRecordingFrame())
        rhi->finish();
    for (auto &slot : state->entries) {
        if (!slot.pending && slot.result) {
            slot.result->completed = nullptr;
            slot.result.reset();
        }
    }
    mareographReadbackState_.reset();
}

void WaveSimulationGpu::resetFieldSnapshotReadback()
{
    ++fieldSnapshotReadbackGeneration_;
    if (fieldSnapshotReadbackState_)
        fieldSnapshotReadbackState_->generation = fieldSnapshotReadbackGeneration_;

    fieldSnapshotReadbackState_ =
        std::make_shared<FieldSnapshotReadbackState>();
    fieldSnapshotReadbackState_->generation = fieldSnapshotReadbackGeneration_;
    fieldSnapshotDue_ = false;
    if (snapshotCaptureEnabled_ && snapshotCaptureIntervalSeconds_ > 0U) {
        const double interval = static_cast<double>(snapshotCaptureIntervalSeconds_);
        nextSnapshotTimeSeconds_ =
            (std::floor(timeSeconds_ / interval) + 1.0) * interval;
    } else {
        nextSnapshotTimeSeconds_ = 0.0;
    }
}

void WaveSimulationGpu::releaseFieldSnapshotReadback()
{
    fieldSnapshotDue_ = false;
    const std::shared_ptr<FieldSnapshotReadbackState> state =
        fieldSnapshotReadbackState_;
    if (!state)
        return;

    QRhi *rhi = resources_ ? resources_->rhi : nullptr;
    if (state->pending && rhi && !rhi->isRecordingFrame())
        rhi->finish();
    if (!state->pending && state->result) {
        state->result->completed = nullptr;
        state->result.reset();
    }
    fieldSnapshotReadbackState_.reset();
}

void WaveSimulationGpu::invalidateGpuUpload()
{
    resetFieldStatistics();
    resetDisplaySampleReadback();
    resetMaximumFieldReadback();
    resetMareographReadback();
    resetFieldSnapshotReadback();
    if (resources_)
        resources_->clearSimulationObjects();
    gpuRevision_ = 0;
    gpuMareographRevision_ = 0;
    failedRevision_ = 0;
    gpuUploadValid_ = false;
    uploadFailed_ = false;
    ready_ = false;
    initializePending_ = true;
    displayDirty_ = true;
}

void WaveSimulationGpu::setError(const QString &message)
{
    errorString_ = message;
    ready_ = false;
}

void WaveSimulationGpu::setUploadError(const QString &message)
{
    setError(message);
    uploadFailed_ = true;
    failedRevision_ = requestedRevision_;
    running_ = false;
    forceFieldStatisticsReadback_ = false;
    if (readbackState_)
        readbackState_->forcedRefreshPending = false;
    displaySampleReadbackRequested_ = false;
    if (displaySampleReadbackState_)
        displaySampleReadbackState_->ready = false;
}

}
