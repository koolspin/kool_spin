// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Shared by the read-job acceptance tests (specs/read-job/spec.md): the
// fixtures, sources that read memory or misbehave on purpose, reading
// identities, and tagging copies of the fixtures with TagLib.

#include <ks/decode/decoder.h>
#include <ks/decode/identity.h>
#include <ks/ipc/messages.h>
#include <ks/tags/tags.h>

#include "decode_support.h"
#include "tag_reader_checks.h"
#include <catch2/catch_test_macros.hpp>
#include <sys/stat.h>
#include <taglib/fileref.h>
#include <taglib/tbytevector.h>
#include <taglib/tpropertymap.h>
#include <taglib/tstring.h>
#include <taglib/tstringlist.h>
#include <taglib/tvariant.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <expected>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace ks::read_job::test {

/// The fixtures made by data/make.sh.
inline std::filesystem::path fixture(std::string_view name) {
    return std::filesystem::path{KS_READ_TEST_DATA} / name;
}

/// One of data/make.sh's tones.
struct Fixture {
    std::string_view name;
    Row row;
    std::string_view container;
    std::string_view codec;
    std::uint32_t sample_rate;
    /// True if its length is exact: 44,100 frames.
    bool lossless;
};

/// Every tone, one for each row of requirement 8's table, and ALAC and AAC
/// in MP4.
inline constexpr std::array<Fixture, 9> kFixtures{{
    {.name = "tone.mp3",
     .row = Row::Mp3,
     .container = "mp3",
     .codec = "mp3",
     .sample_rate = 44'100,
     .lossless = false},
    {.name = "tone.flac",
     .row = Row::Flac,
     .container = "flac",
     .codec = "flac",
     .sample_rate = 44'100,
     .lossless = true},
    {.name = "tone.ogg",
     .row = Row::OggVorbis,
     .container = "ogg",
     .codec = "vorbis",
     .sample_rate = 44'100,
     .lossless = false},
    {.name = "tone.opus",
     .row = Row::OggOpus,
     .container = "ogg",
     .codec = "opus",
     .sample_rate = 48'000,
     .lossless = false},
    {.name = "tone_flac.oga",
     .row = Row::OggFlac,
     .container = "ogg",
     .codec = "flac",
     .sample_rate = 44'100,
     .lossless = true},
    {.name = "tone_aac.m4a",
     .row = Row::Mp4,
     .container = kMp4Container,
     .codec = "aac",
     .sample_rate = 44'100,
     .lossless = false},
    {.name = "tone_alac.m4a",
     .row = Row::Mp4,
     .container = kMp4Container,
     .codec = "alac",
     .sample_rate = 44'100,
     .lossless = true},
    {.name = "tone.wav",
     .row = Row::Wav,
     .container = "wav",
     .codec = "pcm_s16le",
     .sample_rate = 44'100,
     .lossless = true},
    {.name = "tone.aiff",
     .row = Row::Aiff,
     .container = "aiff",
     .codec = "pcm_s16be",
     .sample_rate = 44'100,
     .lossless = true},
}};

/// One fixture of each row of requirement 8's table: every fixture but the
/// ALAC.
inline std::vector<Fixture> one_per_row() {
    std::vector<Fixture> fixtures;
    for (const Fixture& fixture : kFixtures) {
        if (fixture.codec != "alac") {
            fixtures.push_back(fixture);
        }
    }
    return fixtures;
}

/// The bytes of the file at `path`.
inline std::vector<std::byte> bytes_of(const std::filesystem::path& path) {
    std::ifstream file{path, std::ios::binary};
    const std::vector<char> chars{std::istreambuf_iterator<char>{file},
                                  std::istreambuf_iterator<char>{}};
    std::vector<std::byte> bytes(chars.size());
    std::ranges::transform(chars, bytes.begin(),
                           [](char c) { return static_cast<std::byte>(c); });
    return bytes;
}

