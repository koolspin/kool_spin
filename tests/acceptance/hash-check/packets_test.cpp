// SPDX-License-Identifier: GPL-3.0-or-later
// Acceptance tests for specs/hash-check/spec.md: read_identity()'s packet
// observer (requirement 1) and audio_end() (requirement 2).

#include <ks/decode/decoder.h>
#include <ks/decode/end_tags.h>
#include <ks/decode/identity.h>

#include "decode_support.h"
#include "fuzz_checks.h"
#include "hash_check_support.h"
#include "read_support.h"
#include "shape_files.h"
#include <catch2/catch_test_macros.hpp>
#include <xxhash.h>

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <string_view>
#include <vector>

namespace {

using ks::decode::AudioIdentity;
using ks::decode::IdentityFailure;
using ks::decode::Packet;
using ks::decode::test::FailingSource;
using ks::decode::test::source_for;
using ks::hash_check::test::ape_tag;
using ks::hash_check::test::BoundedSource;
using ks::hash_check::test::Bytes;
using ks::hash_check::test::end_tags_checks_hold;
using ks::hash_check::test::id3v1_tag;
using ks::hash_check::test::joined;
using ks::hash_check::test::kAllFixtures;
using ks::hash_check::test::read_all;
using ks::read_job::test::fixture;
using ks::read_job::test::identity_of;
using ks::read_job::test::never;
using ks::read_job::test::text_of;

/// audio_end() of `bytes`, which must succeed.
std::uint64_t end_of(const Bytes& bytes) {
    BoundedSource source{bytes};
    const std::expected<std::uint64_t, int> end = ks::decode::audio_end(source, bytes.size());
    REQUIRE(end.has_value());
    CHECK(!source.read_outside());
    CHECK(end_tags_checks_hold(bytes));
    return *end;
}

} // namespace

TEST_CASE("Packets: the observer sees what is hashed", "[hash-check][packets]") {
    for (const std::string_view name : kAllFixtures) {
        CAPTURE(name);
        const AudioIdentity plain = identity_of(fixture(name));

        std::uint64_t calls = 0;
        Bytes payloads;
        std::vector<std::optional<std::uint64_t>> offsets;
        const std::expected<AudioIdentity, IdentityFailure> observed =
            ks::decode::read_identity(source_for(fixture(name)), never, [&](const Packet& packet) {
                ++calls;
                payloads.insert(payloads.end(), packet.payload.begin(), packet.payload.end());
                offsets.push_back(packet.offset);
            });
        CAPTURE(observed ? std::string{} : text_of(observed.error()));
        REQUIRE(observed.has_value());

        CHECK(*observed == plain);
        CHECK(calls == observed->packets);
        const XXH128_hash_t hash = XXH3_128bits(payloads.data(), payloads.size());
        CHECK(hash.low64 == observed->hash.low);
        CHECK(hash.high64 == observed->hash.high);

        if (name == "tone.mp3" || name == "tone.wav") {
            REQUIRE(!offsets.empty());
            std::optional<std::uint64_t> previous;
            for (const std::optional<std::uint64_t>& offset : offsets) {
                REQUIRE(offset.has_value());
                const std::uint64_t at = offset.value_or(0);
                if (previous) {
                    CHECK(at > *previous);
                }
                previous = at;
            }
        }
    }
}

TEST_CASE("Packets: the end of the audio", "[hash-check][packets]") {
    // Each fixture ends with its audio.
    for (const std::string_view name : kAllFixtures) {
        CAPTURE(name);
        const Bytes bytes = read_all(fixture(name));
        REQUIRE(!bytes.empty());
        CHECK(end_of(bytes) == bytes.size());
    }

    const Bytes mp3 = read_all(fixture("tone.mp3"));
    REQUIRE(!mp3.empty());
    const Bytes id3v1 = id3v1_tag("ID3v1 title");
    const Bytes ape_with_header = ape_tag({{"Title", "APE title"}}, true);
    const Bytes ape_alone = ape_tag({{"Title", "APE title"}}, false);

    SECTION("ID3v1") {
        CHECK(end_of(joined({mp3, id3v1})) == mp3.size());
    }
    SECTION("APEv2 with a header, then ID3v1") {
        CHECK(end_of(joined({mp3, ape_with_header, id3v1})) == mp3.size());
    }
    SECTION("APEv2 without a header, and no ID3v1") {
        CHECK(end_of(joined({mp3, ape_alone})) == mp3.size());
    }
    SECTION("A source that fails") {
        const auto size = static_cast<std::uint64_t>(mp3.size());
        FailingSource failing{source_for(fixture("tone.mp3")), 0};
        const std::expected<std::uint64_t, int> end = ks::decode::audio_end(failing, size);
        REQUIRE(!end.has_value());
        CHECK(end.error() == EIO);
    }
}
