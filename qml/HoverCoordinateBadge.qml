import QtQuick

Rectangle {
    id: badge

    property real screenX: 0
    property real screenY: 0
    property real leftBoundary: 0
    property real topBoundary: 0
    property real latitude: 0
    property real longitude: 0
    property bool waveValueValid: false
    property real waveValueMeters: 0
    property color waveValueColor: "#72d6e5"
    property bool maximumMode: false
    property var numberLocale: Qt.locale("ru_RU")

    function formatCoordinate(value) {
        var number = Number(value);
        if (!isFinite(number))
            return "—";
        if (Math.abs(number) < 0.0000005)
            number = 0;
        return number.toLocaleString(numberLocale, "f", 6);
    }

    function formatWaveValue(value) {
        var number = Number(value);
        if (!isFinite(number))
            return "—";
        if (Math.abs(number) < 0.0000005)
            number = 0;
        const magnitude = Math.abs(number);
        const decimals = magnitude >= 10 ? 2
                       : magnitude >= 1 ? 3
                       : magnitude >= 0.1 ? 4
                       : magnitude >= 0.01 ? 5 : 6;
        const formatted = number.toLocaleString(numberLocale, "f", decimals);
        return !maximumMode && number > 0 ? "+" + formatted : formatted;
    }

    x: Math.max(leftBoundary + 8,
                Math.min(parent.width - width - 8, screenX + 14))
    y: Math.max(topBoundary + 8,
                Math.min(parent.height - height - 8, screenY + 14))
    width: badgeContent.implicitWidth + 20
    height: 30
    radius: 8
    color: "#e60a1727"
    border.color: "#3b718a"

    Row {
        id: badgeContent
        anchors.centerIn: parent
        spacing: 8

        Text {
            id: coordinateLabel
            anchors.verticalCenter: parent.verticalCenter
            text: qsTr("Ш: %1°   Д: %2°")
                .arg(badge.formatCoordinate(badge.latitude))
                .arg(badge.formatCoordinate(badge.longitude))
            color: "#dcecf3"
            font.pixelSize: 12
        }

        Rectangle {
            anchors.verticalCenter: parent.verticalCenter
            width: 1
            height: 16
            visible: badge.waveValueValid
            color: "#587487"
        }

        Rectangle {
            anchors.verticalCenter: parent.verticalCenter
            width: 11
            height: 11
            radius: 3
            visible: badge.waveValueValid
            color: badge.waveValueColor
            border.color: "#dcecf3"
            border.width: 1
        }

        Text {
            anchors.verticalCenter: parent.verticalCenter
            visible: badge.waveValueValid
            text: badge.maximumMode
                  ? qsTr("max |η|: %1 м").arg(
                        badge.formatWaveValue(badge.waveValueMeters))
                  : qsTr("η: %1 м").arg(
                        badge.formatWaveValue(badge.waveValueMeters))
            color: "#f1f8fb"
            font.pixelSize: 12
            font.weight: Font.DemiBold
        }
    }
}
