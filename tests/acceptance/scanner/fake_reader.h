// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// The fake reader of specs/scanner/spec.md's acceptance tests: a
// ks::library::Reader that answers in this process, instead of kool_spin,
// from the file it's given. The tests and the helper program share it, so it
// uses no test framework.
//
// A script is a text file, named as music, whose first line is
// "ks-fake-scan", then one setting per line:
//
//   audio <name>       the audio: files with the same name have the same hash
//   codec <name>       the codec (default "mp3")
//   rate <hz>          the rate (default 44100)
//   channels <n>       the channels (default 2)
//   frames <n>         the frames (default 441000)
//   tag <index> <text> tag <index>, in TagField's order (default empty)
//   refuse <text>      answers Error Refused with <text>
//   unavailable <n>    answers Error Unavailable to the first <n> asks for
//                      this path, then as the rest says
//   not-supported      answers Error NotSupported
//   hold               holds the answer until FakeState::release()
//   pad <text>         nothing: changes the file's bytes, and nothing else
//
// A file that isn't a script is refused, as ks-worker refuses a file it can't
// read. The fake records each ask: the path the descriptor is open at, how it
// was opened, and when.

#include <ks/ipc/messages.h>
#include <ks/library/scan.h>

#include <fcntl.h>
#include <sys/types.h>
#include <unistd.h>

#include <array>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <exception>
#include <expected>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#ifdef __APPLE__
#include <sys/param.h>
#endif

namespace ks::scanner::test {

inline constexpr std::string_view kScriptMagic = "ks-fake-scan";

/// What a script says.
struct Script {
    std::string audio = "audio";
    std::string codec = "mp3";
    std::uint32_t rate = 44'100;
    std::uint32_t channels = 2;
    std::uint64_t frames = 441'000;
    std::array<std::string, ipc::kTagFieldCount> tags{};
    std::optional<std::string> refuse;
    int unavailable = 0;
    bool not_supported = false;
    bool hold = false;
    std::string pad;
};

/// `script` as a file's text.
inline std::string text_of(const Script& script) {
    std::string text = std::string{kScriptMagic} + "\n";
    text += "audio " + script.audio + "\n";
    text += "codec " + script.codec + "\n";
    text += "rate " + std::to_string(script.rate) + "\n";
    text += "channels " + std::to_string(script.channels) + "\n";
    text += "frames " + std::to_string(script.frames) + "\n";
    std::size_t index = 0;
    for (const std::string& tag : script.tags) {
        if (!tag.empty()) {
            text += "tag " + std::to_string(index) + " " + tag + "\n";
        }
        ++index;
    }
    if (script.refuse) {
        text += "refuse " + *script.refuse + "\n";
    }
    if (script.unavailable > 0) {
        text += "unavailable " + std::to_string(script.unavailable) + "\n";
    }
    if (script.not_supported) {
        text += "not-supported\n";
    }
    if (script.hold) {
        text += "hold\n";
    }
    if (!script.pad.empty()) {
        text += "pad " + script.pad + "\n";
    }
    return text;
}

/// Applies the setting `key` with `value` to `script`. False if there's no
/// such setting, or its value is wrong.
inline bool apply_setting(Script& script, const std::string& key, const std::string& value) {
    try {
        if (key == "audio") {
            script.audio = value;
        } else if (key == "codec") {
            script.codec = value;
        } else if (key == "rate") {
            script.rate = static_cast<std::uint32_t>(std::stoul(value));
        } else if (key == "channels") {
            script.channels = static_cast<std::uint32_t>(std::stoul(value));
        } else if (key == "frames") {
            script.frames = std::stoull(value);
        } else if (key == "tag") {
            const std::size_t gap = value.find(' ');
            const std::size_t index = std::stoul(value.substr(0, gap));
            if (index >= ipc::kTagFieldCount) {
                return false;
            }
            std::span{script.tags}[index] =
                gap == std::string::npos ? std::string{} : value.substr(gap + 1);
        } else if (key == "refuse") {
            script.refuse = value;
        } else if (key == "unavailable") {
            script.unavailable = std::stoi(value);
        } else if (key == "not-supported") {
            script.not_supported = true;
        } else if (key == "hold") {
            script.hold = true;
        } else if (key != "pad") {
            return false;
        }
    } catch (const std::exception&) {
        return false;
    }
    return true;
}

/// The script in `text`, or nothing if it isn't one.
inline std::optional<Script> parse_script(const std::string& text) {
    std::istringstream in{text};
    std::string line;
    if (!std::getline(in, line) || line != kScriptMagic) {
        return std::nullopt;
    }
    Script script;
    script.audio.clear();
    while (std::getline(in, line)) {
        const std::size_t space = line.find(' ');
        const std::string key = line.substr(0, space);
        const std::string value = space == std::string::npos ? "" : line.substr(space + 1);
        if (!apply_setting(script, key, value)) {
            return std::nullopt;
        }
    }
    if (script.audio.empty()) {
        return std::nullopt;
    }
    return script;
}

/// FNV-1a, 64 bits.
inline std::uint64_t fnv1a(std::string_view text) {
    std::uint64_t hash = 0xCBF29CE484222325ULL;
    for (const char c : text) {
        hash ^= static_cast<unsigned char>(c);
        hash *= 0x100000001B3ULL;
    }
    return hash;
}

/// The hash the fake gives the audio `name`, as its low and high halves.
inline std::uint64_t hash_low(std::string_view name) {
    return fnv1a(std::string{"low "} + std::string{name});
}
inline std::uint64_t hash_high(std::string_view name) {
    return fnv1a(std::string{"high "} + std::string{name});
}

/// The 16 bytes requirement 2 stores for the audio `name`: the high half,
/// then the low, each big-endian.
inline std::array<std::uint8_t, 16> stored_hash(std::string_view name) {
    std::array<std::uint8_t, 16> bytes{};
    const std::uint64_t high = hash_high(name);
    const std::uint64_t low = hash_low(name);
    for (std::size_t i = 0; i < 8; ++i) {
        const auto shift = static_cast<unsigned>(56 - (8 * i));
        std::span{bytes}[i] = static_cast<std::uint8_t>((high >> shift) & 0xFFU);
        std::span{bytes}[i + 8] = static_cast<std::uint8_t>((low >> shift) & 0xFFU);
    }
    return bytes;
}

/// The path the descriptor `file` is open at, or empty.
inline std::string path_of(int file) {
#ifdef __APPLE__
    std::array<char, MAXPATHLEN> buffer{};
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg): fcntl() is variadic
    if (::fcntl(file, F_GETPATH, buffer.data()) != 0) {
        return {};
    }
    return std::string{buffer.data()};
#else
    std::array<char, 8192> buffer{};
    const std::string link = "/proc/self/fd/" + std::to_string(file);
    const ssize_t length = ::readlink(link.c_str(), buffer.data(), buffer.size());
    if (length <= 0 || static_cast<std::size_t>(length) >= buffer.size()) {
        return {};
    }
    return std::string{buffer.data(), static_cast<std::size_t>(length)};
#endif
}

