// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// The tag reader fuzz target's checks (specs/read-job/spec.md requirement
// 20), and what they need: the rows of requirement 8's table, a source over
// bytes in memory, and the rules for safe text. They live in a header, with
// no test framework, so that the fuzz target can include it, and "Tags: text
// is made safe" compiles, lints, and runs the checks in every preset, on the
// seed corpus.

#include <ks/decode/decoder.h>
#include <ks/ipc/messages.h>
#include <ks/tags/tags.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ks::read_job::test {

/// The rows of requirement 8's table, in the order ks_tag_reader_fuzz
/// numbers them.
enum class Row : std::uint8_t {
    Mp3,
    Flac,
    OggVorbis,
    OggOpus,
    OggFlac,
    Mp4,
    Wav,
    Aiff,
};

inline constexpr std::size_t kRowCount = 8;

/// The container and codec that choose each row's TagLib file type.
struct RowNames {
    std::string_view container;
    std::string_view codec;
};

inline constexpr std::string_view kMp4Container = "mov,mp4,m4a,3gp,3g2,mj2";

inline constexpr std::array<RowNames, kRowCount> kRowNames{{
    {.container = "mp3", .codec = "mp3"},
    {.container = "flac", .codec = "flac"},
    {.container = "ogg", .codec = "vorbis"},
    {.container = "ogg", .codec = "opus"},
    {.container = "ogg", .codec = "flac"},
    {.container = kMp4Container, .codec = "aac"},
    {.container = "wav", .codec = "pcm_s16le"},
    {.container = "aiff", .codec = "pcm_s16be"},
}};

/// The names that choose `row`'s file type.
inline RowNames names_of(Row row) {
    return std::span{kRowNames}[static_cast<std::size_t>(row)];
}

/// A source that reads bytes in memory.
class MemorySource final : public decode::Source {
public:
    explicit MemorySource(std::vector<std::byte> bytes) : bytes_{std::move(bytes)} {}

    std::expected<std::size_t, int> read_at(std::uint64_t offset,
                                            std::span<std::byte> buffer) override {
        if (offset >= bytes_.size()) {
            return 0;
        }
        const std::size_t count =
            std::min<std::size_t>(buffer.size(), bytes_.size() - static_cast<std::size_t>(offset));
        std::copy_n(bytes_.begin() + static_cast<std::ptrdiff_t>(offset), count, buffer.begin());
        return count;
    }

    std::expected<std::uint64_t, int> size() override { return bytes_.size(); }

private:
    std::vector<std::byte> bytes_;
};

/// Every TagField, in order.
inline constexpr std::array<ipc::TagField, ipc::kTagFieldCount> kTagFields{
    ipc::TagField::Title,       ipc::TagField::Artist,  ipc::TagField::Album,
    ipc::TagField::AlbumArtist, ipc::TagField::Genre,   ipc::TagField::Comment,
    ipc::TagField::Composer,    ipc::TagField::Remixer, ipc::TagField::Label,
    ipc::TagField::Grouping,    ipc::TagField::Year,    ipc::TagField::TrackNumber,
    ipc::TagField::Bpm,         ipc::TagField::Key,
};

/// True if `text` is UTF-8 with no NUL, and every code point whole and
/// valid: no overlong forms, surrogates, or values above U+10FFFF.
inline bool valid_utf8(std::string_view text) {
    std::size_t i = 0;
    while (i < text.size()) {
        const auto lead = static_cast<unsigned char>(text[i]);
        if (lead == 0) {
            return false;
        }
        std::size_t length = 0;
        std::uint32_t code = 0;
        if (lead < 0x80U) {
            ++i;
            continue;
        }
        if ((lead & 0xE0U) == 0xC0U) {
            length = 2;
            code = lead & 0x1FU;
        } else if ((lead & 0xF0U) == 0xE0U) {
            length = 3;
            code = lead & 0x0FU;
        } else if ((lead & 0xF8U) == 0xF0U) {
            length = 4;
            code = lead & 0x07U;
        } else {
            return false;
        }
        if (i + length > text.size()) {
            return false;
        }
        for (std::size_t k = 1; k < length; ++k) {
            const auto next = static_cast<unsigned char>(text[i + k]);
            if ((next & 0xC0U) != 0x80U) {
                return false;
            }
            code = (code << 6U) | (next & 0x3FU);
        }
        constexpr std::array<std::uint32_t, 5> kSmallest{0, 0, 0x80, 0x800, 0x1'0000};
        if (code < std::span{kSmallest}[length] || code > 0x10'FFFFU ||
            (code >= 0xD800U && code <= 0xDFFFU)) {
            return false;
        }
        i += length;
    }
    return true;
}

/// True if every field of `tags` is valid UTF-8 with no NUL, within its
/// limit (requirement 10).
inline bool tags_are_safe(const tags::Tags& tags) {
    return std::ranges::all_of(kTagFields, [&](ipc::TagField field) {
        const std::string& value = tags::field(tags, field);
        return value.size() <= ipc::max_tag_size(field) && valid_utf8(value);
    });
}

/// Takes `input`'s first byte to choose a row of requirement 8's table, and
/// the rest as the file. True if read_tags() returns, and every field it
/// returns is valid UTF-8 with no NUL, within its limit.
inline bool tag_reader_checks_hold(std::span<const std::byte> input) {
    if (input.empty()) {
        return true;
    }
    const auto row = static_cast<Row>(std::to_integer<std::size_t>(input.front()) % kRowCount);
    const std::span<const std::byte> file = input.subspan(1);
    MemorySource source{std::vector<std::byte>{file.begin(), file.end()}};
    const RowNames names = names_of(row);
    return tags_are_safe(tags::read_tags(source, names.container, names.codec));
}

} // namespace ks::read_job::test
