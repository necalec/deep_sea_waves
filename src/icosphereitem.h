#pragma once

#include "blockfile.h"
#include "icosphere.h"
#include "sensorfile.h"
#include "waveabsfile.h"
#include "wavesimulationgpu.h"
#include "wavesimulationlifecycle.h"
#include "wavesimulationpreparation.h"

#include <QElapsedTimer>
#include <QFutureWatcher>
#include <QPointF>
#include <QQuaternion>
#include <QQuickRhiItem>
#include <QSemaphore>
#include <QString>
#include <QUrl>
#include <QVariantList>
#include <QVariantMap>
#include <QVector3D>

#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

class IcosphereItemRenderer;

class IcosphereItem : public QQuickRhiItem
{
    Q_OBJECT
    Q_PROPERTY(int subdivision READ subdivision WRITE setSubdivision NOTIFY subdivisionChanged)
    Q_PROPERTY(float pitch READ pitch WRITE setPitch NOTIFY pitchChanged)
    Q_PROPERTY(float yaw READ yaw WRITE setYaw NOTIFY yawChanged)
    Q_PROPERTY(float zoom READ zoom WRITE setZoom NOTIFY zoomChanged)
    Q_PROPERTY(quint64 viewRevision READ viewRevision NOTIFY viewRevisionChanged)
    Q_PROPERTY(int cellCount READ cellCount NOTIFY meshChanged)
    Q_PROPERTY(int meshVertexCount READ meshVertexCount NOTIFY meshChanged)
    Q_PROPERTY(bool meshClosed READ meshClosed NOTIFY meshChanged)
    Q_PROPERTY(float minimumDepth READ minimumDepth NOTIFY meshChanged)
    Q_PROPERTY(float maximumDepth READ maximumDepth NOTIFY meshChanged)
    Q_PROPERTY(float maximumElevation READ maximumElevation NOTIFY meshChanged)
    Q_PROPERTY(int landCellCount READ landCellCount NOTIFY meshChanged)
    Q_PROPERTY(int selectedCell READ selectedCell NOTIFY selectionChanged)
    Q_PROPERTY(bool selectedCellIsLand READ selectedCellIsLand NOTIFY selectionChanged)
    Q_PROPERTY(float selectedCellDepth READ selectedCellDepth NOTIFY selectionChanged)
    Q_PROPERTY(float selectedCellElevation READ selectedCellElevation NOTIFY selectionChanged)
    Q_PROPERTY(double selectedLatitude READ selectedLatitude NOTIFY selectionChanged)
    Q_PROPERTY(double selectedLongitude READ selectedLongitude NOTIFY selectionChanged)
    Q_PROPERTY(QString selectedNeighbourIds READ selectedNeighbourIds NOTIFY selectionChanged)
    Q_PROPERTY(bool loading READ loading NOTIFY loadingChanged)
    Q_PROPERTY(bool refining READ refining NOTIFY refiningChanged)
    Q_PROPERTY(QString loadingMessage READ loadingMessage NOTIFY loadingChanged)
    Q_PROPERTY(qreal loadingProgress READ loadingProgress NOTIFY loadingProgressChanged)
    Q_PROPERTY(QString buildTimingSummary READ buildTimingSummary NOTIFY buildTimingChanged)
    Q_PROPERTY(bool lastBuildReusedTopology READ lastBuildReusedTopology NOTIFY buildTimingChanged)
    Q_PROPERTY(int displayedSubdivision READ displayedSubdivision NOTIFY meshChanged)
    Q_PROPERTY(int buildingSubdivision READ buildingSubdivision NOTIFY loadingChanged)
    Q_PROPERTY(QString terrainName READ terrainName NOTIFY terrainChanged)
    Q_PROPERTY(bool proceduralTerrain READ proceduralTerrain NOTIFY terrainChanged)
    Q_PROPERTY(GridMode gridMode READ gridMode WRITE setGridMode NOTIFY gridModeChanged)
    Q_PROPERTY(bool hoverCoordinateValid READ hoverCoordinateValid NOTIFY hoverCoordinateChanged)
    Q_PROPERTY(double hoverLatitude READ hoverLatitude NOTIFY hoverCoordinateChanged)
    Q_PROPERTY(double hoverLongitude READ hoverLongitude NOTIFY hoverCoordinateChanged)
    Q_PROPERTY(bool hoverWaveHeightValid READ hoverWaveHeightValid NOTIFY hoverWaveHeightChanged)
    Q_PROPERTY(double hoverWaveHeightMeters READ hoverWaveHeightMeters NOTIFY hoverWaveHeightChanged)
    Q_PROPERTY(double pendingMareographLatitude READ pendingMareographLatitude NOTIFY pendingMareographCoordinateChanged)
    Q_PROPERTY(double pendingMareographLongitude READ pendingMareographLongitude NOTIFY pendingMareographCoordinateChanged)
    Q_PROPERTY(QVariantList mareographs READ mareographs NOTIFY mareographsChanged)
    Q_PROPERTY(int mareographCount READ mareographCount NOTIFY mareographsChanged)
    Q_PROPERTY(bool hasMareographs READ hasMareographs NOTIFY mareographsChanged)
    Q_PROPERTY(bool hasMareographFile READ hasMareographFile NOTIFY mareographFileChanged)
    Q_PROPERTY(QString mareographFileName READ mareographFileName NOTIFY mareographFileChanged)
    Q_PROPERTY(QVariantList mareographWaveReadings READ mareographWaveReadings NOTIFY mareographWaveReadingsChanged)
    Q_PROPERTY(QVariantList sourceBlocks READ sourceBlocks NOTIFY sourceBlocksChanged)
    Q_PROPERTY(int sourceBlockCount READ sourceBlockCount NOTIFY sourceBlocksChanged)
    Q_PROPERTY(bool hasSourceBlockFile READ hasSourceBlockFile NOTIFY sourceBlockFileChanged)
    Q_PROPERTY(QString sourceBlockFileName READ sourceBlockFileName NOTIFY sourceBlockFileChanged)
    Q_PROPERTY(bool sourceBlocksDirty READ sourceBlocksDirty NOTIFY sourceBlocksDirtyChanged)
    Q_PROPERTY(int activeSourceBlock READ activeSourceBlock WRITE setActiveSourceBlock NOTIFY activeSourceBlockChanged)
    Q_PROPERTY(bool waveSimulationReady READ waveSimulationReady NOTIFY waveSimulationStateChanged)
    Q_PROPERTY(bool waveSimulationResourcesRequested READ waveSimulationResourcesRequested NOTIFY waveSimulationStateChanged)
    Q_PROPERTY(bool waveSimulationStartPreparing READ waveSimulationStartPreparing NOTIFY waveSimulationStateChanged)
    Q_PROPERTY(bool waveSimulationInitialized READ waveSimulationInitialized NOTIFY waveSimulationStateChanged)
    Q_PROPERTY(bool waveSimulationRunning READ waveSimulationRunning NOTIFY waveSimulationStateChanged)
    Q_PROPERTY(bool waveVisualizationActive READ waveVisualizationActive NOTIFY waveSimulationStateChanged)
    Q_PROPERTY(double waveSimulationTimeSeconds READ waveSimulationTimeSeconds NOTIFY waveSimulationTimeChanged)
    Q_PROPERTY(double waveSimulationRealTimeSeconds READ waveSimulationRealTimeSeconds NOTIFY waveSimulationTimeChanged)
    Q_PROPERTY(bool waveSimulationEndTimeEnabled READ waveSimulationEndTimeEnabled NOTIFY waveSimulationEndTimeChanged)
    Q_PROPERTY(int waveSimulationEndTimeSeconds READ waveSimulationEndTimeSeconds NOTIFY waveSimulationEndTimeChanged)
    Q_PROPERTY(bool waveMaximumDisplay READ waveMaximumDisplay NOTIFY waveSimulationStateChanged)
    Q_PROPERTY(bool waveSnapshotDisplay READ waveSnapshotDisplay NOTIFY waveSimulationStateChanged)
    Q_PROPERTY(bool waveSnapshotCaptureEnabled READ waveSnapshotCaptureEnabled NOTIFY waveSnapshotCaptureSettingsChanged)
    Q_PROPERTY(int waveSnapshotIntervalSeconds READ waveSnapshotIntervalSeconds NOTIFY waveSnapshotCaptureSettingsChanged)
    Q_PROPERTY(QString waveSimulationError READ waveSimulationError NOTIFY waveSimulationStateChanged)
    Q_PROPERTY(double waveDisplayScaleMeters READ waveDisplayScaleMeters CONSTANT)
    Q_PROPERTY(double waveObservedCurrentMaximumMeters READ waveObservedCurrentMaximumMeters NOTIFY waveSimulationStatisticsChanged)
    Q_PROPERTY(double waveObservedHistoricalMaximumMeters READ waveObservedHistoricalMaximumMeters NOTIFY waveSimulationStatisticsChanged)
    Q_PROPERTY(bool waveSimulationUsesSourceBlocks READ waveSimulationUsesSourceBlocks NOTIFY waveSimulationStateChanged)
    Q_PROPERTY(bool waveCoriolisEnabled READ waveCoriolisEnabled NOTIFY waveSimulationParametersChanged)
    Q_PROPERTY(int waveCalculationModel READ waveCalculationModel NOTIFY waveSimulationParametersChanged)
    Q_PROPERTY(QString waveCalculationModelName READ waveCalculationModelName NOTIFY waveSimulationParametersChanged)
    Q_PROPERTY(QVariantList waveCalculationModels READ waveCalculationModels NOTIFY waveSimulationParametersChanged)
    Q_PROPERTY(bool waveCalculationModelSupportsCoriolis READ waveCalculationModelSupportsCoriolis NOTIFY waveSimulationParametersChanged)
    Q_PROPERTY(bool waveCalculationModelChanging READ waveCalculationModelChanging NOTIFY waveSimulationParametersChanged)
    Q_PROPERTY(bool waveResultAvailable READ waveResultAvailable NOTIFY waveResultStateChanged)
    Q_PROPERTY(bool waveResultPreparing READ waveResultPreparing NOTIFY waveResultStateChanged)
    Q_PROPERTY(bool waveResultSaving READ waveResultSaving NOTIFY waveResultStateChanged)
    Q_PROPERTY(bool waveResultLoading READ waveResultLoading NOTIFY waveResultStateChanged)
    Q_PROPERTY(qreal waveResultLoadingProgress READ waveResultLoadingProgress NOTIFY waveResultStateChanged)
    Q_PROPERTY(QString waveResultFileName READ waveResultFileName NOTIFY waveResultStateChanged)
    Q_PROPERTY(double waveResultTimeSeconds READ waveResultTimeSeconds NOTIFY waveResultStateChanged)
    Q_PROPERTY(double waveResultMaximumMeters READ waveResultMaximumMeters NOTIFY waveResultStateChanged)
    Q_PROPERTY(int waveResultMareographCount READ waveResultMareographCount NOTIFY waveResultStateChanged)
    Q_PROPERTY(int waveResultSnapshotCount READ waveResultSnapshotCount NOTIFY waveResultStateChanged)
    Q_PROPERTY(int waveResultSelectedSnapshot READ waveResultSelectedSnapshot NOTIFY waveResultStateChanged)
    Q_PROPERTY(double waveResultSelectedSnapshotTimeSeconds READ waveResultSelectedSnapshotTimeSeconds NOTIFY waveResultStateChanged)
    Q_PROPERTY(int waveResultSnapshotIntervalSeconds READ waveResultSnapshotIntervalSeconds NOTIFY waveResultStateChanged)
    Q_PROPERTY(QString waveResultError READ waveResultError NOTIFY waveResultStateChanged)

public:
    enum GridMode
    {
        PolygonGrid = 0,
        GridHidden = 1,
        GeographicGrid = 2,
    };
    Q_ENUM(GridMode)