/// The bytes that can be read through `file`, from its start.
inline std::string read_all(int file) {
    std::string text;
    std::array<char, 4096> buffer{};
    off_t offset = 0;
    for (;;) {
        const ssize_t got = ::pread(file, buffer.data(), buffer.size(), offset);
        if (got < 0 && errno == EINTR) {
            continue;
        }
        if (got <= 0) {
            return text;
        }
        text.append(buffer.data(), static_cast<std::size_t>(got));
        offset += got;
    }
}

/// One ask: start_read() with a descriptor.
struct Ask {
    /// The path the descriptor is open at.
    std::string path;
    /// Opened for reading only, and with O_NONBLOCK.
    bool read_only = false;
    bool nonblocking = false;
    std::chrono::steady_clock::time_point when;
};

/// What the fake readers that a FakeState makes share: every ask, the
/// answers owed, and the held ones.
class FakeState {
public:
    /// What a Reader::start_read() does.
    std::uint32_t start(int file) {
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg): fcntl() is variadic
        const int flags = ::fcntl(file, F_GETFL);
        Ask ask{.path = path_of(file),
                .read_only = flags >= 0 && (flags & O_ACCMODE) == O_RDONLY,
                .nonblocking = flags >= 0 && (flags & O_NONBLOCK) != 0,
                .when = std::chrono::steady_clock::now()};
        const std::optional<Script> script = parse_script(read_all(file));

