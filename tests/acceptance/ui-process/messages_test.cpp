// SPDX-License-Identifier: GPL-3.0-or-later
// Acceptance tests for specs/ui-process/spec.md: the message types it adds
// (requirement 1).

#include <ks/ipc/messages.h>

#include <ks/ipc/frame.h>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <limits>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using ks::ipc::decode;
using ks::ipc::encode;
using ks::ipc::Frame;
using ks::ipc::Message;
using ks::ipc::MessageError;
using ks::ipc::MessageType;
namespace msg = ks::ipc::msg;

Frame frame(MessageType type, std::uint32_t request_id, std::vector<std::byte> body = {},
            std::uint8_t descriptors = 0) {
    return Frame{.type = static_cast<std::uint16_t>(type),
                 .request_id = request_id,
                 .descriptor_count = descriptors,
                 .body = std::move(body)};
}

/// Appends `value` to `body`, little-endian, in `size` bytes.
void append(std::vector<std::byte>& body, std::uint64_t value, std::size_t size) {
    for (std::size_t i = 0; i < size; ++i) {
        body.push_back(static_cast<std::byte>(value & 0xFFU));
        value >>= 8U;
    }
}

void append_text(std::vector<std::byte>& body, std::string_view text) {
    append(body, text.size(), 4);
    for (const char c : text) {
        body.push_back(static_cast<std::byte>(c));
    }
}

/// A ShowUi's body, written out by hand.
std::vector<std::byte> show_body(std::string_view token) {
    std::vector<std::byte> body;
    append_text(body, token);
    return body;
}

using Deck = std::pair<std::uint64_t, std::string>;

/// A DeckFiles's body, written out by hand.
std::vector<std::byte> files_body(const std::array<Deck, 4>& decks) {
    std::vector<std::byte> body;
    for (const auto& [track_id, path] : decks) {
        append(body, track_id, 8);
        append_text(body, path);
    }
    return body;
}

/// A DeckFiles's body with `deck` on the third deck, and the others empty.
std::vector<std::byte> third(Deck deck) {
    return files_body({Deck{0, ""}, Deck{0, ""}, std::move(deck), Deck{0, ""}});
}

} // namespace

