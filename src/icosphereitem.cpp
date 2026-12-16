#include "icosphereitem.h"
#include "icosphereitemrenderer_p.h"

#include "backenderrortranslator.h"
#include "netcdfimporter.h"
#include "terrainfile.h"
#include "waveabsfile.h"
#include "wavesimulationgpu.h"
#include "wavesimulationregistry.h"

#include <QColor>
#include <QCoreApplication>
#include <QDebug>
#include <QFile>
#include <QMatrix4x4>
#include <QPointer>
#include <QPromise>
#include <QQuickWindow>
#include <QSettings>
#include <QStringList>
#include <QTimer>
#include <QVariantMap>
#include <QVector3D>
#include <QVector4D>
#include <QtConcurrentRun>

#include <rhi/qrhi.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <deque>
#include <limits>
#include <memory>
#include <stdexcept>
#include <unordered_map>
#include <utility>

namespace {

QShader loadShader(const QString &resourcePath)
{
    QFile file(resourcePath);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    return QShader::fromSerialized(file.readAll());
}

struct ColorStop
{
    float height;
    std::array<float, 3> color;
};

constexpr std::array<ColorStop, 11> heightColors = {{
    {-11000.0f, {0.035f, 0.12f, 0.32f}},
    {-6000.0f, {0.04f, 0.26f, 0.50f}},
    {-3000.0f, {0.04f, 0.48f, 0.66f}},
    {-500.0f, {0.10f, 0.72f, 0.72f}},
    {-1.0f, {0.22f, 0.79f, 0.82f}},
    {0.0f, {0.78f, 0.76f, 0.38f}},
    {500.0f, {0.25f, 0.65f, 0.28f}},
    {2000.0f, {0.48f, 0.56f, 0.23f}},
    {4500.0f, {0.58f, 0.40f, 0.25f}},
    {7000.0f, {0.76f, 0.72f, 0.68f}},
    {9000.0f, {0.96f, 0.97f, 0.96f}},
}};

constexpr float nearPlane = 0.01f;
constexpr float maximumZoom = 8.0f;

float cameraDistanceForZoom(float zoom) noexcept
{
    if (zoom <= 1.0f)
        return 3.25f / zoom;

    return 1.02f + 2.23f / std::pow(zoom, 2.9f);
}

std::filesystem::path localPath(const QUrl &url)
{
    const QString value = url.isLocalFile() ? url.toLocalFile() : url.toString();
    return std::filesystem::path(value.toStdWString());
}

bool sameMeshIdentity(const waveabs::MeshIdentity &first,
                      const waveabs::MeshIdentity &second) noexcept
{
    return first.subdivision == second.subdivision
           && first.cellCount == second.cellCount
           && first.topologyVersion == second.topologyVersion
           && first.bathymetryFingerprint
                  == second.bathymetryFingerprint;
}

waveabs::MeshIdentity meshIdentityForUpload(
    const wavesim::Upload &upload) noexcept
{
    waveabs::MeshIdentity identity;
    identity.subdivision = upload.subdivisionLevel;
    identity.cellCount = upload.globalCellCount;
    identity.topologyVersion = terrain::topologyVersion;
    identity.bathymetryFingerprint = upload.bathymetryFingerprint;
    return identity;
}

template<std::size_t StopCount>
std::array<float, 3> interpolatedColor(
    float value,
    const std::array<ColorStop, StopCount> &colors)
{
    if (value <= colors.front().height)
        return colors.front().color;

    for (std::size_t index = 1; index < colors.size(); ++index) {
        if (value > colors[index].height)
            continue;

        const ColorStop &low = colors[index - 1];
        const ColorStop &high = colors[index];
        const float amount = (value - low.height) / (high.height - low.height);
        return {
            low.color[0] + (high.color[0] - low.color[0]) * amount,
            low.color[1] + (high.color[1] - low.color[1]) * amount,
            low.color[2] + (high.color[2] - low.color[2]) * amount,
        };
    }
    return colors.back().color;
}

QVector3D sourcePointDirection(const sources::GeographicPoint &point)
{
    const globe::Vec3 direction =
        globe::Icosphere::directionFromGeographicCoordinate(
            point.latitudeDegrees, point.longitudeDegrees);
    return QVector3D(static_cast<float>(direction.x),
                     static_cast<float>(direction.y),
                     static_cast<float>(direction.z));
}

sources::GeographicPoint geographicPoint(const QVector3D &direction)
{
    const QVector3D normalized = direction.normalized();
    const globe::GeographicCoordinate coordinate =
        globe::Icosphere::geographicCoordinateFromDirection(
            {static_cast<double>(normalized.x()),
             static_cast<double>(normalized.y()),
             static_cast<double>(normalized.z())});
    return {coordinate.latitudeDegrees, coordinate.longitudeDegrees};
}

QVector3D sphericalInterpolation(const QVector3D &first,
                                 const QVector3D &second,
                                 float amount)
{
    const float cosine =
        std::clamp(QVector3D::dotProduct(first, second), -1.0f, 1.0f);
    const float angle = std::acos(cosine);
    if (angle < 1.0e-5f)
        return (first * (1.0f - amount) + second * amount).normalized();
    const float sine = std::sin(angle);
    return (first * (std::sin((1.0f - amount) * angle) / sine)
            + second * (std::sin(amount * angle) / sine))
        .normalized();
}

bool sourceBlockContains(const sources::SourceBlock &block,
                         const QVector3D &point)
{
    std::array<QVector3D, 4> corners{};
    QVector3D center;
    for (std::size_t index = 0; index < corners.size(); ++index) {
        corners[index] = sourcePointDirection(block.corners[index]);
        center += corners[index];
    }
    if (center.lengthSquared() < 1.0e-8f)
        return false;
    center.normalize();

    const QVector3D referenceAxis =
        std::abs(center.y()) < 0.9f
            ? QVector3D(0.0f, 1.0f, 0.0f)
            : QVector3D(1.0f, 0.0f, 0.0f);
    const QVector3D east =
        QVector3D::crossProduct(referenceAxis, center).normalized();
    const QVector3D north =
        QVector3D::crossProduct(center, east).normalized();
    const auto project = [&center, &east, &north](
                             const QVector3D &direction)
        -> std::optional<QPointF> {
        const float denominator = QVector3D::dotProduct(center, direction);
        if (denominator <= 0.01f)
            return std::nullopt;
        return QPointF(QVector3D::dotProduct(east, direction) / denominator,
                       QVector3D::dotProduct(north, direction) / denominator);
    };

    const std::optional<QPointF> projectedPoint = project(point);
    if (!projectedPoint)
        return false;
    std::array<QPointF, 4> polygon{};
    for (std::size_t index = 0; index < corners.size(); ++index) {
        const std::optional<QPointF> projected = project(corners[index]);
        if (!projected)
            return false;
        polygon[index] = *projected;
    }

    bool inside = false;
    for (std::size_t current = 0, previous = polygon.size() - 1;
         current < polygon.size();
         previous = current++) {
        const QPointF &first = polygon[current];
        const QPointF &second = polygon[previous];
        const bool crosses =
            ((first.y() > projectedPoint->y())
             != (second.y() > projectedPoint->y()))
            && projectedPoint->x()
                   < (second.x() - first.x())
                             * (projectedPoint->y() - first.y())
                             / (second.y() - first.y())
                         + first.x();
        if (crosses)
            inside = !inside;
    }
    return inside;
}

}

IcosphereItem::IcosphereItem(QQuickItem *parent)
    : QQuickRhiItem(parent)
{
    const QSettings settings(QStringLiteral("DeepSeaWaves"),
                             QStringLiteral("DeepSeaWaves"));
    bool hasSubdivisionOverride = false;
    const int subdivisionOverride = qEnvironmentVariableIntValue(
        "DSW_SUBDIVISION", &hasSubdivisionOverride);
    if (hasSubdivisionOverride) {
        subdivision_ = std::clamp(subdivisionOverride,
                                  0,
                                  globe::Icosphere::maximumSubdivisionLevel);
    } else {
        subdivision_ = std::clamp(
            settings.value(QStringLiteral("subdivisionLevel"),
                           globe::Icosphere::defaultSubdivisionLevel)
                .toInt(),
            globe::Icosphere::minimumInteractiveSubdivisionLevel,
            globe::Icosphere::maximumSubdivisionLevel);
    }
    waveSimulationAutoStart_ = qEnvironmentVariableIsSet(
        "DSW_WAVE_AUTOSTART");
    orientation_ = orientationForAngles(pitch_, yaw_);
    const bool restorePreviousFiles =
        !qEnvironmentVariableIsSet("DSW_SKIP_FILE_RESTORE");
    waveCoriolisEnabled_ = settings.value(
        QStringLiteral("waveCoriolisEnabled"), false).toBool();
    waveSnapshotCaptureEnabled_ = settings.value(
        QStringLiteral("waveSnapshotCaptureEnabled"), true).toBool();
    waveSnapshotIntervalSeconds_ = std::clamp(
        settings.value(QStringLiteral("waveSnapshotIntervalSeconds"), 60)
            .toInt(),
        1,
        std::numeric_limits<int>::max());
    bool hasCalculationStrategyOverride = false;
    const int calculationStrategyOverride = qEnvironmentVariableIntValue(
        "DSW_WAVE_CALCULATION_MODEL", &hasCalculationStrategyOverride);
    const auto savedCalculationStrategyId =
        static_cast<wavesim::WaveCalculationStrategyId>(
            hasCalculationStrategyOverride
                ? calculationStrategyOverride
                : settings.value(
                      QStringLiteral("waveCalculationModel"),
                      static_cast<int>(
                          wavesim::defaultWaveCalculationStrategyId))
                      .toInt());
    if (wavesim::waveCalculationStrategy(savedCalculationStrategyId)) {
        waveCalculationStrategyId_ = savedCalculationStrategyId;
    }
    const QString savedTerrain = restorePreviousFiles
                                     ? settings.value(QStringLiteral("activeTerrainPath"))
                                           .toString()
                                     : QString();
    if (!savedTerrain.isEmpty())
        requestedTerrainPath_ = std::filesystem::path(savedTerrain.toStdWString());
    const int savedGridMode = settings.value(QStringLiteral("gridMode"),
                                             static_cast<int>(PolygonGrid))
                                  .toInt();
    if (savedGridMode >= static_cast<int>(PolygonGrid)
        && savedGridMode <= static_cast<int>(GeographicGrid)) {
        gridMode_ = static_cast<GridMode>(savedGridMode);
    }
    bool hasGridModeOverride = false;
    const int gridModeOverride = qEnvironmentVariableIntValue(
        "DSW_GRID_MODE", &hasGridModeOverride);
    if (hasGridModeOverride
        && gridModeOverride >= static_cast<int>(PolygonGrid)
        && gridModeOverride <= static_cast<int>(GeographicGrid)) {
        gridMode_ = static_cast<GridMode>(gridModeOverride);
    }
    if (restorePreviousFiles) {
        loadLastMareographFile();
        loadLastSourceBlockFile();
    }
    terrainName_ = requestedTerrainPath_.empty()
                       ? tr("Процедурная карта")
                       : QString::fromStdWString(requestedTerrainPath_.filename().wstring());
    connect(&meshWatcher_,
            &QFutureWatcher<MeshBuildResult>::finished,
            this,
            &IcosphereItem::finishMeshBuild);
    connect(&waveCalculationModelWatcher_,
            &QFutureWatcher<wavesim::WaveSimulationPreparationResult>::finished,
            this,
            &IcosphereItem::finishWaveCalculationModelBuild);
    connect(&waveSourcePreparationWatcher_,
            &QFutureWatcher<WaveSourcePreparationResult>::finished,
            this,
            &IcosphereItem::finishWaveSourcePreparation);
    connect(&waveResultProcessingWatcher_,
            &QFutureWatcher<
                wavesim::WaveSimulationGpu::MaximumFieldReadback>::finished,
            this,
            &IcosphereItem::finishWaveResultProcessing);
    connect(&meshWatcher_,
            &QFutureWatcher<MeshBuildResult>::progressValueChanged,
            this,
            [this](int value) {
                if (meshBuildRestartPending_)
                    return;
                if (value > 700 && streamExpectedCells_ > 0)
                    return;
                const qreal progress = static_cast<qreal>(value) / 1000.0;
                setLoadingProgress(progress);
                updateLoadingStage(progress);
            });
    connect(&bathymetryWatcher_,
            &QFutureWatcher<BathymetryImportResult>::finished,
            this,
            &IcosphereItem::finishBathymetryImport);
    connect(&bathymetryWatcher_,
            &QFutureWatcher<BathymetryImportResult>::progressValueChanged,
            this,
             [this](int value) {
                 setLoadingProgress(static_cast<qreal>(value) / 1000.0);
             });
    connect(&waveResultSaveWatcher_,
            &QFutureWatcher<WaveResultSaveResult>::finished,
            this,
            &IcosphereItem::finishWaveResultSave);
    connect(&waveResultLoadWatcher_,
            &QFutureWatcher<WaveResultLoadResult>::finished,
            this,
            &IcosphereItem::finishWaveResultLoad);
    connect(&waveResultLoadWatcher_,
            &QFutureWatcher<WaveResultLoadResult>::progressValueChanged,
            this,
            [this](int value) {
                if (!waveResultLoading_)
                    return;
                const qreal progress = std::clamp(
                    static_cast<qreal>(value) / 1000.0,
                    qreal{0.0},
                    qreal{1.0});
                if (qFuzzyCompare(waveResultLoadingProgress_, progress))
                    return;
                waveResultLoadingProgress_ = progress;
                emit waveResultStateChanged();
            });
    auto *realTimeRefreshTimer = new QTimer(this);
    realTimeRefreshTimer->setTimerType(Qt::CoarseTimer);
    realTimeRefreshTimer->setInterval(100);
    connect(realTimeRefreshTimer, &QTimer::timeout, this, [this] {
        if (waveSimulationRunning_ && !waveInteractionPaused_)
            emit waveSimulationTimeChanged();
    });
    realTimeRefreshTimer->start();
    connect(this,
            &IcosphereItem::sourceBlocksChanged,
            this,
            [this] {
                ++sourceBlockDataRevision_;
                const bool canceledPendingStart =
                    waveSimulationLifecycle_.cancel(
                        wavesim::WaveSimulationLifecycle::PendingAction::
                            StartFromBlocks);
                if (canceledPendingStart && !waveSimulationInitialized_
                    && !waveVisualizationActive_) {
                    waveSimulationResourcesRequested_ = false;
                    emit waveSimulationStateChanged();
                    QQuickItem::update();
                    if (window())
                        window()->update();
                }
                if (!waveSimulationUsesSourceBlocks_)
                    return;
                invalidateWaveResult();
                waveSimulationSources_.clear();
                waveSimulationSourceSeeds_.reset();
                waveSimulationUsesSourceBlocks_ = false;
                waveSimulationResourcesRequested_ = false;
                waveSimulationLifecycle_.clearPendingAction();
                waveSimulationLifecycle_.resetRealTime();
                waveSimulationInitialized_ = false;
                waveSimulationRunning_ = false;
                waveVisualizationActive_ = false;
                waveSimulationTimeSeconds_ = 0.0;
                waveObservedCurrentMaximumMeters_ = 0.0;
                waveObservedHistoricalMaximumMeters_ = 0.0;
                ++waveSimulationResetRevision_;
                invalidateHoverWaveHeight(true);
                emit waveSimulationStateChanged();
                emit waveSimulationTimeChanged();
                emit waveSimulationStatisticsChanged();
                QQuickItem::update();
                if (window())
                    window()->update();
            });
    startMeshBuild(subdivision_,
                   requestedTerrainPath_);
}

QQuickRhiItemRenderer *IcosphereItem::createRenderer()
{
    return new IcosphereItemRenderer;
}

void IcosphereItem::geometryChange(const QRectF &newGeometry,
                                   const QRectF &oldGeometry)
{
    QQuickRhiItem::geometryChange(newGeometry, oldGeometry);
    if (newGeometry.size() == oldGeometry.size()
        || resizeRenderUpdatePending_) {
        return;
    }

    resizeRenderUpdatePending_ = true;
    QMetaObject::invokeMethod(
        this,
        [this]() {
            resizeRenderUpdatePending_ = false;
            QQuickItem::update();
            if (window())
                window()->update();
        },
        Qt::QueuedConnection);
}

void IcosphereItem::setSubdivision(int value)
{
    value = std::clamp(value, 0, globe::Icosphere::maximumSubdivisionLevel);
    if (subdivision_ == value || loading_ || refining_ || meshWatcher_.isRunning())
        return;

    subdivision_ = value;
    if (value >= globe::Icosphere::minimumInteractiveSubdivisionLevel) {
        QSettings settings(QStringLiteral("DeepSeaWaves"),
                           QStringLiteral("DeepSeaWaves"));
        settings.setValue(QStringLiteral("subdivisionLevel"), value);
    }
    emit subdivisionChanged();
    startMeshBuild(subdivision_,
                   requestedTerrainPath_);
}

void IcosphereItem::setPitch(float value)
{
    value = std::clamp(value, -89.0f, 89.0f);
    if (qFuzzyCompare(pitch_, value))
        return;
    pitch_ = value;
    orientation_ = orientationForAngles(pitch_, yaw_);
    advanceViewRevision();
    surfaceDragActive_ = false;
    emit pitchChanged();
    update();
}

void IcosphereItem::setYaw(float value)
{
    value = std::fmod(value, 360.0f);
    if (qFuzzyCompare(yaw_, value))
        return;
    yaw_ = value;
    orientation_ = orientationForAngles(pitch_, yaw_);
    advanceViewRevision();
    surfaceDragActive_ = false;
    emit yawChanged();
    update();
}

void IcosphereItem::setZoom(float value)
{
    value = std::clamp(value, 0.5f, maximumZoom);
    if (qFuzzyCompare(zoom_, value))
        return;
    zoom_ = value;
    if (!mareographs_.empty())
        rebuildSelectionVertices();
    if (!sourceBlocks_.empty())
        rebuildSourceBlockVertices();
    if (waveSimulationRunning_) {
        ++waveInteractionRevision_;
        setWaveInteractionPaused(true);
        scheduleWaveInteractionResume();
    }
    emit zoomChanged();
    update();
}

void IcosphereItem::setGridMode(GridMode mode)
{
    if (mode < PolygonGrid || mode > GeographicGrid || gridMode_ == mode)
        return;
    gridMode_ = mode;
    QSettings settings(QStringLiteral("DeepSeaWaves"), QStringLiteral("DeepSeaWaves"));
    settings.setValue(QStringLiteral("gridMode"), static_cast<int>(gridMode_));
    emit gridModeChanged();
    update();
}

QQuaternion IcosphereItem::orientationForAngles(float pitch, float yaw)
{
    return (QQuaternion::fromAxisAndAngle(1.0f, 0.0f, 0.0f, pitch)
            * QQuaternion::fromAxisAndAngle(0.0f, 1.0f, 0.0f, yaw)).normalized();
}

void IcosphereItem::advanceViewRevision()
{
    ++viewRevision_;
    emit viewRevisionChanged();
}

void IcosphereItem::setWaveInteractionPaused(bool paused)
{
    if (waveInteractionPaused_ == paused)
        return;
    waveInteractionPaused_ = paused;
    waveSimulationLifecycle_.setRealTimeRunning(
        waveSimulationRunning_ && !waveInteractionPaused_);
    QQuickItem::update();
    if (window())
        window()->update();
}

void IcosphereItem::scheduleWaveInteractionResume()
{
    const std::uint64_t revision = ++waveInteractionRevision_;
    QTimer::singleShot(140, this, [this, revision] {
        if (revision == waveInteractionRevision_)
            setWaveInteractionPaused(false);
    });
}

void IcosphereItem::setViewAngles(float pitch,
                                  float yaw,
                                  bool preserveSurfaceDrag)
{
    pitch = std::clamp(pitch, -89.0f, 89.0f);
    yaw = std::fmod(yaw, 360.0f);
    const bool pitchWasChanged = !qFuzzyCompare(pitch_, pitch);
    const bool yawWasChanged = !qFuzzyCompare(yaw_, yaw);
    pitch_ = pitch;
    yaw_ = yaw;
    orientation_ = orientationForAngles(pitch_, yaw_);
    advanceViewRevision();
    if (!preserveSurfaceDrag)
        surfaceDragActive_ = false;
    if (pitchWasChanged)
        emit pitchChanged();
    if (yawWasChanged)
        emit yawChanged();
    update();
}

bool IcosphereItem::coordinateIsInWater(double latitudeDegrees,
                                        double longitudeDegrees) const
{
    if (!mesh_)
        return false;
    const globe::IcosphereCell *cell =
        mesh_->cellAtGeographicCoordinate(latitudeDegrees, longitudeDegrees);
    return cell && !mesh_->isLand(*cell);
}

bool IcosphereItem::sourceBlockIsInWater(
    const sources::SourceBlock &block) const
{
    if (!mesh_)
        return false;

    std::array<QVector3D, 4> corners{};
    for (std::size_t index = 0; index < corners.size(); ++index)
        corners[index] = sourcePointDirection(block.corners[index]);

    const auto angularDistance = [](const QVector3D &first,
                                    const QVector3D &second) {
        return std::acos(std::clamp(
            QVector3D::dotProduct(first, second), -1.0f, 1.0f));
    };
    const float horizontalSpan =
        std::max(angularDistance(corners[0], corners[1]),
                 angularDistance(corners[3], corners[2]));
    const float verticalSpan =
        std::max(angularDistance(corners[0], corners[3]),
                 angularDistance(corners[1], corners[2]));
    const float cellScale = static_cast<float>(std::sqrt(
        4.0 * 3.14159265358979323846
        / static_cast<double>(std::max<std::size_t>(
            1, mesh_->cells().size()))));
    const auto sampleCount = [cellScale](float span) {
        int count = std::clamp(
            static_cast<int>(std::ceil(span / cellScale)) + 1,
            9,
            257);
        if ((count & 1) == 0 && count < 257)
            ++count;
        return count;
    };
    const int columns = sampleCount(horizontalSpan);
    const int rows = sampleCount(verticalSpan);

    for (int row = 0; row < rows; ++row) {
        const float vertical =
            static_cast<float>(row) / static_cast<float>(rows - 1);
        const QVector3D left =
            sphericalInterpolation(corners[0], corners[3], vertical);
        const QVector3D right =
            sphericalInterpolation(corners[1], corners[2], vertical);
        for (int column = 0; column < columns; ++column) {
            const float horizontal =
                static_cast<float>(column)
                / static_cast<float>(columns - 1);
            const QVector3D sample =
                sphericalInterpolation(left, right, horizontal);
            const globe::IcosphereCell *cell = mesh_->cellAtDirection(
                {static_cast<double>(sample.x()),
                 static_cast<double>(sample.y()),
                 static_cast<double>(sample.z())});
            if (!cell || mesh_->isLand(*cell))
                return false;
        }
    }
    return true;
}

bool IcosphereItem::sourceBlocksCanBeSaved(QString &errorMessage) const
{
    if (sourceBlocks_.empty())
        return true;
    if (!mesh_) {
        errorMessage = tr("Дождитесь окончания загрузки карты.");
        return false;
    }

    for (std::size_t index = 0; index < sourceBlocks_.size(); ++index) {
        std::string scheduleError;
        if (!sources::validate(sourceBlocks_[index], scheduleError)) {
            errorMessage =
                tr("Расписание блока №%1 неверно: %2")
                    .arg(static_cast<qulonglong>(index + 1U))
                    .arg(localization::backendError(scheduleError));
            return false;
        }
    }

    const auto invalid = std::find_if(
        sourceBlocks_.begin(),
        sourceBlocks_.end(),
        [this](const sources::SourceBlock &block) {
            return !sourceBlockIsInWater(block);
        });
    if (invalid == sourceBlocks_.end())
        return true;

    errorMessage =
        tr("Блок №%1 пересекает сушу. Переместите его полностью в воду.")
            .arg(static_cast<int>(
                     std::distance(sourceBlocks_.begin(), invalid))
                 + 1);
    return false;
}

void IcosphereItem::setSourceBlocksDirty(bool dirty)
{
    if (sourceBlocksDirty_ == dirty)
        return;
    sourceBlocksDirty_ = dirty;
    emit sourceBlocksDirtyChanged();
}

void IcosphereItem::validatePlacedObjectsForCurrentTerrain()
{
    if (!mesh_)
        return;

    const auto invalidMareograph = std::find_if(
        mareographs_.begin(),
        mareographs_.end(),
        [this](const sensors::Mareograph &mareograph) {
            return !coordinateIsInWater(mareograph.latitudeDegrees,
                                        mareograph.longitudeDegrees);
        });
    if (invalidMareograph != mareographs_.end()) {
        const QString invalidName = QString::fromUtf8(invalidMareograph->name);
        const QString previousFile = mareographFileName();
        mareographs_.clear();
        activeMareographPath_.clear();
        pendingMareographCoordinateValid_ = false;
        QSettings settings(QStringLiteral("DeepSeaWaves"),
                           QStringLiteral("DeepSeaWaves"));
        settings.remove(QStringLiteral("activeMareographPath"));
        rebuildSelectionVertices();
        emit mareographsChanged();
        emit mareographFileChanged();
        emit pendingMareographCoordinateChanged();
        emit sensorOperationFinished(
            false,
            tr("Файл мареографов «%1» закрыт: мареограф «%2» "
               "оказался на суше после смены карты.")
                .arg(previousFile, invalidName));
    } else if (pendingMareographCoordinateValid_
               && !coordinateIsInWater(pendingMareographLatitude_,
                                       pendingMareographLongitude_)) {
        pendingMareographCoordinateValid_ = false;
        emit pendingMareographCoordinateChanged();
    }

    rebuildMareographSampling();

}

int IcosphereItem::cellCount() const noexcept
{
    return mesh_ ? static_cast<int>(mesh_->cells().size()) : 0;
}

int IcosphereItem::meshVertexCount() const noexcept
{
    return mesh_ ? static_cast<int>(mesh_->vertices().size()) : 0;
}

int IcosphereItem::landCellCount() const noexcept
{
    return mesh_ ? static_cast<int>(mesh_->landCellCount()) : 0;
}

bool IcosphereItem::selectedCellIsLand() const noexcept
{
    return mesh_ && selectedCell_ >= 0
           && mesh_->isLand(mesh_->cells()[static_cast<std::size_t>(selectedCell_)]);
}

float IcosphereItem::selectedCellDepth() const noexcept
{
    if (selectedCell_ < 0)
        return 0.0f;
    return mesh_->depth(mesh_->cells()[static_cast<std::size_t>(selectedCell_)]);
}

float IcosphereItem::selectedCellElevation() const noexcept
{
    if (selectedCell_ < 0)
        return 0.0f;
    return mesh_->elevation(mesh_->cells()[static_cast<std::size_t>(selectedCell_)]);
}

double IcosphereItem::selectedLatitude() const noexcept
{
    if (selectedCell_ < 0)
        return 0.0;
    const globe::Vec3 center = mesh_->cellCenter(
        mesh_->cells()[static_cast<std::size_t>(selectedCell_)]);
    return globe::Icosphere::geographicCoordinateFromDirection(center).latitudeDegrees;
}

double IcosphereItem::selectedLongitude() const noexcept
{
    if (selectedCell_ < 0)
        return 0.0;
    const globe::Vec3 center = mesh_->cellCenter(
        mesh_->cells()[static_cast<std::size_t>(selectedCell_)]);
    return globe::Icosphere::geographicCoordinateFromDirection(center).longitudeDegrees;
}

QString IcosphereItem::selectedNeighbourIds() const
{
    if (selectedCell_ < 0)
        return {};

    const globe::IcosphereCell &cell =
        mesh_->cells()[static_cast<std::size_t>(selectedCell_)];
    QStringList ids;
    ids.reserve(3);
    for (const globe::IcosphereCell::Index neighbour : cell.neighbours)
        ids.push_back(QString::number(neighbour));
    return ids.join(QStringLiteral(", "));
}

QVariantList IcosphereItem::mareographs() const
{
    QVariantList result;
    result.reserve(static_cast<qsizetype>(mareographs_.size()));
    for (std::size_t index = 0; index < mareographs_.size(); ++index) {
        const sensors::Mareograph &mareograph = mareographs_[index];
        QVariantMap entry;
        entry.insert(QStringLiteral("index"), static_cast<qulonglong>(index));
        entry.insert(QStringLiteral("name"), QString::fromUtf8(mareograph.name));
        entry.insert(QStringLiteral("latitude"), mareograph.latitudeDegrees);
        entry.insert(QStringLiteral("longitude"), mareograph.longitudeDegrees);
        result.push_back(entry);
    }
    return result;
}

QVariantList IcosphereItem::mareographWaveReadings() const
{
    QVariantList result;
    result.reserve(static_cast<qsizetype>(mareographs_.size()));
    for (std::size_t index = 0; index < mareographs_.size(); ++index) {
        const sensors::Mareograph &mareograph = mareographs_[index];
        const MareographWaveSeries *series =
            index < mareographWaveSeries_.size()
                ? &mareographWaveSeries_[index]
                : nullptr;
        QVariantMap entry;
        entry.insert(QStringLiteral("name"),
                     QString::fromUtf8(mareograph.name));
        entry.insert(QStringLiteral("latitude"),
                     mareograph.latitudeDegrees);
        entry.insert(QStringLiteral("longitude"),
                     mareograph.longitudeDegrees);
        const bool hasSamples = series && !series->heightMeters.empty();
        entry.insert(QStringLiteral("hasSamples"), hasSamples);
        entry.insert(QStringLiteral("sampleCount"),
                     hasSamples
                         ? static_cast<qulonglong>(
                               series->heightMeters.size())
                         : 0ULL);
        entry.insert(QStringLiteral("latestHeightMeters"),
                     hasSamples ? series->heightMeters.back() : 0.0f);
        entry.insert(QStringLiteral("latestTimeSeconds"),
                     hasSamples ? series->timeSeconds.back() : 0.0);

        QVariantList times;
        QVariantList heights;
        if (series) {
            times.reserve(static_cast<qsizetype>(series->timeSeconds.size()));
            heights.reserve(static_cast<qsizetype>(series->heightMeters.size()));
            for (const double value : series->timeSeconds)
                times.push_back(value);
            for (const float value : series->heightMeters)
                heights.push_back(value);
        }
        entry.insert(QStringLiteral("times"), times);
        entry.insert(QStringLiteral("heights"), heights);
        result.push_back(entry);
    }
    return result;
}

QString IcosphereItem::mareographFileName() const
{
    return activeMareographPath_.empty()
               ? QString()
               : QString::fromStdWString(activeMareographPath_.filename().wstring());
}

