import QtQuick

Rectangle {
    id: coordinatePanel

    property string errorText: ""
    signal selectRequested(real latitude, real longitude)

    function submit() {
        const latitudeText = latitudeInput.text.trim().replace(",", ".");
        const longitudeText = longitudeInput.text.trim().replace(",", ".");
        const latitude = Number(latitudeText);
        const longitude = Number(longitudeText);
        if (latitudeText.length === 0
                || longitudeText.length === 0
                || !isFinite(latitude)
                || !isFinite(longitude)
                || latitude < -90
                || latitude > 90
                || longitude < -180
                || longitude > 180) {
            errorText = qsTr(
                        "Допустимо: широта ±90°, долгота ±180°");
            return;
        }
        selectRequested(latitude, longitude);
    }

    function setCoordinates(latitude, longitude) {
        latitudeInput.text = Number(latitude).toFixed(6);
        longitudeInput.text = Number(longitude).toFixed(6);
        errorText = "";
    }

    implicitHeight: 176
    radius: 16
    color: "#e60a1727"
    border.color: "#28475f"

    Column {
        anchors.fill: parent
        anchors.margins: 14
        spacing: 7

        Text {
            text: qsTr("Перейти по координатам")
            color: "#f2f7fb"
            font.pixelSize: 15
            font.weight: Font.DemiBold
        }

        Row {
            spacing: 8

            Column {
                spacing: 3

                Text {
                    text: qsTr("Широта, °")
                    color: "#83a9bf"
                    font.pixelSize: 11
                }

                Rectangle {
                    width: (coordinatePanel.width - 36) / 2
                    height: 34
                    radius: 8
                    color: "#102536"
                    border.color: latitudeInput.activeFocus
                                  ? "#54c8e9" : "#29495d"

                    TextInput {
                        id: latitudeInput
                        anchors.fill: parent
                        anchors.margins: 8
                        text: "55.7558"
                        color: "#eef8fc"
                        selectionColor: "#168bb0"
                        selectedTextColor: "#ffffff"
                        verticalAlignment: TextInput.AlignVCenter
                        horizontalAlignment: TextInput.AlignHCenter
                        selectByMouse: true
                        inputMethodHints: Qt.ImhFormattedNumbersOnly
                        onAccepted: coordinatePanel.submit()
                    }
                }
            }

            Column {
                spacing: 3

                Text {
                    text: qsTr("Долгота, °")
                    color: "#83a9bf"
                    font.pixelSize: 11
                }

                Rectangle {
                    width: (coordinatePanel.width - 36) / 2
                    height: 34
                    radius: 8
                    color: "#102536"
                    border.color: longitudeInput.activeFocus
                                  ? "#54c8e9" : "#29495d"

                    TextInput {
                        id: longitudeInput
                        anchors.fill: parent
                        anchors.margins: 8
                        text: "37.6176"
                        color: "#eef8fc"
                        selectionColor: "#168bb0"
                        selectedTextColor: "#ffffff"
                        verticalAlignment: TextInput.AlignVCenter
                        horizontalAlignment: TextInput.AlignHCenter
                        selectByMouse: true
                        inputMethodHints: Qt.ImhFormattedNumbersOnly
                        onAccepted: coordinatePanel.submit()
                    }
                }
            }
        }

        AppButton {
            width: parent.width
            height: 32
            text: qsTr("Найти на карте")
            tone: "primary"
            fontPixelSize: 12
            fontWeight: Font.DemiBold
            onClicked: coordinatePanel.submit()
        }

        Text {
            width: parent.width
            height: 15
            text: coordinatePanel.errorText
            color: "#ff7777"
            font.pixelSize: 10
            elide: Text.ElideRight
        }
    }
}
