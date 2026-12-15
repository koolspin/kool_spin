// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// ks::decode's private parts: FFmpeg's contexts behind a Decoder, and the
/// steps that open a file, which read_identity() shares
/// (specs/read-job/spec.md requirement 2). Not installed: only ks::decode's
/// own sources include it.

#include <ks/decode/decoder.h>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/mem.h>
#include <libswresample/swresample.h>
#include <xxhash.h>
}

#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace ks::decode::detail {

/// FFmpeg's text for `error`.
std::string av_error_text(int error);

/// `source`, ending before the ID3v1 and APEv2 tags at its end
/// (specs/read-job/spec.md requirement 3), or the errno value of a read that
/// failed while looking for them. A source that can't give its size, as for
/// something that isn't a regular file, is given back as it is.
std::expected<std::unique_ptr<Source>, int> without_end_tags(std::unique_ptr<Source> source);

/// Tells the demuxer to skip every stream but the audio.
void skip_other_streams(DecoderState& state);

/// Frees xxHash's state.
struct XxhStateDeleter {
    void operator()(XXH3_state_t* state) const noexcept { XXH3_freeState(state); }
};

/// The system's text for errno value `error`.
std::string errno_text(int error);

/// Turns FFmpeg's logging off, once: a decoder reports what matters through
/// its refusals, errors, and skipped packets, and the worker's standard error
/// is for starting failures only (specs/decode-worker/spec.md requirement
/// 20).
void quiet_ffmpeg();

/// What FFmpeg reads through: the source, the position it has reached, and
/// the first error the source gave.
struct Input {
    std::unique_ptr<Source> source;
    std::uint64_t position = 0;
    std::optional<int> error;
};

/// FFmpeg's read callback: the next bytes from the source.
int read_input(void* opaque, std::uint8_t* buffer, int size);

/// FFmpeg's seek callback: moves the position, or gives the size for
/// AVSEEK_SIZE.
std::int64_t seek_input(void* opaque, std::int64_t offset, int whence);

/// Frees an AVIOContext and its buffer, which FFmpeg may have replaced.
struct AvioDeleter {
    void operator()(AVIOContext* avio) const noexcept {
        av_freep(static_cast<void*>(&avio->buffer));
        avio_context_free(&avio);
    }
};

struct FormatDeleter {
    void operator()(AVFormatContext* format) const noexcept { avformat_close_input(&format); }
};

struct CodecDeleter {
    void operator()(AVCodecContext* codec) const noexcept { avcodec_free_context(&codec); }
};

struct PacketDeleter {
    void operator()(AVPacket* packet) const noexcept { av_packet_free(&packet); }
};

struct FrameDeleter {
    void operator()(AVFrame* frame) const noexcept { av_frame_free(&frame); }
};

struct SwrDeleter {
    void operator()(SwrContext* swr) const noexcept { swr_free(&swr); }
};

/// An AVChannelLayout that uninitializes itself.
class ChannelLayout {
public:
    ChannelLayout() = default;
    ChannelLayout(const ChannelLayout&) = delete;
    ChannelLayout& operator=(const ChannelLayout&) = delete;
    ChannelLayout(ChannelLayout&&) = delete;
    ChannelLayout& operator=(ChannelLayout&&) = delete;
    ~ChannelLayout() { av_channel_layout_uninit(&layout_); }

    /// `layout`, or the default layout for its channel count when its order
    /// isn't known, as swresample needs. False if it can't be copied.
    bool set(const AVChannelLayout& layout) {
        av_channel_layout_uninit(&layout_);
        if (layout.order == AV_CHANNEL_ORDER_UNSPEC) {
            av_channel_layout_default(&layout_, layout.nb_channels);
            return true;
        }
        return av_channel_layout_copy(&layout_, &layout) == 0;
    }

    [[nodiscard]] const AVChannelLayout& get() const noexcept { return layout_; }

private:
    AVChannelLayout layout_{};
};

/// Everything a Decoder holds: FFmpeg's contexts, and the frames decoded but
/// not yet read. At a fixed address, since FFmpeg holds a pointer to `input`.
/// read_identity() uses the same opening steps.
struct DecoderState {
    Input input;
    std::unique_ptr<AVIOContext, AvioDeleter> avio;
    std::unique_ptr<AVFormatContext, FormatDeleter> format;
    std::unique_ptr<AVCodecContext, CodecDeleter> codec;
    std::unique_ptr<AVPacket, PacketDeleter> packet;
    std::unique_ptr<AVFrame, FrameDeleter> frame;
    int stream = -1;
    DecoderInfo info;

    /// The converter, and the input layout and format it was made for.
    std::unique_ptr<SwrContext, SwrDeleter> swr;
    ChannelLayout swr_layout;
    int swr_format = -1;

    /// Interleaved stereo frames decoded but not yet read, from
    /// `pending_offset` (in samples).
    std::vector<float> pending;
    std::size_t pending_offset = 0;
    /// The demuxer has ended, and the decoder has been told.
    bool input_ended = false;
    /// The decoder has given its last frame.
    bool finished = false;
    /// The error read() keeps returning, once there's been one.
    std::optional<DecodeError> error;
    std::uint64_t skipped = 0;
    /// With Decoder::open_hashing(): the hash of the stream's packets so far.
    std::unique_ptr<XXH3_state_t, XxhStateDeleter> hasher;
    /// Hashing failed: there's no hash.
    bool hash_failed = false;

    /// Opens the file through the source: FFmpeg's I/O and its demuxer.
    std::optional<Refusal> open_input();
    /// Finds the best audio stream, and opens its decoder.
    std::optional<Refusal> open_codec();
    /// Checks the stream's rate and channels, and fills `info`. Refuses a
    /// stream longer than a track can hold only if `refuse_too_long`.
    std::optional<Refusal> describe(bool refuse_too_long = true);

    /// Decodes until `pending` holds at least one frame, or the decoder has
    /// finished. Returns the error that stopped it, if one did.
    std::optional<DecodeError> decode_more();
    /// Reads the next packet and gives it to the decoder; at the end of the
    /// file, tells the decoder so. Returns the error that stopped it, if one
    /// did.
    std::optional<DecodeError> feed();

    /// Converts `frame` to interleaved stereo float, into `pending`.
    std::optional<DecodeError> convert();

    /// Why the file can't be opened, when FFmpeg reports `result`: the
    /// source's own error if it had one.
    [[nodiscard]] Refusal unreadable(int result) const {
        return Refusal{.reason = RefusalReason::Unreadable,
                       .text = input.error
                                   ? "can't read the file: " + errno_text(*input.error)
                                   : "not an audio file it can read: " + av_error_text(result)};
    }

    /// The error to report when FFmpeg reports `result`: the source's own
    /// error if it had one.
    [[nodiscard]] DecodeError failure(int result) const {
        if (input.error) {
            return DecodeError{.text = "reading the file failed: " + errno_text(*input.error)};
        }
        return DecodeError{.text = "decoding failed: " + av_error_text(result)};
    }
};

} // namespace ks::decode::detail
