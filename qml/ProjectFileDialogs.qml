import QtQuick
import QtQuick.Dialogs

Item {
    id: dialogs

    property url pendingNetCdfSource
    property string pendingMareographName: ""
    property bool finishSourceBlockEditingAfterSave: false

    signal importNetCdfRequested(url sourceFile, url targetFile)
    signal terrainOpenRequested(url file)
    signal sensorOpenRequested(url file)
    signal sensorSaveRequested(url file, string pendingName)
    signal sensorSaveCancelled(string pendingName)
    signal sourceBlockOpenRequested(url file)
    signal sourceBlockSaveRequested(url file, bool finishEditing)
    signal sourceBlockSaveCancelled(bool finishEditing)
    signal waveResultOpenRequested(url file)
    signal waveResultSaveRequested(url file)

    function openNetCdfImport() {
        netCdfOpenDialog.open();
    }

    function openTerrain() {
        terrainOpenDialog.open();
    }

    function openSensors() {
        sensorOpenDialog.open();
    }

    function saveSensors(pendingName) {
        dialogs.pendingMareographName = pendingName || "";
        sensorSaveDialog.open();
    }

    function openSourceBlocks() {
        sourceBlockOpenDialog.open();
    }

    function saveSourceBlocks(finishEditing) {
        finishSourceBlockEditingAfterSave = finishEditing === true;
        sourceBlockSaveDialog.open();
    }

    function saveWaveResult() {
        waveResultSaveDialog.open();
    }

    function openWaveResult() {
        waveResultOpenDialog.open();
    }

    FileDialog {
        id: netCdfOpenDialog
        title: qsTr("Выберите глобальную карту NetCDF")
        fileMode: FileDialog.OpenFile
        nameFilters: [
            qsTr("NetCDF (*.nc *.nc4)"),
            qsTr("Все файлы (*)")
        ]
        onAccepted: {
            dialogs.pendingNetCdfSource = selectedFile;
            terrainSaveDialog.open();
        }
    }

    FileDialog {
        id: terrainSaveDialog
        title: qsTr("Сохранить карту рельефа")
        fileMode: FileDialog.SaveFile
        defaultSuffix: "dswterrain"
        nameFilters: [
            qsTr("Карта Deep Sea Waves (*.dswterrain)")
        ]
        onAccepted: dialogs.importNetCdfRequested(
                        dialogs.pendingNetCdfSource, selectedFile)
    }

    FileDialog {
        id: terrainOpenDialog
        title: qsTr("Открыть карту рельефа")
        fileMode: FileDialog.OpenFile
        nameFilters: [
            qsTr("Карта Deep Sea Waves (*.dswterrain)"),
            qsTr("Все файлы (*)")
        ]
        onAccepted: dialogs.terrainOpenRequested(selectedFile)
    }

    FileDialog {
        id: sensorOpenDialog
        title: qsTr("Открыть файл мареографов")
        fileMode: FileDialog.OpenFile
        nameFilters: [
            qsTr("Мареографы Deep Sea Waves (*.dswsensors)"),
            qsTr("Все файлы (*)")
        ]
        onAccepted: dialogs.sensorOpenRequested(selectedFile)
    }

    FileDialog {
        id: sensorSaveDialog
        title: qsTr("Сохранить файл мареографов")
        fileMode: FileDialog.SaveFile
        defaultSuffix: "dswsensors"
        nameFilters: [
            qsTr("Мареографы Deep Sea Waves (*.dswsensors)")
        ]
        onAccepted: {
            const pendingName = dialogs.pendingMareographName;
            dialogs.pendingMareographName = "";
            dialogs.sensorSaveRequested(selectedFile, pendingName);
        }
        onRejected: {
            const pendingName = dialogs.pendingMareographName;
            dialogs.pendingMareographName = "";
            dialogs.sensorSaveCancelled(pendingName);
        }
    }

    FileDialog {
        id: sourceBlockOpenDialog
        title: qsTr("Открыть файл блоков")
        fileMode: FileDialog.OpenFile
        nameFilters: [
            qsTr("Блоки Deep Sea Waves (*.dswblocks)"),
            qsTr("Все файлы (*)")
        ]
        onAccepted: dialogs.sourceBlockOpenRequested(selectedFile)
    }

    FileDialog {
        id: sourceBlockSaveDialog
        title: qsTr("Сохранить файл блоков")
        fileMode: FileDialog.SaveFile
        defaultSuffix: "dswblocks"
        nameFilters: [
            qsTr("Блоки Deep Sea Waves (*.dswblocks)")
        ]
        onAccepted: {
            const finishEditing =
                    dialogs.finishSourceBlockEditingAfterSave;
            dialogs.finishSourceBlockEditingAfterSave = false;
            dialogs.sourceBlockSaveRequested(
                        selectedFile, finishEditing);
        }
        onRejected: {
            const finishEditing =
                    dialogs.finishSourceBlockEditingAfterSave;
            dialogs.finishSourceBlockEditingAfterSave = false;
            dialogs.sourceBlockSaveCancelled(finishEditing);
        }
    }

    FileDialog {
        id: waveResultOpenDialog
        title: qsTr("Открыть результат расчёта")
        fileMode: FileDialog.OpenFile
        nameFilters: [
            qsTr("Результат расчёта Deep Sea Waves (*.dswend)"),
            qsTr("Все файлы (*)")
        ]
        onAccepted: dialogs.waveResultOpenRequested(selectedFile)
    }

    FileDialog {
        id: waveResultSaveDialog
        title: qsTr("Сохранить результат расчёта")
        fileMode: FileDialog.SaveFile
        defaultSuffix: "dswend"
        nameFilters: [
            qsTr("Результат расчёта Deep Sea Waves (*.dswend)")
        ]
        onAccepted: dialogs.waveResultSaveRequested(selectedFile)
    }
}
