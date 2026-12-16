import QtQuick

Rectangle {
    id: panel

    required property var globeView
    property var numberLocale: Qt.locale("ru_RU")
    property string timerErrorText: ""
    property string snapshotErrorText: ""
    property bool suppressTimerCommit: false
    property bool suppressSnapshotCommit: false
    property bool expanded: false

    signal resultRequested()

    readonly property bool timerReached:
        globeView.waveSimulationEndTimeEnabled
        && globeView.waveSimulationInitialized
        && globeView.waveSimulationTimeSeconds
               >= globeView.waveSimulationEndTimeSeconds - 0.000001
    readonly property bool snapshotSettingsEditable:
        !globeView.waveSimulationRunning
        && globeView.waveSimulationTimeSeconds <= 0.000001
    readonly property bool timerSettingsEditable:
        !globeView.waveSimulationRunning

    function formatSeconds(value) {
        const number = Number(value);
        return isFinite(number)
                ? number.toLocaleString(numberLocale, "f", 0) : "—";
    }

    function formatRealDuration(value) {
        const number = Number(value);
        if (!isFinite(number) || number < 0)
            return "—";
        const tenths = Math.floor(number * 10);
        const hours = Math.floor(tenths / 36000);
        const minutes = Math.floor(tenths / 600) % 60;
        const seconds = (tenths % 600) / 10;
        const minuteText = (hours > 0 && minutes < 10 ? "0" : "")
                           + String(minutes);
        const secondText = (seconds < 10 ? "0" : "")
                           + seconds.toLocaleString(numberLocale, "f", 1);
        return hours > 0
                ? String(hours) + ":" + minuteText + ":" + secondText
                : minuteText + ":" + secondText;
    }

    function synchronizeTimerInput() {
        if (timerInput.activeFocus)
            return;
        suppressTimerCommit = true;
        timerInput.text = String(globeView.waveSimulationEndTimeSeconds);
        suppressTimerCommit = false;
        timerErrorText = "";
    }

    function restoreTimerInput() {
        suppressTimerCommit = true;
        timerInput.text = String(globeView.waveSimulationEndTimeSeconds);
        timerInput.focus = false;
        suppressTimerCommit = false;
        timerErrorText = "";
    }

    function commitTimerInput(enabled) {
        const text = timerInput.text.trim();
        const seconds = Number(text);
        if (text.length === 0 || !isFinite(seconds)
                || Math.floor(seconds) !== seconds
                || seconds < 1 || seconds > 2147483647) {
            if (!enabled) {
                restoreTimerInput();
                return true;
            }
            timerErrorText = qsTr("Введите целое число секунд больше нуля.");
            return false;
        }
        if (!globeView.setWaveSimulationEndTime(enabled, seconds)) {
            timerErrorText = qsTr("Не удалось применить таймер.");
            return false;
        }
        suppressTimerCommit = true;
        timerInput.text = String(globeView.waveSimulationEndTimeSeconds);
        suppressTimerCommit = false;
        timerErrorText = "";
        return true;
    }

    function focusTimerInput() {
        timerInput.forceActiveFocus();
        timerInput.selectAll();
    }

    function toggleTimer() {
        if (globeView.waveSimulationEndTimeEnabled) {
            globeView.setWaveSimulationEndTime(
                        false, globeView.waveSimulationEndTimeSeconds);
            restoreTimerInput();
            return;
        }
        if (!commitTimerInput(true))
            focusTimerInput();
    }

    function synchronizeSnapshotInput() {
        if (snapshotInput.activeFocus)
            return;
        suppressSnapshotCommit = true;
        snapshotInput.text = String(globeView.waveSnapshotIntervalSeconds);
        suppressSnapshotCommit = false;
        snapshotErrorText = "";
    }

    function restoreSnapshotInput() {
        suppressSnapshotCommit = true;
        snapshotInput.text = String(globeView.waveSnapshotIntervalSeconds);
        snapshotInput.focus = false;
        suppressSnapshotCommit = false;
        snapshotErrorText = "";
    }

    function commitSnapshotInput(enabled) {
        const text = snapshotInput.text.trim();
        const seconds = Number(text);
        if (text.length === 0 || !isFinite(seconds)
                || Math.floor(seconds) !== seconds
                || seconds < 1 || seconds > 2147483647) {
            if (!enabled) {
                restoreSnapshotInput();
                return true;
            }
            snapshotErrorText = qsTr(
                        "Введите целый интервал снимков больше нуля.");
            return false;
        }
        if (!globeView.setWaveSnapshotCapture(enabled, seconds)) {
            snapshotErrorText = qsTr(
                        "Интервал можно изменить только до начала расчёта.");
            return false;
        }
        suppressSnapshotCommit = true;
        snapshotInput.text = String(globeView.waveSnapshotIntervalSeconds);
        suppressSnapshotCommit = false;
        snapshotErrorText = "";
        return true;
    }

    function focusSnapshotInput() {
        snapshotInput.forceActiveFocus();
        snapshotInput.selectAll();
    }

    function toggleSnapshotCapture() {
        if (!snapshotSettingsEditable)
            return;
        const enabled = !globeView.waveSnapshotCaptureEnabled;
        if (!commitSnapshotInput(enabled) && enabled)
            focusSnapshotInput();
    }

    implicitWidth: 332
    implicitHeight: content.implicitHeight + 24
    radius: 14
    color: "#e60a1727"
    border.color: panelHeaderMouse.containsMouse ? "#3b6b82" : "#28475f"

    Column {
        id: content
        anchors.fill: parent
        anchors.margins: 12
        spacing: 8

        Item {
            id: panelHeader
            width: parent.width
            height: 20

            Row {
                anchors.fill: parent
                spacing: 8

                Text {
                    width: Math.max(0, parent.width - timeLabel.width
                                       - parent.spacing)
                    text: panel.expanded
                          ? qsTr("Расчёт волн  ▴")
                          : qsTr("Расчёт волн  ▾")
                    color: "#e8f3f7"
                    font.pixelSize: 14
                    font.weight: Font.DemiBold
                    elide: Text.ElideRight
                    clip: true
                }

                Text {
                    id: timeLabel
                    text: panel.globeView.waveSimulationEndTimeEnabled
                          ? qsTr("t = %1 / %2 с")
                                .arg(panel.formatSeconds(
                                         panel.globeView.waveSimulationTimeSeconds))
                                .arg(panel.formatSeconds(
                                         panel.globeView.waveSimulationEndTimeSeconds))
                          : qsTr("t = %1 с").arg(
                                panel.formatSeconds(
                                    panel.globeView.waveSimulationTimeSeconds))
                    color: "#65c9e6"
                    font.pixelSize: 12
                }
            }

            MouseArea {
                id: panelHeaderMouse
                anchors.fill: parent
                hoverEnabled: true
                cursorShape: Qt.PointingHandCursor
                onClicked: panel.expanded = !panel.expanded
            }
        }

        Text {
            width: parent.width
            visible: panel.expanded
            text: qsTr("Модель: %1").arg(
                      panel.globeView.waveCalculationModelName)
            color: "#83a9bf"
            font.pixelSize: 10
            elide: Text.ElideRight
        }

        Text {
            width: parent.width
            visible: panel.expanded
                     && (panel.globeView.waveSimulationInitialized
                         || panel.globeView.waveSimulationRealTimeSeconds > 0)
            text: qsTr("Фактическое время расчёта: %1 · без пауз")
                  .arg(panel.formatRealDuration(
                           panel.globeView.waveSimulationRealTimeSeconds))
            color: "#8fb4c7"
            font.pixelSize: 11
        }

        Text {
            width: parent.width
            visible: panel.expanded
            text: panel.globeView.waveSimulationError.length > 0
                  ? qsTr("GPU-моделирование недоступно: %1")
                        .arg(panel.globeView.waveSimulationError)
                  : panel.globeView.waveSimulationStartPreparing
                    ? qsTr("Подготовка области блоков в фоне…")
                  : !panel.globeView.waveSimulationReady
                  ? panel.globeView.waveSimulationResourcesRequested
                    ? qsTr("Подготовка вычислительных буферов…")
                    : qsTr("Вычислительные буферы будут созданы при запуске.")
                  : !panel.globeView.waveSimulationInitialized
                    ? panel.globeView.sourceBlockCount > 0
                      ? qsTr("Запустите расчёт по расписанию блоков.")
                      : qsTr("Добавьте или откройте блоки источников.")
                    : !panel.globeView.waveVisualizationActive
                      ? qsTr("Расчёт возвращён к началу · показана батиметрия")
                    : panel.globeView.waveSimulationRunning
                      ? panel.globeView.waveSimulationUsesSourceBlocks
                        ? qsTr("Блоки движутся по расписанию · Vulkan GPU")
                        : qsTr("Тестовый расчёт выполняется на Vulkan GPU")
                      : panel.timerReached
                        ? qsTr("Достигнут предел модельного времени.")
                        : qsTr("Расчёт приостановлен")
            color: panel.globeView.waveSimulationError.length > 0
                   ? "#e5a36f" : "#789caf"
            font.pixelSize: 11
            wrapMode: Text.WordWrap
        }

        Row {
            width: parent.width
            height: 30
            spacing: 6
            visible: panel.expanded
            opacity: panel.snapshotSettingsEditable ? 1.0 : 0.58

            Rectangle {
                anchors.verticalCenter: parent.verticalCenter
                width: 18
                height: 18
                radius: 5
                color: panel.globeView.waveSnapshotCaptureEnabled
                       ? "#168bb0" : "#102536"
                border.color: snapshotToggleMouse.enabled
                              && snapshotToggleMouse.containsMouse
                              ? "#72d6e5" : "#36596d"

                Text {
                    anchors.centerIn: parent
                    text: panel.globeView.waveSnapshotCaptureEnabled ? "✓" : ""
                    color: "#ffffff"
                    font.pixelSize: 13
                    font.weight: Font.Bold
                }

                MouseArea {
                    id: snapshotToggleMouse
                    anchors.fill: parent
                    enabled: panel.snapshotSettingsEditable
                    hoverEnabled: true
                    cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
                    onClicked: panel.toggleSnapshotCapture()
                }
            }

            Text {
                anchors.verticalCenter: parent.verticalCenter
                text: qsTr("Снимки каждые")
                color: "#8fb4c7"
                font.pixelSize: 11
            }

            Rectangle {
                anchors.verticalCenter: parent.verticalCenter
                width: 72
                height: 26
                radius: 7
                color: "#102536"
                border.color: panel.snapshotErrorText.length > 0
                              ? "#ff6b6b"
                              : snapshotInput.activeFocus
                                ? "#54c8e9" : "#29495d"

                TextInput {
                    id: snapshotInput
                    anchors.fill: parent
                    anchors.margins: 5
                    text: String(panel.globeView.waveSnapshotIntervalSeconds)
                    enabled: panel.snapshotSettingsEditable
                    color: "#eef8fc"
                    selectionColor: "#168bb0"
                    selectedTextColor: "#ffffff"
                    horizontalAlignment: TextInput.AlignHCenter
                    verticalAlignment: TextInput.AlignVCenter
                    selectByMouse: true
                    inputMethodHints: Qt.ImhDigitsOnly
                    validator: IntValidator { bottom: 1; top: 2147483647 }
                    onAccepted: {
                        if (panel.commitSnapshotInput(
                                    panel.globeView.waveSnapshotCaptureEnabled))
                            focus = false;
                    }
                    onActiveFocusChanged: {
                        if (!activeFocus && !panel.suppressSnapshotCommit)
                            panel.commitSnapshotInput(
                                panel.globeView.waveSnapshotCaptureEnabled);
                    }
                    Keys.onEscapePressed: function (event) {
                        panel.restoreSnapshotInput();
                        event.accepted = true;
                    }
                }
            }

            Text {
                anchors.verticalCenter: parent.verticalCenter
                text: qsTr("с модельного времени")
                color: "#66899d"
                font.pixelSize: 10
            }
        }

        Text {
            width: parent.width
            visible: panel.expanded && panel.snapshotErrorText.length > 0
            text: panel.snapshotErrorText
            color: "#ff8d8d"
            font.pixelSize: 10
            wrapMode: Text.WordWrap
        }

        Row {
            width: parent.width
            height: 30
            spacing: 6
            visible: panel.expanded
            opacity: panel.timerSettingsEditable ? 1.0 : 0.58

            Rectangle {
                id: timerToggle
                anchors.verticalCenter: parent.verticalCenter
                width: 18
                height: 18
                radius: 5
                color: panel.globeView.waveSimulationEndTimeEnabled
                       ? "#168bb0" : "#102536"
                border.color: timerMouse.enabled && timerMouse.containsMouse
                              ? "#72d6e5" : "#36596d"

                Text {
                    anchors.centerIn: parent
                    text: panel.globeView.waveSimulationEndTimeEnabled
                          ? "✓" : ""
                    color: "#ffffff"
                    font.pixelSize: 13
                    font.weight: Font.Bold
                }

                MouseArea {
                    id: timerMouse
                    anchors.fill: parent
                    enabled: panel.timerSettingsEditable
                    hoverEnabled: true
                    cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
                    onClicked: panel.toggleTimer()
                }
            }

            Text {
                id: timerLabel
                anchors.verticalCenter: parent.verticalCenter
                text: qsTr("Остановить на t =")
                color: "#8fb4c7"
                font.pixelSize: 11
            }

            Rectangle {
                id: timerInputFrame
                anchors.verticalCenter: parent.verticalCenter
                width: 72
                height: 26
                radius: 7
                color: "#102536"
                opacity: panel.globeView.waveSimulationEndTimeEnabled
                         ? 1.0 : 0.72
                border.color: panel.timerErrorText.length > 0
                              ? "#ff6b6b"
                              : timerInput.activeFocus
                                ? "#54c8e9" : "#29495d"

                TextInput {
                    id: timerInput
                    anchors.fill: parent
                    anchors.margins: 5
                    text: String(panel.globeView.waveSimulationEndTimeSeconds)
                    enabled: panel.timerSettingsEditable
                    color: "#eef8fc"
                    selectionColor: "#168bb0"
                    selectedTextColor: "#ffffff"
                    horizontalAlignment: TextInput.AlignHCenter
                    verticalAlignment: TextInput.AlignVCenter
                    selectByMouse: true
                    inputMethodHints: Qt.ImhDigitsOnly
                    validator: IntValidator {
                        bottom: 1
                        top: 2147483647
                    }
                    onAccepted: {
                        if (panel.commitTimerInput(
                                    panel.globeView.waveSimulationEndTimeEnabled))
                            focus = false;
                    }
                    onActiveFocusChanged: {
                        if (!activeFocus && !panel.suppressTimerCommit)
                            panel.commitTimerInput(
                                panel.globeView.waveSimulationEndTimeEnabled);
                    }
                    Keys.onEscapePressed: function (event) {
                        panel.restoreTimerInput();
                        event.accepted = true;
                    }
                }
            }

            Text {
                id: timerUnit
                anchors.verticalCenter: parent.verticalCenter
                text: qsTr("с")
                color: "#8fb4c7"
                font.pixelSize: 11
            }

            Text {
                anchors.verticalCenter: parent.verticalCenter
                width: parent.width - timerToggle.width - timerLabel.width
                       - timerInputFrame.width - timerUnit.width
                       - parent.spacing * 4
                text: panel.globeView.waveSimulationEndTimeEnabled
                      ? panel.globeView.waveSimulationInitialized
                        ? qsTr("ост. %1 с").arg(
                              panel.formatSeconds(Math.max(
                                  0,
                                  panel.globeView.waveSimulationEndTimeSeconds
                                  - panel.globeView.waveSimulationTimeSeconds)))
                        : qsTr("включён")
                      : qsTr("без лимита")
                color: panel.timerReached ? "#61d6a5" : "#66899d"
                font.pixelSize: 10
                horizontalAlignment: Text.AlignRight
                elide: Text.ElideRight
            }
        }

        Text {
            width: parent.width
            visible: panel.expanded && panel.timerErrorText.length > 0
            text: panel.timerErrorText
            color: "#ff8d8d"
            font.pixelSize: 10
            wrapMode: Text.WordWrap
        }

        Row {
            width: parent.width
            spacing: 8
            visible: panel.expanded

            AppButton {
                id: blockRunButton
                width: Math.floor((parent.width - 16) * 0.42)
                height: 32
                text: panel.globeView.waveSimulationResourcesRequested
                      && !panel.globeView.waveSimulationReady
                      ? qsTr("Подготовка GPU…")
                      : panel.globeView.waveSimulationStartPreparing
                        ? qsTr("Подготовка блоков…")
                      : qsTr("Расчёт по блокам")
                tone: "primary"
                fontPixelSize: 10
                enabled: panel.globeView.sourceBlockCount > 0
                         && !panel.globeView.waveSimulationStartPreparing
                         && !(panel.globeView.waveSimulationResourcesRequested
                              && !panel.globeView.waveSimulationReady)
                         && !panel.globeView.waveResultPreparing
                         && !panel.globeView.waveResultSaving
                         && !panel.globeView.waveResultLoading
                onClicked: {
                    if (!panel.commitTimerInput(
                                panel.globeView.waveSimulationEndTimeEnabled)) {
                        panel.focusTimerInput();
                        return;
                    }
                    if (!panel.commitSnapshotInput(
                                panel.globeView.waveSnapshotCaptureEnabled)) {
                        panel.focusSnapshotInput();
                        return;
                    }
                    panel.globeView.startWaveSimulationFromBlocks();
                }
            }

            AppButton {
                id: runButton
                width: Math.floor((parent.width - 16) * 0.30)
                height: 32
                text: panel.globeView.waveSimulationRunning
                      ? qsTr("Завершить") : qsTr("Продолжить")
                tone: panel.globeView.waveSimulationRunning
                      ? "warning" : "primary"
                fontPixelSize: 10
                enabled: panel.globeView.waveSimulationInitialized
                         && !panel.globeView.waveSimulationStartPreparing
                         && (!panel.timerReached
                             || panel.globeView.waveSimulationRunning)
                         && !panel.globeView.waveResultPreparing
                         && !panel.globeView.waveResultSaving
                         && !panel.globeView.waveResultLoading
                onClicked: {
                    if (panel.globeView.waveSimulationRunning) {
                        panel.globeView.finalizeWaveSimulationResult();
                        return;
                    }
                    if (!panel.commitTimerInput(
                                panel.globeView.waveSimulationEndTimeEnabled)) {
                        panel.focusTimerInput();
                        return;
                    }
                    if (!panel.commitSnapshotInput(
                                panel.globeView.waveSnapshotCaptureEnabled)) {
                        panel.focusSnapshotInput();
                        return;
                    }
                    panel.globeView.setWaveSimulationRunning(true);
                }
            }

            AppButton {
                width: parent.width - blockRunButton.width
                       - runButton.width - 16
                height: 32
                text: qsTr("К началу")
                fontPixelSize: 10
                enabled: panel.globeView.waveSimulationInitialized
                         || (panel.globeView.waveResultAvailable
                             && panel.globeView.waveVisualizationActive)
                onClicked: {
                    if (!panel.commitTimerInput(
                                panel.globeView.waveSimulationEndTimeEnabled))
                        panel.restoreTimerInput();
                    panel.globeView.resetWaveSimulation();
                }
            }
        }

        Column {
            width: parent.width
            spacing: 5
            visible: panel.expanded

            Text {
                text: qsTr("Слой высоты волн на карте")
                color: "#789caf"
                font.pixelSize: 10
            }

            Row {
                width: parent.width
                spacing: 6

                AppButton {
                    width: (parent.width - parent.spacing) / 2
                    height: 28
                    text: qsTr("Текущее поле")
                    tone: !panel.globeView.waveMaximumDisplay
                          ? "primary" : "neutral"
                    enabled: panel.globeView.waveVisualizationActive
                    onClicked: panel.globeView.setWaveMaximumDisplay(false)
                }

                AppButton {
                    width: (parent.width - parent.spacing) / 2
                    height: 28
                    text: qsTr("Максимум за время")
                    tone: panel.globeView.waveMaximumDisplay
                          ? "primary" : "neutral"
                    enabled: panel.globeView.waveVisualizationActive
                    onClicked: panel.globeView.setWaveMaximumDisplay(true)
                }
            }
        }


        AppButton {
            readonly property bool hasResultState:
                panel.globeView.waveResultLoading
                || panel.globeView.waveResultAvailable
                || panel.globeView.waveResultPreparing
                || panel.globeView.waveResultSaving
                || panel.globeView.waveResultError.length > 0

            readonly property bool canFinalize:
                panel.globeView.waveSimulationInitialized
                && panel.globeView.waveSimulationTimeSeconds > 0

            width: parent.width
            height: visible ? 28 : 0
            visible: panel.expanded && (hasResultState || canFinalize)
            text: panel.globeView.waveResultLoading
                  ? qsTr("Загрузка результата…")
                  : panel.globeView.waveResultSaving
                    ? qsTr("Сохранение результата…")
                  : panel.globeView.waveResultPreparing
                    ? qsTr("Подготовка результата…")
                  : panel.globeView.waveResultError.length > 0
                    && !panel.globeView.waveResultAvailable
                    ? qsTr("Открыть сведения об ошибке…")
                  : hasResultState
                    ? qsTr("Открыть результаты расчёта…")
                    : qsTr("Завершить расчёт и подготовить результат")
            tone: "neutral"
            onClicked: {
                if (hasResultState)
                    panel.resultRequested();
                else
                    panel.globeView.finalizeWaveSimulationResult();
            }
        }
    }

    Connections {
        target: panel.globeView

        function onWaveSimulationEndTimeChanged() {
            panel.synchronizeTimerInput();
        }

        function onWaveSnapshotCaptureSettingsChanged() {
            panel.synchronizeSnapshotInput();
        }
    }

    Component.onCompleted: {
        synchronizeTimerInput();
        synchronizeSnapshotInput();
    }
}
