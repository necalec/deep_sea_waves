pragma ComponentBehavior: Bound
import QtQuick

Rectangle {
    id: panel

    property var readings: []
    property var numberLocale: Qt.locale("ru_RU")
    property int selectedIndex: 0
    readonly property string secondsTemplate: qsTr("%1 с")
    readonly property var selectedReading:
        readings && readings.length > 0
        ? readings[Math.max(0, Math.min(selectedIndex,
                                        readings.length - 1))] : null

    function format(value, decimals) {
        const number = Number(value)
        return isFinite(number)
                ? number.toLocaleString(numberLocale, "f", decimals) : "—"
    }

    function selectPrevious() {
        if (!readings || readings.length < 2)
            return
        selectedIndex = (selectedIndex + readings.length - 1)
                        % readings.length
    }

    function selectNext() {
        if (!readings || readings.length < 2)
            return
        selectedIndex = (selectedIndex + 1) % readings.length
    }

    onReadingsChanged: {
        if (selectedIndex >= readings.length)
            selectedIndex = Math.max(0, readings.length - 1)
        chart.requestPaint()
    }
    onSelectedIndexChanged: chart.requestPaint()
    onNumberLocaleChanged: chart.requestPaint()
    onSecondsTemplateChanged: chart.requestPaint()

    implicitWidth: 310
    implicitHeight: 244
    radius: 12
    color: "#ed081522"
    border.color: "#365f73"

    Column {
        anchors.fill: parent
        anchors.margins: 11
        spacing: 7

        Row {
            width: parent.width
            spacing: 8

            Text {
                text: qsTr("Мареографы")
                color: "#e7f3f7"
                font.pixelSize: 13
                font.weight: Font.DemiBold
            }

            Text {
                width: parent.width - x
                horizontalAlignment: Text.AlignRight
                text: panel.selectedReading && panel.selectedReading.hasSamples
                      ? qsTr("η = %1 м")
                            .arg(panel.format(
                                     panel.selectedReading.latestHeightMeters,
                                     4))
                      : qsTr("нет отсчётов")
                color: "#70d3e8"
                font.pixelSize: 11
            }
        }

        Row {
            width: parent.width
            height: 32
            spacing: 6

            AppButton {
                width: 34
                height: parent.height
                text: "←"
                enabled: panel.readings && panel.readings.length > 1
                onClicked: panel.selectPrevious()
            }

            Rectangle {
                width: parent.width - 80
                height: parent.height
                radius: 8
                color: "#0d2737"
                border.color: "#365f73"

                Text {
                    anchors.left: parent.left
                    anchors.leftMargin: 10
                    anchors.right: sensorCounter.left
                    anchors.rightMargin: 8
                    anchors.verticalCenter: parent.verticalCenter
                    text: panel.selectedReading
                          ? panel.selectedReading.name : qsTr("Мареограф")
                    color: "#d9edf3"
                    font.pixelSize: 11
                    font.weight: Font.DemiBold
                    elide: Text.ElideRight
                }

                Text {
                    id: sensorCounter
                    anchors.right: parent.right
                    anchors.rightMargin: 10
                    anchors.verticalCenter: parent.verticalCenter
                    text: panel.readings && panel.readings.length > 0
                          ? qsTr("%1 из %2")
                                .arg(panel.selectedIndex + 1)
                                .arg(panel.readings.length)
                          : ""
                    color: "#70a8ba"
                    font.pixelSize: 9
                }
            }

            AppButton {
                width: 34
                height: parent.height
                text: "→"
                enabled: panel.readings && panel.readings.length > 1
                onClicked: panel.selectNext()
            }
        }

        Canvas {
            id: chart
            width: parent.width
            height: 126

            onPaint: {
                const context = getContext("2d")
                context.clearRect(0, 0, width, height)
                context.fillStyle = "#09131e"
                context.fillRect(0, 0, width, height)

                const reading = panel.selectedReading
                if (!reading || !reading.hasSamples
                        || reading.heights.length < 1)
                    return

                const heights = reading.heights
                const times = reading.times
                let maximum = 0.001
                for (let i = 0; i < heights.length; ++i)
                    maximum = Math.max(maximum, Math.abs(Number(heights[i])))

                const left = 38
                const right = width - 7
                const top = 8
                const bottom = height - 19
                const middle = (top + bottom) * 0.5
                context.strokeStyle = "#29485a"
                context.lineWidth = 1
                context.beginPath()
                context.moveTo(left, middle)
                context.lineTo(right, middle)
                context.stroke()

                const startTime = Number(times[0])
                const endTime = Number(times[times.length - 1])
                const duration = Math.max(1.0e-9, endTime - startTime)
                context.strokeStyle = "#43c4df"
                context.lineWidth = 1.5
                context.beginPath()
                for (let sample = 0; sample < heights.length; ++sample) {
                    const x = left + (right - left)
                              * (Number(times[sample]) - startTime) / duration
                    const y = middle - Number(heights[sample]) / maximum
                              * (bottom - top) * 0.5
                    if (sample === 0)
                        context.moveTo(x, y)
                    else
                        context.lineTo(x, y)
                }
                context.stroke()

                context.fillStyle = "#84aabd"
                context.font = "10px sans-serif"
                context.textAlign = "right"
                context.fillText("+" + panel.format(maximum, 3), left - 4,
                                 top + 8)
                context.fillText("0", left - 4, middle + 3)
                context.fillText("−" + panel.format(maximum, 3), left - 4,
                                 bottom)
                context.textAlign = "left"
                context.fillText(panel.secondsTemplate.arg(
                                     panel.format(startTime, 1)), left,
                                 height - 5)
                context.textAlign = "right"
                context.fillText(panel.secondsTemplate.arg(
                                     panel.format(endTime, 1)), right,
                                 height - 5)
            }
        }

        Text {
            width: parent.width
            text: panel.selectedReading
                  ? qsTr("%1 отсч. · %2°, %3°")
                        .arg(panel.selectedReading.sampleCount)
                        .arg(panel.format(panel.selectedReading.latitude, 3))
                        .arg(panel.format(panel.selectedReading.longitude, 3))
                  : ""
            color: "#789aaa"
            font.pixelSize: 9
            elide: Text.ElideRight
        }
    }
}
