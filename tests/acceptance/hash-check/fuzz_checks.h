// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// The checks of ks_end_tags_fuzz and ks_shapes_fuzz (specs/hash-check/spec.md
// requirement 19). Ordinary tests run them too, on the read-job fixtures and
// on the shapes' bytes, so they're compiled and linted in every preset.

#include <ks/decode/decoder.h>
#include <ks/decode/end_tags.h>
#include <ks/hash_check_app/shapes.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <vector>

namespace ks::hash_check::test {

/// A source over bytes in memory that notes any read reaching outside them.
class BoundedSource final : public decode::Source {
public:
    explicit BoundedSource(std::span<const std::byte> bytes) noexcept : bytes_{bytes} {}

    std::expected<std::size_t, int> read_at(std::uint64_t offset,
                                            std::span<std::byte> buffer) override {
        if (offset > bytes_.size() || buffer.size() > bytes_.size() - offset) {
            outside_ = true;
        }
        if (offset >= bytes_.size()) {
            return 0;
        }
        const std::size_t count =
            std::min<std::size_t>(buffer.size(), bytes_.size() - static_cast<std::size_t>(offset));
        std::ranges::copy(bytes_.subspan(static_cast<std::size_t>(offset), count), buffer.begin());
        return count;
    }

    std::expected<std::uint64_t, int> size() override { return bytes_.size(); }

    /// True if a read reached outside the bytes.
    [[nodiscard]] bool read_outside() const noexcept { return outside_; }

private:
    std::span<const std::byte> bytes_;
    bool outside_ = false;
};

/// audio_end() over `input`: no read outside it, and an end within it.
inline bool end_tags_checks_hold(std::span<const std::byte> input) {
    BoundedSource source{input};
    const std::expected<std::uint64_t, int> end = decode::audio_end(source, input.size());
    return end.has_value() && *end <= input.size() && !source.read_outside();
}

/// The shape finder over `input`: its first byte says whether it's an MP3
/// (bit 0) and whether the first packet has an offset (bit 1); the next
/// four, that offset (little-endian); the next two, how many of the file's
/// last bytes are its last packet. The rest is the file. No read outside the
/// file, and each shape at most once, in order.
inline bool shapes_checks_hold(std::span<const std::byte> input) {
    constexpr std::size_t kPrefix = 7;
    if (input.size() < kPrefix) {
        return true;
    }
    const auto byte = [input](std::size_t i) {
        return std::to_integer<std::uint32_t>(input.subspan(i, 1).front());
    };
    const std::span<const std::byte> file = input.subspan(kPrefix);
    hash_check_app::PacketFacts packets;
    packets.mp3 = (byte(0) & 1U) != 0;
    if ((byte(0) & 2U) != 0) {
        packets.first_offset = byte(1) | (byte(2) << 8U) | (byte(3) << 16U) | (byte(4) << 24U);
    }
    const std::size_t last = std::min<std::size_t>(byte(5) | (byte(6) << 8U), file.size());
    const std::span<const std::byte> tail = file.last(last);
    packets.last_packet.assign(tail.begin(), tail.end());

    BoundedSource source{file};
    const std::vector<hash_check_app::Shape> shapes =
        hash_check_app::find_shapes(source, file.size(), packets);
    return !source.read_outside() && std::ranges::is_sorted(shapes) &&
           std::ranges::adjacent_find(shapes) == shapes.end();
}

} // namespace ks::hash_check::test
