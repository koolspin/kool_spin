// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// The socket protocol's message types (specs/socket-protocol/spec.md
/// requirements 20 to 24).
///
/// Every type has a number that's never reused or renumbered (0 is never a
/// type), a body with fixed fields in a fixed order, an exact descriptor
/// count, and a rule for its request ID: non-zero for a request, the
/// request's ID for a reply, or 0 for a notification.
///
/// Bodies: integers are little-endian at their stated width, with no padding.
/// Text is a 32-bit byte length, then that many bytes of UTF-8 with no NUL,
/// overlong encodings, surrogates, or anything above U+10FFFF; each text field
/// has a maximum length. No field is optional, and a body must be used
/// exactly.
///
/// | Type    | Number | Body                          | Descriptors | Request ID          |
/// |---------|--------|-------------------------------|-------------|---------------------|
/// | Ping    | 1      | Empty                         | 0           | Non-zero            |
/// | Pong    | 2      | Empty                         | 0           | The Ping's          |
/// | Error   | 3      | Code (16 bits); text (≤ 1024) | 0           | The request's, or 0 |
/// | Hello   | 4      | Name: text (1 to 64)          | 0           | Non-zero            |
/// | Welcome | 5      | Empty                         | 1           | The Hello's         |
/// | Stop    | 6      | Empty                         | 0           | Non-zero            |
/// | Done    | 7      | Empty                         | 0           | The Stop's          |
/// | Ready   | 8      | Empty                         | 0           | 0                   |
/// | OpenRing   | 9   | Empty                         | 0           | Non-zero            |
/// | RingOpened | 10  | Slot (32 bits)                | 1           | The OpenRing's      |
/// | Attach     | 11  | Empty                         | 1           | Non-zero            |
/// | Attached   | 12  | Slot (32 bits)                | 0           | The Attach's        |
/// | Detach     | 13  | Slot (32 bits)                | 0           | Non-zero            |
/// | Detached   | 14  | Empty                         | 0           | The Detach's        |
/// | Probe      | 15  | Empty                         | 1           | Non-zero            |
/// | Probed     | 16  | Rate, channels (32 bits each); estimated frames (64) | 0 | The Probe's |
/// | Decode     | 17  | Max frames (64 bits)          | 1           | Non-zero            |
/// | Decoded    | 18  | Frames (64 bits); status (8)  | 0           | The Decode's        |
/// | LoadFile   | 19  | Deck (32 bits); path: text (1 to 4096) | 0  | Non-zero            |
/// | FileLoaded | 20  | Track ID (64); rate (32); estimated frames (64) | 0 | The LoadFile's |
/// | LoadTrack  | 21  | Track ID (64); deck (32); rate (32) | 1     | Non-zero            |
/// | TrackLoaded | 22 | Empty                         | 0           | The LoadTrack's     |
/// | TrackReleased | 23 | Track ID (64 bits)          | 0           | 0                   |
/// | UnloadDeck | 24    | Deck (32 bits)                | 0           | Non-zero            |
/// | DeckUnloaded | 25  | Empty                         | 0           | The UnloadDeck's    |
/// | DecodeEnded | 26   | Track ID (64); frames (64); status (8) | 0  | 0                   |
/// | OpenRecording | 27 | Empty                         | 0           | Non-zero            |
/// | RecordingOpened | 28 | Empty                       | 1           | The OpenRecording's |
/// | KeepAwake  | 29    | State (8 bits): 1 or 2        | 0           | 0                   |
/// | ReadFile   | 30    | Empty                         | 1           | Non-zero            |
/// | FileRead   | 31    | As msg::FileRead, in its order | 0         | The ReadFile's      |
/// | AnalyzeFile | 32   | Empty                         | 1           | Non-zero            |
/// | Analyze    | 33    | Empty                         | 2           | Non-zero            |
/// | Analyzed   | 34    | As msg::Analysis, in its order | 0          | The Analyze's       |
/// | FileAnalyzed | 35  | As msg::Analysis, in its order | 1          | The AnalyzeFile's   |
/// | AttachUi   | 36    | Empty                         | 0           | Non-zero            |
/// | UiAttached | 37    | Empty                         | 0           | The AttachUi's      |
/// | ShowUi     | 38    | Activation token: text (≤ 256) | 0          | Non-zero            |
/// | UiShown    | 39    | Empty                         | 0           | The ShowUi's        |
/// | WatchDecks | 40    | Empty                         | 0           | Non-zero            |
/// | DeckFiles  | 41    | Per deck: track ID (64); path: text (≤ 4096) | 0 | The WatchDecks's, or 0
/// |
///
/// Types 4 to 8 come from specs/processes/spec.md requirement 6, types 9 to
/// 14 from specs/client-rings/spec.md requirement 3, types 15 to 18 from
/// specs/decode-worker/spec.md requirement 8, and types 19 to 23 from
/// specs/track-loading/spec.md requirement 1, and types 24 to 26 from
/// specs/ks-play/spec.md requirement 1; types 27 and 28 from
/// specs/engine-restart/spec.md requirement 17, and type 29 from
/// specs/health-checks/spec.md requirement 26; types 30 and 31 from
/// specs/read-job/spec.md requirement 13; types 32 to 35 from
/// specs/analysis-job/spec.md requirement 14; types 36 to 41 from
/// specs/ui-process/spec.md requirement 1. A slot is a client slot's index,
/// below kStateClients; a deck is a deck's index, below kStateDecks. Later
/// steps add types with the same rules, each in its own spec.

