// SPDX-License-Identifier: GPL-3.0-or-later
// Acceptance tests for specs/waveforms/spec.md: where the playhead is
// (requirements 1 to 4).

#include <ks/ui_model/playhead.h>

#include <ks/analysis/results.h>
#include <ks/client/controls.h>
#include <ks/client/snapshot.h>
#include <ks/ipc/seqlock.h>
#include <ks/ipc/state.h>
#include <ks/ui_model/waveform.h>

#include "waveform_support.h"
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <random>
#include <vector>

namespace {

using namespace std::chrono_literals;
using namespace ks::ui_model;
using namespace ks::waveforms::test;
using ks::client::DeckInfo;

constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();
constexpr double kInf = std::numeric_limits<double>::infinity();

std::chrono::nanoseconds ns(double seconds) {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::duration<double>{seconds});
}

/// The drawn position, which must be there.
double drawn(const std::optional<double>& position) {
    REQUIRE(position.has_value());
    return position.value_or(0.0);
}

/// A display, an engine, and a deck that plays through it, with what goes wrong
/// on a real machine: blocks stamped up to 2 ms off, and frames drawn up to
/// 4 ms late. Always the same.
class Machine {
public:
    struct Setup {
        double hz = 60.0;
        double rate = 1.0;
        double sample_rate = 44'100.0;
        double latency_s = 0.010;
        /// Where the deck starts, in seconds.
        double start_s = 10.0;
        unsigned seed = 1;
    };

    explicit Machine(const Setup& setup) : setup_{setup}, random_{setup.seed} {}

    /// Goes on to the next frame. Its time on the screen, as FrameClock has it.
    std::chrono::steady_clock::time_point next_frame() {
        ++frame_;
        drawing_s_ = (frame_ / setup_.hz) + late_(random_);
        // The blocks rendered by the time the frame is drawn.
        while (!dead_ && (block_ + 1) * kBlock <= drawing_s_) {
            ++block_;
            stamp_s_ = ((block_ + 1) * kBlock) + off_(random_);
        }
        return clock_.next(at(drawing_s_), ns(1.0 / setup_.hz), ns(kDelay));
    }

    /// The deck as the engine has published it, before the frame is drawn.
    [[nodiscard]] DeckInfo deck() const {
        const double played_s = (block_ + 1) * kBlock * setup_.rate;
        DeckInfo deck = playing_deck((setup_.start_s + seek_s_ + played_s) * setup_.sample_rate,
                                     setup_.rate, static_cast<std::uint64_t>(setup_.sample_rate));
        deck.host_time = at(stamp_s_);
        deck.output_latency = ns(setup_.latency_s);
        return deck;
    }

    /// What's really heard as the frame appears, in track frames.
    [[nodiscard]] double truth() const {
        const double heard_s = (frame_ / setup_.hz) + kDelay - setup_.latency_s;
        return (setup_.start_s + seek_s_ + (heard_s * setup_.rate)) * setup_.sample_rate;
    }

    void seek(double seconds) { seek_s_ += seconds; }
    void die() { dead_ = true; }

private:
    /// 128 frames at 44.1 kHz, and two refreshes at 60 Hz.
    static constexpr double kBlock = 128.0 / 44'100.0;
    static constexpr double kDelay = 0.033;

    Setup setup_;
    std::mt19937 random_;
    std::uniform_real_distribution<double> late_{0.0, 0.004};
    std::uniform_real_distribution<double> off_{-0.002, 0.002};
    FrameClock clock_;
    int frame_ = 0;
    int block_ = -1;
    double drawing_s_ = 0.0;
    double stamp_s_ = 0.0;
    double seek_s_ = 0.0;
    bool dead_ = false;
};

} // namespace

