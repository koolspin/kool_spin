// SPDX-License-Identifier: GPL-3.0-or-later
// What next_event() hands out, and what it leaves to the calls that wait
// (specs/ui-process/spec.md requirement 22).

#include "event_queue.h"

#include <ks/ipc/messages.h>

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <utility>

namespace {

namespace msg = ks::ipc::msg;
using ks::client::EventQueue;
using ks::ipc::Message;

template <typename Body>
Message message(std::uint32_t id, Body body) {
    return Message{.request_id = id, .body = std::move(body)};
}

bool offered(EventQueue& queue, Message message) {
    return queue.offer(message);
}

} // namespace

TEST_CASE("Event queue: nothing for a session that never asks", "[client]") {
    // ks-play and ks-library: a Ping is ignored, as it was before.
    EventQueue queue;
    Message ping = message(3, msg::Ping{});
    CHECK_FALSE(queue.offer(ping));
    CHECK(ping == message(3, msg::Ping{}));
    CHECK_FALSE(queue.take().has_value());

    queue.enable();
    CHECK(queue.offer(ping));
    CHECK(queue.take() == message(3, msg::Ping{}));
    CHECK_FALSE(queue.take().has_value());
}

TEST_CASE("Event queue: answers, each once", "[client]") {
    EventQueue queue;
    queue.sent(5);
    queue.sent(6);
    queue.sent(7);
    queue.forget(7);
    CHECK(offered(queue, message(6, msg::Done{})));
    CHECK_FALSE(offered(queue, message(6, msg::Done{})));
    CHECK_FALSE(offered(queue, message(7, msg::Done{})));
    // Another call's.
    CHECK_FALSE(offered(queue, message(8, msg::Done{})));
    CHECK(
        offered(queue, message(5, msg::Error{.code = ks::ipc::ErrorCode::Refused, .text = "no"})));
    CHECK(queue.take().value_or(Message{}).request_id == 6);
    CHECK(queue.take().value_or(Message{}).request_id == 5);
    CHECK_FALSE(queue.take().has_value());
}

TEST_CASE("Event queue: the supervisor's own IDs don't answer ours", "[client]") {
    EventQueue queue;
    queue.sent(5);
    CHECK(offered(queue, message(5, msg::Ping{})));
    CHECK(offered(queue, message(5, msg::ShowUi{})));
    CHECK(offered(queue, message(5, msg::Stop{})));
    // It still waits for its answer.
    CHECK(offered(queue, message(5, msg::DeckFiles{})));
    CHECK_FALSE(offered(queue, message(5, msg::DeckFiles{})));
    // A change comes with ID 0.
    CHECK(offered(queue, message(0, msg::DeckFiles{})));
}

TEST_CASE("Event queue: DecodeEnded only for a UI", "[client]") {
    const msg::DecodeEnded ended{
        .track_id = 1, .frames = 2, .status = ks::ipc::TrackStatus::Complete};
    EventQueue queue;
    queue.enable();
    CHECK_FALSE(offered(queue, message(0, ended)));
    queue.take_decode_ended();
    CHECK(offered(queue, message(0, ended)));
    queue.sent(4);
    queue.clear();
    CHECK_FALSE(queue.take().has_value());
    CHECK_FALSE(offered(queue, message(4, msg::Done{})));
}
