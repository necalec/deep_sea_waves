import QtQuick

Rectangle {
    id: titleBar

    property string windowTitle: ""
    property bool maximized: false

    signal moveRequested()
    signal toggleMaximizedRequested()
    signal minimizeRequested()
    signal closeRequested()

    implicitHeight: 34
    color: "#020812"

    MouseArea {
        anchors.left: parent.left
        anchors.right: windowButtons.left
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        acceptedButtons: Qt.LeftButton
        cursorShape: Qt.ArrowCursor
        onPressed: titleBar.moveRequested()
        onDoubleClicked: titleBar.toggleMaximizedRequested()
    }

    Text {
        anchors.left: parent.left
        anchors.leftMargin: 12
        anchors.verticalCenter: parent.verticalCenter
        text: titleBar.windowTitle
        color: "#83a9bf"
        font.pixelSize: 12
    }

    Row {
        id: windowButtons
        anchors.right: parent.right
        anchors.rightMargin: 6
        anchors.verticalCenter: parent.verticalCenter
        height: 26
        spacing: 4

        Rectangle {
            width: 40
            height: parent.height
            radius: 6
            color: minimizeMouse.containsMouse ? "#102536" : "transparent"

            Rectangle {
                anchors.centerIn: parent
                width: 11
                height: 1
                color: "#c8dbe6"
            }

            MouseArea {
                id: minimizeMouse
                anchors.fill: parent
                hoverEnabled: true
                cursorShape: Qt.ArrowCursor
                onClicked: titleBar.minimizeRequested()
            }
        }

        Rectangle {
            width: 40
            height: parent.height
            radius: 6
            color: maximizeMouse.containsMouse ? "#102536" : "transparent"

            Item {
                anchors.centerIn: parent
                width: 12
                height: 10

                Rectangle {
                    x: titleBar.maximized ? 3 : 1
                    y: titleBar.maximized ? 0 : 1
                    width: 9
                    height: 8
                    radius: 1
                    color: "transparent"
                    border.color: "#c8dbe6"
                    border.width: 1
                }

                Rectangle {
                    visible: titleBar.maximized
                    x: 0
                    y: 2
                    width: 9
                    height: 8
                    radius: 1
                    color: maximizeMouse.containsMouse
                           ? "#102536" : titleBar.color
                    border.color: "#c8dbe6"
                    border.width: 1
                }
            }

            MouseArea {
                id: maximizeMouse
                anchors.fill: parent
                hoverEnabled: true
                cursorShape: Qt.ArrowCursor
                onClicked: titleBar.toggleMaximizedRequested()
            }
        }

        Rectangle {
            width: 40
            height: parent.height
            radius: 6
            color: closeMouse.containsMouse ? "#102536" : "transparent"

            Item {
                anchors.centerIn: parent
                width: 12
                height: 12

                Rectangle {
                    anchors.centerIn: parent
                    width: 12
                    height: 1
                    rotation: 45
                    color: "#c8dbe6"
                }

                Rectangle {
                    anchors.centerIn: parent
                    width: 12
                    height: 1
                    rotation: -45
                    color: "#c8dbe6"
                }
            }

            MouseArea {
                id: closeMouse
                anchors.fill: parent
                hoverEnabled: true
                cursorShape: Qt.ArrowCursor
                onClicked: titleBar.closeRequested()
            }
        }
    }
}
