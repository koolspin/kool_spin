// SPDX-License-Identifier: GPL-3.0-or-later
#include "pipewire_connection.h"

#include "pipewire_library.h"
#include <spa/param/audio/format-utils.h>
#include <spa/param/audio/type-info.h>
#include <spa/pod/iter.h>
#include <spa/utils/json.h>
#include <spa/utils/result.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <ctime>
#include <expected>
#include <format>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace ks::engine {
namespace {

std::unexpected<BackendError> failure(BackendError::Kind kind, std::string message) {
    return std::unexpected{BackendError{.kind = kind, .message = std::move(message)}};
}

/// Why the last PipeWire call failed.
std::string last_error() {
    return std::system_category().message(errno);
}

std::string_view lookup(const spa_dict& properties, const char* key) noexcept {
    const char* const value = spa_dict_lookup(&properties, key);
    return value != nullptr ? std::string_view{value} : std::string_view{};
}

/// PipeWire's name for a channel position, such as "FL".
std::string position_name(std::uint32_t position) {
    for (const spa_type_info& type : spa_type_audio_channel) {
        // The last entry has no name.
        if (type.name != nullptr && type.type == position) {
            const std::string_view name{type.name};
            return std::string{name.substr(name.rfind(':') + 1)};
        }
    }
    return "UNK";
}

/// An integer property of a format: its values, the default first, and
/// whether they're a list, a range, or only one.
struct IntProperty {
    std::span<const std::int32_t> values;
    std::uint32_t choice = SPA_CHOICE_None;
};

std::optional<IntProperty> int_property(const spa_pod& format, std::uint32_t key) noexcept {
    const spa_pod_prop* const property = spa_pod_find_prop(&format, nullptr, key);
    if (property == nullptr) {
        return std::nullopt;
    }
    std::uint32_t count = 0;
    std::uint32_t choice = SPA_CHOICE_None;
    const spa_pod* const values = spa_pod_get_values(&property->value, &count, &choice);
    if (values == nullptr || values->type != SPA_TYPE_Int || values->size != sizeof(std::int32_t) ||
        count == 0) {
        return std::nullopt;
    }
    return IntProperty{
        .values = {static_cast<const std::int32_t*>(SPA_POD_BODY_CONST(values)), count},
        .choice = choice,
    };
}

std::uint32_t positive(std::int32_t value) noexcept {
    return static_cast<std::uint32_t>(std::max(value, 0));
}

/// The rates of a format; none if it has no usable ones.
std::optional<PipeWireRates> rates_of(const spa_pod& format) {
    const std::optional<IntProperty> property = int_property(format, SPA_FORMAT_AUDIO_rate);
    if (!property || property->values.front() <= 0) {
        return std::nullopt;
    }
    PipeWireRates rates;
    rates.default_rate = positive(property->values.front());
    const std::span<const std::int32_t> choices = property->values.subspan(1);
    if ((property->choice == SPA_CHOICE_Range || property->choice == SPA_CHOICE_Step) &&
        choices.size() >= 2) {
        rates.lowest = positive(choices[0]);
        rates.highest = positive(choices[1]);
        return rates;
    }
    if (property->choice == SPA_CHOICE_Enum) {
        for (const std::int32_t choice : choices) {
            if (choice > 0 && !std::ranges::contains(rates.listed, positive(choice))) {
                rates.listed.push_back(positive(choice));
            }
        }
    }
    if (rates.listed.empty()) {
        rates.listed.push_back(rates.default_rate);
    }
    return rates;
}

/// Reads one of a sink's formats into `sink`, if it's PCM, and has more
/// channels than the formats read before.
void read_format(const spa_pod& format, PipeWireSink& sink) {
    std::uint32_t type = 0;
    std::uint32_t subtype = 0;
    if (spa_format_parse(&format, &type, &subtype) < 0 || type != SPA_MEDIA_TYPE_audio ||
        subtype != SPA_MEDIA_SUBTYPE_raw) {
        return;
    }
    const std::optional<IntProperty> channels = int_property(format, SPA_FORMAT_AUDIO_channels);
    std::optional<PipeWireRates> rates = rates_of(format);
    if (!channels || !rates) {
        return;
    }
    const std::size_t count = positive(channels->values.front());
    if (count <= sink.positions.size() || count > SPA_AUDIO_MAX_CHANNELS) {
        return;
    }
    std::array<std::uint32_t, SPA_AUDIO_MAX_CHANNELS> positions{};
    if (const spa_pod_prop* const property =
            spa_pod_find_prop(&format, nullptr, SPA_FORMAT_AUDIO_position)) {
        static_cast<void>(spa_pod_copy_array(&property->value, SPA_TYPE_Id, positions.data(),
                                             std::uint32_t{positions.size()}));
    }
    const std::span<const std::uint32_t> used = std::span{positions}.first(count);
    sink.positions.assign(used.begin(), used.end());
    sink.device.positions.clear();
    for (const std::uint32_t position : used) {
        sink.device.positions.push_back(position_name(position));
    }
    sink.device.rates = std::move(*rates);
}

/// The name in the metadata's value, `{ "name": "..." }`, or nothing.
std::string sink_name(const char* value) {
    spa_json outer{};
    spa_json object{};
    spa_json_init(&outer, value, std::strlen(value));
    if (spa_json_enter_object(&outer, &object) <= 0) {
        return {};
    }
    std::array<char, 1'024> text{};
    constexpr int kSize{text.size()};
    while (spa_json_get_string(&object, text.data(), kSize) > 0) {
        if (std::string_view{text.data()} == "name") {
            return spa_json_get_string(&object, text.data(), kSize) > 0 ? std::string{text.data()}
                                                                        : std::string{};
        }
        const char* skipped = nullptr;
        if (spa_json_next(&object, &skipped) <= 0) {
            break;
        }
    }
    return {};
}

} // namespace

