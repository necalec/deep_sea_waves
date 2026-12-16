import QtQuick

Rectangle {
    id: panel

    required property var globeView
    property var numberLocale: Qt.locale("ru_RU")
    property bool opened: false
    property bool layoutAllowed: true

    signal saveRequested()

    function present() {
        opened = true;
    }

    function dismiss() {
        opened = false;
    }

    function formatValue(value, decimals) {
        const number = Number(value);
        return isFinite(number)
                ? number.toLocaleString(numberLocale, "f", decimals) : "—";
    }

    function formatProgress(value) {
        const number = Number(value);
        if (!isFinite(number) || number < 0)
            return "";
        return qsTr(" · %1%").arg(Math.round(
                    Math.max(0, Math.min(1, number)) * 100));
    }

    readonly property bool hasState:
        globeView.waveResultLoading
        || globeView.waveResultPreparing
        || globeView.waveResultAvailable
        || globeView.waveResultSaving
        || globeView.waveResultError.length > 0

    visible: opened && layoutAllowed && hasState
    implicitWidth: 332
    implicitHeight: content.implicitHeight + 24
    radius: 14
    color: "#f00a1727"
    border.color: "#356179"

    Column {
        id: content
        anchors.fill: parent
        anchors.margins: 12
        spacing: 9

        Text {
            width: parent.width
            text: qsTr("Результат расчёта")
            color: "#e6f2f6"
            font.pixelSize: 14
            font.weight: Font.DemiBold
        }

        Text {
            width: parent.width
            text: panel.globeView.waveResultSaving
                  ? qsTr("Сохранение файла .dswend…")
                  : panel.globeView.waveResultLoading
                    ? qsTr("Загрузка файла .dswend%1")
                          .arg(panel.formatProgress(
                                   panel.globeView.waveResultLoadingProgress))
                  : panel.globeView.waveResultPreparing
                    ? qsTr("Подготовка максимальных высот с GPU…")
                  : panel.globeView.waveResultAvailable
                  ? qsTr("t = %1 с · max |η| = %2 м")
                        .arg(panel.formatValue(
                                 panel.globeView.waveResultTimeSeconds, 3))
                        .arg(panel.formatValue(
                                 panel.globeView.waveResultMaximumMeters, 4))
                  : qsTr("Результат недоступен")
            color: panel.globeView.waveResultError.length > 0
                   ? "#ff9a9a" : "#83b6c9"
            font.pixelSize: 11
            wrapMode: Text.WordWrap
        }

        Text {
            width: parent.width
            visible: panel.globeView.waveResultAvailable
            text: qsTr("Мареографы: %1 · снимки: %2%3")
                  .arg(panel.globeView.waveResultMareographCount)
                  .arg(panel.globeView.waveResultSnapshotCount)
                  .arg(panel.globeView.waveResultSnapshotCount > 0
                       ? qsTr(" · интервал %1 с").arg(
                             panel.globeView.waveResultSnapshotIntervalSeconds)
                       : "")
            color: "#789caf"
            font.pixelSize: 10
            wrapMode: Text.WordWrap
        }

        Text {
            width: parent.width
            visible: panel.globeView.waveResultAvailable
                     && panel.globeView.waveResultSnapshotCount > 0
            text: panel.globeView.waveResultSelectedSnapshot < 0
                  ? qsTr("На карте: максимальное |η| за весь расчёт")
                  : qsTr("На карте: снимок %1 из %2 · t = %3 с")
                    .arg(panel.globeView.waveResultSelectedSnapshot + 1)
                    .arg(panel.globeView.waveResultSnapshotCount)
                    .arg(panel.formatValue(
                             panel.globeView.waveResultSelectedSnapshotTimeSeconds,
                             3))
            color: "#83b6c9"
            font.pixelSize: 10
            wrapMode: Text.WordWrap
        }

        Row {
            width: parent.width
            spacing: 6
            visible: panel.globeView.waveResultAvailable
                     && panel.globeView.waveResultSnapshotCount > 0

            AppButton {
                width: (parent.width - parent.spacing * 2) * 0.25
                height: 28
                text: qsTr("Назад")
                enabled: panel.globeView.waveResultSelectedSnapshot > 0
                onClicked: panel.globeView.showWaveResultSnapshot(
                               panel.globeView.waveResultSelectedSnapshot - 1)
            }

            AppButton {
                width: (parent.width - parent.spacing * 2) * 0.5
                height: 28
                text: qsTr("Карта максимумов")
                tone: panel.globeView.waveResultSelectedSnapshot < 0
                      ? "primary" : "neutral"
                onClicked: panel.globeView.showWaveResultOnMap()
            }

            AppButton {
                width: parent.width - x
                height: 28
                text: qsTr("Далее")
                enabled: panel.globeView.waveResultSelectedSnapshot
                         < panel.globeView.waveResultSnapshotCount - 1
                onClicked: panel.globeView.showWaveResultSnapshot(
                               panel.globeView.waveResultSelectedSnapshot + 1)
            }
        }

        Text {
            width: parent.width
            visible: panel.globeView.waveResultError.length > 0
            text: panel.globeView.waveResultError
            color: "#ff9a9a"
            font.pixelSize: 10
            wrapMode: Text.WordWrap
        }

        Row {
            width: parent.width
            spacing: 7

            AppButton {
                id: mapButton
                width: (parent.width - parent.spacing) / 2
                height: 32
                text: qsTr("Показать на карте")
                tone: "primary"
                enabled: panel.globeView.waveResultAvailable
                         && !panel.globeView.waveResultLoading
                onClicked: {
                    if (panel.globeView.showWaveResultOnMap())
                        panel.dismiss();
                }
            }

            AppButton {
                id: saveButton
                width: (parent.width - parent.spacing) / 2
                height: 32
                text: qsTr("Сохранить файл…")
                tone: "primary"
                enabled: panel.globeView.waveResultAvailable
                         && !panel.globeView.waveResultLoading
                         && !panel.globeView.waveResultSaving
                onClicked: panel.saveRequested()
            }
        }

        AppButton {
            width: parent.width
            height: 28
            text: qsTr("Закрыть панель результатов")
            onClicked: panel.dismiss()
        }
    }

    Connections {
        target: panel.globeView

        function onWaveResultStateChanged() {
            if (!panel.hasState)
                panel.opened = false;
        }
    }
}
