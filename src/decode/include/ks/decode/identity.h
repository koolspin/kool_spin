// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// A file's audio identity (specs/read-job/spec.md requirements 1 to 5): an
/// XXH3-128 hash of its best audio stream's compressed packets, read through
/// FFmpeg without decoding them, with the stream's facts. A moved, renamed,
/// or retagged file keeps its hash; a re-encoded or edited one doesn't (ADR
/// 0004 §4). Only workers use it (ADR 0002). Nothing here includes FFmpeg or
/// xxHash.

#include <ks/decode/decoder.h>

#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <variant>

namespace ks::decode {

/// What the hash covers. Raise it with any change to what is hashed,
/// including a new FFmpeg that changes the packets for a file: every track's
/// identity changes with it (requirement 3).
inline constexpr std::uint32_t kAudioHashVersion = 2;

/// An XXH3-128 hash, as xxHash's XXH128_hash_t gives its halves.
struct AudioHash {
    std::uint64_t low = 0;
    std::uint64_t high = 0;

    friend bool operator==(const AudioHash&, const AudioHash&) = default;
};

/// What read_identity() found (requirement 4).
struct AudioIdentity {
    /// XXH3-128, seed 0, of the stream's packets' payloads, in order.
    AudioHash hash;
    /// FFmpeg's short name for the file's format, such as "mp3" or
    /// "mov,mp4,m4a,3gp,3g2,mj2".
    std::string container;
    /// FFmpeg's name for the stream's codec, as DecoderInfo::codec gives it.
    std::string codec;
    std::uint32_t sample_rate = 0;
    /// The stream's own channels.
    std::uint32_t channels = 0;
    /// The sum of the packets' durations, in frames at the stream's rate,
    /// rounded, at most ipc::kMaxReadFrames; FFmpeg's estimate if a packet
    /// has no duration.
    std::uint64_t frames = 0;
    /// How many packets were hashed.
    std::uint64_t packets = 0;

    friend bool operator==(const AudioIdentity&, const AudioIdentity&) = default;
};

/// Why reading stopped before the end of the file, in one line: the source
/// failed, FFmpeg reported an error, or stopping() returned true.
struct ReadError {
    std::string text;

    friend bool operator==(const ReadError&, const ReadError&) = default;
};

/// Why read_identity() has no identity: a file it won't read, as
/// Decoder::open() refuses it (never TooLong), or an error partway.
using IdentityFailure = std::variant<Refusal, ReadError>;

/// One packet that read_identity() hashed (specs/hash-check/spec.md
/// requirement 1). Its bytes belong to read_identity(): copy what you keep.
struct Packet {
    /// Exactly the bytes that were hashed.
    std::span<const std::byte> payload;
    /// Where FFmpeg says it starts in the file, if it knows.
    std::optional<std::uint64_t> offset;
    /// Its duration in the stream's time base; 0 if it has none.
    std::int64_t duration = 0;
};

/// Called once for each hashed packet, in order.
using PacketObserver = std::function<void(const Packet&)>;

/// Opens the file and finds its best audio stream as Decoder::open() does,
/// then hashes every packet of that stream as FFmpeg's demuxer returns it,
/// without decoding (requirements 2 to 5). FFmpeg reads the file as if it
/// ended before an ID3v1 or APEv2 tag at its end, which isn't audio. Calls
/// `stopping()` before reading anything, then at least every 1,000 packets
/// and every 10 ms of reading, and gives a ReadError when it returns true.
/// `observer`, if given, sees each hashed packet, and changes nothing else.
[[nodiscard]] std::expected<AudioIdentity, IdentityFailure>
read_identity(std::unique_ptr<Source> source, const std::function<bool()>& stopping,
              const PacketObserver& observer = {});

} // namespace ks::decode
