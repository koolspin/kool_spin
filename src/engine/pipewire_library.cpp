// SPDX-License-Identifier: GPL-3.0-or-later
#include "pipewire_library.h"

#include "pipewire_functions.h"
#include <dlfcn.h>

#include <charconv>
#include <expected>
#include <format>
#include <iterator>
#include <memory>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace ks::engine {
namespace {

struct CloseLibrary {
    void operator()(void* library) const noexcept { static_cast<void>(::dlclose(library)); }
};
using Library = std::unique_ptr<void, CloseLibrary>;

struct Loaded {
    Library library;
    PipeWireFunctions functions;
};

std::unexpected<BackendError> no_backend(std::string message) {
    return std::unexpected{
        BackendError{.kind = BackendError::Kind::NoBackend, .message = std::move(message)}};
}

/// The major and minor versions in "1.0.5"; 0 for one that isn't there.
std::pair<int, int> parse_version(std::string_view version) noexcept {
    std::pair<int, int> parsed{0, 0};
    const char* const last = std::to_address(version.end());
    const auto [end, error] = std::from_chars(std::to_address(version.begin()), last, parsed.first);
    if (error == std::errc{} && end != last && *end == '.') {
        std::from_chars(std::next(end), last, parsed.second);
    }
    return parsed;
}

/// Looks functions up, and remembers the first that isn't there.
class Lookup {
public:
    explicit Lookup(void* library) noexcept : library_{library} {}

    template <typename Function>
    void operator()(Function& function, const char* name) noexcept {
        void* const symbol = ::dlsym(library_, name);
        if (symbol == nullptr && missing_ == nullptr) {
            missing_ = name;
        }
        // dlsym() gives every function as a void*.
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
        function = reinterpret_cast<Function>(symbol);
    }

    [[nodiscard]] const char* missing() const noexcept { return missing_; }

private:
    void* library_;
    const char* missing_ = nullptr;
};

std::expected<Loaded, BackendError> load(const std::string& path) {
    Library library{::dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL)};
    if (!library) {
        // glibc's dlerror() is the calling thread's own.
        const char* const why = ::dlerror(); // NOLINT(concurrency-mt-unsafe)
        return no_backend(std::format("PipeWire's library {} couldn't be loaded: {}", path,
                                      why != nullptr ? why : "no reason given"));
    }

    PipeWireFunctions f;
    Lookup find{library.get()};
    // An old library may lack other functions too, and its age is the reason.
    find(f.get_library_version, "pw_get_library_version");
    if (find.missing() == nullptr) {
        const std::string version = f.get_library_version();
        if (parse_version(version).first < 1) {
            return no_backend(
                std::format("PipeWire {} is too old: 1.0 or later is needed", version));
        }
    }

    find(f.init, "pw_init");
    find(f.thread_loop_new, "pw_thread_loop_new");
    find(f.thread_loop_destroy, "pw_thread_loop_destroy");
    find(f.thread_loop_get_loop, "pw_thread_loop_get_loop");
    find(f.thread_loop_start, "pw_thread_loop_start");
    find(f.thread_loop_stop, "pw_thread_loop_stop");
    find(f.thread_loop_lock, "pw_thread_loop_lock");
    find(f.thread_loop_unlock, "pw_thread_loop_unlock");
    find(f.thread_loop_get_time, "pw_thread_loop_get_time");
    find(f.thread_loop_timed_wait_full, "pw_thread_loop_timed_wait_full");
    find(f.thread_loop_signal, "pw_thread_loop_signal");
    find(f.properties_new_dict, "pw_properties_new_dict");
    find(f.context_new, "pw_context_new");
    find(f.context_destroy, "pw_context_destroy");
    find(f.context_connect, "pw_context_connect");
    find(f.core_disconnect, "pw_core_disconnect");
    find(f.proxy_destroy, "pw_proxy_destroy");
    find(f.stream_new, "pw_stream_new");
    find(f.stream_destroy, "pw_stream_destroy");
    find(f.stream_add_listener, "pw_stream_add_listener");
    find(f.stream_connect, "pw_stream_connect");
    find(f.stream_set_active, "pw_stream_set_active");
    find(f.stream_dequeue_buffer, "pw_stream_dequeue_buffer");
    find(f.stream_queue_buffer, "pw_stream_queue_buffer");
    find(f.stream_get_time_n, "pw_stream_get_time_n");
    if (find.missing() != nullptr) {
        return no_backend(
            std::format("PipeWire's library {} has no function {}", path, find.missing()));
    }
    return Loaded{.library = std::move(library), .functions = f};
}

} // namespace

std::expected<std::string, BackendError> check_pipewire_library(const std::string& path) {
    return load(path).transform(
        [](const Loaded& loaded) { return std::string{loaded.functions.get_library_version()}; });
}

const char* pipewire_client_config(std::string_view version) noexcept {
    return parse_version(version) >= std::pair{1, 4} ? "client.conf" : "client-rt.conf";
}

void keep_dbus_loaded() noexcept {
    // RTLD_NODELETE outlasts the handle.
    if (void* const dbus = ::dlopen("libdbus-1.so.3", RTLD_LAZY | RTLD_NOLOAD | RTLD_NODELETE);
        dbus != nullptr) {
        ::dlclose(dbus);
    }
}

std::expected<const PipeWireFunctions*, BackendError> pipewire_functions() {
    // Kept for the life of the process: PipeWire has threads and plugins that
    // outlive any one use. A failure is kept too; a library that's installed
    // later is found by the next process.
    static const auto* const kLoaded = [] {
        auto* const loaded = new std::expected<Loaded, BackendError>{load(kPipeWireLibrary)};
        if (loaded->has_value()) {
            (*loaded)->functions.init(nullptr, nullptr);
        }
        return loaded;
    }();
    if (!kLoaded->has_value()) {
        return std::unexpected{kLoaded->error()};
    }
    return &(*kLoaded)->functions;
}

} // namespace ks::engine
