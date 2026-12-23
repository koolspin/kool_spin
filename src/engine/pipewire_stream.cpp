// SPDX-License-Identifier: GPL-3.0-or-later
#include "pipewire_stream.h"

#include <ks/core/clock.h>
#include <ks/core/realtime.h>
#include <ks/core/thread.h>
#include <ks/engine/block.h>
#include <ks/engine/interleave.h>

#include "pipewire_functions.h"
#include "pipewire_latency.h"
#include <pthread.h>
#include <spa/param/audio/format-utils.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <format>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

namespace ks::engine {
namespace {

/// How often stop() checks whether the callback has finished.
constexpr std::chrono::microseconds kStopPoll{100};

/// Why a PipeWire call returned `result`, a negative errno value.
std::string reason(int result) {
    return std::system_category().message(-result);
}

/// A PipeWire stream. It never moves: PipeWire keeps pointers to it.
class PipeWireStream final : public AudioBackend {
public:
    PipeWireStream(std::shared_ptr<PipeWireConnection> connection, const PipeWireSink& sink,
                   const PipeWireFormat& format, RenderCore& core, DriverId driver)
        : connection_{std::move(connection)}, functions_{&connection_->functions()}, core_{&core},
          driver_{driver}, format_{format}, scratch_storage_(kMaxOutputChannels * kMaxBlockFrames),
          info_{
              .backend = "PipeWire",
              .device = sink.device.description,
              .sample_rate = format.sample_rate,
              .channels = format.channels,
              .period_frames = format.period_frames,
              // Unknown: the latency comes with each block (requirement 10).
              .periods = 0,
              .output_latency = std::chrono::nanoseconds{0},
          } {
        for (std::size_t c = 0; c < kMaxOutputChannels; ++c) {
            scratch_.at(c) =
                std::span{scratch_storage_}.subspan(c * kMaxBlockFrames, kMaxBlockFrames);
        }
    }

    PipeWireStream(const PipeWireStream&) = delete;
    PipeWireStream& operator=(const PipeWireStream&) = delete;
    PipeWireStream(PipeWireStream&&) = delete;
    PipeWireStream& operator=(PipeWireStream&&) = delete;

    ~PipeWireStream() override {
        if (stream_ == nullptr) {
            return;
        }
        finish_callbacks();
        const PipeWireConnection::Locked lock{*connection_};
        connection_->unwatch(lost_);
        spa_hook_remove(&hook_);
        functions_->stream_destroy(stream_);
    }

    /// Connects the stream to `sink`, inactive. Called once.
    std::expected<void, BackendError> open(const PipeWireSink& sink) {
        const PipeWireConnection::Locked lock{*connection_};
        const std::string rate = std::format("{}", format_.sample_rate);
        const std::string latency =
            std::format("{}/{}", format_.period_frames, format_.sample_rate);
        // Requirement 9.
        const std::array items{
            spa_dict_item{.key = PW_KEY_NODE_NAME, .value = "kool_spin"},
            spa_dict_item{.key = PW_KEY_MEDIA_TYPE, .value = "Audio"},
            spa_dict_item{.key = PW_KEY_MEDIA_CATEGORY, .value = "Playback"},
            spa_dict_item{.key = PW_KEY_MEDIA_ROLE, .value = "Music"},
            spa_dict_item{.key = PW_KEY_TARGET_OBJECT, .value = sink.device.node_name.c_str()},
            // If the sink goes, fail rather than move to another. WirePlumber
            // 0.5 has a second setting for when it's gone before the stream
            // is linked; 0.4 ignores it.
            spa_dict_item{.key = PW_KEY_NODE_DONT_RECONNECT, .value = "true"},
            spa_dict_item{.key = "node.dont-fallback", .value = "true"},
            spa_dict_item{.key = PW_KEY_NODE_FORCE_RATE, .value = rate.c_str()},
            spa_dict_item{.key = PW_KEY_NODE_LATENCY, .value = latency.c_str()},
            spa_dict_item{.key = PW_KEY_STREAM_DONT_REMIX, .value = "true"},
            // The engine's level reaches the sink unchanged. WirePlumber 0.4
            // can't see a client's state.restore-props, and restores the
            // volume last set for any stream with the same role, so the
            // stream also ignores volumes that others set.
            spa_dict_item{.key = "channelmix.lock-volumes", .value = "true"},
            spa_dict_item{.key = "state.restore-props", .value = "false"},
            spa_dict_item{.key = "state.restore-target", .value = "false"},
        };
        const spa_dict properties{
            .flags = 0, .n_items = std::uint32_t{items.size()}, .items = items.data()};
        stream_ = functions_->stream_new(connection_->core(), "kool_spin",
                                         functions_->properties_new_dict(&properties));
        if (stream_ == nullptr) {
            return failure("PipeWire has no stream for it");
        }
        functions_->stream_add_listener(stream_, &hook_, &kEvents, this);
        connection_->watch(sink.id, lost_);

        // The sink's own positions, so that nothing is remixed. A sink that
        // gives none is linked in order.
        spa_audio_info_raw audio{};
        audio.format = SPA_AUDIO_FORMAT_F32;
        audio.rate = format_.sample_rate;
        audio.channels = format_.channels;
        const std::span positions = std::span{sink.positions}.first(format_.channels);
        std::ranges::copy(positions, std::begin(audio.position));
        if (std::ranges::all_of(positions, [](std::uint32_t position) {
                return position == SPA_AUDIO_CHANNEL_UNKNOWN;
            })) {
            audio.flags = SPA_AUDIO_FLAG_UNPOSITIONED;
        }
        alignas(8) std::array<std::uint8_t, 1'024> storage{};
        spa_pod_builder builder{};
        spa_pod_builder_init(&builder, storage.data(), std::uint32_t{storage.size()});
        const spa_pod* param = spa_format_audio_raw_build(&builder, SPA_PARAM_EnumFormat, &audio);

        // The process callback runs on PipeWire's audio thread.
        constexpr auto kFlags =
            static_cast<pw_stream_flags>(PW_STREAM_FLAG_AUTOCONNECT | PW_STREAM_FLAG_INACTIVE |
                                         PW_STREAM_FLAG_MAP_BUFFERS | PW_STREAM_FLAG_RT_PROCESS);
        if (const int result = functions_->stream_connect(stream_, PW_DIRECTION_OUTPUT, PW_ID_ANY,
                                                          kFlags, &param, 1);
            result < 0) {
            return failure(reason(result));
        }
        return {};
    }

