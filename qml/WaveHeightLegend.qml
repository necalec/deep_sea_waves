pragma ComponentBehavior: Bound
import QtQuick

Item {
    id: legend

    property var numberLocale: Qt.locale("ru_RU")
    property real scaleMeters: 20.0
    property real observedMaximumMeters: 0.0
    property bool maximumMode: false

    function formatValue(value) {
        const magnitude = Math.abs(Number(value));
        if (magnitude === 0)
            return "0";
        if (magnitude < 0.00001)
            return Number(value).toLocaleString(numberLocale, "g", 6);
        const decimals = magnitude >= 100 ? 0
                       : magnitude >= 10 ? 1
                       : magnitude >= 1 ? 2
                       : magnitude >= 0.1 ? 3
                       : magnitude >= 0.01 ? 4 : 5;
        return Number(value).toLocaleString(numberLocale, "f", decimals);
    }

    function mixChannel(from, to, amount) {
        return from + (to - from) * Math.max(0, Math.min(1, amount));
    }

    function mixWaveColor(from, to, amount) {
        return Qt.rgba(mixChannel(from[0], to[0], amount),
                       mixChannel(from[1], to[1], amount),
                       mixChannel(from[2], to[2], amount),
                       1.0);
    }

    function colorForHeight(heightMeters) {
        const scale = Math.max(Number(scaleMeters), 0.000001);
        const value = Math.max(-1, Math.min(1,
                                           Number(heightMeters) / scale));
        const deepTrough = [0.294118, 0.0, 0.8];
        const trough = [0.384314, 0.219608, 1.0];
        const shallowTrough = [0.0, 0.470588, 1.0];
        const nearZeroTrough = [0.0, 0.811765, 1.0];
        const zeroWater = [0.447059, 0.839216, 0.898039];
        const nearZeroCrest = [1.0, 0.941176, 0.0];
        const shallowCrest = [1.0, 0.509804, 0.0];
        const crest = [1.0, 0.094118, 0.219608];
        const highCrest = [0.815686, 0.0, 0.435294];

        if (value < -0.30)
            return mixWaveColor(deepTrough, trough,
                                (value + 1.0) / 0.70);
        if (value < -0.05)
            return mixWaveColor(trough, shallowTrough,
                                (value + 0.30) / 0.25);
        if (value < -0.0025)
            return mixWaveColor(shallowTrough, nearZeroTrough,
                                (value + 0.05) / 0.0475);
        if (value < 0.0)
            return mixWaveColor(nearZeroTrough, zeroWater,
                                (value + 0.0025) / 0.0025);
        if (value < 0.0025)
            return mixWaveColor(zeroWater, nearZeroCrest,
                                value / 0.0025);
        if (value < 0.05)
            return mixWaveColor(nearZeroCrest, shallowCrest,
                                (value - 0.0025) / 0.0475);
        if (value < 0.30)
            return mixWaveColor(shallowCrest, crest,
                                (value - 0.05) / 0.25);
        return mixWaveColor(crest, highCrest, (value - 0.30) / 0.70);
    }

    implicitWidth: 340
    implicitHeight: 86

    Text {
        anchors.left: parent.left
        anchors.top: parent.top
        text: legend.maximumMode
              ? qsTr("Максимальная высота волны, м")
              : qsTr("Текущее отклонение поверхности, м")
        color: "#c8dbe6"
        font.pixelSize: 11
        font.weight: Font.DemiBold
    }

    Rectangle {
        anchors.left: parent.left
        anchors.right: parent.right
        y: 18
        height: 26
        radius: 7
        visible: !legend.maximumMode
        border.color: "#52788d"
        border.width: 1
        gradient: Gradient {
            orientation: Gradient.Horizontal
            GradientStop { position: 0.00000; color: "#4b00cc" }
            GradientStop { position: 0.35000; color: "#6238ff" }
            GradientStop { position: 0.47500; color: "#0078ff" }
            GradientStop { position: 0.49875; color: "#00cfff" }
            GradientStop { position: 0.500; color: "#72d6e5" }
            GradientStop { position: 0.50125; color: "#fff000" }
            GradientStop { position: 0.52500; color: "#ff8200" }
            GradientStop { position: 0.65000; color: "#ff1838" }
            GradientStop { position: 1.00000; color: "#d0006f" }
        }
    }

    Rectangle {
        anchors.left: parent.left
        anchors.right: parent.right
        y: 18
        height: 26
        radius: 7
        visible: legend.maximumMode
        border.color: "#52788d"
        border.width: 1
        gradient: Gradient {
            orientation: Gradient.Horizontal
            GradientStop { position: 0.0000; color: "#72d6e5" }
            GradientStop { position: 0.0025; color: "#fff000" }
            GradientStop { position: 0.0500; color: "#ff8200" }
            GradientStop { position: 0.3000; color: "#ff1838" }
            GradientStop { position: 1.0000; color: "#d0006f" }
        }
    }

    Text {
        anchors.left: parent.left
        y: 49
        text: legend.maximumMode
              ? "0"
              : qsTr("−20")
        color: "#c8dbe6"
        font.pixelSize: 11
    }

    Text {
        anchors.horizontalCenter: parent.horizontalCenter
        y: 49
        visible: !legend.maximumMode
        text: "0"
        color: "#c8dbe6"
        font.pixelSize: 11
    }

    Text {
        anchors.right: parent.right
        y: 49
        text: legend.maximumMode
              ? qsTr("20")
              : qsTr("+20")
        color: "#c8dbe6"
        font.pixelSize: 11
    }

    Text {
        anchors.left: parent.left
        y: 68
        text: legend.maximumMode
              ? qsTr("Макс. |η| за истекшее время: %1 м")
                    .arg(legend.formatValue(legend.observedMaximumMeters))
              : qsTr("Макс. |η| в текущем поле: %1 м")
                    .arg(legend.formatValue(legend.observedMaximumMeters))
        color: "#8fc9da"
        font.pixelSize: 10
    }
}
