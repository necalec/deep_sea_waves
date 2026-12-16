import QtQuick

Rectangle {
    id: notification

    property string message: ""
    property bool error: false

    function present(text, isError) {
        message = text;
        error = isError;
        visible = true;
    }

    function dismiss() {
        visible = false;
    }

    visible: false
    implicitWidth: 430
    height: Math.max(58, notificationLabel.implicitHeight + 28)
    radius: 12
    color: "#f20a1727"
    border.color: notification.error ? "#bd5966" : "#3ba8c6"
    border.width: 1

    Text {
        id: notificationLabel
        anchors.left: parent.left
        anchors.leftMargin: 16
        anchors.right: notificationClose.left
        anchors.rightMargin: 12
        anchors.verticalCenter: parent.verticalCenter
        text: notification.message
        color: "#dcecf3"
        font.pixelSize: 12
        wrapMode: Text.Wrap
    }

    Rectangle {
        id: notificationClose
        anchors.right: parent.right
        anchors.rightMargin: 10
        anchors.verticalCenter: parent.verticalCenter
        width: 28
        height: 28
        radius: 7
        color: notificationCloseMouse.containsMouse
               ? "#18354a" : "transparent"

        Rectangle {
            anchors.centerIn: parent
            width: 12
            height: 1
            rotation: 45
            color: "#a9c4d2"
        }

        Rectangle {
            anchors.centerIn: parent
            width: 12
            height: 1
            rotation: -45
            color: "#a9c4d2"
        }

        MouseArea {
            id: notificationCloseMouse
            anchors.fill: parent
            hoverEnabled: true
            cursorShape: Qt.ArrowCursor
            onClicked: notification.dismiss()
        }
    }
}
