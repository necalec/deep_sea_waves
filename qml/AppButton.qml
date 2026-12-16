import QtQuick

Rectangle {
    id: control

    property string text: ""
    property string tone: "neutral"
    property int fontPixelSize: 11
    property int fontWeight: Font.Normal
    property color textColor: tone === "danger" ? "#ffe3e6"
                              : tone === "warning" ? "#fff0c8"
                              : "#e8f4f8"

    signal clicked()

    readonly property color baseColor:
        tone === "primary" ? "#124c68"
        : tone === "danger" ? "#592832"
        : tone === "warning" ? "#543818"
        : "#102536"
    readonly property color hoverColor:
        tone === "primary" ? "#168bb0"
        : tone === "danger" ? "#87353f"
        : tone === "warning" ? "#81531e"
        : "#18364a"
    readonly property color pressedColor:
        tone === "primary" ? "#0e6f91"
        : tone === "danger" ? "#6e2d36"
        : tone === "warning" ? "#694418"
        : "#0c1d2a"
    readonly property color toneBorderColor:
        tone === "primary" ? "#54c8e9"
        : tone === "danger" ? "#bd5966"
        : tone === "warning" ? "#c88834"
        : "#36596d"

    implicitWidth: Math.max(94, buttonLabel.implicitWidth + 28)
    implicitHeight: 32
    radius: 8
    opacity: enabled ? 1.0 : 0.42
    color: buttonMouse.pressed ? pressedColor
           : buttonMouse.containsMouse ? hoverColor : baseColor
    border.color: activeFocus ? "#8be1f0" : toneBorderColor
    border.width: activeFocus ? 2 : 1
    activeFocusOnTab: enabled

    Behavior on color {
        ColorAnimation { duration: 80 }
    }

    Text {
        id: buttonLabel
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.verticalCenter: parent.verticalCenter
        anchors.leftMargin: 10
        anchors.rightMargin: 10
        text: control.text
        color: control.textColor
        font.pixelSize: control.fontPixelSize
        font.weight: control.fontWeight
        horizontalAlignment: Text.AlignHCenter
        elide: Text.ElideRight
    }

    MouseArea {
        id: buttonMouse
        anchors.fill: parent
        enabled: control.enabled
        hoverEnabled: true
        cursorShape: control.enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
        onPressed: control.forceActiveFocus()
        onClicked: control.clicked()
    }

    Keys.onReturnPressed: control.clicked()
    Keys.onEnterPressed: control.clicked()
    Keys.onSpacePressed: control.clicked()
}
