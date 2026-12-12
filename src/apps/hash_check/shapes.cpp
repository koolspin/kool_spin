// SPDX-License-Identifier: GPL-3.0-or-later
#include <ks/hash_check_app/shapes.h>

#include <ks/decode/decoder.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace ks::hash_check_app {

namespace {

using Bytes = std::vector<std::byte>;

/// The most ID3v2 tags in a row looked for at the start.
constexpr int kMaxStartTags = 16;
constexpr std::uint64_t kId3v2HeaderSize = 10;
constexpr std::uint8_t kId3v2FooterFlag = 0x10;
constexpr std::uint64_t kId3v1Size = 128;
constexpr std::uint64_t kApeFooterSize = 32;
constexpr std::uint32_t kApeHasHeader = 1U << 31U;
constexpr std::uint32_t kApeIsHeader = 1U << 29U;
/// The most APEv2 item bytes read to look for MP3Gain's item.
constexpr std::uint64_t kMaxApeItems = 1U << 20U;
/// "LYRICS200" and the 6-digit size before it.
constexpr std::uint64_t kLyrics3End = 15;
constexpr std::string_view kLyrics3Begin = "LYRICSBEGIN";
/// How much of a frame is searched for a Xing, Info, or VBRI header.
constexpr std::size_t kVbrHeaderSearch = 64;

/// `count` bytes at `offset`, if all of them can be read.
std::optional<Bytes> read_bytes(decode::Source& file, std::uint64_t size, std::uint64_t offset,
                                std::uint64_t count) {
    if (offset > size || count > size - offset) {
        return std::nullopt;
    }
    Bytes bytes(static_cast<std::size_t>(count));
    std::span<std::byte> rest{bytes};
    std::uint64_t at = offset;
    while (!rest.empty()) {
        const std::expected<std::size_t, int> read = file.read_at(at, rest);
        if (!read || *read == 0) {
            return std::nullopt;
        }
        const std::size_t got = std::min(*read, rest.size());
        at += got;
        rest = rest.subspan(got);
    }
    return bytes;
}

/// The byte at `at` in `bytes`, as a number.
std::uint32_t byte_at(std::span<const std::byte> bytes, std::size_t at) {
    return std::to_integer<std::uint32_t>(bytes.subspan(at, 1).front());
}

/// True if `bytes` begin with `magic`.
bool begins_with(std::span<const std::byte> bytes, std::string_view magic) {
    return bytes.size() >= magic.size() &&
           std::ranges::equal(bytes.first(magic.size()), magic, {}, {},
                              [](char c) { return static_cast<std::byte>(c); });
}

/// True if `bytes` hold `magic` anywhere.
bool contains(std::span<const std::byte> bytes, std::string_view magic) {
    for (std::size_t i = 0; i + magic.size() <= bytes.size(); ++i) {
        if (begins_with(bytes.subspan(i), magic)) {
            return true;
        }
    }
    return false;
}

/// The little-endian 32-bit number at `at` in `bytes`.
std::uint32_t le32(std::span<const std::byte> bytes, std::size_t at) {
    return byte_at(bytes, at) | (byte_at(bytes, at + 1) << 8U) | (byte_at(bytes, at + 2) << 16U) |
           (byte_at(bytes, at + 3) << 24U);
}

/// An ID3v2 header or footer, beginning with `magic`, if `bytes` begin with
/// a valid one: its size without its header and footer, and whether it has
/// a footer.
struct Id3v2Header {
    std::uint64_t size = 0;
    bool footer = false;

