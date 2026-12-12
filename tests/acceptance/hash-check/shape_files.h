// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Shared by the hash-check tests (specs/hash-check/spec.md): building the
// tags and bytes of requirement 13's shapes, so that the tests write their
// own files from the read-job fixtures and commit none.

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ks::hash_check::test {

using Bytes = std::vector<std::byte>;

/// `text`'s bytes.
inline Bytes bytes(std::string_view text) {
    Bytes out;
    out.reserve(text.size());
    for (const char c : text) {
        out.push_back(static_cast<std::byte>(c));
    }
    return out;
}

/// `count` copies of `c`.
inline Bytes repeated(char c, std::size_t count) {
    Bytes out(count, static_cast<std::byte>(c));
    return out;
}

/// The bytes of `parts`, one after another.
inline Bytes joined(std::initializer_list<std::span<const std::byte>> parts) {
    Bytes out;
    for (const std::span<const std::byte> part : parts) {
        out.insert(out.end(), part.begin(), part.end());
    }
    return out;
}

/// Appends `value` as `size` little-endian bytes.
inline void put_le(Bytes& out, std::uint64_t value, std::size_t size) {
    for (std::size_t i = 0; i < size; ++i) {
        out.push_back(static_cast<std::byte>((value >> (8U * i)) & 0xFFU));
    }
}

/// Appends `value` as a 4-byte ID3v2 synchsafe number: 7 bits a byte, most
/// significant first.
inline void put_synchsafe(Bytes& out, std::uint32_t value) {
    for (const unsigned shift : {21U, 14U, 7U, 0U}) {
        out.push_back(static_cast<std::byte>((value >> shift) & 0x7FU));
    }
}

/// An ID3v2.4 tag holding one title frame (TIT2, UTF-8). With `footer`, its
/// header says it has a footer ("3DI"), which follows it, as a tag at the
/// end of a file has.
inline Bytes id3v2_tag(std::string_view title, bool footer = false) {
    Bytes frame = bytes("TIT2");
    put_synchsafe(frame, static_cast<std::uint32_t>(title.size() + 1));
    frame.push_back(std::byte{0});
    frame.push_back(std::byte{0});
    frame.push_back(std::byte{3}); // UTF-8
    const Bytes text = bytes(title);
    frame.insert(frame.end(), text.begin(), text.end());

    const auto header = [&frame, footer](std::string_view magic) {
        Bytes out = bytes(magic);
        out.push_back(std::byte{4});
        out.push_back(std::byte{0});
        out.push_back(footer ? std::byte{0x10} : std::byte{0});
        put_synchsafe(out, static_cast<std::uint32_t>(frame.size()));
        return out;
    };
    Bytes tag = joined({header("ID3"), frame});
    if (footer) {
        const Bytes end = header("3DI");
        tag.insert(tag.end(), end.begin(), end.end());
    }
    return tag;
}

/// A 128-byte ID3v1 tag with `title`.
inline Bytes id3v1_tag(std::string_view title) {
    Bytes tag = bytes("TAG");
    const Bytes text = bytes(title.substr(0, 30));
    tag.insert(tag.end(), text.begin(), text.end());
    tag.resize(128, std::byte{0});
    tag.back() = std::byte{0xFF}; // no genre
    return tag;
}

/// An APEv2 tag holding `items` (key and value), with a footer, and a header
/// too if `header`.
inline Bytes ape_tag(const std::vector<std::pair<std::string, std::string>>& items,
                     bool header = true) {
    constexpr std::uint32_t kHasHeader = 1U << 31U;
    constexpr std::uint32_t kIsHeader = 1U << 29U;
    Bytes body;
    for (const auto& [key, value] : items) {
        put_le(body, value.size(), 4);
        put_le(body, 0, 4);
        const Bytes k = bytes(key);
        body.insert(body.end(), k.begin(), k.end());
        body.push_back(std::byte{0});
        const Bytes v = bytes(value);
        body.insert(body.end(), v.begin(), v.end());
    }
    const auto block = [&body, &items, header](bool is_header) {
        Bytes out = bytes("APETAGEX");
        put_le(out, 2000, 4);
        put_le(out, body.size() + 32, 4); // items and footer, never the header
        put_le(out, items.size(), 4);
        put_le(out, (header ? kHasHeader : 0U) | (is_header ? kIsHeader : 0U), 4);
        put_le(out, 0, 8);
        return out;
    };
    Bytes tag;
    if (header) {
        tag = block(true);
    }
    tag.insert(tag.end(), body.begin(), body.end());
    const Bytes footer = block(false);
    tag.insert(tag.end(), footer.begin(), footer.end());
    return tag;
}

/// A Lyrics3v2 tag with one lyrics field: "LYRICSBEGIN", the fields, the
/// 6-digit size of those two, and "LYRICS200". It goes before an ID3v1 tag.
inline Bytes lyrics3_tag(std::string_view lyrics) {
    std::string text = "LYRICSBEGIN";
    const std::string size = std::to_string(lyrics.size());
    text += "LYR" + std::string(5 - size.size(), '0') + size + std::string{lyrics};
    const std::string total = std::to_string(text.size());
    text += std::string(6 - total.size(), '0') + total + "LYRICS200";
    return bytes(text);
}

/// An MPEG-1 Layer III frame header: 128 kbit/s, 44.1 kHz, stereo, no CRC,
/// no padding, so the frame is 417 bytes.
inline constexpr std::array<std::byte, 4> kFrameHeader{std::byte{0xFF}, std::byte{0xFB},
                                                       std::byte{0x90}, std::byte{0x04}};
inline constexpr std::size_t kFrameSize = 417;

/// A frame of kFrameSize bytes, with kFrameHeader and `fill` after it.
inline Bytes mp3_frame(char fill = 'U') {
    Bytes frame{kFrameHeader.begin(), kFrameHeader.end()};
    frame.resize(kFrameSize, static_cast<std::byte>(fill));
    return frame;
}

/// A LAME "Info" frame, as an encoder writes before the audio: a frame whose
/// side information (32 bytes, for MPEG-1 stereo) is followed by "Info".
inline Bytes info_frame() {
    Bytes frame{kFrameHeader.begin(), kFrameHeader.end()};
    frame.resize(4 + 32, std::byte{0});
    const Bytes magic = bytes("Info");
    frame.insert(frame.end(), magic.begin(), magic.end());
    frame.resize(kFrameSize, std::byte{0});
    return frame;
}

/// A file's bytes.
inline Bytes read_all(const std::filesystem::path& path) {
    std::ifstream in{path, std::ios::binary};
    const std::string text{std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{}};
    return bytes(text);
}

/// Writes `data` to `path`, replacing it. True if it was written.
inline bool write_all(const std::filesystem::path& path, std::span<const std::byte> data) {
    std::ofstream out{path, std::ios::binary | std::ios::trunc};
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): bytes as chars
    out.write(reinterpret_cast<const char*>(data.data()),
              static_cast<std::streamsize>(data.size()));
    return out.good();
}

} // namespace ks::hash_check::test
