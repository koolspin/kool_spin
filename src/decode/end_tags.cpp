// SPDX-License-Identifier: GPL-3.0-or-later
#include <ks/decode/end_tags.h>

#include <ks/decode/decoder.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <ranges>
#include <span>
#include <string_view>

namespace ks::decode {

namespace {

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

} // namespace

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

} // namespace ks::decode