    explicit IcosphereItem(QQuickItem *parent = nullptr);

    QQuickRhiItemRenderer *createRenderer() override;

    int subdivision() const noexcept { return subdivision_; }
    void setSubdivision(int value);

    float pitch() const noexcept { return pitch_; }
    void setPitch(float value);
    float yaw() const noexcept { return yaw_; }
    void setYaw(float value);
    float zoom() const noexcept { return zoom_; }
    void setZoom(float value);
    quint64 viewRevision() const noexcept { return viewRevision_; }

    int cellCount() const noexcept;
    int meshVertexCount() const noexcept;
    bool meshClosed() const noexcept { return meshClosed_; }
    float minimumDepth() const noexcept { return minimumDepth_; }
    float maximumDepth() const noexcept { return maximumDepth_; }
    float maximumElevation() const noexcept { return maximumElevation_; }
    int landCellCount() const noexcept;
    int selectedCell() const noexcept { return selectedCell_; }
    bool selectedCellIsLand() const noexcept;
    float selectedCellDepth() const noexcept;
    float selectedCellElevation() const noexcept;
    double selectedLatitude() const noexcept;
    double selectedLongitude() const noexcept;
    QString selectedNeighbourIds() const;
    bool loading() const noexcept { return loading_; }
    bool refining() const noexcept { return refining_; }
    QString loadingMessage() const { return loadingMessage_; }
    qreal loadingProgress() const noexcept { return loadingProgress_; }
    QString buildTimingSummary() const { return buildTimingSummary_; }
    bool lastBuildReusedTopology() const noexcept
    {
        return lastBuildReusedTopology_;
    }
    int displayedSubdivision() const noexcept { return displayedSubdivision_; }
    int buildingSubdivision() const noexcept { return activeBuildSubdivision_; }
    QString terrainName() const { return terrainName_; }
    bool proceduralTerrain() const noexcept { return activeTerrainPath_.empty(); }
    GridMode gridMode() const noexcept { return gridMode_; }
    void setGridMode(GridMode mode);
    bool hoverCoordinateValid() const noexcept { return hoverCoordinateValid_; }
    double hoverLatitude() const noexcept { return hoverLatitude_; }
    double hoverLongitude() const noexcept { return hoverLongitude_; }
    bool hoverWaveHeightValid() const noexcept
    {
        return hoverWaveHeightValid_;
    }
    double hoverWaveHeightMeters() const noexcept
    {
        return hoverWaveHeightMeters_;
    }
    double pendingMareographLatitude() const noexcept { return pendingMareographLatitude_; }
    double pendingMareographLongitude() const noexcept { return pendingMareographLongitude_; }
    QVariantList mareographs() const;
    int mareographCount() const noexcept { return static_cast<int>(mareographs_.size()); }
    bool hasMareographs() const noexcept { return !mareographs_.empty(); }
    bool hasMareographFile() const noexcept { return !activeMareographPath_.empty(); }
    QString mareographFileName() const;
    QVariantList mareographWaveReadings() const;
    QVariantList sourceBlocks() const;
    int sourceBlockCount() const noexcept
    {
        return static_cast<int>(sourceBlocks_.size());
    }
    bool hasSourceBlockFile() const noexcept
    {
        return !activeSourceBlockPath_.empty();
    }
    QString sourceBlockFileName() const;
    bool sourceBlocksDirty() const noexcept { return sourceBlocksDirty_; }
    int activeSourceBlock() const noexcept { return activeSourceBlock_; }
    void setActiveSourceBlock(int index);
    bool waveSimulationReady() const noexcept { return waveSimulationReady_; }
    bool waveSimulationResourcesRequested() const noexcept
    {
        return waveSimulationResourcesRequested_;
    }
    bool waveSimulationStartPreparing() const noexcept
    {
        return waveSimulationStartPreparing_;
    }
    bool waveSimulationInitialized() const noexcept
    {
        return waveSimulationInitialized_;
    }
    bool waveSimulationRunning() const noexcept
    {
        return waveSimulationRunning_;
    }
    bool waveVisualizationActive() const noexcept
    {
        return waveVisualizationActive_;
    }
    double waveSimulationTimeSeconds() const noexcept
    {
        return waveSimulationTimeSeconds_;
    }
    double waveSimulationRealTimeSeconds() const noexcept;
    bool waveSimulationEndTimeEnabled() const noexcept
    {
        return waveSimulationEndTimeEnabled_;
    }
    int waveSimulationEndTimeSeconds() const noexcept
    {
        return waveSimulationEndTimeSeconds_;
    }
    bool waveMaximumDisplay() const noexcept { return waveMaximumDisplay_; }
    bool waveSnapshotDisplay() const noexcept { return waveSnapshotDisplay_; }
    bool waveSnapshotCaptureEnabled() const noexcept
    {
        return waveSnapshotCaptureEnabled_;
    }
    int waveSnapshotIntervalSeconds() const noexcept
    {
        return waveSnapshotIntervalSeconds_;
    }
    QString waveSimulationError() const { return waveSimulationError_; }
    double waveDisplayScaleMeters() const noexcept
    {
        return 20.0;
    }
    double waveObservedCurrentMaximumMeters() const noexcept
    {
        return waveObservedCurrentMaximumMeters_;
    }
    double waveObservedHistoricalMaximumMeters() const noexcept
    {
        return waveObservedHistoricalMaximumMeters_;
    }
    bool waveSimulationUsesSourceBlocks() const noexcept
    {
        return waveSimulationUsesSourceBlocks_;
    }
    bool waveCoriolisEnabled() const noexcept
    {
        return waveCoriolisEnabled_;
    }
    int waveCalculationModel() const noexcept
    {
        return static_cast<int>(waveCalculationStrategyId_);
    }
    QString waveCalculationModelName() const;
    QVariantList waveCalculationModels() const;
    bool waveCalculationModelSupportsCoriolis() const;
    bool waveCalculationModelChanging() const noexcept
    {
        return waveCalculationModelChanging_;
    }
    bool waveResultAvailable() const noexcept { return waveResultAvailable_; }
    bool waveResultPreparing() const noexcept { return waveResultPreparing_; }
    bool waveResultSaving() const noexcept { return waveResultSaving_; }
    bool waveResultLoading() const noexcept { return waveResultLoading_; }
    qreal waveResultLoadingProgress() const noexcept
    {
        return waveResultLoadingProgress_;
    }
    QString waveResultFileName() const;
    double waveResultTimeSeconds() const noexcept
    {
        return waveResultTimeSeconds_;
    }
    double waveResultMaximumMeters() const noexcept
    {
        return waveResultMaximumMeters_;
    }
    int waveResultMareographCount() const noexcept
    {
        return static_cast<int>(waveResultMareographs_.size());
    }
    int waveResultSnapshotCount() const noexcept
    {
        return static_cast<int>(waveResultSnapshots_.size());
    }
    int waveResultSelectedSnapshot() const noexcept
    {
        return waveResultSelectedSnapshot_;
    }
    double waveResultSelectedSnapshotTimeSeconds() const noexcept;
    int waveResultSnapshotIntervalSeconds() const noexcept
    {
        return waveResultSnapshotIntervalSeconds_;
    }
    QString waveResultError() const { return waveResultError_; }

