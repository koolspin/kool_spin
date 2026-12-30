# KS_BUILD_UI: the programs and libraries that use Qt (ADR 0005 §10,
# specs/qt-build/spec.md). Only src/ui, src/apps/ui, and their tests do.
#
# Never call qt_standard_project_setup() here: it would run Qt's code
# generators on every target. ks::ui turns on what it needs.

option(KS_BUILD_UI "Build the desktop UI, which needs Qt (tools/qt.sh)" ON)

if(KS_BUILD_UI)
    file(STRINGS "${CMAKE_CURRENT_LIST_DIR}/qt-version" KS_QT_VERSION LIMIT_COUNT 1)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_LIST_DIR}/qt-version")

    # The folder given to tools/qt.sh. The cache doesn't keep a default, so
    # setting the environment variable after a failed configure works.
    set(KS_QT_ROOT "" CACHE PATH
        "The folder that tools/qt.sh installed Qt into (empty: the environment's KS_QT_ROOT, or ~/Qt)")
    if(KS_QT_ROOT)
        set(_ks_qt_root "${KS_QT_ROOT}")
    elseif(NOT "$ENV{KS_QT_ROOT}" STREQUAL "")
        set(_ks_qt_root "$ENV{KS_QT_ROOT}")
    else()
        set(_ks_qt_root "$ENV{HOME}/Qt")
    endif()

    # At least that version, with the same minor version: Qt may change the
    # QRhi classes in the next one.
    string(REGEX MATCH "^([0-9]+)\\.([0-9]+)" _ks_qt_minor "${KS_QT_VERSION}")
    math(EXPR _ks_qt_next "${CMAKE_MATCH_2} + 1")
    set(_ks_qt_next "${CMAKE_MATCH_1}.${_ks_qt_next}")
    find_package(Qt6 ${KS_QT_VERSION}...<${_ks_qt_next} QUIET COMPONENTS Quick ShaderTools
        HINTS "${_ks_qt_root}/${KS_QT_VERSION}/gcc_64" "${_ks_qt_root}/${KS_QT_VERSION}/macos")

    if(NOT Qt6_FOUND)
        # CMake prints an indented line as it is, and rewraps the others.
        if(NOT Qt6_DIR)
            message(FATAL_ERROR
                "The desktop UI needs Qt ${KS_QT_VERSION} or a later ${_ks_qt_minor}, which isn't in ${_ks_qt_root}.\n"
                "  To install it:             tools/qt.sh\n"
                "  To build without the UI:   -DKS_BUILD_UI=OFF\n"
                "If it's in another folder, set KS_QT_ROOT to the one given to tools/qt.sh.")
        elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT TARGET WrapOpenGL::WrapOpenGL)
            message(FATAL_ERROR
                "Qt is in ${Qt6_DIR}, but it needs OpenGL's headers.\n"
                "  To install them:           sudo apt install libgl-dev\n"
                "  To build without the UI:   -DKS_BUILD_UI=OFF\n")
        else()
            message(FATAL_ERROR
                "Qt is in ${Qt6_DIR}, but can't be used: ${Qt6_NOT_FOUND_MESSAGE}\n"
                "  To install it again:       remove that Qt, then tools/qt.sh\n"
                "  To build without the UI:   -DKS_BUILD_UI=OFF\n")
        endif()
    endif()

    # The QRhi classes' header is among Qt's private ones, and the UI pins Qt's
    # minor version for that reason, so Qt's warning about it says nothing new.
    set(QT_NO_PRIVATE_MODULE_WARNING ON)
    find_package(Qt6 ${KS_QT_VERSION}...<${_ks_qt_next} QUIET COMPONENTS GuiPrivate
        HINTS "${_ks_qt_root}/${KS_QT_VERSION}/gcc_64" "${_ks_qt_root}/${KS_QT_VERSION}/macos")
    if(NOT TARGET Qt6::GuiPrivate)
        if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
            message(FATAL_ERROR
                "Qt is in ${Qt6_DIR}, but drawing with it needs xkbcommon's headers.\n"
                "  To install them:           sudo apt install libxkbcommon-dev\n"
                "  To build without the UI:   -DKS_BUILD_UI=OFF\n")
        else()
            message(FATAL_ERROR
                "Qt is in ${Qt6_DIR}, but its private headers can't be used: ${Qt6_NOT_FOUND_MESSAGE}\n"
                "  To install it again:       remove that Qt, then tools/qt.sh\n"
                "  To build without the UI:   -DKS_BUILD_UI=OFF\n")
        endif()
    endif()
    message(STATUS "Qt ${Qt6_VERSION}: ${Qt6_DIR}")
endif()