    std::expected<void, BackendError> start() override {
        // The first callback after this start names its thread again.
        thread_known_.store(false, std::memory_order_relaxed);
        running_.store(true, std::memory_order_seq_cst);
        const PipeWireConnection::Locked lock{*connection_};
        if (const int result = functions_->stream_set_active(stream_, true); result < 0) {
            running_.store(false, std::memory_order_seq_cst);
            return std::unexpected{BackendError{
                .kind = BackendError::Kind::StartFailed,
                .message = std::format("could not start {}: {}", info_.device, reason(result))}};
        }
        return {};
    }

    void stop() noexcept override {
        finish_callbacks();
        const PipeWireConnection::Locked lock{*connection_};
        // Fails only if the stream has already gone.
        static_cast<void>(functions_->stream_set_active(stream_, false));
    }

    [[nodiscard]] const StreamInfo& info() const noexcept override { return info_; }

    [[nodiscard]] bool lost() const noexcept override {
        return lost_.load(std::memory_order_acquire);
    }

    [[nodiscard]] std::uint64_t callbacks() const noexcept override {
        return callbacks_.load(std::memory_order_relaxed);
    }

    [[nodiscard]] std::optional<pthread_t> render_thread() const noexcept override {
        if (!thread_known_.load(std::memory_order_acquire)) {
            return std::nullopt;
        }
        return thread_.load(std::memory_order_relaxed);
    }

private:
    [[nodiscard]] std::unexpected<BackendError> failure(const std::string& why) const {
        return std::unexpected{
            BackendError{.kind = BackendError::Kind::OpenFailed,
                         .message = std::format("could not open {}: {}", info_.device, why)}};
    }

    /// Makes every later callback do nothing, and waits for one that's
    /// rendering (requirement 12). PipeWire may call back for a while after a
    /// stream is made inactive.
    void finish_callbacks() noexcept {
        // Sequentially consistent, as in process(): either the callback sees
        // that we're stopping, or we see that it's rendering.
        running_.store(false, std::memory_order_seq_cst);
        while (rendering_.load(std::memory_order_seq_cst)) {
            std::this_thread::sleep_for(kStopPoll);
        }
    }

    // The audio thread's entry point.
    static void process(void* data) noexcept KS_NONBLOCKING {
        auto* const self = static_cast<PipeWireStream*>(data);
        self->rendering_.store(true, std::memory_order_seq_cst);
        if (self->running_.load(std::memory_order_seq_cst)) {
            self->render();
        }
        self->rendering_.store(false, std::memory_order_seq_cst);
    }