QVariantList IcosphereItem::sourceBlocks() const
{
    QVariantList result;
    result.reserve(static_cast<qsizetype>(sourceBlocks_.size()));
    for (std::size_t blockIndex = 0;
         blockIndex < sourceBlocks_.size();
         ++blockIndex) {
        const sources::SourceBlock &block = sourceBlocks_[blockIndex];
        QVariantList corners;
        corners.reserve(static_cast<qsizetype>(block.corners.size()));
        for (const sources::GeographicPoint &corner : block.corners) {
            QVariantMap point;
            point.insert(QStringLiteral("latitude"), corner.latitudeDegrees);
            point.insert(QStringLiteral("longitude"), corner.longitudeDegrees);
            corners.push_back(point);
        }
        QVariantMap entry;
        entry.insert(QStringLiteral("index"),
                     static_cast<qulonglong>(blockIndex));
        QVariantList intervals;
        intervals.reserve(static_cast<qsizetype>(block.intervals.size()));
        for (std::size_t intervalIndex = 0;
             intervalIndex < block.intervals.size();
             ++intervalIndex) {
            const sources::MotionInterval &interval =
                block.intervals[intervalIndex];
            QVariantMap intervalEntry;
            intervalEntry.insert(QStringLiteral("index"),
                                 static_cast<qulonglong>(intervalIndex));
            intervalEntry.insert(
                QStringLiteral("startTimeSeconds"),
                static_cast<qulonglong>(interval.startTimeSeconds));
            intervalEntry.insert(
                QStringLiteral("endTimeSeconds"),
                static_cast<qulonglong>(interval.endTimeSeconds));
            intervalEntry.insert(
                QStringLiteral("direction"),
                static_cast<int>(interval.direction));
            intervalEntry.insert(QStringLiteral("heightMeters"),
                                 interval.heightMeters);
            intervals.push_back(intervalEntry);
        }
        entry.insert(
            QStringLiteral("startTimeSeconds"),
            block.intervals.empty()
                ? QVariant::fromValue<qulonglong>(0)
                : QVariant::fromValue<qulonglong>(
                      block.intervals.front().startTimeSeconds));
        entry.insert(QStringLiteral("intervals"), intervals);
        entry.insert(QStringLiteral("corners"), corners);
        result.push_back(entry);
    }
    return result;
}

QString IcosphereItem::sourceBlockFileName() const
{
    return activeSourceBlockPath_.empty()
               ? QString()
               : QString::fromStdWString(
                     activeSourceBlockPath_.filename().wstring());
}

QString IcosphereItem::waveResultFileName() const
{
    return activeWaveResultPath_.empty()
               ? QString()
               : QString::fromStdWString(
                     activeWaveResultPath_.filename().wstring());
}

double IcosphereItem::waveResultSelectedSnapshotTimeSeconds() const noexcept
{
    if (waveResultSelectedSnapshot_ < 0
        || static_cast<std::size_t>(waveResultSelectedSnapshot_)
               >= waveResultSnapshots_.size()) {
        return 0.0;
    }
    return waveResultSnapshots_[static_cast<std::size_t>(
        waveResultSelectedSnapshot_)].simulationTimeSeconds;
}

void IcosphereItem::setActiveSourceBlock(int index)
{
    if (index < 0
        || static_cast<std::size_t>(index) >= sourceBlocks_.size()) {
        index = -1;
    }
    if (activeSourceBlock_ == index)
        return;
    activeSourceBlock_ = index;
    sourceBlockMoveActive_ = false;
    movingSourceBlock_ = -1;
    rebuildSourceBlockVertices();
    emit activeSourceBlockChanged();
    update();
}

QVariantMap IcosphereItem::projectCoordinate(double latitudeDegrees,
                                              double longitudeDegrees) const
{
    QVariantMap result;
    result.insert(QStringLiteral("x"), 0.0);
    result.insert(QStringLiteral("y"), 0.0);
    result.insert(QStringLiteral("visible"), false);
    if (width() <= 0.0 || height() <= 0.0
        || !std::isfinite(latitudeDegrees)
        || !std::isfinite(longitudeDegrees)) {
        return result;
    }

    const globe::Vec3 geographicDirection =
        globe::Icosphere::directionFromGeographicCoordinate(
            latitudeDegrees, longitudeDegrees);
    const QVector3D modelDirection(
        static_cast<float>(geographicDirection.x),
        static_cast<float>(geographicDirection.y),
        static_cast<float>(geographicDirection.z));
    const QVector3D viewDirection =
        orientation_.rotatedVector(modelDirection);

    const float aspect = static_cast<float>(width() / height());
    QMatrix4x4 mvp;
    mvp.perspective(42.0f, aspect, nearPlane, 100.0f);
    mvp.translate(0.0f, 0.0f, -cameraDistanceForZoom(zoom_));
    mvp.scale(-1.0f, 1.0f, 1.0f);
    mvp.rotate(orientation_);
    const QVector4D clip = mvp * QVector4D(modelDirection, 1.0f);
    if (qFuzzyIsNull(clip.w()))
        return result;

    const float ndcX = clip.x() / clip.w();
    const float ndcY = clip.y() / clip.w();
    const float cameraDistance = cameraDistanceForZoom(zoom_);
    const bool visible =
        viewDirection.z() > 1.0f / cameraDistance
        && ndcX >= -1.05f && ndcX <= 1.05f
        && ndcY >= -1.05f && ndcY <= 1.05f;
    result.insert(QStringLiteral("x"),
                  (static_cast<double>(ndcX) + 1.0) * width() * 0.5);
    result.insert(QStringLiteral("y"),
                  (1.0 - static_cast<double>(ndcY)) * height() * 0.5);
    result.insert(QStringLiteral("visible"), visible);
    return result;
}

int IcosphereItem::sourceBlockAt(qreal x, qreal y) const
{
    const std::optional<QVector3D> point = modelPointAt(x, y);
    if (!point)
        return -1;
    for (std::size_t reverse = sourceBlocks_.size(); reverse > 0; --reverse) {
        const std::size_t index = reverse - 1;
        if (sourceBlockContains(sourceBlocks_[index], *point))
            return static_cast<int>(index);
    }
    return -1;
}

int IcosphereItem::addSourceBlockAt(qreal x, qreal y)
{
    const std::optional<QVector3D> surfacePoint = modelPointAt(x, y);
    if (!surfacePoint) {
        emit sourceBlockOperationFinished(
            false, tr("Блок можно добавить только на поверхности планеты."));
        return -1;
    }
    const QVector3D center = surfacePoint->normalized();
    const QVector3D referenceAxis =
        std::abs(center.y()) < 0.92f
            ? QVector3D(0.0f, 1.0f, 0.0f)
            : QVector3D(1.0f, 0.0f, 0.0f);
    const QVector3D east =
        QVector3D::crossProduct(referenceAxis, center).normalized();
    const QVector3D north =
        QVector3D::crossProduct(center, east).normalized();
    const float halfSize = std::clamp(
        (cameraDistanceForZoom(zoom_) - 1.0f) * 0.035f,
        0.008f,
        0.065f);

    sources::SourceBlock block;
    block.corners = {
        geographicPoint(
            (center + north * halfSize - east * halfSize).normalized()),
        geographicPoint(
            (center + north * halfSize + east * halfSize).normalized()),
        geographicPoint(
            (center - north * halfSize + east * halfSize).normalized()),
        geographicPoint(
            (center - north * halfSize - east * halfSize).normalized()),
    };
    sourceBlocks_.push_back(block);
    setSourceBlocksDirty(true);
    const int index = static_cast<int>(sourceBlocks_.size() - 1U);
    activeSourceBlock_ = index;
    rebuildSourceBlockVertices();
    emit sourceBlocksChanged();
    emit activeSourceBlockChanged();
    update();
    return index;
}

bool IcosphereItem::beginSourceBlockMove(int blockIndex, qreal x, qreal y)
{
    if (blockIndex < 0
        || static_cast<std::size_t>(blockIndex) >= sourceBlocks_.size()) {
        return false;
    }
    const std::optional<QVector3D> point = modelPointAt(x, y);
    if (!point
        || !sourceBlockContains(
            sourceBlocks_[static_cast<std::size_t>(blockIndex)], *point)) {
        return false;
    }
    setActiveSourceBlock(blockIndex);
    sourceBlockMovePreviousPoint_ = point->normalized();
    movingSourceBlock_ = blockIndex;
    sourceBlockMoveActive_ = true;
    return true;
}

void IcosphereItem::updateSourceBlockMove(qreal x, qreal y)
{
    if (!sourceBlockMoveActive_ || movingSourceBlock_ < 0
        || static_cast<std::size_t>(movingSourceBlock_)
               >= sourceBlocks_.size()) {
        return;
    }
    const std::optional<QVector3D> point = modelPointAt(x, y);
    if (!point)
        return;

    const QQuaternion rotation =
        QQuaternion::rotationTo(sourceBlockMovePreviousPoint_,
                                point->normalized());
    sources::SourceBlock candidate =
        sourceBlocks_[static_cast<std::size_t>(movingSourceBlock_)];
    for (sources::GeographicPoint &corner : candidate.corners) {
        corner = geographicPoint(
            rotation.rotatedVector(sourcePointDirection(corner)).normalized());
    }
    sourceBlockMovePreviousPoint_ = point->normalized();
    sourceBlocks_[static_cast<std::size_t>(movingSourceBlock_)] =
        std::move(candidate);
    setSourceBlocksDirty(true);
    rebuildSourceBlockVertices();
    emit sourceBlocksChanged();
    update();
}

void IcosphereItem::endSourceBlockMove()
{
    sourceBlockMoveActive_ = false;
    movingSourceBlock_ = -1;
}

bool IcosphereItem::updateSourceBlockCorner(int blockIndex,
                                            int cornerIndex,
                                            qreal x,
                                            qreal y)
{
    if (blockIndex < 0 || cornerIndex < 0 || cornerIndex >= 4
        || static_cast<std::size_t>(blockIndex) >= sourceBlocks_.size()) {
        return false;
    }
    const std::optional<QVector3D> point = modelPointAt(x, y);
    if (!point)
        return false;
    sources::SourceBlock candidate =
        sourceBlocks_[static_cast<std::size_t>(blockIndex)];
    candidate.corners[static_cast<std::size_t>(cornerIndex)] =
        geographicPoint(*point);
    sourceBlocks_[static_cast<std::size_t>(blockIndex)] =
        std::move(candidate);
    setSourceBlocksDirty(true);
    rebuildSourceBlockVertices();
    emit sourceBlocksChanged();
    update();
    return true;
}

bool IcosphereItem::setSourceBlockStartTime(int blockIndex, int seconds)
{
    if (blockIndex < 0 || seconds < 0
        || static_cast<std::size_t>(blockIndex) >= sourceBlocks_.size()) {
        return false;
    }
    const sources::SourceBlock &block =
        sourceBlocks_[static_cast<std::size_t>(blockIndex)];
    if (block.intervals.empty())
        return false;
    const sources::MotionInterval &first = block.intervals.front();
    const int endSeconds = std::max(
        seconds, static_cast<int>(std::min<std::uint32_t>(
                     first.endTimeSeconds,
                     static_cast<std::uint32_t>(
                         std::numeric_limits<int>::max()))));
    return setSourceBlockInterval(
        blockIndex,
        0,
        seconds,
        endSeconds,
        static_cast<int>(first.direction),
        first.heightMeters);
}

int IcosphereItem::addSourceBlockInterval(int blockIndex)
{
    if (blockIndex < 0
        || static_cast<std::size_t>(blockIndex) >= sourceBlocks_.size()) {
        return -1;
    }
    sources::SourceBlock &block =
        sourceBlocks_[static_cast<std::size_t>(blockIndex)];
    if (block.intervals.empty())
        block.intervals.push_back({});
    else {
        const sources::MotionInterval &last = block.intervals.back();
        constexpr std::uint32_t maximumUiTime =
            static_cast<std::uint32_t>(std::numeric_limits<int>::max());
        if (last.endTimeSeconds >= maximumUiTime) {
            emit sourceBlockOperationFinished(
                false,
                tr("Новый интервал нельзя добавить после максимального времени."));
            return -1;
        }
        const std::uint32_t start = last.endTimeSeconds + 1U;
        const std::uint32_t end =
            start < maximumUiTime ? start + 1U : start;
        block.intervals.push_back(
            {start, end, last.direction, last.heightMeters});
    }
    std::string error;
    if (!sources::validate(block, error)) {
        block.intervals.pop_back();
        emit sourceBlockOperationFinished(
            false,
            tr("Не удалось добавить интервал: %1")
                .arg(localization::backendError(error)));
        return -1;
    }
    setSourceBlocksDirty(true);
    emit sourceBlocksChanged();
    return static_cast<int>(block.intervals.size() - 1U);
}

bool IcosphereItem::setSourceBlockInterval(int blockIndex,
                                           int intervalIndex,
                                           int startSeconds,
                                           int endSeconds,
                                           int direction,
                                           double heightMeters)
{
    if (blockIndex < 0 || intervalIndex < 0
        || startSeconds < 0 || endSeconds < 0
        || !std::isfinite(heightMeters)
        || (direction != static_cast<int>(sources::VerticalDirection::Rising)
            && direction
                   != static_cast<int>(sources::VerticalDirection::Lowering))
        || static_cast<std::size_t>(blockIndex) >= sourceBlocks_.size()) {
        return false;
    }
    sources::SourceBlock &block =
        sourceBlocks_[static_cast<std::size_t>(blockIndex)];
    if (static_cast<std::size_t>(intervalIndex) >= block.intervals.size())
        return false;

    sources::SourceBlock candidate = block;
    sources::MotionInterval &interval =
        candidate.intervals[static_cast<std::size_t>(intervalIndex)];
    interval.startTimeSeconds = static_cast<std::uint32_t>(startSeconds);
    interval.endTimeSeconds = static_cast<std::uint32_t>(endSeconds);
    interval.direction = static_cast<sources::VerticalDirection>(direction);
    interval.heightMeters = heightMeters;
    std::string error;
    if (!sources::validate(candidate, error)) {
        emit sourceBlockOperationFinished(
            false,
            tr("Интервал не изменён: %1")
                .arg(localization::backendError(error)));
        return false;
    }
    if (block.intervals[static_cast<std::size_t>(intervalIndex)]
                .startTimeSeconds
            == interval.startTimeSeconds
        && block.intervals[static_cast<std::size_t>(intervalIndex)]
                   .endTimeSeconds
               == interval.endTimeSeconds
        && block.intervals[static_cast<std::size_t>(intervalIndex)]
                   .direction
               == interval.direction
        && block.intervals[static_cast<std::size_t>(intervalIndex)]
                   .heightMeters
               == interval.heightMeters) {
        return true;
    }
    block = std::move(candidate);
    setSourceBlocksDirty(true);
    emit sourceBlocksChanged();
    return true;
}

bool IcosphereItem::removeSourceBlockInterval(int blockIndex,
                                              int intervalIndex)
{
    if (blockIndex < 0 || intervalIndex < 0
        || static_cast<std::size_t>(blockIndex) >= sourceBlocks_.size()) {
        return false;
    }
    sources::SourceBlock &block =
        sourceBlocks_[static_cast<std::size_t>(blockIndex)];
    if (block.intervals.size() <= 1U
        || static_cast<std::size_t>(intervalIndex) >= block.intervals.size()) {
        emit sourceBlockOperationFinished(
            false,
            tr("У блока должен остаться хотя бы один интервал движения."));
        return false;
    }
    block.intervals.erase(block.intervals.begin() + intervalIndex);
    setSourceBlocksDirty(true);
    emit sourceBlocksChanged();
    return true;
}

bool IcosphereItem::removeSourceBlock(int blockIndex)
{
    if (blockIndex < 0
        || static_cast<std::size_t>(blockIndex) >= sourceBlocks_.size()) {
        return false;
    }
    sourceBlocks_.erase(sourceBlocks_.begin() + blockIndex);
    setSourceBlocksDirty(true);
    int newActive = activeSourceBlock_;
    if (sourceBlocks_.empty()) {
        newActive = -1;
    } else if (activeSourceBlock_ == blockIndex) {
        newActive = std::min(
            blockIndex, static_cast<int>(sourceBlocks_.size() - 1U));
    } else if (activeSourceBlock_ > blockIndex) {
        --newActive;
    }
    const bool activeChanged = newActive != activeSourceBlock_;
    activeSourceBlock_ = newActive;
    endSourceBlockMove();
    rebuildSourceBlockVertices();
    emit sourceBlocksChanged();
    if (activeChanged)
        emit activeSourceBlockChanged();
    update();
    return true;
}

void IcosphereItem::resetView()
{
    setViewAngles(-18.0f, 28.0f);
    setZoom(1.0f);
}

void IcosphereItem::alignViewToAxis()
{
    const QVector3D centreDirection =
        orientation_.conjugated()
            .rotatedVector(QVector3D(0.0f, 0.0f, 1.0f))
            .normalized();
    const globe::GeographicCoordinate centre =
        globe::Icosphere::geographicCoordinateFromDirection(
            {static_cast<double>(centreDirection.x()),
             static_cast<double>(centreDirection.y()),
             static_cast<double>(centreDirection.z())});
    const float alignedPitch = static_cast<float>(centre.latitudeDegrees);
    const float alignedYaw =
        static_cast<float>(centre.longitudeDegrees - 90.0);
    const QQuaternion alignedOrientation =
        orientationForAngles(alignedPitch, alignedYaw);
    const bool orientationWasChanged =
        std::abs(QQuaternion::dotProduct(orientation_,
                                         alignedOrientation)) < 0.999999f;
    const bool pitchWasChanged = !qFuzzyCompare(pitch_, alignedPitch);
    const bool yawWasChanged = !qFuzzyCompare(yaw_, alignedYaw);

    setViewAngles(alignedPitch, alignedYaw);

    if (orientationWasChanged && !pitchWasChanged)
        emit pitchChanged();
    if (orientationWasChanged && !yawWasChanged)
        emit yawChanged();
}

bool IcosphereItem::beginSurfaceDrag(qreal x, qreal y)
{
    const std::optional<QVector3D> point = surfacePointAt(x, y, false);
    if (!point) {
        surfaceDragActive_ = false;
        return false;
    }

    dragPreviousSurfacePoint_ = *point;
    dragPreviousPosition_ = QPointF(x, y);
    surfaceDragActive_ = true;
    if (waveSimulationRunning_) {
        ++waveInteractionRevision_;
        setWaveInteractionPaused(true);
    }
    return true;
}

void IcosphereItem::updateSurfaceDrag(qreal x, qreal y)
{
    if (!surfaceDragActive_)
        return;

    const std::optional<QVector3D> point = surfacePointAt(x, y, true);
    if (!point)
        return;

    QQuaternion dragRotation =
        QQuaternion::rotationTo(dragPreviousSurfacePoint_, *point);

    constexpr float maximumStepRadians =
        2.0f * 3.14159265358979323846f / 180.0f;
    float rotationRadians =
        2.0f * std::acos(std::clamp(std::abs(dragRotation.scalar()), 0.0f, 1.0f));

    const float cameraDistance = cameraDistanceForZoom(zoom_);
    const qreal projectedRadius =
        height() * 0.5
        / (std::tan(21.0 * 3.14159265358979323846 / 180.0)
           * std::sqrt(std::max(0.0001f,
                                cameraDistance * cameraDistance - 1.0f)));
    const qreal centerX = width() * 0.5;
    const qreal centerY = height() * 0.5;
    const qreal currentRadius = std::hypot(x - centerX, y - centerY);
    const qreal previousRadius =
        std::hypot(dragPreviousPosition_.x() - centerX,
                   dragPreviousPosition_.y() - centerY);
    const qreal rimWidth = std::clamp(projectedRadius * 0.025, 4.0, 12.0);
    if (currentRadius >= projectedRadius - rimWidth
        || previousRadius >= projectedRadius - rimWidth) {
        const qreal pixelDelta =
            std::hypot(x - dragPreviousPosition_.x(),
                       y - dragPreviousPosition_.y());
        const float cursorDrivenLimit = static_cast<float>(
            2.0 * pixelDelta / std::max<qreal>(projectedRadius, 1.0));
        const float edgeRotationLimit =
            std::max(0.5f * 3.14159265358979323846f / 180.0f,
                     cursorDrivenLimit);
        if (rotationRadians > edgeRotationLimit) {
            dragRotation =
                QQuaternion::slerp(QQuaternion(),
                                   dragRotation,
                                   edgeRotationLimit / rotationRadians).normalized();
            rotationRadians = edgeRotationLimit;
        }
    }

    const int stepCount = std::clamp(
        static_cast<int>(std::ceil(rotationRadians / maximumStepRadians)),
        1,
        90);
    const QQuaternion rotationStep =
        QQuaternion::slerp(QQuaternion(),
                           dragRotation,
                           1.0f / static_cast<float>(stepCount)).normalized();

    constexpr float minimumPoleVertical = 0.001f;
    const QVector3D northPole(0.0f, 1.0f, 0.0f);
    for (int step = 0; step < stepCount; ++step) {
        QQuaternion candidate = (rotationStep * orientation_).normalized();
        const QVector3D candidateNorth =
            candidate.rotatedVector(northPole).normalized();
        if (candidateNorth.y() < minimumPoleVertical) {
            QVector3D horizontal(candidateNorth.x(), 0.0f, candidateNorth.z());
            if (horizontal.lengthSquared() < 1.0e-8f) {
                const QVector3D currentNorth =
                    orientation_.rotatedVector(northPole).normalized();
                horizontal =
                    QVector3D(currentNorth.x(), 0.0f, currentNorth.z());
            }
            if (horizontal.lengthSquared() < 1.0e-8f)
                horizontal = QVector3D(0.0f, 0.0f, 1.0f);
            horizontal.normalize();
            const float horizontalLength =
                std::sqrt(1.0f - minimumPoleVertical * minimumPoleVertical);
            const QVector3D constrainedNorth(
                horizontal.x() * horizontalLength,
                minimumPoleVertical,
                horizontal.z() * horizontalLength);
            const QQuaternion correction =
                QQuaternion::rotationTo(candidateNorth, constrainedNorth);
            candidate = (correction * candidate).normalized();
        }
        orientation_ = candidate;
    }

    dragPreviousSurfacePoint_ = *point;
    dragPreviousPosition_ = QPointF(x, y);
    advanceViewRevision();
    update();
}

void IcosphereItem::endSurfaceDrag()
{
    surfaceDragActive_ = false;
    if (waveInteractionPaused_)
        scheduleWaveInteractionResume();
}

bool IcosphereItem::selectCellAt(qreal x, qreal y)
{
    const int foundCell = findCellAt(x, y);
    if (foundCell < 0)
        return false;
    return applySelection(foundCell);
}

bool IcosphereItem::selectCoordinate(double latitudeDegrees, double longitudeDegrees)
{
    if (!mesh_)
        return false;
    const globe::IcosphereCell *cell = mesh_->cellAtGeographicCoordinate(latitudeDegrees,
                                                                         longitudeDegrees);
    if (!cell)
        return false;

    const bool selected = applySelection(
        static_cast<int>(mesh_->cellIndex(*cell)));
    setViewAngles(static_cast<float>(latitudeDegrees),
                  static_cast<float>(longitudeDegrees - 90.0));
    return selected;
}

bool IcosphereItem::applySelection(int cellId)
{
    if (!mesh_ || cellId < 0
        || static_cast<std::size_t>(cellId) >= mesh_->cells().size()) {
        return false;
    }
    if (selectedCell_ == cellId)
        return true;

    selectedCell_ = cellId;
    rebuildSelectionVertices();
    emit selectionChanged();
    update();
    return true;
}

void IcosphereItem::clearSelection()
{
    if (selectedCell_ < 0)
        return;
    selectedCell_ = -1;
    rebuildSelectionVertices();
    emit selectionChanged();
    update();
}

bool IcosphereItem::updateHoverCoordinate(qreal x, qreal y)
{
    const std::optional<QVector3D> point = modelPointAt(x, y);
    if (!point) {
        clearHoverCoordinate();
        return false;
    }

    const globe::GeographicCoordinate coordinate =
        globe::Icosphere::geographicCoordinateFromDirection(
            {static_cast<double>(point->x()),
             static_cast<double>(point->y()),
             static_cast<double>(point->z())});
    int waveCell = -1;
    if (mesh_) {
        const globe::IcosphereCell *cell = mesh_->cellAtDirection(
            {static_cast<double>(point->x()),
             static_cast<double>(point->y()),
             static_cast<double>(point->z())});
        if (cell && !mesh_->isLand(*cell) && mesh_->depth(*cell) > 0.0f) {
            waveCell = static_cast<int>(mesh_->cellIndex(*cell));
        }
    }
    setHoverWaveCell(waveCell);
    const bool changed = !hoverCoordinateValid_
                         || std::abs(hoverLatitude_ - coordinate.latitudeDegrees) > 1e-7
                         || std::abs(hoverLongitude_ - coordinate.longitudeDegrees) > 1e-7;
    hoverCoordinateValid_ = true;
    hoverLatitude_ = coordinate.latitudeDegrees;
    hoverLongitude_ = coordinate.longitudeDegrees;
    if (changed)
        emit hoverCoordinateChanged();
    return true;
}

void IcosphereItem::clearHoverCoordinate()
{
    setHoverWaveCell(-1);
    if (!hoverCoordinateValid_)
        return;
    hoverCoordinateValid_ = false;
    emit hoverCoordinateChanged();
}

void IcosphereItem::setHoverWaveCell(int cell)
{
    if (hoverWaveCell_ == cell)
        return;
    hoverWaveCell_ = cell;
    invalidateHoverWaveHeight(true);
}

void IcosphereItem::invalidateHoverWaveHeight(bool advanceRequest)
{
    if (advanceRequest)
        ++hoverWaveHeightRequestRevision_;
    const bool changed = hoverWaveHeightValid_
                         || hoverWaveHeightMeters_ != 0.0;
    hoverWaveHeightValid_ = false;
    hoverWaveHeightMeters_ = 0.0;
    if (changed)
        emit hoverWaveHeightChanged();
    if (waveVisualizationActive_) {
        QQuickItem::update();
        if (window())
            window()->update();
    }
}

bool IcosphereItem::prepareMareographAt(qreal x, qreal y)
{
    const std::optional<QVector3D> point = modelPointAt(x, y);
    if (!point)
        return false;
    const globe::GeographicCoordinate coordinate =
        globe::Icosphere::geographicCoordinateFromDirection(
            {static_cast<double>(point->x()),
             static_cast<double>(point->y()),
             static_cast<double>(point->z())});
    pendingMareographCoordinateValid_ = true;
    pendingMareographLatitude_ = coordinate.latitudeDegrees;
    pendingMareographLongitude_ = coordinate.longitudeDegrees;
    emit pendingMareographCoordinateChanged();
    return true;
}

bool IcosphereItem::saveMareographsToActiveFile(QString &errorMessage)
{
    if (activeMareographPath_.empty()) {
        errorMessage = tr("Сначала выберите файл для мареографов.");
        return false;
    }
    std::string error;
    if (!sensors::save(activeMareographPath_, mareographs_, error)) {
        errorMessage = localization::backendError(error);
        return false;
    }
    return true;
}

bool IcosphereItem::addMareograph(const QString &name)
{
    const QString normalizedName = name.trimmed();
    if (!pendingMareographCoordinateValid_) {
        emit sensorOperationFinished(false,
                                     tr("Сначала укажите место мареографа на планете."));
        return false;
    }
    if (!coordinateIsInWater(pendingMareographLatitude_,
                             pendingMareographLongitude_)) {
        pendingMareographCoordinateValid_ = false;
        emit pendingMareographCoordinateChanged();
        emit sensorOperationFinished(
            false, tr("Мареограф нельзя разместить на суше."));
        return false;
    }
    if (normalizedName.isEmpty()) {
        emit sensorOperationFinished(false, tr("Введите название мареографа."));
        return false;
    }
    if (normalizedName.size() > 120) {
        emit sensorOperationFinished(false,
                                     tr("Название мареографа не должно быть длиннее 120 символов."));
        return false;
    }
    const auto duplicate = std::find_if(
        mareographs_.begin(), mareographs_.end(), [&normalizedName](const auto &entry) {
            return QString::compare(QString::fromUtf8(entry.name),
                                    normalizedName,
                                    Qt::CaseInsensitive) == 0;
        });
    if (duplicate != mareographs_.end()) {
        emit sensorOperationFinished(false,
                                     tr("Мареограф с таким названием уже существует."));
        return false;
    }
    if (activeMareographPath_.empty()) {
        emit sensorOperationFinished(false,
                                     tr("Сначала выберите файл для мареографов."));
        return false;
    }

    mareographs_.push_back({normalizedName.toUtf8().toStdString(),
                            pendingMareographLatitude_,
                            pendingMareographLongitude_});
    QString errorMessage;
    if (!saveMareographsToActiveFile(errorMessage)) {
        mareographs_.pop_back();
        emit sensorOperationFinished(false,
                                     tr("Не удалось добавить мареограф: %1").arg(errorMessage));
        return false;
    }

    pendingMareographCoordinateValid_ = false;
    rebuildSelectionVertices();
    rebuildMareographSampling();
    emit mareographsChanged();
    emit sensorOperationFinished(
        true, tr("Мареограф «%1» добавлен и сохранён.").arg(normalizedName));
    update();
    return true;
}

bool IcosphereItem::openMareographFile(const QUrl &fileUrl)
{
    const std::filesystem::path path = localPath(fileUrl);
    if (path.empty()) {
        emit sensorOperationFinished(false, tr("Файл мареографов не выбран."));
        return false;
    }
    std::vector<sensors::Mareograph> loaded;
    std::string error;
    if (!sensors::load(path, loaded, error)) {
        emit sensorOperationFinished(
            false, tr("Не удалось открыть файл мареографов: %1")
                       .arg(localization::backendError(error)));
        return false;
    }
    if (!mesh_) {
        emit sensorOperationFinished(
            false, tr("Дождитесь окончания загрузки карты."));
        return false;
    }
    const auto invalid = std::find_if(
        loaded.begin(),
        loaded.end(),
        [this](const sensors::Mareograph &mareograph) {
            return !coordinateIsInWater(mareograph.latitudeDegrees,
                                        mareograph.longitudeDegrees);
        });
    if (invalid != loaded.end()) {
        emit sensorOperationFinished(
            false,
            tr("Файл не открыт: мареограф «%1» находится на суше.")
                .arg(QString::fromUtf8(invalid->name)));
        return false;
    }

    mareographs_ = std::move(loaded);
    activeMareographPath_ = path;
    QSettings settings(QStringLiteral("DeepSeaWaves"), QStringLiteral("DeepSeaWaves"));
    settings.setValue(QStringLiteral("activeMareographPath"),
                      QString::fromStdWString(activeMareographPath_.wstring()));
    rebuildSelectionVertices();
    rebuildMareographSampling();
    emit mareographsChanged();
    emit mareographFileChanged();
    emit sensorOperationFinished(
        true,
        tr("Файл мареографов открыт: %1 (%2)")
            .arg(mareographFileName())
            .arg(mareographCount()));
    update();
    return true;
}