    Q_INVOKABLE void resetView();
    Q_INVOKABLE void alignViewToAxis();
    Q_INVOKABLE bool beginSurfaceDrag(qreal x, qreal y);
    Q_INVOKABLE void updateSurfaceDrag(qreal x, qreal y);
    Q_INVOKABLE void endSurfaceDrag();
    Q_INVOKABLE bool selectCellAt(qreal x, qreal y);
    Q_INVOKABLE bool selectCoordinate(double latitudeDegrees, double longitudeDegrees);
    Q_INVOKABLE void clearSelection();
    Q_INVOKABLE bool updateHoverCoordinate(qreal x, qreal y);
    Q_INVOKABLE void clearHoverCoordinate();
    Q_INVOKABLE bool prepareMareographAt(qreal x, qreal y);
    Q_INVOKABLE bool addMareograph(const QString &name);
    Q_INVOKABLE bool openMareographFile(const QUrl &fileUrl);
    Q_INVOKABLE bool saveMareographsAs(const QUrl &fileUrl);
    Q_INVOKABLE bool closeMareographFile();
    Q_INVOKABLE QVariantMap projectCoordinate(double latitudeDegrees,
                                               double longitudeDegrees) const;
    Q_INVOKABLE int sourceBlockAt(qreal x, qreal y) const;
    Q_INVOKABLE int addSourceBlockAt(qreal x, qreal y);
    Q_INVOKABLE bool beginSourceBlockMove(int blockIndex, qreal x, qreal y);
    Q_INVOKABLE void updateSourceBlockMove(qreal x, qreal y);
    Q_INVOKABLE void endSourceBlockMove();
    Q_INVOKABLE bool updateSourceBlockCorner(int blockIndex,
                                             int cornerIndex,
                                             qreal x,
                                             qreal y);
    Q_INVOKABLE bool setSourceBlockStartTime(int blockIndex, int seconds);
    Q_INVOKABLE int addSourceBlockInterval(int blockIndex);
    Q_INVOKABLE bool setSourceBlockInterval(int blockIndex,
                                            int intervalIndex,
                                            int startSeconds,
                                            int endSeconds,
                                            int direction,
                                            double heightMeters);
    Q_INVOKABLE bool removeSourceBlockInterval(int blockIndex,
                                               int intervalIndex);
    Q_INVOKABLE bool removeSourceBlock(int blockIndex);
    Q_INVOKABLE bool openSourceBlockFile(const QUrl &fileUrl);
    Q_INVOKABLE bool saveSourceBlocksAs(const QUrl &fileUrl);
    Q_INVOKABLE bool closeSourceBlockFile();
    Q_INVOKABLE bool commitSourceBlocks();
    Q_INVOKABLE bool validateSourceBlocksForSave();
    Q_INVOKABLE void beginSourceBlockEditingSession();
    Q_INVOKABLE void finishSourceBlockEditingSession();
    Q_INVOKABLE bool discardSourceBlockEdits();
    Q_INVOKABLE void importNetCdf(const QUrl &sourceUrl, const QUrl &targetUrl);
    Q_INVOKABLE void openTerrainFile(const QUrl &fileUrl);
    Q_INVOKABLE void useProceduralTerrain();
    Q_INVOKABLE bool initializeWaveSimulation();
    Q_INVOKABLE bool startWaveSimulationFromBlocks();
    Q_INVOKABLE void setWaveSimulationRunning(bool running);
    Q_INVOKABLE bool setWaveSimulationEndTime(bool enabled, int seconds);
    Q_INVOKABLE bool setWaveSnapshotCapture(bool enabled, int seconds);
    Q_INVOKABLE bool setWaveCoriolisEnabled(bool enabled);
    Q_INVOKABLE bool setWaveCalculationModel(int model);
    Q_INVOKABLE void resetWaveSimulation();
    Q_INVOKABLE void setWaveMaximumDisplay(bool maximum);
    Q_INVOKABLE bool finalizeWaveSimulationResult();
    Q_INVOKABLE bool saveWaveResultAs(const QUrl &fileUrl);
    Q_INVOKABLE bool openWaveResultFile(const QUrl &fileUrl);
    Q_INVOKABLE bool showWaveResultOnMap();
    Q_INVOKABLE bool showWaveResultSnapshot(int index);
    Q_INVOKABLE void retranslateUi();

signals:
    void subdivisionChanged();
    void pitchChanged();
    void yawChanged();
    void zoomChanged();
    void viewRevisionChanged();
    void meshChanged();
    void selectionChanged();
    void loadingChanged();
    void refiningChanged();
    void loadingProgressChanged();
    void buildTimingChanged();
    void terrainChanged();
    void gridModeChanged();
    void hoverCoordinateChanged();
    void hoverWaveHeightChanged();
    void pendingMareographCoordinateChanged();
    void mareographsChanged();
    void mareographFileChanged();
    void mareographWaveReadingsChanged();
    void sourceBlocksChanged();
    void sourceBlockFileChanged();
    void sourceBlocksDirtyChanged();
    void activeSourceBlockChanged();
    void sensorOperationFinished(bool success, const QString &message);
    void sourceBlockOperationFinished(bool success, const QString &message);
    void bathymetryOperationFinished(bool success, const QString &message);
    void waveSimulationStateChanged();
    void waveSimulationTimeChanged();
    void waveSimulationEndTimeChanged();
    void waveSimulationStatisticsChanged();
    void waveSimulationParametersChanged();
    void waveSnapshotCaptureSettingsChanged();
    void waveSimulationOperationFinished(bool success, const QString &message);
    void waveResultStateChanged();
    void waveResultPresentationRequested();

protected:
    void geometryChange(const QRectF &newGeometry,
                        const QRectF &oldGeometry) override;

private:
    friend class IcosphereItemRenderer;

