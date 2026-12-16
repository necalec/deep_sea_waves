import QtQuick

Rectangle {
    id: panel

    required property var globeView
    property var numberLocale: Qt.locale("ru_RU")
    property bool detailsExpanded: false
    property bool showHeader: true

    function formatInteger(value) {
        const number = Number(value);
        return isFinite(number)
                ? number.toLocaleString(numberLocale, "f", 0) : "—";
    }

    function formatCoordinate(value) {
        var number = Number(value);
        if (!isFinite(number))
            return "—";
        if (Math.abs(number) < 0.0000005)
            number = 0;
        return number.toLocaleString(numberLocale, "f", 6);
    }

    function formatIdList(ids) {
        if (!ids)
            return "—";
        const source = ids.split(",");
        const result = [];
        for (let index = 0; index < source.length; ++index)
            result.push(formatInteger(Number(source[index].trim())));
        return result.join(", ");
    }

    implicitHeight: infoColumn.implicitHeight + 32
    height: implicitHeight
    radius: 16
    color: "#d90a1727"
    border.color: "#28475f"
    border.width: 1

    Column {
        id: infoColumn
        x: 16
        y: 16
        width: parent.width - 32
        spacing: 8

        Text {
            visible: panel.showHeader
            width: parent.width
            text: qsTr("Обзор проекта")
            color: "#f2f7fb"
            font.pixelSize: 22
            font.weight: Font.DemiBold
        }

        Text {
            visible: panel.showHeader
            width: parent.width
            text: qsTr("Карта, объекты и выбранная точка")
            color: "#83a9bf"
            font.pixelSize: 13
        }

        Rectangle {
            visible: panel.showHeader
            width: parent.width
            height: 1
            color: "#28475f"
        }

        AppButton {
            width: parent.width
            height: 28
            text: panel.detailsExpanded
                  ? qsTr("Скрыть сведения о сетке")
                  : qsTr("Показать сведения о сетке")
            fontPixelSize: 10
            onClicked: panel.detailsExpanded = !panel.detailsExpanded
        }

        Text {
            visible: panel.detailsExpanded
            text: qsTr("Ячеек: %1").arg(
                      panel.formatInteger(panel.globeView.cellCount))
            color: "#d9e8f0"
            font.pixelSize: 14
        }

        Text {
            visible: panel.detailsExpanded
            text: qsTr("Суша: %1 ячеек").arg(
                      panel.formatInteger(panel.globeView.landCellCount))
            color: "#a9d49b"
            font.pixelSize: 14
        }

        Text {
            visible: panel.detailsExpanded
            text: qsTr("Вершин сетки: %1").arg(
                      panel.formatInteger(panel.globeView.meshVertexCount))
            color: "#d9e8f0"
            font.pixelSize: 14
        }

        Text {
            visible: panel.detailsExpanded
            text: panel.globeView.meshClosed
                  ? qsTr("Топология: замкнута ✓")
                  : qsTr("Топология: ошибка")
            color: panel.globeView.meshClosed ? "#61d6a5" : "#ff6b6b"
            font.pixelSize: 14
        }

        Text {
            visible: panel.detailsExpanded
            text: qsTr("Графика: Vulkan через Qt QRhi")
            color: "#b7a7ff"
            font.pixelSize: 13
        }

        Text {
            width: parent.width
            text: qsTr("Карта рельефа: %1").arg(
                      panel.globeView.terrainName)
            color: panel.globeView.proceduralTerrain
                   ? "#83a9bf" : "#54c8e9"
            font.pixelSize: 12
            elide: Text.ElideMiddle
        }

        Text {
            width: parent.width
            text: panel.globeView.hasMareographs
                  ? qsTr("Мареографы: %1 · %2")
                        .arg(panel.formatInteger(
                                 panel.globeView.mareographCount))
                        .arg(panel.globeView.hasMareographFile
                             ? panel.globeView.mareographFileName
                             : qsTr("из результата расчёта"))
                  : qsTr("Мареографы: файл не выбран")
            color: panel.globeView.hasMareographs
                   ? "#ff7992" : "#66899d"
            font.pixelSize: 12
            elide: Text.ElideMiddle
        }

        Text {
            width: parent.width
            text: panel.globeView.hasSourceBlockFile
                  ? qsTr("Блоки: %1 · %2")
                        .arg(panel.formatInteger(
                                 panel.globeView.sourceBlockCount))
                        .arg(panel.globeView.sourceBlockFileName)
                  : panel.globeView.sourceBlockCount > 0
                    ? qsTr("Блоки: %1 · не сохранены")
                          .arg(panel.formatInteger(
                                   panel.globeView.sourceBlockCount))
                    : qsTr("Блоки: файл не выбран")
            color: panel.globeView.sourceBlockCount > 0
                   ? "#f0a95b" : "#66899d"
            font.pixelSize: 12
            elide: Text.ElideMiddle
        }

        Rectangle {
            width: parent.width
            height: selectionColumn.implicitHeight + 16
            radius: 10
            visible: panel.globeView.selectedCell >= 0
            color: "#162a38"
            border.color: "#f0a32f"

            Column {
                id: selectionColumn
                anchors.fill: parent
                anchors.margins: 8
                spacing: 4

                Text {
                    text: qsTr("Выбрана ячейка № %1").arg(
                              panel.formatInteger(
                                  panel.globeView.selectedCell))
                    color: "#ffd56a"
                    font.pixelSize: 13
                    font.weight: Font.DemiBold
                }

                Text {
                    text: panel.globeView.selectedCellIsLand
                          ? qsTr("Суша, высота %1 м").arg(
                                panel.formatInteger(
                                    panel.globeView.selectedCellElevation))
                          : qsTr("Океан, глубина %1 м").arg(
                                panel.formatInteger(
                                    panel.globeView.selectedCellDepth))
                    color: "#d9e8f0"
                    font.pixelSize: 12
                }

                Text {
                    text: qsTr("Центр: %1°, %2°")
                        .arg(panel.formatCoordinate(
                                 panel.globeView.selectedLatitude))
                        .arg(panel.formatCoordinate(
                                 panel.globeView.selectedLongitude))
                    color: "#9fcfe2"
                    font.pixelSize: 12
                }

                Text {
                    text: qsTr("Соседи: %1").arg(
                              panel.formatIdList(
                                  panel.globeView.selectedNeighbourIds))
                    color: "#ff8b55"
                    font.pixelSize: 12
                }
            }
        }

        Text {
            width: parent.width
            topPadding: 4
            text: qsTr("Колесо — масштаб")
            color: "#66899d"
            wrapMode: Text.WordWrap
            font.pixelSize: 12
        }

        Text {
            width: parent.width
            text: qsTr("Щелчок — выбор  •  ПКМ — действия с точкой")
            color: "#66899d"
            wrapMode: Text.WordWrap
            font.pixelSize: 12
        }
    }
}
