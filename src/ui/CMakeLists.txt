# ks::ui: the desktop UI's Qt classes, and its QML, compiled in as the module
# KoolSpin (specs/qt-build/spec.md). Built only with KS_BUILD_UI.

# Qt's code generators run on this target alone (requirement 9).
qt_add_library(ks_ui STATIC)
set_target_properties(ks_ui PROPERTIES AUTOMOC ON)

# The module goes where QQmlApplicationEngine::loadFromModule() looks, and the
# files in qml/ see its types without importing it.
qt_policy(SET QTP0001 NEW)
qt_policy(SET QTP0004 NEW)
qt_add_qml_module(ks_ui
    URI KoolSpin
    VERSION 1.0
    # A folder named after the module, which qmllint needs too (tools/lint.sh).
    OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/qml/KoolSpin"
    QML_FILES
        qml/CloseQuestion.qml
        qml/DeckButton.qml
        qml/DeckPanel.qml
        qml/HandSlider.qml
        qml/LibraryPlace.qml
        qml/Main.qml
        qml/MainMeter.qml
        qml/MixerStrip.qml
        qml/PlainLabel.qml
        qml/RowLabel.qml
    SOURCES
        analyst.cpp
        analyst.h
        backend.cpp
        backend.h
        colors.h
        connector.cpp
        connector.h
        deck.cpp
        deck.h
        key_area.cpp
        key_area.h
        level_meter.cpp
        level_meter.h
        log.cpp
        log.h
        mixer.cpp
        mixer.h
        overview.cpp
        overview.h
        raise.cpp
        raise.h
        run.cpp
        sender.cpp
        sender.h
        slider_value.cpp
        slider_value.h
        waveform_renderer.cpp
        waveforms.cpp
        waveforms.h
        window.cpp)

target_sources(ks_ui PUBLIC
    FILE_SET HEADERS
    BASE_DIRS include
    FILES
        include/ks/ui/run.h
        include/ks/ui/waveform_renderer.h
        include/ks/ui/window.h)

target_link_libraries(ks_ui
    PUBLIC Qt6::Quick ks::client ks::ipc ks::ui_model
    # QRhi's header is among Qt's private ones (ADR 0005 §10).
    PRIVATE Qt6::GuiPrivate ks::warnings)

# The waveforms' shader, for each graphics API that Qt uses on Linux and macOS
# (specs/waveforms/spec.md requirement 25).
qt_add_shaders(ks_ui "ks_ui_shaders"
    PREFIX "/ks/ui"
    GLSL "300es,330"
    MSL 12
    NOHLSL
    FILES
        shaders/waveform.frag
        shaders/waveform.vert)

# Without Qt's macros `signals`, `slots`, and `emit`: ks::ipc has a member named
# `slots`. Q_SIGNALS, Q_SLOTS, and Q_EMIT are the same.
target_compile_definitions(ks_ui PRIVATE QT_NO_KEYWORDS)

# The generated code that registers the types includes their headers.
target_include_directories(ks_ui PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})

# The module's plugin, which window.cpp imports, is a library of its own that
# links to ks_ui, so whoever uses ks::ui needs both.
add_library(ks_ui_module INTERFACE)
add_library(ks::ui ALIAS ks_ui_module)
target_link_libraries(ks_ui_module INTERFACE ks_ui ks_uiplugin)
