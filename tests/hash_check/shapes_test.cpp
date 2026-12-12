// SPDX-License-Identifier: GPL-3.0-or-later
// Unit tests for specs/hash-check/spec.md requirement 13: finding a file's
// shapes in bytes the test builds, and the fuzz target's checks on them.

#include <ks/hash_check_app/shapes.h>

#include "fuzz_checks.h"
#include "shape_files.h"
#include <catch2/catch_test_macros.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace {

using ks::hash_check::test::ape_tag;
using ks::hash_check::test::BoundedSource;
using ks::hash_check::test::Bytes;
using ks::hash_check::test::bytes;
using ks::hash_check::test::id3v1_tag;
using ks::hash_check::test::id3v2_tag;
using ks::hash_check::test::info_frame;
using ks::hash_check::test::joined;
using ks::hash_check::test::kFrameSize;
using ks::hash_check::test::lyrics3_tag;
using ks::hash_check::test::mp3_frame;
using ks::hash_check::test::repeated;
using ks::hash_check::test::shapes_checks_hold;
using ks::hash_check_app::PacketFacts;
using ks::hash_check_app::Shape;

/// The shapes of `file` with `facts`, after checking that the finder reads
/// nothing outside it, and that the fuzz target's checks hold for it.
std::vector<Shape> shapes_of(const Bytes& file, const PacketFacts& facts) {
    BoundedSource source{file};
    std::vector<Shape> shapes = ks::hash_check_app::find_shapes(source, file.size(), facts);
    CHECK(!source.read_outside());

    // The same file and facts, as the fuzz target reads its input.
    Bytes input;
    input.push_back(static_cast<std::byte>((facts.mp3 ? 1U : 0U) | (facts.first_offset ? 2U : 0U)));
    const std::uint64_t offset = facts.first_offset.value_or(0);
    for (unsigned i = 0; i < 4; ++i) {
        input.push_back(static_cast<std::byte>((offset >> (8U * i)) & 0xFFU));
    }
    input.push_back(static_cast<std::byte>(facts.last_packet.size() & 0xFFU));
    input.push_back(static_cast<std::byte>((facts.last_packet.size() >> 8U) & 0xFFU));
    input.insert(input.end(), file.begin(), file.end());
    CHECK(shapes_checks_hold(input));
    return shapes;
}

/// An MP3's facts: its first packet at `first`, and its last packet.
PacketFacts mp3_facts(std::uint64_t first, Bytes last = mp3_frame()) {
    return PacketFacts{.mp3 = true, .first_offset = first, .last_packet = std::move(last)};
}

} // namespace

TEST_CASE("Hash check: shape names", "[hash-check]") {
    using ks::hash_check_app::shape_name;
    CHECK(shape_name(Shape::Id3v2) == "id3v2");
    CHECK(shape_name(Shape::Id3v2Twice) == "id3v2-twice");
    CHECK(shape_name(Shape::JunkBeforeAudio) == "junk-before-audio");
    CHECK(shape_name(Shape::Id3v1) == "id3v1");
    CHECK(shape_name(Shape::Apev2End) == "apev2-end");
    CHECK(shape_name(Shape::Lyrics3) == "lyrics3");
    CHECK(shape_name(Shape::Id3v2End) == "id3v2-end");
    CHECK(shape_name(Shape::CutLastFrame) == "cut-last-frame");
    CHECK(shape_name(Shape::BytesAfterLastFrame) == "bytes-after-last-frame");
    CHECK(shape_name(Shape::Mp3gain) == "mp3gain");
}

