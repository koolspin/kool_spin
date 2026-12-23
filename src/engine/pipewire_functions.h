// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// The functions we call in libpipewire, loaded at run time
/// (specs/pipewire-backend/spec.md requirements 2 and 15). Linux only, and
/// internal to ks::engine. PipeWire's headers also have inline functions,
/// which need no loading.

#include <ks/core/realtime.h>
#include <ks/engine/audio_backend.h>

#include <pipewire/pipewire.h>

#include <cstddef>
#include <expected>

namespace ks::engine {

/// libpipewire's functions, named as there without "pw_".
struct PipeWireFunctions {
    decltype(&pw_get_library_version) get_library_version = nullptr;
    decltype(&pw_init) init = nullptr;

    decltype(&pw_thread_loop_new) thread_loop_new = nullptr;
    decltype(&pw_thread_loop_destroy) thread_loop_destroy = nullptr;
    decltype(&pw_thread_loop_get_loop) thread_loop_get_loop = nullptr;
    decltype(&pw_thread_loop_start) thread_loop_start = nullptr;
    decltype(&pw_thread_loop_stop) thread_loop_stop = nullptr;
    decltype(&pw_thread_loop_lock) thread_loop_lock = nullptr;
    decltype(&pw_thread_loop_unlock) thread_loop_unlock = nullptr;
    decltype(&pw_thread_loop_get_time) thread_loop_get_time = nullptr;
    decltype(&pw_thread_loop_timed_wait_full) thread_loop_timed_wait_full = nullptr;
    decltype(&pw_thread_loop_signal) thread_loop_signal = nullptr;

    decltype(&pw_properties_new_dict) properties_new_dict = nullptr;
    decltype(&pw_context_new) context_new = nullptr;
    decltype(&pw_context_destroy) context_destroy = nullptr;
    decltype(&pw_context_connect) context_connect = nullptr;
    decltype(&pw_core_disconnect) core_disconnect = nullptr;
    decltype(&pw_proxy_destroy) proxy_destroy = nullptr;

    decltype(&pw_stream_new) stream_new = nullptr;
    decltype(&pw_stream_destroy) stream_destroy = nullptr;
    decltype(&pw_stream_add_listener) stream_add_listener = nullptr;
    decltype(&pw_stream_connect) stream_connect = nullptr;
    decltype(&pw_stream_set_active) stream_set_active = nullptr;

    // The three functions the process callback calls, on the audio thread.
    // They're C functions in a library that clang can't see into, so it can't
    // check that they don't block, and rejects calls to them. We declare that
    // they don't: PipeWire documents them for use in a real-time process
    // callback. RealtimeSanitizer still checks what they do at run time. The
    // maintainer approved this for these three only
    // (specs/pipewire-backend/spec.md requirement 15): don't add others
    // without the maintainer's approval.
    pw_buffer* (*stream_dequeue_buffer)(pw_stream* stream) noexcept KS_NONBLOCKING = nullptr;
    int (*stream_queue_buffer)(pw_stream* stream,
                               pw_buffer* buffer) noexcept KS_NONBLOCKING = nullptr;
    int (*stream_get_time_n)(pw_stream* stream, pw_time* time,
                             std::size_t size) noexcept KS_NONBLOCKING = nullptr;
};

/// libpipewire's functions, loading and initializing it on the first call.
/// NoBackend if it can't be used. The library stays loaded.
[[nodiscard]] std::expected<const PipeWireFunctions*, BackendError> pipewire_functions();

} // namespace ks::engine
