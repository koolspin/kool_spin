// SPDX-License-Identifier: GPL-3.0-or-later
#include <ks/decode/identity.h>

#include <ks/decode/decoder.h>
#include <ks/ipc/messages.h>

#include "decoder_state.h"

extern "C" {
#include <libavcodec/packet.h>
#include <libavformat/avformat.h>
#include <libavutil/error.h>
#include <libavutil/mathematics.h>
}

#include <xxhash.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <memory>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace ks::decode {

namespace {

using Clock = std::chrono::steady_clock;

/// The most packets read between two calls to stopping() (requirement 5).
constexpr std::uint64_t kPacketsPerCheck = 1'000;

/// The longest time between two calls to stopping() (requirement 5).
constexpr std::chrono::milliseconds kTimePerCheck{10};

struct XxhStateDeleter {
    void operator()(XXH3_state_t* state) const noexcept { XXH3_freeState(state); }
};

struct PacketDeleter {
    void operator()(AVPacket* packet) const noexcept { av_packet_free(&packet); }
};

/// The ReadError for FFmpeg's `result`: the source's own error, if it had
/// one.
ReadError read_failure(const detail::DecoderState& state, int result) {
    if (state.input.error) {
        return ReadError{.text =
                             "reading the file failed: " + detail::errno_text(*state.input.error)};
    }
    return ReadError{.text = "reading the file failed: " + detail::av_error_text(result)};
}

/// An ID3v1 tag's size, at the end of a file, and its first bytes.
constexpr std::uint64_t kId3v1Size = 128;
constexpr std::string_view kId3v1Magic = "TAG";

/// An APEv2 tag's footer, and its header if it has one: 32 bytes each,
/// beginning "APETAGEX", then the version, the tag's size without its
/// header, the item count, and the flags, as little-endian 32-bit numbers.
constexpr std::uint64_t kApeFooterSize = 32;
constexpr std::string_view kApeMagic = "APETAGEX";
constexpr std::size_t kApeSizeAt = 12;
constexpr std::size_t kApeFlagsAt = 20;
constexpr std::uint32_t kApeHasHeader = 1U << 31U;
constexpr std::uint32_t kApeIsHeader = 1U << 29U;

/// Reads `buffer.size()` bytes at `offset`. False if the source ends first.
std::expected<bool, int> read_fully(Source& source, std::uint64_t offset,
                                    std::span<std::byte> buffer) {
    while (!buffer.empty()) {
        const std::expected<std::size_t, int> read = source.read_at(offset, buffer);
        if (!read) {
            return std::unexpected{read.error()};
        }
        if (*read == 0) {
            return false;
        }
        const std::size_t got = std::min(*read, buffer.size());
        offset += got;
        buffer = buffer.subspan(got);
    }
    return true;
}

/// True if `bytes` begin with `magic`.
bool begins_with(std::span<const std::byte> bytes, std::string_view magic) {
    return bytes.size() >= magic.size() &&
           std::ranges::equal(bytes.first(magic.size()), magic, {}, {},
                              [](char c) { return static_cast<std::byte>(c); });
}

/// The little-endian 32-bit number at `at` in `bytes`.
std::uint32_t le32(std::span<const std::byte> bytes, std::size_t at) {
    std::uint32_t value = 0;
    for (const std::byte b : bytes.subspan(at, 4) | std::views::reverse) {
        value = (value << 8U) | std::to_integer<std::uint32_t>(b);
    }
    return value;
}

/// Where the audio of a file of `size` bytes ends: before an ID3v1 tag at
/// its end, and before an APEv2 tag that ends there or at the end of the
/// file (requirement 3).
std::expected<std::uint64_t, int> audio_end(Source& source, std::uint64_t size) {
    std::uint64_t end = size;
    std::array<std::byte, kApeFooterSize> bytes{};
    if (end >= kId3v1Size) {
        const std::span<std::byte> magic = std::span{bytes}.first(kId3v1Magic.size());
        const std::expected<bool, int> read = read_fully(source, end - kId3v1Size, magic);
        if (!read) {
            return std::unexpected{read.error()};
        }
        if (*read && begins_with(magic, kId3v1Magic)) {
            end -= kId3v1Size;
        }
    }
    if (end >= kApeFooterSize) {
        const std::expected<bool, int> read = read_fully(source, end - kApeFooterSize, bytes);
        if (!read) {
            return std::unexpected{read.error()};
        }
        const std::uint64_t tag = le32(bytes, kApeSizeAt);
        const std::uint32_t flags = le32(bytes, kApeFlagsAt);
        const std::uint64_t whole = tag + ((flags & kApeHasHeader) != 0 ? kApeFooterSize : 0);
        if (*read && begins_with(bytes, kApeMagic) && (flags & kApeIsHeader) == 0 &&
            tag >= kApeFooterSize && whole <= end) {
            end -= whole;
        }
    }
    return end;
}

/// Another source, ending at `end`: the file without the tags at its end.
class EndedSource final : public Source {
public:
    EndedSource(std::unique_ptr<Source> inner, std::uint64_t end) noexcept
        : inner_{std::move(inner)}, end_{end} {}

