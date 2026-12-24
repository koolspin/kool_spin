# KS_BUILD_UI: the programs and libraries that use Qt (ADR 0005 §10,
# specs/qt-build/spec.md). Only src/ui, src/apps/ui, and their tests do.

option(KS_BUILD_UI "Build the desktop UI, which needs Qt (tools/qt.sh)" ON)

if(KS_BUILD_UI)
    file(STRINGS "${CMAKE_CURRENT_LIST_DIR}/qt-version" KS_QT_VERSION LIMIT_COUNT 1)

    # The folder given to tools/qt.sh.
    if(DEFINED ENV{KS_QT_ROOT})
        set(_ks_qt_root "$ENV{KS_QT_ROOT}")
    else()
        set(_ks_qt_root "$ENV{HOME}/Qt")
    endif()
    set(KS_QT_ROOT "${_ks_qt_root}" CACHE PATH "The folder that tools/qt.sh installed Qt into")

    find_package(Qt6 ${KS_QT_VERSION} REQUIRED COMPONENTS Quick
        HINTS "${KS_QT_ROOT}/${KS_QT_VERSION}/gcc_64" "${KS_QT_ROOT}/${KS_QT_VERSION}/macos")
endif()
