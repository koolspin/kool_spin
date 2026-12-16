// SPDX-License-Identifier: GPL-3.0-or-later
// Acceptance tests for specs/read-job/spec.md: the message types it adds
// (requirement 13).

#include <ks/ipc/messages.h>

#include <ks/ipc/frame.h>
#include <ks/ipc/track_segment.h>

#include <catch2/catch_test_macros.hpp>

#include <cstddef>
#include <cstdint>
#include <expected>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using ks::ipc::decode;
using ks::ipc::encode;
using ks::ipc::Frame;
using ks::ipc::kMaxBodySize;
using ks::ipc::kMaxCodecNameSize;
using ks::ipc::kMaxCommentSize;
using ks::ipc::kMaxProbedChannels;
using ks::ipc::kMaxReadFrames;
using ks::ipc::kMaxTagSize;
using ks::ipc::kMaxTrackRate;
using ks::ipc::kMinTrackRate;
using ks::ipc::kTagFieldCount;
using ks::ipc::Message;
using ks::ipc::MessageError;
using ks::ipc::MessageType;
using ks::ipc::TagField;
namespace msg = ks::ipc::msg;

/// Appends `value` to `body`, little-endian, in `size` bytes.
void append(std::vector<std::byte>& body, std::uint64_t value, std::size_t size) {
    for (std::size_t i = 0; i < size; ++i) {
        body.push_back(static_cast<std::byte>(value & 0xFFU));
        value >>= 8U;
    }
}

/// Appends `text` as the protocol's text: a 32-bit length, then the bytes.
void append_text(std::vector<std::byte>& body, std::string_view text) {
    append(body, text.size(), 4);
    for (const char c : text) {
        body.push_back(static_cast<std::byte>(c));
    }
}

/// The fields of a FileRead, as a test writes them out by hand.
struct Fields {
    std::uint64_t hash_low = 0x0123'4567'89AB'CDEFULL;
    std::uint64_t hash_high = 0xFEDC'BA98'7654'3210ULL;
    std::uint64_t hash_version = 1;
    std::uint64_t sample_rate = 44'100;
    std::uint64_t channels = 2;
    std::uint64_t frames = 44'100;
    std::string codec = "flac";
    std::vector<std::string> tags = std::vector<std::string>(kTagFieldCount);
};

/// A FileRead's body, written out by hand (requirement 13).
std::vector<std::byte> file_read_body(const Fields& fields) {
    std::vector<std::byte> body;
    append(body, fields.hash_low, 8);
    append(body, fields.hash_high, 8);
    append(body, fields.hash_version, 4);
    append(body, fields.sample_rate, 4);
    append(body, fields.channels, 4);
    append(body, fields.frames, 8);
    append_text(body, fields.codec);
    for (const std::string& tag : fields.tags) {
        append_text(body, tag);
    }
    return body;
}

Frame frame(MessageType type, std::uint32_t request_id, std::vector<std::byte> body,
            std::uint8_t descriptors = 0) {
    return Frame{.type = static_cast<std::uint16_t>(type),
                 .request_id = request_id,
                 .descriptor_count = descriptors,
                 .body = std::move(body)};
}

/// The error decoding a FileRead with `fields` gives, or nothing if it
/// decodes.
std::optional<MessageError> file_read_error(const Fields& fields) {
    const std::expected<Message, MessageError> message =
        decode(frame(MessageType::FileRead, 7, file_read_body(fields)));
    if (message) {
        return std::nullopt;
    }
    return message.error();
}

/// A FileRead with every tag at its limit, in 2-byte characters.
msg::FileRead largest_file_read() {
    msg::FileRead read{.hash_low = 0x0123'4567'89AB'CDEFULL,
                       .hash_high = 0xFEDC'BA98'7654'3210ULL,
                       .hash_version = 1,
                       .sample_rate = 44'100,
                       .channels = 2,
                       .frames = kMaxReadFrames,
                       .codec = std::string(kMaxCodecNameSize, 'c'),
                       .tags = {}};
    for (std::size_t i = 0; i < kTagFieldCount; ++i) {
        const std::size_t limit = ks::ipc::max_tag_size(static_cast<TagField>(i));
        std::string text;
        while (text.size() + 2 <= limit) {
            text += "é";
        }
        text.resize(limit, 'x');
        read.tags.at(i) = text;
    }
    return read;
}

} // namespace

