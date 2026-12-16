import QtQuick

Rectangle {
    id: editor

    property real latitude: 0
    property real longitude: 0
    property string errorText: ""
    property var numberLocale: Qt.locale("ru_RU")

    signal accepted(string name)
    signal rejected()

    function formatCoordinate(value) {
        var number = Number(value);
        if (!isFinite(number))
            return "—";
        if (Math.abs(number) < 0.0000005)
            number = 0;
        return number.toLocaleString(numberLocale, "f", 6);
    }

    function openEditor(name) {
        errorText = "";
        nameInput.text = name || "";
        visible = true;
        Qt.callLater(function () {
            nameInput.forceActiveFocus();
        });
    }

    function closeEditor() {
        visible = false;
        errorText = "";
    }

    function restoreName(name) {
        openEditor(name);
    }

    function showError(message) {
        errorText = message;
        visible = true;
        Qt.callLater(function () {
            nameInput.forceActiveFocus();
        });
    }

    function submit() {
        const name = nameInput.text.trim();
        if (name.length === 0) {
            showError(qsTr("Введите название мареографа"));
            return;
        }
        if (name.length > 120) {
            showError(qsTr(
                          "Название не должно быть длиннее 120 символов"));
            return;
        }
        accepted(name);
    }

    function cancel() {
        closeEditor();
        rejected();
    }

    visible: false
    color: "#a6020812"
    focus: visible

    Keys.onEscapePressed: editor.cancel()

    MouseArea {
        anchors.fill: parent
        acceptedButtons: Qt.AllButtons
        cursorShape: Qt.ArrowCursor
    }

    Rectangle {
        anchors.centerIn: parent
        width: Math.min(440, parent.width - 40)
        height: 248
        radius: 16
        color: "#071725"
        border.color: "#3a657d"
        border.width: 1

        Column {
            anchors.fill: parent
            anchors.margins: 22
            spacing: 11

            Text {
                text: qsTr("Добавление мареографа")
                color: "#f2f7fb"
                font.pixelSize: 19
                font.weight: Font.DemiBold
            }

            Text {
                width: parent.width
                text: qsTr("Широта: %1°   Долгота: %2°")
                    .arg(editor.formatCoordinate(editor.latitude))
                    .arg(editor.formatCoordinate(editor.longitude))
                color: "#8dc3d8"
                font.pixelSize: 12
            }

            Rectangle {
                width: parent.width
                height: 40
                radius: 9
                color: "#102536"
                border.color: nameInput.activeFocus
                              ? "#54c8e9" : "#29495d"

                TextInput {
                    id: nameInput
                    anchors.fill: parent
                    anchors.leftMargin: 12
                    anchors.rightMargin: 12
                    verticalAlignment: TextInput.AlignVCenter
                    color: "#eef8fc"
                    selectionColor: "#168bb0"
                    selectedTextColor: "#ffffff"
                    font.pixelSize: 14
                    maximumLength: 120
                    selectByMouse: true
                    onTextChanged: editor.errorText = ""
                    onAccepted: editor.submit()

                    Text {
                        anchors.fill: parent
                        verticalAlignment: Text.AlignVCenter
                        visible: nameInput.text.length === 0
                                 && !nameInput.activeFocus
                        text: qsTr("Название мареографа")
                        color: "#607f91"
                        font.pixelSize: 14
                    }
                }
            }

            Text {
                width: parent.width
                height: 18
                text: editor.errorText
                color: "#ff7b86"
                font.pixelSize: 11
                elide: Text.ElideRight
            }

            Row {
                anchors.right: parent.right
                spacing: 10

                AppButton {
                    width: 104
                    height: 36
                    text: qsTr("Отмена")
                    fontPixelSize: 12
                    onClicked: editor.cancel()
                }

                AppButton {
                    width: 112
                    height: 36
                    text: qsTr("Добавить")
                    tone: "primary"
                    fontPixelSize: 12
                    fontWeight: Font.DemiBold
                    onClicked: editor.submit()
                }
            }
        }
    }
}