#include <ks/ipc/frame.h>
#include <ks/ipc/state.h>
#include <ks/ipc/track_segment.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <string>
#include <variant>

namespace ks::ipc {

/// The message types. The values are part of the protocol: never renumber or
/// reuse them. A frame carries the type in 16 bits.
enum class MessageType : std::uint8_t {
    Ping = 1,           ///< Asks the peer to answer with a Pong.
    Pong = 2,           ///< Answers a Ping.
    Error = 3,          ///< Reports that something the peer sent was refused.
    Hello = 4,          ///< A client introduces itself to the supervisor.
    Welcome = 5,        ///< The supervisor answers a Hello with the engine-state segment.
    Stop = 6,           ///< Asks the receiver to fade out and stop.
    Done = 7,           ///< Answers a Stop, once the receiver has stopped.
    Ready = 8,          ///< The engine is playing. A notification, with request ID 0.
    OpenRing = 9,       ///< A client asks the supervisor for a command ring.
    RingOpened = 10,    ///< The supervisor answers an OpenRing with the ring segment.
    Attach = 11,        ///< The supervisor asks the engine to attach a ring segment.
    Attached = 12,      ///< The engine answers an Attach with the ring's client slot.
    Detach = 13,        ///< The supervisor asks the engine to detach a client slot's ring.
    Detached = 14,      ///< The engine answers a Detach once the slot is free again.
    Probe = 15,         ///< The supervisor asks a worker about a file.
    Probed = 16,        ///< A worker answers a Probe with the file's rate, channels, and length.
    Decode = 17,        ///< The supervisor asks a worker to decode the file into a track segment.
    Decoded = 18,       ///< A worker answers a Decode once decoding has ended.
    LoadFile = 19,      ///< A client asks the supervisor to load a file onto a deck.
    FileLoaded = 20,    ///< The supervisor answers a LoadFile once the engine has the track.
    LoadTrack = 21,     ///< The supervisor asks the engine to put a track segment on a deck.
    TrackLoaded = 22,   ///< The engine answers a LoadTrack once it has given the deck the track.
    TrackReleased = 23, ///< The engine tells the supervisor that no deck holds a track any more.
    UnloadDeck =
        24, ///< A client asks the supervisor, and the supervisor the engine, to unload a deck.
    DeckUnloaded = 25,    ///< Answers an UnloadDeck.
    DecodeEnded = 26,     ///< The supervisor tells a client how decoding of its load ended.
    OpenRecording = 27,   ///< A client asks the supervisor for the recording segment.
    RecordingOpened = 28, ///< The supervisor answers an OpenRecording with the segment.
    KeepAwake = 29,       ///< The supervisor tells the engine whether sleep is blocked.
    ReadFile = 30,        ///< Asks for a file's tags and audio hash: a library job.
    FileRead = 31,        ///< Answers a ReadFile with the file's tags and audio hash.
    AnalyzeFile = 32,     ///< A client asks for a file's analysis: a library job.
    Analyze = 33,         ///< The supervisor asks a worker to analyze a file into a segment.
    Analyzed = 34,        ///< A worker answers an Analyze.
    FileAnalyzed = 35,    ///< The supervisor answers an AnalyzeFile, with the segment.
    AttachUi = 36,        ///< A client says that it's the session's UI.
    UiAttached = 37,      ///< The supervisor accepts an AttachUi.
    ShowUi = 38,          ///< Asks for the UI's window to be brought to the front.
    UiShown = 39,         ///< Answers a ShowUi.
    WatchDecks = 40,      ///< A client asks which file is on each deck, now and from then on.
    DeckFiles = 41,       ///< Answers a WatchDecks, and says when that changes.
};

/// What an Error message reports. The values are part of the protocol. The
/// message carries the code in 16 bits.
enum class ErrorCode : std::uint8_t {
    /// The sender refused something the receiver sent, and is about to close
    /// the connection.
    BadMessage = 1,
    /// The sender doesn't accept that message from this peer, and carries on.
    NotSupported = 2,
    /// The sender takes that request from this peer, but can't do it now, and
    /// carries on. The peer may ask again later (specs/client-rings/spec.md
    /// requirement 4).
    Unavailable = 3,
    /// The sender won't do what was asked, for the reason in the text
    /// (specs/decode-worker/spec.md requirement 8).
    Refused = 4,
};

/// The most channels a Probed message reports.
inline constexpr std::uint32_t kMaxProbedChannels = 64;

/// The longest path a LoadFile message carries, in bytes. A path has at least
/// one byte, and starts with '/'.
inline constexpr std::size_t kMaxPathSize = 4096;

/// The longest text an Error message carries, in bytes.
inline constexpr std::size_t kMaxErrorTextSize = 1024;

/// The longest name a Hello message carries, in bytes. A name has at least
/// one byte.
inline constexpr std::size_t kMaxClientNameSize = 64;

/// The longest activation token a ShowUi carries, in bytes
/// (specs/ui-process/spec.md requirement 1).
inline constexpr std::size_t kMaxActivationTokenSize = 256;

/// The most library jobs, ReadFiles and AnalyzeFiles together, a client may
/// have waiting for their answers: the supervisor answers one more with Error
/// Unavailable (specs/library-jobs/spec.md requirement 1;
/// specs/analysis-job/spec.md requirement 22).
inline constexpr std::size_t kMaxClientLibraryJobs = 16;

/// The longest length a FileRead reports, in frames (specs/read-job/spec.md
/// requirement 4).
inline constexpr std::uint64_t kMaxReadFrames = std::uint64_t{1} << 40U;

/// The longest codec name a FileRead carries, in bytes. A name has at least
/// one byte.
inline constexpr std::size_t kMaxCodecNameSize = 32;

/// The longest tag a FileRead carries, in bytes, except the comment.
inline constexpr std::size_t kMaxTagSize = 2048;

/// The longest comment a FileRead carries, in bytes.
inline constexpr std::size_t kMaxCommentSize = 4096;

/// A FileRead's tags, in the order the message carries them
/// (specs/read-job/spec.md requirement 12).
enum class TagField : std::uint8_t {
    Title,
    Artist,
    Album,
    AlbumArtist,
    Genre,
    Comment,
    Composer,
    Remixer,
    Label,
    Grouping,
    Year,
    TrackNumber,
    Bpm,
    Key,
};

/// How many tags a FileRead carries.
inline constexpr std::size_t kTagFieldCount = 14;

/// The longest text `field` may hold, in bytes.
[[nodiscard]] constexpr std::size_t max_tag_size(TagField field) noexcept {
    return field == TagField::Comment ? kMaxCommentSize : kMaxTagSize;
}

/// The lowest BPM a grid in an analysis may have (specs/analysis-job/spec.md
/// requirement 15).
inline constexpr double kMinAnalysisBpm = 10.0;
/// The highest BPM a grid in an analysis may have.
inline constexpr double kMaxAnalysisBpm = 1'000.0;
/// The range of an analysis's integrated loudness, in LUFS.
inline constexpr double kMinIntegratedLoudness = -200.0;
inline constexpr double kMaxIntegratedLoudness = 20.0;
/// The most an analysis's loudness range may be, in LU. The least is 0.
inline constexpr double kMaxLoudnessRange = 200.0;
/// The range of an analysis's true peak, in dBTP.
inline constexpr double kMinTruePeak = -200.0;
inline constexpr double kMaxTruePeak = 40.0;

/// The bodies of the message types.
namespace msg {

struct Ping {
    friend bool operator==(const Ping&, const Ping&) = default;
};

struct Pong {
    friend bool operator==(const Pong&, const Pong&) = default;
};

struct Error {
    ErrorCode code = ErrorCode::BadMessage;
    std::string text; ///< UTF-8, up to kMaxErrorTextSize bytes.

