// SPDX-License-Identifier: GPL-3.0-or-later
// Acceptance tests for specs/read-job/spec.md: the audio hash (requirements 1
// to 5).

#include <ks/decode/identity.h>

#include <ks/decode/decoder.h>
#include <ks/ipc/messages.h>
#include <ks/ipc/track_segment.h>

#include "decode_support.h"
#include "read_support.h"
#include "segments_support.h"
#include <catch2/catch_test_macros.hpp>
#include <taglib/apetag.h>
#include <taglib/flacfile.h>
#include <taglib/id3v1tag.h>
#include <taglib/infotag.h>
#include <taglib/mpegfile.h>
#include <taglib/tstring.h>
#include <taglib/wavfile.h>
#include <unistd.h>

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <fstream>
#include <memory>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace {

using ks::decode::AudioHash;
using ks::decode::AudioIdentity;
using ks::decode::IdentityFailure;
using ks::decode::ReadError;
using ks::decode::Refusal;
using ks::decode::RefusalReason;
using ks::decode::test::append_le;
using ks::decode::test::kLongFrames;
using ks::decode::test::source_for;
using ks::decode::test::to_s16;
using ks::decode::test::tone;
using ks::decode::test::wav_header;
using ks::decode::test::write_long_wav;
using ks::decode::test::write_wav_s16;
using ks::ipc::test::TempDir;
using ks::read_job::test::ChunkedSource;
using ks::read_job::test::copy_fixture;
using ks::read_job::test::CountingSource;
using ks::read_job::test::distinct_tags;
using ks::read_job::test::Fixture;
using ks::read_job::test::fixture;
using ks::read_job::test::identity_of;
using ks::read_job::test::kFixtures;
using ks::read_job::test::never;
using ks::read_job::test::tag_file;
using ks::read_job::test::text_of;

/// What "Audio identity: golden hashes" expects of a fixture.
struct Golden {
    std::string_view name;
    std::string_view container;
    std::string_view codec;
    std::uint32_t sample_rate;
    std::uint32_t channels;
    std::uint64_t frames;
    AudioHash hash;
};

