# ks::ui_model: what the desktop UI shows and decides, without Qt, so that
# every preset builds and tests it (ADR 0005 §10, specs/ui-process/spec.md
# requirement 28; specs/waveforms/spec.md requirement 23).

add_library(ks_ui_model STATIC
    controls.cpp
    decks.cpp
    frame_stats.cpp
    meter.cpp
    overview.cpp
    playhead.cpp
    seeker.cpp
    session_line.cpp
    text.cpp
    transport.cpp
    waveform.cpp)
add_library(ks::ui_model ALIAS ks_ui_model)

target_sources(ks_ui_model PUBLIC
    FILE_SET HEADERS
    BASE_DIRS include
    FILES
        include/ks/ui_model/colors.h
        include/ks/ui_model/controls.h
        include/ks/ui_model/decks.h
        include/ks/ui_model/frame_stats.h
        include/ks/ui_model/meter.h
        include/ks/ui_model/overview.h
        include/ks/ui_model/playhead.h
        include/ks/ui_model/seeker.h
        include/ks/ui_model/session_line.h
        include/ks/ui_model/text.h
        include/ks/ui_model/transport.h
        include/ks/ui_model/unread.h
        include/ks/ui_model/waveform.h)

target_link_libraries(ks_ui_model
    PUBLIC ks::analysis_results ks::client ks::ipc
    PRIVATE ks::warnings)
