// SPDX-License-Identifier: GPL-3.0-or-later
#include <ks/ipc/messages.h>

#include <ks/ipc/analysis_segment.h>
#include <ks/ipc/frame.h>
#include <ks/ipc/state.h>
#include <ks/ipc/track_segment.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace ks::ipc {

namespace {

/// What a message type's request ID must be (requirement 20).
enum class RequestRule : std::uint8_t {
    NonZero, ///< A request, or a reply carrying its request's ID.
    Any,     ///< An answer to a request, or 0.
    Zero,    ///< A notification.
};

/// A message type's fixed rules.
struct TypeRules {
    std::uint8_t descriptors;
    RequestRule request;
};

/// The rules for `type`, or nothing if it isn't a MessageType.
std::optional<TypeRules> rules_for(std::uint16_t type) noexcept {
    switch (type) {
    case static_cast<std::uint16_t>(MessageType::Ping):
    case static_cast<std::uint16_t>(MessageType::Pong):
    case static_cast<std::uint16_t>(MessageType::Hello):
    case static_cast<std::uint16_t>(MessageType::Stop):
    case static_cast<std::uint16_t>(MessageType::Done):
    case static_cast<std::uint16_t>(MessageType::OpenRing):
    case static_cast<std::uint16_t>(MessageType::OpenRecording):
    case static_cast<std::uint16_t>(MessageType::Attached):
    case static_cast<std::uint16_t>(MessageType::Detach):
    case static_cast<std::uint16_t>(MessageType::Detached):
    case static_cast<std::uint16_t>(MessageType::Probed):
    case static_cast<std::uint16_t>(MessageType::Decoded):
    case static_cast<std::uint16_t>(MessageType::LoadFile):
    case static_cast<std::uint16_t>(MessageType::FileLoaded):
    case static_cast<std::uint16_t>(MessageType::TrackLoaded):
    case static_cast<std::uint16_t>(MessageType::UnloadDeck):
    case static_cast<std::uint16_t>(MessageType::DeckUnloaded):
    case static_cast<std::uint16_t>(MessageType::FileRead):
    case static_cast<std::uint16_t>(MessageType::Analyzed):
    case static_cast<std::uint16_t>(MessageType::AttachUi):
    case static_cast<std::uint16_t>(MessageType::UiAttached):
    case static_cast<std::uint16_t>(MessageType::ShowUi):
    case static_cast<std::uint16_t>(MessageType::UiShown):
    case static_cast<std::uint16_t>(MessageType::WatchDecks):
        return TypeRules{.descriptors = 0, .request = RequestRule::NonZero};
    case static_cast<std::uint16_t>(MessageType::Welcome):
    case static_cast<std::uint16_t>(MessageType::RingOpened):
    case static_cast<std::uint16_t>(MessageType::RecordingOpened):
    case static_cast<std::uint16_t>(MessageType::Attach):
    case static_cast<std::uint16_t>(MessageType::Probe):
    case static_cast<std::uint16_t>(MessageType::Decode):
    case static_cast<std::uint16_t>(MessageType::LoadTrack):
    case static_cast<std::uint16_t>(MessageType::ReadFile):
    case static_cast<std::uint16_t>(MessageType::AnalyzeFile):
    case static_cast<std::uint16_t>(MessageType::FileAnalyzed):
        return TypeRules{.descriptors = 1, .request = RequestRule::NonZero};
    case static_cast<std::uint16_t>(MessageType::Analyze):
        return TypeRules{.descriptors = 2, .request = RequestRule::NonZero};
    case static_cast<std::uint16_t>(MessageType::Error):
    case static_cast<std::uint16_t>(MessageType::DeckFiles):
        return TypeRules{.descriptors = 0, .request = RequestRule::Any};
    case static_cast<std::uint16_t>(MessageType::Ready):
    case static_cast<std::uint16_t>(MessageType::TrackReleased):
    case static_cast<std::uint16_t>(MessageType::DecodeEnded):
    case static_cast<std::uint16_t>(MessageType::KeepAwake):
        return TypeRules{.descriptors = 0, .request = RequestRule::Zero};
    default:
        return std::nullopt;
    }
}

/// The length of the UTF-8 sequence that starts with `lead`, and the bits of
/// the code point it carries, or a length of 0 if `lead` can't start one.
struct Lead {
    std::size_t length;
    std::uint32_t bits;
};

Lead lead_of(std::uint32_t lead) noexcept {
    if ((lead & 0xE0U) == 0xC0U) {
        return {.length = 2, .bits = lead & 0x1FU};
    }
    if ((lead & 0xF0U) == 0xE0U) {
        return {.length = 3, .bits = lead & 0x0FU};
    }
    if ((lead & 0xF8U) == 0xF0U) {
        return {.length = 4, .bits = lead & 0x07U};
    }
    return {.length = 0, .bits = 0};
}

/// True if `text` is UTF-8 with no NUL, overlong encodings, surrogates, or
/// code points above U+10FFFF (requirement 21).
bool valid_text(std::span<const std::byte> text) noexcept {
    // The smallest code point that needs a sequence of each length.
    constexpr std::array<std::uint32_t, 5> kSmallest{0, 0, 0x80, 0x800, 0x1'0000};
    std::size_t i = 0;
    while (i < text.size()) {
        const auto first = std::to_integer<std::uint32_t>(text[i]);
        if (first == 0) {
            return false;
        }
        if (first < 0x80U) {
            ++i;
            continue;
        }
        const Lead lead = lead_of(first);
        if (lead.length == 0 || text.size() - i < lead.length) {
            return false;
        }
        std::uint32_t code_point = lead.bits;
        for (const std::byte next : text.subspan(i + 1, lead.length - 1)) {
            const auto bits = std::to_integer<std::uint32_t>(next);
            if ((bits & 0xC0U) != 0x80U) {
                return false;
            }
            code_point = (code_point << 6U) | (bits & 0x3FU);
        }
        const bool surrogate = code_point >= 0xD800U && code_point <= 0xDFFFU;
        if (code_point < std::span{kSmallest}[lead.length] || code_point > 0x10'FFFFU ||
            surrogate) {
            return false;
        }
        i += lead.length;
    }
    return true;
}

/// Reads a body's fields in order. Running out is ShortBody.
class BodyReader {
public:
    explicit BodyReader(std::span<const std::byte> body) noexcept : rest_{body} {}

    /// The next `size`-byte little-endian integer (at most 4 bytes).
    std::expected<std::uint32_t, MessageError> integer(std::size_t size) noexcept {
        if (rest_.size() < size) {
            return std::unexpected{MessageError::ShortBody};
        }
        std::uint32_t value = 0;
        unsigned shift = 0;
        for (const std::byte byte : rest_.first(size)) {
            value |= std::to_integer<std::uint32_t>(byte) << shift;
            shift += 8U;
        }
        rest_ = rest_.subspan(size);
        return value;
    }

    /// The next 8-byte little-endian integer.
    std::expected<std::uint64_t, MessageError> integer64() noexcept {
        const std::expected<std::uint32_t, MessageError> low = integer(4);
        if (!low) {
            return std::unexpected{low.error()};
        }
        const std::expected<std::uint32_t, MessageError> high = integer(4);
        if (!high) {
            return std::unexpected{high.error()};
        }
        return (std::uint64_t{*high} << 32U) | *low;
    }

    /// The next text field, of at most `max_size` bytes.
    std::expected<std::string, MessageError> text(std::size_t max_size) {
        const std::expected<std::uint32_t, MessageError> size = integer(4);
        if (!size) {
            return std::unexpected{size.error()};
        }
        if (*size > max_size) {
            return std::unexpected{MessageError::BadField};
        }
        if (rest_.size() < *size) {
            return std::unexpected{MessageError::ShortBody};
        }
        const std::span<const std::byte> bytes = rest_.first(*size);
        if (!valid_text(bytes)) {
            return std::unexpected{MessageError::BadField};
        }
        rest_ = rest_.subspan(*size);
        std::string result(bytes.size(), '\0');
        std::ranges::transform(bytes, result.begin(),
                               [](std::byte byte) { return static_cast<char>(byte); });
        return result;
    }

    /// True once every byte has been read.
    [[nodiscard]] bool done() const noexcept { return rest_.empty(); }

private:
    std::span<const std::byte> rest_;
};

/// True if `name` is a valid Hello name: 1 to kMaxClientNameSize bytes of
/// text (specs/processes/spec.md requirement 6).
bool valid_name(std::span<const std::byte> name) noexcept {
    return !name.empty() && name.size() <= kMaxClientNameSize && valid_text(name);
}

/// Appends `value` little-endian, in `size` bytes.
void append_integer(std::vector<std::byte>& body, std::uint32_t value, std::size_t size) {
    for (std::size_t i = 0; i < size; ++i) {
        body.push_back(static_cast<std::byte>(value & 0xFFU));
        value >>= 8U;
    }
}

/// Appends `value` to `body`, little-endian, in 8 bytes.
void append_integer64(std::vector<std::byte>& body, std::uint64_t value) {
    append_integer(body, static_cast<std::uint32_t>(value & 0xFFFF'FFFFU), 4);
    append_integer(body, static_cast<std::uint32_t>(value >> 32U), 4);
}

/// True if `code` is an ErrorCode.
bool valid_code(std::uint32_t code) noexcept {
    return code == static_cast<std::uint32_t>(ErrorCode::BadMessage) ||
           code == static_cast<std::uint32_t>(ErrorCode::NotSupported) ||
           code == static_cast<std::uint32_t>(ErrorCode::Unavailable) ||
           code == static_cast<std::uint32_t>(ErrorCode::Refused);
}

/// True if a Probed's fields are in range (specs/decode-worker/spec.md
/// requirement 8).
bool valid_probed(const msg::Probed& probed) noexcept {
    return probed.sample_rate >= kMinTrackRate && probed.sample_rate <= kMaxTrackRate &&
           probed.channels >= 1 && probed.channels <= kMaxProbedChannels &&
           probed.estimated_frames <= kMaxTrackFrames;
}

/// True if a Decode's limit is in range.
bool valid_decode(const msg::Decode& decode) noexcept {
    return decode.max_frames >= 1 && decode.max_frames <= kMaxTrackFrames;
}

/// True if a Decoded's fields are in range: its status says how decoding
/// ended.
bool valid_decoded(const msg::Decoded& decoded) noexcept {
    return decoded.frames <= kMaxTrackFrames &&
           (decoded.status == TrackStatus::Complete || decoded.status == TrackStatus::Truncated ||
            decoded.status == TrackStatus::Failed);
}

/// True if `rate` is a rate a track can have.
bool valid_rate(std::uint32_t rate) noexcept {
    return rate >= kMinTrackRate && rate <= kMaxTrackRate;
}

/// True if `deck` is a deck's index (specs/track-loading/spec.md
/// requirement 1).
bool valid_deck(std::uint32_t deck) noexcept {
    return deck < kStateDecks;
}

/// True if `path` is a LoadFile's path: 1 to kMaxPathSize bytes of text,
/// starting with '/'.
bool valid_path(std::span<const std::byte> path) noexcept {
    return !path.empty() && path.size() <= kMaxPathSize && path.front() == std::byte{'/'} &&
           valid_text(path);
}

/// True if a deck's entry in a DeckFiles is a track and its path, or neither
/// (specs/ui-process/spec.md requirement 1).
bool valid_deck_file(const msg::DeckFile& file) noexcept {
    return file.track_id == 0 ? file.path.empty() : valid_path(std::as_bytes(std::span{file.path}));
}

/// True if a DecodeEnded's fields are in range.
bool valid_decode_ended(const msg::DecodeEnded& ended) noexcept {
    return ended.track_id != 0 && ended.frames <= kMaxTrackFrames &&
           (ended.status == TrackStatus::Complete || ended.status == TrackStatus::Truncated ||
            ended.status == TrackStatus::Failed);
}

/// True if a FileLoaded's fields are in range.
bool valid_file_loaded(const msg::FileLoaded& loaded) noexcept {
    return loaded.track_id != 0 && valid_rate(loaded.sample_rate) &&
           loaded.estimated_frames <= kMaxTrackFrames;
}

/// True if a LoadTrack's fields are in range.
bool valid_load_track(const msg::LoadTrack& load) noexcept {
    return load.track_id != 0 && valid_deck(load.deck) && valid_rate(load.sample_rate);
}

/// True if a FileRead's fields are in range (specs/read-job/spec.md
/// requirement 13). Text was checked as it was read, or is checked as it's
/// written.
bool valid_file_read(const msg::FileRead& read) noexcept {
    if (read.hash_version == 0 || !valid_rate(read.sample_rate) || read.channels < 1 ||
        read.channels > kMaxProbedChannels || read.frames > kMaxReadFrames || read.codec.empty() ||
        read.codec.size() > kMaxCodecNameSize) {
        return false;
    }
    std::size_t index = 0;
    for (const std::string& tag : read.tags) {
        if (tag.size() > max_tag_size(static_cast<TagField>(index))) {
            return false;
        }
        ++index;
    }
    return true;
}

/// True if `value` is from `low` to `high`; false for NaN.
bool in_range(double value, double low, double high) noexcept {
    return value >= low && value <= high;
}

/// True if an analysis's fields are in range (specs/analysis-job/spec.md
/// requirement 15). A value that is absent must be 0.
bool valid_analysis(const msg::Analysis& analysis) noexcept {
    const std::array<double, 5> reals{analysis.bpm, analysis.first_beat, analysis.integrated,
                                      analysis.range, analysis.true_peak};
    if (!std::ranges::all_of(reals, [](double value) { return std::isfinite(value); })) {
        return false;
    }
    if (analysis.hash_version == 0 || analysis.beats_version == 0 ||
        analysis.loudness_version == 0 || analysis.waveform_version == 0 ||
        !valid_rate(analysis.sample_rate) || analysis.frames > kMaxTrackFrames) {
        return false;
    }
    const auto frames = static_cast<double>(analysis.frames);
    const bool grid = analysis.has_grid
                          ? in_range(analysis.bpm, kMinAnalysisBpm, kMaxAnalysisBpm) &&
                                in_range(analysis.first_beat, 0.0, frames)
                          : analysis.bpm == 0.0 && analysis.first_beat == 0.0;
    const bool integrated =
        analysis.has_integrated
            ? in_range(analysis.integrated, kMinIntegratedLoudness, kMaxIntegratedLoudness)
            : analysis.integrated == 0.0;
    const bool true_peak = analysis.has_true_peak
                               ? in_range(analysis.true_peak, kMinTruePeak, kMaxTruePeak)
                               : analysis.true_peak == 0.0;
    const std::uint32_t per_point = waveform_frames_per_point(analysis.sample_rate);
    return grid && integrated && true_peak && in_range(analysis.range, 0.0, kMaxLoudnessRange) &&
           analysis.beats <= kMaxAnalysisBeats && analysis.beats <= analysis.frames &&
           analysis.frames_per_point == per_point &&
           analysis.points == waveform_points(analysis.frames, per_point);
}

/// True if `slot` is a client slot's index (specs/client-rings/spec.md
/// requirement 3).
bool valid_slot(std::uint32_t slot) noexcept {
    return slot < kStateClients;
}

/// The body of a type that carries only a slot: RingOpened, Attached, or
/// Detach.
template <typename Body>
std::expected<Message, MessageError> slot_body(const Frame& frame) {
    BodyReader reader{frame.body};
    const std::expected<std::uint32_t, MessageError> slot = reader.integer(4);
    if (!slot) {
        return std::unexpected{slot.error()};
    }
    if (!valid_slot(*slot)) {
        return std::unexpected{MessageError::BadField};
    }
    if (!reader.done()) {
        return std::unexpected{MessageError::LongBody};
    }
    return Message{.request_id = frame.request_id, .body = Body{.slot = *slot}};
}

/// A Probed's body.
std::expected<Message, MessageError> probed_body(const Frame& frame) {
    BodyReader reader{frame.body};
    const std::expected<std::uint32_t, MessageError> rate = reader.integer(4);
    if (!rate) {
        return std::unexpected{rate.error()};
    }
    const std::expected<std::uint32_t, MessageError> channels = reader.integer(4);
    if (!channels) {
        return std::unexpected{channels.error()};
    }
    const std::expected<std::uint64_t, MessageError> estimated = reader.integer64();
    if (!estimated) {
        return std::unexpected{estimated.error()};
    }
    if (!reader.done()) {
        return std::unexpected{MessageError::LongBody};
    }
    const msg::Probed probed{
        .sample_rate = *rate, .channels = *channels, .estimated_frames = *estimated};
    if (!valid_probed(probed)) {
        return std::unexpected{MessageError::BadField};
    }
    return Message{.request_id = frame.request_id, .body = probed};
}

/// A Decode's body.
std::expected<Message, MessageError> decode_body(const Frame& frame) {
    BodyReader reader{frame.body};
    const std::expected<std::uint64_t, MessageError> max_frames = reader.integer64();
    if (!max_frames) {
        return std::unexpected{max_frames.error()};
    }
    if (!reader.done()) {
        return std::unexpected{MessageError::LongBody};
    }
    const msg::Decode decode{.max_frames = *max_frames};
    if (!valid_decode(decode)) {
        return std::unexpected{MessageError::BadField};
    }
    return Message{.request_id = frame.request_id, .body = decode};
}

/// A Decoded's body.
std::expected<Message, MessageError> decoded_body(const Frame& frame) {
    BodyReader reader{frame.body};
    const std::expected<std::uint64_t, MessageError> frames = reader.integer64();
    if (!frames) {
        return std::unexpected{frames.error()};
    }
    const std::expected<std::uint32_t, MessageError> status = reader.integer(1);
    if (!status) {
        return std::unexpected{status.error()};
    }
    if (!reader.done()) {
        return std::unexpected{MessageError::LongBody};
    }
    // Checked before the cast, so no value outside TrackStatus is made.
    if (*status > static_cast<std::uint32_t>(TrackStatus::Failed)) {
        return std::unexpected{MessageError::BadField};
    }
    const msg::Decoded decoded{.frames = *frames, .status = static_cast<TrackStatus>(*status)};
    if (!valid_decoded(decoded)) {
        return std::unexpected{MessageError::BadField};
    }
    return Message{.request_id = frame.request_id, .body = decoded};
}

/// A LoadFile's body: the deck, then the path as text.
std::expected<Message, MessageError> load_file_body(const Frame& frame) {
    BodyReader reader{frame.body};
    const std::expected<std::uint32_t, MessageError> deck = reader.integer(4);
    if (!deck) {
        return std::unexpected{deck.error()};
    }
    std::expected<std::string, MessageError> path = reader.text(kMaxPathSize);
    if (!path) {
        return std::unexpected{path.error()};
    }
    if (!reader.done()) {
        return std::unexpected{MessageError::LongBody};
    }
    if (!valid_deck(*deck) || !valid_path(std::as_bytes(std::span{*path}))) {
        return std::unexpected{MessageError::BadField};
    }
    return Message{.request_id = frame.request_id,
                   .body = msg::LoadFile{.deck = *deck, .path = std::move(*path)}};
}

/// A ShowUi's body.
std::expected<Message, MessageError> show_ui_body(const Frame& frame) {
    BodyReader reader{frame.body};
    std::expected<std::string, MessageError> token = reader.text(kMaxActivationTokenSize);
    if (!token) {
        return std::unexpected{token.error()};
    }
    if (!reader.done()) {
        return std::unexpected{MessageError::LongBody};
    }
    return Message{.request_id = frame.request_id, .body = msg::ShowUi{.token = std::move(*token)}};
}

/// A DeckFiles's body: each deck's track ID, and its path as text.
std::expected<Message, MessageError> deck_files_body(const Frame& frame) {
    BodyReader reader{frame.body};
    msg::DeckFiles files;
    for (msg::DeckFile& file : files.decks) {
        const std::expected<std::uint64_t, MessageError> track_id = reader.integer64();
        if (!track_id) {
            return std::unexpected{track_id.error()};
        }
        std::expected<std::string, MessageError> path = reader.text(kMaxPathSize);
        if (!path) {
            return std::unexpected{path.error()};
        }
        file = msg::DeckFile{.track_id = *track_id, .path = std::move(*path)};
    }
    if (!reader.done()) {
        return std::unexpected{MessageError::LongBody};
    }
    if (!std::ranges::all_of(files.decks, valid_deck_file)) {
        return std::unexpected{MessageError::BadField};
    }
    return Message{.request_id = frame.request_id, .body = std::move(files)};
}

/// A FileLoaded's body.
std::expected<Message, MessageError> file_loaded_body(const Frame& frame) {
    BodyReader reader{frame.body};
    const std::expected<std::uint64_t, MessageError> track_id = reader.integer64();
    if (!track_id) {
        return std::unexpected{track_id.error()};
    }
    const std::expected<std::uint32_t, MessageError> rate = reader.integer(4);
    if (!rate) {
        return std::unexpected{rate.error()};
    }
    const std::expected<std::uint64_t, MessageError> estimated = reader.integer64();
    if (!estimated) {
        return std::unexpected{estimated.error()};
    }
    if (!reader.done()) {
        return std::unexpected{MessageError::LongBody};
    }
    const msg::FileLoaded loaded{
        .track_id = *track_id, .sample_rate = *rate, .estimated_frames = *estimated};
    if (!valid_file_loaded(loaded)) {
        return std::unexpected{MessageError::BadField};
    }
    return Message{.request_id = frame.request_id, .body = loaded};
}

/// A LoadTrack's body.
std::expected<Message, MessageError> load_track_body(const Frame& frame) {
    BodyReader reader{frame.body};
    const std::expected<std::uint64_t, MessageError> track_id = reader.integer64();
    if (!track_id) {
        return std::unexpected{track_id.error()};
    }
    const std::expected<std::uint32_t, MessageError> deck = reader.integer(4);
    if (!deck) {
        return std::unexpected{deck.error()};
    }
    const std::expected<std::uint32_t, MessageError> rate = reader.integer(4);
    if (!rate) {
        return std::unexpected{rate.error()};
    }
    if (!reader.done()) {
        return std::unexpected{MessageError::LongBody};
    }
    const msg::LoadTrack load{.track_id = *track_id, .deck = *deck, .sample_rate = *rate};
    if (!valid_load_track(load)) {
        return std::unexpected{MessageError::BadField};
    }
    return Message{.request_id = frame.request_id, .body = load};
}

/// A TrackReleased's body.
std::expected<Message, MessageError> track_released_body(const Frame& frame) {
    BodyReader reader{frame.body};
    const std::expected<std::uint64_t, MessageError> track_id = reader.integer64();
    if (!track_id) {
        return std::unexpected{track_id.error()};
    }
    if (!reader.done()) {
        return std::unexpected{MessageError::LongBody};
    }
    if (*track_id == 0) {
        return std::unexpected{MessageError::BadField};
    }
    return Message{.request_id = frame.request_id,
                   .body = msg::TrackReleased{.track_id = *track_id}};
}

/// An UnloadDeck's body.
std::expected<Message, MessageError> unload_deck_body(const Frame& frame) {
    BodyReader reader{frame.body};
    const std::expected<std::uint32_t, MessageError> deck = reader.integer(4);
    if (!deck) {
        return std::unexpected{deck.error()};
    }
    if (!reader.done()) {
        return std::unexpected{MessageError::LongBody};
    }
    if (!valid_deck(*deck)) {
        return std::unexpected{MessageError::BadField};
    }
    return Message{.request_id = frame.request_id, .body = msg::UnloadDeck{.deck = *deck}};
}

/// A DecodeEnded's body.
std::expected<Message, MessageError> decode_ended_body(const Frame& frame) {
    BodyReader reader{frame.body};
    const std::expected<std::uint64_t, MessageError> track_id = reader.integer64();
    if (!track_id) {
        return std::unexpected{track_id.error()};
    }
    const std::expected<std::uint64_t, MessageError> frames = reader.integer64();
    if (!frames) {
        return std::unexpected{frames.error()};
    }
    const std::expected<std::uint32_t, MessageError> status = reader.integer(1);
    if (!status) {
        return std::unexpected{status.error()};
    }
    if (!reader.done()) {
        return std::unexpected{MessageError::LongBody};
    }
    // Checked before the cast, so no value outside TrackStatus is made.
    if (*status > static_cast<std::uint32_t>(TrackStatus::Failed)) {
        return std::unexpected{MessageError::BadField};
    }
    const msg::DecodeEnded ended{
        .track_id = *track_id, .frames = *frames, .status = static_cast<TrackStatus>(*status)};
    if (!valid_decode_ended(ended)) {
        return std::unexpected{MessageError::BadField};
    }
    return Message{.request_id = frame.request_id, .body = ended};
}

/// True if `state` is a KeepAwakeState.
bool valid_keep_awake(std::uint32_t state) noexcept {
    return state == static_cast<std::uint32_t>(msg::KeepAwakeState::Blocked) ||
           state == static_cast<std::uint32_t>(msg::KeepAwakeState::NotBlocked);
}

/// A KeepAwake's body.
std::expected<Message, MessageError> keep_awake_body(const Frame& frame) {
    BodyReader reader{frame.body};
    const std::expected<std::uint32_t, MessageError> state = reader.integer(1);
    if (!state) {
        return std::unexpected{state.error()};
    }
    if (!reader.done()) {
        return std::unexpected{MessageError::LongBody};
    }
    // Checked before the cast, so no value outside KeepAwakeState is made.
    if (!valid_keep_awake(*state)) {
        return std::unexpected{MessageError::BadField};
    }
    return Message{.request_id = frame.request_id,
                   .body = msg::KeepAwake{.state = static_cast<msg::KeepAwakeState>(*state)}};
}

/// An Error message's body.
std::expected<msg::Error, MessageError> decode_error(std::span<const std::byte> body) {
    BodyReader reader{body};
    const std::expected<std::uint32_t, MessageError> code = reader.integer(2);
    if (!code) {
        return std::unexpected{code.error()};
    }
    if (!valid_code(*code)) {
        return std::unexpected{MessageError::BadField};
    }
    std::expected<std::string, MessageError> text = reader.text(kMaxErrorTextSize);
    if (!text) {
        return std::unexpected{text.error()};
    }
    if (!reader.done()) {
        return std::unexpected{MessageError::LongBody};
    }
    return msg::Error{.code = static_cast<ErrorCode>(*code), .text = std::move(*text)};
}

/// A Hello message's body.
std::expected<msg::Hello, MessageError> decode_hello(std::span<const std::byte> body) {
    BodyReader reader{body};
    std::expected<std::string, MessageError> name = reader.text(kMaxClientNameSize);
    if (!name) {
        return std::unexpected{name.error()};
    }
    if (name->empty()) {
        return std::unexpected{MessageError::BadField};
    }
    if (!reader.done()) {
        return std::unexpected{MessageError::LongBody};
    }
    return msg::Hello{.name = std::move(*name)};
}

/// The message of a type whose body is empty.
template <typename Body>
std::expected<Message, MessageError> empty_body(const Frame& frame) {
    if (!frame.body.empty()) {
        return std::unexpected{MessageError::LongBody};
    }
    return Message{.request_id = frame.request_id, .body = Body{}};
}

/// Appends a text field: its length in 32 bits, then its bytes.
void append_text(std::vector<std::byte>& body, std::span<const std::byte> text) {
    append_integer(body, static_cast<std::uint32_t>(text.size()), 4);
    body.insert(body.end(), text.begin(), text.end());
}

/// True if `request_id` follows `rule`.
bool request_id_follows(std::uint32_t request_id, RequestRule rule) noexcept {
    switch (rule) {
    case RequestRule::NonZero:
        return request_id != 0;
    case RequestRule::Zero:
        return request_id == 0;
    case RequestRule::Any:
        break;
    }
    return true;
}

/// A FileRead's body (specs/read-job/spec.md requirement 13).
std::expected<Message, MessageError> file_read_body(const Frame& frame) {
    BodyReader reader{frame.body};
    msg::FileRead read;
    for (std::uint64_t* const field : {&read.hash_low, &read.hash_high}) {
        const std::expected<std::uint64_t, MessageError> value = reader.integer64();
        if (!value) {
            return std::unexpected{value.error()};
        }
        *field = *value;
    }
    for (std::uint32_t* const field : {&read.hash_version, &read.sample_rate, &read.channels}) {
        const std::expected<std::uint32_t, MessageError> value = reader.integer(4);
        if (!value) {
            return std::unexpected{value.error()};
        }
        *field = *value;
    }
    const std::expected<std::uint64_t, MessageError> frames = reader.integer64();
    if (!frames) {
        return std::unexpected{frames.error()};
    }
    read.frames = *frames;
    std::expected<std::string, MessageError> codec = reader.text(kMaxCodecNameSize);
    if (!codec) {
        return std::unexpected{codec.error()};
    }
    read.codec = std::move(*codec);
    std::size_t index = 0;
    for (std::string& tag : read.tags) {
        std::expected<std::string, MessageError> text =
            reader.text(max_tag_size(static_cast<TagField>(index)));
        if (!text) {
            return std::unexpected{text.error()};
        }
        tag = std::move(*text);
        ++index;
    }
    if (!reader.done()) {
        return std::unexpected{MessageError::LongBody};
    }
    if (!valid_file_read(read)) {
        return std::unexpected{MessageError::BadField};
    }
    return Message{.request_id = frame.request_id, .body = std::move(read)};
}

/// An Analyzed's or a FileAnalyzed's body (specs/analysis-job/spec.md
/// requirement 15).
template <typename Body>
std::expected<Message, MessageError> analysis_body(const Frame& frame) {
    BodyReader reader{frame.body};
    msg::Analysis analysis;
    bool short_body = false;
    const auto u64 = [&](std::uint64_t& field) {
        const std::expected<std::uint64_t, MessageError> value = reader.integer64();
        short_body = short_body || !value;
        field = value.value_or(0);
    };
    const auto u32 = [&](std::uint32_t& field, std::size_t size) {
        const std::expected<std::uint32_t, MessageError> value = reader.integer(size);
        short_body = short_body || !value;
        field = value.value_or(0);
    };
    const auto f64 = [&](double& field) {
        std::uint64_t bits = 0;
        u64(bits);
        field = std::bit_cast<double>(bits);
    };
    std::uint32_t has_grid = 0;
    std::uint32_t has_integrated = 0;
    std::uint32_t has_true_peak = 0;
    u64(analysis.hash_low);
    u64(analysis.hash_high);
    u32(analysis.hash_version, 4);
    u32(analysis.beats_version, 4);
    u32(analysis.loudness_version, 4);
    u32(analysis.waveform_version, 4);
    u32(analysis.sample_rate, 4);
    u64(analysis.frames);
    u32(has_grid, 1);
    f64(analysis.bpm);
    f64(analysis.first_beat);
    u64(analysis.beats);
    u32(has_integrated, 1);
    f64(analysis.integrated);
    f64(analysis.range);
    u32(has_true_peak, 1);
    f64(analysis.true_peak);
    u32(analysis.frames_per_point, 4);
    u64(analysis.points);
    if (short_body) {
        return std::unexpected{MessageError::ShortBody};
    }
    if (!reader.done()) {
        return std::unexpected{MessageError::LongBody};
    }
    if (has_grid > 1 || has_integrated > 1 || has_true_peak > 1) {
        return std::unexpected{MessageError::BadField};
    }
    analysis.has_grid = has_grid == 1;
    analysis.has_integrated = has_integrated == 1;
    analysis.has_true_peak = has_true_peak == 1;
    if (!valid_analysis(analysis)) {
        return std::unexpected{MessageError::BadField};
    }
    return Message{.request_id = frame.request_id, .body = Body{.analysis = analysis}};
}

/// The type of `message`'s body, or nothing if it has none (a variant left
/// valueless by an exception).
static_assert(std::is_same_v<std::variant_alternative_t<0, decltype(Message::body)>, msg::Ping>);
static_assert(std::is_same_v<
              std::variant_alternative_t<static_cast<std::size_t>(MessageType::TrackReleased) - 1,
                                         decltype(Message::body)>,
              msg::TrackReleased>);
static_assert(std::is_same_v<
              std::variant_alternative_t<static_cast<std::size_t>(MessageType::DecodeEnded) - 1,
                                         decltype(Message::body)>,
              msg::DecodeEnded>);
static_assert(std::is_same_v<
              std::variant_alternative_t<static_cast<std::size_t>(MessageType::RecordingOpened) - 1,
                                         decltype(Message::body)>,
              msg::RecordingOpened>);
static_assert(
    std::is_same_v<std::variant_alternative_t<static_cast<std::size_t>(MessageType::KeepAwake) - 1,
                                              decltype(Message::body)>,
                   msg::KeepAwake>);
static_assert(
    std::is_same_v<std::variant_alternative_t<static_cast<std::size_t>(MessageType::FileRead) - 1,
                                              decltype(Message::body)>,
                   msg::FileRead>);
static_assert(std::is_same_v<
              std::variant_alternative_t<static_cast<std::size_t>(MessageType::FileAnalyzed) - 1,
                                         decltype(Message::body)>,
              msg::FileAnalyzed>);
static_assert(
    std::is_same_v<std::variant_alternative_t<static_cast<std::size_t>(MessageType::ShowUi) - 1,
                                              decltype(Message::body)>,
                   msg::ShowUi>);
static_assert(
    std::is_same_v<std::variant_alternative_t<static_cast<std::size_t>(MessageType::DeckFiles) - 1,
                                              decltype(Message::body)>,
                   msg::DeckFiles>);
static_assert(std::variant_size_v<decltype(Message::body)> ==
              static_cast<std::size_t>(MessageType::DeckFiles));

std::optional<MessageType> type_of(const Message& message) noexcept {
    // The variant's alternatives are in the order of the types, which start
    // at 1.
    if (message.body.valueless_by_exception()) {
        return std::nullopt;
    }
    return static_cast<MessageType>(message.body.index() + 1);
}

// Each type's fields, appended to a body for encode(). Each returns false,
// appending nothing, if a field is out of range. Types whose body is empty
// take the template.

template <typename Fields>
bool append_fields(std::vector<std::byte>& /*body*/, const Fields& /*fields*/) {
    return true;
}

bool append_fields(std::vector<std::byte>& body, const msg::Error& error) {
    const auto code = static_cast<std::uint32_t>(error.code);
    const std::span<const std::byte> text = std::as_bytes(std::span{error.text});
    if (!valid_code(code) || text.size() > kMaxErrorTextSize || !valid_text(text)) {
        return false;
    }
    append_integer(body, code, 2);
    append_text(body, text);
    return true;
}

bool append_fields(std::vector<std::byte>& body, const msg::Hello& hello) {
    const std::span<const std::byte> name = std::as_bytes(std::span{hello.name});
    if (!valid_name(name)) {
        return false;
    }
    append_text(body, name);
    return true;
}

/// A slot, for the types that carry only one.
bool append_slot(std::vector<std::byte>& body, std::uint32_t slot) {
    if (!valid_slot(slot)) {
        return false;
    }
    append_integer(body, slot, 4);
    return true;
}

bool append_fields(std::vector<std::byte>& body, const msg::RingOpened& opened) {
    return append_slot(body, opened.slot);
}

bool append_fields(std::vector<std::byte>& body, const msg::Attach& attach) {
    return append_slot(body, attach.slot);
}

bool append_fields(std::vector<std::byte>& body, const msg::Attached& attached) {
    return append_slot(body, attached.slot);
}

bool append_fields(std::vector<std::byte>& body, const msg::Detach& detach) {
    return append_slot(body, detach.slot);
}

bool append_fields(std::vector<std::byte>& body, const msg::Probed& probed) {
    if (!valid_probed(probed)) {
        return false;
    }
    append_integer(body, probed.sample_rate, 4);
    append_integer(body, probed.channels, 4);
    append_integer64(body, probed.estimated_frames);
    return true;
}

bool append_fields(std::vector<std::byte>& body, const msg::Decode& decode) {
    if (!valid_decode(decode)) {
        return false;
    }
    append_integer64(body, decode.max_frames);
    return true;
}

bool append_fields(std::vector<std::byte>& body, const msg::Decoded& decoded) {
    if (!valid_decoded(decoded)) {
        return false;
    }
    append_integer64(body, decoded.frames);
    append_integer(body, static_cast<std::uint32_t>(decoded.status), 1);
    return true;
}

bool append_fields(std::vector<std::byte>& body, const msg::LoadFile& load) {
    const std::span<const std::byte> path = std::as_bytes(std::span{load.path});
    if (!valid_deck(load.deck) || !valid_path(path)) {
        return false;
    }
    append_integer(body, load.deck, 4);
    append_text(body, path);
    return true;
}

bool append_fields(std::vector<std::byte>& body, const msg::ShowUi& show) {
    const std::span<const std::byte> token = std::as_bytes(std::span{show.token});
    if (token.size() > kMaxActivationTokenSize || !valid_text(token)) {
        return false;
    }
    append_text(body, token);
    return true;
}

bool append_fields(std::vector<std::byte>& body, const msg::DeckFiles& files) {
    if (!std::ranges::all_of(files.decks, valid_deck_file)) {
        return false;
    }
    for (const msg::DeckFile& file : files.decks) {
        append_integer64(body, file.track_id);
        append_text(body, std::as_bytes(std::span{file.path}));
    }
    return true;
}

bool append_fields(std::vector<std::byte>& body, const msg::FileLoaded& loaded) {
    if (!valid_file_loaded(loaded)) {
        return false;
    }
    append_integer64(body, loaded.track_id);
    append_integer(body, loaded.sample_rate, 4);
    append_integer64(body, loaded.estimated_frames);
    return true;
}

bool append_fields(std::vector<std::byte>& body, const msg::LoadTrack& load) {
    if (!valid_load_track(load)) {
        return false;
    }
    append_integer64(body, load.track_id);
    append_integer(body, load.deck, 4);
    append_integer(body, load.sample_rate, 4);
    return true;
}

bool append_fields(std::vector<std::byte>& body, const msg::TrackReleased& released) {
    if (released.track_id == 0) {
        return false;
    }
    append_integer64(body, released.track_id);
    return true;
}

bool append_fields(std::vector<std::byte>& body, const msg::UnloadDeck& unload) {
    if (!valid_deck(unload.deck)) {
        return false;
    }
    append_integer(body, unload.deck, 4);
    return true;
}

/// An analysis's fields (specs/analysis-job/spec.md requirement 15).
bool append_analysis(std::vector<std::byte>& body, const msg::Analysis& analysis) {
    if (!valid_analysis(analysis)) {
        return false;
    }
    const auto f64 = [&](double value) {
        append_integer64(body, std::bit_cast<std::uint64_t>(value));
    };
    append_integer64(body, analysis.hash_low);
    append_integer64(body, analysis.hash_high);
    append_integer(body, analysis.hash_version, 4);
    append_integer(body, analysis.beats_version, 4);
    append_integer(body, analysis.loudness_version, 4);
    append_integer(body, analysis.waveform_version, 4);
    append_integer(body, analysis.sample_rate, 4);
    append_integer64(body, analysis.frames);
    append_integer(body, analysis.has_grid ? 1U : 0U, 1);
    f64(analysis.bpm);
    f64(analysis.first_beat);
    append_integer64(body, analysis.beats);
    append_integer(body, analysis.has_integrated ? 1U : 0U, 1);
    f64(analysis.integrated);
    f64(analysis.range);
    append_integer(body, analysis.has_true_peak ? 1U : 0U, 1);
    f64(analysis.true_peak);
    append_integer(body, analysis.frames_per_point, 4);
    append_integer64(body, analysis.points);
    return true;
}

bool append_fields(std::vector<std::byte>& body, const msg::Analyzed& analyzed) {
    return append_analysis(body, analyzed.analysis);
}

bool append_fields(std::vector<std::byte>& body, const msg::FileAnalyzed& analyzed) {
    return append_analysis(body, analyzed.analysis);
}

bool append_fields(std::vector<std::byte>& body, const msg::DecodeEnded& ended) {
    if (!valid_decode_ended(ended)) {
        return false;
    }
    append_integer64(body, ended.track_id);
    append_integer64(body, ended.frames);
    append_integer(body, static_cast<std::uint32_t>(ended.status), 1);
    return true;
}

bool append_fields(std::vector<std::byte>& body, const msg::KeepAwake& keep_awake) {
    const auto state = static_cast<std::uint32_t>(keep_awake.state);
    if (!valid_keep_awake(state)) {
        return false;
    }
    append_integer(body, state, 1);
    return true;
}

bool append_fields(std::vector<std::byte>& body, const msg::FileRead& read) {
    if (!valid_file_read(read) || !valid_text(std::as_bytes(std::span{read.codec}))) {
        return false;
    }
    for (const std::string& tag : read.tags) {
        if (!valid_text(std::as_bytes(std::span{tag}))) {
            return false;
        }
    }
    append_integer64(body, read.hash_low);
    append_integer64(body, read.hash_high);
    append_integer(body, read.hash_version, 4);
    append_integer(body, read.sample_rate, 4);
    append_integer(body, read.channels, 4);
    append_integer64(body, read.frames);
    append_text(body, std::as_bytes(std::span{read.codec}));
    for (const std::string& tag : read.tags) {
        append_text(body, std::as_bytes(std::span{tag}));
    }
    return true;
}

} // namespace

std::expected<Message, MessageError> decode(const Frame& frame) {
    const std::optional<TypeRules> rules = rules_for(frame.type);
    if (!rules) {
        return std::unexpected{MessageError::UnknownType};
    }
    if (frame.descriptor_count != rules->descriptors) {
        return std::unexpected{MessageError::WrongFdCount};
    }
    if (!request_id_follows(frame.request_id, rules->request)) {
        return std::unexpected{MessageError::WrongRequestId};
    }

    switch (static_cast<MessageType>(frame.type)) {
    case MessageType::Ping:
        return empty_body<msg::Ping>(frame);
    case MessageType::Pong:
        return empty_body<msg::Pong>(frame);
    case MessageType::Error: {
        std::expected<msg::Error, MessageError> error = decode_error(frame.body);
        if (!error) {
            return std::unexpected{error.error()};
        }
        return Message{.request_id = frame.request_id, .body = std::move(*error)};
    }
    case MessageType::Hello: {
        std::expected<msg::Hello, MessageError> hello = decode_hello(frame.body);
        if (!hello) {
            return std::unexpected{hello.error()};
        }
        return Message{.request_id = frame.request_id, .body = std::move(*hello)};
    }
    case MessageType::Welcome:
        return empty_body<msg::Welcome>(frame);
    case MessageType::Stop:
        return empty_body<msg::Stop>(frame);
    case MessageType::Done:
        return empty_body<msg::Done>(frame);
    case MessageType::Ready:
        return empty_body<msg::Ready>(frame);
    case MessageType::OpenRing:
        return empty_body<msg::OpenRing>(frame);
    case MessageType::RingOpened:
        return slot_body<msg::RingOpened>(frame);
    case MessageType::Attach:
        return slot_body<msg::Attach>(frame);
    case MessageType::Attached:
        return slot_body<msg::Attached>(frame);
    case MessageType::Detach:
        return slot_body<msg::Detach>(frame);
    case MessageType::Detached:
        return empty_body<msg::Detached>(frame);
    case MessageType::Probe:
        return empty_body<msg::Probe>(frame);
    case MessageType::Probed:
        return probed_body(frame);
    case MessageType::Decode:
        return decode_body(frame);
    case MessageType::Decoded:
        return decoded_body(frame);
    case MessageType::LoadFile:
        return load_file_body(frame);
    case MessageType::FileLoaded:
        return file_loaded_body(frame);
    case MessageType::LoadTrack:
        return load_track_body(frame);
    case MessageType::TrackLoaded:
        return empty_body<msg::TrackLoaded>(frame);
    case MessageType::TrackReleased:
        return track_released_body(frame);
    case MessageType::UnloadDeck:
        return unload_deck_body(frame);
    case MessageType::DeckUnloaded:
        return empty_body<msg::DeckUnloaded>(frame);
    case MessageType::DecodeEnded:
        return decode_ended_body(frame);
    case MessageType::OpenRecording:
        return empty_body<msg::OpenRecording>(frame);
    case MessageType::RecordingOpened:
        return empty_body<msg::RecordingOpened>(frame);
    case MessageType::KeepAwake:
        return keep_awake_body(frame);
    case MessageType::ReadFile:
        return empty_body<msg::ReadFile>(frame);
    case MessageType::FileRead:
        return file_read_body(frame);
    case MessageType::AnalyzeFile:
        return empty_body<msg::AnalyzeFile>(frame);
    case MessageType::Analyze:
        return empty_body<msg::Analyze>(frame);
    case MessageType::Analyzed:
        return analysis_body<msg::Analyzed>(frame);
    case MessageType::FileAnalyzed:
        return analysis_body<msg::FileAnalyzed>(frame);
    case MessageType::AttachUi:
        return empty_body<msg::AttachUi>(frame);
    case MessageType::UiAttached:
        return empty_body<msg::UiAttached>(frame);
    case MessageType::ShowUi:
        return show_ui_body(frame);
    case MessageType::UiShown:
        return empty_body<msg::UiShown>(frame);
    case MessageType::WatchDecks:
        return empty_body<msg::WatchDecks>(frame);
    case MessageType::DeckFiles:
        return deck_files_body(frame);
    }
    return std::unexpected{MessageError::UnknownType};
}

std::expected<Frame, MessageError> encode(const Message& message) {
    Frame frame;
    frame.request_id = message.request_id;
    const std::optional<MessageType> type = type_of(message);
    if (!type) {
        return std::unexpected{MessageError::UnknownType};
    }
    frame.type = static_cast<std::uint16_t>(*type);
    const bool valid = std::visit(
        [&frame](const auto& fields) { return append_fields(frame.body, fields); }, message.body);
    if (!valid) {
        return std::unexpected{MessageError::BadField};
    }

    const std::optional<TypeRules> rules = rules_for(frame.type);
    if (!rules) {
        return std::unexpected{MessageError::UnknownType};
    }
    frame.descriptor_count = rules->descriptors;
    if (!request_id_follows(frame.request_id, rules->request)) {
        return std::unexpected{MessageError::WrongRequestId};
    }
    return frame;
}

} // namespace ks::ipc