TEST_CASE("UI messages: round trips and refusals", "[messages]") {
    SECTION("the numbers") {
        CHECK(static_cast<int>(MessageType::AttachUi) == 36);
        CHECK(static_cast<int>(MessageType::UiAttached) == 37);
        CHECK(static_cast<int>(MessageType::ShowUi) == 38);
        CHECK(static_cast<int>(MessageType::UiShown) == 39);
        CHECK(static_cast<int>(MessageType::WatchDecks) == 40);
        CHECK(static_cast<int>(MessageType::DeckFiles) == 41);
    }

    SECTION("round trips") {
        const std::string longest = "/" + std::string(4'095, 'a');
        msg::DeckFiles full;
        for (std::uint64_t id = 1; auto& deck : full.decks) {
            deck = {.track_id = id++, .path = longest};
        }
        msg::DeckFiles one;
        one.decks[3] = {.track_id = std::numeric_limits<std::uint64_t>::max(),
                        .path = "/m\u00fasica/\u97f3.wav"};
        const std::vector<Message> messages{
            {.request_id = 1, .body = msg::AttachUi{}},
            {.request_id = 1, .body = msg::UiAttached{}},
            {.request_id = 2, .body = msg::ShowUi{}},
            {.request_id = 2, .body = msg::ShowUi{.token = std::string(256, 't')}},
            {.request_id = 2, .body = msg::UiShown{}},
            {.request_id = 3, .body = msg::WatchDecks{}},
            {.request_id = 3, .body = msg::DeckFiles{}},
            {.request_id = 0, .body = one},
            {.request_id = 0, .body = full},
        };
        for (std::size_t i = 0; i < messages.size(); ++i) {
            CAPTURE(i);
            const std::expected<Frame, MessageError> encoded = encode(messages[i]);
            REQUIRE(encoded.has_value());
            const std::expected<Message, MessageError> decoded = decode(*encoded);
            REQUIRE(decoded.has_value());
            CHECK(*decoded == messages[i]);
        }
    }

    SECTION("the frames, as requirement 1 lays them out") {
        const auto show = encode(Message{.request_id = 9, .body = msg::ShowUi{.token = "abc"}});
        REQUIRE(show.has_value());
        CHECK(*show == frame(MessageType::ShowUi, 9, show_body("abc")));

        msg::DeckFiles files;
        files.decks[2] = {.track_id = 0x1'0000'0002, .path = "/a.wav"};
        const auto encoded = encode(Message{.request_id = 0, .body = files});
        REQUIRE(encoded.has_value());
        CHECK(*encoded == frame(MessageType::DeckFiles, 0, third({0x1'0000'0002, "/a.wav"})));
    }

    SECTION("what's refused") {
        struct Case {
            const char* name;
            Frame frame;
            MessageError error;
        };
        std::vector<std::byte> cut = third({1, "/a.wav"});
        cut.pop_back();
        std::vector<std::byte> trailing = third({1, "/a.wav"});
        trailing.push_back(std::byte{0});
        const std::vector<Case> cases{
            {"a token of 257 bytes",
             frame(MessageType::ShowUi, 1, show_body(std::string(257, 't'))),
             MessageError::BadField},
            {"a token that isn't UTF-8", frame(MessageType::ShowUi, 1, show_body("\xFF")),
             MessageError::BadField},
            {"a path without a track", frame(MessageType::DeckFiles, 0, third({0, "/a.wav"})),
             MessageError::BadField},
            {"a track without a path", frame(MessageType::DeckFiles, 0, third({1, ""})),
             MessageError::BadField},
            {"a relative path", frame(MessageType::DeckFiles, 0, third({1, "a.wav"})),
             MessageError::BadField},
            {"a path that's too long",
             frame(MessageType::DeckFiles, 0, third({1, "/" + std::string(4'096, 'a')})),
             MessageError::BadField},
            {"a DeckFiles cut short", frame(MessageType::DeckFiles, 0, cut),
             MessageError::ShortBody},
            {"a DeckFiles with more after it", frame(MessageType::DeckFiles, 0, trailing),
             MessageError::LongBody},
            {"an AttachUi with a body", frame(MessageType::AttachUi, 1, {std::byte{0}}),
             MessageError::LongBody},
            {"an AttachUi with ID 0", frame(MessageType::AttachUi, 0),
             MessageError::WrongRequestId},
            {"a UiAttached with ID 0", frame(MessageType::UiAttached, 0),
             MessageError::WrongRequestId},
            {"a ShowUi with ID 0", frame(MessageType::ShowUi, 0, show_body("")),
             MessageError::WrongRequestId},
            {"a UiShown with ID 0", frame(MessageType::UiShown, 0), MessageError::WrongRequestId},
            {"a WatchDecks with ID 0", frame(MessageType::WatchDecks, 0),
             MessageError::WrongRequestId},
            {"a WatchDecks with a descriptor", frame(MessageType::WatchDecks, 1, {}, 1),
             MessageError::WrongFdCount},
        };
        for (const Case& refused : cases) {
            CAPTURE(refused.name);
            const std::expected<Message, MessageError> decoded = decode(refused.frame);
            REQUIRE_FALSE(decoded.has_value());
            CHECK(decoded.error() == refused.error);
        }

        // And the same, on the way out.
        msg::DeckFiles pathless;
        pathless.decks[0].track_id = 1;
        CHECK(encode(Message{.request_id = 0, .body = pathless}) ==
              std::unexpected{MessageError::BadField});
        msg::DeckFiles trackless;
        trackless.decks[0].path = "/a.wav";
        CHECK(encode(Message{.request_id = 0, .body = trackless}) ==
              std::unexpected{MessageError::BadField});
        CHECK(encode(Message{.request_id = 1, .body = msg::ShowUi{std::string(257, 't')}}) ==
              std::unexpected{MessageError::BadField});
    }
}
