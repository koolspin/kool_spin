# ks::ui: the desktop UI's Qt classes and QML (specs/qt-build/spec.md). Built
# only with KS_BUILD_UI.

add_library(ks_ui STATIC
    run.cpp
    window.cpp)
add_library(ks::ui ALIAS ks_ui)

target_sources(ks_ui PUBLIC
    FILE_SET HEADERS
    BASE_DIRS include
    FILES
        include/ks/ui/run.h
        include/ks/ui/window.h)

target_link_libraries(ks_ui
    PUBLIC Qt6::Quick
    PRIVATE ks::warnings)