// Recorded from data/make.sh's fixtures. A new FFmpeg that changes any of
// these changes every track's identity: raise kAudioHashVersion
// (requirement 3) before changing them.
constexpr std::array<Golden, 12> kGolden{{
    {.name = "tone.mp3",
     .container = "mp3",
     .codec = "mp3",
     .sample_rate = 44'100,
     .channels = 2,
     .frames = 46'080,
     .hash = {.low = 0x1f7c'ed3b'abb4'e858ULL, .high = 0x1da9'6a4b'bda0'5e34ULL}},
    {.name = "tone.flac",
     .container = "flac",
     .codec = "flac",
     .sample_rate = 44'100,
     .channels = 2,
     .frames = 44'100,
     .hash = {.low = 0xba82'66c5'92ea'f8cfULL, .high = 0x5b8d'b8d4'eff8'a9e1ULL}},
    {.name = "tone.ogg",
     .container = "ogg",
     .codec = "vorbis",
     .sample_rate = 44'100,
     .channels = 2,
     .frames = 44'100,
     .hash = {.low = 0x83a6'cb1d'70ec'd83dULL, .high = 0x8c32'ff74'9708'3bfcULL}},
    {.name = "tone.opus",
     .container = "ogg",
     .codec = "opus",
     .sample_rate = 48'000,
     .channels = 2,
     .frames = 48'312,
     .hash = {.low = 0x1efd'9cc8'055a'63b2ULL, .high = 0x742e'f160'546e'97fdULL}},
    {.name = "tone_flac.oga",
     .container = "ogg",
     .codec = "flac",
     .sample_rate = 44'100,
     .channels = 2,
     .frames = 44'100,
     .hash = {.low = 0xba82'66c5'92ea'f8cfULL, .high = 0x5b8d'b8d4'eff8'a9e1ULL}},
    {.name = "tone_aac.m4a",
     .container = "mov,mp4,m4a,3gp,3g2,mj2",
     .codec = "aac",
     .sample_rate = 44'100,
     .channels = 2,
     .frames = 45'124,
     .hash = {.low = 0x7ba3'4262'9e50'4674ULL, .high = 0x0eda'5a60'f4c8'a95aULL}},
    {.name = "tone_alac.m4a",
     .container = "mov,mp4,m4a,3gp,3g2,mj2",
     .codec = "alac",
     .sample_rate = 44'100,
     .channels = 2,
     .frames = 44'100,
     .hash = {.low = 0xbaa9'aa22'cdf3'8705ULL, .high = 0x334a'57d3'818c'cefaULL}},
    {.name = "tone.wav",
     .container = "wav",
     .codec = "pcm_s16le",
     .sample_rate = 44'100,
     .channels = 2,
     .frames = 44'100,
     .hash = {.low = 0x3ebe'b7d7'7858'38b1ULL, .high = 0xdc2e'6159'269e'437aULL}},
    {.name = "tone.aiff",
     .container = "aiff",
     .codec = "pcm_s16be",
     .sample_rate = 44'100,
     .channels = 2,
     .frames = 44'100,
     .hash = {.low = 0x5697'efa5'28ca'e31dULL, .high = 0x3201'c556'3ab1'737dULL}},
    {.name = "tone_aac_faststart.m4a",
     .container = "mov,mp4,m4a,3gp,3g2,mj2",
     .codec = "aac",
     .sample_rate = 44'100,
     .channels = 2,
     .frames = 45'124,
     .hash = {.low = 0x7ba3'4262'9e50'4674ULL, .high = 0x0eda'5a60'f4c8'a95aULL}},
    {.name = "tone_copy.flac",
     .container = "flac",
     .codec = "flac",
     .sample_rate = 44'100,
     .channels = 2,
     .frames = 44'100,
     .hash = {.low = 0xba82'66c5'92ea'f8cfULL, .high = 0x5b8d'b8d4'eff8'a9e1ULL}},
    {.name = "tone_copy.ogg",
     .container = "ogg",
     .codec = "vorbis",
     .sample_rate = 44'100,
     .channels = 2,
     .frames = 44'100,
     .hash = {.low = 0x83a6'cb1d'70ec'd83dULL, .high = 0x8c32'ff74'9708'3bfcULL}},
}};

/// The hash as 32 hexadecimal digits, high half first, for CAPTURE.
std::string hex(const AudioHash& hash) {
    return std::format("{:016x}{:016x}", hash.high, hash.low);
}

/// True if `a` and `b` describe the same audio: hash, rate, channels, and
/// length.
bool same_audio(const AudioIdentity& a, const AudioIdentity& b) {
    return a.hash == b.hash && a.sample_rate == b.sample_rate && a.channels == b.channels &&
           a.frames == b.frames;
}

/// A 16-bit stereo WAV of the 1-second tone, with a LIST chunk holding
/// `info` after its data, and `change` applied to its samples.
void write_wav_with_list(const std::filesystem::path& path, std::string_view info,
                         const std::function<void(std::vector<std::int16_t>&)>& change = {}) {
    std::vector<std::int16_t> samples = to_s16(tone(44'100, 2, 44'100));
    if (change) {
        change(samples);
    }
    std::vector<char> bytes = wav_header(44'100, 2, 1, 16, samples.size() / 2);
    for (const std::int16_t sample : samples) {
        append_le(bytes, static_cast<std::uint16_t>(sample), 2);
    }
    // LIST, INFO, and one INAM sub-chunk, padded to an even size.
    std::string name{info};
    name.push_back('\0');
    if (name.size() % 2 != 0) {
        name.push_back('\0');
    }
    bytes.insert(bytes.end(), {'L', 'I', 'S', 'T'});
    append_le(bytes, 4 + 8 + name.size(), 4);
    bytes.insert(bytes.end(), {'I', 'N', 'F', 'O', 'I', 'N', 'A', 'M'});
    append_le(bytes, name.size(), 4);
    bytes.insert(bytes.end(), name.begin(), name.end());
    // The RIFF size covers everything after its own 8 bytes.
    const std::uint64_t riff = bytes.size() - 8;
    for (std::size_t i = 0; i < 4; ++i) {
        bytes[4 + i] = static_cast<char>((riff >> (8U * i)) & 0xFFU);
    }
    std::ofstream file{path, std::ios::binary};
    file.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    REQUIRE(file.good());
}

} // namespace

