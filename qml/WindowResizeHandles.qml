import QtQuick

Item {
    id: handles

    property bool resizable: true
    signal resizeRequested(int edges)

    MouseArea {
        anchors.left: parent.left
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        width: 5
        enabled: handles.resizable
        cursorShape: Qt.SizeHorCursor
        onPressed: handles.resizeRequested(Qt.LeftEdge)
    }

    MouseArea {
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        width: 5
        enabled: handles.resizable
        cursorShape: Qt.SizeHorCursor
        onPressed: handles.resizeRequested(Qt.RightEdge)
    }

    MouseArea {
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        height: 5
        enabled: handles.resizable
        cursorShape: Qt.SizeVerCursor
        onPressed: handles.resizeRequested(Qt.TopEdge)
    }

    MouseArea {
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        height: 5
        enabled: handles.resizable
        cursorShape: Qt.SizeVerCursor
        onPressed: handles.resizeRequested(Qt.BottomEdge)
    }

    MouseArea {
        anchors.left: parent.left
        anchors.top: parent.top
        width: 10
        height: 10
        enabled: handles.resizable
        cursorShape: Qt.SizeFDiagCursor
        onPressed: handles.resizeRequested(Qt.TopEdge | Qt.LeftEdge)
    }

    MouseArea {
        anchors.right: parent.right
        anchors.top: parent.top
        width: 10
        height: 10
        enabled: handles.resizable
        cursorShape: Qt.SizeBDiagCursor
        onPressed: handles.resizeRequested(Qt.TopEdge | Qt.RightEdge)
    }

    MouseArea {
        anchors.left: parent.left
        anchors.bottom: parent.bottom
        width: 10
        height: 10
        enabled: handles.resizable
        cursorShape: Qt.SizeBDiagCursor
        onPressed: handles.resizeRequested(Qt.BottomEdge | Qt.LeftEdge)
    }

    MouseArea {
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        width: 10
        height: 10
        enabled: handles.resizable
        cursorShape: Qt.SizeFDiagCursor
        onPressed: handles.resizeRequested(Qt.BottomEdge | Qt.RightEdge)
    }
}