    std::expected<std::size_t, int> read_at(std::uint64_t offset,
                                            std::span<std::byte> buffer) override {
        if (offset >= end_) {
            return 0;
        }
        return inner_->read_at(offset, buffer.first(static_cast<std::size_t>(
                                           std::min<std::uint64_t>(buffer.size(), end_ - offset))));
    }

    std::expected<std::uint64_t, int> size() override { return end_; }

private:
    std::unique_ptr<Source> inner_;
    std::uint64_t end_;
};

/// `source`, ending before the tags at its end (requirement 3). A source
/// that can't give its size, as for something that isn't a regular file,
/// is read as it is.
std::expected<std::unique_ptr<Source>, ReadError> without_end_tags(std::unique_ptr<Source> source) {
    const std::expected<std::uint64_t, int> size = source->size();
    if (!size) {
        return source;
    }
    const std::expected<std::uint64_t, int> end = audio_end(*source, *size);
    if (!end) {
        return std::unexpected{
            ReadError{.text = "reading the file failed: " + detail::errno_text(end.error())}};
    }
    if (*end == *size) {
        return source;
    }
    return std::make_unique<EndedSource>(std::move(source), *end);
}

/// What hashing the stream's packets found.
struct Packets {
    XXH128_hash_t hash{};
    std::uint64_t count = 0;
    /// The sum of the packets' durations, in the stream's time base, if
    /// every packet had one.
    std::optional<std::int64_t> duration;
};

/// Opens the file as Decoder::open() does, except that a file longer than a
/// track can hold is still read (requirement 2).
std::optional<Refusal> open_for_reading(detail::DecoderState& state) {
    if (std::optional<Refusal> refused = state.open_input()) {
        return refused;
    }
    if (std::optional<Refusal> refused = state.open_codec()) {
        return refused;
    }
    return state.describe(false);
}

/// Tells the demuxer to skip every stream but the audio.
void skip_other_streams(detail::DecoderState& state) {
    const std::span<AVStream*> streams{state.format->streams, state.format->nb_streams};
    std::size_t index = 0;
    for (AVStream* const stream : streams) {
        if (std::cmp_not_equal(index, state.stream)) {
            stream->discard = AVDISCARD_ALL;
        }
        ++index;
    }
}

/// Hashes the payload of every packet of the audio stream, in the order the
/// demuxer returns them, asking `stopping()` at least every
/// kPacketsPerCheck packets and kTimePerCheck (requirements 3 and 5).
std::expected<Packets, ReadError> hash_packets(detail::DecoderState& state,
                                               const std::function<bool()>& stopping) {
    const std::unique_ptr<AVPacket, PacketDeleter> packet{av_packet_alloc()};
    const std::unique_ptr<XXH3_state_t, XxhStateDeleter> hasher{XXH3_createState()};
    if (!packet || !hasher || XXH3_128bits_reset(hasher.get()) != XXH_OK) {
        return std::unexpected{ReadError{.text = "out of memory"}};
    }
    Packets packets;
    std::int64_t duration = 0;
    bool every_duration = true;
    std::uint64_t since_check = kPacketsPerCheck;
    Clock::time_point checked = Clock::now();
    for (;;) {
        const Clock::time_point now = Clock::now();
        if (since_check >= kPacketsPerCheck || now - checked >= kTimePerCheck) {
            if (stopping()) {
                return std::unexpected{ReadError{.text = "stopped"}};
            }
            since_check = 0;
            checked = now;
        }
        const int result = av_read_frame(state.format.get(), packet.get());
        if (result == AVERROR_EOF) {
            break;
        }
        if (result < 0) {
            return std::unexpected{read_failure(state, result)};
        }
        ++since_check;
        const bool ours = packet->stream_index == state.stream;
        const bool hashed = !ours || packet->size <= 0 ||
                            XXH3_128bits_update(hasher.get(), packet->data,
                                                static_cast<std::size_t>(packet->size)) == XXH_OK;
        if (ours) {
            every_duration = every_duration && packet->duration > 0;
            duration += std::max<std::int64_t>(packet->duration, 0);
            ++packets.count;
        }
        av_packet_unref(packet.get());
        if (!hashed) {
            return std::unexpected{ReadError{.text = "hashing failed"}};
        }
    }
    // The demuxer may report the end of the file for a source that failed.
    if (state.input.error) {
        return std::unexpected{read_failure(state, AVERROR_EOF)};
    }
    packets.hash = XXH3_128bits_digest(hasher.get());
    if (every_duration) {
        packets.duration = duration;
    }
    return packets;
}

} // namespace

