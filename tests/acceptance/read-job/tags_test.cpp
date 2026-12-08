// SPDX-License-Identifier: GPL-3.0-or-later
// Acceptance tests for specs/read-job/spec.md: reading tags with TagLib
// (requirements 6 to 12, and 20).

#include <ks/tags/tags.h>

#include <ks/ipc/messages.h>

#include "read_support.h"
#include "segments_support.h"
#include "tag_reader_checks.h"
#include <catch2/catch_test_macros.hpp>
#include <taglib/id3v2tag.h>
#include <taglib/mp4file.h>
#include <taglib/mp4item.h>
#include <taglib/mp4tag.h>
#include <taglib/mpegfile.h>
#include <taglib/textidentificationframe.h>
#include <taglib/tpropertymap.h>
#include <taglib/tstring.h>
#include <taglib/tstringlist.h>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using ks::ipc::test::TempDir;
using ks::read_job::test::bytes_of;
using ks::read_job::test::copy_fixture;
using ks::read_job::test::distinct_tags;
using ks::read_job::test::Fixture;
using ks::read_job::test::fixture;
using ks::read_job::test::kTagFields;
using ks::read_job::test::modified_ns;
using ks::read_job::test::one_per_row;
using ks::read_job::test::Row;
using ks::read_job::test::set_properties;
using ks::read_job::test::tag_file;
using ks::read_job::test::tags_of;
using ks::tags::Tags;

/// The fields of `tags`, for CAPTURE.
std::vector<std::string> fields_of(const Tags& tags) {
    std::vector<std::string> fields;
    fields.reserve(kTagFields.size());
    for (const ks::ipc::TagField field : kTagFields) {
        fields.push_back(ks::tags::field(tags, field));
    }
    return fields;
}

/// A TagLib string from UTF-8 bytes, which may hold a NUL.
TagLib::String utf8(std::string_view text) {
    return TagLib::String{std::string{text}, TagLib::String::UTF8};
}

/// `count` copies of `text`.
std::string repeated(std::string_view text, std::size_t count) {
    std::string out;
    out.reserve(text.size() * count);
    for (std::size_t i = 0; i < count; ++i) {
        out += text;
    }
    return out;
}

/// Replaces the MP3's ID3v2 text frames `ids` with `values`, one each.
void set_id3v2_frames(const std::filesystem::path& path,
                      const std::vector<std::pair<std::string, TagLib::String>>& frames,
                      TagLib::String::Type encoding = TagLib::String::UTF8) {
    TagLib::MPEG::File file{path.c_str()};
    REQUIRE(file.isValid());
    TagLib::ID3v2::Tag* const tag = file.ID3v2Tag(true);
    for (const auto& [id, value] : frames) {
        const TagLib::ByteVector frame_id{id.c_str()};
        tag->removeFrames(frame_id);
        auto frame = std::make_unique<TagLib::ID3v2::TextIdentificationFrame>(frame_id, encoding);
        frame->setText(value);
        tag->addFrame(frame.release());
    }
    REQUIRE(file.save(TagLib::MPEG::File::ID3v2, TagLib::File::StripOthers));
}

} // namespace

TEST_CASE("Tags: every field in every format", "[read-job][tags]") {
    const TempDir dir;
    const Tags expected = distinct_tags(0);
    for (const Fixture& tone_fixture : one_per_row()) {
        CAPTURE(tone_fixture.name);
        // The fixtures have no tags.
        CHECK(tags_of(fixture(tone_fixture.name), tone_fixture.row) == Tags{});

        const std::filesystem::path copy = copy_fixture(dir.path(), tone_fixture.name);
        tag_file(copy, expected);
        const Tags tags = tags_of(copy, tone_fixture.row);
        CAPTURE(fields_of(tags));
        for (const ks::ipc::TagField field : kTagFields) {
            CAPTURE(ks::read_job::test::property_of(field));
            CHECK(ks::tags::field(tags, field) == ks::tags::field(expected, field));
        }
    }
}