TEST_CASE("Hash check: shapes from bytes", "[hash-check]") {
    // An encoder's Info frame, then three frames of audio.
    const Bytes audio = joined({info_frame(), mp3_frame(), mp3_frame(), mp3_frame()});
    const Bytes tag = id3v2_tag("Title");
    const Bytes junk = repeated('J', 50);
    const Bytes id3v1 = id3v1_tag("Title");
    const Bytes ape = ape_tag({{"Title", "APE title"}});

    SECTION("Nothing around the audio") {
        CHECK(shapes_of(audio, mp3_facts(kFrameSize)).empty());
    }
    SECTION("At the start") {
        CHECK(shapes_of(joined({tag, audio}), mp3_facts(tag.size() + kFrameSize)) ==
              std::vector{Shape::Id3v2});
        CHECK(shapes_of(joined({tag, tag, audio}), mp3_facts((2 * tag.size()) + kFrameSize)) ==
              std::vector{Shape::Id3v2, Shape::Id3v2Twice});
        // Junk, with or without an Info frame after it.
        CHECK(shapes_of(joined({tag, junk, audio}),
                        mp3_facts(tag.size() + junk.size() + kFrameSize)) ==
              std::vector{Shape::Id3v2, Shape::JunkBeforeAudio});
        const Bytes frames = joined({mp3_frame(), mp3_frame()});
        CHECK(shapes_of(joined({tag, junk, frames}), mp3_facts(tag.size() + junk.size())) ==
              std::vector{Shape::Id3v2, Shape::JunkBeforeAudio});
        CHECK(shapes_of(joined({tag, frames}), mp3_facts(tag.size())) == std::vector{Shape::Id3v2});
        // Without the first packet's offset, junk can't be seen.
        PacketFacts unknown = mp3_facts(0);
        unknown.first_offset.reset();
        CHECK(shapes_of(joined({tag, junk, audio}), unknown) == std::vector{Shape::Id3v2});
        // Only an MP3's junk counts: other formats have headers there.
        PacketFacts flac = mp3_facts(tag.size() + junk.size());
        flac.mp3 = false;
        CHECK(shapes_of(joined({tag, junk, audio}), flac) == std::vector{Shape::Id3v2});
    }
    SECTION("At the end") {
        const PacketFacts facts = mp3_facts(kFrameSize);
        CHECK(shapes_of(joined({audio, id3v1}), facts) == std::vector{Shape::Id3v1});
        CHECK(shapes_of(joined({audio, ape}), facts) == std::vector{Shape::Apev2End});
        CHECK(shapes_of(joined({audio, ape_tag({{"Title", "t"}}, false)}), facts) ==
              std::vector{Shape::Apev2End});
        CHECK(shapes_of(joined({audio, ape, id3v1}), facts) ==
              std::vector{Shape::Id3v1, Shape::Apev2End});
        CHECK(shapes_of(joined({audio, lyrics3_tag("la la"), id3v1}), facts) ==
              std::vector{Shape::Id3v1, Shape::Lyrics3});
        CHECK(shapes_of(joined({audio, id3v2_tag("end", true)}), facts) ==
              std::vector{Shape::Id3v2End});
        CHECK(shapes_of(joined({audio, id3v2_tag("end", true), id3v1}), facts) ==
              std::vector{Shape::Id3v1, Shape::Id3v2End});
        CHECK(shapes_of(joined({audio, id3v2_tag("end", true), ape}), facts) ==
              std::vector{Shape::Apev2End, Shape::Id3v2End});
        CHECK(shapes_of(joined({audio, ape_tag({{"MP3GAIN_UNDO", "+003,+003,N"}})}), facts) ==
              std::vector{Shape::Apev2End, Shape::Mp3gain});
        // Lyrics3 is found only before an ID3v1 tag.
        CHECK(shapes_of(joined({audio, lyrics3_tag("la la")}), facts).empty());
    }
    SECTION("The last frame") {
        const Bytes frame = mp3_frame();
        const Bytes cut{frame.begin(), frame.begin() + 300};
        CHECK(shapes_of(audio, mp3_facts(kFrameSize, cut)) == std::vector{Shape::CutLastFrame});
        CHECK(shapes_of(audio, mp3_facts(kFrameSize, joined({frame, junk}))) ==
              std::vector{Shape::BytesAfterLastFrame});
        // FFmpeg returns bytes after the last frame as a packet of their own.
        CHECK(shapes_of(audio, mp3_facts(kFrameSize, repeated('J', 100))) ==
              std::vector{Shape::BytesAfterLastFrame});
        // Only an MP3's frames are looked at.
        PacketFacts other = mp3_facts(kFrameSize, cut);
        other.mp3 = false;
        CHECK(shapes_of(audio, other).empty());
        // No packets.
        CHECK(shapes_of(audio, mp3_facts(kFrameSize, {})).empty());
    }
    SECTION("Nothing for sure") {
        const PacketFacts facts = mp3_facts(0, {});
        CHECK(shapes_of(Bytes(4'096, std::byte{0}), facts).empty());
        CHECK(shapes_of(bytes("ID3\x04"), facts).empty());
        CHECK(shapes_of(Bytes{}, facts).empty());
        // An ID3v2 tag whose size runs past the end of the file.
        Bytes past = tag;
        past.resize(tag.size() / 2);
        CHECK(shapes_of(past, facts).empty());
    }
}