TEST_CASE("Waveforms: a deck's timing", "[client]") {
    const auto state = std::make_unique<ks::ipc::EngineState>();
    const auto read = [&state](std::int64_t host_ns, std::int64_t latency_ns) {
        ks::ipc::DeckState deck{};
        deck.heartbeat = 1;
        deck.host_time = std::bit_cast<std::uint64_t>(host_ns);
        deck.output_latency = std::bit_cast<std::uint64_t>(latency_ns);
        ks::ipc::SeqlockWriter<ks::ipc::DeckState> writer{state->decks[2]};
        writer.write(deck);
        ks::client::Snapshot snapshot;
        REQUIRE(ks::client::read_state(*state, snapshot));
        return snapshot.decks[2];
    };

    const DeckInfo usual = read(123'456'789'012, 5'800'000);
    CHECK(usual.host_time.time_since_epoch() == 123'456'789'012ns);
    CHECK(usual.output_latency == 5'800'000ns);
    CHECK(read(1, 1'000'000'000).output_latency == 1s);
    CHECK(read(1, 0).output_latency == 0ns);
    // Impossible ones.
    CHECK(read(1, 1'000'000'001).output_latency == 0ns);
    CHECK(read(1, -1).output_latency == 0ns);
    CHECK(read(1, std::numeric_limits<std::int64_t>::max()).output_latency == 0ns);
    CHECK(read(1, std::numeric_limits<std::int64_t>::min()).output_latency == 0ns);
}

TEST_CASE("Playhead: what is audible", "[model]") {
    constexpr double kRate = 44'100.0;
    constexpr double kStart = 100.0 * kRate;
    const auto position = [](const DeckInfo& deck, double shown_s) {
        const std::optional<Audible> found = audible(deck, at(shown_s));
        REQUIRE(found.has_value());
        return found.value_or(Audible{});
    };

    SECTION("playing") {
        for (const double rate : {1.0, 1.06, 0.5, 4.0, -1.0, -0.3}) {
            for (const double latency_ms : {0.0, 5.0, 50.0, 200.0}) {
                CAPTURE(rate, latency_ms);
                DeckInfo deck = playing_deck(kStart, rate);
                deck.output_latency = ns(latency_ms / 1000.0);
                // The published frame is heard `latency` after its time.
                CHECK(position(deck, latency_ms / 1000.0).position == Catch::Approx(kStart));
                CHECK(position(deck, 0.020).position ==
                      Catch::Approx(kStart + (rate * kRate * (0.020 - (latency_ms / 1000.0)))));
                CHECK_FALSE(position(deck, 0.020).limited);
            }
        }
    }

    SECTION("an engine that stops") {
        const DeckInfo deck = playing_deck(kStart, 1.5);
        CHECK(position(deck, 0.249).position == Catch::Approx(kStart + (1.5 * kRate * 0.249)));
        CHECK_FALSE(position(deck, 0.249).limited);
        for (const double later : {0.251, 1.0, 1'000.0, 1e6}) {
            CAPTURE(later);
            CHECK(position(deck, later).position == Catch::Approx(kStart + (1.5 * kRate * 0.250)));
            CHECK(position(deck, later).limited);
        }
        CHECK(position(deck, -10.0).position == Catch::Approx(kStart - (1.5 * kRate * 0.250)));
    }

    SECTION("the ends of what's decoded") {
        DeckInfo deck = playing_deck(1'000.0);
        deck.frames_ready = 2'000;
        deck.complete = false;
        CHECK(position(deck, 0.2) == Audible{.position = 2'000.0, .limited = true});
        CHECK(position(deck, -0.2) == Audible{.position = 0.0, .limited = true});
        deck.rate = -1.0;
        CHECK(position(deck, 0.2) == Audible{.position = 0.0, .limited = true});
    }

    SECTION("standing still") {
        DeckInfo paused = playing_deck(kStart);
        paused.playing = false;
        DeckInfo waiting = playing_deck(kStart);
        waiting.waiting = true;
        for (const double shown : {-1.0, 0.0, 0.1, 100.0}) {
            CAPTURE(shown);
            CHECK(position(paused, shown).position == kStart);
            CHECK(position(waiting, shown).position == kStart);
        }
    }

    SECTION("nothing to draw") {
        DeckInfo deck = playing_deck(kStart);
        deck.loaded = false;
        CHECK_FALSE(audible(deck, at(0.0)).has_value());
        for (const bool playing : {true, false}) {
            CAPTURE(playing);
            for (const double bad : {kNaN, kInf, -kInf}) {
                CAPTURE(bad);
                deck = playing_deck(bad);
                deck.playing = playing;
                CHECK_FALSE(audible(deck, at(0.0)).has_value());
                deck = playing_deck(kStart, bad);
                deck.playing = playing;
                CHECK_FALSE(audible(deck, at(0.0)).has_value());
            }
            for (const double rate : {4.1, -4.1, 1e300}) {
                CAPTURE(rate);
                deck = playing_deck(kStart, rate);
                deck.playing = playing;
                CHECK_FALSE(audible(deck, at(0.0)).has_value());
            }
            for (const std::uint64_t rate :
                 {std::uint64_t{0}, std::uint64_t{384'001}, ~std::uint64_t{0}}) {
                CAPTURE(rate);
                deck = playing_deck(kStart, 1.0, rate);
                deck.playing = playing;
                CHECK_FALSE(audible(deck, at(0.0)).has_value());
            }
        }
        // Finite, whatever it is.
        deck = playing_deck(1e300);
        CHECK(position(deck, 0.0) == Audible{.position = 26'460'000.0, .limited = true});
        deck = playing_deck(kStart);
        deck.host_time = std::chrono::steady_clock::time_point::min();
        CHECK(std::isfinite(position(deck, 0.0).position));
        deck.host_time = std::chrono::steady_clock::time_point::max();
        CHECK(std::isfinite(position(deck, 0.0).position));
    }
}

TEST_CASE("Playhead: smooth and right", "[model]") {
    SECTION("while it plays") {
        for (const double hz : {60.0, 120.0}) {
            for (const double rate : {1.0, 1.06, -1.0}) {
                for (const unsigned seed : {1U, 2U, 3U}) {
                    CAPTURE(hz, rate, seed);
                    Machine machine{{.hz = hz, .rate = rate, .start_s = 100.0, .seed = seed}};
                    Playhead playhead;
                    double worst_step_ms = 0.0;
                    double worst_error_ms = 0.0;
                    double before = 0.0;
                    // Its first second is for settling.
                    for (int frame = 0; frame < static_cast<int>(20.0 * hz); ++frame) {
                        const auto shown = machine.next_frame();
                        const double position = drawn(playhead.advance(machine.deck(), shown));
                        if (frame > static_cast<int>(hz)) {
                            const double per_ms = 44.1 * std::abs(rate);
                            const double even = 44'100.0 * rate / hz;
                            worst_step_ms = std::max(worst_step_ms,
                                                     std::abs(position - before - even) / per_ms);
                            worst_error_ms = std::max(
                                worst_error_ms, std::abs(position - machine.truth()) / per_ms);
                        }
                        before = position;
                    }
                    CHECK(worst_step_ms <= 0.5);
                    CHECK(worst_error_ms <= 4.0);
                }
            }
        }
    }

    SECTION("when it starts") {
        // Below, near, and beyond the display's own delay.
        for (const double latency_s : {0.002, 0.030, 0.060, 0.150}) {
            CAPTURE(latency_s);
            Machine machine{{.latency_s = latency_s}};
            Playhead playhead;
            DeckInfo paused = playing_deck(10.0 * 44'100.0);
            paused.playing = false;
            const double start = drawn(playhead.advance(paused, at(-0.5)));
            CHECK(start == 10.0 * 44'100.0);
            double before = start;
            for (int frame = 0; frame < 60; ++frame) {
                const auto shown = machine.next_frame();
                const double position = drawn(playhead.advance(machine.deck(), shown));
                CAPTURE(frame, position, before);
                REQUIRE(position >= before);
                before = position;
            }
            CHECK(std::abs(before - machine.truth()) <= 4.0 * 44.1);
        }
    }

    SECTION("a seek") {
        for (const double seconds : {30.0, -5.0, 0.2, -0.2}) {
            CAPTURE(seconds);
            Machine machine{{}};
            Playhead playhead;
            for (int frame = 0; frame < 120; ++frame) {
                const auto shown = machine.next_frame();
                static_cast<void>(playhead.advance(machine.deck(), shown));
            }
            machine.seek(seconds);
            const auto shown = machine.next_frame();
            const double position = drawn(playhead.advance(machine.deck(), shown));
            // As far off as a block's stamp and a late frame are.
            CHECK(std::abs(position - machine.truth()) <= 6.0 * 44.1);
        }
    }

    SECTION("a pause, and another track") {
        Machine machine{{}};
        Playhead playhead;
        for (int frame = 0; frame < 30; ++frame) {
            const auto shown = machine.next_frame();
            static_cast<void>(playhead.advance(machine.deck(), shown));
        }
        DeckInfo deck = machine.deck();
        deck.playing = false;
        CHECK(playhead.advance(deck, machine.next_frame()) == deck.position);
        deck.playing = true;
        deck.track_id = 2;
        deck.position = 0.0;
        deck.host_time = at(5.0);
        deck.output_latency = {};
        CHECK(playhead.advance(deck, at(5.1)) == Catch::Approx(4'410.0));
        deck.loaded = false;
        CHECK_FALSE(playhead.advance(deck, at(5.2)).has_value());
    }

    SECTION("an engine that dies") {
        Machine machine{{}};
        Playhead playhead;
        double before = 0.0;
        for (int frame = 0; frame < 120; ++frame) {
            const auto shown = machine.next_frame();
            before = drawn(playhead.advance(machine.deck(), shown));
        }
        machine.die();
        const DeckInfo last = machine.deck();
        std::vector<double> after;
        for (int frame = 0; frame < 120; ++frame) {
            const auto shown = machine.next_frame();
            const double position = drawn(playhead.advance(last, shown));
            REQUIRE(position >= before);
            before = position;
            after.push_back(position);
        }
        CHECK(after.back() == Catch::Approx(last.position + (0.250 * 44'100.0)));
        CHECK(after.at(60) == after.back());
    }

    SECTION("a refresh rate that isn't known") {
        FrameClock clock;
        CHECK(clock.next(at(1.0), 0ns, 30ms) == at(1.0) + 30ms);
        CHECK(clock.next(at(1.021), 0ns, 30ms) == at(1.021) + 30ms);
    }
}

TEST_CASE("Playhead: decks in time", "[model]") {
    constexpr double kWidth = 1'920.0;
    constexpr int kSpan = 8;
    // Deck 2 is at another sample rate, and is sped up to deck 1's tempo. Each
    // starts on a beat.
    const TrackWaveform first = make_waveform(make_analysis(26'460'000, 44'100, 126.0), 44'100);
    const TrackWaveform second = make_waveform(make_analysis(28'800'000, 48'000, 124.0), 48'000);
    const double matched = 126.0 / 124.0;

    for (const double hz : {60.0, 120.0}) {
        CAPTURE(hz);
        Machine one{{.hz = hz, .start_s = 64.0 * 60.0 / 126.0}};
        Machine two{
            {.hz = hz, .rate = matched, .sample_rate = 48'000.0, .start_s = 128.0 * 60.0 / 124.0}};
        Playhead one_head;
        Playhead two_head;
        double worst = 0.0;
        for (int frame = 0; frame < static_cast<int>(20.0 * hz); ++frame) {
            const auto shown = one.next_frame();
            REQUIRE(two.next_frame() == shown);
            const RowView above =
                row_view(one.deck(), one_head.advance(one.deck(), shown), &first, kSpan, kWidth);
            const RowView below =
                row_view(two.deck(), two_head.advance(two.deck(), shown), &second, kSpan, kWidth);
            const std::vector<double> lines = grid_lines(above, kWidth);
            // 8 s at 126 BPM.
            REQUIRE(lines.size() >= 16);
            for (const double line : lines) {
                const double n = std::round((line - below.first_line) / below.line_spacing);
                worst =
                    std::max(worst, std::abs(below.first_line + (n * below.line_spacing) - line));
            }
        }
        CHECK(worst <= 0.1);
    }
}
