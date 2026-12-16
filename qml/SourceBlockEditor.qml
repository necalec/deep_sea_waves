pragma ComponentBehavior: Bound
import QtQuick

Rectangle {
    id: editor

    property int blockIndex: -1
    property int blockCount: 0
    property var corners: []
    property var intervals: []
    property string fileName: ""
    property bool placing: false
    property var numberLocale: Qt.locale("ru_RU")
    property int selectedInterval: 0
    property int editingDirection: 1
    property int editBlockIndex: -1
    property int editIntervalIndex: -1
    property string validationMessage: ""
    property bool suppressFocusCommit: false
    property bool lastCommitAccepted: false

    readonly property var currentInterval:
        selectedInterval >= 0 && selectedInterval < intervals.length
        ? intervals[selectedInterval] : null

    signal intervalCommitted(int blockIndex, int intervalIndex,
                             int startSeconds, int endSeconds, int direction,
                             real heightMeters)
    signal intervalAddRequested(int blockIndex)
    signal intervalDeleteRequested(int blockIndex, int intervalIndex)
    signal addRequested()
    signal deleteRequested()
    signal finishRequested()
    signal closeRequested()

    function formatCoordinate(value) {
        const number = Number(value);
        return isFinite(number)
                ? (number >= 0 ? "+" : "")
                  + number.toLocaleString(numberLocale, "f", 5) + "°"
                : "—";
    }

    function formatInterval(interval) {
        if (!interval)
            return "—";
        const start = Number(interval.startTimeSeconds);
        const end = Number(interval.endTimeSeconds);
        const span = start === end ? String(start)
                                   : qsTr("%1–%2").arg(start).arg(end);
        const height = Number(interval.heightMeters)
                .toLocaleString(numberLocale, "g", 8);
        return qsTr("%1 с  ·  %2  ·  %3 м")
                .arg(span)
                .arg(Number(interval.direction) > 0
                     ? qsTr("↑ Подъём") : qsTr("↓ Опускание"))
                .arg(height);
    }

    function synchronizeInterval() {
        if (selectedInterval >= intervals.length)
            selectedInterval = Math.max(0, intervals.length - 1);
        if (!currentInterval)
            return;
        if (!startInput.activeFocus)
            startInput.text = String(currentInterval.startTimeSeconds);
        if (!endInput.activeFocus)
            endInput.text = String(currentInterval.endTimeSeconds);
        if (!heightInput.activeFocus)
            heightInput.text = Number(currentInterval.heightMeters)
                    .toLocaleString(numberLocale, "g", 17);
        if (!startInput.activeFocus && !endInput.activeFocus
                && !heightInput.activeFocus) {
            editingDirection = Number(currentInterval.direction) >= 0 ? 1 : -1;
            editBlockIndex = blockIndex;
            editIntervalIndex = selectedInterval;
        }
    }

    function beginIntervalEdit() {
        editBlockIndex = blockIndex;
        editIntervalIndex = selectedInterval;
    }

    function restoreInterval() {
        suppressFocusCommit = true;
        startInput.focus = false;
        endInput.focus = false;
        heightInput.focus = false;
        validationMessage = "";
        synchronizeInterval();
        suppressFocusCommit = false;
    }

    function releaseEditorFocus(commitPending) {
        if (commitPending && !commitInterval())
            return false;
        suppressFocusCommit = true;
        startInput.focus = false;
        endInput.focus = false;
        heightInput.focus = false;
        suppressFocusCommit = false;
        return true;
    }

    function selectInterval(index) {
        if (!releaseEditorFocus(true))
            return false;
        selectedInterval = Math.max(0, Math.min(index, intervals.length - 1));
        beginIntervalEdit();
        synchronizeInterval();
        return true;
    }

    function adoptIntervalAfterModelChange(index) {
        releaseEditorFocus(false);
        selectedInterval = Math.max(0, Math.min(index, intervals.length - 1));
        beginIntervalEdit();
        synchronizeInterval();
    }

    function commitInterval() {
        if (placing || editBlockIndex < 0 || editIntervalIndex < 0)
            return false;
        const start = Number(startInput.text);
        const end = Number(endInput.text);
        const height = Number.fromLocaleString(numberLocale, heightInput.text);
        if (!isFinite(start) || !isFinite(end)
                || Math.floor(start) !== start || Math.floor(end) !== end
                || start < 0 || end < start
                || start > 2147483647 || end > 2147483647) {
            validationMessage = qsTr(
                        "Нужны целые секунды; конец должен быть не раньше начала.");
            return false;
        }
        if (!isFinite(height) || height <= 0 || height > 1000000) {
            validationMessage = qsTr(
                        "Высота должна быть больше 0 и не превышать 1 000 000 м.");
            return false;
        }
        validationMessage = "";
        lastCommitAccepted = false;
        intervalCommitted(editBlockIndex, editIntervalIndex,
                          start, end, editingDirection, height);
        if (!lastCommitAccepted) {
            restoreInterval();
            return false;
        }
        return true;
    }

    onBlockIndexChanged: {
        if (startInput.activeFocus || endInput.activeFocus
                || heightInput.activeFocus)
            commitInterval();
        releaseEditorFocus(false);
        selectedInterval = 0;
        beginIntervalEdit();
        validationMessage = "";
        synchronizeInterval();
    }
    onIntervalsChanged: synchronizeInterval()
    onSelectedIntervalChanged: {
        beginIntervalEdit();
        validationMessage = "";
        synchronizeInterval();
    }
    Component.onCompleted: synchronizeInterval()

    width: 390
    implicitHeight: 508
    radius: 14
    color: "#f20a1727"
    border.color: "#b46a25"
    border.width: 1

    Column {
        anchors.fill: parent
        anchors.margins: 12
        spacing: 6

        Text {
            text: editor.placing
                  ? qsTr("Размещение нового блока")
                  : qsTr("Блок № %1 из %2")
                        .arg(editor.blockIndex + 1)
                        .arg(editor.blockCount)
            color: "#fff1d0"
            font.pixelSize: 15
            font.weight: Font.DemiBold
        }

        Text {
            width: parent.width
            text: editor.fileName.length > 0
                  ? qsTr("Файл: %1").arg(editor.fileName)
                  : qsTr("Файл ещё не выбран")
            color: editor.fileName.length > 0 ? "#8dc3d8" : "#e3a85d"
            font.pixelSize: 10
            elide: Text.ElideMiddle
        }

        Text {
            text: qsTr("Углы · широта, долгота")
            color: "#9ebdcc"
            font.pixelSize: 11
        }

        Rectangle {
            width: parent.width
            height: 68
            radius: 8
            color: "#0d2231"
            border.color: "#29495d"

            Column {
                anchors.fill: parent
                anchors.margins: 6
                spacing: 2

                Repeater {
                    model: editor.corners ? editor.corners.length : 0

                    delegate: Row {
                        id: cornerRow
                        required property int index
                        property var corner: editor.corners[index]
                        width: parent.width
                        spacing: 6

                        Text {
                            width: 18
                            text: cornerRow.index + 1
                            color: "#f0a32f"
                            font.pixelSize: 10
                            font.weight: Font.Bold
                            horizontalAlignment: Text.AlignHCenter
                        }
                        Text {
                            width: 145
                            text: qsTr("φ  %1").arg(
                                      editor.formatCoordinate(
                                          cornerRow.corner.latitude))
                            color: "#c8dce5"
                            font.pixelSize: 10
                        }
                        Text {
                            text: qsTr("λ  %1").arg(
                                      editor.formatCoordinate(
                                          cornerRow.corner.longitude))
                            color: "#c8dce5"
                            font.pixelSize: 10
                        }
                    }
                }
            }
        }

        Text {
            text: qsTr("Движение дна · интервалы включают обе границы")
            color: "#9ebdcc"
            font.pixelSize: 11
        }

        ListView {
            id: intervalList
            width: parent.width
            height: 64
            clip: true
            spacing: 3
            model: editor.intervals ? editor.intervals : []
            currentIndex: editor.selectedInterval

            delegate: Rectangle {
                id: intervalRow
                required property int index
                required property var modelData
                width: intervalList.width
                height: 29
                radius: 7
                color: intervalRow.index === editor.selectedInterval
                       ? "#4e391d" : intervalMouse.containsMouse
                         ? "#17364a" : "#102536"
                border.color: intervalRow.index === editor.selectedInterval
                              ? "#e4a442" : "#29495d"

                Text {
                    anchors.left: parent.left
                    anchors.leftMargin: 10
                    anchors.verticalCenter: parent.verticalCenter
                    text: qsTr("%1. %2")
                          .arg(intervalRow.index + 1)
                          .arg(editor.formatInterval(intervalRow.modelData))
                    color: "#dcebf2"
                    font.pixelSize: 10
                }

                MouseArea {
                    id: intervalMouse
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.ArrowCursor
                    onClicked: {
                        const targetIndex = intervalRow.index;
                        editor.selectInterval(targetIndex);
                    }
                }
            }
        }

        Row {
            width: parent.width
            height: 52
            spacing: 6

            Column {
                width: 68
                spacing: 2
                Text { text: qsTr("Начало, с"); color: "#789caf"; font.pixelSize: 9 }
                Rectangle {
                    width: parent.width; height: 34; radius: 7
                    color: "#102536"
                    border.color: startInput.activeFocus ? "#f0a32f" : "#36556a"
                    TextInput {
                        id: startInput
                        anchors.fill: parent
                        anchors.leftMargin: 7
                        anchors.rightMargin: 7
                        verticalAlignment: TextInput.AlignVCenter
                        enabled: !editor.placing && editor.currentInterval !== null
                        color: enabled ? "#f3f8fa" : "#66899d"
                        selectionColor: "#9b5e20"
                        selectedTextColor: "#ffffff"
                        font.pixelSize: 12
                        inputMethodHints: Qt.ImhDigitsOnly
                        validator: IntValidator { bottom: 0; top: 2147483647 }
                        onActiveFocusChanged: {
                            if (activeFocus)
                                editor.beginIntervalEdit();
                            else if (!editor.suppressFocusCommit)
                                editor.commitInterval();
                        }
                        onAccepted: editor.commitInterval()
                    }
                }
            }

            Column {
                width: 68
                spacing: 2
                Text { text: qsTr("Конец, с"); color: "#789caf"; font.pixelSize: 9 }
                Rectangle {
                    width: parent.width; height: 34; radius: 7
                    color: "#102536"
                    border.color: endInput.activeFocus ? "#f0a32f" : "#36556a"
                    TextInput {
                        id: endInput
                        anchors.fill: parent
                        anchors.leftMargin: 7
                        anchors.rightMargin: 7
                        verticalAlignment: TextInput.AlignVCenter
                        enabled: !editor.placing && editor.currentInterval !== null
                        color: enabled ? "#f3f8fa" : "#66899d"
                        selectionColor: "#9b5e20"
                        selectedTextColor: "#ffffff"
                        font.pixelSize: 12
                        inputMethodHints: Qt.ImhDigitsOnly
                        validator: IntValidator { bottom: 0; top: 2147483647 }
                        onActiveFocusChanged: {
                            if (activeFocus)
                                editor.beginIntervalEdit();
                            else if (!editor.suppressFocusCommit)
                                editor.commitInterval();
                        }
                        onAccepted: editor.commitInterval()
                    }
                }
            }

            Column {
                width: 84
                spacing: 2
                Text { text: qsTr("Высота, м"); color: "#789caf"; font.pixelSize: 9 }
                Rectangle {
                    width: parent.width; height: 34; radius: 7
                    color: "#102536"
                    border.color: heightInput.activeFocus ? "#f0a32f" : "#36556a"
                    TextInput {
                        id: heightInput
                        anchors.fill: parent
                        anchors.leftMargin: 7
                        anchors.rightMargin: 7
                        verticalAlignment: TextInput.AlignVCenter
                        enabled: !editor.placing && editor.currentInterval !== null
                        color: enabled ? "#f3f8fa" : "#66899d"
                        selectionColor: "#9b5e20"
                        selectedTextColor: "#ffffff"
                        font.pixelSize: 11
                        inputMethodHints: Qt.ImhFormattedNumbersOnly
                        validator: DoubleValidator {
                            bottom: 0.000001
                            top: 1000000.0
                            decimals: 6
                            locale: editor.numberLocale.name
                        }
                        onActiveFocusChanged: {
                            if (activeFocus)
                                editor.beginIntervalEdit();
                            else if (!editor.suppressFocusCommit)
                                editor.commitInterval();
                        }
                        onAccepted: editor.commitInterval()
                    }
                }
            }

            Column {
                width: 128
                spacing: 2
                Text { text: qsTr("Направление"); color: "#789caf"; font.pixelSize: 9 }
                Rectangle {
                    width: parent.width; height: 34; radius: 7
                    color: directionMouse.containsMouse ? "#17435a" : "#123247"
                    border.color: "#2f6c86"
                    opacity: directionMouse.enabled ? 1.0 : 0.45
                    Text {
                        anchors.centerIn: parent
                        text: editor.editingDirection > 0
                              ? qsTr("↑ Подъём") : qsTr("↓ Опускание")
                        color: editor.editingDirection > 0 ? "#8fe0e3" : "#8db8ff"
                        font.pixelSize: 10
                    }
                    MouseArea {
                        id: directionMouse
                        anchors.fill: parent
                        enabled: !editor.placing && editor.currentInterval !== null
                        hoverEnabled: true
                        cursorShape: Qt.ArrowCursor
                        onClicked: {
                            editor.editingDirection *= -1;
                            editor.commitInterval();
                        }
                    }
                }
            }
        }

        Text {
            width: parent.width
            height: 14
            text: editor.validationMessage
            color: "#ff9b87"
            font.pixelSize: 9
            elide: Text.ElideRight
        }

        Row {
            spacing: 7

            Rectangle {
                width: 115; height: 32; radius: 8
                color: applyMouse.containsMouse ? "#1a6a78" : "#164451"
                border.color: "#43a6b2"
                Text { anchors.centerIn: parent; text: qsTr("Применить"); color: "#e5f6f7"; font.pixelSize: 10 }
                MouseArea {
                    id: applyMouse; anchors.fill: parent; hoverEnabled: true
                    enabled: !editor.placing && editor.currentInterval !== null
                    cursorShape: Qt.ArrowCursor
                    onClicked: editor.commitInterval()
                }
            }
            Rectangle {
                width: 115; height: 32; radius: 8
                color: addIntervalMouse.containsMouse ? "#81531e" : "#543818"
                border.color: "#c88834"
                Text { anchors.centerIn: parent; text: qsTr("+ Интервал"); color: "#fff0c8"; font.pixelSize: 10 }
                MouseArea {
                    id: addIntervalMouse; anchors.fill: parent; hoverEnabled: true
                    enabled: !editor.placing && editor.blockIndex >= 0
                    cursorShape: Qt.ArrowCursor
                    onClicked: {
                        if (editor.releaseEditorFocus(true))
                            editor.intervalAddRequested(editor.blockIndex);
                    }
                }
            }
            Rectangle {
                width: 115; height: 32; radius: 8
                enabled: !editor.placing && editor.intervals.length > 1
                opacity: enabled ? 1.0 : 0.45
                color: removeIntervalMouse.containsMouse ? "#77303a" : "#49232b"
                border.color: "#a94c5a"
                Text { anchors.centerIn: parent; text: qsTr("− Интервал"); color: "#ffdbe0"; font.pixelSize: 10 }
                MouseArea {
                    id: removeIntervalMouse; anchors.fill: parent
                    enabled: parent.enabled; hoverEnabled: true
                    cursorShape: Qt.ArrowCursor
                    onClicked: {
                        const removingBlock = editor.blockIndex;
                        const removingInterval = editor.selectedInterval;
                        editor.releaseEditorFocus(false);
                        editor.intervalDeleteRequested(removingBlock,
                                                       removingInterval);
                    }
                }
            }
        }

        Row {
            spacing: 7
            Rectangle {
                width: 176; height: 32; radius: 8
                color: addBlockMouse.containsMouse ? "#81531e" : "#543818"
                border.color: "#c88834"
                Text { anchors.centerIn: parent; text: qsTr("Добавить блок"); color: "#fff0c8"; font.pixelSize: 10 }
                MouseArea {
                    id: addBlockMouse; anchors.fill: parent; hoverEnabled: true
                    cursorShape: Qt.ArrowCursor
                    onClicked: {
                        if (editor.releaseEditorFocus(true))
                            editor.addRequested();
                    }
                }
            }
            Rectangle {
                width: 176; height: 32; radius: 8
                enabled: !editor.placing && editor.blockIndex >= 0
                opacity: enabled ? 1.0 : 0.45
                color: deleteBlockMouse.containsMouse ? "#77303a" : "#49232b"
                border.color: "#a94c5a"
                Text { anchors.centerIn: parent; text: qsTr("Удалить блок"); color: "#ffdbe0"; font.pixelSize: 10 }
                MouseArea {
                    id: deleteBlockMouse; anchors.fill: parent
                    enabled: parent.enabled; hoverEnabled: true
                    cursorShape: Qt.ArrowCursor
                    onClicked: {
                        editor.releaseEditorFocus(false);
                        editor.deleteRequested();
                    }
                }
            }
        }

        AppButton {
            width: parent.width; height: 34; radius: 9
            text: qsTr("Сохранить блоки и завершить")
            tone: "primary"
            fontWeight: Font.DemiBold
            onClicked: {
                if (editor.releaseEditorFocus(true))
                    editor.finishRequested();
            }
        }

        AppButton {
            width: parent.width; height: 34; radius: 9
            text: qsTr("Закрыть без сохранения")
            onClicked: {
                editor.releaseEditorFocus(false);
                editor.closeRequested();
            }
        }
    }
}
