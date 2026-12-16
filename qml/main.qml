import QtQuick
import DeepSea 1.0

Window {
    id: root

    width: 1100
    height: 760
    minimumWidth: 960
    minimumHeight: 650
    visible: true
    flags: Qt.Window | Qt.FramelessWindowHint
    color: "transparent"
    title: "Deep Sea Waves"

    property var numberLocale: Qt.locale(
        languageManager.language === "en" ? "en_US" : "ru_RU")
    property real hoverScreenX: 0
    property real hoverScreenY: 0
    property double buildClockStartedMs: Date.now()
    property int buildElapsedSeconds: 0
    property bool previousGlobeLoading: true
    property bool previousGlobeRefining: false

    function toggleMaximized() {
        if (visibility === Window.Maximized)
            showNormal();
        else
            showMaximized();
    }

    function formatInteger(value) {
        const number = Number(value);
        return isFinite(number)
                ? number.toLocaleString(numberLocale, "f", 0) : "—";
    }

    function synchronizeBuildClock() {
        const wasBusy = previousGlobeLoading || previousGlobeRefining;
        const isBusy = globe.loading || globe.refining;
        if (isBusy && !wasBusy) {
            buildClockStartedMs = Date.now();
            buildElapsedSeconds = 0;
        }
        previousGlobeLoading = globe.loading;
        previousGlobeRefining = globe.refining;
    }

    function handleMenuAction(action) {
        if (action === "import")
            projectDialogs.openNetCdfImport();
        else if (action === "open")
            projectDialogs.openTerrain();
        else if (action === "openWaveResult") {
            if (sourceBlockOverlay.editing)
                notificationToast.present(
                            qsTr("Сначала завершите редактирование блоков."),
                            true);
            else
                projectDialogs.openWaveResult();
        }
        else if (action === "saveWaveResult")
            projectDialogs.saveWaveResult();
        else if (action === "openSensors")
            projectDialogs.openSensors();
        else if (action === "saveSensors")
            projectDialogs.saveSensors("");
        else if (action === "closeSensors")
            globe.closeMareographFile();
        else if (action === "openBlocks") {
            if (sourceBlockOverlay.editing)
                notificationToast.present(
                            qsTr("Сначала завершите редактирование блоков."),
                            true);
            else
                projectDialogs.openSourceBlocks();
        }
        else if (action === "saveBlocks") {
            if (sourceBlockOverlay.editing
                    && !sourceBlockEditor.releaseEditorFocus(true))
                return;
            if (globe.validateSourceBlocksForSave())
                projectDialogs.saveSourceBlocks(false);
        }
        else if (action === "closeBlocks") {
            if (sourceBlockOverlay.editing)
                notificationToast.present(
                            qsTr("Сначала завершите редактирование блоков."),
                            true);
            else
                globe.closeSourceBlockFile();
        }
        else if (action === "procedural")
            globe.useProceduralTerrain();
        else if (action === "resetView")
            globe.resetView();
        else if (action === "currentProject")
            helpInfoDialog.showProject();
        else if (action === "aboutDeveloper")
            helpInfoDialog.showDeveloper();
        else if (action === "exit")
            root.close();
    }

    function acceptMareograph(name) {
        if (!globe.hasMareographFile) {
            mareographEditor.closeEditor();
            projectDialogs.saveSensors(name);
            return;
        }

        if (globe.addMareograph(name)) {
            mareographEditor.closeEditor();
            return;
        }

        mareographEditor.showError(
                    notificationToast.message
                    || qsTr("Не удалось добавить мареограф"));
    }

    function saveMareographs(file, pendingName) {
        if (globe.saveMareographsAs(file)) {
            if (pendingName.length > 0
                    && !globe.addMareograph(pendingName))
                mareographEditor.restoreName(pendingName);
        } else if (pendingName.length > 0) {
            mareographEditor.restoreName(pendingName);
        }
    }

    function finishSourceBlockEditing() {
        if (globe.hasSourceBlockFile) {
            if (globe.commitSourceBlocks())
                sourceBlockOverlay.completeEditing();
            return;
        }
        if (globe.validateSourceBlocksForSave())
            projectDialogs.saveSourceBlocks(true);
    }

    function requestCloseSourceBlockEditing() {
        if (!sourceBlockOverlay.editing)
            return;
        sourceBlockDiscardDialog.open();
    }

    function addSourceBlockFromContext() {
        globe.beginSourceBlockEditingSession();
        const index = globe.addSourceBlockAt(
                    globeContextMenu.surfaceX,
                    globeContextMenu.surfaceY);
        if (index >= 0) {
            sourceBlockOverlay.startWithNewBlock(index);
        } else {
            globe.finishSourceBlockEditingSession();
        }
    }

    function editSourceBlocksFromContext() {
        var index = globe.sourceBlockAt(
                    globeContextMenu.surfaceX,
                    globeContextMenu.surfaceY);
        if (index < 0 && globe.sourceBlockCount > 0)
            index = 0;
        if (index >= 0) {
            globe.beginSourceBlockEditingSession();
            sourceBlockOverlay.startEditing(index);
        }
    }

    Connections {
        target: languageManager
        function onLanguageChanged() {
            globe.retranslateUi();
        }
    }

    Timer {
        interval: 250
        repeat: true
        running: globe.loading || globe.refining
        onTriggered: root.buildElapsedSeconds = Math.floor(
                         (Date.now() - root.buildClockStartedMs) / 1000)
    }

    Rectangle {
        id: appSurface
        anchors.fill: parent
        radius: root.visibility === Window.Maximized ? 0 : 14
        color: "#020812"
        border.color: root.visibility === Window.Maximized
                      ? "transparent" : "#24445b"
        border.width: root.visibility === Window.Maximized ? 0 : 1
        clip: true

        AppTitleBar {
            id: titleBar
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            height: implicitHeight
            z: 2000
            windowTitle: root.title
            maximized: root.visibility === Window.Maximized
            onMoveRequested: root.startSystemMove()
            onToggleMaximizedRequested: root.toggleMaximized()
            onMinimizeRequested: root.showMinimized()
            onCloseRequested: root.close()
        }

        AppMenuBar {
            id: appMenu
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: titleBar.bottom
            height: implicitHeight
            z: 2800
            gridMode: globe.gridMode
            hasMareographFile: globe.hasMareographFile
            hasMareographs: globe.hasMareographs
            hasSourceBlockFile: globe.hasSourceBlockFile
            waveCalculationModel: globe.waveCalculationModel
            waveCalculationModelName: globe.waveCalculationModelName
            waveCalculationModels: globe.waveCalculationModels
            mapSubdivision: globe.subdivision
            waveCoriolisEnabled: globe.waveCoriolisEnabled
            waveCalculationModelSupportsCoriolis:
                globe.waveCalculationModelSupportsCoriolis
            applicationLanguage: languageManager.language
            waveParametersEditable: !globe.loading && !globe.refining
                                    && !globe.waveCalculationModelChanging
                                    && !globe.waveSimulationRunning
                                    && globe.waveSimulationTimeSeconds
                                           <= 0.000001
                                    && !globe.waveResultAvailable
                                    && !globe.waveResultPreparing
                                    && !globe.waveResultSaving
                                    && !globe.waveResultLoading
                                    && !sourceBlockOverlay.editing
            mapSubdivisionEditable: waveParametersEditable
            waveResultOpenEnabled: !globe.loading && !globe.refining
                                   && !sourceBlockOverlay.editing
                                   && !globe.waveResultLoading
                                   && !globe.waveResultPreparing
                                   && !globe.waveResultSaving
            waveResultSaveEnabled: globe.waveResultAvailable
                                   && !globe.loading && !globe.refining
                                   && !globe.waveResultLoading
                                   && !globe.waveResultPreparing
                                   && !globe.waveResultSaving
                                   && !sourceBlockOverlay.editing
            onGridModeRequested: function (mode) {
                globe.gridMode = mode;
            }
            onActionRequested: function (action) {
                root.handleMenuAction(action);
            }
            onMapSubdivisionRequested: function (subdivision) {
                globe.subdivision = subdivision;
            }
            onWaveCalculationModelRequested: function (model) {
                globe.setWaveCalculationModel(model);
            }
            onWaveCoriolisRequested: function (enabled) {
                globe.setWaveCoriolisEnabled(enabled);
            }
            onLanguageRequested: function (language) {
                languageManager.setLanguage(language);
            }
        }

        Rectangle {
            id: leftPane
            anchors.left: parent.left
            anchors.top: appMenu.bottom
            anchors.bottom: parent.bottom
            width: Math.min(372, Math.max(328, parent.width * 0.31))
            gradient: Gradient {
                GradientStop { position: 0.0; color: "#081827" }
                GradientStop { position: 1.0; color: "#05111d" }
            }

            Rectangle {
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.bottom: parent.bottom
                width: 1
                color: "#173149"
            }
        }

        GlobeViewport {
            id: globe
            anchors.left: leftPane.right
            anchors.right: parent.right
            anchors.top: appMenu.bottom
            anchors.bottom: parent.bottom
            interactionEnabled: !sourceBlockOverlay.editing

            onTransientUiDismissRequested: {
                appMenu.closeMenus();
                globeContextMenu.close();
            }

            onContextMenuRequested: function (localX, localY) {
                globeContextMenu.openAt(
                            globe.x + localX,
                            globe.y + localY,
                            localX,
                            localY);
            }

            onHoverMoved: function (localX, localY) {
                root.hoverScreenX = globe.x + localX;
                root.hoverScreenY = globe.y + localY;
            }
        }

        Item {
            id: activeMareographHighlight
            anchors.fill: globe
            z: 1800

            readonly property var reading:
                mareographReadingsPanel.selectedReading
            readonly property string viewKey:
                [globe.pitch, globe.yaw, globe.zoom,
                 globe.width, globe.height,
                 globe.viewRevision].join(":")
            readonly property var projectedPosition: {
                if (!reading || viewKey.length === 0)
                    return { "x": 0, "y": 0, "visible": false }
                return globe.projectCoordinate(reading.latitude,
                                               reading.longitude)
            }

            visible: mareographReadingsPanel.visible
                     && projectedPosition.visible

            Rectangle {
                id: activeMareographRing
                width: 32
                height: width
                x: activeMareographHighlight.projectedPosition.x - width / 2
                y: activeMareographHighlight.projectedPosition.y - height / 2
                radius: width / 2
                color: "transparent"
                border.width: 3
                border.color: "#ffe36d"

                Rectangle {
                    anchors.centerIn: parent
                    width: 8
                    height: width
                    radius: width / 2
                    color: "#fff3a3"
                }

                SequentialAnimation on opacity {
                    running: activeMareographHighlight.visible
                    loops: Animation.Infinite
                    NumberAnimation { to: 0.48; duration: 650 }
                    NumberAnimation { to: 1.0; duration: 650 }
                }
            }
        }

        Item {
            id: leftToolsViewport
            anchors.left: parent.left
            anchors.top: appMenu.bottom
            anchors.bottom: globeControls.top
            anchors.leftMargin: 16
            anchors.topMargin: 16
            anchors.bottomMargin: 12
            width: leftPane.width - 32
            clip: true

            Flickable {
                id: leftToolsFlickable
                anchors.fill: parent
                contentWidth: width
                contentHeight: leftToolsContent.height
                flickableDirection: Flickable.VerticalFlick
                boundsBehavior: Flickable.StopAtBounds
                interactive: contentHeight > height
                clip: true

                Column {
                    id: leftToolsContent
                    width: leftToolsFlickable.width
                    spacing: 12

                    WaveSimulationPanel {
                        id: waveSimulationPanel
                        width: parent.width
                        height: implicitHeight
                        visible: !globe.loading && !globe.refining
                                 && !sourceBlockOverlay.editing
                                 && !waveResultPanel.visible
                        globeView: globe
                        numberLocale: root.numberLocale
                        onResultRequested: waveResultPanel.present()
                    }

                    WaveResultPanel {
                        id: waveResultPanel
                        width: parent.width
                        height: implicitHeight
                        globeView: globe
                        numberLocale: root.numberLocale
                        layoutAllowed: !globe.loading && !globe.refining
                                       && !sourceBlockOverlay.editing
                        onSaveRequested: projectDialogs.saveWaveResult()
                    }

                    CoordinatePanel {
                        id: coordinatePanel
                        width: parent.width
                        height: implicitHeight
                        onSelectRequested: function (latitude, longitude) {
                            errorText = globe.selectCoordinate(latitude, longitude)
                                    ? "" : qsTr("Не удалось найти ячейку");
                        }
                    }

                    MareographReadingsPanel {
                        id: mareographReadingsPanel
                        width: parent.width
                        visible: globe.waveVisualizationActive
                                 && globe.mareographWaveReadings.length > 0
                                 && !sourceBlockOverlay.editing
                        readings: globe.mareographWaveReadings
                        numberLocale: root.numberLocale
                    }
                }
            }

            Rectangle {
                readonly property real heightRatio:
                    Math.min(1.0, leftToolsFlickable.visibleArea.heightRatio)

                width: 3
                height: Math.max(28,
                                 (leftToolsViewport.height - 8) * heightRatio)
                x: leftToolsViewport.width - width - 4
                y: 4 + (leftToolsViewport.height - 8 - height)
                   * Math.min(1.0,
                              leftToolsFlickable.visibleArea.yPosition
                              / Math.max(0.0001, 1.0 - heightRatio))
                z: 10
                visible: heightRatio < 0.999
                radius: width / 2
                color: "#52778a"
                opacity: 0.85
            }
        }

        DepthLegend {
            id: depthLegend
            anchors.right: parent.right
            anchors.top: appMenu.bottom
            anchors.rightMargin: 24
            anchors.topMargin: 16
            width: implicitWidth
            height: implicitHeight
            visible: !globe.waveVisualizationActive
            numberLocale: root.numberLocale
        }

        WaveHeightLegend {
            id: waveHeightLegend
            anchors.right: parent.right
            anchors.top: appMenu.bottom
            anchors.rightMargin: 24
            anchors.topMargin: 16
            width: implicitWidth
            height: implicitHeight
            z: 1850
            visible: globe.waveVisualizationActive
            numberLocale: root.numberLocale
            scaleMeters: globe.waveDisplayScaleMeters
            observedMaximumMeters: globe.waveMaximumDisplay
                                    ? globe.waveObservedHistoricalMaximumMeters
                                    : globe.waveObservedCurrentMaximumMeters
            maximumMode: globe.waveMaximumDisplay
                         && !globe.waveSnapshotDisplay
        }

        RefinementWidget {
            id: refinementWidget
            anchors.right: parent.right
            anchors.top: globe.waveVisualizationActive
                         ? waveHeightLegend.bottom : depthLegend.bottom
            anchors.rightMargin: 24
            anchors.topMargin: 12
            z: 1850
            visible: globe.refining
            message: globe.loadingMessage
            progress: globe.loadingProgress
            subdivision: globe.buildingSubdivision
            elapsedSeconds: root.buildElapsedSeconds
        }

        HoverCoordinateBadge {
            id: hoverCoordinateBadge
            z: 1900
            visible: globe.hoverCoordinateValid
                     && !globeContextMenu.visible
                     && !mareographEditor.visible
                     && !sourceBlockOverlay.editing
                     && !globe.loading
            screenX: root.hoverScreenX
            screenY: root.hoverScreenY
            leftBoundary: leftPane.width
            topBoundary: appMenu.y + appMenu.height
            latitude: globe.hoverLatitude
            longitude: globe.hoverLongitude
            waveValueValid: globe.waveVisualizationActive
                            && globe.hoverWaveHeightValid
            waveValueMeters: globe.hoverWaveHeightMeters
            waveValueColor: waveHeightLegend.colorForHeight(
                                globe.hoverWaveHeightMeters)
            maximumMode: globe.waveMaximumDisplay
                         && !globe.waveSnapshotDisplay
            numberLocale: root.numberLocale
        }

        GlobeControls {
            id: globeControls
            anchors.horizontalCenter: leftPane.horizontalCenter
            anchors.bottom: parent.bottom
            anchors.bottomMargin: 24
            width: implicitWidth
            height: implicitHeight
            onResetRequested: globe.resetView()
            onAlignAxisRequested: globe.alignViewToAxis()
        }

        SourceBlockEditOverlay {
            id: sourceBlockOverlay
            anchors.left: globe.left
            anchors.right: globe.right
            anchors.top: globe.top
            anchors.bottom: globe.bottom
            z: 2200
            globeView: globe
            closeConfirmationVisible: sourceBlockDiscardDialog.visible
            onCloseRequested: root.requestCloseSourceBlockEditing()
        }

        SourceBlockEditor {
            id: sourceBlockEditor
            anchors.right: parent.right
            anchors.rightMargin: 24
            anchors.top: depthLegend.bottom
            anchors.topMargin: 12
            anchors.bottom: parent.bottom
            anchors.bottomMargin: 24
            z: 2350
            visible: sourceBlockOverlay.editing
            blockIndex: globe.activeSourceBlock
            blockCount: globe.sourceBlockCount
            corners: sourceBlockOverlay.currentBlock
                     ? sourceBlockOverlay.currentBlock.corners : []
            intervals: sourceBlockOverlay.currentBlock
                       ? sourceBlockOverlay.currentBlock.intervals : []
            fileName: globe.sourceBlockFileName
            placing: sourceBlockOverlay.placing
            numberLocale: root.numberLocale
            onIntervalCommitted: function (blockIndex, intervalIndex,
                                           startSeconds, endSeconds,
                                           direction, heightMeters) {
                sourceBlockEditor.lastCommitAccepted =
                        globe.setSourceBlockInterval(blockIndex,
                                                     intervalIndex,
                                                     startSeconds,
                                                     endSeconds,
                                                     direction,
                                                     heightMeters);
            }
            onIntervalAddRequested: function (blockIndex) {
                const intervalIndex = globe.addSourceBlockInterval(blockIndex);
                if (intervalIndex >= 0)
                    sourceBlockEditor.adoptIntervalAfterModelChange(
                                intervalIndex);
            }
            onIntervalDeleteRequested: function (blockIndex, intervalIndex) {
                if (globe.removeSourceBlockInterval(blockIndex, intervalIndex))
                    sourceBlockEditor.adoptIntervalAfterModelChange(
                                Math.max(0, intervalIndex - 1));
            }
            onAddRequested: sourceBlockOverlay.beginPlacement()
            onDeleteRequested: {
                const deleting = globe.activeSourceBlock;
                if (deleting < 0)
                    return;
                if (sourceBlockOverlay.draftBlock === deleting)
                    sourceBlockOverlay.draftBlock = -1;
                globe.removeSourceBlock(deleting);
                if (globe.sourceBlockCount === 0)
                    sourceBlockOverlay.beginPlacement();
            }
            onFinishRequested: root.finishSourceBlockEditing()
            onCloseRequested: root.requestCloseSourceBlockEditing()
        }

        SourceBlockDiscardDialog {
            id: sourceBlockDiscardDialog
            anchors.fill: parent
            z: 3900
            onConfirmed: {
                if (globe.discardSourceBlockEdits())
                    sourceBlockOverlay.completeEditing();
            }
        }

        GlobeContextMenu {
            id: globeContextMenu
            anchors.fill: parent
            z: 2500
            minimumY: appMenu.y + appMenu.height
            hasSourceBlocks: globe.sourceBlockCount > 0
            onAddMareographRequested: mareographEditor.openEditor("")
            onAddSourceBlockRequested: root.addSourceBlockFromContext()
            onEditSourceBlocksRequested:
                root.editSourceBlocksFromContext()
        }

        NotificationToast {
            id: notificationToast
            anchors.right: parent.right
            anchors.rightMargin: 20
            anchors.bottom: parent.bottom
            anchors.bottomMargin: 20
            width: Math.min(implicitWidth, parent.width - 40)
            z: 2600
        }

        ProjectFileDialogs {
            id: projectDialogs
            onImportNetCdfRequested: function (sourceFile, targetFile) {
                globe.importNetCdf(sourceFile, targetFile);
            }
            onTerrainOpenRequested: function (file) {
                globe.openTerrainFile(file);
            }
            onSensorOpenRequested: function (file) {
                globe.openMareographFile(file);
            }
            onSensorSaveRequested: function (file, pendingName) {
                root.saveMareographs(file, pendingName);
            }
            onSensorSaveCancelled: function (pendingName) {
                if (pendingName.length > 0)
                    mareographEditor.restoreName(pendingName);
            }
            onSourceBlockOpenRequested: function (file) {
                globe.openSourceBlockFile(file);
            }
            onSourceBlockSaveRequested: function (file, finishEditing) {
                if (globe.saveSourceBlocksAs(file) && finishEditing)
                    sourceBlockOverlay.completeEditing();
            }
            onWaveResultSaveRequested: function (file) {
                globe.saveWaveResultAs(file);
            }
            onWaveResultOpenRequested: function (file) {
                globe.openWaveResultFile(file);
                waveResultPanel.present();
            }
        }

        LoadingOverlay {
            id: loadingOverlay
            anchors.fill: parent
            z: 1000
            visible: globe.loading
            message: globe.loadingMessage
            progress: globe.loadingProgress
            elapsedSeconds: root.buildElapsedSeconds
            targetCellCount: root.formatInteger(
                                 20 * Math.pow(4, globe.subdivision))
        }

        MareographEditor {
            id: mareographEditor
            anchors.fill: parent
            z: 4000
            latitude: globe.pendingMareographLatitude
            longitude: globe.pendingMareographLongitude
            numberLocale: root.numberLocale
            onAccepted: function (name) {
                root.acceptMareograph(name);
            }
        }

        HelpInfoDialog {
            id: helpInfoDialog
            anchors.fill: parent
            z: 4050
            globeView: globe
            numberLocale: root.numberLocale
        }

        WindowResizeHandles {
            anchors.fill: parent
            z: 3000
            resizable: root.visibility !== Window.Maximized
            onResizeRequested: function (edges) {
                root.startSystemResize(edges);
            }
        }

        Connections {
            target: globe

            function onLoadingChanged() {
                root.synchronizeBuildClock();
            }

            function onRefiningChanged() {
                root.synchronizeBuildClock();
            }

            function onSelectionChanged() {
                if (globe.selectedCell < 0)
                    return;
                coordinatePanel.setCoordinates(
                            globe.selectedLatitude,
                            globe.selectedLongitude);
            }

            function onBathymetryOperationFinished(success, message) {
                notificationToast.present(message, !success);
            }

            function onSensorOperationFinished(success, message) {
                notificationToast.present(message, !success);
                if (!success && mareographEditor.visible)
                    mareographEditor.showError(message);
            }

            function onSourceBlockOperationFinished(success, message) {
                notificationToast.present(message, !success);
            }

            function onWaveSimulationOperationFinished(success, message) {
                notificationToast.present(message, !success);
            }

            function onWaveResultPresentationRequested() {
                waveResultPanel.present();
            }
        }

        Rectangle {
            anchors.fill: parent
            z: 4100
            radius: appSurface.radius
            color: "transparent"
            border.color: root.visibility === Window.Maximized
                          ? "transparent" : "#24445b"
            border.width: root.visibility === Window.Maximized ? 0 : 1
        }
    }
}
