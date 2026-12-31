// SPDX-License-Identifier: GPL-3.0-or-later
// Sending what the window's controls ask for (specs/deck-views/spec.md
// requirement 24).

#include "sender.h"

#include <ks/client/command.h>
#include <ks/client/controls.h>
#include <ks/client/session.h>
#include <ks/ipc/command.h>
#include <ks/ui_model/session_line.h>

#include "model_support.h"
#include "stage_support.h"
#include <catch2/catch_test_macros.hpp>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace {

using ks::client::seek;
using ks::client::set_fader;
using ks::client::set_playing;
using ks::deck_views::test::Command;
using ks::deck_views::test::PlayedEngine;
using ks::ui::Sender;
using ks::ui_model::Clock;
using ks::ui_model::Link;
using ks::ui_model::SessionLine;
using Commands = std::vector<Command>;

/// A sender over `engine`'s ring, in which only `room` commands still fit.
class Bench {
public:
    explicit Bench(std::size_t room, bool ring = true) : controls_{engine.controls(ring)} {
        line_.set_link(Link::Connected);
        sender.use(controls_);
        for (std::size_t i = room; ring && i < ks::ipc::kCommandRingCapacity; ++i) {
            REQUIRE(controls_->send(set_playing(3, false)).has_value());
        }
    }

    [[nodiscard]] Sender::Sent told() {
        return [this](std::uint64_t sequence, Clock::time_point /*now*/) {
            sequences.push_back(sequence);
        };
    }
    [[nodiscard]] std::string line() const { return line_.text(Clock::now()); }

    PlayedEngine engine;
    /// What `told()` has heard.
    std::vector<std::uint64_t> sequences;

private:
    std::shared_ptr<ks::client::Controls> controls_;
    SessionLine line_;

public:
    Sender sender{line_};
};

} // namespace

TEST_CASE("Sender: a button's commands", "[ui]") {
    const Commands back{set_playing(0, false), seek(0, 500.0)};

    SECTION("go in order, and the last one's number is told") {
        Bench bench{ks::ipc::kCommandRingCapacity};
        bench.sender.press(back, "work deck 1", bench.told());
        CHECK(bench.engine.read() == back);
        CHECK(bench.sequences == std::vector<std::uint64_t>{2});
        CHECK(bench.line().empty());
    }
    SECTION("stop at the first that doesn't fit") {
        Bench bench{1};
        bench.sender.press(back, "work deck 1", bench.told());
        CHECK(bench.line() == "Can't work deck 1: the ring is full");
        CHECK(bench.sequences.empty());
        const Commands all = bench.engine.read();
        REQUIRE(all.size() == ks::ipc::kCommandRingCapacity);
        CHECK(all.back() == back.front());

        // Nothing to send says nothing, and the next one that goes ends it.
        bench.sender.press({}, "work deck 1", bench.told());
        CHECK(bench.sequences.empty());
        CHECK(!bench.line().empty());
        bench.sender.press(back, "work deck 1", bench.told());
        CHECK(bench.sequences.size() == 1);
        CHECK(bench.line().empty());
    }
    SECTION("need a ring") {
        Bench bench{0, false};
        bench.sender.press(back, "work deck 1", bench.told());
        CHECK(bench.sequences.empty());
        CHECK(bench.line() == "Can't work deck 1: the session has no ring");
    }
}

TEST_CASE("Sender: a slider's value", "[ui]") {
    Bench bench{1};
    bench.sender.send(set_fader(1, 0.5), bench.told());
    CHECK(bench.sequences == std::vector<std::uint64_t>{ks::ipc::kCommandRingCapacity});
    // The ring is full, and nothing says so.
    bench.sender.send(set_fader(1, 0.6), bench.told());
    CHECK(bench.sequences.size() == 1);
    CHECK(bench.line().empty());

    CHECK(bench.engine.read().back() == set_fader(1, 0.5));
    bench.sender.send(set_fader(1, 0.6), bench.told());
    CHECK(bench.sequences.size() == 2);
    CHECK(bench.engine.read() == Commands{set_fader(1, 0.6)});
}

TEST_CASE("Sender: without a session", "[ui]") {
    SessionLine line;
    Sender sender{line};
    int told = 0;
    const Sender::Sent count = [&told](std::uint64_t /*sequence*/, Clock::time_point /*now*/) {
        ++told;
    };
    sender.press({set_playing(0, true)}, "work deck 1", count);
    sender.send(set_fader(1, 0.5), count);
    CHECK(told == 0);
}
