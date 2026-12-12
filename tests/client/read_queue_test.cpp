// SPDX-License-Identifier: GPL-3.0-or-later
// The ReadFiles a session has sent, and the answers it keeps
// (specs/library-jobs/spec.md requirement 16).

#include "read_queue.h"

#include <ks/client/session.h>
#include <ks/ipc/messages.h>

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <utility>

namespace {

namespace msg = ks::ipc::msg;
using ks::client::ReadAnswer;
using ks::client::ReadQueue;
using ks::ipc::ErrorCode;
using ks::ipc::Message;

Message read_message(std::uint32_t id, const std::string& title) {
    msg::FileRead read;
    read.tags.front() = title;
    return Message{.request_id = id, .body = read};
}

Message error_message(std::uint32_t id) {
    return Message{.request_id = id,
                   .body = msg::Error{.code = ErrorCode::Refused, .text = "refused"}};
}

/// The next answer, which must be there.
ReadAnswer taken(ReadQueue& queue) {
    std::optional<ReadAnswer> answer = queue.take();
    REQUIRE(answer.has_value());
    return std::move(answer).value_or(ReadAnswer{});
}

} // namespace

TEST_CASE("Read queue: answers in the order they arrive", "[client]") {
    ReadQueue queue;
    CHECK_FALSE(queue.owed());
    CHECK_FALSE(queue.take().has_value());
    for (const std::uint32_t id : {5U, 6U, 7U}) {
        queue.sent(id);
    }
    Message second = read_message(6, "six");
    CHECK(queue.offer(second));
    Message refused = error_message(5);
    CHECK(queue.offer(refused));
    CHECK(queue.owed());

    const ReadAnswer first = taken(queue);
    CHECK(first.request_id == 6);
    REQUIRE(first.result.has_value());
    CHECK(first.result->tags.front() == "six");
    const ReadAnswer next = taken(queue);
    CHECK(next.request_id == 5);
    REQUIRE_FALSE(next.result.has_value());
    CHECK(next.result.error().code == ErrorCode::Refused);
    CHECK_FALSE(queue.take().has_value());
    CHECK(queue.owed());
}

TEST_CASE("Read queue: only what was asked for and once", "[client]") {
    ReadQueue queue;
    queue.sent(5);
    Message other = read_message(4, "other");
    CHECK_FALSE(queue.offer(other));
    Message pong{.request_id = 5, .body = msg::Pong{}};
    CHECK_FALSE(queue.offer(pong));
    Message answer = read_message(5, "five");
    CHECK(queue.offer(answer));
    CHECK_FALSE(queue.owed());
    Message again = read_message(5, "again");
    CHECK_FALSE(queue.offer(again));

    queue.sent(6);
    queue.clear();
    CHECK_FALSE(queue.owed());
    CHECK_FALSE(queue.take().has_value());
}