    void render() noexcept KS_NONBLOCKING {
        const auto host_time = core::monotonic_now();
        pw_buffer* const buffer = functions_->stream_dequeue_buffer(stream_);
        if (buffer == nullptr) {
            return;
        }
        // The first callback since the stream started names its thread, for
        // the control thread to raise.
        if (!thread_known_.load(std::memory_order_relaxed)) {
            thread_.store(core::current_thread(), std::memory_order_relaxed);
            thread_known_.store(true, std::memory_order_release);
        }

        std::size_t frames = 0;
        if (buffer->buffer->n_datas != 0 && buffer->buffer->datas->data != nullptr) {
            const spa_data& memory = *buffer->buffer->datas;
            const std::size_t frame_bytes = sizeof(float) * format_.channels;
            // PipeWire may leave the size to us.
            const std::uint64_t wanted =
                buffer->requested != 0 ? buffer->requested : format_.period_frames;
            frames = std::min<std::uint64_t>(wanted, memory.maxsize / frame_bytes);
            const std::span<float> out{static_cast<float*>(memory.data), frames * format_.channels};
            static_cast<void>(render_interleaved(*core_, scratch_, out, format_.channels,
                                                 format_.sample_rate, host_time, driver_,
                                                 latency(host_time)));
            memory.chunk->offset = 0;
            memory.chunk->stride = static_cast<std::int32_t>(frame_bytes);
            memory.chunk->size = static_cast<std::uint32_t>(frames * frame_bytes);
        }
        // Counted in the time PipeWire reports, in frames.
        buffer->size = frames;
        static_cast<void>(functions_->stream_queue_buffer(stream_, buffer));
        callbacks_.fetch_add(1, std::memory_order_relaxed);
    }

    /// The latency of the block about to be rendered (requirement 11).
    [[nodiscard]] std::chrono::nanoseconds
    latency(std::chrono::steady_clock::time_point host_time) const noexcept KS_NONBLOCKING {
        pw_time time{};
        if (functions_->stream_get_time_n(stream_, &time, sizeof time) < 0) {
            return std::chrono::nanoseconds{0};
        }
        return pipewire_output_latency(
            PipeWireTiming{
                .cycle_time = time.now,
                .delay = time.delay,
                .unit_numerator = time.rate.num,
                .unit_denominator = time.rate.denom,
                .queued = time.queued,
                .buffered = time.buffered,
                .sample_rate = format_.sample_rate,
            },
            host_time);
    }

    // On the connection's thread. stop() only pauses a stream, so one that
    // fails or becomes unconnected has gone (requirement 13).
    static void state_changed(void* data, pw_stream_state /*old*/, pw_stream_state state,
                              const char* /*error*/) noexcept {
        if (state == PW_STREAM_STATE_ERROR || state == PW_STREAM_STATE_UNCONNECTED) {
            static_cast<PipeWireStream*>(data)->lost_.store(true, std::memory_order_release);
        }
    }

    static const pw_stream_events kEvents;

    std::shared_ptr<PipeWireConnection> connection_;
    const PipeWireFunctions* functions_;
    RenderCore* core_;
    DriverId driver_;
    PipeWireFormat format_;
    std::vector<float> scratch_storage_;
    std::array<std::span<float>, kMaxOutputChannels> scratch_{};
    StreamInfo info_;
    pw_stream* stream_ = nullptr;
    spa_hook hook_{};
    std::atomic<bool> lost_{false};
    /// Between start() and stop().
    std::atomic<bool> running_{false};
    /// The callback is running.
    std::atomic<bool> rendering_{false};
    std::atomic<std::uint64_t> callbacks_{0};
    /// The thread of the first callback since the stream last started.
    std::atomic<pthread_t> thread_;
    std::atomic<bool> thread_known_{false};
};

const pw_stream_events PipeWireStream::kEvents = [] {
    pw_stream_events events{};
    events.version = PW_VERSION_STREAM_EVENTS;
    events.state_changed = &PipeWireStream::state_changed;
    events.process = &PipeWireStream::process;
    return events;
}();

} // namespace

std::expected<std::unique_ptr<AudioBackend>, BackendError>
open_pipewire_stream(std::shared_ptr<PipeWireConnection> connection, const PipeWireSink& sink,
                     const PipeWireFormat& format, RenderCore& core, DriverId driver) {
    auto stream =
        std::make_unique<PipeWireStream>(std::move(connection), sink, format, core, driver);
    if (auto opened = stream->open(sink); !opened) {
        return std::unexpected{std::move(opened.error())};
    }
    return stream;
}

} // namespace ks::engine