TEST_CASE("Messages: reading a file", "[read-job][messages]") {
    SECTION("The numbers") {
        CHECK(static_cast<int>(MessageType::ReadFile) == 30);
        CHECK(static_cast<int>(MessageType::FileRead) == 31);
        CHECK(kMaxTagSize == 2'048);
        CHECK(kMaxCommentSize == 4'096);
        CHECK(kMaxReadFrames == std::uint64_t{1} << 40U);
        CHECK(kTagFieldCount == 14);
        CHECK(static_cast<int>(TagField::Title) == 0);
        CHECK(static_cast<int>(TagField::Comment) == 5);
        CHECK(static_cast<int>(TagField::Key) == 13);
        // A type that is never a MessageType is unknown: later steps take the
        // numbers after the last type, starting with
        // specs/analysis-job/spec.md's 32.
        CHECK(decode(frame(MessageType::ReadFile, 1, {}, 1)).has_value());
        Frame next = frame(MessageType::ReadFile, 1, {}, 0);
        next.type = 65'535;
        CHECK(decode(next).error() == MessageError::UnknownType);
    }

    SECTION("ReadFile round-trips") {
        const Message message{.request_id = 5, .body = msg::ReadFile{}};
        const std::expected<Frame, MessageError> encoded = encode(message);
        REQUIRE(encoded.has_value());
        CHECK(encoded->type == 30);
        CHECK(encoded->descriptor_count == 1);
        CHECK(encoded->body.empty());
        CHECK(decode(*encoded) == message);
        // A request: never with ID 0, and always with its file.
        CHECK(encode(Message{.request_id = 0, .body = msg::ReadFile{}}).error() ==
              MessageError::WrongRequestId);
        CHECK(decode(frame(MessageType::ReadFile, 0, {}, 1)).error() ==
              MessageError::WrongRequestId);
        CHECK(decode(frame(MessageType::ReadFile, 5, {}, 0)).error() == MessageError::WrongFdCount);
        CHECK(decode(frame(MessageType::ReadFile, 5, {std::byte{0}}, 1)).error() ==
              MessageError::LongBody);
    }

    SECTION("FileRead round-trips, every tag at its limit") {
        const msg::FileRead read = largest_file_read();
        const Message message{.request_id = 5, .body = read};
        const std::expected<Frame, MessageError> encoded = encode(message);
        REQUIRE(encoded.has_value());
        CHECK(encoded->type == 31);
        CHECK(encoded->descriptor_count == 0);
        CHECK(encoded->body.size() < 32 * 1'024);
        CHECK(encoded->body.size() <= kMaxBodySize);
        CHECK(decode(*encoded) == message);

        // The body, field by field, as requirement 13 lays it out.
        Fields fields;
        fields.frames = kMaxReadFrames;
        fields.codec = read.codec;
        fields.tags.assign(read.tags.begin(), read.tags.end());
        CHECK(encoded->body == file_read_body(fields));

        // A reply: never with ID 0, and with no descriptors.
        CHECK(encode(Message{.request_id = 0, .body = read}).error() ==
              MessageError::WrongRequestId);
        CHECK(decode(frame(MessageType::FileRead, 5, file_read_body(fields), 1)).error() ==
              MessageError::WrongFdCount);
    }

    SECTION("Empty tags round-trip") {
        const Message message{.request_id = 9,
                              .body = msg::FileRead{.hash_low = 1,
                                                    .hash_high = 2,
                                                    .hash_version = 1,
                                                    .sample_rate = kMinTrackRate,
                                                    .channels = 1,
                                                    .frames = 0,
                                                    .codec = "mp3",
                                                    .tags = {}}};
        const std::expected<Frame, MessageError> encoded = encode(message);
        REQUIRE(encoded.has_value());
        CHECK(decode(*encoded) == message);
    }

    SECTION("Values refused") {
        CHECK(!file_read_error(Fields{}).has_value());

        const auto with = [](auto change) {
            Fields fields;
            change(fields);
            return file_read_error(fields);
        };
        CHECK(with([](Fields& f) { f.hash_version = 0; }) == MessageError::BadField);
        CHECK(with([](Fields& f) { f.sample_rate = kMinTrackRate - 1; }) == MessageError::BadField);
        CHECK(with([](Fields& f) { f.sample_rate = kMaxTrackRate + 1; }) == MessageError::BadField);
        CHECK(!with([](Fields& f) { f.sample_rate = kMaxTrackRate; }).has_value());
        CHECK(with([](Fields& f) { f.channels = 0; }) == MessageError::BadField);
        CHECK(with([](Fields& f) { f.channels = kMaxProbedChannels + 1; }) ==
              MessageError::BadField);
        CHECK(!with([](Fields& f) { f.channels = kMaxProbedChannels; }).has_value());
        CHECK(with([](Fields& f) { f.frames = kMaxReadFrames + 1; }) == MessageError::BadField);
        CHECK(!with([](Fields& f) { f.frames = kMaxReadFrames; }).has_value());
        CHECK(with([](Fields& f) { f.codec.clear(); }) == MessageError::BadField);
        CHECK(with([](Fields& f) { f.codec = std::string(kMaxCodecNameSize + 1, 'c'); }) ==
              MessageError::BadField);
        CHECK(with([](Fields& f) { f.codec = std::string{"fl\0ac", 5}; }) ==
              MessageError::BadField);
        for (std::size_t i = 0; i < kTagFieldCount; ++i) {
            CAPTURE(i);
            const std::size_t limit = ks::ipc::max_tag_size(static_cast<TagField>(i));
            CHECK(!with([&](Fields& f) { f.tags.at(i) = std::string(limit, 't'); }).has_value());
            CHECK(with([&](Fields& f) { f.tags.at(i) = std::string(limit + 1, 't'); }) ==
                  MessageError::BadField);
            CHECK(with([&](Fields& f) { f.tags.at(i) = "\xC3"; }) == MessageError::BadField);
            CHECK(with([&](Fields& f) { f.tags.at(i) = std::string{"a\0b", 3}; }) ==
                  MessageError::BadField);
        }

        // Too short and too long.
        std::vector<std::byte> body = file_read_body(Fields{});
        body.pop_back();
        CHECK(decode(frame(MessageType::FileRead, 7, body)).error() == MessageError::ShortBody);
        body = file_read_body(Fields{});
        body.push_back(std::byte{0});
        CHECK(decode(frame(MessageType::FileRead, 7, body)).error() == MessageError::LongBody);

        // encode() refuses what decode() refuses.
        msg::FileRead read = largest_file_read();
        read.hash_version = 0;
        CHECK(encode(Message{.request_id = 1, .body = read}).error() == MessageError::BadField);
        read = largest_file_read();
        read.tags.at(0) += "x";
        CHECK(encode(Message{.request_id = 1, .body = read}).error() == MessageError::BadField);
    }
}