bool IcosphereItem::saveMareographsAs(const QUrl &fileUrl)
{
    std::filesystem::path path = localPath(fileUrl);
    if (path.empty()) {
        emit sensorOperationFinished(false, tr("Не выбран файл для сохранения."));
        return false;
    }
    if (QString::fromStdWString(path.extension().wstring())
            .compare(QStringLiteral(".dswsensors"), Qt::CaseInsensitive) != 0) {
        path += L".dswsensors";
    }
    const auto invalid = std::find_if(
        mareographs_.begin(),
        mareographs_.end(),
        [this](const sensors::Mareograph &mareograph) {
            return !coordinateIsInWater(mareograph.latitudeDegrees,
                                        mareograph.longitudeDegrees);
        });
    if (invalid != mareographs_.end()) {
        emit sensorOperationFinished(
            false,
            tr("Файл не сохранён: мареограф «%1» находится на суше.")
                .arg(QString::fromUtf8(invalid->name)));
        return false;
    }

    std::string error;
    if (!sensors::save(path, mareographs_, error)) {
        emit sensorOperationFinished(
            false, tr("Не удалось сохранить файл мареографов: %1")
                       .arg(localization::backendError(error)));
        return false;
    }
    activeMareographPath_ = path;
    QSettings settings(QStringLiteral("DeepSeaWaves"), QStringLiteral("DeepSeaWaves"));
    settings.setValue(QStringLiteral("activeMareographPath"),
                      QString::fromStdWString(activeMareographPath_.wstring()));
    emit mareographFileChanged();
    emit sensorOperationFinished(
        true, tr("Файл мареографов сохранён: %1").arg(mareographFileName()));
    return true;
}

bool IcosphereItem::closeMareographFile()
{
    if (activeMareographPath_.empty() && mareographs_.empty()) {
        emit sensorOperationFinished(false, tr("Мареографы не открыты."));
        return false;
    }

    const QString closedFileName = mareographFileName();
    activeMareographPath_.clear();
    mareographs_.clear();
    pendingMareographCoordinateValid_ = false;
    QSettings settings(QStringLiteral("DeepSeaWaves"), QStringLiteral("DeepSeaWaves"));
    settings.remove(QStringLiteral("activeMareographPath"));
    rebuildSelectionVertices();
    rebuildMareographSampling();
    emit mareographsChanged();
    emit mareographFileChanged();
    emit sensorOperationFinished(
        true,
        closedFileName.isEmpty()
            ? tr("Мареографы из результата закрыты.")
            : tr("Файл мареографов закрыт: %1").arg(closedFileName));
    update();
    return true;
}

void IcosphereItem::loadLastMareographFile()
{
    QSettings settings(QStringLiteral("DeepSeaWaves"), QStringLiteral("DeepSeaWaves"));
    const QString savedPath = settings.value(QStringLiteral("activeMareographPath"))
                                  .toString();
    if (savedPath.isEmpty())
        return;

    const std::filesystem::path path(savedPath.toStdWString());
    std::vector<sensors::Mareograph> loaded;
    std::string error;
    if (sensors::load(path, loaded, error)) {
        activeMareographPath_ = path;
        mareographs_ = std::move(loaded);
        return;
    }

    settings.remove(QStringLiteral("activeMareographPath"));
    const QString message = tr("Последний файл мареографов не загружен: %1")
                                .arg(localization::backendError(error));
    QTimer::singleShot(0, this, [this, message] {
        emit sensorOperationFinished(false, message);
    });
}

void IcosphereItem::rebuildMareographSampling()
{
    mareographWaveCells_.clear();
    mareographWaveCells_.reserve(mareographs_.size());
    if (mesh_) {
        const auto &cells = mesh_->cells();
        for (const sensors::Mareograph &mareograph : mareographs_) {
            const globe::IcosphereCell *cell =
                mesh_->cellAtGeographicCoordinate(
                    mareograph.latitudeDegrees,
                    mareograph.longitudeDegrees);
            const bool validCell = cell && !mesh_->isLand(*cell)
                                   && cell >= cells.data()
                                   && cell < cells.data() + cells.size();
            mareographWaveCells_.push_back(
                validCell
                    ? static_cast<std::uint32_t>(cell - cells.data())
                    : wavesim::invalidCellIndex);
        }
    }
    ++mareographWaveRevision_;
    mareographWaveSeries_.assign(mareographs_.size(), {});
    emit mareographWaveReadingsChanged();
    QQuickItem::update();
    if (window())
        window()->update();
}

void IcosphereItem::clearMareographWaveReadings()
{
    bool changed = mareographWaveSeries_.size() != mareographs_.size();
    mareographWaveSeries_.resize(mareographs_.size());
    for (MareographWaveSeries &series : mareographWaveSeries_) {
        changed = changed || !series.timeSeconds.empty()
                  || !series.heightMeters.empty();
        series.timeSeconds.clear();
        series.heightMeters.clear();
    }
    if (changed)
        emit mareographWaveReadingsChanged();
}

void IcosphereItem::updateMareographWaveReadingsFromRenderer(
    std::vector<wavesim::WaveSimulationGpu::MareographSample> samples)
{
    if (samples.empty() || mareographs_.empty())
        return;
    const bool firstReading = std::none_of(
        mareographWaveSeries_.begin(), mareographWaveSeries_.end(),
        [](const MareographWaveSeries &series) {
            return !series.heightMeters.empty();
        });
    std::sort(samples.begin(), samples.end(),
              [](const auto &first, const auto &second) {
                  return first.simulationTimeSeconds
                         < second.simulationTimeSeconds;
              });
    bool changed = false;
    constexpr std::size_t maximumStoredSamples = 100'000U;
    constexpr std::size_t trimSampleCount = 10'000U;
    for (const auto &sample : samples) {
        if (sample.mareographRevision != mareographWaveRevision_
            || !std::isfinite(sample.simulationTimeSeconds)
            || sample.simulationTimeSeconds < 0.0
            || sample.heightsMeters.size() != mareographWaveSeries_.size()) {
            continue;
        }
        for (std::size_t index = 0;
             index < mareographWaveSeries_.size();
             ++index) {
            const float height = sample.heightsMeters[index];
            if (!std::isfinite(height) || std::abs(height) > 1.0e20f)
                continue;
            MareographWaveSeries &series = mareographWaveSeries_[index];
            if (!series.timeSeconds.empty()
                && sample.simulationTimeSeconds
                       < series.timeSeconds.back() - 1.0e-9) {
                continue;
            }
            if (!series.timeSeconds.empty()
                && std::abs(sample.simulationTimeSeconds
                            - series.timeSeconds.back()) <= 1.0e-9) {
                series.heightMeters.back() = height;
            } else {
                if (series.timeSeconds.size() >= maximumStoredSamples) {
                    series.timeSeconds.erase(
                        series.timeSeconds.begin(),
                        series.timeSeconds.begin()
                            + static_cast<std::ptrdiff_t>(trimSampleCount));
                    series.heightMeters.erase(
                        series.heightMeters.begin(),
                        series.heightMeters.begin()
                            + static_cast<std::ptrdiff_t>(trimSampleCount));
                }
                series.timeSeconds.push_back(sample.simulationTimeSeconds);
                series.heightMeters.push_back(height);
            }
            changed = true;
        }
    }
    if (changed) {
        if (firstReading) {
            qInfo().noquote()
                << "Mareograph GPU sampling started:"
                << mareographWaveSeries_.size() << "sensors";
        }
        emit mareographWaveReadingsChanged();
    }
}

void IcosphereItem::updateWaveSnapshotsFromRenderer(
    std::vector<wavesim::WaveSimulationGpu::FieldSnapshot> snapshots)
{
    if (snapshots.empty())
        return;

    bool changed = false;
    for (wavesim::WaveSimulationGpu::FieldSnapshot &captured : snapshots) {
        if (!captured.error.isEmpty()) {
            emit waveSimulationOperationFinished(
                false,
                tr("Не удалось сохранить снимок на t = %1 с: %2")
                    .arg(captured.simulationTimeSeconds, 0, 'f', 3)
                    .arg(captured.error));
            continue;
        }
        if (captured.uploadRevision != waveSimulationMeshRevision_
            || !std::isfinite(captured.simulationTimeSeconds)
            || captured.simulationTimeSeconds < 0.0
            || captured.cellIndices.size() != captured.heightMeters.size()) {
            continue;
        }
        if (!waveResultSnapshots_.empty()
            && captured.simulationTimeSeconds
                   <= waveResultSnapshots_.back().simulationTimeSeconds
                          + 1.0e-9) {
            continue;
        }

        waveabs::MaximumHeightData::WaveSnapshot snapshot;
        snapshot.simulationTimeSeconds = captured.simulationTimeSeconds;
        snapshot.maximumAbsoluteHeightMeters =
            captured.maximumAbsoluteHeightMeters;
        snapshot.cellLevelShift = captured.cellLevelShift;
        snapshot.cellIndices = std::move(captured.cellIndices);
        snapshot.heightMeters = std::move(captured.heightMeters);
        waveResultSnapshots_.push_back(std::move(snapshot));
        changed = true;
    }
    if (changed)
        emit waveResultStateChanged();
}

bool IcosphereItem::saveSourceBlocksToActiveFile(QString &errorMessage)
{
    if (activeSourceBlockPath_.empty()) {
        errorMessage = tr("Сначала выберите файл для блоков.");
        return false;
    }
    if (!sourceBlocksCanBeSaved(errorMessage))
        return false;
    std::string error;
    if (!sources::save(activeSourceBlockPath_, sourceBlocks_, error)) {
        errorMessage = localization::backendError(error);
        return false;
    }
    savedSourceBlocks_ = sourceBlocks_;
    setSourceBlocksDirty(false);
    return true;
}

bool IcosphereItem::openSourceBlockFile(const QUrl &fileUrl)
{
    const std::filesystem::path path = localPath(fileUrl);
    if (path.empty()) {
        emit sourceBlockOperationFinished(
            false, tr("Файл блоков не выбран."));
        return false;
    }

    std::vector<sources::SourceBlock> loaded;
    std::string error;
    if (!sources::load(path, loaded, error)) {
        emit sourceBlockOperationFinished(
            false,
            tr("Не удалось открыть файл блоков: %1")
                .arg(localization::backendError(error)));
        return false;
    }
    sourceBlocks_ = std::move(loaded);
    savedSourceBlocks_ = sourceBlocks_;
    activeSourceBlockPath_ = path;
    activeSourceBlock_ = -1;
    setSourceBlocksDirty(false);
    endSourceBlockMove();
    QSettings settings(QStringLiteral("DeepSeaWaves"),
                       QStringLiteral("DeepSeaWaves"));
    settings.setValue(
        QStringLiteral("activeSourceBlockPath"),
        QString::fromStdWString(activeSourceBlockPath_.wstring()));
    rebuildSourceBlockVertices();
    emit sourceBlocksChanged();
    emit sourceBlockFileChanged();
    emit activeSourceBlockChanged();
    emit sourceBlockOperationFinished(
        true,
        tr("Файл блоков открыт: %1 (%2)")
            .arg(sourceBlockFileName())
            .arg(sourceBlockCount()));
    update();
    return true;
}

bool IcosphereItem::saveSourceBlocksAs(const QUrl &fileUrl)
{
    QString validationError;
    if (!sourceBlocksCanBeSaved(validationError)) {
        emit sourceBlockOperationFinished(
            false, tr("Файл не сохранён: %1").arg(validationError));
        return false;
    }

    std::filesystem::path path = localPath(fileUrl);
    if (path.empty()) {
        emit sourceBlockOperationFinished(
            false, tr("Не выбран файл для сохранения блоков."));
        return false;
    }
    if (QString::fromStdWString(path.extension().wstring())
            .compare(QStringLiteral(".dswblocks"), Qt::CaseInsensitive)
        != 0) {
        path += L".dswblocks";
    }
    std::string error;
    if (!sources::save(path, sourceBlocks_, error)) {
        emit sourceBlockOperationFinished(
            false,
            tr("Не удалось сохранить файл блоков: %1")
                .arg(localization::backendError(error)));
        return false;
    }
    savedSourceBlocks_ = sourceBlocks_;
    activeSourceBlockPath_ = path;
    setSourceBlocksDirty(false);
    QSettings settings(QStringLiteral("DeepSeaWaves"),
                       QStringLiteral("DeepSeaWaves"));
    settings.setValue(
        QStringLiteral("activeSourceBlockPath"),
        QString::fromStdWString(activeSourceBlockPath_.wstring()));
    emit sourceBlockFileChanged();
    emit sourceBlockOperationFinished(
        true,
        tr("Файл блоков сохранён: %1").arg(sourceBlockFileName()));
    return true;
}

bool IcosphereItem::closeSourceBlockFile()
{
    if (activeSourceBlockPath_.empty()) {
        emit sourceBlockOperationFinished(
            false, tr("Файл блоков не открыт."));
        return false;
    }

    const QString closedFileName = sourceBlockFileName();
    activeSourceBlockPath_.clear();
    sourceBlocks_.clear();
    savedSourceBlocks_.clear();
    activeSourceBlock_ = -1;
    setSourceBlocksDirty(false);
    finishSourceBlockEditingSession();
    endSourceBlockMove();
    QSettings settings(QStringLiteral("DeepSeaWaves"),
                       QStringLiteral("DeepSeaWaves"));
    settings.remove(QStringLiteral("activeSourceBlockPath"));
    rebuildSourceBlockVertices();
    emit sourceBlocksChanged();
    emit sourceBlockFileChanged();
    emit activeSourceBlockChanged();
    emit sourceBlockOperationFinished(
        true, tr("Файл блоков закрыт: %1").arg(closedFileName));
    update();
    return true;
}

bool IcosphereItem::commitSourceBlocks()
{
    QString errorMessage;
    if (!saveSourceBlocksToActiveFile(errorMessage)) {
        emit sourceBlockOperationFinished(
            false,
            tr("Не удалось сохранить блоки: %1").arg(errorMessage));
        return false;
    }
    emit sourceBlockOperationFinished(
        true,
        tr("Блоки сохранены: %1").arg(sourceBlockFileName()));
    return true;
}

bool IcosphereItem::validateSourceBlocksForSave()
{
    QString errorMessage;
    if (sourceBlocksCanBeSaved(errorMessage))
        return true;
    emit sourceBlockOperationFinished(
        false, tr("Сохранение блоков невозможно: %1").arg(errorMessage));
    return false;
}

void IcosphereItem::beginSourceBlockEditingSession()
{
    if (sourceBlockEditingSessionActive_)
        return;
    sourceBlockEditingSessionActive_ = true;
}

void IcosphereItem::finishSourceBlockEditingSession()
{
    sourceBlockEditingSessionActive_ = false;
}

bool IcosphereItem::discardSourceBlockEdits()
{
    if (!sourceBlockEditingSessionActive_)
        return false;

    sourceBlocks_ = savedSourceBlocks_;
    sourceBlockEditingSessionActive_ = false;
    activeSourceBlock_ = -1;
    endSourceBlockMove();
    setSourceBlocksDirty(false);
    rebuildSourceBlockVertices();
    emit sourceBlocksChanged();
    emit activeSourceBlockChanged();
    emit sourceBlockOperationFinished(
        true, tr("Несохранённые изменения блоков удалены."));
    update();
    return true;
}

void IcosphereItem::loadLastSourceBlockFile()
{
    QSettings settings(QStringLiteral("DeepSeaWaves"),
                       QStringLiteral("DeepSeaWaves"));
    const QString savedPath =
        settings.value(QStringLiteral("activeSourceBlockPath")).toString();
    if (savedPath.isEmpty())
        return;

    const std::filesystem::path path(savedPath.toStdWString());
    std::vector<sources::SourceBlock> loaded;
    std::string error;
    if (sources::load(path, loaded, error)) {
        activeSourceBlockPath_ = path;
        sourceBlocks_ = std::move(loaded);
        savedSourceBlocks_ = sourceBlocks_;
        setSourceBlocksDirty(false);
        rebuildSourceBlockVertices();
        return;
    }

    settings.remove(QStringLiteral("activeSourceBlockPath"));
    const QString message =
        tr("Последний файл блоков не загружен: %1")
            .arg(localization::backendError(error));
    QTimer::singleShot(0, this, [this, message] {
        emit sourceBlockOperationFinished(false, message);
    });
}

void IcosphereItem::importNetCdf(const QUrl &sourceUrl, const QUrl &targetUrl)
{
    if (loading_ || refining_ || meshWatcher_.isRunning()
        || bathymetryWatcher_.isRunning() || !mesh_) {
        emit bathymetryOperationFinished(false,
                                         tr("Дождитесь окончания текущей загрузки."));
        return;
    }

    const std::filesystem::path sourcePath = localPath(sourceUrl);
    std::filesystem::path targetPath = localPath(targetUrl);
    if (sourcePath.empty() || targetPath.empty()) {
        emit bathymetryOperationFinished(false, tr("Не выбран исходный или конечный файл."));
        return;
    }
    if (targetPath.extension() != L".dswterrain")
        targetPath += L".dswterrain";

    loading_ = true;
    setLoadingProgress(0.0);
    loadingMessage_ = tr("Чтение и преобразование NetCDF…");
    emit loadingChanged();
    const std::shared_ptr<const globe::Icosphere> mesh = mesh_;
    bathymetryWatcher_.setFuture(QtConcurrent::run(
        [sourcePath, targetPath, mesh](QPromise<BathymetryImportResult> &promise) {
            promise.setProgressRange(0, 1000);
            BathymetryImportResult result;
            result.targetPath = targetPath;
            auto reportProgress = [&promise](float value) {
                promise.setProgressValue(static_cast<int>(std::lround(
                    std::clamp(value, 0.0f, 1.0f) * 1000.0f)));
            };
            result.success = terrain::importNetCdf(sourcePath,
                                                   targetPath,
                                                   *mesh,
                                                   result.error,
                                                   reportProgress);
            promise.addResult(std::move(result));
        }));
}

void IcosphereItem::openTerrainFile(const QUrl &fileUrl)
{
    if (bathymetryWatcher_.isRunning()) {
        emit bathymetryOperationFinished(false,
                                         tr("Дождитесь окончания текущей загрузки."));
        return;
    }
    const std::filesystem::path path = localPath(fileUrl);
    if (path.empty()) {
        emit bathymetryOperationFinished(false, tr("Файл карты не выбран."));
        return;
    }
    requestedTerrainPath_ = path;
    pendingTerrainNotification_ = true;
    if (meshWatcher_.isRunning()) {
        meshBuildRestartPending_ = true;
        meshWatcher_.cancel();
        setLoadingMessage(tr("Переключение на выбранную карту…"));
        return;
    }
    if (loading_ || refining_) {
        meshBuildRestartPending_ = true;
        setLoadingMessage(tr("Переключение на выбранную карту…"));
        return;
    }
    startMeshBuild(subdivision_,
                   requestedTerrainPath_);
}

void IcosphereItem::useProceduralTerrain()
{
    if (bathymetryWatcher_.isRunning()) {
        emit bathymetryOperationFinished(false,
                                         tr("Дождитесь окончания текущей загрузки."));
        return;
    }
    requestedTerrainPath_.clear();
    pendingTerrainNotification_ = true;
    QSettings settings(QStringLiteral("DeepSeaWaves"), QStringLiteral("DeepSeaWaves"));
    settings.remove(QStringLiteral("activeTerrainPath"));
    if (meshWatcher_.isRunning()) {
        meshBuildRestartPending_ = true;
        meshWatcher_.cancel();
        setLoadingMessage(tr("Переключение на процедурную карту…"));
        return;
    }
    if (loading_ || refining_) {
        meshBuildRestartPending_ = true;
        setLoadingMessage(tr("Переключение на процедурную карту…"));
        return;
    }
    startMeshBuild(subdivision_,
                   requestedTerrainPath_);
}

void IcosphereItem::invalidateWaveResult()
{
    ++waveResultRequestRevision_;
    waveResultReadbackRequested_ = false;
    if (waveResultLoadWatcher_.isRunning())
        waveResultLoadWatcher_.cancel();
    const bool hadSnapshot = static_cast<bool>(waveMaximumSnapshotValues_);
    const bool changed = waveResultAvailable_
                         || waveResultPreparing_
                         || waveResultLoading_
                         || !waveResultError_.isEmpty()
                         || waveResultTimeSeconds_ != 0.0
                         || waveResultMaximumMeters_ != 0.0
                         || static_cast<bool>(waveResultValues_)
                         || !waveResultMareographs_.empty()
                         || !waveResultSnapshots_.empty()
                         || waveResultSelectedSnapshot_ >= 0
                         || hadSnapshot
                         || !activeWaveResultPath_.empty();
    waveResultAvailable_ = false;
    waveResultPreparing_ = false;
    waveResultLoading_ = false;
    waveResultLoadingProgress_ = 0.0;
    waveResultReadOnly_ = false;
    waveResultTimeSeconds_ = 0.0;
    waveResultMaximumMeters_ = 0.0;
    waveResultSnapshotIntervalSeconds_ = 0;
    waveResultSelectedSnapshot_ = -1;
    waveSnapshotDisplay_ = false;
    waveResultError_.clear();
    waveResultValues_.reset();
    waveResultMeshIdentity_ = {};
    waveResultMareographs_.clear();
    waveResultSnapshots_.clear();
    activeWaveResultPath_.clear();
    if (hadSnapshot) {
        waveMaximumSnapshotValues_.reset();
        ++waveMaximumSnapshotRevision_;
    }
    if (changed)
        emit waveResultStateChanged();
    QQuickItem::update();
    if (window())
        window()->update();
}

void IcosphereItem::beginWaveResultPreparation()
{
    if (waveResultAvailable_ || waveResultPreparing_ || waveResultSaving_
        || waveResultLoading_) {
        emit waveResultPresentationRequested();
        return;
    }

    ++waveResultRequestRevision_;
    waveResultReadbackRequested_ = true;
    waveResultPreparing_ = true;
    waveResultAvailable_ = false;
    waveResultTimeSeconds_ = 0.0;
    waveResultMaximumMeters_ = 0.0;
    waveResultError_.clear();
    waveResultValues_.reset();
    waveResultMeshIdentity_ = {};
    activeWaveResultPath_.clear();
    waveResultReadOnly_ = false;
    emit waveResultStateChanged();
    emit waveResultPresentationRequested();
    QQuickItem::update();
    if (window())
        window()->update();
}

bool IcosphereItem::finalizeWaveSimulationResult()
{
    if (waveResultAvailable_ || waveResultPreparing_ || waveResultSaving_
        || waveResultLoading_) {
        emit waveResultPresentationRequested();
        return true;
    }
    if (!waveSimulationReady_ || !waveSimulationInitialized_) {
        emit waveSimulationOperationFinished(
            false,
            tr("Сначала запустите расчёт волн."));
        return false;
    }
    if (waveSimulationTimeSeconds_ <= 0.0) {
        emit waveSimulationOperationFinished(
            false,
            tr("Для результата нужен хотя бы один выполненный шаг расчёта."));
        return false;
    }
    if (waveSimulationRunning_)
        setWaveSimulationRunning(false);
    beginWaveResultPreparation();
    return true;
}

bool IcosphereItem::saveWaveResultAs(const QUrl &fileUrl)
{
    if (!waveResultAvailable_ || !waveResultValues_
        || waveResultMeshIdentity_.cellCount == 0) {
        emit waveSimulationOperationFinished(
            false,
            tr("Карта максимальных высот ещё не подготовлена."));
        return false;
    }
    if (waveResultLoading_ || waveResultPreparing_) {
        emit waveSimulationOperationFinished(
            false,
            tr("Дождитесь окончания подготовки или открытия результата."));
        return false;
    }
    if (waveResultSaving_ || waveResultSaveWatcher_.isRunning()) {
        emit waveSimulationOperationFinished(
            false,
            tr("Сохранение результата уже выполняется."));
        return false;
    }

    std::filesystem::path path = localPath(fileUrl);
    if (path.empty()) {
        emit waveSimulationOperationFinished(
            false,
            tr("Не выбран файл для сохранения результата."));
        return false;
    }
    if (QString::fromStdWString(path.extension().wstring())
            .compare(QStringLiteral(".dswend"), Qt::CaseInsensitive) != 0) {
        path += L".dswend";
    }

    const std::shared_ptr<const std::vector<float>> values =
        waveResultValues_;
    const waveabs::MeshIdentity resultMesh = waveResultMeshIdentity_;
    const double resultTimeSeconds = waveResultTimeSeconds_;
    const int snapshotIntervalSeconds = waveResultSnapshotIntervalSeconds_;
    const auto resultMareographs = waveResultMareographs_;
    const auto resultSnapshots = waveResultSnapshots_;
    const std::uint64_t requestRevision = waveResultRequestRevision_;
    waveResultSaving_ = true;
    waveResultError_.clear();
    emit waveResultStateChanged();
    waveResultSaveWatcher_.setFuture(QtConcurrent::run(
        [path,
         values,
         resultMesh,
         resultTimeSeconds,
         snapshotIntervalSeconds,
         resultMareographs,
         resultSnapshots,
         requestRevision] {
            WaveResultSaveResult result;
            try {
                result.path = path;
                result.requestRevision = requestRevision;
                waveabs::MaximumHeightData data;
                data.mesh = resultMesh;
                data.simulationTimeSeconds = resultTimeSeconds;
                data.snapshotIntervalSeconds = static_cast<std::uint32_t>(
                    std::max(0, snapshotIntervalSeconds));
                data.maximumAbsoluteHeightMeters.assign(values->begin(),
                                                         values->end());
                data.mareographs = resultMareographs;
                data.snapshots = resultSnapshots;
                result.success = waveabs::save(path, data, result.error);
            } catch (const std::bad_alloc &) {
                result.error =
                    "Недостаточно памяти для сохранения результата.";
            } catch (const std::exception &exception) {
                result.error = exception.what();
            } catch (...) {
                result.error = "Не удалось подготовить файл результата.";
            }
            return result;
        }));
    return true;
}

void IcosphereItem::finishWaveResultSave()
{
    WaveResultSaveResult result;
    try {
        result = waveResultSaveWatcher_.result();
    } catch (const std::bad_alloc &) {
        result.error = "Недостаточно памяти для завершения сохранения.";
    } catch (const std::exception &exception) {
        result.error = exception.what();
    } catch (...) {
        result.error = "Не удалось завершить сохранение результата.";
    }
    waveResultSaving_ = false;
    const bool resultIsCurrent =
        result.requestRevision == waveResultRequestRevision_;
    if (resultIsCurrent) {
        if (!result.success) {
            waveResultError_ = localization::backendError(result.error);
        } else {
            waveResultError_.clear();
            activeWaveResultPath_ = result.path;
        }
    }
    emit waveResultStateChanged();
    if (result.success) {
        emit waveSimulationOperationFinished(
            true,
            tr("Результат расчёта сохранён: %1")
                .arg(QString::fromStdWString(
                    result.path.filename().wstring())));
    } else {
        emit waveSimulationOperationFinished(
            false,
            tr("Не удалось сохранить результат расчёта: %1")
                .arg(localization::backendError(result.error)));
    }
}

bool IcosphereItem::openWaveResultFile(const QUrl &fileUrl)
{
    if (waveResultLoading_ || waveResultLoadWatcher_.isRunning()) {
        emit waveSimulationOperationFinished(
            false,
            tr("Открытие результата уже выполняется."));
        return false;
    }
    if (waveResultPreparing_ || waveResultSaving_) {
        emit waveSimulationOperationFinished(
            false,
            tr("Дождитесь окончания текущей операции с результатом."));
        return false;
    }
    if (!waveSimulationUpload_) {
        emit waveSimulationOperationFinished(
            false,
            tr("Текущая сетка не поддерживает GPU-просмотр файлов .dswend."));
        return false;
    }

    const std::filesystem::path path = localPath(fileUrl);
    if (path.empty()) {
        emit waveSimulationOperationFinished(
            false,
            tr("Файл результата не выбран."));
        return false;
    }

    if (waveSimulationRunning_)
        setWaveSimulationRunning(false);

    const waveabs::MeshIdentity expectedMesh =
        meshIdentityForUpload(*waveSimulationUpload_);
    const std::uint64_t meshRevision = waveSimulationMeshRevision_;
    const std::uint64_t requestRevision = ++waveResultRequestRevision_;
    waveResultReadbackRequested_ = false;
    waveResultLoading_ = true;
    waveResultLoadingProgress_ = 0.0;
    waveResultError_.clear();
    emit waveResultStateChanged();
    emit waveResultPresentationRequested();

    waveResultLoadWatcher_.setFuture(QtConcurrent::run(
        [path,
         expectedMesh,
         meshRevision,
         requestRevision](QPromise<WaveResultLoadResult> &promise) {
            promise.setProgressRange(0, 1000);
            WaveResultLoadResult result;
            result.path = path;
            result.mesh = expectedMesh;
            result.meshRevision = meshRevision;
            result.requestRevision = requestRevision;
            try {
                waveabs::MaximumHeightData data;
                auto reportProgress = [&promise](float value) {
                    if (promise.isCanceled())
                        throw std::runtime_error("Result opening canceled");
                    promise.setProgressValue(static_cast<int>(std::lround(
                        std::clamp(value, 0.0f, 1.0f) * 1000.0f)));
                };
                result.success = waveabs::loadForMesh(path,
                                                      expectedMesh,
                                                      data,
                                                      result.error,
                                                      reportProgress);
                if (promise.isCanceled())
                    return;
                if (result.success) {
                    result.mesh = data.mesh;
                    result.simulationTimeSeconds =
                        data.simulationTimeSeconds;
                    result.maximumHeightMeters = data.maximumHeightMeters;
                    result.data =
                        std::make_shared<waveabs::MaximumHeightData>(
                            std::move(data));
                    result.values = std::shared_ptr<const std::vector<float>>(
                        result.data,
                        &result.data->maximumAbsoluteHeightMeters);
                }
            } catch (const std::bad_alloc &) {
                result.error =
                    "Недостаточно памяти для открытия результата.";
                result.success = false;
            } catch (const std::exception &exception) {
                result.error = exception.what();
                result.success = false;
            } catch (...) {
                result.error = "Не удалось открыть файл результата.";
                result.success = false;
            }
            if (!promise.isCanceled())
                promise.addResult(std::move(result));
        }));
    QQuickItem::update();
    if (window())
        window()->update();
    return true;
}