    struct RenderVertex
    {
        std::array<float, 3> position{};
        std::array<std::uint8_t, 4> color{};
    };

    struct RenderChunk
    {
        std::vector<RenderVertex> vertices;
        std::vector<std::uint32_t> indices;
        std::shared_ptr<QSemaphore> slotSemaphore;
        std::uint64_t ordinal = 0;
        std::uint64_t firstCell = 0;
        std::uint64_t cellCount = 0;

        ~RenderChunk()
        {
            if (slotSemaphore)
                slotSemaphore->release();
        }
    };

    using RenderChunkCallback =
        std::function<void(std::shared_ptr<RenderChunk>)>;

    struct MeshBuildResult
    {
        std::shared_ptr<globe::Icosphere> mesh;
        std::shared_ptr<const wavesim::Upload> waveSimulationUpload;
        std::shared_ptr<const std::vector<RenderVertex>> vertices;
        std::shared_ptr<const std::vector<std::uint32_t>> indices;
        std::shared_ptr<const std::vector<RenderVertex>> waveDisplayVertices;
        std::shared_ptr<const std::vector<std::uint32_t>> waveDisplayIndices;
        std::filesystem::path requestedTerrainPath;
        std::string terrainDescription;
        std::string terrainError;
        int builtSubdivision = 0;
        int waveDisplaySubdivision = 0;
        std::uint32_t waveDisplayChildLevelShift = 0;
        double topologyMilliseconds = 0.0;
        double terrainMilliseconds = 0.0;
        double renderMilliseconds = 0.0;
        double waveSimulationMilliseconds = 0.0;
        double totalMilliseconds = 0.0;
        std::size_t renderBytes = 0;
        std::string waveSimulationPreparationError;
        bool terrainLoaded = false;
        bool topologyReused = false;
        bool waveSimulationLevelUnsupported = false;
    };

