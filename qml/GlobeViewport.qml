import QtQuick
import DeepSea 1.0

IcosphereView {
    id: viewport

    property bool interactionEnabled: true

    signal transientUiDismissRequested()
    signal contextMenuRequested(real localX, real localY)
    signal hoverMoved(real localX, real localY)

    sampleCount: 4
    pitch: -18
    yaw: 28
    zoom: 1.0

    onPitchChanged: {
        if (orbitArea.containsMouse)
            updateHoverCoordinate(orbitArea.mouseX, orbitArea.mouseY);
    }

    onYawChanged: {
        if (orbitArea.containsMouse)
            updateHoverCoordinate(orbitArea.mouseX, orbitArea.mouseY);
    }

    onZoomChanged: {
        if (orbitArea.containsMouse)
            updateHoverCoordinate(orbitArea.mouseX, orbitArea.mouseY);
    }

    Keys.onLeftPressed: if (interactionEnabled) yaw -= 4
    Keys.onRightPressed: if (interactionEnabled) yaw += 4
    Keys.onUpPressed: if (interactionEnabled) pitch = Math.max(-89, pitch - 4)
    Keys.onDownPressed: if (interactionEnabled) pitch = Math.min(89, pitch + 4)

    MouseArea {
        id: orbitArea
        anchors.fill: parent
        acceptedButtons: Qt.LeftButton | Qt.RightButton
        enabled: viewport.interactionEnabled
        hoverEnabled: true
        cursorShape: Qt.ArrowCursor

        property real pressX: 0
        property real pressY: 0
        property bool dragged: false
        property bool surfaceGrabbed: false

        onPressed: function (mouse) {
            viewport.forceActiveFocus();
            viewport.transientUiDismissRequested();
            if (mouse.button === Qt.RightButton) {
                viewport.endSurfaceDrag();
                surfaceGrabbed = false;
                dragged = false;
                if (viewport.prepareMareographAt(mouse.x, mouse.y))
                    viewport.contextMenuRequested(mouse.x, mouse.y);
                return;
            }

            pressX = mouse.x;
            pressY = mouse.y;
            dragged = false;
            surfaceGrabbed = viewport.beginSurfaceDrag(mouse.x, mouse.y);
        }

        onPositionChanged: function (mouse) {
            viewport.hoverMoved(mouse.x, mouse.y);
            viewport.updateHoverCoordinate(mouse.x, mouse.y);
            if (!pressed || !surfaceGrabbed)
                return;
            if (Math.abs(mouse.x - pressX)
                    + Math.abs(mouse.y - pressY) > 5)
                dragged = true;
            if (dragged)
                viewport.updateSurfaceDrag(mouse.x, mouse.y);
        }

        onReleased: function (mouse) {
            if (mouse.button !== Qt.LeftButton)
                return;
            viewport.endSurfaceDrag();
            if (!dragged && !viewport.selectCellAt(mouse.x, mouse.y))
                viewport.clearSelection();
            surfaceGrabbed = false;
        }

        onCanceled: {
            viewport.endSurfaceDrag();
            surfaceGrabbed = false;
        }

        onExited: viewport.clearHoverCoordinate()

        onWheel: function (wheel) {
            const factor = wheel.angleDelta.y > 0 ? 1.08 : 0.92;
            viewport.zoom = Math.max(
                        0.62, Math.min(8.0, viewport.zoom * factor));
            wheel.accepted = true;
        }
    }
}
