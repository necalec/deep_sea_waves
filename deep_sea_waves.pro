QT += quick gui-private concurrent

CONFIG += c++17

manifest = $$cat($$PWD/vcpkg.json, lines)
versionLine = $$find(manifest, version-string)
VERSION = $$replace(versionLine, [^0-9.], "")
isEmpty(VERSION): error(Missing application version in vcpkg.json)
QMAKE_INTERNAL_INCLUDED_FILES += $$PWD/vcpkg.json
DEFINES += DSW_VERSION=$$VERSION
QMAKE_TARGET_PRODUCT = Deep Sea Waves
QMAKE_TARGET_DESCRIPTION = Ocean wave simulation
QMAKE_TARGET_COMPANY = Nikita Zhukov

include(src/wave_models.pri)

SOURCES += \
        src/backenderrortranslator.cpp \
        src/blockfile.cpp \
        src/languagemanager.cpp \
        src/netcdfimporter.cpp \
        src/sensorfile.cpp \
        src/terrainfile.cpp \
        src/waveabsfile.cpp \
        src/wavesimulationlifecycle.cpp \
        src/wavesimulationpreparation.cpp \
        src/wavesimulationgpu.cpp \
        src/icosphere.cpp \
        src/icosphereitem.cpp \
        src/main.cpp

HEADERS += \
        src/backenderrortranslator.h \
        src/blockfile.h \
        src/languagemanager.h \
        src/netcdfimporter.h \
        src/sensorfile.h \
        src/terrainfile.h \
        src/waveabsfile.h \
        src/wavesimulationlifecycle.h \
        src/wavesimulationpreparation.h \
        src/wavesimulationgpu.h \
        src/icosphere.h \
        src/icosphereitem.h \
        src/icosphereitemrenderer_p.h

RESOURCES += resources.qrc

TRANSLATIONS += translations/deep_sea_waves_en.ts
CONFIG += lrelease embed_translations

win32 {
    RC_ICONS = $$PWD/assets/deep_sea_waves.ico

    CONFIG(debug, debug|release) {
        NETCDF_RUNTIME_DIR = $$PWD/vcpkg_installed/x64-mingw-dynamic/debug/bin
        NETCDF_DEPLOY_DIR = $$OUT_PWD/debug
    } else {
        NETCDF_RUNTIME_DIR = $$PWD/vcpkg_installed/x64-mingw-dynamic/bin
        NETCDF_DEPLOY_DIR = $$OUT_PWD/release
    }

    exists($$NETCDF_RUNTIME_DIR/libnetcdf.dll) {
        NETCDF_RUNTIME_DLLS = $$files($$NETCDF_RUNTIME_DIR/*.dll)
        for(NETCDF_RUNTIME_DLL, NETCDF_RUNTIME_DLLS) {
            QMAKE_POST_LINK += $$QMAKE_COPY $$shell_path($$NETCDF_RUNTIME_DLL) $$shell_path($$NETCDF_DEPLOY_DIR) $$escape_expand(\n\t)
        }
    }
}

OTHER_FILES += \
        ARCHITECTURE.md \
        README.md \
        assets/deep_sea_waves.ico \
        assets/deep_sea_waves_icon.png \
        src/wave_models.pri \
        qml/AppButton.qml \
        qml/AppMenuBar.qml \
        qml/AppTitleBar.qml \
        qml/CoordinatePanel.qml \
        qml/DepthLegend.qml \
        qml/GlobeControls.qml \
        qml/GlobeContextMenu.qml \
        qml/GlobeInfoPanel.qml \
        qml/GlobeViewport.qml \
        qml/HelpInfoDialog.qml \
        qml/HoverCoordinateBadge.qml \
        qml/LoadingOverlay.qml \
        qml/MareographEditor.qml \
        qml/NotificationToast.qml \
        qml/ProjectFileDialogs.qml \
        qml/RefinementWidget.qml \
        qml/SourceBlockEditOverlay.qml \
        qml/SourceBlockEditor.qml \
        qml/SourceBlockDiscardDialog.qml \
        qml/WaveSimulationPanel.qml \
        qml/WaveResultPanel.qml \
        qml/MareographReadingsPanel.qml \
        qml/WaveHeightLegend.qml \
        qml/WindowResizeHandles.qml \
        qml/main.qml \
        vcpkg.json \
        shaders/icosphere.vert \
        shaders/icosphere.frag \
        shaders/icosphere_overlay.frag \
        shaders/icosphere_graticule.frag \
        shaders/icosphere_grid.frag \
        shaders/icosphere_wave.vert \
        shaders/icosphere_wave.frag \
        shaders/wave_init.comp \
        shaders/wave_flux.glsl \
        shaders/wave_stage1.comp \
        shaders/wave_stage2.comp \
        shaders/wave_nonlinear_stage1.comp \
        shaders/wave_nonlinear_stage2.comp \
        shaders/wave_source.comp \
        shaders/wave_coriolis.comp \
        shaders/wave_mareographs.comp \
        shaders/wave_pack.comp \
        shaders/wave_snapshot_reduce.comp
