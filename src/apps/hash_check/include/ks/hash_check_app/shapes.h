// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// A file's shapes (specs/hash-check/spec.md requirement 13): what's around
/// its audio, found in its bytes and its packets.

#include <ks/decode/decoder.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace ks::hash_check_app {

/// The shapes of requirement 13, in the order they're reported.
enum class Shape : std::uint8_t {
    Id3v2,
    Id3v2Twice,
    JunkBeforeAudio,
    Id3v1,
    Apev2End,
    Lyrics3,
    Id3v2End,
    CutLastFrame,
    BytesAfterLastFrame,
    Mp3gain,
};

/// Every shape, in order.
inline constexpr std::array<Shape, 10> kShapes{
    Shape::Id3v2,    Shape::Id3v2Twice,   Shape::JunkBeforeAudio,
    Shape::Id3v1,    Shape::Apev2End,     Shape::Lyrics3,
    Shape::Id3v2End, Shape::CutLastFrame, Shape::BytesAfterLastFrame,
    Shape::Mp3gain};

/// The name a shape is printed by, such as `id3v2-twice`.
[[nodiscard]] std::string_view shape_name(Shape shape);

/// What the shape finder needs from the packets.
struct PacketFacts {
    /// True for an MP3: the shapes about frames apply only to one.
    bool mp3 = false;
    /// The first packet's offset in the file, if FFmpeg gave one.
    std::optional<std::uint64_t> first_offset;
    /// The last packet's bytes; empty if there were no packets.
    std::vector<std::byte> last_packet;
};

/// The shapes of `file`, a file of `size` bytes, with `packets` its packets'
/// facts: each at most once, in kShapes's order. Reads only within `size`.
/// A shape that can't be read for sure, or a read that fails, finds
/// nothing: finding shapes never fails.
[[nodiscard]] std::vector<Shape> find_shapes(decode::Source& file, std::uint64_t size,
                                             const PacketFacts& packets);

} // namespace ks::hash_check_app