    struct BathymetryImportResult
    {
        std::filesystem::path targetPath;
        std::string error;
        bool success = false;
    };

    struct WaveResultSaveResult
    {
        std::filesystem::path path;
        std::uint64_t requestRevision = 0;
        std::string error;
        bool success = false;
    };

    struct WaveResultLoadResult
    {
        std::filesystem::path path;
        waveabs::MeshIdentity mesh;
        std::shared_ptr<const std::vector<float>> values;
        std::uint64_t requestRevision = 0;
        std::uint64_t meshRevision = 0;
        double simulationTimeSeconds = 0.0;
        float maximumHeightMeters = 0.0f;
        std::shared_ptr<waveabs::MaximumHeightData> data;
        std::string error;
        bool success = false;
    };

    struct WaveSourcePreparationResult
    {
        std::vector<wavesim::ScheduledSourceBlock> sources;
        std::shared_ptr<const wavesim::ScheduledSourceSeedLists> sourceSeeds;
        std::uint64_t meshRevision = 0;
        std::uint64_t sourceBlockDataRevision = 0;
        std::string error;
    };

    static std::array<float, 3> heightColor(float heightMeters);
    static std::array<float, 3> cellColor(std::int16_t signedHeightMeters);
    static std::array<std::uint8_t, 4> packedColor(const std::array<float, 3> &color);
    static QQuaternion orientationForAngles(float pitch, float yaw);
    void advanceViewRevision();
    void setWaveInteractionPaused(bool paused);
    void scheduleWaveInteractionResume();
    static MeshBuildResult buildMeshData(
        int subdivision,
        const std::filesystem::path &terrainPath,
        wavesim::WaveCalculationStrategyId calculationStrategyId,
        std::shared_ptr<globe::Icosphere> reusableMesh,
        const RenderChunkCallback &renderChunk,
        const globe::Icosphere::ProgressCallback &progress = {});
    std::optional<QVector3D> surfacePointAt(qreal x, qreal y, bool clampToEdge) const;
    std::optional<QVector3D> modelPointAt(qreal x, qreal y) const;
    void setViewAngles(float pitch, float yaw, bool preserveSurfaceDrag = false);
    bool coordinateIsInWater(double latitudeDegrees,
                             double longitudeDegrees) const;
    bool sourceBlockIsInWater(const sources::SourceBlock &block) const;
    bool sourceBlocksCanBeSaved(QString &errorMessage) const;
    void validatePlacedObjectsForCurrentTerrain();
    void setSourceBlocksDirty(bool dirty);
    int findCellAt(qreal x, qreal y) const;
    bool applySelection(int cellId);
    void startMeshBuild(int subdivision,
                        const std::filesystem::path &terrainPath);
    bool restartMeshBuildIfRequested();
    void finishMeshBuild();
    void finishWaveCalculationModelBuild();
    void finishWaveSourcePreparation();
    void finishWaveResultProcessing();
    void finishBathymetryImport();
    void finishGpuUpload();
    void fallbackFromLevelEleven(const QString &reason);
    void setLoadingProgress(qreal value);
    void setGpuUploadProgress(qreal value);
    void updateLoadingStage(qreal progress);
    void setLoadingMessage(const QString &message);
    void rebuildSelectionVertices();
    void rebuildSourceBlockVertices();
    bool saveMareographsToActiveFile(QString &errorMessage);
    void loadLastMareographFile();
    void rebuildMareographSampling();
    void clearMareographWaveReadings();
    void updateMareographWaveReadingsFromRenderer(
        std::vector<wavesim::WaveSimulationGpu::MareographSample> samples);
    void updateWaveSnapshotsFromRenderer(
        std::vector<wavesim::WaveSimulationGpu::FieldSnapshot> snapshots);
    bool saveSourceBlocksToActiveFile(QString &errorMessage);
    void loadLastSourceBlockFile();
    void updateWaveSimulationFromRenderer(bool ready,
                                          bool running,
                                          std::uint64_t controlRevision,
                                          double timeSeconds,
                                          const QString &errorMessage,
                                          double currentMaximumMeters,
                                          double historicalMaximumMeters);
    void updateHoverWaveHeightFromRenderer(
        std::uint64_t requestRevision,
        int cell,
        wavesim::WaveSimulationGpu::DisplayField field,
        double heightMeters);
    void updateWaveResultFromRenderer(
        wavesim::WaveSimulationGpu::MaximumFieldReadback result);
    void beginWaveResultPreparation();
    void invalidateWaveResult();
    void finishWaveResultSave();
    void finishWaveResultLoad();
    void markWaveResultReadOnlyAfterGpuReset(
        std::uint64_t requestRevision,
        const std::shared_ptr<const std::vector<float>> &values);
    void setHoverWaveCell(int cell);
    void invalidateHoverWaveHeight(bool advanceRequest);
    void clearWaveSimulationState();