        const std::scoped_lock lock{mutex_};
        const std::uint32_t id = next_id_++;
        library::ReadAnswer answer{.request_id = id, .result = {}};
        bool hold = false;
        if (!script) {
            answer.result = std::unexpected{
                ipc::msg::Error{.code = ipc::ErrorCode::Refused, .text = "not a script"}};
        } else if (unavailable_given_[ask.path] < script->unavailable) {
            ++unavailable_given_[ask.path];
            answer.result = std::unexpected{
                ipc::msg::Error{.code = ipc::ErrorCode::Unavailable, .text = "busy"}};
        } else if (script->not_supported) {
            answer.result = std::unexpected{
                ipc::msg::Error{.code = ipc::ErrorCode::NotSupported, .text = "stopping"}};
        } else if (script->refuse) {
            answer.result = std::unexpected{
                ipc::msg::Error{.code = ipc::ErrorCode::Refused, .text = *script->refuse}};
        } else {
            answer.result = ipc::msg::FileRead{.hash_low = hash_low(script->audio),
                                               .hash_high = hash_high(script->audio),
                                               .hash_version = 2,
                                               .sample_rate = script->rate,
                                               .channels = script->channels,
                                               .frames = script->frames,
                                               .codec = script->codec,
                                               .tags = script->tags};
        }
        hold = script && script->hold && !released_;
        if (hold) {
            held_.push_back(std::move(answer));
        } else {
            ready_.push_back(std::move(answer));
        }
        asks_.push_back(std::move(ask));
        changed_.notify_all();
        return id;
    }

    /// What a Reader::next_read() does.
    std::expected<library::ReadAnswer, library::ReaderFailure>
    next(std::chrono::milliseconds timeout) {
        std::unique_lock lock{mutex_};
        if (ready_.empty() && held_.empty()) {
            return std::unexpected{library::ReaderFailure{.error = library::ReaderError::Other,
                                                          .message = "no answer is owed"}};
        }
        if (!changed_.wait_for(lock, timeout, [this] { return !ready_.empty(); })) {
            return std::unexpected{library::ReaderFailure{.error = library::ReaderError::Timeout,
                                                          .message = "no answer yet"}};
        }
        library::ReadAnswer answer = std::move(ready_.front());
        ready_.pop_front();
        return answer;
    }

    /// Lets every held answer go, and holds none from now on.
    void release() {
        const std::scoped_lock lock{mutex_};
        released_ = true;
        for (library::ReadAnswer& answer : held_) {
            ready_.push_back(std::move(answer));
        }
        held_.clear();
        changed_.notify_all();
    }

    /// How many answers are held.
    [[nodiscard]] std::size_t holding() const {
        const std::scoped_lock lock{mutex_};
        return held_.size();
    }

    /// Every ask so far, in order.
    [[nodiscard]] std::vector<Ask> asks() const {
        const std::scoped_lock lock{mutex_};
        return asks_;
    }

    /// Forgets the asks so far.
    void clear_asks() {
        const std::scoped_lock lock{mutex_};
        asks_.clear();
    }

    /// How many times a Connect from connect() has been called.
    [[nodiscard]] int connects() const {
        const std::scoped_lock lock{mutex_};
        return connects_;
    }

    void count_connect() {
        const std::scoped_lock lock{mutex_};
        ++connects_;
    }

private:
    mutable std::mutex mutex_;
    std::condition_variable changed_;
    std::uint32_t next_id_ = 1;
    std::deque<library::ReadAnswer> ready_;
    std::vector<library::ReadAnswer> held_;
    bool released_ = false;
    std::map<std::string, int> unavailable_given_;
    std::vector<Ask> asks_;
    int connects_ = 0;
};

/// A reader that answers from a FakeState.
class FakeReader final : public library::Reader {
public:
    explicit FakeReader(std::shared_ptr<FakeState> state) : state_{std::move(state)} {}

    std::expected<std::uint32_t, library::ReaderFailure> start_read(int file) override {
        return state_->start(file);
    }

    std::expected<library::ReadAnswer, library::ReaderFailure>
    next_read(std::chrono::milliseconds timeout) override {
        return state_->next(timeout);
    }

private:
    std::shared_ptr<FakeState> state_;
};

/// A Connect that counts its calls in `state`, and gives a FakeReader.
inline library::Connect fake_connect(const std::shared_ptr<FakeState>& state) {
    return [state]() -> std::expected<std::unique_ptr<library::Reader>, std::string> {
        state->count_connect();
        return std::make_unique<FakeReader>(state);
    };
}

} // namespace ks::scanner::test
