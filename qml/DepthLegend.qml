import QtQuick

Item {
    id: legend

    property var numberLocale: Qt.locale("ru_RU")
    property var marks: [
        { position: 0.000, value: -11000 },
        { position: 0.250, value: -6000 },
        { position: 0.550, value: 0 },
        { position: 0.775, value: 4500 },
        { position: 1.000, value: 9000 }
    ]

    function formatInteger(value) {
        const number = Number(value);
        return isFinite(number)
                ? number.toLocaleString(numberLocale, "f", 0) : "—";
    }

    implicitWidth: 340
    implicitHeight: 68

    Text {
        anchors.left: parent.left
        anchors.top: parent.top
        text: qsTr("Высота рельефа, м")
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
        border.color: "#52788d"
        border.width: 1
        gradient: Gradient {
            orientation: Gradient.Horizontal
            GradientStop { position: 0.000; color: "#091f52" }
            GradientStop { position: 0.250; color: "#0a4280" }
            GradientStop { position: 0.400; color: "#0a7aa8" }
            GradientStop { position: 0.525; color: "#1ab8b8" }
            GradientStop { position: 0.54995; color: "#38c9d1" }
            GradientStop { position: 0.550; color: "#c7c261" }
            GradientStop { position: 0.575; color: "#40a647" }
            GradientStop { position: 0.650; color: "#7a8f3b" }
            GradientStop { position: 0.775; color: "#946640" }
            GradientStop { position: 0.900; color: "#c2b8ad" }
            GradientStop { position: 1.000; color: "#f5f7f5" }
        }
    }

    Repeater {
        model: legend.marks

        delegate: Rectangle {
            required property var modelData
            x: Math.round(modelData.position * (legend.width - width))
            y: 44
            width: 1
            height: 5
            color: "#7192a5"
        }
    }

    Repeater {
        model: legend.marks

        delegate: Text {
            required property var modelData
            text: legend.formatInteger(modelData.value)
            x: Math.max(0, Math.min(
                            legend.width - width,
                            modelData.position * legend.width - width * 0.5))
            y: 50
            color: "#c8dbe6"
            font.pixelSize: 11
        }
    }
}