std::expected<AudioIdentity, IdentityFailure>
read_identity(std::unique_ptr<Source> source, const std::function<bool()>& stopping,
              [[maybe_unused]] const PacketObserver& observer) {
    // Stub (specs/hash-check/spec.md requirement 1): the observer isn't
    // called yet.
    detail::quiet_ffmpeg();
    // At a fixed address: FFmpeg holds a pointer to its input.
    auto state = std::make_unique<detail::DecoderState>();
    // Before reading anything, even the tags at the end.
    if (stopping()) {
        return std::unexpected{IdentityFailure{ReadError{.text = "stopped"}}};
    }
    std::expected<std::unique_ptr<Source>, ReadError> ended = without_end_tags(std::move(source));
    if (!ended) {
        return std::unexpected{IdentityFailure{std::move(ended.error())}};
    }
    state->input.source = std::move(*ended);
    if (std::optional<Refusal> refused = open_for_reading(*state)) {
        return std::unexpected{IdentityFailure{std::move(*refused)}};
    }
    skip_other_streams(*state);
    std::expected<Packets, ReadError> packets = hash_packets(*state, stopping);
    if (!packets) {
        return std::unexpected{IdentityFailure{std::move(packets.error())}};
    }

    // The length: the packets' durations, or else FFmpeg's estimate
    // (requirement 4).
    const DecoderInfo& info = state->info;
    std::uint64_t frames = info.estimated_frames;
    if (packets->duration && packets->count > 0) {
        const std::span<AVStream*> streams{state->format->streams, state->format->nb_streams};
        const AVStream& audio = *streams[static_cast<std::size_t>(state->stream)];
        frames = static_cast<std::uint64_t>(std::max<std::int64_t>(
            av_rescale_q_rnd(*packets->duration, audio.time_base,
                             AVRational{.num = 1, .den = static_cast<int>(info.sample_rate)},
                             AV_ROUND_NEAR_INF),
            0));
    }
    const AVInputFormat* const input_format = state->format->iformat;
    return AudioIdentity{
        .hash = AudioHash{.low = packets->hash.low64, .high = packets->hash.high64},
        .container = input_format != nullptr ? input_format->name : "",
        .codec = info.codec,
        .sample_rate = info.sample_rate,
        .channels = info.channels,
        .frames = std::min(frames, ipc::kMaxReadFrames),
        .packets = packets->count,
    };
}

} // namespace ks::decode