    /// The whole tag's size.
    [[nodiscard]] std::uint64_t whole() const noexcept {
        return kId3v2HeaderSize + size + (footer ? kId3v2HeaderSize : 0);
    }
};

std::optional<Id3v2Header> id3v2_header(std::span<const std::byte> bytes, std::string_view magic) {
    if (bytes.size() < kId3v2HeaderSize || !begins_with(bytes, magic) ||
        byte_at(bytes, 3) == 0xFF || byte_at(bytes, 4) == 0xFF) {
        return std::nullopt;
    }
    std::uint64_t size = 0;
    for (std::size_t i = 6; i < kId3v2HeaderSize; ++i) {
        const std::uint32_t b = byte_at(bytes, i);
        if (b >= 0x80) {
            return std::nullopt;
        }
        size = (size << 7U) | b;
    }
    return Id3v2Header{.size = size, .footer = (byte_at(bytes, 5) & kId3v2FooterFlag) != 0};
}

/// An MPEG audio frame's length in bytes, if `bytes` begin with a valid
/// frame header whose bit rate is given.
std::optional<std::uint64_t> frame_length(std::span<const std::byte> bytes) {
    if (bytes.size() < 4 || byte_at(bytes, 0) != 0xFF || (byte_at(bytes, 1) & 0xE0U) != 0xE0U) {
        return std::nullopt;
    }
    const std::uint32_t version = (byte_at(bytes, 1) >> 3U) & 3U; // 0: 2.5, 2: 2, 3: 1
    const std::uint32_t layer = (byte_at(bytes, 1) >> 1U) & 3U;   // 1: III, 2: II, 3: I
    const std::uint32_t bitrate_index = byte_at(bytes, 2) >> 4U;
    const std::uint32_t rate_index = (byte_at(bytes, 2) >> 2U) & 3U;
    const std::uint32_t padding = (byte_at(bytes, 2) >> 1U) & 1U;
    if (version == 1 || layer == 0 || bitrate_index == 0 || bitrate_index == 15 ||
        rate_index == 3) {
        return std::nullopt;
    }
    // In kbit/s, for bit rate indices 1 to 14.
    static constexpr std::array<std::uint32_t, 14> kV1L1{32,  64,  96,  128, 160, 192, 224,
                                                         256, 288, 320, 352, 384, 416, 448};
    static constexpr std::array<std::uint32_t, 14> kV1L2{32,  48,  56,  64,  80,  96,  112,
                                                         128, 160, 192, 224, 256, 320, 384};
    static constexpr std::array<std::uint32_t, 14> kV1L3{32,  40,  48,  56,  64,  80,  96,
                                                         112, 128, 160, 192, 224, 256, 320};
    static constexpr std::array<std::uint32_t, 14> kV2L1{32,  48,  56,  64,  80,  96,  112,
                                                         128, 144, 160, 176, 192, 224, 256};
    static constexpr std::array<std::uint32_t, 14> kV2L23{8,  16, 24, 32,  40,  48,  56,
                                                          64, 80, 96, 112, 128, 144, 160};
    static constexpr std::array<std::uint32_t, 3> kV1Rates{44'100, 48'000, 32'000};
    const bool mpeg1 = version == 3;
    std::span<const std::uint32_t> bitrates = kV2L23;
    if (mpeg1 && layer == 3) {
        bitrates = kV1L1;
    } else if (mpeg1 && layer == 2) {
        bitrates = kV1L2;
    } else if (mpeg1) {
        bitrates = kV1L3;
    } else if (layer == 3) {
        bitrates = kV2L1;
    }
    const std::uint64_t bitrate = std::uint64_t{bitrates[bitrate_index - 1]} * 1'000;
    // MPEG-2 halves the rates, and MPEG-2.5 quarters them.
    std::uint64_t divisor = 4;
    if (mpeg1) {
        divisor = 1;
    } else if (version == 2) {
        divisor = 2;
    }
    const std::uint64_t rate = std::span{kV1Rates}[rate_index] / divisor;
    if (layer == 3) {
        return ((12 * bitrate / rate) + padding) * 4;
    }
    const std::uint64_t factor = (layer == 1 && !mpeg1) ? 72 : 144;
    return (factor * bitrate / rate) + padding;
}

/// The ID3v2 tags in a row at the start: how many, and where they end.
struct StartTags {
    int count = 0;
    std::uint64_t end = 0;
};

StartTags start_tags(decode::Source& file, std::uint64_t size) {
    StartTags tags;
    while (tags.count < kMaxStartTags) {
        const std::optional<Bytes> header = read_bytes(file, size, tags.end, kId3v2HeaderSize);
        if (!header) {
            break;
        }
        const std::optional<Id3v2Header> tag = id3v2_header(*header, "ID3");
        if (!tag || tag->whole() > size - tags.end) {
            break;
        }
        ++tags.count;
        tags.end += tag->whole();
    }
    return tags;
}

/// True if the bytes from `from` to `to` are anything but nothing, or one
/// Xing, Info, or VBRI frame.
bool junk_between(decode::Source& file, std::uint64_t size, std::uint64_t from, std::uint64_t to) {
    if (to <= from) {
        return false;
    }
    const std::uint64_t gap = to - from;
    const std::optional<Bytes> start =
        read_bytes(file, size, from, std::min<std::uint64_t>(gap, kVbrHeaderSearch));
    if (!start) {
        return false;
    }
    const std::optional<std::uint64_t> length = frame_length(*start);
    const bool vbr_frame =
        length && *length == gap &&
        (contains(*start, "Xing") || contains(*start, "Info") || contains(*start, "VBRI"));
    return !vbr_frame;
}

/// True if an APEv2 tag's items, `items` bytes before its footer, which ends
/// at `end`, hold an MP3GAIN_UNDO item.
bool has_mp3gain(decode::Source& file, std::uint64_t size, std::uint64_t end, std::uint64_t items,
                 std::uint32_t count) {
    if (items > kMaxApeItems) {
        return false;
    }
    const std::optional<Bytes> bytes = read_bytes(file, size, end - kApeFooterSize - items, items);
    if (!bytes) {
        return false;
    }
    std::span<const std::byte> rest{*bytes};
    for (std::uint32_t i = 0; i < count && rest.size() >= 8; ++i) {
        const std::uint64_t value_size = le32(rest, 0);
        rest = rest.subspan(8);
        const auto nul = std::ranges::find(rest, std::byte{0});
        if (nul == rest.end()) {
            return false;
        }
        const auto key_size = static_cast<std::size_t>(nul - rest.begin());
        // APEv2 keys compare without regard to case.
        constexpr std::string_view kKey = "MP3GAIN_UNDO";
        const bool same =
            key_size == kKey.size() &&
            std::ranges::equal(rest.first(key_size), kKey, {}, [](std::byte b) {
                return static_cast<char>(std::toupper(std::to_integer<unsigned char>(b)));
            });
        if (same) {
            return true;
        }
        rest = rest.subspan(key_size + 1);
        if (value_size > rest.size()) {
            return false;
        }
        rest = rest.subspan(static_cast<std::size_t>(value_size));
    }
    return false;
}

/// The shapes found at the end of the file.
struct EndShapes {
    bool id3v1 = false;
    bool ape = false;
    bool mp3gain = false;
    bool lyrics3 = false;
    bool id3v2 = false;
};

/// True if an ID3v2 tag with a footer ends at `end`.
bool id3v2_ends_at(decode::Source& file, std::uint64_t size, std::uint64_t end) {
    if (end < 2 * kId3v2HeaderSize) {
        return false;
    }
    const std::optional<Bytes> footer =
        read_bytes(file, size, end - kId3v2HeaderSize, kId3v2HeaderSize);
    if (!footer) {
        return false;
    }
    const std::optional<Id3v2Header> tag = id3v2_header(*footer, "3DI");
    if (!tag || !tag->footer || tag->whole() > end) {
        return false;
    }
    const std::optional<Bytes> header =
        read_bytes(file, size, end - tag->whole(), kId3v2HeaderSize);
    return header && id3v2_header(*header, "ID3").has_value();
}

/// True if a Lyrics3v2 tag ends at `end`.
bool lyrics3_ends_at(decode::Source& file, std::uint64_t size, std::uint64_t end) {
    if (end < kLyrics3End) {
        return false;
    }
    const std::optional<Bytes> tail = read_bytes(file, size, end - kLyrics3End, kLyrics3End);
    if (!tail || !begins_with(std::span{*tail}.subspan(6), "LYRICS200")) {
        return false;
    }
    std::uint64_t length = 0;
    for (const std::byte b : std::span{*tail}.first(6)) {
        const auto digit = std::to_integer<int>(b);
        if (digit < '0' || digit > '9') {
            return false;
        }
        length = (length * 10) + static_cast<std::uint64_t>(digit - '0');
    }
    if (length < kLyrics3Begin.size() || length > end - kLyrics3End) {
        return false;
    }
    const std::optional<Bytes> begin =
        read_bytes(file, size, end - kLyrics3End - length, kLyrics3Begin.size());
    return begin && begins_with(*begin, kLyrics3Begin);
}

EndShapes end_shapes(decode::Source& file, std::uint64_t size) {
    EndShapes shapes;
    std::uint64_t end = size;
    if (size >= kId3v1Size) {
        const std::optional<Bytes> tag = read_bytes(file, size, size - kId3v1Size, 3);
        if (tag && begins_with(*tag, "TAG")) {
            shapes.id3v1 = true;
            end -= kId3v1Size;
            shapes.lyrics3 = lyrics3_ends_at(file, size, end);
        }
    }
    std::uint64_t ape_start = end;
    if (end >= kApeFooterSize) {
        const std::optional<Bytes> footer =
            read_bytes(file, size, end - kApeFooterSize, kApeFooterSize);
        if (footer && begins_with(*footer, "APETAGEX")) {
            const std::uint64_t tag = le32(*footer, 12);
            const std::uint32_t count = le32(*footer, 16);
            const std::uint32_t flags = le32(*footer, 20);
            const std::uint64_t whole = tag + ((flags & kApeHasHeader) != 0 ? kApeFooterSize : 0);
            if ((flags & kApeIsHeader) == 0 && tag >= kApeFooterSize && whole <= end) {
                shapes.ape = true;
                shapes.mp3gain = has_mp3gain(file, size, end, tag - kApeFooterSize, count);
                ape_start = end - whole;
            }
        }
    }
    shapes.id3v2 =
        id3v2_ends_at(file, size, end) || (shapes.ape && id3v2_ends_at(file, size, ape_start));
    return shapes;
}

} // namespace

std::string_view shape_name(Shape shape) {
    switch (shape) {
    case Shape::Id3v2:
        return "id3v2";
    case Shape::Id3v2Twice:
        return "id3v2-twice";
    case Shape::JunkBeforeAudio:
        return "junk-before-audio";
    case Shape::Id3v1:
        return "id3v1";
    case Shape::Apev2End:
        return "apev2-end";
    case Shape::Lyrics3:
        return "lyrics3";
    case Shape::Id3v2End:
        return "id3v2-end";
    case Shape::CutLastFrame:
        return "cut-last-frame";
    case Shape::BytesAfterLastFrame:
        return "bytes-after-last-frame";
    case Shape::Mp3gain:
        return "mp3gain";
    }
    return "unknown";
}

std::vector<Shape> find_shapes(decode::Source& file, std::uint64_t size,
                               const PacketFacts& packets) {
    std::vector<Shape> shapes;
    const StartTags start = start_tags(file, size);
    if (start.count >= 1) {
        shapes.push_back(Shape::Id3v2);
    }
    if (start.count >= 2) {
        shapes.push_back(Shape::Id3v2Twice);
    }
    if (packets.mp3 && packets.first_offset && *packets.first_offset <= size &&
        junk_between(file, size, start.end, *packets.first_offset)) {
        shapes.push_back(Shape::JunkBeforeAudio);
    }

    const EndShapes end = end_shapes(file, size);
    for (const auto& [found, shape] :
         {std::pair{end.id3v1, Shape::Id3v1}, std::pair{end.ape, Shape::Apev2End},
          std::pair{end.lyrics3, Shape::Lyrics3}, std::pair{end.id3v2, Shape::Id3v2End}}) {
        if (found) {
            shapes.push_back(shape);
        }
    }

    if (packets.mp3 && !packets.last_packet.empty()) {
        const std::optional<std::uint64_t> length = frame_length(packets.last_packet);
        if (!length || packets.last_packet.size() > *length) {
            shapes.push_back(Shape::BytesAfterLastFrame);
        } else if (packets.last_packet.size() < *length) {
            shapes.push_back(Shape::CutLastFrame);
        }
    }
    if (end.mp3gain) {
        shapes.push_back(Shape::Mp3gain);
    }
    std::ranges::sort(shapes);
    return shapes;
}

} // namespace ks::hash_check_app
