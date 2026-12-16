import QtQuick

Item {
    id: dialog

    signal confirmed()
    signal cancelled()

    function open() {
        visible = true;
        forceActiveFocus();
    }

    function close() {
        visible = false;
    }

    function cancel() {
        close();
        cancelled();
    }

    visible: false
    focus: visible

    Shortcut {
        sequence: "Escape"
        context: Qt.ApplicationShortcut
        enabled: dialog.visible
        onActivated: dialog.cancel()
    }

    Rectangle {
        anchors.fill: parent
        color: "#99000812"

        MouseArea {
            anchors.fill: parent
            acceptedButtons: Qt.AllButtons
        }
    }

    Rectangle {
        anchors.centerIn: parent
        width: Math.min(430, parent.width - 48)
        height: 208
        radius: 15
        color: "#f20a1727"
        border.color: "#b46a25"
        border.width: 1

        Column {
            anchors.fill: parent
            anchors.margins: 22
            spacing: 13

            Text {
                text: qsTr("Закрыть редактор блоков?")
                color: "#fff1d0"
                font.pixelSize: 18
                font.weight: Font.DemiBold
            }

            Text {
                width: parent.width
                text: qsTr("Все несохранённые блоки и изменения будут удалены. Вы уверены?")
                color: "#b9ced9"
                font.pixelSize: 13
                wrapMode: Text.WordWrap
            }

            Item {
                width: 1
                height: 5
            }

            Row {
                anchors.horizontalCenter: parent.horizontalCenter
                spacing: 10

                AppButton {
                    width: 156
                    height: 38
                    text: qsTr("Вернуться к редактору")
                    fontPixelSize: 11
                    onClicked: dialog.cancel()
                }

                AppButton {
                    width: 162
                    height: 38
                    text: qsTr("Удалить и закрыть")
                    tone: "danger"
                    fontPixelSize: 11
                    fontWeight: Font.DemiBold
                    onClicked: {
                        dialog.close();
                        dialog.confirmed();
                    }
                }
            }
        }
    }
}