    friend bool operator==(const Error&, const Error&) = default;
};

/// A client's first message to the supervisor.
struct Hello {
    std::string name; ///< UTF-8, 1 to kMaxClientNameSize bytes, for reports.

    friend bool operator==(const Hello&, const Hello&) = default;
};

/// The supervisor's answer to a Hello. Its one descriptor is the
/// engine-state segment, which the client maps read-only.
struct Welcome {
    friend bool operator==(const Welcome&, const Welcome&) = default;
};

/// Asks the receiver to fade out and stop: a client asks the supervisor, and
/// the supervisor asks the engine.
struct Stop {
    friend bool operator==(const Stop&, const Stop&) = default;
};

/// Answers a Stop, once the receiver has stopped.
struct Done {
    friend bool operator==(const Done&, const Done&) = default;
};

/// The engine tells the supervisor that it's playing.
struct Ready {
    friend bool operator==(const Ready&, const Ready&) = default;
};

/// A client asks the supervisor for a command ring.
struct OpenRing {
    friend bool operator==(const OpenRing&, const OpenRing&) = default;
};

/// The supervisor's answer to an OpenRing. Its one descriptor is the
/// command-ring segment, which the client maps read-write.
struct RingOpened {
    std::uint32_t slot = 0; ///< The ring's client slot, below kStateClients.

