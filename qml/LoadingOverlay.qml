import QtQuick

Rectangle {
    id: control

    property string message: ""
    property real progress: 0
    property int elapsedSeconds: 0
    property string targetCellCount: ""

    color: "#020812"
    opacity: 0.995

    MouseArea {
        anchors.fill: parent
        cursorShape: Qt.ArrowCursor
    }

    Column {
        anchors.centerIn: parent
        spacing: 18

        Item {
            id: loadingSpinner
            anchors.horizontalCenter: parent.horizontalCenter
            width: 76
            height: 76

            RotationAnimator on rotation {
                from: 0
                to: 360
                duration: 1100
                loops: Animation.Infinite
                running: control.visible
            }

            Repeater {
                model: 12
                delegate: Rectangle {
                    required property int index
                    width: 8
                    height: 8
                    radius: 4
                    color: "#54c8e9"
                    opacity: 0.20 + index * 0.065
                    x: loadingSpinner.width * 0.5
                       + Math.cos(index * Math.PI / 6) * 28 - width * 0.5
                    y: loadingSpinner.height * 0.5
                       + Math.sin(index * Math.PI / 6) * 28 - height * 0.5
                }
            }
        }

        Text {
            anchors.horizontalCenter: parent.horizontalCenter
            text: qsTr("Подготовка карты Земли")
            color: "#f2f7fb"
            font.pixelSize: 24
            font.weight: Font.DemiBold
        }

        Text {
            anchors.horizontalCenter: parent.horizontalCenter
            text: control.message
            color: "#83a9bf"
            font.pixelSize: 14
        }

        Text {
            anchors.horizontalCenter: parent.horizontalCenter
            text: qsTr("Прошло: %1 с").arg(control.elapsedSeconds)
            color: "#52788d"
            font.pixelSize: 12
        }

        Item {
            anchors.horizontalCenter: parent.horizontalCenter
            width: 360
            height: 24

            Rectangle {
                anchors.left: parent.left
                anchors.right: progressPercent.left
                anchors.rightMargin: 12
                anchors.verticalCenter: parent.verticalCenter
                height: 10
                radius: 5
                color: "#102536"
                border.color: "#25465c"

                Rectangle {
                    anchors.left: parent.left
                    anchors.top: parent.top
                    anchors.bottom: parent.bottom
                    width: parent.width * control.progress
                    radius: parent.radius
                    color: "#32b8df"

                    Behavior on width {
                        NumberAnimation {
                            duration: 120
                            easing.type: Easing.OutCubic
                        }
                    }
                }
            }

            Text {
                id: progressPercent
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                width: 42
                horizontalAlignment: Text.AlignRight
                text: Math.round(control.progress * 100) + "%"
                color: "#83cde3"
                font.pixelSize: 12
                font.weight: Font.DemiBold
            }
        }

        Text {
            anchors.horizontalCenter: parent.horizontalCenter
            text: qsTr("Ячеек целевой сетки: %1").arg(control.targetCellCount)
            color: "#52788d"
            font.pixelSize: 12
        }
    }
}
