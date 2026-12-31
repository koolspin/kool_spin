// SPDX-License-Identifier: GPL-3.0-or-later
// Acceptance test for specs/deck-views/spec.md requirement 21: where a new
// session puts the crossfader's channels, and that a restored one keeps its own.
// It runs kool_spin, so it can't run in a build loop's sandbox.

#include <ks/client/command.h>
#include <ks/ipc/command.h>
#include <ks/ipc/state.h>

#include "journal_write_support.h"
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <utility>

namespace {

using namespace ks::session_journal::test;
using Sides = std::array<std::uint64_t, ks::ipc::kStateDecks>;

/// The codes in the state: 0 is A, 1 is B, and 2 is thru.
constexpr Sides kNew{0, 1, 0, 1};
constexpr Sides kThru{2, 2, 2, 2};

/// A session, with a client that has a ring.
struct Launched {
    restart::Session session;
    restart::Client client;

    explicit Launched(const restart::SessionOptions& options)
        : session{options}, client{joined(session)} {}

    [[nodiscard]] std::optional<Sides> sides() const {
        const std::optional<ks::ipc::MixerState> mixer = client.state.mixer();
        if (!mixer) {
            return std::nullopt;
        }
        Sides sides{};
        std::ranges::transform(mixer->channels, sides.begin(),
                               [](const ks::ipc::ChannelState& channel) { return channel.side; });
        return sides;
    }

    /// Whether the engine has these sides once it has published any.
    [[nodiscard]] bool has(const Sides& expected) const {
        const bool published = eventually([this] { return sides().has_value(); });
        const bool same = published && eventually([&] { return sides() == expected; });
        UNSCOPED_INFO("the sides: " << text(sides().value_or(Sides{9, 9, 9, 9})));
        return same;
    }

    void assign(const Sides& sides) {
        auto ring = restart::open_ring(client);
        std::uint64_t sequence = 0;
        std::uint32_t channel = 0;
        for (const std::uint64_t side : sides) {
            const ks::client::Command command =
                ks::client::set_crossfader_assign(channel++, static_cast<std::uint32_t>(side));
            REQUIRE(ring.ring.push(
                ks::ipc::CommandSlot{.sequence = ++sequence,
                                     .type = static_cast<std::uint32_t>(command.type),
                                     .target = command.target,
                                     .payload = command.payload}));
        }
        REQUIRE(has(sides));
    }

private:
    static std::string text(const Sides& sides) {
        std::string all;
        for (const std::uint64_t side : sides) {
            all += std::to_string(side) + " ";
        }
        return all;
    }

    static restart::Client joined(const restart::Session& session) {
        std::expected<restart::Client, std::string> client = restart::join(session.dir(), "looker");
        CAPTURE(session.stderr_text());
        REQUIRE(client.has_value());
        return std::move(*client);
    }
};

/// Whether the journal in `state` has these sides, within a while.
bool recorded(const Folder& state, const Sides& sides) {
    return eventually([&] {
        const std::optional<Journal> journal = read_journal(state.path());
        return journal && std::ranges::equal(journal->mixer.channels, sides, {}, [](const auto& c) {
                   return static_cast<std::uint64_t>(c.side);
               });
    });
}

} // namespace

TEST_CASE("Deck views: the crossfader's sides", "[deck-views]") {
    const Folder state;
    const restart::SessionOptions options = journaled(state.path(), std::chrono::milliseconds{50});

    SECTION("a new session has 1 and 3 on A and 2 and 4 on B") {
        {
            const Launched first{options};
            CHECK(first.has(kNew));
            CHECK(recorded(state, kNew));
        }
        const Launched second{options};
        CHECK(second.has(kNew));
    }

    SECTION("a restored session keeps its own") {
        // With no track on any deck, the sides are all there is to restore.
        const Sides sides = GENERATE(Sides{2, 0, 1, 2}, kThru);
        CAPTURE(sides);
        {
            Launched first{options};
            first.assign(sides);
            REQUIRE(recorded(state, sides));
        }
        const Launched second{options};
        CHECK(second.has(sides));
    }

    SECTION("--new-session starts over") {
        {
            Launched first{options};
            first.assign(kThru);
            REQUIRE(recorded(state, kThru));
        }
        const Launched second{
            journaled(state.path(), std::chrono::milliseconds{50}, {"--new-session"})};
        CHECK(second.has(kNew));
    }
}