    friend bool operator==(const RingOpened&, const RingOpened&) = default;
};

/// The supervisor asks the engine to attach a ring, in a given client slot
/// (specs/engine-restart/spec.md requirement 6). Its one descriptor is the
/// command-ring segment.
struct Attach {
    std::uint32_t slot = 0; ///< The slot the ring must take, below kStateClients.

    friend bool operator==(const Attach&, const Attach&) = default;
};

/// The engine's answer to an Attach.
struct Attached {
    std::uint32_t slot = 0; ///< The ring's client slot, below kStateClients.

    friend bool operator==(const Attached&, const Attached&) = default;
};

/// The supervisor asks the engine to detach a client slot's ring.
struct Detach {
    std::uint32_t slot = 0; ///< Below kStateClients.

    friend bool operator==(const Detach&, const Detach&) = default;
};

/// The engine's answer to a Detach, once the slot is free again.
struct Detached {
    friend bool operator==(const Detached&, const Detached&) = default;
};

/// The supervisor asks a worker about a file. Its one descriptor is the file,
/// open for reading.
struct Probe {
    friend bool operator==(const Probe&, const Probe&) = default;
};

/// A worker's answer to a Probe.
struct Probed {
    /// The file's rate in Hz, from kMinTrackRate to kMaxTrackRate.
    std::uint32_t sample_rate = 0;
    /// The file's channels, from 1 to kMaxProbedChannels.
    std::uint32_t channels = 0;
    /// The file's length in frames as the decoder estimates it before
    /// decoding, at most kMaxTrackFrames; 0 if it can't.
    std::uint64_t estimated_frames = 0;

    friend bool operator==(const Probed&, const Probed&) = default;
};

/// The supervisor asks a worker to decode the file it probed. Its one
/// descriptor is the track segment.
struct Decode {
    /// The most frames to decode, from 1 to kMaxTrackFrames.
    std::uint64_t max_frames = 0;

    friend bool operator==(const Decode&, const Decode&) = default;
};

/// A worker's answer to a Decode, once decoding has ended.
struct Decoded {
    /// The frames decoded, at most kMaxTrackFrames.
    std::uint64_t frames = 0;
    /// How decoding ended: any TrackStatus but Decoding.
    TrackStatus status = TrackStatus::Complete;

    friend bool operator==(const Decoded&, const Decoded&) = default;
};

/// A client asks the supervisor to load a file onto a deck.
struct LoadFile {
    /// The deck's index, below kStateDecks.
    std::uint32_t deck = 0;
    /// An absolute path: UTF-8, 1 to kMaxPathSize bytes, starting with '/'.
    std::string path;