void IcosphereItem::finishWaveResultLoad()
{
    if (waveResultLoadWatcher_.isCanceled()
        || waveResultLoadWatcher_.future().resultCount() == 0) {
        if (waveResultLoading_) {
            waveResultLoading_ = false;
            waveResultLoadingProgress_ = 0.0;
            waveResultError_ = waveResultLoadWatcher_.isCanceled()
                ? tr("Открытие результата отменено.")
                : tr("Не удалось получить данные из файла результата.");
            emit waveResultStateChanged();
            emit waveSimulationOperationFinished(
                false,
                waveResultError_);
        }
        return;
    }

    WaveResultLoadResult result;
    bool obtainedResult = true;
    try {
        result = waveResultLoadWatcher_.result();
    } catch (const std::bad_alloc &) {
        result.error = "Недостаточно памяти для завершения открытия.";
        obtainedResult = false;
    } catch (const std::exception &exception) {
        result.error = exception.what();
        obtainedResult = false;
    } catch (...) {
        result.error = "Не удалось завершить открытие результата.";
        obtainedResult = false;
    }
    if (!obtainedResult) {
        if (waveResultLoading_) {
            waveResultLoading_ = false;
            waveResultLoadingProgress_ = 0.0;
            waveResultError_ = localization::backendError(result.error);
            emit waveResultStateChanged();
            emit waveSimulationOperationFinished(
                false,
                tr("Не удалось открыть результат расчёта: %1")
                    .arg(waveResultError_));
        }
        return;
    }

    if (result.requestRevision != waveResultRequestRevision_
        || result.meshRevision != waveSimulationMeshRevision_) {
        return;
    }

    const waveabs::MeshIdentity currentMesh = waveSimulationUpload_
        ? meshIdentityForUpload(*waveSimulationUpload_)
        : waveabs::MeshIdentity{};
    const bool validIdentity = sameMeshIdentity(result.mesh, currentMesh);
    const bool validValues = result.values
        && result.values->size()
               == static_cast<std::size_t>(currentMesh.cellCount);
    const bool validMetadata = result.data
        && sameMeshIdentity(result.data->mesh, result.mesh)
        && std::isfinite(result.simulationTimeSeconds)
        && result.simulationTimeSeconds >= 0.0
        && std::isfinite(result.maximumHeightMeters)
        && result.maximumHeightMeters >= 0.0f;

    waveResultLoading_ = false;
    waveResultLoadingProgress_ = result.success ? 1.0 : 0.0;
    if (!result.success || !validIdentity || !validValues
        || !validMetadata) {
        waveResultError_ = !result.error.empty()
            ? localization::backendError(result.error)
            : tr("Файл результата несовместим с текущей сеткой и батиметрией.");
        emit waveResultStateChanged();
        emit waveSimulationOperationFinished(
            false,
            tr("Не удалось открыть карту максимальных высот: %1")
                .arg(waveResultError_));
        return;
    }

    waveResultValues_ = std::move(result.values);
    waveResultMeshIdentity_ = result.mesh;
    waveResultTimeSeconds_ = result.simulationTimeSeconds;
    waveResultMaximumMeters_ = result.maximumHeightMeters;
    waveResultSnapshotIntervalSeconds_ = static_cast<int>(
        std::min<std::uint32_t>(
            result.data->snapshotIntervalSeconds,
            static_cast<std::uint32_t>(std::numeric_limits<int>::max())));
    waveResultMareographs_ = std::move(result.data->mareographs);
    waveResultSnapshots_ = std::move(result.data->snapshots);
    waveResultSelectedSnapshot_ = -1;
    waveSnapshotDisplay_ = false;
    waveResultError_.clear();
    waveResultAvailable_ = true;
    waveResultReadOnly_ = true;
    activeWaveResultPath_ = result.path;
    waveMaximumSnapshotValues_ = waveResultValues_;
    ++waveMaximumSnapshotRevision_;

    waveSimulationLifecycle_.resetRealTime();
    waveSimulationRunning_ = false;
    waveSimulationInitialized_ = false;
    waveSimulationUsesSourceBlocks_ = false;
    waveSimulationSources_.clear();
    waveSimulationSourceSeeds_.reset();
    waveSimulationTimeSeconds_ = waveResultTimeSeconds_;
    waveObservedCurrentMaximumMeters_ = 0.0;
    waveObservedHistoricalMaximumMeters_ = waveResultMaximumMeters_;
    waveVisualizationActive_ = true;
    waveMaximumDisplay_ = true;

    mareographs_.clear();
    mareographs_.reserve(waveResultMareographs_.size());
    for (const auto &series : waveResultMareographs_) {
        mareographs_.push_back({series.name,
                                series.latitudeDegrees,
                                series.longitudeDegrees});
    }
    activeMareographPath_.clear();
    rebuildMareographSampling();
    mareographWaveSeries_.resize(waveResultMareographs_.size());
    for (std::size_t index = 0; index < waveResultMareographs_.size(); ++index) {
        mareographWaveSeries_[index].timeSeconds =
            waveResultMareographs_[index].timeSeconds;
        mareographWaveSeries_[index].heightMeters =
            waveResultMareographs_[index].heightMeters;
    }
    emit mareographsChanged();
    emit mareographFileChanged();
    emit mareographWaveReadingsChanged();
    ++waveSimulationResetRevision_;
    ++waveSimulationControlRevision_;
    invalidateHoverWaveHeight(true);

    emit waveResultStateChanged();
    emit waveSimulationStateChanged();
    emit waveSimulationTimeChanged();
    emit waveSimulationStatisticsChanged();
    emit waveResultPresentationRequested();
    emit waveSimulationOperationFinished(
        true,
        tr("Результат расчёта открыт: %1")
            .arg(waveResultFileName()));
    QQuickItem::update();
    if (window())
        window()->update();
}

bool IcosphereItem::showWaveResultOnMap()
{
    if (!waveResultAvailable_ || !waveResultValues_) {
        emit waveSimulationOperationFinished(
            false,
            tr("Карта максимальных высот ещё не подготовлена."));
        return false;
    }
    if (waveSimulationRunning_)
        setWaveSimulationRunning(false);
    waveMaximumSnapshotValues_ = waveResultValues_;
    ++waveMaximumSnapshotRevision_;
    waveResultReadOnly_ = true;
    waveSimulationLifecycle_.resetRealTime();
    waveSimulationInitialized_ = false;
    waveSimulationRunning_ = false;
    waveSimulationUsesSourceBlocks_ = false;
    waveSimulationSources_.clear();
    waveSimulationSourceSeeds_.reset();
    ++waveSimulationControlRevision_;
    waveVisualizationActive_ = true;
    waveMaximumDisplay_ = true;
    waveSnapshotDisplay_ = false;
    waveResultSelectedSnapshot_ = -1;
    waveSimulationTimeSeconds_ = waveResultTimeSeconds_;
    waveObservedHistoricalMaximumMeters_ = waveResultMaximumMeters_;
    invalidateHoverWaveHeight(true);
    emit waveSimulationStateChanged();
    emit waveSimulationTimeChanged();
    emit waveSimulationStatisticsChanged();
    emit waveResultStateChanged();
    QQuickItem::update();
    if (window())
        window()->update();
    return true;
}

bool IcosphereItem::showWaveResultSnapshot(int index)
{
    if (!waveResultAvailable_ || !waveResultValues_
        || index < 0
        || static_cast<std::size_t>(index) >= waveResultSnapshots_.size()) {
        emit waveSimulationOperationFinished(
            false,
            tr("Выбранный снимок результата недоступен."));
        return false;
    }

    const auto &snapshot = waveResultSnapshots_[static_cast<std::size_t>(index)];
    try {
        auto values = std::make_shared<std::vector<float>>(
            waveResultValues_->size(), 0.0f);
        const std::uint64_t childCount =
            std::uint64_t{1} << snapshot.cellLevelShift;
        for (std::size_t entry = 0; entry < snapshot.cellIndices.size(); ++entry) {
            const std::uint64_t firstCell =
                static_cast<std::uint64_t>(snapshot.cellIndices[entry])
                << snapshot.cellLevelShift;
            if (firstCell >= values->size()
                || childCount > values->size() - firstCell) {
                throw std::runtime_error("Snapshot cell is outside the current mesh");
            }
            std::fill_n(values->begin()
                            + static_cast<std::ptrdiff_t>(firstCell),
                        static_cast<std::size_t>(childCount),
                        snapshot.heightMeters[entry]);
        }
        waveMaximumSnapshotValues_ = std::move(values);
    } catch (const std::bad_alloc &) {
        emit waveSimulationOperationFinished(
            false,
            tr("Недостаточно памяти для показа снимка на карте."));
        return false;
    } catch (const std::exception &exception) {
        emit waveSimulationOperationFinished(
            false,
            tr("Не удалось показать снимок: %1")
                .arg(localization::backendError(
                    QString::fromUtf8(exception.what()))));
        return false;
    }

    if (waveSimulationRunning_)
        setWaveSimulationRunning(false);
    ++waveMaximumSnapshotRevision_;
    waveResultReadOnly_ = true;
    waveSimulationLifecycle_.resetRealTime();
    waveSimulationInitialized_ = false;
    waveSimulationRunning_ = false;
    waveSimulationUsesSourceBlocks_ = false;
    waveSimulationSources_.clear();
    waveSimulationSourceSeeds_.reset();
    waveSimulationTimeSeconds_ = snapshot.simulationTimeSeconds;
    waveObservedCurrentMaximumMeters_ = snapshot.maximumAbsoluteHeightMeters;
    waveObservedHistoricalMaximumMeters_ = snapshot.maximumAbsoluteHeightMeters;
    waveVisualizationActive_ = true;
    waveMaximumDisplay_ = true;
    waveSnapshotDisplay_ = true;
    waveResultSelectedSnapshot_ = index;
    ++waveSimulationControlRevision_;
    invalidateHoverWaveHeight(true);
    emit waveResultStateChanged();
    emit waveSimulationStateChanged();
    emit waveSimulationTimeChanged();
    emit waveSimulationStatisticsChanged();
    QQuickItem::update();
    if (window())
        window()->update();
    return true;
}

void IcosphereItem::markWaveResultReadOnlyAfterGpuReset(
    std::uint64_t requestRevision,
    const std::shared_ptr<const std::vector<float>> &values)
{
    if (requestRevision != waveResultRequestRevision_
        || !waveResultAvailable_ || waveResultValues_ != values
        || waveResultReadOnly_) {
        return;
    }

    waveResultReadOnly_ = true;
    waveMaximumSnapshotValues_ = values;
    waveMaximumSnapshotRevision_ = requestRevision;
    waveSimulationLifecycle_.resetRealTime();
    waveSimulationInitialized_ = false;
    waveSimulationRunning_ = false;
    waveSimulationUsesSourceBlocks_ = false;
    waveSimulationSources_.clear();
    waveSimulationSourceSeeds_.reset();
    waveSimulationTimeSeconds_ = 0.0;
    waveObservedCurrentMaximumMeters_ = 0.0;
    waveObservedHistoricalMaximumMeters_ = waveResultMaximumMeters_;
    waveVisualizationActive_ = true;
    waveMaximumDisplay_ = true;
    ++waveSimulationControlRevision_;
    invalidateHoverWaveHeight(true);
    emit waveSimulationStateChanged();
    emit waveSimulationTimeChanged();
    emit waveSimulationStatisticsChanged();
    QQuickItem::update();
    if (window())
        window()->update();
}

bool IcosphereItem::initializeWaveSimulation()
{
    if (!mesh_ || selectedCell_ < 0
        || static_cast<std::size_t>(selectedCell_) >= mesh_->cells().size()) {
        emit waveSimulationOperationFinished(
            false,
            tr("Сначала выберите водную ячейку — центр тестового импульса."));
        return false;
    }

    const globe::IcosphereCell &cell = mesh_->cells()[selectedCell_];
    if (mesh_->isLand(cell) || mesh_->depth(cell) <= 0.0f) {
        emit waveSimulationOperationFinished(
            false,
            tr("Источник волны нельзя разместить на суше."));
        return false;
    }

    if (!waveSimulationReady_) {
        if (!waveSimulationUpload_) {
            emit waveSimulationOperationFinished(
                false,
                tr("GPU-сетка волн для текущей карты недоступна."));
            return false;
        }
        waveSimulationResourcesRequested_ = true;
        waveSimulationLifecycle_.request(
            wavesim::WaveSimulationLifecycle::PendingAction::
                InitializePointSource);
        emit waveSimulationStateChanged();
        emit waveSimulationOperationFinished(
            true,
            tr("Подготовка вычислительных буферов GPU… "
               "Тестовый импульс будет создан автоматически."));
        QQuickItem::update();
        if (window())
            window()->update();
        return true;
    }

    invalidateWaveResult();
    clearMareographWaveReadings();
    const globe::Vec3 center = mesh_->cellCenter(cell);
    waveSimulationSourceDirection_ = QVector3D(
        static_cast<float>(center.x),
        static_cast<float>(center.y),
        static_cast<float>(center.z));
    waveSimulationSources_.clear();
    waveSimulationSourceSeeds_.reset();
    waveSimulationUsesSourceBlocks_ = false;
    waveSimulationResourcesRequested_ = true;
    waveSimulationLifecycle_.clearPendingAction();
    waveObservedCurrentMaximumMeters_ = 0.0;
    waveObservedHistoricalMaximumMeters_ = 0.0;
    waveSimulationLifecycle_.resetRealTime();
    waveSimulationInitialized_ = true;
    waveSimulationRunning_ = false;
    waveVisualizationActive_ = true;
    waveSimulationTimeSeconds_ = 0.0;
    ++waveSimulationResetRevision_;
    invalidateHoverWaveHeight(true);
    emit waveSimulationStateChanged();
    emit waveSimulationTimeChanged();
    emit waveSimulationStatisticsChanged();
    emit waveSimulationOperationFinished(
        true,
        tr("Создан тестовый импульс высотой 1 м. Расчёт пока приостановлен."));
    QQuickItem::update();
    if (window())
        window()->update();
    return true;
}

bool IcosphereItem::startWaveSimulationFromBlocks()
{
    if (sourceBlocks_.empty()) {
        emit waveSimulationOperationFinished(
            false,
            tr("Добавьте или откройте хотя бы один блок источника."));
        return false;
    }
    if (sourceBlocks_.size() > wavesim::maximumScheduledSourceBlocks) {
        emit waveSimulationOperationFinished(
            false,
            tr("Для одного GPU-расчёта поддерживается не более %1 блоков.")
                .arg(wavesim::maximumScheduledSourceBlocks));
        return false;
    }
    if (waveSimulationStartPreparing_
        || waveSourcePreparationWatcher_.isRunning()) {
        emit waveSimulationOperationFinished(
            true,
            tr("Область блоков уже подготавливается в фоне."));
        return true;
    }

    QString validationError;
    if (!sourceBlocksCanBeSaved(validationError)) {
        emit waveSimulationOperationFinished(
            false,
            tr("Расчёт не запущен: %1").arg(validationError));
        return false;
    }

    if (!waveSimulationReady_) {
        if (!waveSimulationUpload_) {
            emit waveSimulationOperationFinished(
                false,
                tr("GPU-сетка волн для текущей карты недоступна."));
            return false;
        }
        waveSimulationResourcesRequested_ = true;
        waveSimulationLifecycle_.request(
            wavesim::WaveSimulationLifecycle::PendingAction::StartFromBlocks);
        emit waveSimulationStateChanged();
        emit waveSimulationOperationFinished(
            true,
            tr("Подготовка вычислительных буферов GPU… "
               "Расчёт по блокам запустится автоматически."));
        QQuickItem::update();
        if (window())
            window()->update();
        return true;
    }

    std::vector<wavesim::ScheduledSourceBlock> scheduledSources;
    scheduledSources.reserve(sourceBlocks_.size());
    for (const sources::SourceBlock &block : sourceBlocks_) {
        wavesim::ScheduledSourceBlock scheduled;
        for (std::size_t corner = 0; corner < block.corners.size(); ++corner)
            scheduled.corners[corner] = sourcePointDirection(block.corners[corner]);
        scheduled.intervals.reserve(block.intervals.size());
        for (const sources::MotionInterval &interval : block.intervals) {
            const double signedDisplacement =
                interval.direction == sources::VerticalDirection::Rising
                    ? interval.heightMeters
                    : -interval.heightMeters;
            scheduled.intervals.push_back(
                {interval.startTimeSeconds,
                 interval.endTimeSeconds,
                 signedDisplacement});
        }
        scheduledSources.push_back(std::move(scheduled));
    }

    const std::shared_ptr<const wavesim::Upload> upload =
        waveSimulationUpload_;
    const std::uint64_t meshRevision = waveSimulationMeshRevision_;
    const std::uint64_t blockRevision = sourceBlockDataRevision_;
    waveSimulationStartPreparing_ = true;
    waveSimulationResourcesRequested_ = true;
    waveSimulationLifecycle_.clearPendingAction();
    emit waveSimulationStateChanged();
    emit waveSimulationOperationFinished(
        true,
        tr("Подготовка области %1 блоков выполняется в фоне…")
            .arg(sourceBlockCount()));
    waveSourcePreparationWatcher_.setFuture(QtConcurrent::run(
        [upload,
         sources = std::move(scheduledSources),
         meshRevision,
         blockRevision]() mutable {
            WaveSourcePreparationResult result;
            result.meshRevision = meshRevision;
            result.sourceBlockDataRevision = blockRevision;
            result.sources = std::move(sources);
            try {
                if (!upload) {
                    result.error = "wave simulation upload is unavailable";
                } else {
                    result.sourceSeeds = wavesim::buildScheduledSourceSeeds(
                        *upload, result.sources);
                    if (!result.sourceSeeds) {
                        result.error =
                            "source-cell preparation returned no data";
                    }
                }
            } catch (const std::bad_alloc &) {
                result.error =
                    "not enough memory to prepare source-cell masks";
            } catch (const std::exception &exception) {
                result.error = exception.what();
            } catch (...) {
                result.error = "unknown source-cell preparation failure";
            }
            return result;
        }));
    QQuickItem::update();
    if (window())
        window()->update();
    return true;
}

void IcosphereItem::finishWaveSourcePreparation()
{
    WaveSourcePreparationResult result;
    try {
        result = waveSourcePreparationWatcher_.result();
    } catch (const std::exception &exception) {
        result.meshRevision = waveSimulationMeshRevision_;
        result.sourceBlockDataRevision = sourceBlockDataRevision_;
        result.error = exception.what();
    } catch (...) {
        result.meshRevision = waveSimulationMeshRevision_;
        result.sourceBlockDataRevision = sourceBlockDataRevision_;
        result.error = "unknown source-cell preparation failure";
    }

    waveSimulationStartPreparing_ = false;
    emit waveSimulationStateChanged();
    if (result.meshRevision != waveSimulationMeshRevision_
        || result.sourceBlockDataRevision != sourceBlockDataRevision_) {
        return;
    }
    if (!result.error.empty() || !result.sourceSeeds
        || result.sourceSeeds->size() != result.sources.size()) {
        emit waveSimulationOperationFinished(
            false,
            tr("Не удалось подготовить область блоков: %1")
                .arg(localization::backendError(
                    result.error.empty()
                        ? std::string("получены несовместимые данные")
                        : result.error)));
        return;
    }
    if (!waveSimulationReady_ || !waveSimulationUpload_) {
        emit waveSimulationOperationFinished(
            false,
            tr("GPU-сетка стала недоступна во время подготовки блоков."));
        return;
    }

    invalidateWaveResult();
    clearMareographWaveReadings();
    waveSimulationSources_ = std::move(result.sources);
    waveSimulationSourceSeeds_ = std::move(result.sourceSeeds);
    waveSimulationUsesSourceBlocks_ = true;
    waveSimulationResourcesRequested_ = true;
    waveSimulationLifecycle_.clearPendingAction();
    waveObservedCurrentMaximumMeters_ = 0.0;
    waveObservedHistoricalMaximumMeters_ = 0.0;
    waveSimulationLifecycle_.resetRealTime();
    waveSimulationLifecycle_.setRealTimeRunning(true);
    waveSimulationInitialized_ = true;
    waveSimulationRunning_ = true;
    waveVisualizationActive_ = true;
    waveSimulationTimeSeconds_ = 0.0;
    ++waveSimulationResetRevision_;
    invalidateHoverWaveHeight(true);
    emit waveSimulationStateChanged();
    emit waveSimulationTimeChanged();
    emit waveSimulationStatisticsChanged();
    emit waveSimulationOperationFinished(
        true,
        tr("GPU-расчёт запущен по блокам: %1.")
            .arg(static_cast<qulonglong>(
                waveSimulationSources_.size())));
    QQuickItem::update();
    if (window())
        window()->update();
}

double IcosphereItem::waveSimulationRealTimeSeconds() const noexcept
{
    return waveSimulationLifecycle_.realTimeSeconds();
}

void IcosphereItem::setWaveSimulationRunning(bool running)
{
    if (running && waveSimulationInitialized_ && !waveSimulationReady_) {
        if (!waveSimulationUpload_) {
            emit waveSimulationOperationFinished(
                false,
                tr("GPU-сетка волн для текущей карты недоступна."));
            return;
        }
        waveSimulationResourcesRequested_ = true;
        waveSimulationLifecycle_.request(
            wavesim::WaveSimulationLifecycle::PendingAction::Resume);
        emit waveSimulationStateChanged();
        emit waveSimulationOperationFinished(
            true,
            tr("Вычислительные буферы GPU восстанавливаются… "
               "Расчёт продолжится автоматически."));
        QQuickItem::update();
        if (window())
            window()->update();
        return;
    }
    running = running && waveSimulationReady_ && waveSimulationInitialized_;
    if (running) {
        waveSimulationResourcesRequested_ = true;
        waveSimulationLifecycle_.clearPendingAction();
    } else {
        waveSimulationLifecycle_.cancel(
            wavesim::WaveSimulationLifecycle::PendingAction::Resume);
    }
    if (running && waveSimulationEndTimeEnabled_
        && waveSimulationTimeSeconds_
               >= static_cast<double>(waveSimulationEndTimeSeconds_)
                      - 1.0e-6) {
        emit waveSimulationOperationFinished(
            false,
            tr("Предел модельного времени уже достигнут. "
               "Увеличьте таймер, отключите его или верните расчёт к началу."));
        return;
    }
    if (running && (waveResultAvailable_ || waveResultPreparing_
                    || !waveResultError_.isEmpty()
                    || static_cast<bool>(waveResultValues_))) {
        invalidateWaveResult();
    }
    const bool visualizationChanged = running && !waveVisualizationActive_;
    if (waveSimulationRunning_ == running && !visualizationChanged)
        return;
    waveSimulationLifecycle_.setRealTimeRunning(running);
    waveSimulationRunning_ = running;
    if (visualizationChanged) {
        waveVisualizationActive_ = true;
        invalidateHoverWaveHeight(true);
    }
    ++waveSimulationControlRevision_;
    emit waveSimulationStateChanged();
    emit waveSimulationTimeChanged();
    QQuickItem::update();
    if (window())
        window()->update();
}

bool IcosphereItem::setWaveSimulationEndTime(bool enabled, int seconds)
{
    if (seconds <= 0) {
        if (!enabled)
            seconds = waveSimulationEndTimeSeconds_;
    }
    if (seconds <= 0) {
        emit waveSimulationOperationFinished(
            false,
            tr("Время окончания расчёта должно быть целым числом больше нуля."));
        return false;
    }
    const bool settingsChanged =
        waveSimulationEndTimeEnabled_ != enabled
        || waveSimulationEndTimeSeconds_ != seconds;
    if (!settingsChanged)
        return true;
    if (waveSimulationRunning_) {
        emit waveSimulationOperationFinished(
            false,
            tr("Параметры таймера нельзя менять во время расчёта. "
               "Сначала приостановите его."));
        return false;
    }
    waveSimulationEndTimeEnabled_ = enabled;
    waveSimulationEndTimeSeconds_ = seconds;
    ++waveSimulationControlRevision_;
    emit waveSimulationEndTimeChanged();

    QQuickItem::update();
    if (window())
        window()->update();
    return true;
}

bool IcosphereItem::setWaveSnapshotCapture(bool enabled, int seconds)
{
    if (seconds <= 0) {
        if (!enabled)
            seconds = waveSnapshotIntervalSeconds_;
    }
    if (seconds <= 0) {
        emit waveSimulationOperationFinished(
            false,
            tr("Интервал снимков должен быть целым числом секунд больше нуля."));
        return false;
    }
    if (waveSimulationRunning_ || waveSimulationTimeSeconds_ > 1.0e-9) {
        emit waveSimulationOperationFinished(
            false,
            tr("Интервал снимков можно изменить только до начала расчёта."));
        return false;
    }
    if (waveSnapshotCaptureEnabled_ == enabled
        && waveSnapshotIntervalSeconds_ == seconds) {
        return true;
    }

    waveSnapshotCaptureEnabled_ = enabled;
    waveSnapshotIntervalSeconds_ = seconds;
    QSettings settings(QStringLiteral("DeepSeaWaves"),
                       QStringLiteral("DeepSeaWaves"));
    settings.setValue(QStringLiteral("waveSnapshotCaptureEnabled"), enabled);
    settings.setValue(QStringLiteral("waveSnapshotIntervalSeconds"), seconds);
    emit waveSnapshotCaptureSettingsChanged();
    QQuickItem::update();
    if (window())
        window()->update();
    return true;
}

QString IcosphereItem::waveCalculationModelName() const
{
    const auto strategy = wavesim::waveCalculationStrategy(
        waveCalculationStrategyId_);
    return strategy ? strategy->displayName() : tr("Неизвестная модель");
}

QVariantList IcosphereItem::waveCalculationModels() const
{
    QVariantList models;
    const auto &strategies = wavesim::availableWaveCalculationStrategies();
    models.reserve(static_cast<qsizetype>(strategies.size()));
    for (const auto &strategy : strategies) {
        QVariantMap model;
        model.insert(QStringLiteral("id"), static_cast<int>(strategy->id()));
        model.insert(QStringLiteral("stableId"), strategy->stableId());
        model.insert(QStringLiteral("name"), strategy->displayName());
        model.insert(QStringLiteral("supportsCoriolis"),
                     strategy->supportsCoriolis());
        models.push_back(model);
    }
    return models;
}

void IcosphereItem::retranslateUi()
{
    if (activeTerrainPath_.empty()) {
        terrainName_ = tr("Процедурная карта");
        emit terrainChanged();
    }
    emit waveSimulationParametersChanged();
    emit loadingChanged();
}

bool IcosphereItem::waveCalculationModelSupportsCoriolis() const
{
    const auto strategy = wavesim::waveCalculationStrategy(
        waveCalculationStrategyId_);
    return strategy && strategy->supportsCoriolis();
}

bool IcosphereItem::setWaveCoriolisEnabled(bool enabled)
{
    if (waveCoriolisEnabled_ == enabled)
        return true;
    if (enabled && !waveCalculationModelSupportsCoriolis()) {
        emit waveSimulationOperationFinished(
            false,
            tr("Выбранная модель расчёта не поддерживает силу Кориолиса."));
        return false;
    }
    if (waveSimulationRunning_ || waveSimulationTimeSeconds_ > 1.0e-6
        || waveResultAvailable_ || waveResultPreparing_
        || waveResultSaving_ || waveResultLoading_) {
        emit waveSimulationOperationFinished(
            false,
            tr("Параметры расчёта можно менять только при t = 0. "
               "Сначала нажмите «К началу»."));
        return false;
    }

    waveCoriolisEnabled_ = enabled;
    QSettings settings(QStringLiteral("DeepSeaWaves"),
                       QStringLiteral("DeepSeaWaves"));
    settings.setValue(QStringLiteral("waveCoriolisEnabled"), enabled);
    ++waveSimulationParametersRevision_;
    emit waveSimulationParametersChanged();
    emit waveSimulationOperationFinished(
        true,
        enabled ? tr("Сила Кориолиса включена для следующего расчёта.")
                : tr("Сила Кориолиса выключена для следующего расчёта."));
    QQuickItem::update();
    if (window())
        window()->update();
    return true;
}

bool IcosphereItem::setWaveCalculationModel(int model)
{
    const auto strategyId =
        static_cast<wavesim::WaveCalculationStrategyId>(model);
    const auto strategy = wavesim::waveCalculationStrategy(strategyId);
    if (!strategy) {
        emit waveSimulationOperationFinished(
            false, tr("Неизвестная модель расчёта волн."));
        return false;
    }
    if (waveCalculationStrategyId_ == strategyId)
        return true;
    if (loading_ || refining_ || meshWatcher_.isRunning()
        || waveCalculationModelChanging_
        || waveSimulationRunning_ || waveSimulationTimeSeconds_ > 1.0e-6
        || waveResultAvailable_ || waveResultPreparing_
        || waveResultSaving_ || waveResultLoading_) {
        emit waveSimulationOperationFinished(
            false,
            tr("Модель можно менять только после загрузки карты и при t = 0. "
               "Сначала нажмите «К началу»."));
        return false;
    }

    waveCalculationStrategyId_ = strategyId;
    if (waveCoriolisEnabled_ && !strategy->supportsCoriolis())
        waveCoriolisEnabled_ = false;
    QSettings settings(QStringLiteral("DeepSeaWaves"),
                       QStringLiteral("DeepSeaWaves"));
    settings.setValue(QStringLiteral("waveCalculationModel"), model);
    settings.setValue(QStringLiteral("waveCoriolisEnabled"),
                      waveCoriolisEnabled_);
    clearWaveSimulationState();
    ++waveSimulationParametersRevision_;
    waveCalculationModelChanging_ = true;
    emit waveSimulationParametersChanged();
    emit waveSimulationOperationFinished(
        true,
        tr("Выбрана модель «%1». Подготавливается только волновой решатель; "
           "карта остаётся на месте.")
            .arg(strategy->displayName()));

    const std::shared_ptr<const globe::Icosphere> currentMesh = mesh_;
    const std::uint64_t currentMeshRevision = meshRevision_;
    waveCalculationModelWatcher_.setFuture(QtConcurrent::run(
        [currentMesh,
         currentMeshRevision,
         strategy]() {
            return wavesim::prepareWaveSimulation(
                currentMesh, strategy, currentMeshRevision);
        }));
    QQuickItem::update();
    if (window())
        window()->update();
    return true;
}

