// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// One connection to PipeWire's daemon, and the sinks it has told us about
/// (specs/pipewire-backend/spec.md requirements 3, 5, and 13). Linux only,
/// and internal to ks::engine.

#include <ks/engine/audio_backend.h>
#include <ks/engine/pipewire_backend.h>

#include "pipewire_functions.h"
#include <pipewire/extensions/metadata.h>
#include <pipewire/pipewire.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <expected>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ks::engine {

/// How long to wait for the daemon to answer (requirement 3).
inline constexpr std::chrono::seconds kPipeWireAnswerTimeout{2};

/// A sink in PipeWire's registry.
struct PipeWireSink {
    /// The registry's number for it: another each time it appears.
    std::uint32_t id = 0;
    /// Its channels and rates are empty until its format is known.
    PipeWireDevice device;
    /// The same channels as device.positions, by PipeWire's numbers.
    std::vector<std::uint32_t> positions;

    [[nodiscard]] bool format_known() const noexcept { return !device.positions.empty(); }
};

/// A connection, with a thread of its own that hears from PipeWire. The
/// source shares it with the streams it opens, so that they may outlive the
/// source. Once it has ended, it stays so: a new one replaces it.
///
/// PipeWire's objects may only be used with the thread's loop locked, which
/// lock() does. The lock is recursive.
class PipeWireConnection {
public:
    /// Holds the loop's lock.
    class Locked {
    public:
        explicit Locked(const PipeWireConnection& connection) noexcept;
        ~Locked();
        Locked(const Locked&) = delete;
        Locked& operator=(const Locked&) = delete;
        Locked(Locked&&) = delete;
        Locked& operator=(Locked&&) = delete;

    private:
        const PipeWireConnection* connection_;
    };

    /// Connects to the daemon, without waiting for it to say anything.
    /// NoBackend if there's no library we can use, or no daemon.
    [[nodiscard]] static std::expected<std::shared_ptr<PipeWireConnection>, BackendError> connect();

    explicit PipeWireConnection(const PipeWireFunctions& functions) noexcept;
    ~PipeWireConnection();
    PipeWireConnection(const PipeWireConnection&) = delete;
    PipeWireConnection& operator=(const PipeWireConnection&) = delete;
    PipeWireConnection(PipeWireConnection&&) = delete;
    PipeWireConnection& operator=(PipeWireConnection&&) = delete;

    /// Waits until the daemon has listed the sinks, with their formats and
    /// the default. OpenFailed after kPipeWireAnswerTimeout; NoBackend if the
    /// connection ends.
    [[nodiscard]] std::expected<void, BackendError> wait_for_sinks();

    /// Whether the connection has ended.
    [[nodiscard]] bool ended() const noexcept;

    /// The sinks there now, sorted by node name.
    [[nodiscard]] std::vector<PipeWireSink> sinks() const;

    /// The sink with this node name, if it's there and its format is known.
    /// Asks for the format again if PipeWire answered without one.
    [[nodiscard]] std::optional<PipeWireSink> find(std::string_view node_name);

    /// Sets `lost` when the sink `id` leaves the registry, or the connection
    /// ends, now or later, until unwatch(). `lost` is a stream's.
    void watch(std::uint32_t id, std::atomic<bool>& lost);
    void unwatch(const std::atomic<bool>& lost) noexcept;

    [[nodiscard]] const PipeWireFunctions& functions() const noexcept { return *functions_; }
    /// For the streams, with the lock held.
    [[nodiscard]] pw_core* core() const noexcept { return core_; }

private:
    /// A sink, and our proxy for its node. It never moves: PipeWire keeps
    /// pointers to it.
    struct Node {
        PipeWireSink sink;
        pw_node* proxy = nullptr;
        spa_hook hook{};
        /// The sync that follows a request for its formats, until it's
        /// answered.
        std::optional<int> asked;
    };
    struct Watcher {
        std::uint32_t sink = 0;
        std::atomic<bool>* lost = nullptr;
    };

    std::expected<void, BackendError> open();

    // Called on the loop's thread, or with the lock held.
    [[nodiscard]] int sync() noexcept;
    void ask_format(Node& node) noexcept;
    void add_sink(std::uint32_t id, const spa_dict& properties);
    void add_metadata(std::uint32_t id);
    void remove(std::uint32_t id) noexcept;
    void remove_metadata() noexcept;
    void remove_node(Node& node) noexcept;
    void done(int sequence) noexcept;
    void end() noexcept;

    // PipeWire's events.
    static void on_done(void* data, std::uint32_t id, int sequence) noexcept;
    static void on_error(void* data, std::uint32_t id, int sequence, int result,
                         const char* message) noexcept;
    static void on_global(void* data, std::uint32_t id, std::uint32_t permissions, const char* type,
                          std::uint32_t version, const spa_dict* properties);
    static void on_global_remove(void* data, std::uint32_t id) noexcept;
    static void on_node_param(void* data, int sequence, std::uint32_t id, std::uint32_t index,
                              std::uint32_t next, const spa_pod* param);
    static int on_metadata(void* data, std::uint32_t subject, const char* key, const char* type,
                           const char* value);

    static const pw_core_events kCoreEvents;
    static const pw_registry_events kRegistryEvents;
    static const pw_node_events kNodeEvents;
    static const pw_metadata_events kMetadataEvents;

    const PipeWireFunctions* functions_;
    pw_thread_loop* loop_ = nullptr;
    pw_context* context_ = nullptr;
    pw_core* core_ = nullptr;
    pw_registry* registry_ = nullptr;
    spa_hook core_hook_{};
    spa_hook registry_hook_{};

    // The rest is guarded by the loop's lock.
    std::map<std::uint32_t, std::unique_ptr<Node>> nodes_;
    /// PipeWire's "default" metadata, which names the default sink.
    std::optional<std::uint32_t> metadata_id_;
    pw_metadata* metadata_ = nullptr;
    spa_hook metadata_hook_{};
    std::string default_sink_;
    std::vector<Watcher> watchers_;
    /// The first sync is answered once the registry has been listed, and the
    /// second once the formats and the default sink, asked for meanwhile,
    /// have been too.
    std::optional<int> first_sync_;
    std::optional<int> second_sync_;
    bool listed_ = false;
    bool ended_ = false;
};

} // namespace ks::engine