    friend bool operator==(const LoadFile&, const LoadFile&) = default;
};

/// The supervisor's answer to a LoadFile, once the engine has the track. The
/// rate and the estimate are what the worker probed.
struct FileLoaded {
    /// The track's ID, never 0: the deck's state block reports it.
    std::uint64_t track_id = 0;
    /// The file's rate in Hz, from kMinTrackRate to kMaxTrackRate.
    std::uint32_t sample_rate = 0;
    /// The file's length in frames as the decoder estimated it, at most
    /// kMaxTrackFrames; 0 if it couldn't.
    std::uint64_t estimated_frames = 0;

    friend bool operator==(const FileLoaded&, const FileLoaded&) = default;
};

/// The supervisor asks the engine to put a track on a deck. Its one
/// descriptor is the track segment, which the engine maps read-only.
struct LoadTrack {
    /// The track's ID, never 0.
    std::uint64_t track_id = 0;
    /// The deck's index, below kStateDecks.
    std::uint32_t deck = 0;
    /// The track's rate in Hz, from kMinTrackRate to kMaxTrackRate.
    std::uint32_t sample_rate = 0;

    friend bool operator==(const LoadTrack&, const LoadTrack&) = default;
};

/// The engine's answer to a LoadTrack, once it has given the deck the track.
struct TrackLoaded {
    friend bool operator==(const TrackLoaded&, const TrackLoaded&) = default;
};

/// The engine tells the supervisor that no deck holds a track any more, and
/// that it has unmapped the track's segment. A notification, with request
/// ID 0.
struct TrackReleased {
    /// The track's ID, never 0.
    std::uint64_t track_id = 0;

    friend bool operator==(const TrackReleased&, const TrackReleased&) = default;
};

/// Asks the receiver to unload a deck: a client asks the supervisor, and the
/// supervisor asks the engine.
struct UnloadDeck {
    /// The deck's index, below kStateDecks.
    std::uint32_t deck = 0;

    friend bool operator==(const UnloadDeck&, const UnloadDeck&) = default;
};

/// Answers an UnloadDeck, once the deck is unloading.
struct DeckUnloaded {
    friend bool operator==(const DeckUnloaded&, const DeckUnloaded&) = default;
};

/// The supervisor tells the client that asked for a load how decoding ended.
/// A notification, with request ID 0, sent after the load's FileLoaded.
struct DecodeEnded {
    /// The track's ID, never 0.
    std::uint64_t track_id = 0;
    /// The frames decoded, at most kMaxTrackFrames.
    std::uint64_t frames = 0;
    /// How decoding ended: any TrackStatus but Decoding.
    TrackStatus status = TrackStatus::Complete;

    friend bool operator==(const DecodeEnded&, const DecodeEnded&) = default;
};

/// A client asks the supervisor for the recording segment
/// (specs/engine-restart/spec.md requirement 17).
struct OpenRecording {
    friend bool operator==(const OpenRecording&, const OpenRecording&) = default;
};

/// The supervisor's answer to an OpenRecording. Its one descriptor is the
/// recording segment, which the client maps read-only.
struct RecordingOpened {
    friend bool operator==(const RecordingOpened&, const RecordingOpened&) = default;
};

/// Whether the supervisor keeps the machine awake (KeepAwake). The values
/// are part of the protocol; the message carries them in 8 bits.
enum class KeepAwakeState : std::uint8_t {
    Blocked = 1,    ///< Sleep is blocked: the inhibitor runs.
    NotBlocked = 2, ///< Sleep isn't blocked.
};

/// The supervisor tells the engine whether the machine is kept awake, when
/// that changes and after each Ready (specs/health-checks/spec.md
/// requirement 26). A notification, with request ID 0.
struct KeepAwake {
    KeepAwakeState state = KeepAwakeState::NotBlocked;