void IcosphereItem::resetWaveSimulation()
{
    if (!waveSimulationInitialized_ && !waveResultReadOnly_)
        return;
    invalidateWaveResult();
    clearMareographWaveReadings();
    waveSimulationLifecycle_.resetRealTime();
    waveSimulationResourcesRequested_ = false;
    waveSimulationLifecycle_.clearPendingAction();
    if (waveSimulationEndTimeEnabled_) {
        waveSimulationEndTimeEnabled_ = false;
        ++waveSimulationControlRevision_;
        emit waveSimulationEndTimeChanged();
    }
    waveSimulationRunning_ = false;
    ++waveInteractionRevision_;
    setWaveInteractionPaused(false);
    waveVisualizationActive_ = false;
    waveSimulationTimeSeconds_ = 0.0;
    waveObservedCurrentMaximumMeters_ = 0.0;
    waveObservedHistoricalMaximumMeters_ = 0.0;
    ++waveSimulationResetRevision_;
    invalidateHoverWaveHeight(true);
    emit waveSimulationStateChanged();
    emit waveSimulationTimeChanged();
    emit waveSimulationStatisticsChanged();
    emit waveSimulationOperationFinished(
        true,
        tr("Расчёт возвращён к началу. Показана батиметрия."));
    QQuickItem::update();
    if (window())
        window()->update();
}

void IcosphereItem::setWaveMaximumDisplay(bool maximum)
{
    if (waveResultReadOnly_ && !maximum)
        return;
    if (waveMaximumDisplay_ == maximum)
        return;
    waveMaximumDisplay_ = maximum;
    invalidateHoverWaveHeight(true);
    emit waveSimulationStateChanged();
    QQuickItem::update();
    if (window())
        window()->update();
}

void IcosphereItem::updateWaveSimulationFromRenderer(
    bool ready,
    bool running,
    std::uint64_t controlRevision,
    double timeSeconds,
    const QString &errorMessage,
    double currentMaximumMeters,
    double historicalMaximumMeters)
{
    const bool wasRunning = waveSimulationRunning_;
    const bool effectiveRunning = ready && running;
    const bool controlIsCurrent =
        waveSimulationControlRevision_ == controlRevision;
    bool stateChanged = waveSimulationReady_ != ready
                        || (controlIsCurrent
                            && waveSimulationRunning_ != effectiveRunning);
    waveSimulationReady_ = ready;
    if (controlIsCurrent
        && waveSimulationRunning_ != effectiveRunning) {
        waveSimulationLifecycle_.setRealTimeRunning(effectiveRunning);
        waveSimulationRunning_ = effectiveRunning;
        ++waveSimulationControlRevision_;
        emit waveSimulationTimeChanged();
    }
    if (!waveResultReadOnly_
        && std::abs(waveSimulationTimeSeconds_ - timeSeconds) >= 0.001) {
        waveSimulationTimeSeconds_ = timeSeconds;
        emit waveSimulationTimeChanged();
    }
    bool statisticsChanged = false;
    const auto updateMaximum = [&statisticsChanged](double candidate,
                                                     double &stored) {
        if (!std::isfinite(candidate) || candidate < 0.0)
            return;
        const double tolerance = std::max(1.0e-9, std::abs(stored) * 0.001);
        if (std::abs(stored - candidate) <= tolerance)
            return;
        stored = candidate;
        statisticsChanged = true;
    };
    if (!waveResultReadOnly_) {
        updateMaximum(currentMaximumMeters, waveObservedCurrentMaximumMeters_);
        updateMaximum(historicalMaximumMeters,
                      waveObservedHistoricalMaximumMeters_);
    }
    if (statisticsChanged)
        emit waveSimulationStatisticsChanged();
    bool reportNewError = false;
    if (waveSimulationUpload_ && errorMessage != waveSimulationError_) {
        waveSimulationError_ = errorMessage;
        stateChanged = true;
        reportNewError = !errorMessage.isEmpty();
    }

    if (stateChanged)
        emit waveSimulationStateChanged();
    if (reportNewError) {
        emit waveSimulationOperationFinished(
            false,
            tr("GPU-расчёт волн недоступен: %1").arg(errorMessage));
        if (displayedSubdivision_
                == globe::Icosphere::maximumSubdivisionLevel
            && activeBuildSubdivision_
                   == globe::Icosphere::maximumSubdivisionLevel) {
            fallbackFromLevelEleven(
                tr("GPU-решатель: %1").arg(errorMessage));
            return;
        }
    }
    if (ready) {
        using PendingAction =
            wavesim::WaveSimulationLifecycle::PendingAction;
        switch (waveSimulationLifecycle_.takePendingAction()) {
        case PendingAction::StartFromBlocks:
            startWaveSimulationFromBlocks();
            return;
        case PendingAction::InitializePointSource:
            initializeWaveSimulation();
            return;
        case PendingAction::Resume:
            setWaveSimulationRunning(true);
            return;
        case PendingAction::None:
            break;
        }
    }
    if (controlIsCurrent && ready && wasRunning && !effectiveRunning
        && waveSimulationEndTimeEnabled_
        && timeSeconds
               >= static_cast<double>(waveSimulationEndTimeSeconds_)
                      - 1.0e-6) {
        const int completedEndTimeSeconds =
            waveSimulationEndTimeSeconds_;
        const double overshoot =
            timeSeconds - static_cast<double>(completedEndTimeSeconds);
        waveSimulationEndTimeEnabled_ = false;
        ++waveSimulationControlRevision_;
        emit waveSimulationEndTimeChanged();
        if (overshoot <= 1.0e-5) {
            emit waveSimulationOperationFinished(
                true,
                tr("Расчёт завершён по таймеру на t = %1 с. "
                   "Таймер отключён для следующего запуска.")
                    .arg(completedEndTimeSeconds));
            beginWaveResultPreparation();
        } else {
            emit waveSimulationOperationFinished(
                true,
                tr("Предел t = %1 с был задан после его прохождения; "
                   "расчёт приостановлен на t = %2 с. "
                   "Таймер отключён для следующего запуска.")
                    .arg(completedEndTimeSeconds)
                    .arg(timeSeconds, 0, 'f', 3));
        }
    }

    if (waveSimulationAutoStart_ && ready
        && !waveSimulationInitialized_ && mesh_) {
        waveSimulationAutoStart_ = false;
        const auto wetCell = std::find_if(
            mesh_->cells().begin(),
            mesh_->cells().end(),
            [this](const globe::IcosphereCell &cell) {
                return !mesh_->isLand(cell) && mesh_->depth(cell) > 0.0f;
            });
        if (wetCell != mesh_->cells().end()) {
            applySelection(static_cast<int>(
                std::distance(mesh_->cells().begin(), wetCell)));
            if (initializeWaveSimulation())
                setWaveSimulationRunning(true);
        }
    }
}

void IcosphereItem::updateHoverWaveHeightFromRenderer(
    std::uint64_t requestRevision,
    int cell,
    wavesim::WaveSimulationGpu::DisplayField field,
    double heightMeters)
{
    const bool maximumField =
        field
        == wavesim::WaveSimulationGpu::DisplayField::MaximumAbsoluteSurface;
    if (!waveVisualizationActive_
        || requestRevision != hoverWaveHeightRequestRevision_
        || cell != hoverWaveCell_
        || maximumField != waveMaximumDisplay_
        || !std::isfinite(heightMeters)
        || std::abs(heightMeters) > 1.0e20) {
        return;
    }

    const double tolerance = std::max(
        1.0e-9, std::abs(hoverWaveHeightMeters_) * 1.0e-6);
    if (hoverWaveHeightValid_
        && std::abs(hoverWaveHeightMeters_ - heightMeters) <= tolerance) {
        return;
    }
    hoverWaveHeightMeters_ = heightMeters;
    hoverWaveHeightValid_ = true;
    emit hoverWaveHeightChanged();
}

void IcosphereItem::updateWaveResultFromRenderer(
    wavesim::WaveSimulationGpu::MaximumFieldReadback result)
{
    if (!waveResultPreparing_
        || result.requestRevision != waveResultRequestRevision_) {
        return;
    }

    waveResultReadbackRequested_ = false;
    const bool validUpload = waveSimulationUpload_
                             && result.uploadRevision
                                    == waveSimulationMeshRevision_
                              && result.cellCount
                                     == waveSimulationUpload_->globalCellCount;
    const bool validMetadata = validUpload
        && std::isfinite(result.simulationTimeSeconds)
        && result.simulationTimeSeconds >= 0.0;
    if (result.error.isEmpty() && validMetadata && !result.values) {
        const std::size_t requiredBytes =
            static_cast<std::size_t>(result.cellCount) * sizeof(float);
        if (result.valueBytes.size()
            >= static_cast<qsizetype>(requiredBytes)) {
            waveResultProcessingWatcher_.setFuture(QtConcurrent::run(
                [result = std::move(result), requiredBytes]() mutable {
                    try {
                        auto values = std::make_shared<std::vector<float>>(
                            static_cast<std::size_t>(result.cellCount));
                        std::memcpy(values->data(),
                                    result.valueBytes.constData(),
                                    requiredBytes);
                        float maximum = 0.0f;
                        for (const float value : *values) {
                            if (!std::isfinite(value) || value < 0.0f
                                || value
                                       > waveabs::maximumStoredHeightMeters) {
                                result.error = QStringLiteral(
                                    "The GPU maximum field contains an invalid value");
                                values.reset();
                                break;
                            }
                            maximum = std::max(maximum, value);
                        }
                        result.maximumHeightMeters = maximum;
                        result.values = std::move(values);
                        result.valueBytes.clear();
                    } catch (const std::bad_alloc &) {
                        result.error = QStringLiteral(
                            "There is not enough memory to prepare the maximum field");
                        result.valueBytes.clear();
                    } catch (...) {
                        result.error = QStringLiteral(
                            "The maximum field could not be prepared");
                        result.valueBytes.clear();
                    }
                    return result;
                }));
            return;
        }
        result.error = tr("GPU вернул неполную карту максимумов.");
    }

    waveResultPreparing_ = false;
    const bool validValues = result.values
                             && result.values->size() == result.cellCount;
    if (!result.error.isEmpty() || !validMetadata || !validValues
        || !std::isfinite(result.maximumHeightMeters)
        || result.maximumHeightMeters < 0.0f) {
        waveResultAvailable_ = false;
        waveResultValues_.reset();
        waveResultTimeSeconds_ = 0.0;
        waveResultMaximumMeters_ = 0.0;
        waveResultError_ = !result.error.isEmpty()
                               ? result.error
                               : tr("GPU вернул несовместимую карту максимумов.");
        emit waveResultStateChanged();
        emit waveSimulationOperationFinished(
            false,
            tr("Не удалось подготовить результат расчёта: %1")
                .arg(waveResultError_));
        return;
    }

    waveResultValues_ = std::move(result.values);
    waveResultMeshIdentity_ =
        meshIdentityForUpload(*waveSimulationUpload_);
    waveResultTimeSeconds_ = result.simulationTimeSeconds;
    waveResultMaximumMeters_ = result.maximumHeightMeters;
    waveResultSnapshotIntervalSeconds_ = waveSnapshotCaptureEnabled_
        ? waveSnapshotIntervalSeconds_
        : 0;
    waveResultMareographs_.clear();
    waveResultMareographs_.reserve(mareographs_.size());
    for (std::size_t index = 0; index < mareographs_.size(); ++index) {
        waveabs::MaximumHeightData::MareographSeries series;
        series.name = mareographs_[index].name;
        series.latitudeDegrees = mareographs_[index].latitudeDegrees;
        series.longitudeDegrees = mareographs_[index].longitudeDegrees;
        if (index < mareographWaveSeries_.size()) {
            series.timeSeconds = mareographWaveSeries_[index].timeSeconds;
            series.heightMeters = mareographWaveSeries_[index].heightMeters;
        }
        waveResultMareographs_.push_back(std::move(series));
    }
    waveResultSelectedSnapshot_ = -1;
    waveSnapshotDisplay_ = false;
    waveResultError_.clear();
    waveResultAvailable_ = true;
    waveResultReadOnly_ = false;
    activeWaveResultPath_.clear();
    emit waveResultStateChanged();
}

void IcosphereItem::finishWaveResultProcessing()
{
    wavesim::WaveSimulationGpu::MaximumFieldReadback result;
    try {
        result = waveResultProcessingWatcher_.result();
    } catch (const std::exception &exception) {
        result.requestRevision = waveResultRequestRevision_;
        result.uploadRevision = waveSimulationMeshRevision_;
        result.cellCount = waveSimulationUpload_
            ? waveSimulationUpload_->globalCellCount
            : 0U;
        result.simulationTimeSeconds = waveSimulationTimeSeconds_;
        result.error = QString::fromUtf8(exception.what());
    } catch (...) {
        result.requestRevision = waveResultRequestRevision_;
        result.uploadRevision = waveSimulationMeshRevision_;
        result.cellCount = waveSimulationUpload_
            ? waveSimulationUpload_->globalCellCount
            : 0U;
        result.simulationTimeSeconds = waveSimulationTimeSeconds_;
        result.error = tr("Не удалось обработать карту максимумов.");
    }
    updateWaveResultFromRenderer(std::move(result));
}

void IcosphereItem::clearWaveSimulationState()
{
    invalidateWaveResult();
    clearMareographWaveReadings();
    const bool hadState = waveSimulationReady_
                          || waveSimulationInitialized_
                          || waveSimulationRunning_
                          || waveVisualizationActive_
                          || !waveSimulationError_.isEmpty();
    waveSimulationUpload_.reset();
    ++waveSimulationMeshRevision_;
    waveSimulationReady_ = false;
    waveSimulationResourcesRequested_ = false;
    waveSimulationLifecycle_.clearPendingAction();
    waveSimulationLifecycle_.resetRealTime();
    if (waveSimulationEndTimeEnabled_) {
        waveSimulationEndTimeEnabled_ = false;
        ++waveSimulationControlRevision_;
        emit waveSimulationEndTimeChanged();
    }
    waveSimulationInitialized_ = false;
    waveSimulationRunning_ = false;
    ++waveInteractionRevision_;
    setWaveInteractionPaused(false);
    waveVisualizationActive_ = false;
    waveSimulationTimeSeconds_ = 0.0;
    waveSimulationError_.clear();
    waveSimulationSources_.clear();
    waveSimulationSourceSeeds_.reset();
    waveSimulationUsesSourceBlocks_ = false;
    waveObservedCurrentMaximumMeters_ = 0.0;
    waveObservedHistoricalMaximumMeters_ = 0.0;
    invalidateHoverWaveHeight(true);
    if (hadState)
        emit waveSimulationStateChanged();
    emit waveSimulationTimeChanged();
    emit waveSimulationStatisticsChanged();
}

std::array<float, 3> IcosphereItem::heightColor(float heightMeters)
{
    return interpolatedColor(heightMeters, heightColors);
}

std::array<float, 3> IcosphereItem::cellColor(std::int16_t signedHeightMeters)
{
    return heightColor(static_cast<float>(signedHeightMeters));
}

std::array<std::uint8_t, 4> IcosphereItem::packedColor(
    const std::array<float, 3> &color)
{
    auto component = [](float value) {
        return static_cast<std::uint8_t>(std::lround(std::clamp(value, 0.0f, 1.0f)
                                                    * 255.0f));
    };
    return {component(color[0]), component(color[1]), component(color[2]), 255U};
}

std::optional<QVector3D> IcosphereItem::surfacePointAt(qreal x,
                                                       qreal y,
                                                       bool clampToEdge) const
{
    if (width() <= 0.0 || height() <= 0.0)
        return std::nullopt;

    const float aspect = static_cast<float>(width() / height());
    QMatrix4x4 viewProjection;
    viewProjection.perspective(42.0f, aspect, nearPlane, 100.0f);
    viewProjection.translate(0.0f, 0.0f, -cameraDistanceForZoom(zoom_));
    viewProjection.scale(-1.0f, 1.0f, 1.0f);

    bool invertible = false;
    const QMatrix4x4 inverse = viewProjection.inverted(&invertible);
    if (!invertible)
        return std::nullopt;

    const auto intersectSphere = [this, &inverse](qreal screenX,
                                                   qreal screenY)
        -> std::optional<QVector3D> {
        const float ndcX = static_cast<float>(2.0 * screenX / width() - 1.0);
        const float ndcY = static_cast<float>(1.0 - 2.0 * screenY / height());
        const auto unproject = [&inverse, ndcX, ndcY](float z) {
            QVector4D point = inverse * QVector4D(ndcX, ndcY, z, 1.0f);
            if (!qFuzzyIsNull(point.w()))
                point /= point.w();
            return point.toVector3D();
        };

        const QVector3D nearPoint = unproject(-1.0f);
        const QVector3D farPoint = unproject(1.0f);
        const QVector3D direction = (farPoint - nearPoint).normalized();
        const float alongRay = QVector3D::dotProduct(nearPoint, direction);
        const float discriminant = alongRay * alongRay
                                   - (QVector3D::dotProduct(nearPoint, nearPoint) - 1.0f);
        if (discriminant < 0.0f)
            return std::nullopt;

        float distance = -alongRay - std::sqrt(discriminant);
        if (distance < 0.0f)
            distance = -alongRay + std::sqrt(discriminant);
        if (distance < 0.0f)
            return std::nullopt;
        return (nearPoint + direction * distance).normalized();
    };

    if (const std::optional<QVector3D> point = intersectSphere(x, y))
        return point;
    if (!clampToEdge)
        return std::nullopt;

    const qreal centerX = width() * 0.5;
    const qreal centerY = height() * 0.5;
    std::optional<QVector3D> closestPoint = intersectSphere(centerX, centerY);
    qreal inside = 0.0;
    qreal outside = 1.0;
    for (int iteration = 0; iteration < 24; ++iteration) {
        const qreal amount = (inside + outside) * 0.5;
        const qreal candidateX = centerX + (x - centerX) * amount;
        const qreal candidateY = centerY + (y - centerY) * amount;
        if (const std::optional<QVector3D> candidate = intersectSphere(candidateX,
                                                                       candidateY)) {
            inside = amount;
            closestPoint = candidate;
        } else {
            outside = amount;
        }
    }
    return closestPoint;
}

std::optional<QVector3D> IcosphereItem::modelPointAt(qreal x, qreal y) const
{
    if (width() <= 0.0 || height() <= 0.0)
        return std::nullopt;

    const float aspect = static_cast<float>(width() / height());
    QMatrix4x4 mvp;
    mvp.perspective(42.0f, aspect, nearPlane, 100.0f);
    mvp.translate(0.0f, 0.0f, -cameraDistanceForZoom(zoom_));
    mvp.scale(-1.0f, 1.0f, 1.0f);
    mvp.rotate(orientation_);

    bool invertible = false;
    const QMatrix4x4 inverse = mvp.inverted(&invertible);
    if (!invertible)
        return std::nullopt;

    const float ndcX = static_cast<float>(2.0 * x / width() - 1.0);
    const float ndcY = static_cast<float>(1.0 - 2.0 * y / height());
    const auto unproject = [&inverse, ndcX, ndcY](float z) {
        QVector4D point = inverse * QVector4D(ndcX, ndcY, z, 1.0f);
        if (!qFuzzyIsNull(point.w()))
            point /= point.w();
        return point.toVector3D();
    };

    const QVector3D nearPoint = unproject(-1.0f);
    const QVector3D farPoint = unproject(1.0f);
    const QVector3D direction = (farPoint - nearPoint).normalized();
    const float alongRay = QVector3D::dotProduct(nearPoint, direction);
    const float discriminant = alongRay * alongRay
                               - (QVector3D::dotProduct(nearPoint, nearPoint) - 1.0f);
    if (discriminant < 0.0f)
        return std::nullopt;

    float distance = -alongRay - std::sqrt(discriminant);
    if (distance < 0.0f)
        distance = -alongRay + std::sqrt(discriminant);
    if (distance < 0.0f)
        return std::nullopt;
    return (nearPoint + direction * distance).normalized();
}

int IcosphereItem::findCellAt(qreal x, qreal y) const
{
    if (!mesh_)
        return -1;
    const std::optional<QVector3D> hit = modelPointAt(x, y);
    if (!hit)
        return -1;
    const globe::IcosphereCell *cell = mesh_->cellAtDirection(
        {static_cast<double>(hit->x()),
         static_cast<double>(hit->y()),
         static_cast<double>(hit->z())});
    return cell ? static_cast<int>(mesh_->cellIndex(*cell)) : -1;
}

IcosphereItem::MeshBuildResult IcosphereItem::buildMeshData(
    int subdivision,
    const std::filesystem::path &terrainPath,
    wavesim::WaveCalculationStrategyId calculationStrategyId,
    std::shared_ptr<globe::Icosphere> reusableMesh,
    const RenderChunkCallback &renderChunk,
    const globe::Icosphere::ProgressCallback &progress)
{
    using Clock = std::chrono::steady_clock;
    const auto elapsedMilliseconds = [](Clock::time_point started) {
        return std::chrono::duration<double, std::milli>(Clock::now() - started).count();
    };

    static_assert(sizeof(RenderVertex) == 16,
                  "RenderVertex must stay compact for high subdivision levels");
    const Clock::time_point totalStarted = Clock::now();
    MeshBuildResult result;
    result.builtSubdivision = subdivision;
    result.requestedTerrainPath = terrainPath;

#if defined(QT_NO_DEBUG)
    constexpr bool validateEveryNeighbour = false;
#else
    constexpr bool validateEveryNeighbour = true;
#endif

    const Clock::time_point topologyStarted = Clock::now();
    if (reusableMesh
        && reusableMesh->subdivisionLevel() == subdivision) {
        result.mesh = std::move(reusableMesh);
        result.topologyReused = true;
        if (progress)
            progress(0.50f);
    } else {
        result.mesh = std::make_shared<globe::Icosphere>(
            subdivision,
            [&progress](float value) {
                if (progress)
                    progress(0.50f * value);
            },
            false,
            validateEveryNeighbour);
    }
    result.topologyMilliseconds = elapsedMilliseconds(topologyStarted);

    const Clock::time_point terrainStarted = Clock::now();
    if (!terrainPath.empty()) {
        terrain::TerrainData terrainData;
        if (terrain::loadForSubdivision(
                terrainPath,
                subdivision,
                static_cast<std::uint64_t>(result.mesh->cells().size()),
                terrainData,
                result.terrainError,
                [&progress](float value) {
                    if (progress)
                        progress(0.50f + 0.08f * value);
                })
            && result.mesh->applySignedHeights(std::move(terrainData.signedHeightsMeters))) {
            result.terrainLoaded = true;
            result.terrainDescription = terrainData.sourceDescription;
        } else if (result.terrainError.empty()) {
            result.terrainError = "Terrain values do not match the icosphere";
        }
    }
    if (!result.terrainLoaded) {
        const float progressStart = terrainPath.empty() ? 0.50f : 0.58f;
        result.mesh->generateProceduralHeights([&progress, progressStart](float value) {
            if (progress)
                progress(progressStart + (0.70f - progressStart) * value);
        });
    }
    result.terrainMilliseconds = elapsedMilliseconds(terrainStarted);
    if (progress)
        progress(0.70f);

    const Clock::time_point renderStarted = Clock::now();
    constexpr std::size_t targetChunkCellCount = 1U << 19U;
    const std::size_t totalCellCount = result.mesh->cells().size();
    const std::size_t cellsPerBaseFace =
        std::size_t{1} << (subdivision * 2);
    const std::size_t chunksPerBaseFace =
        (cellsPerBaseFace + targetChunkCellCount - 1U)
        / targetChunkCellCount;
    std::uint64_t chunkOrdinal = 0;
    std::size_t processedCells = 0;

    const auto averagedVertexHeight =
        [&mesh = *result.mesh](globe::IcosphereCell::Index seedCell,
                              globe::IcosphereCell::Index vertex) {
            std::array<globe::IcosphereCell::Index, 16> pending{};
            std::array<globe::IcosphereCell::Index, 8> visited{};
            std::size_t pendingCount = 1;
            std::size_t visitedCount = 0;
            pending[0] = seedCell;
            int heightSum = 0;
            int sampleCount = 0;

            while (pendingCount > 0) {
                const auto cellIndex = pending[--pendingCount];
                if (std::find(visited.begin(),
                              visited.begin() + static_cast<std::ptrdiff_t>(visitedCount),
                              cellIndex)
                    != visited.begin() + static_cast<std::ptrdiff_t>(visitedCount)) {
                    continue;
                }
                if (visitedCount >= visited.size())
                    break;
                visited[visitedCount++] = cellIndex;
                const globe::IcosphereCell &cell = mesh.cells()[cellIndex];
                if (std::find(cell.vertices.begin(), cell.vertices.end(), vertex)
                    == cell.vertices.end()) {
                    continue;
                }
                heightSum += mesh.signedHeight(cell);
                ++sampleCount;
                for (const auto neighbour : cell.neighbours) {
                    const bool wasVisited =
                        std::find(visited.begin(),
                                  visited.begin()
                                      + static_cast<std::ptrdiff_t>(visitedCount),
                                  neighbour)
                        != visited.begin()
                               + static_cast<std::ptrdiff_t>(visitedCount);
                    const bool isPending =
                        std::find(pending.begin(),
                                  pending.begin()
                                      + static_cast<std::ptrdiff_t>(pendingCount),
                                  neighbour)
                        != pending.begin()
                               + static_cast<std::ptrdiff_t>(pendingCount);
                    if (neighbour < mesh.cells().size()
                        && !wasVisited && !isPending
                        && pendingCount < pending.size())
                        pending[pendingCount++] = neighbour;
                }
            }
            return static_cast<std::int16_t>(
                sampleCount > 0 ? std::lround(
                                      static_cast<double>(heightSum)
                                      / static_cast<double>(sampleCount))
                                : 0);
        };

    for (std::size_t chunkInFace = 0;
         chunkInFace < chunksPerBaseFace;
         ++chunkInFace) {
        for (std::size_t baseFace = 0; baseFace < 20; ++baseFace) {
            const std::size_t localStart =
                chunkInFace * targetChunkCellCount;
            if (localStart >= cellsPerBaseFace)
                continue;
            const std::size_t localEnd =
                std::min(cellsPerBaseFace,
                         localStart + targetChunkCellCount);
            const std::size_t firstCell =
                baseFace * cellsPerBaseFace + localStart;
            const std::size_t lastCell =
                baseFace * cellsPerBaseFace + localEnd;

            auto chunk = std::make_shared<RenderChunk>();
            chunk->ordinal = chunkOrdinal++;
            chunk->firstCell = firstCell;
            chunk->cellCount = lastCell - firstCell;
            chunk->indices.reserve(chunk->cellCount * 3U);
            chunk->vertices.reserve(chunk->cellCount / 2U + 1024U);
            std::unordered_map<globe::IcosphereCell::Index, std::uint32_t>
                localVertices;
            localVertices.reserve(chunk->cellCount / 2U + 1024U);

            for (std::size_t cellIndex = firstCell;
                 cellIndex < lastCell;
                 ++cellIndex) {
                const globe::IcosphereCell &cell =
                    result.mesh->cells()[cellIndex];
                for (const auto vertexIndex : cell.vertices) {
                    const auto found = localVertices.find(vertexIndex);
                    if (found != localVertices.end()) {
                        chunk->indices.push_back(found->second);
                        continue;
                    }
                    const std::uint32_t localIndex =
                        static_cast<std::uint32_t>(chunk->vertices.size());
                    localVertices.emplace(vertexIndex, localIndex);
                    chunk->indices.push_back(localIndex);
                    const globe::Vec3 &position =
                        result.mesh->vertices()[vertexIndex];
                    const auto height = averagedVertexHeight(
                        static_cast<globe::IcosphereCell::Index>(cellIndex),
                        vertexIndex);
                    chunk->vertices.push_back({
                        {static_cast<float>(position.x),
                         static_cast<float>(position.y),
                         static_cast<float>(position.z)},
                        packedColor(cellColor(height)),
                    });
                }
            }

            result.renderBytes +=
                chunk->vertices.size() * sizeof(RenderVertex)
                + chunk->indices.size() * sizeof(std::uint32_t);
            processedCells += chunk->cellCount;
            if (renderChunk)
                renderChunk(std::move(chunk));
            if (progress) {
                progress(0.70f
                         + 0.28f
                               * static_cast<float>(processedCells)
                               / static_cast<float>(
                                   std::max<std::size_t>(1, totalCellCount)));
            }
        }
    }

    result.waveDisplaySubdivision =
        wavesim::visualizationSubdivisionForCalculation(subdivision);
    result.waveDisplayChildLevelShift = static_cast<std::uint32_t>(
        2 * (subdivision - result.waveDisplaySubdivision));
    if (result.waveDisplayChildLevelShift > 0U) {
        const std::uint32_t childCount =
            1U << result.waveDisplayChildLevelShift;
        const std::uint32_t repeatedCornerStride = childCount / 4U;
        const std::size_t displayCellCount = totalCellCount / childCount;
        const std::size_t displayVertexCount = displayCellCount / 2U + 2U;
        auto displayVertices =
            std::make_shared<std::vector<RenderVertex>>(displayVertexCount);
        auto displayIndices = std::make_shared<std::vector<std::uint32_t>>();
        displayIndices->reserve(displayCellCount * 3U);
        std::vector<std::uint8_t> vertexColored(displayVertexCount, 0U);

        for (std::size_t vertex = 0; vertex < displayVertexCount; ++vertex) {
            const globe::Vec3 &position = result.mesh->vertices()[vertex];
            (*displayVertices)[vertex].position = {
                static_cast<float>(position.x),
                static_cast<float>(position.y),
                static_cast<float>(position.z),
            };
            (*displayVertices)[vertex].color =
                packedColor({0.05f, 0.28f, 0.48f});
        }

        for (std::size_t displayCell = 0;
             displayCell < displayCellCount;
             ++displayCell) {
            const std::size_t firstChild = displayCell * childCount;
            const std::int16_t representativeHeight =
                result.mesh->signedHeight(
                    result.mesh->cells()[firstChild]);
            const auto color = packedColor(cellColor(representativeHeight));
            for (std::uint32_t corner = 0; corner < 3U; ++corner) {
                const std::size_t descendant =
                    firstChild + corner * repeatedCornerStride;
                const std::uint32_t vertex =
                    result.mesh->cells()[descendant].vertices[0];
                if (vertex >= displayVertexCount)
                    throw std::logic_error(
                        "Wave display hierarchy does not match the icosphere");
                displayIndices->push_back(vertex);
                if (vertexColored[vertex] == 0U) {
                    (*displayVertices)[vertex].color = color;
                    vertexColored[vertex] = 1U;
                }
            }
        }
        result.waveDisplayVertices = std::move(displayVertices);
        result.waveDisplayIndices = std::move(displayIndices);
    }
    if (progress)
        progress(0.98f);
    result.renderMilliseconds = elapsedMilliseconds(renderStarted);

    const Clock::time_point waveSimulationStarted = Clock::now();
    const wavesim::WaveSimulationPreparationResult preparation =
        wavesim::prepareWaveSimulation(
            result.mesh,
            wavesim::waveCalculationStrategy(calculationStrategyId),
            0);
    result.waveSimulationUpload = preparation.upload;
    result.waveSimulationPreparationError = preparation.error;
    result.waveSimulationLevelUnsupported = preparation.levelUnsupported;
    result.waveSimulationMilliseconds = elapsedMilliseconds(
        waveSimulationStarted);
    if (progress)
        progress(1.0f);
    result.totalMilliseconds = elapsedMilliseconds(totalStarted);
    return result;
}