TEST_CASE("Tags: text is made safe", "[read-job][tags]") {
    const TempDir dir;

    SECTION("Several values, a NUL, and spaces") {
        const std::filesystem::path copy = copy_fixture(dir.path(), "tone.flac");
        TagLib::PropertyMap map;
        map.insert("ARTIST", TagLib::StringList{utf8("One"), utf8("Two"), utf8("Three")});
        map.insert("TITLE", TagLib::StringList{utf8(std::string_view{"Bad\0Value", 9})});
        map.insert("ALBUM", TagLib::StringList{utf8("  padded  ")});
        set_properties(copy, map);
        const Tags tags = tags_of(copy, Row::Flac);
        CHECK(tags.artist == "One; Two; Three");
        // TagLib ends a Vorbis comment's value at a NUL.
        CHECK(tags.title.find('\0') == std::string::npos);
        CHECK(tags.title.starts_with("Bad"));
        CHECK(tags.album == "  padded  ");

        // In ID3v2.4, a NUL separates values.
        const std::filesystem::path mp3 = copy_fixture(dir.path(), "tone.mp3");
        set_id3v2_frames(mp3, {{"TIT2", utf8(std::string_view{"Bad\0Value", 9})}});
        const Tags id3 = tags_of(mp3, Row::Mp3);
        CHECK(id3.title.find('\0') == std::string::npos);
        CHECK(id3.title == "Bad; Value");
    }

    SECTION("Long values are cut at a code point") {
        // 3-byte characters: 2,048 bytes hold 682 of them, and 4,096 bytes
        // 1,365.
        const std::filesystem::path copy = copy_fixture(dir.path(), "tone.flac");
        TagLib::PropertyMap map;
        map.insert("TITLE", TagLib::StringList{utf8(repeated("日", 3'334))});
        map.insert("COMMENT", TagLib::StringList{utf8(repeated("本", 3'334))});
        set_properties(copy, map);
        const Tags tags = tags_of(copy, Row::Flac);
        CHECK(tags.title == repeated("日", 682));
        CHECK(tags.comment == repeated("本", 1'365));
    }

    SECTION("A lone surrogate in UTF-16") {
        const std::filesystem::path copy = copy_fixture(dir.path(), "tone.mp3");
        std::wstring title{L"Lone "};
        title.push_back(static_cast<wchar_t>(0xD800));
        set_id3v2_frames(copy, {{"TIT2", TagLib::String{title}}, {"TPE1", utf8("Fine")}},
                         TagLib::String::UTF16);
        const Tags tags = tags_of(copy, Row::Mp3);
        CHECK(tags.title == "Lone \xEF\xBF\xBD");
        CHECK(tags.artist == "Fine");
    }

    SECTION("The fuzz target's checks hold for its seed corpus") {
        const std::filesystem::path corpus = fixture("corpus");
        std::size_t seeds = 0;
        for (const std::filesystem::directory_entry& entry :
             std::filesystem::directory_iterator{corpus}) {
            CAPTURE(entry.path());
            CHECK(ks::read_job::test::tag_reader_checks_hold(bytes_of(entry.path())));
            ++seeds;
        }
        CHECK(seeds == ks::read_job::test::kRowCount);
    }
}

TEST_CASE("Tags: grouping", "[read-job][tags]") {
    const TempDir dir;

    const std::filesystem::path tit1 = copy_fixture(dir.path(), "tone.mp3", "tit1.mp3");
    set_id3v2_frames(tit1, {{"TIT1", utf8("Content group")}});
    CHECK(tags_of(tit1, Row::Mp3).grouping == "Content group");

    const std::filesystem::path both = copy_fixture(dir.path(), "tone.mp3", "both.mp3");
    set_id3v2_frames(both, {{"TIT1", utf8("Content group")}, {"GRP1", utf8("iTunes grouping")}});
    CHECK(tags_of(both, Row::Mp3).grouping == "iTunes grouping");

    const std::filesystem::path work = copy_fixture(dir.path(), "tone_aac.m4a", "work.m4a");
    {
        TagLib::MP4::File file{work.c_str()};
        REQUIRE(file.isValid());
        file.tag()->setItem("\251wrk", TagLib::MP4::Item{TagLib::StringList{utf8("A work")}});
        REQUIRE(file.save());
    }
    const Tags tags = tags_of(work, Row::Mp4);
    CHECK(tags.grouping.empty());
}

TEST_CASE("Tags: what the file is, not its name", "[read-job][tags]") {
    const TempDir dir;
    const Tags expected = distinct_tags(2);

    const std::filesystem::path song = copy_fixture(dir.path(), "tone.flac", "song.txt");
    tag_file(song, expected);
    std::vector<std::pair<std::filesystem::path, Row>> tagged{{song, Row::Flac}};
    CHECK(tags_of(song, Row::Flac) == expected);

    for (const Fixture& tone_fixture : one_per_row()) {
        const std::filesystem::path copy = copy_fixture(dir.path(), tone_fixture.name);
        tag_file(copy, expected);
        tagged.emplace_back(copy, tone_fixture.row);
    }

    // Reading changes nothing.
    std::vector<std::pair<std::vector<std::byte>, std::int64_t>> before;
    before.reserve(tagged.size());
    for (const auto& [path, row] : tagged) {
        before.emplace_back(bytes_of(path), modified_ns(path));
    }
    for (std::size_t i = 0; i < tagged.size(); ++i) {
        const auto& [path, row] = tagged.at(i);
        CAPTURE(path);
        CHECK(tags_of(path, row) == expected);
        CHECK(bytes_of(path) == before.at(i).first);
        CHECK(modified_ns(path) == before.at(i).second);
    }

    // A container the table has no file type for.
    const std::filesystem::path wav = copy_fixture(dir.path(), "tone.wav", "wav.mp3");
    tag_file(wav, expected);
    CHECK(tags_of(wav, "matroska", "pcm_s16le") == Tags{});
}