/// Writes `bytes` to `path`.
inline void write_bytes(const std::filesystem::path& path, std::span<const std::byte> bytes) {
    std::ofstream file{path, std::ios::binary | std::ios::trunc};
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): ostream writes chars
    file.write(reinterpret_cast<const char*>(bytes.data()),
               static_cast<std::streamsize>(bytes.size()));
    REQUIRE(file.good());
}

/// A copy of the fixture `name` in `dir`, named `as` (or `name`).
inline std::filesystem::path copy_fixture(const std::filesystem::path& dir, std::string_view name,
                                          std::string_view as = {}) {
    const std::filesystem::path to = dir / (as.empty() ? name : as);
    std::filesystem::copy_file(fixture(name), to,
                               std::filesystem::copy_options::overwrite_existing);
    return to;
}

/// A source that returns at most `most` bytes from each read: fewer than
/// asked, but never 0 before the end.
class ChunkedSource final : public decode::Source {
public:
    ChunkedSource(std::unique_ptr<decode::Source> inner, std::size_t most) noexcept
        : inner_{std::move(inner)}, most_{most} {}

    std::expected<std::size_t, int> read_at(std::uint64_t offset,
                                            std::span<std::byte> buffer) override {
        return inner_->read_at(offset, buffer.first(std::min(buffer.size(), most_)));
    }

    std::expected<std::uint64_t, int> size() override { return inner_->size(); }

private:
    std::unique_ptr<decode::Source> inner_;
    std::size_t most_;
};

/// A source that records the furthest byte it has been asked for.
class CountingSource final : public decode::Source {
public:
    CountingSource(std::unique_ptr<decode::Source> inner,
                   std::shared_ptr<std::atomic<std::uint64_t>> furthest) noexcept
        : inner_{std::move(inner)}, furthest_{std::move(furthest)} {}

    std::expected<std::size_t, int> read_at(std::uint64_t offset,
                                            std::span<std::byte> buffer) override {
        const std::uint64_t end = offset + buffer.size();
        std::uint64_t seen = furthest_->load();
        while (end > seen && !furthest_->compare_exchange_weak(seen, end)) {
        }
        return inner_->read_at(offset, buffer);
    }

    std::expected<std::uint64_t, int> size() override { return inner_->size(); }

private:
    std::unique_ptr<decode::Source> inner_;
    std::shared_ptr<std::atomic<std::uint64_t>> furthest_;
};

/// stopping() for a read that is never stopped.
inline bool never() {
    return false;
}

/// The failure's text, for CAPTURE.
inline std::string text_of(const decode::IdentityFailure& failure) {
    if (const auto* const refusal = std::get_if<decode::Refusal>(&failure)) {
        return refusal->text;
    }
    return std::get<decode::ReadError>(failure).text;
}

/// The identity read through `source`, which must succeed.
inline decode::AudioIdentity identity_of(std::unique_ptr<decode::Source> source) {
    std::expected<decode::AudioIdentity, decode::IdentityFailure> identity =
        decode::read_identity(std::move(source), never);
    CAPTURE(identity ? std::string{} : text_of(identity.error()));
    REQUIRE(identity.has_value());
    return std::move(*identity);
}

/// The identity of the file at `path`, which must succeed.
inline decode::AudioIdentity identity_of(const std::filesystem::path& path) {
    return identity_of(decode::test::source_for(path));
}

/// The tags of the file at `path`, read as `container` and `codec`.
inline tags::Tags tags_of(const std::filesystem::path& path, std::string_view container,
                          std::string_view codec) {
    decode::FdSource source{decode::test::open_file(path)};
    return tags::read_tags(source, container, codec);
}

/// The tags of the file at `path`, read as `row`.
inline tags::Tags tags_of(const std::filesystem::path& path, Row row) {
    const RowNames names = names_of(row);
    return tags_of(path, names.container, names.codec);
}

/// The TagLib property each field reads (requirement 9).
inline constexpr std::array<std::string_view, ipc::kTagFieldCount> kProperties{
    "TITLE",    "ARTIST",  "ALBUM", "ALBUMARTIST", "GENRE",       "COMMENT", "COMPOSER",
    "REMIXER",  "LABEL",   "GROUPING", "DATE",     "TRACKNUMBER", "BPM",     "INITIALKEY",
};