void IcosphereItem::startMeshBuild(int subdivision,
                                   const std::filesystem::path &terrainPath)
{
    if (meshWatcher_.isRunning())
        return;

    clearWaveSimulationState();

    std::shared_ptr<globe::Icosphere> reusableMesh;
    if (mesh_ && mesh_->subdivisionLevel() == subdivision
        && !waveCalculationModelChanging_) {
        reusableMesh = std::move(mesh_);
        selectedCell_ = -1;
        clearHoverCoordinate();
        emit selectionChanged();
    }
    ++streamGeneration_;
    streamExpectedCells_ = 20ULL << (subdivision * 2);
    streamBuildComplete_ = false;
    pendingRenderChunks_.clear();
    streamSlots_ = std::make_shared<QSemaphore>(4);
    renderVertices_.reset();
    renderIndices_.reset();

    activeBuildSubdivision_ = subdivision;
    currentBuildTimer_.restart();
    if (!refining_) {
        refining_ = true;
        emit refiningChanged();
    }
    if (loading_) {
        loading_ = false;
        emit loadingChanged();
    }
    setLoadingProgress(0.0);
    setLoadingMessage(tr("Построение сетки уровня %1…").arg(subdivision));
    const int level = subdivision;
    const wavesim::WaveCalculationStrategyId calculationStrategyId =
        waveCalculationStrategyId_;
    const std::uint64_t generation = streamGeneration_;
    const QPointer<IcosphereItem> item(this);
    const std::shared_ptr<QSemaphore> streamPermits = streamSlots_;
    meshWatcher_.setFuture(QtConcurrent::run(
        [level,
         terrainPath,
         calculationStrategyId,
         reusableMesh = std::move(reusableMesh),
         generation,
         item,
         streamPermits](QPromise<MeshBuildResult> &promise) mutable {
            promise.setProgressRange(0, 1000);
            auto reportProgress = [&promise](float value) {
                if (promise.isCanceled())
                    throw std::runtime_error("Mesh build canceled");
                promise.setProgressValue(static_cast<int>(std::lround(
                    std::clamp(value, 0.0f, 1.0f) * 1000.0f)));
            };
            auto deliverChunk =
                [&promise, item, generation, streamPermits](
                    std::shared_ptr<RenderChunk> chunk) {
                    while (!streamPermits->tryAcquire(1, 100)) {
                        if (promise.isCanceled())
                            throw std::runtime_error("Mesh build canceled");
                    }
                    chunk->slotSemaphore = streamPermits;
                    if (!item)
                        return;
                    QMetaObject::invokeMethod(
                        item.data(),
                        [item, generation, chunk = std::move(chunk)]() mutable {
                            if (!item || item->streamGeneration_ != generation)
                                return;
                            if (!item->window())
                                return;
                            item->pendingRenderChunks_.push_back(
                                std::move(chunk));
                            item->update();
                            if (item->window())
                                item->window()->update();
                        },
                        Qt::QueuedConnection);
                };
            MeshBuildResult result = buildMeshData(
                level,
                terrainPath,
                calculationStrategyId,
                std::move(reusableMesh),
                deliverChunk,
                reportProgress);
            if (!promise.isCanceled())
                promise.addResult(std::move(result));
        }));
}

bool IcosphereItem::restartMeshBuildIfRequested()
{
    if (!meshBuildRestartPending_)
        return false;

    meshBuildRestartPending_ = false;
    startMeshBuild(subdivision_,
                   requestedTerrainPath_);
    return true;
}

void IcosphereItem::finishMeshBuild()
{
    if (restartMeshBuildIfRequested())
        return;

    MeshBuildResult result;
    try {
        result = meshWatcher_.result();
    } catch (const std::exception &error) {
        if (activeBuildSubdivision_ == globe::Icosphere::maximumSubdivisionLevel) {
            fallbackFromLevelEleven(localization::backendError(
                QString::fromUtf8(error.what())));
            return;
        }
        setLoadingMessage(
            tr("Ошибка построения: %1")
                .arg(localization::backendError(
                    QString::fromUtf8(error.what()))));
        loading_ = false;
        refining_ = false;
        emit loadingChanged();
        emit refiningChanged();
        return;
    } catch (...) {
        if (activeBuildSubdivision_ == globe::Icosphere::maximumSubdivisionLevel) {
            fallbackFromLevelEleven(tr("неизвестная ошибка построения"));
            return;
        }
        setLoadingMessage(tr("Неизвестная ошибка построения сетки."));
        loading_ = false;
        refining_ = false;
        emit loadingChanged();
        emit refiningChanged();
        return;
    }

    if (result.builtSubdivision == globe::Icosphere::maximumSubdivisionLevel
        && (!result.waveSimulationUpload
            || !result.waveSimulationPreparationError.empty())) {
        const QString reason = result.waveSimulationPreparationError.empty()
                                   ? tr("не удалось подготовить GPU-сетку волн")
                                   : tr("GPU-сетка волн: %1")
                                         .arg(localization::backendError(
                                             result.waveSimulationPreparationError));
        fallbackFromLevelEleven(reason);
        return;
    }

    const bool hadSelection = selectedCell_ >= 0;
    displayedSubdivision_ = result.builtSubdivision;
    mesh_ = std::move(result.mesh);
    waveSimulationUpload_ = std::move(result.waveSimulationUpload);
    waveDisplayVertices_ = std::move(result.waveDisplayVertices);
    waveDisplayIndices_ = std::move(result.waveDisplayIndices);
    waveDisplaySubdivision_ = result.waveDisplaySubdivision;
    waveDisplayChildLevelShift_ = result.waveDisplayChildLevelShift;
    QString wavePreparationError;
    if (result.waveSimulationLevelUnsupported) {
        wavePreparationError =
            tr("Моделирование волн для уровня %1 пока требует порционной "
               "GPU-сетки. Карта доступна, монолитный решатель ограничен "
               "уровнем %2.")
                .arg(result.builtSubdivision)
                .arg(wavesim::maximumMonolithicSubdivisionLevel);
    } else if (!result.waveSimulationPreparationError.empty()) {
        wavePreparationError =
            tr("Не удалось подготовить GPU-сетку волн: %1")
                .arg(localization::backendError(
                    result.waveSimulationPreparationError));
    }
    const bool waveErrorChanged =
        waveSimulationError_ != wavePreparationError;
    waveSimulationError_ = std::move(wavePreparationError);
    ++waveSimulationMeshRevision_;
    renderVertices_.reset();
    renderIndices_.reset();
    renderDataBytes_ = result.renderBytes;
    streamBuildComplete_ = true;
    const auto seconds = [](double milliseconds) {
        return QString::number(milliseconds / 1000.0, 'f', 2);
    };
    buildTimingSummary_ =
        tr("Ур. %1: топология %2 с · карта %3 с · графика %4 с · GPU-сетка %5 с · всего %6 с")
            .arg(result.builtSubdivision)
            .arg(seconds(result.topologyMilliseconds))
            .arg(seconds(result.terrainMilliseconds))
            .arg(seconds(result.renderMilliseconds))
            .arg(seconds(result.waveSimulationMilliseconds))
            .arg(seconds(result.totalMilliseconds));
    if (waveErrorChanged)
        emit waveSimulationStateChanged();
    lastCpuBuildMilliseconds_ = result.totalMilliseconds;
    lastBuildReusedTopology_ = result.topologyReused;
    emit buildTimingChanged();
    qInfo().noquote() << "Icosphere CPU data ready:" << buildTimingSummary_
                      << ", cells" << mesh_->cells().size()
                      << ", topology reused" << result.topologyReused;
    meshClosed_ = mesh_->isClosed();
    minimumDepth_ = mesh_->minimumDepth();
    maximumDepth_ = mesh_->maximumDepth();
    maximumElevation_ = mesh_->maximumElevation();
    const QString previousTerrainName = terrainName_;
    const bool terrainRequestFailed = !result.requestedTerrainPath.empty()
                                      && !result.terrainLoaded;
    QSettings settings(QStringLiteral("DeepSeaWaves"),
                       QStringLiteral("DeepSeaWaves"));
    if (result.terrainLoaded) {
        activeTerrainPath_ = result.requestedTerrainPath;
        requestedTerrainPath_ = result.requestedTerrainPath;
        terrainName_ = result.terrainDescription.empty()
                           ? QString::fromStdWString(
                                 activeTerrainPath_.filename().wstring())
                           : QString::fromUtf8(result.terrainDescription);
        settings.setValue(QStringLiteral("activeTerrainPath"),
                          QString::fromStdWString(activeTerrainPath_.wstring()));
    } else {
        activeTerrainPath_.clear();
        requestedTerrainPath_.clear();
        terrainName_ = tr("Процедурная карта");
        settings.remove(QStringLiteral("activeTerrainPath"));
    }
    if (previousTerrainName != terrainName_)
        emit terrainChanged();
    if (terrainRequestFailed) {
        emit bathymetryOperationFinished(
            false,
            tr("Не удалось загрузить выбранную карту: %1\n"
               "Использована процедурная карта.")
                .arg(localization::backendError(result.terrainError)));
    } else if (pendingTerrainNotification_) {
        emit bathymetryOperationFinished(
            true,
            result.terrainLoaded
                ? tr("Карта загружена: %1").arg(terrainName_)
                : tr("Включена процедурная карта."));
    }
    pendingTerrainNotification_ = false;
    validatePlacedObjectsForCurrentTerrain();
    selectedCell_ = -1;
    ++meshRevision_;
    rebuildSelectionVertices();
    setLoadingProgress(0.0);
    setLoadingMessage(
        tr("Загрузка полигонов уровня %1 в Vulkan…")
            .arg(result.builtSubdivision));
    if (hadSelection)
        emit selectionChanged();
    emit meshChanged();
    emit loadingChanged();
    QQuickItem::update();
    if (window()) {
        window()->update();
    } else {
        pendingRenderChunks_.clear();
        finishGpuUpload();
    }
}

void IcosphereItem::finishWaveCalculationModelBuild()
{
    wavesim::WaveSimulationPreparationResult result;
    try {
        result = waveCalculationModelWatcher_.result();
    } catch (const std::exception &error) {
        result.strategyId = waveCalculationStrategyId_;
        result.meshRevision = meshRevision_;
        result.error = error.what();
    } catch (...) {
        result.strategyId = waveCalculationStrategyId_;
        result.meshRevision = meshRevision_;
        result.error = "unknown wave upload preparation failure";
    }

    waveCalculationModelChanging_ = false;
    emit waveSimulationParametersChanged();

    if (result.strategyId != waveCalculationStrategyId_
        || result.meshRevision != meshRevision_
        || meshWatcher_.isRunning()) {
        return;
    }

    QString preparationError;
    if (result.levelUnsupported) {
        preparationError =
            tr("Моделирование волн для уровня %1 пока требует порционной "
               "GPU-сетки. Монолитный решатель ограничен уровнем %2.")
                .arg(mesh_ ? mesh_->subdivisionLevel() : subdivision_)
                .arg(wavesim::maximumMonolithicSubdivisionLevel);
    } else if (!result.error.empty() || !result.upload) {
        const std::string errorText =
            result.error.empty()
                ? std::string("wave upload preparation returned no data")
                : result.error;
        preparationError =
            tr("Не удалось подготовить выбранную модель: %1")
                .arg(localization::backendError(errorText));
    }

    if (!preparationError.isEmpty()) {
        waveSimulationError_ = preparationError;
        emit waveSimulationStateChanged();
        emit waveSimulationOperationFinished(false, preparationError);
    } else {
        waveSimulationUpload_ = std::move(result.upload);
        waveSimulationError_.clear();
        ++waveSimulationMeshRevision_;
        emit waveSimulationStateChanged();
        emit waveSimulationOperationFinished(
            true,
            tr("Модель «%1» готова. Карта и батиметрия не перестраивались.")
                .arg(waveCalculationModelName()));
    }

    QQuickItem::update();
    if (window())
        window()->update();
}

void IcosphereItem::finishBathymetryImport()
{
    BathymetryImportResult result;
    try {
        result = bathymetryWatcher_.result();
    } catch (const std::exception &exception) {
        result.error = exception.what();
    }

    if (!result.success) {
        loading_ = false;
        loadingMessage_.clear();
        setLoadingProgress(0.0);
        emit loadingChanged();
        emit bathymetryOperationFinished(
            false,
            tr("Не удалось преобразовать NetCDF: %1")
                .arg(localization::backendError(result.error)));
        return;
    }

    requestedTerrainPath_ = result.targetPath;
    pendingTerrainNotification_ = true;
    startMeshBuild(subdivision_,
                   requestedTerrainPath_);
}

void IcosphereItem::finishGpuUpload()
{
    setLoadingProgress(1.0);
    if (currentBuildTimer_.isValid()) {
        const double wallMilliseconds =
            static_cast<double>(currentBuildTimer_.elapsed());
        const double gpuMilliseconds =
            std::max(0.0, wallMilliseconds - lastCpuBuildMilliseconds_);
        buildTimingSummary_ +=
            tr(" · Vulkan %1 с · до экрана %2 с")
                .arg(QString::number(gpuMilliseconds / 1000.0, 'f', 2))
                .arg(QString::number(wallMilliseconds / 1000.0, 'f', 2));
        emit buildTimingChanged();
    }
    if (loading_) {
        loading_ = false;
        emit loadingChanged();
    }
    if (refining_) {
        refining_ = false;
        emit refiningChanged();
    }
    setLoadingMessage({});
    renderVertices_.reset();
    renderIndices_.reset();
    qInfo().noquote() << "Icosphere ready: level" << displayedSubdivision_
                      << ", cells" << cellCount()
                      << ", Vulkan mesh bytes" << renderDataBytes_;
    if (!meshBuildRestartPending_) {
        emit bathymetryOperationFinished(
            true,
            tr("Точная сетка уровня %1 готова.\n%2")
                .arg(displayedSubdivision_)
                .arg(buildTimingSummary_));
    }
    if (restartMeshBuildIfRequested())
        return;
}

void IcosphereItem::fallbackFromLevelEleven(const QString &reason)
{
    if (activeBuildSubdivision_ != globe::Icosphere::maximumSubdivisionLevel) {
        loading_ = false;
        refining_ = false;
        setLoadingMessage(tr("Не удалось загрузить сетку в Vulkan: %1").arg(reason));
        emit loadingChanged();
        emit refiningChanged();
        emit bathymetryOperationFinished(false, loadingMessage_);
        return;
    }

    const auto retryPendingAction =
        waveSimulationLifecycle_.pendingAction();
    const auto restorePendingCalculation = [this, retryPendingAction] {
        using PendingAction =
            wavesim::WaveSimulationLifecycle::PendingAction;
        waveSimulationResourcesRequested_ =
            retryPendingAction != PendingAction::None;
        waveSimulationLifecycle_.request(retryPendingAction);
        if (waveSimulationResourcesRequested_)
            emit waveSimulationStateChanged();
    };

    const bool keepPreview =
        mesh_ && displayedSubdivision_ < activeBuildSubdivision_;
    const QString previousTerrainName = terrainName_;
    const bool hadSelection = selectedCell_ >= 0;
    selectedCell_ = -1;
    if (!keepPreview) {
        mesh_.reset();
        renderVertices_.reset();
        renderIndices_.reset();
        rebuildSelectionVertices();
        meshClosed_ = false;
        minimumDepth_ = 0.0f;
        maximumDepth_ = 0.0f;
        maximumElevation_ = 0.0f;
        displayedSubdivision_ = 0;
    }
    activeTerrainPath_.clear();
    requestedTerrainPath_.clear();
    terrainName_ = tr("Процедурная карта");
    QSettings settings(QStringLiteral("DeepSeaWaves"), QStringLiteral("DeepSeaWaves"));
    settings.remove(QStringLiteral("activeTerrainPath"));
    if (previousTerrainName != terrainName_)
        emit terrainChanged();
    if (hadSelection)
        emit selectionChanged();
    emit meshChanged();

    subdivision_ = globe::Icosphere::maximumSubdivisionLevel - 1;
    settings.setValue(QStringLiteral("subdivisionLevel"), subdivision_);
    emit subdivisionChanged();
    emit bathymetryOperationFinished(
        false,
        tr("Уровень 11 не поместился в доступную память (%1). "
           "Программа автоматически переходит на стабильный уровень 10 "
           "с процедурной картой.")
            .arg(reason));
    if (keepPreview && displayedSubdivision_ == subdivision_) {
        refining_ = false;
        loading_ = false;
        setLoadingProgress(1.0);
        setLoadingMessage({});
        emit refiningChanged();
        emit loadingChanged();
        restorePendingCalculation();
        return;
    }
    startMeshBuild(subdivision_,
                   {});
    restorePendingCalculation();
}

void IcosphereItem::setLoadingProgress(qreal value)
{
    value = std::clamp(value, 0.0, 1.0);
    if (qFuzzyCompare(loadingProgress_, value))
        return;
    loadingProgress_ = value;
    emit loadingProgressChanged();
}

void IcosphereItem::setGpuUploadProgress(qreal value)
{
    setLoadingProgress(value);
    setLoadingMessage(
        tr("Полигоны уровня %1: загрузка в Vulkan…")
            .arg(activeBuildSubdivision_));
}

void IcosphereItem::setLoadingMessage(const QString &message)
{
    if (loadingMessage_ == message)
        return;
    loadingMessage_ = message;
    emit loadingChanged();
}

void IcosphereItem::updateLoadingStage(qreal progress)
{
    if (progress < 0.50) {
        setLoadingMessage(
            tr("Топология уровня %1…").arg(activeBuildSubdivision_));
    } else if (progress < 0.70) {
        if (requestedTerrainPath_.empty()) {
            setLoadingMessage(tr("Создание процедурного рельефа…"));
        } else {
            setLoadingMessage(tr("Чтение карты высот с SSD…"));
        }
    } else if (progress < 0.99) {
        setLoadingMessage(tr("Подготовка геометрии для Vulkan…"));
    }
}

void IcosphereItem::rebuildSelectionVertices()
{
    auto vertices = std::make_shared<std::vector<RenderVertex>>();
    vertices->reserve((mesh_ && selectedCell_ >= 0 ? 12U : 0U)
                      + mareographs_.size() * 108U);
    if (mesh_ && selectedCell_ >= 0) {
        const globe::IcosphereCell &selected =
            mesh_->cells()[static_cast<std::size_t>(selectedCell_)];
        auto appendCell = [this, &vertices](const globe::IcosphereCell &cell,
                                           const std::array<float, 3> &color) {
            const auto packed = packedColor(color);
            for (std::size_t corner = 0; corner < 3; ++corner) {
                const globe::Vec3 &position = mesh_->vertices()[cell.vertices[corner]];
                vertices->push_back({
                    {static_cast<float>(position.x),
                     static_cast<float>(position.y),
                     static_cast<float>(position.z)},
                    packed,
                });
            }
        };
        appendCell(selected, {1.0f, 0.82f, 0.08f});
        for (const globe::IcosphereCell::Index neighbour : selected.neighbours) {
            if (neighbour < mesh_->cells().size())
                appendCell(mesh_->cells()[neighbour], {1.0f, 0.30f, 0.08f});
        }
    }

    constexpr int markerSegments = 12;
    const float markerSize = std::clamp(
        (cameraDistanceForZoom(zoom_) - 1.0f) * 0.0045f, 0.00045f, 0.009f);
    const float markerInnerSize = markerSize * 0.53f;
    const auto markerRimColor = packedColor({1.0f, 0.20f, 0.42f});
    const auto markerCenterColor = packedColor({1.0f, 0.64f, 0.72f});
    for (const sensors::Mareograph &mareograph : mareographs_) {
        const globe::Vec3 point = globe::Icosphere::directionFromGeographicCoordinate(
            mareograph.latitudeDegrees, mareograph.longitudeDegrees);
        const double latitude = mareograph.latitudeDegrees * std::acos(-1.0) / 180.0;
        const double longitude = mareograph.longitudeDegrees * std::acos(-1.0) / 180.0;
        const QVector3D center(static_cast<float>(point.x),
                               static_cast<float>(point.y),
                               static_cast<float>(point.z));
        const QVector3D east(static_cast<float>(-std::sin(longitude)),
                             0.0f,
                             static_cast<float>(std::cos(longitude)));
        const QVector3D north(static_cast<float>(-std::sin(latitude)
                                                  * std::cos(longitude)),
                              static_cast<float>(std::cos(latitude)),
                              static_cast<float>(-std::sin(latitude)
                                                  * std::sin(longitude)));
        const auto position = [center](const QVector3D &offset) {
            const QVector3D value = (center + offset).normalized();
            return std::array<float, 3>{value.x(), value.y(), value.z()};
        };
        const std::array<float, 3> markerCenter = position({});
        for (int segment = 0; segment < markerSegments; ++segment) {
            const float firstAngle =
                2.0f * static_cast<float>(std::acos(-1.0))
                * static_cast<float>(segment) / static_cast<float>(markerSegments);
            const float secondAngle =
                2.0f * static_cast<float>(std::acos(-1.0))
                * static_cast<float>(segment + 1) / static_cast<float>(markerSegments);
            const QVector3D firstDirection =
                north * std::cos(firstAngle) + east * std::sin(firstAngle);
            const QVector3D secondDirection =
                north * std::cos(secondAngle) + east * std::sin(secondAngle);
            const std::array<float, 3> outerFirst =
                position(firstDirection * markerSize);
            const std::array<float, 3> outerSecond =
                position(secondDirection * markerSize);
            const std::array<float, 3> innerFirst =
                position(firstDirection * markerInnerSize);
            const std::array<float, 3> innerSecond =
                position(secondDirection * markerInnerSize);

            vertices->push_back({outerFirst, markerRimColor});
            vertices->push_back({outerSecond, markerRimColor});
            vertices->push_back({innerSecond, markerRimColor});
            vertices->push_back({outerFirst, markerRimColor});
            vertices->push_back({innerSecond, markerRimColor});
            vertices->push_back({innerFirst, markerRimColor});

            vertices->push_back({markerCenter, markerCenterColor});
            vertices->push_back({innerFirst, markerCenterColor});
            vertices->push_back({innerSecond, markerCenterColor});
        }
    }
    selectionVertices_ = std::move(vertices);
    ++selectionRevision_;
}

void IcosphereItem::rebuildSourceBlockVertices()
{
    auto vertices = std::make_shared<std::vector<RenderVertex>>();
    constexpr int surfaceSegments = 10;
    constexpr int edgeSegments = 18;
    constexpr float fillRadius = 1.0022f;
    constexpr float outlineRadius = 1.0040f;
    vertices->reserve(
        sourceBlocks_.size()
        * (surfaceSegments * surfaceSegments * 6U
           + 4U * edgeSegments * 6U));

    const float outlineHalfWidth = std::clamp(
        (cameraDistanceForZoom(zoom_) - 1.0f) * 0.0017f,
        0.00028f,
        0.0035f);
    for (std::size_t blockIndex = 0;
         blockIndex < sourceBlocks_.size();
         ++blockIndex) {
        const sources::SourceBlock &block = sourceBlocks_[blockIndex];
        std::array<QVector3D, 4> corners{};
        for (std::size_t corner = 0; corner < corners.size(); ++corner)
            corners[corner] = sourcePointDirection(block.corners[corner]);

        const bool active =
            static_cast<int>(blockIndex) == activeSourceBlock_;
        auto fillColor = packedColor(
            active
                ? std::array<float, 3>{1.0f, 0.26f, 0.06f}
                : std::array<float, 3>{0.94f, 0.34f, 0.10f});
        fillColor[3] = active ? 104U : 62U;
        auto outlineColor = packedColor(
            active
                ? std::array<float, 3>{1.0f, 0.72f, 0.22f}
                : std::array<float, 3>{1.0f, 0.46f, 0.13f});
        outlineColor[3] = active ? 255U : 220U;

        const auto surfacePoint =
            [&corners](float horizontal, float vertical) {
                const QVector3D top =
                    corners[0] * (1.0f - horizontal)
                    + corners[1] * horizontal;
                const QVector3D bottom =
                    corners[3] * (1.0f - horizontal)
                    + corners[2] * horizontal;
                return (top * (1.0f - vertical) + bottom * vertical)
                    .normalized();
            };
        const auto position = [](const QVector3D &point, float radius) {
            return std::array<float, 3>{
                point.x() * radius,
                point.y() * radius,
                point.z() * radius,
            };
        };
        const auto appendTriangle =
            [&vertices, &position](const QVector3D &first,
                                   const QVector3D &second,
                                   const QVector3D &third,
                                   float radius,
                                   const std::array<std::uint8_t, 4> &color) {
                vertices->push_back({position(first, radius), color});
                vertices->push_back({position(second, radius), color});
                vertices->push_back({position(third, radius), color});
            };

        for (int vertical = 0; vertical < surfaceSegments; ++vertical) {
            const float top =
                static_cast<float>(vertical) / surfaceSegments;
            const float bottom =
                static_cast<float>(vertical + 1) / surfaceSegments;
            for (int horizontal = 0;
                 horizontal < surfaceSegments;
                 ++horizontal) {
                const float left =
                    static_cast<float>(horizontal) / surfaceSegments;
                const float right =
                    static_cast<float>(horizontal + 1) / surfaceSegments;
                const QVector3D topLeft = surfacePoint(left, top);
                const QVector3D topRight = surfacePoint(right, top);
                const QVector3D bottomRight = surfacePoint(right, bottom);
                const QVector3D bottomLeft = surfacePoint(left, bottom);
                appendTriangle(topLeft,
                               bottomLeft,
                               topRight,
                               fillRadius,
                               fillColor);
                appendTriangle(topRight,
                               bottomLeft,
                               bottomRight,
                               fillRadius,
                               fillColor);
            }
        }

        for (std::size_t edge = 0; edge < corners.size(); ++edge) {
            const QVector3D start = corners[edge];
            const QVector3D end = corners[(edge + 1U) % corners.size()];
            for (int segment = 0; segment < edgeSegments; ++segment) {
                const float firstAmount =
                    static_cast<float>(segment) / edgeSegments;
                const float secondAmount =
                    static_cast<float>(segment + 1) / edgeSegments;
                const QVector3D first =
                    sphericalInterpolation(start, end, firstAmount);
                const QVector3D second =
                    sphericalInterpolation(start, end, secondAmount);
                const QVector3D middle = (first + second).normalized();
                const QVector3D tangent = (second - first).normalized();
                QVector3D side =
                    QVector3D::crossProduct(middle, tangent);
                if (side.lengthSquared() < 1.0e-8f)
                    continue;
                side.normalize();
                const QVector3D firstLeft =
                    (first + side * outlineHalfWidth).normalized();
                const QVector3D firstRight =
                    (first - side * outlineHalfWidth).normalized();
                const QVector3D secondLeft =
                    (second + side * outlineHalfWidth).normalized();
                const QVector3D secondRight =
                    (second - side * outlineHalfWidth).normalized();
                appendTriangle(firstLeft,
                               firstRight,
                               secondLeft,
                               outlineRadius,
                               outlineColor);
                appendTriangle(secondLeft,
                               firstRight,
                               secondRight,
                               outlineRadius,
                               outlineColor);
            }
        }
    }

    sourceBlockVertices_ = std::move(vertices);
    ++sourceBlockRevision_;
}

void IcosphereItemRenderer::buildPlaceholderGeometry()
{
    constexpr int latitudeSegments = 24;
    constexpr int longitudeSegments = 48;
    constexpr float radius = 0.995f;
    const float pi = static_cast<float>(std::acos(-1.0));
    const QVector3D lightDirection =
        QVector3D(-0.35f, 0.65f, 0.68f).normalized();

    placeholderVertices_.clear();
    placeholderIndices_.clear();
    placeholderVertices_.reserve(
        static_cast<std::size_t>((latitudeSegments + 1)
                                 * (longitudeSegments + 1)));
    placeholderIndices_.reserve(
        static_cast<std::size_t>(latitudeSegments * longitudeSegments * 6));

    for (int latitudeIndex = 0;
         latitudeIndex <= latitudeSegments;
         ++latitudeIndex) {
        const float latitude =
            -0.5f * pi
            + pi * static_cast<float>(latitudeIndex)
                  / static_cast<float>(latitudeSegments);
        const float parallelRadius = std::cos(latitude);
        const float y = std::sin(latitude);
        for (int longitudeIndex = 0;
             longitudeIndex <= longitudeSegments;
             ++longitudeIndex) {
            const float longitude =
                2.0f * pi * static_cast<float>(longitudeIndex)
                / static_cast<float>(longitudeSegments);
            const QVector3D direction(parallelRadius * std::cos(longitude),
                                      y,
                                      parallelRadius * std::sin(longitude));
            const float light =
                std::clamp(0.58f + 0.42f
                                      * QVector3D::dotProduct(direction,
                                                              lightDirection),
                           0.30f,
                           1.0f);
            placeholderVertices_.push_back(
                {{direction.x() * radius,
                  direction.y() * radius,
                  direction.z() * radius},
                 IcosphereItem::packedColor(
                     {0.035f * light, 0.25f * light, 0.46f * light})});
        }
    }

    const std::uint32_t rowWidth =
        static_cast<std::uint32_t>(longitudeSegments + 1);
    for (int latitudeIndex = 0;
         latitudeIndex < latitudeSegments;
         ++latitudeIndex) {
        for (int longitudeIndex = 0;
             longitudeIndex < longitudeSegments;
             ++longitudeIndex) {
            const std::uint32_t upperLeft =
                static_cast<std::uint32_t>(latitudeIndex) * rowWidth
                + static_cast<std::uint32_t>(longitudeIndex);
            const std::uint32_t lowerLeft = upperLeft + rowWidth;
            placeholderIndices_.push_back(upperLeft);
            placeholderIndices_.push_back(lowerLeft);
            placeholderIndices_.push_back(upperLeft + 1U);
            placeholderIndices_.push_back(upperLeft + 1U);
            placeholderIndices_.push_back(lowerLeft);
            placeholderIndices_.push_back(lowerLeft + 1U);
        }
    }
    placeholderIndexCount_ =
        static_cast<quint32>(placeholderIndices_.size());
    placeholderBufferDirty_ = true;
}