const pw_core_events PipeWireConnection::kCoreEvents = [] {
    pw_core_events events{};
    events.version = PW_VERSION_CORE_EVENTS;
    events.done = &PipeWireConnection::on_done;
    events.error = &PipeWireConnection::on_error;
    return events;
}();

const pw_registry_events PipeWireConnection::kRegistryEvents = [] {
    pw_registry_events events{};
    events.version = PW_VERSION_REGISTRY_EVENTS;
    events.global = &PipeWireConnection::on_global;
    events.global_remove = &PipeWireConnection::on_global_remove;
    return events;
}();

const pw_node_events PipeWireConnection::kNodeEvents = [] {
    pw_node_events events{};
    events.version = PW_VERSION_NODE_EVENTS;
    events.param = &PipeWireConnection::on_node_param;
    return events;
}();

const pw_metadata_events PipeWireConnection::kMetadataEvents = [] {
    pw_metadata_events events{};
    events.version = PW_VERSION_METADATA_EVENTS;
    events.property = &PipeWireConnection::on_metadata;
    return events;
}();

PipeWireConnection::Locked::Locked(const PipeWireConnection& connection) noexcept
    : connection_{&connection} {
    connection_->functions_->thread_loop_lock(connection_->loop_);
}

PipeWireConnection::Locked::~Locked() {
    connection_->functions_->thread_loop_unlock(connection_->loop_);
}

std::expected<std::shared_ptr<PipeWireConnection>, BackendError> PipeWireConnection::connect() {
    const std::expected<const PipeWireFunctions*, BackendError> functions = pipewire_functions();
    if (!functions) {
        return std::unexpected{functions.error()};
    }
    auto connection = std::make_shared<PipeWireConnection>(**functions);
    if (auto opened = connection->open(); !opened) {
        return std::unexpected{std::move(opened.error())};
    }
    return connection;
}

PipeWireConnection::PipeWireConnection(const PipeWireFunctions& functions) noexcept
    : functions_{&functions} {}

std::expected<void, BackendError> PipeWireConnection::open() {
    const PipeWireFunctions& f = *functions_;
    loop_ = f.thread_loop_new("ks-pipewire", nullptr);
    if (loop_ == nullptr) {
        return failure(BackendError::Kind::NoBackend,
                       std::format("PipeWire couldn't be set up: {}", last_error()));
    }
    // Its real-time module raises the audio thread's priority, now if the user
    // may have it, and otherwise a few milliseconds later, through rtkit.
    const char* const config = pipewire_client_config(f.get_library_version());
    const std::array items{
        spa_dict_item{.key = PW_KEY_CONFIG_NAME, .value = config},
        spa_dict_item{.key = PW_KEY_APP_NAME, .value = "kool_spin"},
    };
    const spa_dict properties{
        .flags = 0, .n_items = std::uint32_t{items.size()}, .items = items.data()};
    context_ = f.context_new(f.thread_loop_get_loop(loop_), f.properties_new_dict(&properties), 0);
    keep_dbus_loaded();
    if (context_ == nullptr) {
        return failure(BackendError::Kind::NoBackend,
                       std::format("PipeWire couldn't be set up: {}", last_error()));
    }
    core_ = f.context_connect(context_, nullptr, 0);
    if (core_ == nullptr) {
        return failure(BackendError::Kind::NoBackend,
                       std::format("couldn't connect to PipeWire: {}", last_error()));
    }
    // The loop's thread hasn't started, so nothing needs the lock yet.
    pw_core_add_listener(core_, &core_hook_, &kCoreEvents, this);
    registry_ = pw_core_get_registry(core_, PW_VERSION_REGISTRY, 0);
    if (registry_ == nullptr) {
        return failure(BackendError::Kind::NoBackend,
                       std::format("couldn't list PipeWire's objects: {}", last_error()));
    }
    pw_registry_add_listener(registry_, &registry_hook_, &kRegistryEvents, this);
    first_sync_ = sync();
    if (f.thread_loop_start(loop_) < 0) {
        return failure(BackendError::Kind::NoBackend,
                       std::format("PipeWire's thread couldn't be started: {}", last_error()));
    }
    return {};
}