    friend bool operator==(const KeepAwake&, const KeepAwake&) = default;
};

/// Asks for a library job: read a file's tags and hash its audio. Its one
/// descriptor is the file, open for reading only. A client sends it to the
/// supervisor, which answers with a FileRead or an Error once the job has
/// ended (specs/library-jobs/spec.md requirements 1 and 3), and the supervisor
/// sends it to a worker started with --library.
struct ReadFile {
    friend bool operator==(const ReadFile&, const ReadFile&) = default;
};

/// The answer to a ReadFile (specs/read-job/spec.md requirement 13): what
/// read_identity() and read_tags() found. A worker sends it, and no field
/// is trusted until decode() has checked it.
struct FileRead {
    /// The audio hash, XXH3-128, as its low and high halves.
    std::uint64_t hash_low = 0;
    std::uint64_t hash_high = 0;
    /// What the hash covers, never 0: kAudioHashVersion in ks::decode.
    std::uint32_t hash_version = 0;
    /// The stream's rate in Hz, from kMinTrackRate to kMaxTrackRate.
    std::uint32_t sample_rate = 0;
    /// The stream's channels, from 1 to kMaxProbedChannels.
    std::uint32_t channels = 0;
    /// The stream's length in frames, at most kMaxReadFrames.
    std::uint64_t frames = 0;
    /// FFmpeg's name for the codec: UTF-8, 1 to kMaxCodecNameSize bytes.
    std::string codec;
    /// The tags, indexed by TagField: UTF-8, each at most
    /// max_tag_size() bytes, and possibly empty.
    std::array<std::string, kTagFieldCount> tags;

    friend bool operator==(const FileRead&, const FileRead&) = default;
};

/// Asks for a library job: analyze a file. Its one descriptor is the file,
/// open for reading only. A client sends it to the supervisor, which answers
/// with a FileAnalyzed or an Error once the job has ended
/// (specs/analysis-job/spec.md requirements 14 and 22).
struct AnalyzeFile {
    friend bool operator==(const AnalyzeFile&, const AnalyzeFile&) = default;
};

/// The supervisor asks a worker started with --library to analyze a file. Its
/// two descriptors are the file, open for reading only, and then the analysis
/// segment, which the worker maps read-write (requirements 14 and 18).
struct Analyze {
    friend bool operator==(const Analyze&, const Analyze&) = default;
};

/// What an analysis found, apart from the beats and the waveform, which are in
/// the analysis segment (specs/analysis-job/spec.md requirement 15). A worker
/// sends it, and no field is trusted until decode() has checked it. A value
/// that is absent is 0.
struct Analysis {
    /// The audio hash of what was analyzed, XXH3-128, as its low and high
    /// halves, and kAudioHashVersion in ks::decode, never 0.
    std::uint64_t hash_low = 0;
    std::uint64_t hash_high = 0;
    std::uint32_t hash_version = 0;
    /// The analyzers' versions, never 0 (<ks/analysis/versions.h>).
    std::uint32_t beats_version = 0;
    std::uint32_t loudness_version = 0;
    std::uint32_t waveform_version = 0;
    /// The track's rate in Hz, from kMinTrackRate to kMaxTrackRate.
    std::uint32_t sample_rate = 0;
    /// The frames decoded, at most kMaxTrackFrames.
    std::uint64_t frames = 0;
    /// The grid, as found, not folded: a BPM from kMinAnalysisBpm to
    /// kMaxAnalysisBpm, and the first beat's frame, from 0 to `frames`.
    bool has_grid = false;
    double bpm = 0.0;
    double first_beat = 0.0;
    /// How many beats the segment holds: at most kMaxAnalysisBeats, and at
    /// most `frames`.
    std::uint64_t beats = 0;
    /// Integrated loudness in LUFS, from kMinIntegratedLoudness to
    /// kMaxIntegratedLoudness.
    bool has_integrated = false;
    double integrated = 0.0;
    /// Loudness range in LU, from 0 to kMaxLoudnessRange.
    double range = 0.0;
    /// True peak in dBTP, from kMinTruePeak to kMaxTruePeak.
    bool has_true_peak = false;
    double true_peak = 0.0;
    /// waveform_frames_per_point(sample_rate).
    std::uint32_t frames_per_point = 0;
    /// How many waveform points the segment holds:
    /// waveform_points(frames, frames_per_point).
    std::uint64_t points = 0;

    friend bool operator==(const Analysis&, const Analysis&) = default;
};

/// A worker's answer to an Analyze, once the segment holds the beats and the
/// waveform.
struct Analyzed {
    Analysis analysis;