void IcosphereItemRenderer::buildGraticuleGeometry()
{
    constexpr float radius = 1.0012f;
    graticuleVertices_.clear();
    graticuleVertices_.reserve(25200);
    const auto appendPoint = [this, radius](double latitude, double longitude) {
        const globe::Vec3 direction =
            globe::Icosphere::directionFromGeographicCoordinate(latitude, longitude);
        graticuleVertices_.push_back({
            {static_cast<float>(direction.x) * radius,
             static_cast<float>(direction.y) * radius,
             static_cast<float>(direction.z) * radius},
            {92U, 202U, 230U, 255U},
        });
    };

    for (int longitude = -180; longitude < 180; longitude += 10) {
        for (int latitude = -90; latitude < 90; ++latitude) {
            appendPoint(latitude, longitude);
            appendPoint(latitude + 1, longitude);
        }
    }
    for (int latitude = -80; latitude <= 80; latitude += 10) {
        for (int longitude = -180; longitude < 180; ++longitude) {
            appendPoint(latitude, longitude);
            appendPoint(latitude, longitude + 1);
        }
    }
    graticuleVertexBufferDirty_ = true;
}

void IcosphereItemRenderer::resetResources()
{
    waveResourcesRecreated_ = true;
    wavePipeline_.reset();
    waveBindings_.reset();
    boundWaveTexture_ = nullptr;
    waveGraphicsCreationFailed_ = false;
    waveGraphicsError_.clear();
    waveSimulation_.releaseResources();
    waveResultRequestRevision_ = 0;
    waveResultReadbackRequested_ = false;
    waveMaximumSnapshotRevision_ = 0;
    waveMaximumSnapshotValues_.reset();
    graticulePipeline_.reset();
    gridPipeline_.reset();
    sourceBlockPipeline_.reset();
    selectionPipeline_.reset();
    pipeline_.reset();
    bindings_.reset();
    uniformBuffer_.reset();
    selectionVertexBuffer_.reset();
    sourceBlockVertexBuffer_.reset();
    graticuleVertexBuffer_.reset();
    placeholderIndexBuffer_.reset();
    placeholderVertexBuffer_.reset();
    waveDisplayIndexBuffer_.reset();
    waveDisplayVertexBuffer_.reset();
    pendingIndexBuffer_.reset();
    pendingVertexBuffer_.reset();
    streamGpuChunks_.clear();
    streamCpuChunks_.clear();
    indexBuffer_.reset();
    vertexBuffer_.reset();
    indexCount_ = 0;
    pendingIndexCount_ = 0;
    waveDisplayIndexCount_ = 0;
    pendingTotalVertexBytes_ = 0;
    pendingTotalIndexBytes_ = 0;
    pendingVertexUploadBytes_ = 0;
    pendingIndexUploadBytes_ = 0;
    pendingRevealDurationMs_ = 0;
    pendingRevealTimer_.invalidate();
    pendingMeshUpload_ = false;
    pendingDataUploadComplete_ = false;
    streamGeneration_ = 0;
    streamExpectedCells_ = 0;
    streamUploadedCells_ = 0;
    streamReadyNotifiedGeneration_ = 0;
    streamReusedIndexChunks_ = 0;
    streamBuildComplete_ = false;
    placeholderBufferDirty_ = true;
    vertexBufferDirty_ = true;
    waveDisplayBufferDirty_ = true;
    selectionVertexBufferDirty_ = true;
    sourceBlockVertexBufferDirty_ = true;
    graticuleVertexBufferDirty_ = true;
    reportedWaveReady_ = false;
    reportedWaveRunning_ = false;
    reportedWaveTimeSeconds_ = -1.0;
    reportedWaveCurrentMaximumMeters_ = -1.0f;
    reportedWaveHistoricalMaximumMeters_ = -1.0f;
    reportedWaveError_.clear();
    waveStatusTimer_.invalidate();
}

void IcosphereItemRenderer::initialize(QRhiCommandBuffer *)
{
    if (placeholderVertices_.empty())
        buildPlaceholderGeometry();
    bool rhiChanged = false;
    if (rhi_ != rhi()) {
        resetResources();
        rhi_ = rhi();
        rhiChanged = true;
    }
    if (rhiChanged && !waveSimulation_.initialize(rhi_)
        && !waveSimulation_.errorString().isEmpty()) {
        qWarning().noquote() << "Wave GPU solver initialization failed:"
                             << waveSimulation_.errorString();
    }

    if (sampleCount_ != renderTarget()->sampleCount()) {
        sampleCount_ = renderTarget()->sampleCount();
        graticulePipeline_.reset();
        gridPipeline_.reset();
        sourceBlockPipeline_.reset();
        selectionPipeline_.reset();
        wavePipeline_.reset();
        waveGraphicsCreationFailed_ = false;
        waveGraphicsError_.clear();
        pipeline_.reset();
    }

    QRhiTexture *finalTexture = sampleCount_ > 1 ? resolveTexture() : colorTexture();
    if (finalTexture && textureFormat_ != finalTexture->format()) {
        textureFormat_ = finalTexture->format();
        graticulePipeline_.reset();
        gridPipeline_.reset();
        sourceBlockPipeline_.reset();
        selectionPipeline_.reset();
        wavePipeline_.reset();
        waveGraphicsCreationFailed_ = false;
        waveGraphicsError_.clear();
        pipeline_.reset();
    }

    if (!uniformBuffer_) {
        uniformBuffer_.reset(rhi_->newBuffer(QRhiBuffer::Dynamic,
                                             QRhiBuffer::UniformBuffer,
                                             96));
        uniformBuffer_->create();
    }

    if (!bindings_) {
        bindings_.reset(rhi_->newShaderResourceBindings());
        bindings_->setBindings({
            QRhiShaderResourceBinding::uniformBuffer(0,
                                                     QRhiShaderResourceBinding::VertexStage
                                                         | QRhiShaderResourceBinding::FragmentStage,
                                                     uniformBuffer_.get()),
        });
        bindings_->create();
    }

    if (!pipeline_)
        createPipeline();
    if (graticuleVertices_.empty())
        buildGraticuleGeometry();
}

void IcosphereItemRenderer::createPipeline()
{
    pipeline_.reset(rhi_->newGraphicsPipeline());
    pipeline_->setShaderStages({
        {QRhiShaderStage::Vertex,
         loadShader(QStringLiteral(":/deep_sea_waves/shaders/icosphere.vert.qsb"))},
        {QRhiShaderStage::Fragment,
         loadShader(QStringLiteral(":/deep_sea_waves/shaders/icosphere.frag.qsb"))},
    });
    pipeline_->setSampleCount(sampleCount_);
    pipeline_->setDepthTest(true);
    pipeline_->setDepthWrite(true);
    pipeline_->setDepthOp(QRhiGraphicsPipeline::LessOrEqual);
    pipeline_->setCullMode(QRhiGraphicsPipeline::Back);
    pipeline_->setFrontFace(renderTarget()->resourceType() == QRhiResource::TextureRenderTarget
                                    && rhi_->isYUpInFramebuffer()
                                ? QRhiGraphicsPipeline::CCW
                                : QRhiGraphicsPipeline::CW);

    QRhiVertexInputLayout inputLayout;
    inputLayout.setBindings({{sizeof(IcosphereItem::RenderVertex)}});
    inputLayout.setAttributes({
        {0, 0, QRhiVertexInputAttribute::Float3,
         offsetof(IcosphereItem::RenderVertex, position)},
        {0, 1, QRhiVertexInputAttribute::UNormByte4,
         offsetof(IcosphereItem::RenderVertex, color)},
    });
    pipeline_->setVertexInputLayout(inputLayout);
    pipeline_->setShaderResourceBindings(bindings_.get());
    pipeline_->setRenderPassDescriptor(renderTarget()->renderPassDescriptor());
    pipeline_->create();

    selectionPipeline_.reset(rhi_->newGraphicsPipeline());
    selectionPipeline_->setShaderStages(pipeline_->cbeginShaderStages(),
                                        pipeline_->cendShaderStages());
    selectionPipeline_->setSampleCount(sampleCount_);
    selectionPipeline_->setDepthTest(true);
    selectionPipeline_->setDepthWrite(false);
    selectionPipeline_->setDepthOp(QRhiGraphicsPipeline::LessOrEqual);
    selectionPipeline_->setCullMode(QRhiGraphicsPipeline::Back);
    selectionPipeline_->setFrontFace(pipeline_->frontFace());
    selectionPipeline_->setDepthBias(-2);
    selectionPipeline_->setSlopeScaledDepthBias(-1.0f);
    selectionPipeline_->setVertexInputLayout(inputLayout);
    selectionPipeline_->setShaderResourceBindings(bindings_.get());
    selectionPipeline_->setRenderPassDescriptor(renderTarget()->renderPassDescriptor());
    if (!selectionPipeline_->create()) {
        qWarning().noquote() << "Icosphere selection pipeline creation failed";
        selectionPipeline_.reset();
    }

    sourceBlockPipeline_.reset(rhi_->newGraphicsPipeline());
    sourceBlockPipeline_->setShaderStages({
        {QRhiShaderStage::Vertex,
         loadShader(QStringLiteral(":/deep_sea_waves/shaders/icosphere.vert.qsb"))},
        {QRhiShaderStage::Fragment,
         loadShader(QStringLiteral(
             ":/deep_sea_waves/shaders/icosphere_overlay.frag.qsb"))},
    });
    sourceBlockPipeline_->setSampleCount(sampleCount_);
    sourceBlockPipeline_->setDepthTest(true);
    sourceBlockPipeline_->setDepthWrite(false);
    sourceBlockPipeline_->setDepthOp(QRhiGraphicsPipeline::LessOrEqual);
    sourceBlockPipeline_->setCullMode(QRhiGraphicsPipeline::None);
    QRhiGraphicsPipeline::TargetBlend sourceBlockBlend;
    sourceBlockBlend.enable = true;
    sourceBlockBlend.srcColor = QRhiGraphicsPipeline::SrcAlpha;
    sourceBlockBlend.dstColor = QRhiGraphicsPipeline::OneMinusSrcAlpha;
    sourceBlockBlend.srcAlpha = QRhiGraphicsPipeline::One;
    sourceBlockBlend.dstAlpha = QRhiGraphicsPipeline::OneMinusSrcAlpha;
    sourceBlockPipeline_->setTargetBlends({sourceBlockBlend});
    sourceBlockPipeline_->setVertexInputLayout(inputLayout);
    sourceBlockPipeline_->setShaderResourceBindings(bindings_.get());
    sourceBlockPipeline_->setRenderPassDescriptor(
        renderTarget()->renderPassDescriptor());
    if (!sourceBlockPipeline_->create()) {
        qWarning().noquote()
            << "Icosphere source block pipeline creation failed";
        sourceBlockPipeline_.reset();
    }

    graticulePipeline_.reset(rhi_->newGraphicsPipeline());
    graticulePipeline_->setShaderStages({
        {QRhiShaderStage::Vertex,
         loadShader(QStringLiteral(":/deep_sea_waves/shaders/icosphere.vert.qsb"))},
        {QRhiShaderStage::Fragment,
         loadShader(QStringLiteral(":/deep_sea_waves/shaders/icosphere_graticule.frag.qsb"))},
    });
    graticulePipeline_->setSampleCount(sampleCount_);
    graticulePipeline_->setTopology(QRhiGraphicsPipeline::Lines);
    graticulePipeline_->setDepthTest(true);
    graticulePipeline_->setDepthWrite(false);
    graticulePipeline_->setDepthOp(QRhiGraphicsPipeline::LessOrEqual);
    graticulePipeline_->setCullMode(QRhiGraphicsPipeline::None);
    QRhiGraphicsPipeline::TargetBlend graticuleBlend;
    graticuleBlend.enable = true;
    graticuleBlend.srcColor = QRhiGraphicsPipeline::SrcAlpha;
    graticuleBlend.dstColor = QRhiGraphicsPipeline::OneMinusSrcAlpha;
    graticulePipeline_->setTargetBlends({graticuleBlend});
    graticulePipeline_->setVertexInputLayout(inputLayout);
    graticulePipeline_->setShaderResourceBindings(bindings_.get());
    graticulePipeline_->setRenderPassDescriptor(renderTarget()->renderPassDescriptor());
    if (!graticulePipeline_->create()) {
        qWarning().noquote() << "Icosphere geographic grid pipeline creation failed";
        graticulePipeline_.reset();
    }

    gridPipeline_.reset();
    if (!rhi_->isFeatureSupported(QRhi::NonFillPolygonMode)) {
        qWarning().noquote() << "Icosphere grid disabled: Vulkan non-fill mode is unavailable";
        return;
    }

    gridPipeline_.reset(rhi_->newGraphicsPipeline());
    gridPipeline_->setShaderStages({
        {QRhiShaderStage::Vertex,
         loadShader(QStringLiteral(":/deep_sea_waves/shaders/icosphere.vert.qsb"))},
        {QRhiShaderStage::Fragment,
         loadShader(QStringLiteral(":/deep_sea_waves/shaders/icosphere_grid.frag.qsb"))},
    });
    gridPipeline_->setSampleCount(sampleCount_);
    gridPipeline_->setPolygonMode(QRhiGraphicsPipeline::Line);
    gridPipeline_->setDepthTest(true);
    gridPipeline_->setDepthWrite(false);
    gridPipeline_->setDepthOp(QRhiGraphicsPipeline::LessOrEqual);
    gridPipeline_->setCullMode(QRhiGraphicsPipeline::Back);
    gridPipeline_->setFrontFace(renderTarget()->resourceType()
                                            == QRhiResource::TextureRenderTarget
                                        && rhi_->isYUpInFramebuffer()
                                    ? QRhiGraphicsPipeline::CCW
                                    : QRhiGraphicsPipeline::CW);
    QRhiGraphicsPipeline::TargetBlend gridBlend;
    gridBlend.enable = true;
    gridBlend.srcColor = QRhiGraphicsPipeline::SrcAlpha;
    gridBlend.dstColor = QRhiGraphicsPipeline::OneMinusSrcAlpha;
    gridPipeline_->setTargetBlends({gridBlend});
    gridPipeline_->setVertexInputLayout(inputLayout);
    gridPipeline_->setShaderResourceBindings(bindings_.get());
    gridPipeline_->setRenderPassDescriptor(renderTarget()->renderPassDescriptor());
    if (!gridPipeline_->create()) {
        qWarning().noquote() << "Icosphere grid pipeline creation failed";
        gridPipeline_.reset();
    } else {
        qInfo().noquote() << "Icosphere grid pipeline enabled";
    }
}

void IcosphereItemRenderer::createWavePipeline()
{
    if (waveGraphicsCreationFailed_)
        return;

    QRhiTexture *texture = waveSimulation_.displayTexture();
    QRhiSampler *sampler = waveSimulation_.displaySampler();
    if (!texture || !sampler)
        return;

    if (boundWaveTexture_ != texture) {
        wavePipeline_.reset();
        waveBindings_.reset();
        boundWaveTexture_ = texture;
    }
    if (!waveBindings_) {
        waveBindings_.reset(rhi_->newShaderResourceBindings());
        if (!waveBindings_) {
            qWarning().noquote()
                << "Wave graphics bindings allocation failed";
            waveGraphicsCreationFailed_ = true;
            waveGraphicsError_ = QStringLiteral(
                "Не удалось выделить графические привязки поля волн.");
            return;
        }
        waveBindings_->setBindings({
            QRhiShaderResourceBinding::uniformBuffer(
                0,
                QRhiShaderResourceBinding::VertexStage,
                uniformBuffer_.get()),
            QRhiShaderResourceBinding::sampledTexture(
                1,
                QRhiShaderResourceBinding::FragmentStage,
                texture,
                sampler),
        });
        if (!waveBindings_->create()) {
            qWarning().noquote() << "Wave graphics bindings creation failed";
            waveBindings_.reset();
            waveGraphicsCreationFailed_ = true;
            waveGraphicsError_ = QStringLiteral(
                "Не удалось создать графические привязки поля волн.");
            return;
        }
    }
    if (wavePipeline_)
        return;

    wavePipeline_.reset(rhi_->newGraphicsPipeline());
    if (!wavePipeline_) {
        qWarning().noquote() << "Wave graphics pipeline allocation failed";
        waveGraphicsCreationFailed_ = true;
        waveGraphicsError_ = QStringLiteral(
            "Не удалось выделить графический конвейер поля волн.");
        return;
    }
    wavePipeline_->setShaderStages({
        {QRhiShaderStage::Vertex,
         loadShader(QStringLiteral(
             ":/deep_sea_waves/shaders/icosphere_wave.vert.qsb"))},
        {QRhiShaderStage::Fragment,
         loadShader(QStringLiteral(
             ":/deep_sea_waves/shaders/icosphere_wave.frag.qsb"))},
    });
    wavePipeline_->setSampleCount(sampleCount_);
    wavePipeline_->setDepthTest(true);
    wavePipeline_->setDepthWrite(true);
    wavePipeline_->setDepthOp(QRhiGraphicsPipeline::LessOrEqual);
    wavePipeline_->setCullMode(QRhiGraphicsPipeline::Back);
    wavePipeline_->setFrontFace(
        renderTarget()->resourceType() == QRhiResource::TextureRenderTarget
                && rhi_->isYUpInFramebuffer()
            ? QRhiGraphicsPipeline::CCW
            : QRhiGraphicsPipeline::CW);

    QRhiVertexInputLayout inputLayout;
    inputLayout.setBindings({{sizeof(IcosphereItem::RenderVertex)}});
    inputLayout.setAttributes({
        {0, 0, QRhiVertexInputAttribute::Float3,
         offsetof(IcosphereItem::RenderVertex, position)},
        {0, 1, QRhiVertexInputAttribute::UNormByte4,
         offsetof(IcosphereItem::RenderVertex, color)},
    });
    wavePipeline_->setVertexInputLayout(inputLayout);
    wavePipeline_->setShaderResourceBindings(waveBindings_.get());
    wavePipeline_->setRenderPassDescriptor(
        renderTarget()->renderPassDescriptor());
    if (!wavePipeline_->create()) {
        qWarning().noquote() << "Wave graphics pipeline creation failed";
        wavePipeline_.reset();
        waveGraphicsCreationFailed_ = true;
        waveGraphicsError_ = QStringLiteral(
            "Не удалось создать графический конвейер поля волн.");
    }
}

void IcosphereItemRenderer::synchronize(QQuickRhiItem *item)
{
    auto *icosphereItem = static_cast<IcosphereItem *>(item);
    item_ = icosphereItem;
    orientation_ = icosphereItem->orientation_;
    zoom_ = icosphereItem->zoom_;
    gridMode_ = icosphereItem->gridMode_;
    waveVisualizationEnabled_ = icosphereItem->waveVisualizationActive_;

    if (mareographWaveRevision_
        != icosphereItem->mareographWaveRevision_) {
        mareographWaveRevision_ =
            icosphereItem->mareographWaveRevision_;
        waveSimulation_.setMareographCells(
            icosphereItem->mareographWaveCells_,
            mareographWaveRevision_);
    }

    if (waveSimulationParametersRevision_
        != icosphereItem->waveSimulationParametersRevision_) {
        waveSimulationParametersRevision_ =
            icosphereItem->waveSimulationParametersRevision_;
        waveSimulation_.setCalculationStrategy(
            wavesim::waveCalculationStrategy(
                icosphereItem->waveCalculationStrategyId_));
        waveSimulation_.setCoriolisEnabled(
            icosphereItem->waveCoriolisEnabled_);
    }

    const bool enableWaveUpload =
        icosphereItem->displayedSubdivision_
                < globe::Icosphere::maximumSubdivisionLevel
        || icosphereItem->waveSimulationResourcesRequested_
        || icosphereItem->waveVisualizationActive_
        || icosphereItem->waveSimulationAutoStart_;
    if (waveSimulationMeshRevision_
            != icosphereItem->waveSimulationMeshRevision_
        || waveUploadEnabled_ != enableWaveUpload) {
        waveUploadEnabled_ = enableWaveUpload;
        waveSimulationUpload_ = enableWaveUpload
                                    ? icosphereItem->waveSimulationUpload_
                                    : nullptr;
        waveSimulationMeshRevision_ =
            icosphereItem->waveSimulationMeshRevision_;
        wavePipeline_.reset();
        waveBindings_.reset();
        boundWaveTexture_ = nullptr;
        waveGraphicsCreationFailed_ = false;
        waveGraphicsError_.clear();
        waveSimulation_.setUpload(waveSimulationUpload_,
                                  waveSimulationMeshRevision_);
        waveMaximumSnapshotRevision_ = 0;
        waveMaximumSnapshotValues_.reset();
        if (!icosphereItem->waveSimulationInitialized_) {
            waveSimulation_.resetSource(QVector3D(1.0f, 0.0f, 0.0f),
                                        0.0f,
                                        0.04f);
        }
    }
    if (waveSimulationResetRevision_
        != icosphereItem->waveSimulationResetRevision_) {
        waveSimulationResetRevision_ =
            icosphereItem->waveSimulationResetRevision_;
        reportedWaveCurrentMaximumMeters_ = -1.0f;
        reportedWaveHistoricalMaximumMeters_ = -1.0f;
        if (icosphereItem->waveSimulationUsesSourceBlocks_) {
            waveSimulation_.resetScheduledSources(
                icosphereItem->waveSimulationSources_,
                icosphereItem->waveSimulationSourceSeeds_);
        } else {
            waveSourceDirection_ =
                icosphereItem->waveSimulationSourceDirection_;
            waveSimulation_.resetSource(
                waveSourceDirection_,
                icosphereItem->waveSimulationInitialized_ ? 1.0f : 0.0f,
                0.04f);
        }
    }
    if (waveMaximumSnapshotRevision_
            != icosphereItem->waveMaximumSnapshotRevision_
        || waveMaximumSnapshotValues_
               != icosphereItem->waveMaximumSnapshotValues_) {
        waveMaximumSnapshotRevision_ =
            icosphereItem->waveMaximumSnapshotRevision_;
        waveMaximumSnapshotValues_ =
            icosphereItem->waveMaximumSnapshotValues_;
        waveSimulation_.setMaximumFieldSnapshot(
            waveMaximumSnapshotValues_,
            waveMaximumSnapshotRevision_);
    }
    if (waveResourcesRecreated_) {
        const std::shared_ptr<const std::vector<float>> values =
            icosphereItem->waveResultAvailable_
                ? icosphereItem->waveResultValues_
                : nullptr;
        if (values && !icosphereItem->waveMaximumSnapshotValues_) {
            const std::uint64_t requestRevision =
                std::max<std::uint64_t>(
                    1, icosphereItem->waveResultRequestRevision_);
            waveMaximumSnapshotValues_ = values;
            waveMaximumSnapshotRevision_ = requestRevision;
            waveSimulation_.setMaximumFieldSnapshot(values,
                                                     requestRevision);
            const QPointer<IcosphereItem> guardedItem = icosphereItem;
            QMetaObject::invokeMethod(
                icosphereItem,
                [guardedItem, requestRevision, values] {
                    if (guardedItem) {
                        guardedItem->markWaveResultReadOnlyAfterGpuReset(
                            requestRevision,
                            values);
                    }
                },
                Qt::QueuedConnection);
        }
        waveResourcesRecreated_ = false;
    }
    waveSimulation_.setEndTimeSeconds(
        icosphereItem->waveSimulationEndTimeEnabled_,
        static_cast<double>(icosphereItem->waveSimulationEndTimeSeconds_));
    waveSimulation_.setSnapshotCaptureInterval(
        icosphereItem->waveSnapshotCaptureEnabled_,
        static_cast<std::uint32_t>(
            std::max(0, icosphereItem->waveSnapshotIntervalSeconds_)));
    waveSimulationControlRevision_ =
        icosphereItem->waveSimulationControlRevision_;
    waveSimulation_.setRunning(icosphereItem->waveSimulationRunning_);
    interactionPaused_ = icosphereItem->waveInteractionPaused_;
    waveSimulation_.setInteractionPaused(interactionPaused_);
    waveSimulation_.setDisplayField(
        icosphereItem->waveMaximumDisplay_
            ? wavesim::WaveSimulationGpu::DisplayField::MaximumAbsoluteSurface
            : wavesim::WaveSimulationGpu::DisplayField::CurrentSurface);
    if (waveHoverRequestRevision_
        != icosphereItem->hoverWaveHeightRequestRevision_) {
        waveHoverRequestRevision_ =
            icosphereItem->hoverWaveHeightRequestRevision_;
        const std::uint32_t sampleCell =
            icosphereItem->waveVisualizationActive_
                    && icosphereItem->hoverWaveCell_ >= 0
                ? static_cast<std::uint32_t>(
                      icosphereItem->hoverWaveCell_)
                : wavesim::WaveSimulationGpu::invalidDisplaySampleCell;
        waveSimulation_.requestDisplaySample(
            sampleCell,
            waveHoverRequestRevision_);
    }
    if (waveResultRequestRevision_
            != icosphereItem->waveResultRequestRevision_
        || waveResultReadbackRequested_
               != icosphereItem->waveResultReadbackRequested_) {
        waveResultRequestRevision_ =
            icosphereItem->waveResultRequestRevision_;
        waveResultReadbackRequested_ =
            icosphereItem->waveResultReadbackRequested_;
        if (waveResultReadbackRequested_) {
            waveSimulation_.requestMaximumFieldReadback(
                waveResultRequestRevision_);
        } else {
            waveSimulation_.cancelMaximumFieldReadback();
        }
    }

    if (streamGeneration_ != icosphereItem->streamGeneration_) {
        const bool topologyCanBeReused =
            streamExpectedCells_ == icosphereItem->streamExpectedCells_;
        streamCpuChunks_.clear();
        if (!topologyCanBeReused)
            streamGpuChunks_.clear();
        for (GpuStreamChunk &chunk : streamGpuChunks_)
            chunk.readyGeneration = 0;
        streamGeneration_ = icosphereItem->streamGeneration_;
        streamExpectedCells_ = icosphereItem->streamExpectedCells_;
        streamUploadedCells_ = 0;
        streamReusedIndexChunks_ = 0;
        streamBuildComplete_ = false;
        notifyGpuReady_ = false;
        pendingIndexBuffer_.reset();
        pendingVertexBuffer_.reset();
        indexBuffer_.reset();
        vertexBuffer_.reset();
        indexCount_ = 0;
        pendingIndexCount_ = 0;
        pendingMeshUpload_ = false;
    }
    for (auto &chunk : icosphereItem->pendingRenderChunks_)
        streamCpuChunks_.push_back(std::move(chunk));
    icosphereItem->pendingRenderChunks_.clear();
    streamBuildComplete_ = icosphereItem->streamBuildComplete_;

    if (meshRevision_ != icosphereItem->meshRevision_) {
        vertices_ = icosphereItem->renderVertices_;
        indices_ = icosphereItem->renderIndices_;
        waveDisplayVertices_ = icosphereItem->waveDisplayVertices_;
        waveDisplayIndices_ = icosphereItem->waveDisplayIndices_;
        waveDisplayChildLevelShift_ =
            icosphereItem->waveDisplayChildLevelShift_;
        meshRevision_ = icosphereItem->meshRevision_;
        vertexBufferDirty_ = true;
        waveDisplayBufferDirty_ = true;
        notifyGpuReady_ = false;
    }
    if (selectionRevision_ != icosphereItem->selectionRevision_) {
        selectionVertices_ = icosphereItem->selectionVertices_;
        selectionVertexCount_ = selectionVertices_
                                    ? static_cast<quint32>(selectionVertices_->size())
                                    : 0U;
        selectionRevision_ = icosphereItem->selectionRevision_;
        selectionVertexBufferDirty_ = true;
    }
    if (sourceBlockRevision_ != icosphereItem->sourceBlockRevision_) {
        sourceBlockVertices_ = icosphereItem->sourceBlockVertices_;
        sourceBlockVertexCount_ =
            sourceBlockVertices_
                ? static_cast<quint32>(sourceBlockVertices_->size())
                : 0U;
        sourceBlockRevision_ = icosphereItem->sourceBlockRevision_;
        sourceBlockVertexBufferDirty_ = true;
    }
}