PipeWireConnection::~PipeWireConnection() {
    const PipeWireFunctions& f = *functions_;
    if (loop_ == nullptr) {
        return;
    }
    // Once its thread has gone, nothing needs the lock.
    f.thread_loop_stop(loop_);
    for (const auto& [id, node] : nodes_) {
        remove_node(*node);
    }
    remove_metadata();
    if (registry_ != nullptr) {
        spa_hook_remove(&registry_hook_);
        // PipeWire's own objects are proxies, whatever their type says.
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
        f.proxy_destroy(reinterpret_cast<pw_proxy*>(registry_));
    }
    if (core_ != nullptr) {
        spa_hook_remove(&core_hook_);
        static_cast<void>(f.core_disconnect(core_));
    }
    if (context_ != nullptr) {
        f.context_destroy(context_);
    }
    f.thread_loop_destroy(loop_);
}

std::expected<void, BackendError> PipeWireConnection::wait_for_sinks() {
    const Locked lock{*this};
    timespec deadline{};
    functions_->thread_loop_get_time(loop_, &deadline,
                                     std::chrono::nanoseconds{kPipeWireAnswerTimeout}.count());
    while (!listed_ && !ended_) {
        if (functions_->thread_loop_timed_wait_full(loop_, &deadline) < 0) {
            return failure(
                BackendError::Kind::OpenFailed,
                std::format("PipeWire didn't answer within {} s", kPipeWireAnswerTimeout.count()));
        }
    }
    if (ended_) {
        return failure(BackendError::Kind::NoBackend, "PipeWire closed the connection");
    }
    return {};
}

bool PipeWireConnection::ended() const noexcept {
    const Locked lock{*this};
    return ended_;
}

std::vector<PipeWireSink> PipeWireConnection::sinks() const {
    const Locked lock{*this};
    std::vector<PipeWireSink> sinks;
    if (ended_) {
        return sinks;
    }
    for (const auto& [id, node] : nodes_) {
        sinks.push_back(node->sink);
        sinks.back().device.is_default = node->sink.device.node_name == default_sink_;
    }
    std::ranges::stable_sort(sinks, {}, [](const PipeWireSink& sink) -> const std::string& {
        return sink.device.node_name;
    });
    return sinks;
}

std::optional<PipeWireSink> PipeWireConnection::find(std::string_view node_name) {
    const Locked lock{*this};
    if (ended_) {
        return std::nullopt;
    }
    for (const auto& [id, node] : nodes_) {
        if (node->sink.device.node_name != node_name) {
            continue;
        }
        if (node->sink.format_known()) {
            return node->sink;
        }
        if (!node->asked) {
            ask_format(*node);
        }
    }
    return std::nullopt;
}

void PipeWireConnection::watch(std::uint32_t id, std::atomic<bool>& lost) {
    const Locked lock{*this};
    watchers_.push_back(Watcher{.sink = id, .lost = &lost});
    if (ended_ || !nodes_.contains(id)) {
        lost.store(true, std::memory_order_release);
    }
}

void PipeWireConnection::unwatch(const std::atomic<bool>& lost) noexcept {
    const Locked lock{*this};
    std::erase_if(watchers_, [&](const Watcher& watcher) { return watcher.lost == &lost; });
}

int PipeWireConnection::sync() noexcept {
    return pw_core_sync(core_, PW_ID_CORE, 0);
}

void PipeWireConnection::ask_format(Node& node) noexcept {
    pw_node_enum_params(node.proxy, 0, SPA_PARAM_EnumFormat, 0, UINT32_MAX, nullptr);
    node.asked = sync();
}

void PipeWireConnection::add_sink(std::uint32_t id, const spa_dict& properties) {
    const std::string_view name = lookup(properties, PW_KEY_NODE_NAME);
    if (name.empty()) {
        return;
    }
    const std::string_view description = lookup(properties, PW_KEY_NODE_DESCRIPTION);
    auto node = std::make_unique<Node>();
    node->sink.id = id;
    node->sink.device.node_name = name;
    node->sink.device.description = description.empty() ? name : description;
    node->proxy = static_cast<pw_node*>(
        pw_registry_bind(registry_, id, PW_TYPE_INTERFACE_Node, PW_VERSION_NODE, 0));
    if (node->proxy == nullptr) {
        return;
    }
    pw_node_add_listener(node->proxy, &node->hook, &kNodeEvents, node.get());
    ask_format(*node);
    nodes_.insert_or_assign(id, std::move(node));
}

