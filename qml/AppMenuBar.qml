pragma ComponentBehavior: Bound

import QtQuick
import DeepSea 1.0

Item {
    id: menu

    property int gridMode: IcosphereView.PolygonGrid
    property bool hasMareographFile: false
    property bool hasMareographs: false
    property bool hasSourceBlockFile: false
    property bool waveResultOpenEnabled: true
    property bool waveResultSaveEnabled: false
    property int waveCalculationModel: 0
    property string waveCalculationModelName: ""
    property var waveCalculationModels: []
    property int mapSubdivision: 11
    property bool mapSubdivisionEditable: false
    property bool waveCoriolisEnabled: false
    property bool waveCalculationModelSupportsCoriolis: false
    property bool waveParametersEditable: false
    property string applicationLanguage: "ru"
    property string openedMenu: ""

    signal gridModeRequested(int mode)
    signal actionRequested(string action)
    signal mapSubdivisionRequested(int subdivision)
    signal waveCalculationModelRequested(int model)
    signal waveCoriolisRequested(bool enabled)
    signal languageRequested(string language)

    function closeMenus() {
        openedMenu = "";
    }

    implicitHeight: 30

    Rectangle {
        anchors.fill: parent
        color: "#040e1a"

        Rectangle {
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            height: 1
            color: "#173149"
        }
    }

    Row {
        id: menuItems
        anchors.left: parent.left
        anchors.leftMargin: 8
        anchors.verticalCenter: parent.verticalCenter
        height: 26
        spacing: 2

        Rectangle {
            id: fileMenuButton
            width: fileMenuText.implicitWidth + 20
            height: parent.height
            radius: 5
            color: menu.openedMenu === "file" || fileMenuMouse.containsMouse
                   ? "#142c3e" : "transparent"

            Text {
                id: fileMenuText
                anchors.centerIn: parent
                text: qsTr("Файл")
                color: "#d5e5ed"
                font.pixelSize: 12
            }

            MouseArea {
                id: fileMenuMouse
                anchors.fill: parent
                hoverEnabled: true
                cursorShape: Qt.PointingHandCursor
                onClicked: menu.openedMenu =
                           menu.openedMenu === "file" ? "" : "file"
            }
        }

        Rectangle {
            id: viewMenuButton
            width: viewMenuText.implicitWidth + 20
            height: parent.height
            radius: 5
            color: menu.openedMenu === "view" || viewMenuMouse.containsMouse
                   ? "#142c3e" : "transparent"

            Text {
                id: viewMenuText
                anchors.centerIn: parent
                text: qsTr("Вид")
                color: "#d5e5ed"
                font.pixelSize: 12
            }

            MouseArea {
                id: viewMenuMouse
                anchors.fill: parent
                hoverEnabled: true
                cursorShape: Qt.PointingHandCursor
                onClicked: menu.openedMenu =
                           menu.openedMenu === "view" ? "" : "view"
            }
        }

        Rectangle {
            id: parametersMenuButton
            width: parametersMenuText.implicitWidth + 20
            height: parent.height
            radius: 5
            color: menu.openedMenu === "parameters"
                   || parametersMenuMouse.containsMouse
                   ? "#142c3e" : "transparent"

            Text {
                id: parametersMenuText
                anchors.centerIn: parent
                text: qsTr("Настройки")
                color: "#d5e5ed"
                font.pixelSize: 12
            }

            MouseArea {
                id: parametersMenuMouse
                anchors.fill: parent
                hoverEnabled: true
                cursorShape: Qt.PointingHandCursor
                onClicked: menu.openedMenu =
                           menu.openedMenu === "parameters"
                           ? "" : "parameters"
            }
        }

        Rectangle {
            id: helpMenuButton
            width: helpMenuText.implicitWidth + 20
            height: parent.height
            radius: 5
            color: menu.openedMenu === "help" || helpMenuMouse.containsMouse
                   ? "#142c3e" : "transparent"

            Text {
                id: helpMenuText
                anchors.centerIn: parent
                text: qsTr("Справка")
                color: "#d5e5ed"
                font.pixelSize: 12
            }

            MouseArea {
                id: helpMenuMouse
                anchors.fill: parent
                hoverEnabled: true
                cursorShape: Qt.PointingHandCursor
                onClicked: menu.openedMenu =
                           menu.openedMenu === "help" ? "" : "help"
            }
        }
    }

    Rectangle {
        id: menuPopup
        x: menuItems.x
           + (menu.openedMenu === "view"
              ? viewMenuButton.x
              : menu.openedMenu === "file"
                ? fileMenuButton.x
                : menu.openedMenu === "parameters"
                  ? parametersMenuButton.x : helpMenuButton.x)
        y: menu.height
        width: menu.openedMenu === "view"
               ? 252 : menu.openedMenu === "file"
                 ? 292 : menu.openedMenu === "parameters"
                   ? 480 : 278
        height: menu.openedMenu === "view"
               ? 152
                : menu.openedMenu === "file"
                  ? fileActionsRepeater.count * 36 + 8
                  : menu.openedMenu === "parameters"
                    ? parametersContent.implicitHeight + 8
                    : helpActionsRepeater.count * 36 + 8
        radius: 7
        visible: menu.openedMenu !== ""
        color: "#0a1b2b"
        border.color: "#29495d"

        Column {
            anchors.fill: parent
            anchors.margins: 4
            visible: menu.openedMenu === "view"

            Repeater {
                model: [
                    {
                        label: qsTr("Полигональная сетка"),
                        mode: IcosphereView.PolygonGrid
                    },
                    {
                        label: qsTr("Скрыть сетку"),
                        mode: IcosphereView.GridHidden
                    },
                    {
                        label: qsTr("Меридианы и параллели (10°)"),
                        mode: IcosphereView.GeographicGrid
                    },
                    {
                        label: qsTr("Вернуть исходный вид"),
                        action: "resetView"
                    }
                ]

                delegate: Rectangle {
                    id: viewAction
                    required property var modelData
                    width: menuPopup.width - 8
                    height: 36
                    radius: 5
                    color: viewActionMouse.containsMouse
                           ? "#142c3e" : "transparent"

                    Text {
                        anchors.left: parent.left
                        anchors.leftMargin: 8
                        anchors.verticalCenter: parent.verticalCenter
                        width: 14
                        text: viewAction.modelData.mode !== undefined
                              && menu.gridMode === viewAction.modelData.mode
                              ? "●" : ""
                        color: "#54c8e9"
                        font.pixelSize: 10
                    }

                    Text {
                        anchors.left: parent.left
                        anchors.leftMargin: 28
                        anchors.verticalCenter: parent.verticalCenter
                        text: viewAction.modelData.label
                        color: "#d5e5ed"
                        font.pixelSize: 12
                    }

                    MouseArea {
                        id: viewActionMouse
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: {
                            if (viewAction.modelData.action)
                                menu.actionRequested(
                                            viewAction.modelData.action);
                            else
                                menu.gridModeRequested(
                                            viewAction.modelData.mode);
                            menu.closeMenus();
                        }
                    }
                }
            }
        }

        Column {
            anchors.fill: parent
            anchors.margins: 4
            visible: menu.openedMenu === "file"

            Repeater {
                id: fileActionsRepeater
                model: [
                    {
                        label: qsTr("Импортировать NetCDF…"),
                        action: "import"
                    },
                    {
                        label: qsTr("Открыть карту рельефа…"),
                        action: "open"
                    },
                    {
                        label: qsTr("Переключиться на процедурную карту"),
                        action: "procedural"
                    },
                    {
                        label: qsTr("Открыть результат расчёта…"),
                        action: "openWaveResult",
                        enabled: menu.waveResultOpenEnabled
                    },
                    {
                        label: qsTr("Сохранить результат расчёта…"),
                        action: "saveWaveResult",
                        enabled: menu.waveResultSaveEnabled
                    },
                    {
                        label: qsTr("Открыть файл мареографов…"),
                        action: "openSensors"
                    },
                    {
                        label: qsTr("Сохранить мареографы как…"),
                        action: "saveSensors"
                    },
                    {
                        label: qsTr("Закрыть мареографы"),
                        action: "closeSensors",
                        enabled: menu.hasMareographs
                    },
                    {
                        label: qsTr("Открыть файл блоков…"),
                        action: "openBlocks"
                    },
                    {
                        label: qsTr("Сохранить блоки как…"),
                        action: "saveBlocks"
                    },
                    {
                        label: qsTr("Закрыть файл блоков"),
                        action: "closeBlocks",
                        enabled: menu.hasSourceBlockFile
                    },
                    {
                        label: qsTr("Выход"),
                        action: "exit"
                    }
                ]

                delegate: Rectangle {
                    id: fileAction
                    required property var modelData
                    width: menuPopup.width - 8
                    height: 36
                    radius: 5
                    color: fileAction.modelData.enabled !== false
                           && fileActionMouse.containsMouse
                           ? "#142c3e" : "transparent"

                    Text {
                        anchors.left: parent.left
                        anchors.leftMargin: 10
                        anchors.right: parent.right
                        anchors.rightMargin: 10
                        anchors.verticalCenter: parent.verticalCenter
                        text: fileAction.modelData.label
                        color: fileAction.modelData.enabled !== false
                               ? "#d5e5ed" : "#557082"
                        font.pixelSize: 12
                        elide: Text.ElideRight
                    }

                    MouseArea {
                        id: fileActionMouse
                        anchors.fill: parent
                        enabled: fileAction.modelData.enabled !== false
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: {
                            const action = fileAction.modelData.action;
                            menu.closeMenus();
                            menu.actionRequested(action);
                        }
                    }
                }
            }
        }

        Column {
            id: parametersContent
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.margins: 4
            visible: menu.openedMenu === "parameters"

            Text {
                width: parent.width
                height: 27
                leftPadding: 9
                verticalAlignment: Text.AlignVCenter
                text: qsTr("Язык интерфейса")
                color: "#789caf"
                font.pixelSize: 10
                font.weight: Font.DemiBold
            }

            Row {
                width: parent.width
                height: 38
                spacing: 6

                Repeater {
                    model: [
                        { code: "ru", label: "Русский" },
                        { code: "en", label: "English" }
                    ]

                    delegate: Rectangle {
                        id: languageAction
                        required property var modelData
                        width: (parametersContent.width - 6) / 2
                        height: 34
                        radius: 7
                        color: menu.applicationLanguage === modelData.code
                               ? "#124c68"
                               : languageMouse.containsMouse
                                 ? "#142c3e" : "#102536"
                        border.color:
                            menu.applicationLanguage === modelData.code
                            ? "#54c8e9" : "#36596d"

                        Text {
                            anchors.centerIn: parent
                            text: languageAction.modelData.label
                            color: "#d5e5ed"
                            font.pixelSize: 11
                            font.weight:
                                menu.applicationLanguage
                                === languageAction.modelData.code
                                ? Font.DemiBold : Font.Normal
                        }

                        MouseArea {
                            id: languageMouse
                            anchors.fill: parent
                            enabled: menu.applicationLanguage
                                     !== languageAction.modelData.code
                            hoverEnabled: true
                            cursorShape: enabled ? Qt.PointingHandCursor
                                                 : Qt.ArrowCursor
                            onClicked: {
                                menu.languageRequested(
                                            languageAction.modelData.code);
                                menu.closeMenus();
                            }
                        }
                    }
                }
            }

            Rectangle {
                width: parent.width
                height: 1
                color: "#1b3447"
            }

            Text {
                width: parent.width
                height: 27
                leftPadding: 9
                verticalAlignment: Text.AlignVCenter
                text: qsTr("Детализация карты")
                color: "#789caf"
                font.pixelSize: 10
                font.weight: Font.DemiBold
            }

            Row {
                width: parent.width
                height: 38
                spacing: 6

                Repeater {
                    model: [8, 9, 10, 11]

                    delegate: Rectangle {
                        id: subdivisionAction
                        required property int modelData
                        width: (parametersContent.width - 18) / 4
                        height: 34
                        radius: 7
                        opacity: menu.mapSubdivisionEditable ? 1.0 : 0.5
                        color: menu.mapSubdivision === modelData
                               ? "#124c68"
                               : subdivisionMouse.containsMouse
                                 ? "#142c3e" : "#102536"
                        border.color: menu.mapSubdivision === modelData
                                      ? "#54c8e9" : "#36596d"

                        Text {
                            anchors.centerIn: parent
                            text: qsTr("Уровень %1").arg(
                                      subdivisionAction.modelData)
                            color: "#d5e5ed"
                            font.pixelSize: 11
                            font.weight: menu.mapSubdivision
                                         === subdivisionAction.modelData
                                         ? Font.DemiBold : Font.Normal
                        }

                        MouseArea {
                            id: subdivisionMouse
                            anchors.fill: parent
                            enabled: menu.mapSubdivisionEditable
                                     && menu.mapSubdivision
                                        !== subdivisionAction.modelData
                            hoverEnabled: true
                            cursorShape: enabled ? Qt.PointingHandCursor
                                                 : Qt.ArrowCursor
                            onClicked: {
                                menu.mapSubdivisionRequested(
                                            subdivisionAction.modelData);
                                menu.closeMenus();
                            }
                        }
                    }
                }
            }

            Text {
                width: parent.width
                height: 24
                leftPadding: 9
                rightPadding: 9
                verticalAlignment: Text.AlignVCenter
                text: menu.mapSubdivision === 8
                      ? qsTr("1,31 млн ячеек · быстрый режим")
                      : menu.mapSubdivision === 9
                        ? qsTr("5,24 млн ячеек")
                        : menu.mapSubdivision === 10
                          ? qsTr("20,97 млн ячеек")
                          : qsTr("83,89 млн ячеек · максимум детализации")
                color: "#66899d"
                font.pixelSize: 9
            }

            Rectangle {
                width: parent.width
                height: 1
                color: "#1b3447"
            }

            Text {
                width: parent.width
                height: 27
                leftPadding: 9
                verticalAlignment: Text.AlignVCenter
                text: qsTr("Модель расчёта волн")
                color: "#789caf"
                font.pixelSize: 10
                font.weight: Font.DemiBold
            }

            Repeater {
                model: menu.waveCalculationModels

                delegate: Rectangle {
                    required property var modelData
                    width: parametersContent.width
                    height: 36
                    radius: 5
                    opacity: menu.waveParametersEditable ? 1.0 : 0.56
                    color: modelMouse.containsMouse
                           ? "#142c3e" : "transparent"

                    Text {
                        anchors.left: parent.left
                        anchors.leftMargin: 9
                        anchors.verticalCenter: parent.verticalCenter
                        width: 14
                        text: Number(parent.modelData.id)
                              === menu.waveCalculationModel ? "●" : ""
                        color: "#54c8e9"
                        font.pixelSize: 10
                    }

                    Text {
                        anchors.left: parent.left
                        anchors.leftMargin: 29
                        anchors.right: parent.right
                        anchors.rightMargin: 9
                        anchors.verticalCenter: parent.verticalCenter
                        text: parent.modelData.name
                        color: "#d5e5ed"
                        font.pixelSize: 11
                        elide: Text.ElideRight
                    }

                    MouseArea {
                        id: modelMouse
                        anchors.fill: parent
                        enabled: menu.waveParametersEditable
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: {
                            menu.waveCalculationModelRequested(
                                        Number(parent.modelData.id));
                            menu.closeMenus();
                        }
                    }
                }
            }

            Rectangle {
                width: parent.width
                height: 36
                radius: 5
                opacity: menu.waveParametersEditable
                         && menu.waveCalculationModelSupportsCoriolis
                         ? 1.0 : 0.56
                color: coriolisMouse.containsMouse
                       ? "#142c3e" : "transparent"

                Rectangle {
                    anchors.left: parent.left
                    anchors.leftMargin: 9
                    anchors.verticalCenter: parent.verticalCenter
                    width: 18
                    height: 18
                    radius: 5
                    color: menu.waveCoriolisEnabled
                           ? "#168bb0" : "#102536"
                    border.color: "#36596d"

                    Text {
                        anchors.centerIn: parent
                        text: menu.waveCoriolisEnabled ? "✓" : ""
                        color: "#ffffff"
                        font.pixelSize: 13
                        font.weight: Font.Bold
                    }
                }

                Text {
                    anchors.left: parent.left
                    anchors.leftMargin: 37
                    anchors.right: parent.right
                    anchors.rightMargin: 9
                    anchors.verticalCenter: parent.verticalCenter
                    text: qsTr("Учитывать силу Кориолиса")
                    color: "#d5e5ed"
                    font.pixelSize: 11
                }

                MouseArea {
                    id: coriolisMouse
                    anchors.fill: parent
                    enabled: menu.waveParametersEditable
                             && menu.waveCalculationModelSupportsCoriolis
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: menu.waveCoriolisRequested(
                                   !menu.waveCoriolisEnabled)
                }
            }

            Text {
                width: parent.width
                height: visible ? 28 : 0
                visible: !menu.waveParametersEditable
                leftPadding: 9
                rightPadding: 9
                verticalAlignment: Text.AlignVCenter
                text: qsTr("Доступно после загрузки карты, при t = 0 и без открытого результата")
                color: "#66899d"
                font.pixelSize: 9
                elide: Text.ElideRight
            }

        }

        Column {
            anchors.fill: parent
            anchors.margins: 4
            visible: menu.openedMenu === "help"

            Repeater {
                id: helpActionsRepeater
                model: [
                    {
                        label: qsTr("Текущий проект"),
                        action: "currentProject"
                    },
                    {
                        label: qsTr("О разработчике и проекте"),
                        action: "aboutDeveloper"
                    }
                ]

                delegate: Rectangle {
                    id: helpAction
                    required property var modelData
                    width: menuPopup.width - 8
                    height: 36
                    radius: 5
                    color: helpActionMouse.containsMouse
                           ? "#142c3e" : "transparent"

                    Text {
                        anchors.left: parent.left
                        anchors.leftMargin: 10
                        anchors.right: parent.right
                        anchors.rightMargin: 10
                        anchors.verticalCenter: parent.verticalCenter
                        text: helpAction.modelData.label
                        color: "#d5e5ed"
                        font.pixelSize: 12
                        elide: Text.ElideRight
                    }

                    MouseArea {
                        id: helpActionMouse
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: {
                            const action = helpAction.modelData.action;
                            menu.closeMenus();
                            menu.actionRequested(action);
                        }
                    }
                }
            }
        }
    }
}
