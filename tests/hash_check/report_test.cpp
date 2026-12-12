// SPDX-License-Identifier: GPL-3.0-or-later
// Unit tests for specs/hash-check/spec.md requirement 11: where two readings
// of a file's packets differ, and the names in the summary.

#include <ks/hash_check_app/report.h>

#include <ks/decode/decoder.h>

#include <catch2/catch_test_macros.hpp>

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace {

using ks::hash_check_app::PacketDigest;
using ks::hash_check_app::where_differ;

/// `count` distinct packets.
std::vector<PacketDigest> packets(std::size_t count) {
    std::vector<PacketDigest> list;
    list.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
        list.push_back(PacketDigest{.size = 400 + i, .hash = 1'000 + i});
    }
    return list;
}

/// `list` with the packets at `indices` changed.
std::vector<PacketDigest> changed(std::vector<PacketDigest> list,
                                  std::initializer_list<std::size_t> indices) {
    for (const std::size_t index : indices) {
        std::span{list}[index].hash += 1;
    }
    return list;
}

} // namespace

TEST_CASE("Hash check: where packets differ", "[hash-check]") {
    const std::vector<PacketDigest> ten = packets(10);
    CHECK(where_differ(ten, changed(ten, {0})) == "first (1 of 10)");
    CHECK(where_differ(ten, changed(ten, {9})) == "last (1 of 10)");
    CHECK(where_differ(ten, changed(ten, {4})) == "middle (1 of 10)");
    CHECK(where_differ(ten, changed(ten, {3, 4, 5})) == "middle (3 of 10)");
    CHECK(where_differ(ten, changed(ten, {0, 9})) == "first last (2 of 10)");
    CHECK(where_differ(ten, changed(ten, {0, 2, 9})) == "first last middle (3 of 10)");
    CHECK(where_differ(ten, packets(9)) == "count");
    CHECK(where_differ(packets(9), ten) == "count");
    CHECK(where_differ(ten, ten) == "none (0 of 10)");

    // A single packet is both the first and the last.
    const std::vector<PacketDigest> one = packets(1);
    CHECK(where_differ(one, changed(one, {0})) == "first last (1 of 1)");

    // A packet whose size changed differs too.
    std::vector<PacketDigest> longer = ten;
    std::span{longer}[9].size += 1;
    CHECK(where_differ(ten, longer) == "last (1 of 10)");
}

TEST_CASE("Hash check: packet digests", "[hash-check]") {
    const std::vector<std::byte> a(100, std::byte{1});
    std::vector<std::byte> b = a;
    CHECK(ks::hash_check_app::digest_of(a) == ks::hash_check_app::digest_of(b));
    CHECK(ks::hash_check_app::digest_of(a).size == 100);
    b.back() = std::byte{2};
    CHECK(ks::hash_check_app::digest_of(a) != ks::hash_check_app::digest_of(b));
}

TEST_CASE("Hash check: refusal names", "[hash-check]") {
    using ks::decode::RefusalReason;
    using ks::hash_check_app::reason_name;
    CHECK(reason_name(RefusalReason::Unreadable) == "unreadable");
    CHECK(reason_name(RefusalReason::NoAudio) == "no-audio");
    CHECK(reason_name(RefusalReason::Unsupported) == "unsupported");
    CHECK(reason_name(RefusalReason::BadRate) == "bad-rate");
    CHECK(reason_name(RefusalReason::BadChannels) == "bad-channels");
    CHECK(reason_name(RefusalReason::TooLong) == "too-long");
}