void IcosphereItemRenderer::render(QRhiCommandBuffer *commandBuffer)
{
    QRhiResourceUpdateBatch *updates = rhi_->nextResourceUpdateBatch();

    if (placeholderBufferDirty_) {
        placeholderVertexBuffer_.reset();
        placeholderIndexBuffer_.reset();
        if (!placeholderVertices_.empty() && !placeholderIndices_.empty()) {
            placeholderIndexCount_ =
                static_cast<quint32>(placeholderIndices_.size());
            const quint32 vertexByteSize = static_cast<quint32>(
                placeholderVertices_.size()
                * sizeof(IcosphereItem::RenderVertex));
            const quint32 indexByteSize = static_cast<quint32>(
                placeholderIndices_.size() * sizeof(std::uint32_t));
            placeholderVertexBuffer_.reset(
                rhi_->newBuffer(QRhiBuffer::Immutable,
                                QRhiBuffer::VertexBuffer,
                                vertexByteSize));
            placeholderIndexBuffer_.reset(
                rhi_->newBuffer(QRhiBuffer::Immutable,
                                QRhiBuffer::IndexBuffer,
                                indexByteSize));
            if (placeholderVertexBuffer_->create()
                && placeholderIndexBuffer_->create()) {
                updates->uploadStaticBuffer(placeholderVertexBuffer_.get(),
                                            placeholderVertices_.data());
                updates->uploadStaticBuffer(placeholderIndexBuffer_.get(),
                                            placeholderIndices_.data());
            } else {
                placeholderVertexBuffer_.reset();
                placeholderIndexBuffer_.reset();
                placeholderIndexCount_ = 0;
            }
        }
        placeholderBufferDirty_ = false;
    }

    if (waveDisplayBufferDirty_) {
        waveDisplayVertexBuffer_.reset();
        waveDisplayIndexBuffer_.reset();
        waveDisplayIndexCount_ = 0;
        if (waveDisplayVertices_ && !waveDisplayVertices_->empty()
            && waveDisplayIndices_ && !waveDisplayIndices_->empty()) {
            const std::size_t vertexBytes =
                waveDisplayVertices_->size()
                * sizeof(IcosphereItem::RenderVertex);
            const std::size_t indexBytes =
                waveDisplayIndices_->size() * sizeof(std::uint32_t);
            if (vertexBytes <= std::numeric_limits<quint32>::max()
                && indexBytes <= std::numeric_limits<quint32>::max()) {
                waveDisplayVertexBuffer_.reset(
                    rhi_->newBuffer(QRhiBuffer::Static,
                                    QRhiBuffer::VertexBuffer,
                                    static_cast<quint32>(vertexBytes)));
                waveDisplayIndexBuffer_.reset(
                    rhi_->newBuffer(QRhiBuffer::Static,
                                    QRhiBuffer::IndexBuffer,
                                    static_cast<quint32>(indexBytes)));
                if (waveDisplayVertexBuffer_
                    && waveDisplayIndexBuffer_
                    && waveDisplayVertexBuffer_->create()
                    && waveDisplayIndexBuffer_->create()) {
                    updates->uploadStaticBuffer(
                        waveDisplayVertexBuffer_.get(),
                        waveDisplayVertices_->data());
                    updates->uploadStaticBuffer(
                        waveDisplayIndexBuffer_.get(),
                        waveDisplayIndices_->data());
                    waveDisplayIndexCount_ = static_cast<quint32>(
                        waveDisplayIndices_->size());
                } else {
                    waveDisplayVertexBuffer_.reset();
                    waveDisplayIndexBuffer_.reset();
                }
            }
        }
        waveDisplayBufferDirty_ = false;
    }

    if (!streamCpuChunks_.empty()) {
        const std::shared_ptr<IcosphereItem::RenderChunk> chunk =
            streamCpuChunks_.front();
        const std::size_t ordinal = static_cast<std::size_t>(chunk->ordinal);
        if (streamGpuChunks_.size() <= ordinal)
            streamGpuChunks_.resize(ordinal + 1U);
        GpuStreamChunk &gpuChunk = streamGpuChunks_[ordinal];
        const quint32 vertexByteSize = static_cast<quint32>(
            chunk->vertices.size() * sizeof(IcosphereItem::RenderVertex));
        const quint32 indexByteSize = static_cast<quint32>(
            chunk->indices.size() * sizeof(std::uint32_t));
        bool uploadIndices = false;

        if (!gpuChunk.vertexBuffer
            || gpuChunk.vertexByteSize != vertexByteSize) {
            gpuChunk.vertexBuffer.reset(
                rhi_->newBuffer(QRhiBuffer::Static,
                                QRhiBuffer::VertexBuffer,
                                vertexByteSize));
            if (!gpuChunk.vertexBuffer->create())
                gpuChunk.vertexBuffer.reset();
            gpuChunk.vertexByteSize = vertexByteSize;
        }
        if (!gpuChunk.indexBuffer
            || gpuChunk.indexCount != chunk->indices.size()) {
            gpuChunk.indexBuffer.reset(
                rhi_->newBuffer(QRhiBuffer::Static,
                                QRhiBuffer::IndexBuffer,
                                indexByteSize));
            if (!gpuChunk.indexBuffer->create())
                gpuChunk.indexBuffer.reset();
            gpuChunk.indexCount =
                static_cast<quint32>(chunk->indices.size());
            uploadIndices = true;
        }

        if (gpuChunk.vertexBuffer && gpuChunk.indexBuffer) {
            updates->uploadStaticBuffer(gpuChunk.vertexBuffer.get(),
                                        chunk->vertices.data());
            if (uploadIndices) {
                updates->uploadStaticBuffer(gpuChunk.indexBuffer.get(),
                                            chunk->indices.data());
            } else {
                ++streamReusedIndexChunks_;
            }
            gpuChunk.readyGeneration = streamGeneration_;
            gpuChunk.firstCell = static_cast<quint32>(chunk->firstCell);
            streamUploadedCells_ += chunk->cellCount;
            const qreal progress =
                0.70
                + 0.30
                      * static_cast<qreal>(streamUploadedCells_)
                      / static_cast<qreal>(
                          std::max<std::uint64_t>(1, streamExpectedCells_));
            const QPointer<IcosphereItem> item = item_;
            QMetaObject::invokeMethod(
                item_,
                [item, progress]() {
                    if (item) {
                        item->setGpuUploadProgress(progress);
                        item->update();
                    }
                },
                Qt::QueuedConnection);
        } else {
            const QPointer<IcosphereItem> item = item_;
            QMetaObject::invokeMethod(
                item_,
                [item]() {
                    if (item) {
                        item->fallbackFromLevelEleven(
                            QCoreApplication::translate(
                                "IcosphereItem",
                                "Видеокарта отклонила буфер порции"));
                    }
                },
                Qt::QueuedConnection);
        }
        streamCpuChunks_.pop_front();
    }

    if (streamBuildComplete_
        && streamUploadedCells_ >= streamExpectedCells_
        && streamCpuChunks_.empty()
        && streamReadyNotifiedGeneration_ != streamGeneration_) {
        notifyGpuReady_ = true;
        streamReadyNotifiedGeneration_ = streamGeneration_;
        qInfo().noquote()
            << "Icosphere streamed Vulkan mesh ready: chunks"
            << streamGpuChunks_.size()
            << ", reused index chunks" << streamReusedIndexChunks_;
    }

    if (vertexBufferDirty_) {
        pendingVertexBuffer_.reset();
        pendingIndexBuffer_.reset();
        pendingTotalVertexBytes_ = 0;
        pendingTotalIndexBytes_ = 0;
        pendingVertexUploadBytes_ = 0;
        pendingIndexUploadBytes_ = 0;
        pendingIndexCount_ = 0;
        pendingRevealDurationMs_ = 0;
        pendingRevealTimer_.invalidate();
        pendingMeshUpload_ = false;
        pendingDataUploadComplete_ = false;
        if (vertices_ && !vertices_->empty() && indices_ && !indices_->empty()) {
            const quint32 vertexByteSize = static_cast<quint32>(
                vertices_->size() * sizeof(IcosphereItem::RenderVertex));
            const quint32 indexByteSize = static_cast<quint32>(
                indices_->size() * sizeof(std::uint32_t));
            pendingTotalVertexBytes_ = vertexByteSize;
            pendingTotalIndexBytes_ = indexByteSize;
            constexpr quint64 revealTrianglesPerSecond = 4'000'000ULL;
            const quint64 triangleCount = indices_->size() / 3ULL;
            const qint64 calculatedDuration = static_cast<qint64>(
                (triangleCount * 1000ULL + revealTrianglesPerSecond - 1ULL)
                / revealTrianglesPerSecond);
            pendingRevealDurationMs_ =
                std::clamp<qint64>(calculatedDuration, 4000, 20000);
            pendingVertexBuffer_.reset(rhi_->newBuffer(QRhiBuffer::Static,
                                                       QRhiBuffer::VertexBuffer,
                                                       vertexByteSize));
            pendingIndexBuffer_.reset(rhi_->newBuffer(QRhiBuffer::Static,
                                                      QRhiBuffer::IndexBuffer,
                                                      indexByteSize));
            if (pendingVertexBuffer_->create() && pendingIndexBuffer_->create()) {
                pendingMeshUpload_ = true;
                qInfo().noquote() << "Icosphere progressive Vulkan upload started: bytes"
                                  << vertexByteSize + indexByteSize
                                  << ", reveal ms" << pendingRevealDurationMs_;
            } else {
                pendingVertexBuffer_.reset();
                pendingIndexBuffer_.reset();
                vertices_.reset();
                indices_.reset();
                notifyGpuReady_ = false;
                const QPointer<IcosphereItem> item = item_;
                QMetaObject::invokeMethod(item_,
                                          [item]() {
                                              if (item) {
                                                  item->fallbackFromLevelEleven(
                                                      QCoreApplication::translate(
                                                          "IcosphereItem",
                                                          "видеокарта отклонила большой буфер"));
                                              }
                                          },
                                           Qt::QueuedConnection);
            }
        }
        vertexBufferDirty_ = false;
    }

    if (pendingMeshUpload_) {
        constexpr quint32 vertexChunkBytes = 8U * 1024U * 1024U;
        constexpr quint32 indexChunkBytes = 3U * 512U * 1024U
                                             * sizeof(std::uint32_t);

        if (!pendingDataUploadComplete_ && vertices_ && indices_
            && pendingVertexUploadBytes_ < pendingTotalVertexBytes_) {
            const quint32 byteCount =
                std::min(vertexChunkBytes,
                         pendingTotalVertexBytes_ - pendingVertexUploadBytes_);
            const auto *source =
                reinterpret_cast<const std::uint8_t *>(vertices_->data())
                + pendingVertexUploadBytes_;
            updates->uploadStaticBuffer(pendingVertexBuffer_.get(),
                                        pendingVertexUploadBytes_,
                                        byteCount,
                                        source);
            pendingVertexUploadBytes_ += byteCount;
        }
        if (pendingVertexUploadBytes_ == pendingTotalVertexBytes_
            && !pendingRevealTimer_.isValid()) {
            pendingRevealTimer_.start();
        }
        if (!pendingDataUploadComplete_ && vertices_ && indices_
            && pendingVertexUploadBytes_ == pendingTotalVertexBytes_
            && pendingIndexUploadBytes_ < pendingTotalIndexBytes_) {
            const quint32 byteCount =
                std::min(indexChunkBytes,
                         pendingTotalIndexBytes_ - pendingIndexUploadBytes_);
            const auto *source =
                reinterpret_cast<const std::uint8_t *>(indices_->data())
                + pendingIndexUploadBytes_;
            updates->uploadStaticBuffer(pendingIndexBuffer_.get(),
                                        pendingIndexUploadBytes_,
                                        byteCount,
                                        source);
            pendingIndexUploadBytes_ += byteCount;
        }

        if (pendingVertexUploadBytes_ == pendingTotalVertexBytes_
            && pendingIndexUploadBytes_ == pendingTotalIndexBytes_
            && !pendingDataUploadComplete_) {
            pendingDataUploadComplete_ = true;
            vertices_.reset();
            indices_.reset();
        }

        const quint32 totalIndexCount =
            pendingTotalIndexBytes_ / sizeof(std::uint32_t);
        const quint32 uploadedIndexCount =
            pendingIndexUploadBytes_ / sizeof(std::uint32_t);
        if (pendingRevealTimer_.isValid() && totalIndexCount > 0) {
            const qreal revealFraction = std::clamp(
                static_cast<qreal>(pendingRevealTimer_.elapsed())
                    / static_cast<qreal>(pendingRevealDurationMs_),
                0.0,
                1.0);
            quint32 desiredVisibleIndexCount = static_cast<quint32>(
                static_cast<qreal>(totalIndexCount) * revealFraction);
            desiredVisibleIndexCount -= desiredVisibleIndexCount % 3U;
            pendingIndexCount_ =
                std::min(uploadedIndexCount, desiredVisibleIndexCount);
        }

        const qreal progress = totalIndexCount > 0
                                   ? static_cast<qreal>(pendingIndexCount_)
                                         / static_cast<qreal>(totalIndexCount)
                                   : 0.0;
        const QPointer<IcosphereItem> item = item_;
        QMetaObject::invokeMethod(
            item_,
            [item, progress]() {
                if (item) {
                    item->setGpuUploadProgress(progress);
                    item->update();
                }
            },
            Qt::QueuedConnection);

        if (pendingDataUploadComplete_
            && pendingIndexCount_ == totalIndexCount) {
            const qint64 revealElapsedMs = pendingRevealTimer_.elapsed();
            vertexBuffer_ = std::move(pendingVertexBuffer_);
            indexBuffer_ = std::move(pendingIndexBuffer_);
            indexCount_ = pendingIndexCount_;
            pendingIndexCount_ = 0;
            pendingMeshUpload_ = false;
            pendingRevealTimer_.invalidate();
            notifyGpuReady_ = true;
            qInfo().noquote() << "Icosphere progressive Vulkan upload complete: bytes"
                              << pendingTotalVertexBytes_ + pendingTotalIndexBytes_
                              << ", reveal ms" << revealElapsedMs;
        }
    }

    if (graticuleVertexBufferDirty_) {
        graticuleVertexBuffer_.reset();
        if (!graticuleVertices_.empty()) {
            const quint32 byteSize = static_cast<quint32>(
                graticuleVertices_.size() * sizeof(IcosphereItem::RenderVertex));
            graticuleVertexBuffer_.reset(rhi_->newBuffer(QRhiBuffer::Immutable,
                                                         QRhiBuffer::VertexBuffer,
                                                         byteSize));
            if (graticuleVertexBuffer_->create()) {
                updates->uploadStaticBuffer(graticuleVertexBuffer_.get(),
                                            graticuleVertices_.data());
            } else {
                qWarning().noquote() << "Icosphere geographic grid buffer creation failed";
                graticuleVertexBuffer_.reset();
            }
        }
        graticuleVertexBufferDirty_ = false;
    }

    if (selectionVertexBufferDirty_) {
        selectionVertexBuffer_.reset();
        if (selectionVertices_ && !selectionVertices_->empty()) {
            const quint32 byteSize = static_cast<quint32>(selectionVertices_->size()
                                                          * sizeof(IcosphereItem::RenderVertex));
            selectionVertexBuffer_.reset(rhi_->newBuffer(QRhiBuffer::Immutable,
                                                         QRhiBuffer::VertexBuffer,
                                                         byteSize));
            selectionVertexBuffer_->create();
            updates->uploadStaticBuffer(selectionVertexBuffer_.get(),
                                        selectionVertices_->data());
        }
        selectionVertices_.reset();
        selectionVertexBufferDirty_ = false;
    }

    if (sourceBlockVertexBufferDirty_) {
        sourceBlockVertexBuffer_.reset();
        if (sourceBlockVertices_ && !sourceBlockVertices_->empty()) {
            const quint32 byteSize = static_cast<quint32>(
                sourceBlockVertices_->size()
                * sizeof(IcosphereItem::RenderVertex));
            sourceBlockVertexBuffer_.reset(
                rhi_->newBuffer(QRhiBuffer::Immutable,
                                QRhiBuffer::VertexBuffer,
                                byteSize));
            if (sourceBlockVertexBuffer_->create()) {
                updates->uploadStaticBuffer(sourceBlockVertexBuffer_.get(),
                                            sourceBlockVertices_->data());
            } else {
                sourceBlockVertexBuffer_.reset();
                sourceBlockVertexCount_ = 0;
            }
        }
        sourceBlockVertices_.reset();
        sourceBlockVertexBufferDirty_ = false;
    }

    const QSize outputSize = renderTarget()->pixelSize();
    const float aspect = outputSize.height() > 0
                             ? static_cast<float>(outputSize.width()) / outputSize.height()
                             : 1.0f;
    QMatrix4x4 mvp = rhi_->clipSpaceCorrMatrix();
    mvp.perspective(42.0f, aspect, nearPlane, 100.0f);
    mvp.translate(0.0f, 0.0f, -cameraDistanceForZoom(zoom_));
    mvp.scale(-1.0f, 1.0f, 1.0f);
    mvp.rotate(orientation_);
    std::array<float, 24> uniformData{};
    std::copy_n(mvp.constData(), 16, uniformData.begin());
    uniformData[16] = std::clamp(0.035f + (zoom_ - 0.5f) * 0.07f,
                                 0.035f,
                                 0.20f);
    uniformData[17] = 0.56f;
    uniformData[18] = waveVisualizationEnabled_ ? 1.0f : 0.0f;
    uniformData[19] = 20.0f;
    const bool coarseWaveDisplayReady =
        waveDisplayVertexBuffer_ && waveDisplayIndexBuffer_
        && waveDisplayIndexCount_ > 0;
    uniformData[20] = coarseWaveDisplayReady
                          ? static_cast<float>(waveDisplayChildLevelShift_)
                          : 0.0f;
    updates->updateDynamicBuffer(uniformBuffer_.get(),
                                 0,
                                 static_cast<quint32>(uniformData.size() * sizeof(float)),
                                 uniformData.data());

    if (waveSimulation_.cellCount() > 0U) {
        waveSimulation_.recordBeforeGraphics(commandBuffer, updates);
        updates = nullptr;
        if (waveSimulation_.displayTexture()
            && waveSimulation_.displaySampler()) {
            createWavePipeline();
        }
    } else {
        commandBuffer->resourceUpdate(updates);
        updates = nullptr;
    }

    const bool waveReady = waveSimulation_.cellCount() > 0U
                           && waveSimulation_.ready()
                           && !waveGraphicsCreationFailed_;
    const bool waveRunning = waveSimulation_.running();
    const double waveTime = waveSimulation_.timeSeconds();
    const QString waveError = waveSimulation_.cellCount() > 0U
                                  ? localization::backendError(
                                        !waveSimulation_.errorString().isEmpty()
                                            ? waveSimulation_.errorString()
                                            : waveGraphicsError_)
                                  : QString();
    const bool waveStatisticsReady = waveSimulation_.fieldStatisticsReady();
    const float waveCurrentMaximum =
        waveStatisticsReady
            ? waveSimulation_.observedMaximumMeters(
                  wavesim::WaveSimulationGpu::DisplayField::CurrentSurface)
            : 0.0f;
    const float waveHistoricalMaximum =
        waveStatisticsReady
            ? waveSimulation_.observedMaximumMeters(
                  wavesim::WaveSimulationGpu::DisplayField::MaximumAbsoluteSurface)
            : 0.0f;
    const bool waveHoverSampleReady =
        waveSimulation_.displaySampleReady();
    const std::uint64_t waveHoverSampleRevision =
        waveHoverSampleReady
            ? waveSimulation_.displaySampleRevision()
            : 0;
    const std::uint32_t waveHoverSampleCell =
        waveHoverSampleReady
            ? waveSimulation_.displaySampleCell()
            : wavesim::WaveSimulationGpu::invalidDisplaySampleCell;
    const wavesim::WaveSimulationGpu::DisplayField waveHoverSampleField =
        waveSimulation_.displaySampleField();
    const float waveHoverSampleMeters =
        waveHoverSampleReady
            ? waveSimulation_.displaySampleMeters()
            : 0.0f;
    const std::optional<wavesim::WaveSimulationGpu::MaximumFieldReadback>
        waveResultReadback = item_
                                 ? waveSimulation_.takeMaximumFieldReadback()
                                 : std::nullopt;
    const bool waveResultReadbackReady = waveResultReadback.has_value();
    const std::vector<wavesim::WaveSimulationGpu::MareographSample>
        mareographSamples = item_
                               ? waveSimulation_.takeMareographSamples()
                               : std::vector<wavesim::WaveSimulationGpu::MareographSample>{};
    const bool mareographSamplesReady = !mareographSamples.empty();
    std::vector<wavesim::WaveSimulationGpu::FieldSnapshot> fieldSnapshots =
        item_ ? waveSimulation_.takeFieldSnapshots()
              : std::vector<wavesim::WaveSimulationGpu::FieldSnapshot>{};
    const bool fieldSnapshotsReady = !fieldSnapshots.empty();
    const auto statisticChanged = [](float current, float reported) {
        return std::abs(current - reported)
               > std::max(1.0e-9f, std::abs(reported) * 0.001f);
    };
    const auto displaySampleChanged = [](float current, float reported) {
        return std::abs(current - reported)
               > std::max(1.0e-9f, std::abs(reported) * 1.0e-6f);
    };
    const bool waveStatisticsChanged =
        statisticChanged(waveCurrentMaximum,
                         reportedWaveCurrentMaximumMeters_)
        || statisticChanged(waveHistoricalMaximum,
                            reportedWaveHistoricalMaximumMeters_);
    const bool waveHoverSampleChanged =
        waveHoverSampleReady
        && (waveHoverSampleRevision
                != reportedWaveHoverSampleRevision_
            || waveHoverSampleCell != reportedWaveHoverSampleCell_
            || waveHoverSampleField != reportedWaveHoverSampleField_
            || displaySampleChanged(waveHoverSampleMeters,
                                    reportedWaveHoverSampleMeters_));
    if (!waveStatusTimer_.isValid())
        waveStatusTimer_.start();
    const bool waveStatusChanged = waveReady != reportedWaveReady_
                                   || waveError != reportedWaveError_
                                   || waveRunning != reportedWaveRunning_
                                   || waveStatisticsChanged
                                   || waveHoverSampleChanged;
    const bool waveTimeReportDue =
        std::abs(waveTime - reportedWaveTimeSeconds_) >= 0.001
        && waveStatusTimer_.elapsed() >= 100;
    const bool reportWaveStatus = waveStatusChanged || waveTimeReportDue;
    const bool requestNextWaveFrame =
        (waveReady
         && ((waveRunning && !interactionPaused_)
             || waveSimulation_.statisticsRefreshPending()
             || waveSimulation_.displaySampleRefreshPending()))
        || waveSimulation_.maximumFieldReadbackPending()
        || waveSimulation_.mareographReadbackPending()
        || waveSimulation_.fieldSnapshotReadbackPending()
        || waveSimulation_.maximumFieldSnapshotUploadPending();
    if ((reportWaveStatus || waveResultReadbackReady
         || mareographSamplesReady
         || fieldSnapshotsReady
         || requestNextWaveFrame)
        && item_) {
        if (reportWaveStatus) {
            reportedWaveReady_ = waveReady;
            reportedWaveRunning_ = waveRunning;
            reportedWaveTimeSeconds_ = waveTime;
            reportedWaveCurrentMaximumMeters_ = waveCurrentMaximum;
            reportedWaveHistoricalMaximumMeters_ = waveHistoricalMaximum;
            if (waveHoverSampleChanged) {
                reportedWaveHoverSampleRevision_ =
                    waveHoverSampleRevision;
                reportedWaveHoverSampleCell_ = waveHoverSampleCell;
                reportedWaveHoverSampleField_ = waveHoverSampleField;
                reportedWaveHoverSampleMeters_ = waveHoverSampleMeters;
            }
            reportedWaveError_ = waveError;
            waveStatusTimer_.restart();
        }
        const QPointer<IcosphereItem> item = item_;
        const std::uint64_t revision = waveSimulationMeshRevision_;
        const std::uint64_t resetRevision = waveSimulationResetRevision_;
        const std::uint64_t controlRevision =
            waveSimulationControlRevision_;
        QMetaObject::invokeMethod(
            item_,
            [item,
             revision,
             resetRevision,
             controlRevision,
             reportWaveStatus,
             requestNextWaveFrame,
             waveReady,
             waveRunning,
             waveTime,
             waveCurrentMaximum,
             waveHistoricalMaximum,
             waveHoverSampleChanged,
             waveHoverSampleRevision,
             waveHoverSampleCell,
             waveHoverSampleField,
             waveHoverSampleMeters,
             waveResultReadbackReady,
             waveResultReadback,
              mareographSamplesReady,
              mareographSamples,
              fieldSnapshotsReady,
              fieldSnapshots = std::move(fieldSnapshots),
              waveError]() mutable {
                if (!item || item->waveSimulationMeshRevision_ != revision
                    || item->waveSimulationResetRevision_ != resetRevision) {
                    return;
                }
                if (reportWaveStatus) {
                    item->updateWaveSimulationFromRenderer(waveReady,
                                                           waveRunning,
                                                           controlRevision,
                                                           waveTime,
                                                           waveError,
                                                           waveCurrentMaximum,
                                                           waveHistoricalMaximum);
                }
                if (waveHoverSampleChanged) {
                    item->updateHoverWaveHeightFromRenderer(
                        waveHoverSampleRevision,
                        static_cast<int>(waveHoverSampleCell),
                        waveHoverSampleField,
                        waveHoverSampleMeters);
                }
                if (waveResultReadbackReady && waveResultReadback) {
                    item->updateWaveResultFromRenderer(
                        *waveResultReadback);
                }
                if (mareographSamplesReady) {
                    item->updateMareographWaveReadingsFromRenderer(
                        mareographSamples);
                }
                if (fieldSnapshotsReady) {
                    item->updateWaveSnapshotsFromRenderer(
                        std::move(fieldSnapshots));
                }
                if (requestNextWaveFrame)
                    item->update();
            },
            Qt::QueuedConnection);
    }

    const bool hasStreamChunk = std::any_of(
        streamGpuChunks_.begin(),
        streamGpuChunks_.end(),
        [this](const GpuStreamChunk &chunk) {
            return chunk.readyGeneration == streamGeneration_
                   && chunk.vertexBuffer && chunk.indexBuffer
                   && chunk.indexCount > 0;
        });

    commandBuffer->beginPass(renderTarget(),
                             QColor::fromRgb(2, 8, 18),
                             {1.0f, 0},
                             nullptr);

    if (pipeline_
        && ((placeholderVertexBuffer_ && placeholderIndexBuffer_)
            || (vertexBuffer_ && indexBuffer_)
            || (pendingVertexBuffer_ && pendingIndexBuffer_
                && pendingIndexCount_ > 0)
            || hasStreamChunk)) {
        commandBuffer->setViewport(QRhiViewport(0,
                                                0,
                                                static_cast<float>(outputSize.width()),
                                                static_cast<float>(outputSize.height())));
        const bool drawWaveField = waveVisualizationEnabled_ && waveReady
                                   && wavePipeline_ && waveBindings_;
        const auto bindTerrainPipeline = [this,
                                          commandBuffer,
                                          drawWaveField]() {
            commandBuffer->setGraphicsPipeline(
                drawWaveField ? wavePipeline_.get() : pipeline_.get());
            commandBuffer->setShaderResources(
                drawWaveField ? waveBindings_.get() : bindings_.get());
        };
        if (drawWaveField && coarseWaveDisplayReady) {
            bindTerrainPipeline();
            const QRhiCommandBuffer::VertexInput waveDisplayBinding(
                waveDisplayVertexBuffer_.get(), 0);
            commandBuffer->setVertexInput(0,
                                          1,
                                          &waveDisplayBinding,
                                          waveDisplayIndexBuffer_.get(),
                                          0,
                                          QRhiCommandBuffer::IndexUInt32);
            commandBuffer->drawIndexed(waveDisplayIndexCount_);
        } else if (vertexBuffer_ && indexBuffer_ && indexCount_ > 0) {
            bindTerrainPipeline();
            const QRhiCommandBuffer::VertexInput binding(vertexBuffer_.get(), 0);
            commandBuffer->setVertexInput(0,
                                          1,
                                          &binding,
                                          indexBuffer_.get(),
                                          0,
                                          QRhiCommandBuffer::IndexUInt32);
            commandBuffer->drawIndexed(indexCount_);
        } else if (placeholderVertexBuffer_ && placeholderIndexBuffer_
                   && placeholderIndexCount_ > 0) {
            commandBuffer->setGraphicsPipeline(pipeline_.get());
            commandBuffer->setShaderResources(bindings_.get());
            const QRhiCommandBuffer::VertexInput placeholderBinding(
                placeholderVertexBuffer_.get(), 0);
            commandBuffer->setVertexInput(0,
                                          1,
                                          &placeholderBinding,
                                          placeholderIndexBuffer_.get(),
                                          0,
                                          QRhiCommandBuffer::IndexUInt32);
            commandBuffer->drawIndexed(placeholderIndexCount_);
        }
        if (!(drawWaveField && coarseWaveDisplayReady)
            && pendingVertexBuffer_ && pendingIndexBuffer_
            && pendingIndexCount_ > 0) {
            bindTerrainPipeline();
            const QRhiCommandBuffer::VertexInput pendingBinding(
                pendingVertexBuffer_.get(), 0);
            commandBuffer->setVertexInput(0,
                                          1,
                                          &pendingBinding,
                                          pendingIndexBuffer_.get(),
                                          0,
                                          QRhiCommandBuffer::IndexUInt32);
            commandBuffer->drawIndexed(pendingIndexCount_);
        }
        if (!(drawWaveField && coarseWaveDisplayReady) && hasStreamChunk)
            bindTerrainPipeline();
        for (const GpuStreamChunk &chunk : streamGpuChunks_) {
            if (drawWaveField && coarseWaveDisplayReady)
                break;
            if (chunk.readyGeneration != streamGeneration_
                || !chunk.vertexBuffer || !chunk.indexBuffer
                || chunk.indexCount == 0) {
                continue;
            }
            const QRhiCommandBuffer::VertexInput chunkBinding(
                chunk.vertexBuffer.get(), 0);
            commandBuffer->setVertexInput(0,
                                          1,
                                          &chunkBinding,
                                          chunk.indexBuffer.get(),
                                          0,
                                          QRhiCommandBuffer::IndexUInt32);
            commandBuffer->drawIndexed(chunk.indexCount,
                                       1,
                                       0,
                                       0,
                                       chunk.firstCell);
        }
        if (!pendingMeshUpload_
            && !drawWaveField
            && gridMode_ == IcosphereItem::PolygonGrid
            && gridPipeline_ && zoom_ >= 1.6f) {
            commandBuffer->setGraphicsPipeline(gridPipeline_.get());
            commandBuffer->setShaderResources();
            if (hasStreamChunk) {
                for (const GpuStreamChunk &chunk : streamGpuChunks_) {
                    if (chunk.readyGeneration != streamGeneration_
                        || !chunk.vertexBuffer || !chunk.indexBuffer
                        || chunk.indexCount == 0) {
                        continue;
                    }
                    const QRhiCommandBuffer::VertexInput chunkBinding(
                        chunk.vertexBuffer.get(), 0);
                    commandBuffer->setVertexInput(0,
                                                  1,
                                                  &chunkBinding,
                                                  chunk.indexBuffer.get(),
                                                  0,
                                                  QRhiCommandBuffer::IndexUInt32);
                    commandBuffer->drawIndexed(chunk.indexCount);
                }
            } else {
                commandBuffer->drawIndexed(indexCount_);
            }
        } else if (gridMode_ == IcosphereItem::GeographicGrid
                   && graticulePipeline_ && graticuleVertexBuffer_) {
            commandBuffer->setGraphicsPipeline(graticulePipeline_.get());
            commandBuffer->setShaderResources();
            const QRhiCommandBuffer::VertexInput graticuleBinding(
                graticuleVertexBuffer_.get(), 0);
            commandBuffer->setVertexInput(0, 1, &graticuleBinding);
            commandBuffer->draw(static_cast<quint32>(graticuleVertices_.size()));
        }
        if (selectionVertexBuffer_ && selectionVertexCount_ > 0) {
            commandBuffer->setGraphicsPipeline(selectionPipeline_
                                                   ? selectionPipeline_.get()
                                                   : pipeline_.get());
            commandBuffer->setShaderResources();
            const QRhiCommandBuffer::VertexInput selectionBinding(selectionVertexBuffer_.get(), 0);
            commandBuffer->setVertexInput(0, 1, &selectionBinding);
            commandBuffer->draw(selectionVertexCount_);
        }
        if (sourceBlockPipeline_ && sourceBlockVertexBuffer_
            && sourceBlockVertexCount_ > 0) {
            commandBuffer->setGraphicsPipeline(sourceBlockPipeline_.get());
            commandBuffer->setShaderResources();
            const QRhiCommandBuffer::VertexInput sourceBlockBinding(
                sourceBlockVertexBuffer_.get(), 0);
            commandBuffer->setVertexInput(0, 1, &sourceBlockBinding);
            commandBuffer->draw(sourceBlockVertexCount_);
        }
    }

    commandBuffer->endPass();

    if (notifyGpuReady_ && item_) {
        notifyGpuReady_ = false;
        const QPointer<IcosphereItem> item = item_;
        QMetaObject::invokeMethod(item_,
                                  [item]() {
                                      if (item)
                                          item->finishGpuUpload();
                                  },
                                  Qt::QueuedConnection);
    }
}