TEST_CASE("Audio identity: golden hashes", "[read-job][identity]") {
    for (const Golden& golden : kGolden) {
        CAPTURE(golden.name);
        const AudioIdentity identity = identity_of(fixture(golden.name));
        CAPTURE(hex(identity.hash), identity.container, identity.codec, identity.frames);
        CHECK(identity.hash == golden.hash);
        CHECK(identity.container == golden.container);
        CHECK(identity.codec == golden.codec);
        CHECK(identity.sample_rate == golden.sample_rate);
        CHECK(identity.channels == golden.channels);
        CHECK(identity.frames == golden.frames);
        CHECK(identity.packets > 0);
    }
}

TEST_CASE("Audio identity: retagging keeps the hash", "[read-job][identity]") {
    const TempDir dir;
    for (const Fixture& tone_fixture : kFixtures) {
        CAPTURE(tone_fixture.name);
        const AudioIdentity original = identity_of(fixture(tone_fixture.name));
        const std::filesystem::path copy = copy_fixture(dir.path(), tone_fixture.name);

        // Every tag, then a 200 KB picture, then every tag changed: longer
        // and shorter values, so the tags grow, shrink, and move.
        tag_file(copy, distinct_tags(0));
        CHECK(same_audio(identity_of(copy), original));
        ks::read_job::test::add_picture(copy, 200'000);
        CHECK(same_audio(identity_of(copy), original));
        ks::tags::Tags changed = distinct_tags(1);
        changed.title = std::string(3'000, 't');
        changed.comment = "c";
        changed.album.clear();
        tag_file(copy, changed);
        const AudioIdentity retagged = identity_of(copy);
        CAPTURE(hex(original.hash), hex(retagged.hash));
        CHECK(same_audio(retagged, original));
    }

    SECTION("MP3: ID3v1 and APEv2 added") {
        const AudioIdentity original = identity_of(fixture("tone.mp3"));
        const std::filesystem::path copy = copy_fixture(dir.path(), "tone.mp3", "tagged.mp3");
        tag_file(copy, distinct_tags(0));
        {
            TagLib::MPEG::File file{copy.c_str()};
            REQUIRE(file.isValid());
            file.ID3v1Tag(true)->setTitle(TagLib::String{"ID3v1 title"});
            file.ID3v1Tag(true)->setArtist(TagLib::String{"ID3v1 artist"});
            REQUIRE(file.save(TagLib::MPEG::File::AllTags, TagLib::File::StripNone));
        }
        {
            const TagLib::MPEG::File file{copy.c_str()};
            REQUIRE(file.hasID3v1Tag());
        }
        CHECK(same_audio(identity_of(copy), original));
        {
            TagLib::MPEG::File file{copy.c_str()};
            REQUIRE(file.isValid());
            file.APETag(true)->setTitle(TagLib::String{"APE title"});
            file.APETag(true)->setComment(TagLib::String{std::string(5'000, 'a')});
            REQUIRE(file.save(TagLib::MPEG::File::AllTags, TagLib::File::StripNone));
        }
        {
            const TagLib::MPEG::File file{copy.c_str()};
            REQUIRE(file.hasAPETag());
            REQUIRE(file.hasID3v1Tag());
        }
        CHECK(same_audio(identity_of(copy), original));
    }

    SECTION("WAV: ID3v2 and INFO") {
        const AudioIdentity original = identity_of(fixture("tone.wav"));
        const std::filesystem::path id3 = copy_fixture(dir.path(), "tone.wav", "id3.wav");
        {
            TagLib::RIFF::WAV::File file{id3.c_str()};
            REQUIRE(file.isValid());
            file.ID3v2Tag()->setTitle(TagLib::String{"ID3v2 title"});
            REQUIRE(file.save(TagLib::RIFF::WAV::File::ID3v2, TagLib::File::StripOthers));
        }
        CHECK(same_audio(identity_of(id3), original));
        const std::filesystem::path info = copy_fixture(dir.path(), "tone.wav", "info.wav");
        {
            TagLib::RIFF::WAV::File file{info.c_str()};
            REQUIRE(file.isValid());
            file.InfoTag()->setTitle(TagLib::String{"INFO title"});
            file.InfoTag()->setArtist(TagLib::String{"INFO artist"});
            REQUIRE(file.save(TagLib::RIFF::WAV::File::Info, TagLib::File::StripOthers));
        }
        CHECK(same_audio(identity_of(info), original));
    }
}

TEST_CASE("Audio identity: tags at the end aren't audio", "[read-job][identity]") {
    const TempDir dir;
    // Longer, then shorter: the tags at the end grow, then shrink.
    constexpr std::array<std::string_view, 3> kTitles{"100 Dollar Bag", "100 Dollar Baggie", "Bag"};

    SECTION("MP3 whose last frame is cut short: ID3v1, APEv2, and both") {
        const std::filesystem::path cut = copy_fixture(dir.path(), "tone.mp3", "cut.mp3");
        std::filesystem::resize_file(cut, std::filesystem::file_size(cut) - 100);
        const AudioIdentity untagged = identity_of(cut);
        struct EndTags {
            std::string_view name;
            bool id3v1;
            bool ape;
        };
        for (const EndTags& end : {EndTags{.name = "id3v1.mp3", .id3v1 = true, .ape = false},
                                   EndTags{.name = "ape.mp3", .id3v1 = false, .ape = true},
                                   EndTags{.name = "both.mp3", .id3v1 = true, .ape = true}}) {
            CAPTURE(end.name);
            const std::filesystem::path copy = dir.path() / end.name;
            std::filesystem::copy_file(cut, copy);
            for (const std::string_view title : kTitles) {
                CAPTURE(title);
                {
                    TagLib::MPEG::File file{copy.c_str()};
                    REQUIRE(file.isValid());
                    int types = TagLib::MPEG::File::NoTags;
                    if (end.id3v1) {
                        file.ID3v1Tag(true)->setTitle(TagLib::String{std::string{title}});
                        types |= TagLib::MPEG::File::ID3v1;
                    }
                    if (end.ape) {
                        file.APETag(true)->setTitle(TagLib::String{std::string{title}});
                        types |= TagLib::MPEG::File::APE;
                    }
                    REQUIRE(file.save(types, TagLib::File::StripNone));
                }
                {
                    const TagLib::MPEG::File file{copy.c_str()};
                    REQUIRE(file.hasID3v1Tag() == end.id3v1);
                    REQUIRE(file.hasAPETag() == end.ape);
                }
                const AudioIdentity tagged = identity_of(copy);
                CAPTURE(hex(untagged.hash), hex(tagged.hash));
                CHECK(same_audio(tagged, untagged));
            }
        }
    }

    SECTION("FLAC: ID3v1") {
        const AudioIdentity untagged = identity_of(fixture("tone.flac"));
        const std::filesystem::path copy = copy_fixture(dir.path(), "tone.flac", "id3v1.flac");
        for (const std::string_view title : kTitles) {
            CAPTURE(title);
            {
                TagLib::FLAC::File file{copy.c_str()};
                REQUIRE(file.isValid());
                file.ID3v1Tag(true)->setTitle(TagLib::String{std::string{title}});
                REQUIRE(file.save());
            }
            {
                const TagLib::FLAC::File file{copy.c_str()};
                REQUIRE(file.hasID3v1Tag());
            }
            const AudioIdentity tagged = identity_of(copy);
            CAPTURE(hex(untagged.hash), hex(tagged.hash));
            CHECK(same_audio(tagged, untagged));
        }
    }
}

TEST_CASE("Audio identity: remuxed without re-encoding", "[read-job][identity]") {
    const std::array<std::pair<std::string_view, std::string_view>, 3> pairs{{
        {"tone_aac.m4a", "tone_aac_faststart.m4a"},
        {"tone.flac", "tone_copy.flac"},
        {"tone.ogg", "tone_copy.ogg"},
    }};
    for (const auto& [original, remuxed] : pairs) {
        CAPTURE(original, remuxed);
        // The files differ: data/make.sh made a new container.
        REQUIRE(ks::read_job::test::bytes_of(fixture(original)) !=
                ks::read_job::test::bytes_of(fixture(remuxed)));
        CHECK(same_audio(identity_of(fixture(original)), identity_of(fixture(remuxed))));
    }
}

TEST_CASE("Audio identity: the audio decides", "[read-job][identity]") {
    const TempDir dir;
    const std::filesystem::path plain = dir.path() / "plain.wav";
    const std::filesystem::path changed = dir.path() / "changed.wav";
    const std::filesystem::path relisted = dir.path() / "relisted.wav";
    write_wav_with_list(plain, "First title");
    write_wav_with_list(changed, "First title",
                        [](std::vector<std::int16_t>& samples) { samples.at(22'050) += 1; });
    write_wav_with_list(relisted, "A different, longer title");

    const AudioIdentity original = identity_of(plain);
    CHECK(identity_of(changed).hash != original.hash);
    CHECK(same_audio(identity_of(relisted), original));

    // Every fixture's hash is its own, except the FLAC and the Ogg FLAC,
    // which hold the same FLAC frames.
    std::set<std::pair<std::uint64_t, std::uint64_t>> hashes;
    for (const Fixture& tone_fixture : kFixtures) {
        if (tone_fixture.name == "tone_flac.oga") {
            continue;
        }
        const AudioHash hash = identity_of(fixture(tone_fixture.name)).hash;
        CAPTURE(tone_fixture.name, hex(hash));
        CHECK(hashes.emplace(hash.low, hash.high).second);
    }
    CHECK(identity_of(fixture("tone_flac.oga")).hash == identity_of(fixture("tone.flac")).hash);
}

TEST_CASE("Audio identity: the length", "[read-job][identity]") {
    for (const Fixture& tone_fixture : kFixtures) {
        CAPTURE(tone_fixture.name);
        const AudioIdentity identity = identity_of(fixture(tone_fixture.name));
        if (tone_fixture.lossless) {
            CHECK(identity.frames == ks::decode::test::kSecond);
        } else {
            ks::decode::Decoder decoder =
                ks::decode::test::open_decoder(fixture(tone_fixture.name));
            const std::uint64_t decoded =
                ks::decode::test::frames_in(ks::decode::test::decode_all(decoder));
            CAPTURE(identity.frames, decoded);
            const std::uint64_t difference =
                identity.frames > decoded ? identity.frames - decoded : decoded - identity.frames;
            CHECK(difference <= 2'048);
        }
    }

    SECTION("Longer than a track can be") {
        // A sparse 8-bit mono WAV at 8 kHz: its data is a hole, so it takes
        // no room on the disk.
        const TempDir dir;
        const std::filesystem::path path = dir.path() / "long.wav";
        constexpr std::uint64_t kFrames = ks::ipc::kMaxTrackFrames + 1;
        const std::vector<char> header = wav_header(8'000, 1, 1, 8, kFrames);
        {
            std::ofstream file{path, std::ios::binary};
            file.write(header.data(), static_cast<std::streamsize>(header.size()));
            REQUIRE(file.good());
        }
        REQUIRE(::truncate(path.c_str(), static_cast<off_t>(header.size() + kFrames)) == 0);
        const AudioIdentity identity = identity_of(path);
        CHECK(identity.frames == kFrames);
        CHECK(identity.sample_rate == 8'000);
        CHECK(identity.channels == 1);
    }
}

TEST_CASE("Audio identity: refused and failed", "[read-job][identity]") {
    const TempDir dir;
    const auto refusal_of = [](const std::filesystem::path& path) -> std::optional<RefusalReason> {
        const std::expected<AudioIdentity, IdentityFailure> identity =
            ks::decode::read_identity(source_for(path), never);
        if (identity) {
            return std::nullopt;
        }
        CAPTURE(text_of(identity.error()));
        const auto* const refusal = std::get_if<Refusal>(&identity.error());
        if (refusal == nullptr) {
            return std::nullopt;
        }
        CHECK(!refusal->text.empty());
        return refusal->reason;
    };

    const std::filesystem::path text = dir.path() / "notes.txt";
    {
        std::ofstream file{text};
        file << "This is not audio. It's a text file, a few lines long.\n";
        for (int line = 0; line < 100; ++line) {
            file << "Line " << line << " of nothing in particular.\n";
        }
    }
    CHECK(refusal_of(text) == RefusalReason::Unreadable);

    const std::filesystem::path empty = dir.path() / "empty.mp3";
    {
        const std::ofstream file{empty};
    }
    CHECK(refusal_of(empty) == RefusalReason::Unreadable);

    CHECK(refusal_of(fixture("picture.png")) == RefusalReason::NoAudio);

    const std::filesystem::path low = dir.path() / "low.wav";
    write_wav_s16(low, 4'000, 2, to_s16(tone(4'000, 2, 4'000)));
    CHECK(refusal_of(low) == RefusalReason::BadRate);

    SECTION("A source that fails halfway") {
        const std::filesystem::path path = fixture("tone.wav");
        const auto size = static_cast<std::uint64_t>(std::filesystem::file_size(path));
        const std::expected<AudioIdentity, IdentityFailure> identity = ks::decode::read_identity(
            std::make_unique<ks::decode::test::FailingSource>(source_for(path), size / 2), never);
        REQUIRE(!identity.has_value());
        CAPTURE(text_of(identity.error()));
        CHECK(std::holds_alternative<ReadError>(identity.error()));
        CHECK(!text_of(identity.error()).empty());
    }

    SECTION("Stopped") {
        const std::filesystem::path path = dir.path() / "long.wav";
        write_long_wav(path);
        const auto size = static_cast<std::uint64_t>(std::filesystem::file_size(path));
        auto furthest = std::make_shared<std::atomic<std::uint64_t>>(0);
        const std::expected<AudioIdentity, IdentityFailure> identity = ks::decode::read_identity(
            std::make_unique<CountingSource>(source_for(path), furthest), [] { return true; });
        REQUIRE(!identity.has_value());
        CHECK(std::holds_alternative<ReadError>(identity.error()));
        CAPTURE(size, furthest->load());
        CHECK(furthest->load() < size / 2);
        CHECK(kLongFrames > 0);
    }
}

TEST_CASE("Audio identity: the hash doesn't depend on read sizes", "[read-job][identity]") {
    for (const Fixture& tone_fixture : kFixtures) {
        CAPTURE(tone_fixture.name);
        const AudioIdentity whole = identity_of(fixture(tone_fixture.name));
        for (const std::size_t most : {std::size_t{1}, std::size_t{37}, std::size_t{4'096}}) {
            CAPTURE(most);
            const AudioIdentity chunked = identity_of(
                std::make_unique<ChunkedSource>(source_for(fixture(tone_fixture.name)), most));
            CHECK(chunked.hash == whole.hash);
            CHECK(chunked.frames == whole.frames);
            CHECK(chunked.packets == whole.packets);
        }
    }
}
