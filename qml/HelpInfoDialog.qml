pragma ComponentBehavior: Bound

import QtQuick

Item {
    id: dialog

    required property var globeView
    property var numberLocale: Qt.locale("ru_RU")
    property string page: "project"

    function showProject() {
        page = "project";
        projectInfo.detailsExpanded = false;
        visible = true;
        forceActiveFocus();
    }

    function showDeveloper() {
        page = "developer";
        visible = true;
        forceActiveFocus();
    }

    function closeDialog() {
        visible = false;
    }

    visible: false
    focus: visible
    Keys.onEscapePressed: closeDialog()

    Rectangle {
        anchors.fill: parent
        color: "#b8000710"

        MouseArea {
            anchors.fill: parent
            onClicked: dialog.closeDialog()
        }
    }

    Rectangle {
        id: card
        anchors.centerIn: parent
        width: Math.min(540, dialog.width - 48)
        height: content.implicitHeight + 32
        radius: 16
        color: "#071522"
        border.color: "#365f73"
        border.width: 1

        MouseArea {
            anchors.fill: parent
        }

        Column {
            id: content
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.margins: 16
            spacing: 12

            Row {
                width: parent.width
                height: 34
                spacing: 10

                Column {
                    width: parent.width - closeButton.width - parent.spacing
                    spacing: 2

                    Text {
                        width: parent.width
                        text: dialog.page === "project"
                              ? qsTr("Текущий проект")
                              : qsTr("О разработчике и проекте")
                        color: "#f2f7fb"
                        font.pixelSize: 18
                        font.weight: Font.DemiBold
                        elide: Text.ElideRight
                    }

                    Text {
                        width: parent.width
                        text: dialog.page === "project"
                              ? qsTr("Карта, данные и состояние расчётной области")
                              : qsTr("Deep Sea Waves")
                        color: "#83a9bf"
                        font.pixelSize: 10
                        elide: Text.ElideRight
                    }
                }

                AppButton {
                    id: closeButton
                    width: 34
                    height: 30
                    text: "×"
                    fontPixelSize: 18
                    onClicked: dialog.closeDialog()
                }
            }

            GlobeInfoPanel {
                id: projectInfo
                width: parent.width
                height: visible ? implicitHeight : 0
                visible: dialog.page === "project"
                globeView: dialog.globeView
                numberLocale: dialog.numberLocale
                showHeader: false
            }

            Rectangle {
                width: parent.width
                height: visible ? developerContent.implicitHeight + 32 : 0
                visible: dialog.page === "developer"
                radius: 12
                color: "#0d2030"
                border.color: "#28475f"

                Column {
                    id: developerContent
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.top: parent.top
                    anchors.margins: 16
                    spacing: 10

                    Text {
                        width: parent.width
                        text: qsTr("Разработчик")
                        color: "#789caf"
                        font.pixelSize: 10
                        font.weight: Font.DemiBold
                    }

                    Text {
                        width: parent.width
                        text: qsTr("Никита Жуков")
                        color: "#e7f3f7"
                        font.pixelSize: 15
                        font.weight: Font.DemiBold
                    }

                    Row {
                        spacing: 10

                        TextInput {
                            id: emailAddress
                            visible: false
                            readOnly: true
                            text: "necalec@gmail.com"
                        }

                        Text {
                            anchors.verticalCenter: parent.verticalCenter
                            text: '<a href="mailto:' + emailAddress.text + '">' + emailAddress.text + '</a>'
                            textFormat: Text.StyledText
                            linkColor: "#54c8e9"
                            font.pixelSize: 13
                            onLinkActivated: (link) => Qt.openUrlExternally(link)
                        }

                        AppButton {
                            height: 26
                            text: copyFeedback.running ? qsTr("Скопировано") : qsTr("Копировать")
                            onClicked: {
                                emailAddress.selectAll()
                                emailAddress.copy()
                                emailAddress.deselect()
                                copyFeedback.restart()
                            }

                            Timer {
                                id: copyFeedback
                                interval: 1500
                            }
                        }
                    }

                    Rectangle {
                        width: parent.width
                        height: 1
                        color: "#28475f"
                    }

                    Text {
                        width: parent.width
                        text: qsTr("Проект / команда")
                        color: "#789caf"
                        font.pixelSize: 10
                        font.weight: Font.DemiBold
                    }

                    Text {
                        width: parent.width
                        text: "Deep Sea Waves " + Qt.application.version
                        color: "#54c8e9"
                        font.pixelSize: 15
                        font.weight: Font.DemiBold
                    }

                    Text {
                        width: parent.width
                        text: qsTr("Приложение для GPU-моделирования распространения океанских волн на глобальной треугольной сетке.")
                        color: "#b8cfda"
                        font.pixelSize: 11
                        wrapMode: Text.WordWrap
                    }

                    Text {
                        width: parent.width
                        text: qsTr("Технологии: C++17 · Qt 6 · Vulkan / QRhi")
                        color: "#8fb4c7"
                        font.pixelSize: 11
                        wrapMode: Text.WordWrap
                    }
                }
            }

            AppButton {
                anchors.right: parent.right
                width: 110
                height: 34
                text: qsTr("Закрыть")
                onClicked: dialog.closeDialog()
            }
        }
    }
}
