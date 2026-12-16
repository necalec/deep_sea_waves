import QtQuick

Item {
    id: contextLayer

    property real requestedX: 0
    property real requestedY: 0
    property real surfaceX: 0
    property real surfaceY: 0
    property real minimumY: 0
    property bool hasSourceBlocks: false

    signal addMareographRequested()
    signal addSourceBlockRequested()
    signal editSourceBlocksRequested()

    function openAt(screenX, screenY, localSurfaceX, localSurfaceY) {
        requestedX = screenX;
        requestedY = screenY;
        surfaceX = localSurfaceX;
        surfaceY = localSurfaceY;
        visible = true;
    }

    function close() {
        visible = false;
    }

    visible: false

    MouseArea {
        anchors.fill: parent
        acceptedButtons: Qt.LeftButton | Qt.RightButton
        cursorShape: Qt.ArrowCursor
        onClicked: contextLayer.close()
    }

    Rectangle {
        id: popup
        x: Math.max(8, Math.min(
                        contextLayer.width - width - 8,
                        contextLayer.requestedX))
        y: Math.max(contextLayer.minimumY + 6,
                    Math.min(
                        contextLayer.height - height - 8,
                        contextLayer.requestedY))
        width: 236
        height: actionsColumn.height + 8
        radius: 8
        color: "#f20a1b2b"
        border.color: "#365a70"

        Column {
            id: actionsColumn
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.margins: 4

            Repeater {
                model: [
                    {
                        label: qsTr("Добавить мареограф"),
                        action: "mareograph",
                        enabled: true
                    },
                    {
                        label: qsTr("Добавить блок-источник"),
                        action: "addBlock",
                        enabled: true
                    },
                    {
                        label: qsTr("Редактировать блоки-источники"),
                        action: "editBlocks",
                        enabled: contextLayer.hasSourceBlocks
                    }
                ]

                delegate: Rectangle {
                    required property var modelData
                    width: actionsColumn.width
                    height: 36
                    radius: 5
                    color: modelData.enabled && actionMouse.containsMouse
                           ? "#17364a" : "transparent"

                    Text {
                        anchors.left: parent.left
                        anchors.leftMargin: 12
                        anchors.verticalCenter: parent.verticalCenter
                        text: modelData.label
                        color: modelData.enabled ? "#e3f1f7" : "#557082"
                        font.pixelSize: 12
                    }

                    MouseArea {
                        id: actionMouse
                        anchors.fill: parent
                        enabled: modelData.enabled
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: {
                            const action = modelData.action;
                            contextLayer.close();
                            if (action === "mareograph")
                                contextLayer.addMareographRequested();
                            else if (action === "addBlock")
                                contextLayer.addSourceBlockRequested();
                            else
                                contextLayer.editSourceBlocksRequested();
                        }
                    }
                }
            }
        }
    }
}