/// The property `field` reads.
inline std::string_view property_of(ipc::TagField field) {
    return std::span{kProperties}[static_cast<std::size_t>(field)];
}

/// Distinct values for every field, with non-ASCII text in the text fields.
/// `round` makes another set, every value different.
inline tags::Tags distinct_tags(int round = 0) {
    const std::string n = std::to_string(round);
    tags::Tags tags;
    tags.title = "Tïtle " + n;
    tags.artist = "Ärtist " + n;
    tags.album = "Albüm " + n;
    tags.album_artist = "Album Ärtist " + n;
    tags.genre = "Tëchno " + n;
    tags.comment = "Cömment " + n + ": 日本語";
    tags.composer = "Cömposer " + n;
    tags.remixer = "Rëmixer " + n;
    tags.label = "Läbel " + n;
    tags.grouping = "Gröuping " + n;
    tags.year = std::to_string(2000 + round);
    tags.track_number = std::to_string(3 + round) + "/12";
    tags.bpm = std::to_string(120 + round);
    tags.key = round % 2 == 0 ? "8A" : "11B";
    return tags;
}

/// `tags` as TagLib properties, one value each, empty fields left out.
inline TagLib::PropertyMap properties_of(const tags::Tags& tags) {
    TagLib::PropertyMap map;
    for (const ipc::TagField field : kTagFields) {
        const std::string& value = tags::field(tags, field);
        if (!value.empty()) {
            map.insert(TagLib::String{std::string{property_of(field)}, TagLib::String::UTF8},
                       TagLib::StringList{TagLib::String{value, TagLib::String::UTF8}});
        }
    }
    return map;
}

/// Sets the properties of the file at `path` to `map`, replacing every
/// other property, and saves it.
inline void set_properties(const std::filesystem::path& path, const TagLib::PropertyMap& map) {
    TagLib::FileRef file{path.c_str()};
    REQUIRE(!file.isNull());
    const TagLib::PropertyMap refused = file.setProperties(map);
    CAPTURE(refused.toString().to8Bit(true));
    REQUIRE(refused.isEmpty());
    REQUIRE(file.save());
}

/// Tags the file at `path` with `tags`, through TagLib's properties.
inline void tag_file(const std::filesystem::path& path, const tags::Tags& tags) {
    set_properties(path, properties_of(tags));
}

/// A picture of `size` bytes, as a file's cover.
inline void add_picture(const std::filesystem::path& path, std::size_t size) {
    TagLib::FileRef file{path.c_str()};
    REQUIRE(!file.isNull());
    TagLib::ByteVector data(static_cast<unsigned int>(size), '\0');
    // A PNG signature, then a pattern, so it isn't all zeros.
    const std::string_view signature{"\x89PNG\r\n\x1a\n"};
    for (std::size_t i = 0; i < size; ++i) {
        data[static_cast<int>(i)] =
            i < signature.size() ? signature[i] : static_cast<char>((i * 31U) & 0xFFU);
    }
    const TagLib::VariantMap picture{
        {"data", data},
        {"mimeType", TagLib::String{"image/png"}},
        {"description", TagLib::String{"Cover"}},
        {"pictureType", TagLib::String{"Front Cover"}},
    };
    REQUIRE(file.setComplexProperties("PICTURE", {picture}));
    REQUIRE(file.save());
}

/// The file's modification time, in nanoseconds.
inline std::int64_t modified_ns(const std::filesystem::path& path) {
    struct stat status{};
    REQUIRE(::stat(path.c_str(), &status) == 0);
#ifdef __APPLE__
    return (std::int64_t{status.st_mtimespec.tv_sec} * 1'000'000'000) +
           status.st_mtimespec.tv_nsec;
#else
    return (std::int64_t{status.st_mtim.tv_sec} * 1'000'000'000) + status.st_mtim.tv_nsec;
#endif
}

} // namespace ks::read_job::test