void PipeWireConnection::add_metadata(std::uint32_t id) {
    remove_metadata();
    metadata_ = static_cast<pw_metadata*>(
        pw_registry_bind(registry_, id, PW_TYPE_INTERFACE_Metadata, PW_VERSION_METADATA, 0));
    if (metadata_ != nullptr) {
        metadata_id_ = id;
        pw_metadata_add_listener(metadata_, &metadata_hook_, &kMetadataEvents, this);
    }
}

void PipeWireConnection::remove(std::uint32_t id) noexcept {
    if (metadata_id_ == id) {
        remove_metadata();
        return;
    }
    const auto found = nodes_.find(id);
    if (found == nodes_.end()) {
        return;
    }
    remove_node(*found->second);
    nodes_.erase(found);
    for (const Watcher& watcher : watchers_) {
        if (watcher.sink == id) {
            watcher.lost->store(true, std::memory_order_release);
        }
    }
}

void PipeWireConnection::remove_metadata() noexcept {
    if (metadata_ != nullptr) {
        spa_hook_remove(&metadata_hook_);
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): a proxy
        functions_->proxy_destroy(reinterpret_cast<pw_proxy*>(metadata_));
        metadata_ = nullptr;
    }
    metadata_id_.reset();
    default_sink_.clear();
}

void PipeWireConnection::remove_node(Node& node) noexcept {
    spa_hook_remove(&node.hook);
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): a proxy
    functions_->proxy_destroy(reinterpret_cast<pw_proxy*>(node.proxy));
    node.proxy = nullptr;
}

void PipeWireConnection::done(int sequence) noexcept {
    for (const auto& [id, node] : nodes_) {
        if (node->asked == sequence) {
            node->asked.reset();
        }
    }
    if (first_sync_ == sequence) {
        first_sync_.reset();
        second_sync_ = sync();
    } else if (second_sync_ == sequence) {
        second_sync_.reset();
        listed_ = true;
        functions_->thread_loop_signal(loop_, false);
    }
}

void PipeWireConnection::end() noexcept {
    ended_ = true;
    for (const Watcher& watcher : watchers_) {
        watcher.lost->store(true, std::memory_order_release);
    }
    functions_->thread_loop_signal(loop_, false);
}

void PipeWireConnection::on_done(void* data, std::uint32_t id, int sequence) noexcept {
    if (id == PW_ID_CORE) {
        static_cast<PipeWireConnection*>(data)->done(sequence);
    }
}

void PipeWireConnection::on_error(void* data, std::uint32_t id, int /*sequence*/, int result,
                                  const char* /*message*/) noexcept {
    // Other errors are about one object: a stream hears of its own.
    if (id == PW_ID_CORE && result == -EPIPE) {
        static_cast<PipeWireConnection*>(data)->end();
    }
}

void PipeWireConnection::on_global(void* data, std::uint32_t id, std::uint32_t /*permissions*/,
                                   const char* type, std::uint32_t /*version*/,
                                   const spa_dict* properties) {
    if (properties == nullptr) {
        return;
    }
    auto* const self = static_cast<PipeWireConnection*>(data);
    const std::string_view interface{type};
    if (interface == PW_TYPE_INTERFACE_Node &&
        lookup(*properties, PW_KEY_MEDIA_CLASS) == "Audio/Sink") {
        self->add_sink(id, *properties);
    } else if (interface == PW_TYPE_INTERFACE_Metadata &&
               lookup(*properties, PW_KEY_METADATA_NAME) == "default") {
        self->add_metadata(id);
    }
}

void PipeWireConnection::on_global_remove(void* data, std::uint32_t id) noexcept {
    static_cast<PipeWireConnection*>(data)->remove(id);
}

void PipeWireConnection::on_node_param(void* data, int /*sequence*/, std::uint32_t id,
                                       std::uint32_t /*index*/, std::uint32_t /*next*/,
                                       const spa_pod* param) {
    if (id == SPA_PARAM_EnumFormat && param != nullptr) {
        read_format(*param, static_cast<Node*>(data)->sink);
    }
}

int PipeWireConnection::on_metadata(void* data, std::uint32_t subject, const char* key,
                                    const char* /*type*/, const char* value) {
    // No key: every property of the subject is cleared.
    if (subject == PW_ID_CORE &&
        (key == nullptr || std::string_view{key} == "default.audio.sink")) {
        static_cast<PipeWireConnection*>(data)->default_sink_ =
            key != nullptr && value != nullptr ? sink_name(value) : std::string{};
    }
    return 0;
}

} // namespace ks::engine
