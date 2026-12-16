pragma ComponentBehavior: Bound
import QtQuick

Item {
    id: overlay

    required property var globeView
    property bool editing: false
    property bool placing: false
    property bool closeConfirmationVisible: false
    property int draftBlock: -1
    signal closeRequested()

    readonly property var currentBlock:
        editing
        && globeView.activeSourceBlock >= 0
        && globeView.activeSourceBlock < globeView.sourceBlocks.length
        ? globeView.sourceBlocks[globeView.activeSourceBlock] : null

    function startWithNewBlock(index) {
        if (index < 0)
            return;
        editing = true;
        placing = false;
        draftBlock = index;
        globeView.activeSourceBlock = index;
        forceActiveFocus();
    }

    function startEditing(index) {
        if (index < 0 || index >= globeView.sourceBlockCount)
            return;
        editing = true;
        placing = false;
        draftBlock = -1;
        globeView.activeSourceBlock = index;
        forceActiveFocus();
    }

    function beginPlacement() {
        draftBlock = -1;
        placing = true;
        forceActiveFocus();
    }

    function completeEditing() {
        draftBlock = -1;
        placing = false;
        editing = false;
        globeView.endSourceBlockMove();
        globeView.activeSourceBlock = -1;
        globeView.finishSourceBlockEditingSession();
    }

    function cancelEditing() {
        closeRequested();
    }

    function projectCorner(cornerIndex) {
        if (!currentBlock || cornerIndex < 0
                || cornerIndex >= currentBlock.corners.length)
            return { x: 0, y: 0, visible: false };

        const cameraRevision = globeView.pitch + globeView.yaw
                             + globeView.zoom + globeView.width
                             + globeView.height;
        const corner = currentBlock.corners[cornerIndex];
        return globeView.projectCoordinate(
                    corner.latitude + cameraRevision * 0,
                    corner.longitude);
    }

    visible: editing
    focus: editing

    Shortcut {
        sequence: "Escape"
        context: Qt.ApplicationShortcut
        enabled: overlay.editing && !overlay.closeConfirmationVisible
        onActivated: overlay.cancelEditing()
    }

    MouseArea {
        id: blockMouse
        anchors.fill: parent
        acceptedButtons: Qt.LeftButton
        property bool movingBlock: false
        cursorShape: movingBlock
                     ? Qt.ClosedHandCursor
                     : overlay.placing ? Qt.CrossCursor : Qt.OpenHandCursor

        onPressed: function (mouse) {
            overlay.forceActiveFocus();
            if (overlay.placing) {
                const index = overlay.globeView.addSourceBlockAt(
                            mouse.x, mouse.y);
                if (index >= 0) {
                    overlay.globeView.activeSourceBlock = index;
                    overlay.draftBlock = index;
                    overlay.placing = false;
                }
                return;
            }

            const index = overlay.globeView.sourceBlockAt(
                        mouse.x, mouse.y);
            if (index < 0)
                return;
            if (index !== overlay.globeView.activeSourceBlock) {
                overlay.draftBlock = -1;
                overlay.globeView.activeSourceBlock = index;
            }
            movingBlock = overlay.globeView.beginSourceBlockMove(
                        index, mouse.x, mouse.y);
        }

        onPositionChanged: function (mouse) {
            if (pressed && movingBlock)
                overlay.globeView.updateSourceBlockMove(mouse.x, mouse.y);
        }

        onReleased: {
            overlay.globeView.endSourceBlockMove();
            movingBlock = false;
        }

        onCanceled: {
            overlay.globeView.endSourceBlockMove();
            movingBlock = false;
        }

        onWheel: function (wheel) {
            const factor = wheel.angleDelta.y > 0 ? 1.08 : 0.92;
            overlay.globeView.zoom = Math.max(
                        0.62,
                        Math.min(
                            8.0,
                            overlay.globeView.zoom * factor));
            wheel.accepted = true;
        }
    }

    Rectangle {
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.top: parent.top
        anchors.topMargin: 14
        width: placementLabel.implicitWidth + 24
        height: 32
        radius: 9
        visible: overlay.placing
        color: "#f20a1727"
        border.color: "#f0a32f"

        Text {
            id: placementLabel
            anchors.centerIn: parent
            text: qsTr("Щёлкните по планете, чтобы разместить новый блок")
            color: "#ffe4a3"
            font.pixelSize: 12
        }
    }

    Repeater {
        model: overlay.currentBlock ? 4 : 0

        delegate: Rectangle {
            id: cornerHandle
            required property int index
            property var projected: overlay.projectCorner(index)

            x: projected.x - width * 0.5
            y: projected.y - height * 0.5
            width: 18
            height: 18
            radius: 6
            visible: projected.visible
            color: handleMouse.pressed
                   ? "#fff1b8" : handleMouse.containsMouse
                     ? "#ffc95c" : "#f0a32f"
            border.color: "#4a2108"
            border.width: 2

            Text {
                anchors.centerIn: parent
                text: cornerHandle.index + 1
                color: "#351407"
                font.pixelSize: 9
                font.weight: Font.Bold
            }

            MouseArea {
                id: handleMouse
                anchors.fill: parent
                acceptedButtons: Qt.LeftButton
                hoverEnabled: true
                cursorShape: Qt.SizeAllCursor
                preventStealing: true

                onPositionChanged: function (mouse) {
                    if (!pressed)
                        return;
                    const point = mapToItem(
                                overlay, mouse.x, mouse.y);
                    overlay.globeView.updateSourceBlockCorner(
                                overlay.globeView.activeSourceBlock,
                                cornerHandle.index,
                                point.x,
                                point.y);
                }
            }
        }
    }
}