    friend bool operator==(const Analyzed&, const Analyzed&) = default;
};

/// The supervisor's answer to an AnalyzeFile, sent once the worker has been
/// reaped (requirement 13). Its one descriptor is the analysis segment, which
/// the client maps read-only, and reads through read_analysis() in ks::client.
struct FileAnalyzed {
    Analysis analysis;

    friend bool operator==(const FileAnalyzed&, const FileAnalyzed&) = default;
};

/// A client says that it's the session's UI (specs/ui-process/spec.md
/// requirement 3).
struct AttachUi {
    friend bool operator==(const AttachUi&, const AttachUi&) = default;
};

/// The supervisor's answer to an AttachUi: this client is the UI.
struct UiAttached {
    friend bool operator==(const UiAttached&, const UiAttached&) = default;
};

/// Asks for the UI's window to be brought to the front: a client asks the
/// supervisor, and the supervisor asks the UI.
struct ShowUi {
    /// What the desktop gave the program that asks, in XDG_ACTIVATION_TOKEN,
    /// or empty: UTF-8, up to kMaxActivationTokenSize bytes.
    std::string token;

    friend bool operator==(const ShowUi&, const ShowUi&) = default;
};

/// Answers a ShowUi, once the window has been asked to come to the front.
struct UiShown {
    friend bool operator==(const UiShown&, const UiShown&) = default;
};

/// A client asks which file is on each deck, now and whenever that changes.
struct WatchDecks {
    friend bool operator==(const WatchDecks&, const WatchDecks&) = default;
};

/// The track on a deck, as the supervisor knows it.
struct DeckFile {
    /// The track's ID; 0 for an empty deck.
    std::uint64_t track_id = 0;
    /// The file's path, as in LoadFile; empty for an empty deck.
    std::string path;

    friend bool operator==(const DeckFile&, const DeckFile&) = default;
};

/// The file on each deck: the answer to a WatchDecks, and then, with request
/// ID 0, sent whenever it changes (specs/ui-process/spec.md requirement 4).
struct DeckFiles {
    std::array<DeckFile, kStateDecks> decks;

    friend bool operator==(const DeckFiles&, const DeckFiles&) = default;
};

} // namespace msg

/// A message: its request ID and its body.
struct Message {
    std::uint32_t request_id = 0;
    std::variant<msg::Ping, msg::Pong, msg::Error, msg::Hello, msg::Welcome, msg::Stop, msg::Done,
                 msg::Ready, msg::OpenRing, msg::RingOpened, msg::Attach, msg::Attached,
                 msg::Detach, msg::Detached, msg::Probe, msg::Probed, msg::Decode, msg::Decoded,
                 msg::LoadFile, msg::FileLoaded, msg::LoadTrack, msg::TrackLoaded,
                 msg::TrackReleased, msg::UnloadDeck, msg::DeckUnloaded, msg::DecodeEnded,
                 msg::OpenRecording, msg::RecordingOpened, msg::KeepAwake, msg::ReadFile,
                 msg::FileRead, msg::AnalyzeFile, msg::Analyze, msg::Analyzed, msg::FileAnalyzed,
                 msg::AttachUi, msg::UiAttached, msg::ShowUi, msg::UiShown, msg::WatchDecks,
                 msg::DeckFiles>
        body;

    friend bool operator==(const Message&, const Message&) = default;
};

/// Why a frame isn't a valid message (requirement 22).
enum class MessageError : std::uint8_t {
    UnknownType,    ///< Not a MessageType.
    ShortBody,      ///< The body ends before its last field does.
    LongBody,       ///< Bytes are left over after the last field.
    BadField,       ///< A field's value is invalid, such as text that isn't UTF-8.
    WrongFdCount,   ///< The type carries a different number of descriptors.
    WrongRequestId, ///< A request or reply with ID 0, or a notification with one.
};

/// The message in `frame`, or why it isn't one. A function of the frame's
/// type, request ID, descriptor count, and body alone.
[[nodiscard]] std::expected<Message, MessageError> decode(const Frame& frame);

/// The frame for `message`, or why it can't be sent (the same checks decode()
/// makes). The encoding is canonical: encode(decode(frame)) gives back
/// `frame`.
[[nodiscard]] std::expected<Frame, MessageError> encode(const Message& message);

} // namespace ks::ipc
