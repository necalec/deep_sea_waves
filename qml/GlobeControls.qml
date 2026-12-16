import QtQuick

Rectangle {
    id: controls

    signal resetRequested()
    signal alignAxisRequested()

    implicitWidth: controlsRow.implicitWidth + 24
    implicitHeight: 52
    radius: 15
    color: "#e60a1727"
    border.color: "#28475f"

    Row {
        id: controlsRow
        anchors.centerIn: parent
        spacing: 8

        AppButton {
            width: 112
            height: 32
            text: qsTr("Исходный вид")
            fontPixelSize: 12
            onClicked: controls.resetRequested()
        }

        AppButton {
            width: 104
            height: 32
            text: qsTr("Выровнять")
            fontPixelSize: 12
            onClicked: controls.alignAxisRequested()
        }
    }
}