    int subdivision_ = globe::Icosphere::defaultSubdivisionLevel;
    float pitch_ = -18.0f;
    float yaw_ = 28.0f;
    float zoom_ = 1.0f;
    quint64 viewRevision_ = 0;
    GridMode gridMode_ = PolygonGrid;
    QQuaternion orientation_;
    QVector3D dragPreviousSurfacePoint_;
    QPointF dragPreviousPosition_;
    bool surfaceDragActive_ = false;
    bool waveInteractionPaused_ = false;
    std::uint64_t waveInteractionRevision_ = 0;
    std::shared_ptr<globe::Icosphere> mesh_;
    std::shared_ptr<const std::vector<RenderVertex>> renderVertices_;
    std::shared_ptr<const std::vector<std::uint32_t>> renderIndices_;
    std::shared_ptr<const std::vector<RenderVertex>> waveDisplayVertices_;
    std::shared_ptr<const std::vector<std::uint32_t>> waveDisplayIndices_;
    int waveDisplaySubdivision_ = 0;
    std::uint32_t waveDisplayChildLevelShift_ = 0;
    std::shared_ptr<const std::vector<RenderVertex>> selectionVertices_;
    std::shared_ptr<const std::vector<RenderVertex>> sourceBlockVertices_;
    std::vector<std::shared_ptr<RenderChunk>> pendingRenderChunks_;
    std::shared_ptr<QSemaphore> streamSlots_;
    std::size_t renderDataBytes_ = 0;
    std::uint64_t streamGeneration_ = 0;
    std::uint64_t streamExpectedCells_ = 0;
    bool streamBuildComplete_ = false;
    std::uint64_t meshRevision_ = 0;
    std::uint64_t selectionRevision_ = 0;
    std::uint64_t sourceBlockRevision_ = 0;
    std::uint64_t sourceBlockDataRevision_ = 0;
    bool meshClosed_ = false;
    float minimumDepth_ = 0.0f;
    float maximumDepth_ = 0.0f;
    float maximumElevation_ = 0.0f;
    int selectedCell_ = -1;
    bool loading_ = true;
    bool refining_ = false;
    bool meshBuildRestartPending_ = false;
    int displayedSubdivision_ = 0;
    int activeBuildSubdivision_ = 0;
    qreal loadingProgress_ = 0.0;
    QString loadingMessage_;
    QString buildTimingSummary_;
    QElapsedTimer currentBuildTimer_;
    double lastCpuBuildMilliseconds_ = 0.0;
    bool lastBuildReusedTopology_ = false;
    QString terrainName_;
    std::filesystem::path requestedTerrainPath_;
    std::filesystem::path activeTerrainPath_;
    std::filesystem::path activeMareographPath_;
    std::filesystem::path activeSourceBlockPath_;
    std::vector<sensors::Mareograph> mareographs_;
    struct MareographWaveSeries
    {
        std::vector<double> timeSeconds;
        std::vector<float> heightMeters;
    };
    std::vector<MareographWaveSeries> mareographWaveSeries_;
    std::vector<std::uint32_t> mareographWaveCells_;
    std::uint64_t mareographWaveRevision_ = 1;
    std::vector<sources::SourceBlock> sourceBlocks_;
    std::vector<sources::SourceBlock> savedSourceBlocks_;
    QVector3D sourceBlockMovePreviousPoint_;
    int activeSourceBlock_ = -1;
    int movingSourceBlock_ = -1;
    bool sourceBlockMoveActive_ = false;
    bool resizeRenderUpdatePending_ = false;
    bool sourceBlocksDirty_ = false;
    bool sourceBlockEditingSessionActive_ = false;
    bool hoverCoordinateValid_ = false;
    double hoverLatitude_ = 0.0;
    double hoverLongitude_ = 0.0;
    int hoverWaveCell_ = -1;
    std::uint64_t hoverWaveHeightRequestRevision_ = 1;
    double hoverWaveHeightMeters_ = 0.0;
    bool hoverWaveHeightValid_ = false;
    bool pendingMareographCoordinateValid_ = false;
    double pendingMareographLatitude_ = 0.0;
    double pendingMareographLongitude_ = 0.0;
    bool pendingTerrainNotification_ = false;
    QFutureWatcher<MeshBuildResult> meshWatcher_;
    QFutureWatcher<wavesim::WaveSimulationPreparationResult>
        waveCalculationModelWatcher_;
    QFutureWatcher<WaveSourcePreparationResult> waveSourcePreparationWatcher_;
    QFutureWatcher<wavesim::WaveSimulationGpu::MaximumFieldReadback>
        waveResultProcessingWatcher_;
    QFutureWatcher<BathymetryImportResult> bathymetryWatcher_;
    QFutureWatcher<WaveResultSaveResult> waveResultSaveWatcher_;
    QFutureWatcher<WaveResultLoadResult> waveResultLoadWatcher_;
    std::shared_ptr<const wavesim::Upload> waveSimulationUpload_;
    QVector3D waveSimulationSourceDirection_{1.0f, 0.0f, 0.0f};
    std::vector<wavesim::ScheduledSourceBlock> waveSimulationSources_;
    std::shared_ptr<const wavesim::ScheduledSourceSeedLists>
        waveSimulationSourceSeeds_;
    std::uint64_t waveSimulationMeshRevision_ = 0;
    std::uint64_t waveSimulationResetRevision_ = 0;
    std::uint64_t waveSimulationControlRevision_ = 0;
    std::uint64_t waveSimulationParametersRevision_ = 0;
    wavesim::WaveCalculationStrategyId waveCalculationStrategyId_ =
        wavesim::defaultWaveCalculationStrategyId;
    wavesim::WaveSimulationLifecycle waveSimulationLifecycle_;
    double waveSimulationTimeSeconds_ = 0.0;
    int waveSimulationEndTimeSeconds_ = 600;
    double waveObservedCurrentMaximumMeters_ = 0.0;
    double waveObservedHistoricalMaximumMeters_ = 0.0;
    std::shared_ptr<const std::vector<float>> waveResultValues_;
    std::shared_ptr<const std::vector<float>> waveMaximumSnapshotValues_;
    std::vector<waveabs::MaximumHeightData::MareographSeries>
        waveResultMareographs_;
    std::vector<waveabs::MaximumHeightData::WaveSnapshot>
        waveResultSnapshots_;
    waveabs::MeshIdentity waveResultMeshIdentity_;
    std::uint64_t waveResultRequestRevision_ = 0;
    std::uint64_t waveMaximumSnapshotRevision_ = 0;
    double waveResultTimeSeconds_ = 0.0;
    double waveResultMaximumMeters_ = 0.0;
    int waveResultSnapshotIntervalSeconds_ = 0;
    int waveResultSelectedSnapshot_ = -1;
    bool waveSnapshotCaptureEnabled_ = true;
    int waveSnapshotIntervalSeconds_ = 60;
    QString waveSimulationError_;
    QString waveResultError_;
    std::filesystem::path activeWaveResultPath_;
    bool waveSimulationReady_ = false;
    bool waveSimulationResourcesRequested_ = false;
    bool waveSimulationStartPreparing_ = false;
    bool waveSimulationInitialized_ = false;
    bool waveSimulationRunning_ = false;
    bool waveVisualizationActive_ = false;
    bool waveSimulationEndTimeEnabled_ = false;
    bool waveSimulationUsesSourceBlocks_ = false;
    bool waveCoriolisEnabled_ = false;
    bool waveCalculationModelChanging_ = false;
    bool waveMaximumDisplay_ = false;
    bool waveSnapshotDisplay_ = false;
    bool waveSimulationAutoStart_ = false;
    bool waveResultReadbackRequested_ = false;
    bool waveResultAvailable_ = false;
    bool waveResultPreparing_ = false;
    bool waveResultSaving_ = false;
    bool waveResultLoading_ = false;
    bool waveResultReadOnly_ = false;
    qreal waveResultLoadingProgress_ = 0.0;
};
