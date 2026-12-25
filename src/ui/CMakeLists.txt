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
        qml/Main.qml
    SOURCES
        run.cpp
        window.cpp)

target_sources(ks_ui PUBLIC
    FILE_SET HEADERS
    BASE_DIRS include
    FILES
        include/ks/ui/run.h
        include/ks/ui/window.h)

target_link_libraries(ks_ui
    PUBLIC Qt6::Quick
    PRIVATE ks::warnings)

# The module's plugin, which window.cpp imports, is a library of its own that
# links to ks_ui, so whoever uses ks::ui needs both.
add_library(ks_ui_module INTERFACE)
add_library(ks::ui ALIAS ks_ui_module)
target_link_libraries(ks_ui_module INTERFACE ks_ui ks_uiplugin)
