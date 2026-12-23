# ks::engine: the audio engine (ADR 0003). It renders offline, for tests, or
# through a device with miniaudio. No Qt.

add_library(ks_engine STATIC
    audio_events.cpp
    block.cpp
    command.cpp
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
    pipewire_backend.cpp
    render_core.cpp
    resume.cpp
    safety.cpp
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
        include/ks/engine/thread_priority.h
        include/ks/engine/track.h)

target_link_libraries(ks_engine
    PUBLIC ks::core ks::ipc
    PRIVATE ks::miniaudio ks::warnings)
