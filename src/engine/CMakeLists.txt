# ks::engine: the audio engine (ADR 0003). It renders offline, for tests, or
# through a device with miniaudio. No Qt.

add_library(ks_engine STATIC
    audio_events.cpp
    block.cpp
    command.cpp
    core_audio_latency.cpp
    deck.cpp
    engine.cpp
    interleave.cpp
    interpolator.cpp
    miniaudio_backend.cpp
    miniaudio_device_config.cpp
    mixer.cpp
    offline.cpp
    output_controller.cpp
    paced_backend.cpp
    pipewire_format.cpp
    pipewire_latency.cpp
    render_core.cpp
    resume.cpp
    safety.cpp
    system_backend.cpp
    thread_priority.cpp
    track.cpp)
add_library(ks::engine ALIAS ks_engine)

target_sources(ks_engine PUBLIC
    FILE_SET HEADERS
    BASE_DIRS include
    FILES
        include/ks/engine/audio_backend.h
        include/ks/engine/audio_events.h
        include/ks/engine/block.h
        include/ks/engine/command.h
        include/ks/engine/deck.h
        include/ks/engine/engine.h
        include/ks/engine/interleave.h
        include/ks/engine/interpolator.h
        include/ks/engine/miniaudio_backend.h
        include/ks/engine/mixer.h
        include/ks/engine/offline.h
        include/ks/engine/output_controller.h
        include/ks/engine/paced_backend.h
        include/ks/engine/pipewire_backend.h
        include/ks/engine/render_core.h
        include/ks/engine/resume.h
        include/ks/engine/safety.h
        include/ks/engine/system_backend.h
        include/ks/engine/thread_priority.h
        include/ks/engine/track.h)

target_link_libraries(ks_engine
    PUBLIC ks::core ks::ipc
    PRIVATE ks::miniaudio ks::warnings)

# The PipeWire backend (specs/pipewire-backend/spec.md). It needs PipeWire's
# headers to build, but loads its library at run time, so nothing links to it.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    find_path(KS_PIPEWIRE_INCLUDE_DIR pipewire/pipewire.h PATH_SUFFIXES pipewire-0.3)
    find_path(KS_SPA_INCLUDE_DIR spa/support/plugin.h PATH_SUFFIXES spa-0.2)
    mark_as_advanced(KS_PIPEWIRE_INCLUDE_DIR KS_SPA_INCLUDE_DIR)
    if(NOT KS_PIPEWIRE_INCLUDE_DIR OR NOT KS_SPA_INCLUDE_DIR)
        message(FATAL_ERROR
            "PipeWire's headers weren't found. On Ubuntu: sudo apt install libpipewire-0.3-dev")
    endif()
    target_sources(ks_engine PRIVATE
        pipewire_backend.cpp
        pipewire_connection.cpp
        pipewire_library.cpp
        pipewire_stream.cpp)
    # PipeWire's method calls are macros that use this GNU extension.
    set_source_files_properties(pipewire_connection.cpp PROPERTIES
        COMPILE_OPTIONS -Wno-gnu-statement-expression-from-macro-expansion)
    target_include_directories(ks_engine SYSTEM PRIVATE
        ${KS_PIPEWIRE_INCLUDE_DIR} ${KS_SPA_INCLUDE_DIR})
    target_link_libraries(ks_engine PRIVATE ${CMAKE_DL_LIBS})
else()
    target_sources(ks_engine PRIVATE pipewire_unavailable.cpp)
endif()

# Core Audio's figures for a device's delay, which miniaudio doesn't ask for
# (specs/miniaudio-devices/spec.md requirement 7). miniaudio loads the same
# framework at run time.
if(APPLE)
    target_sources(ks_engine PRIVATE core_audio_delay.cpp)
    target_link_libraries(ks_engine PRIVATE "-framework CoreAudio")
endif()
