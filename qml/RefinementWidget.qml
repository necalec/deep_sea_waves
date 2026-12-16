import QtQuick

Rectangle {
    id: control

    property string message: ""
    property real progress: 0
    property int subdivision: 0
    property int elapsedSeconds: 0

    width: 360
    height: 76
    radius: 12
    color: "#ed0a1727"
    border.color: "#315c73"

    Column {
        anchors.fill: parent
        anchors.margins: 12
        spacing: 7

        Row {
            width: parent.width
            spacing: 8

            Text {
                width: parent.width - refinementTime.width - 8
                text: control.message
                color: "#dcecf3"
                font.pixelSize: 12
                font.weight: Font.DemiBold
                elide: Text.ElideRight
            }

            Text {
                id: refinementTime
                text: control.elapsedSeconds + qsTr(" с")
                color: "#79cde5"
                font.pixelSize: 12
            }
        }

        Rectangle {
            width: parent.width
            height: 9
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
            text: qsTr("Карта доступна · детализация уровня %1 · %2%")
                .arg(control.subdivision)
                .arg(Math.round(control.progress * 100))
            color: "#668fa4"
            font.pixelSize: 11
        }
    }
}
