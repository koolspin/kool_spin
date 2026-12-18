// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// The fake analyst of specs/analysis-storage/spec.md's acceptance tests: a
// ks::library::Analyst that answers in this process, instead of kool_spin.
// The tests and the helper program share it, so it uses no test framework.
//
// The music files are the scanner's fake scripts (fake_reader.h), so that a
// scan with the fake reader fills the library first. How a file's analysis
// goes is in a sidecar beside it, `<file>.analysis`, which isn't music, so
// that a test can change it without changing the file's status. Without a
// sidecar, the analysis is the default Sidecar's. A sidecar holds one
// setting per line:
//
//   bpm <bpm>           the grid's BPM as found (default 120)
//   no-grid             no grid
//   beats <n>           at most this many beats (default 8)
//   integrated <lufs>   the integrated loudness (default -9.5)
//   no-integrated       no integrated loudness
//   range <lu>          the loudness range (default 6)
//   true-peak <dbtp>    the true peak (default -0.5)
//   no-true-peak        no true peak
//   audio <name>        reports the hash of the audio <name>, not the script's
//   versions <b> <l> <w>  reports these versions, not the state's
//   refuse <text>       answers Error Refused with <text>
//   invalid <text>      answers Error Refused with `invalid analysis: <text>`,
//                       as ks-library's analyst does for a segment that
//                       read_analysis() refuses
//   unavailable <n>     answers Error Unavailable to the first <n> asks for
//                       this path, then as the rest says
//   not-supported       answers Error NotSupported
//   hold                holds the answer until FakeAnalystState::release()
//
// The beats and the points follow from the script's audio name, rate, and
// frames (fake_analysis()), so a test can work out every byte of a cache
// file. A file that isn't a script is refused, as ks-worker refuses a file it
// can't decode. The fake records each ask: the path the descriptor is open
// at, how it was opened, and when.

#include <ks/analysis/results.h>
#include <ks/ipc/analysis_segment.h>
#include <ks/ipc/messages.h>
#include <ks/library/analyze.h>
#include <ks/library/scan.h>

#include "fake_reader.h"
#include <fcntl.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <exception>
#include <expected>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ks::analysis_storage::test {

using scanner::test::Ask;
using scanner::test::Script;

/// A sidecar's name: the music file's, with this added.
inline constexpr std::string_view kSidecarSuffix = ".analysis";

/// What a sidecar says.
struct Sidecar {
    std::optional<double> bpm = 120.0;
    std::uint64_t beats = 8;
    std::optional<double> integrated = -9.5;
    double range = 6.0;
    std::optional<double> true_peak = -0.5;
    std::optional<std::string> audio = std::nullopt;
    std::optional<library::AnalyzerVersions> versions = std::nullopt;
    std::optional<std::string> refuse = std::nullopt;
    std::optional<std::string> invalid = std::nullopt;
    int unavailable = 0;
    bool not_supported = false;
    bool hold = false;
};

/// The sidecar of the music file at `path`.
inline std::filesystem::path sidecar_path(const std::filesystem::path& path) {
    return std::filesystem::path{path.string() + std::string{kSidecarSuffix}};
}

/// `sidecar` as a file's text.
inline std::string text_of(const Sidecar& sidecar) {
    std::ostringstream out;
    out.precision(17);
    if (sidecar.bpm) {
        out << "bpm " << *sidecar.bpm << "\n";
    } else {
        out << "no-grid\n";
    }
    out << "beats " << sidecar.beats << "\n";
    if (sidecar.integrated) {
        out << "integrated " << *sidecar.integrated << "\n";
    } else {
        out << "no-integrated\n";
    }
    out << "range " << sidecar.range << "\n";
    if (sidecar.true_peak) {
        out << "true-peak " << *sidecar.true_peak << "\n";
    } else {
        out << "no-true-peak\n";
    }
    if (sidecar.audio) {
        out << "audio " << *sidecar.audio << "\n";
    }
    if (sidecar.versions) {
        out << "versions " << sidecar.versions->beats << " " << sidecar.versions->loudness << " "
            << sidecar.versions->waveform << "\n";
    }
    if (sidecar.refuse) {
        out << "refuse " << *sidecar.refuse << "\n";
    }
    if (sidecar.invalid) {
        out << "invalid " << *sidecar.invalid << "\n";
    }
    if (sidecar.unavailable > 0) {
        out << "unavailable " << sidecar.unavailable << "\n";
    }
    if (sidecar.not_supported) {
        out << "not-supported\n";
    }
    if (sidecar.hold) {
        out << "hold\n";
    }
    return out.str();
}

/// Writes `sidecar` beside the music file at `path`.
inline void write_sidecar(const std::filesystem::path& path, const Sidecar& sidecar) {
    std::ofstream out{sidecar_path(path), std::ios::binary | std::ios::trunc};
    out << text_of(sidecar);
}

/// The sidecar beside the music file at `path`: the default if there's none,
/// and nothing if it can't be parsed.
inline std::optional<Sidecar> read_sidecar(const std::filesystem::path& path) {
    std::ifstream in{sidecar_path(path), std::ios::binary};
    Sidecar sidecar;
    if (!in) {
        return sidecar;
    }
    std::string line;
    try {
        while (std::getline(in, line)) {
            const std::size_t space = line.find(' ');
            const std::string key = line.substr(0, space);
            const std::string value = space == std::string::npos ? "" : line.substr(space + 1);
            if (key == "bpm") {
                sidecar.bpm = std::stod(value);
            } else if (key == "no-grid") {
                sidecar.bpm.reset();
            } else if (key == "beats") {
                sidecar.beats = std::stoull(value);
            } else if (key == "integrated") {
                sidecar.integrated = std::stod(value);
            } else if (key == "no-integrated") {
                sidecar.integrated.reset();
            } else if (key == "range") {
                sidecar.range = std::stod(value);
            } else if (key == "true-peak") {
                sidecar.true_peak = std::stod(value);
            } else if (key == "no-true-peak") {
                sidecar.true_peak.reset();
            } else if (key == "audio") {
                sidecar.audio = value;
            } else if (key == "versions") {
                std::istringstream numbers{value};
                library::AnalyzerVersions versions;
                if (!(numbers >> versions.beats >> versions.loudness >> versions.waveform)) {
                    return std::nullopt;
                }
                sidecar.versions = versions;
            } else if (key == "refuse") {
                sidecar.refuse = value;
            } else if (key == "invalid") {
                sidecar.invalid = value;
            } else if (key == "unavailable") {
                sidecar.unavailable = std::stoi(value);
            } else if (key == "not-supported") {
                sidecar.not_supported = true;
            } else if (key == "hold") {
                sidecar.hold = true;
            } else {
                return std::nullopt;
            }
        }
    } catch (const std::exception&) {
        return std::nullopt;
    }
    return sidecar;
}

/// The analysis the fake gives a file with `script` and `sidecar`, answered
/// with `versions` unless the sidecar names others:
/// - the hash is the script's audio's (or the sidecar's `audio`), version 2;
/// - the rate and frames are the script's;
/// - the beats are half a second apart, from a first beat that follows the
///   audio's name (below 1,000 frames), at most the sidecar's count, each
///   below the frames;
/// - the grid, if any, has the sidecar's BPM, and the first beat's frame;
/// - each point's bands follow the audio's name and the point's number.
inline library::AnalyzedFile fake_analysis(const Script& script, const Sidecar& sidecar,
                                           const library::AnalyzerVersions& versions) {
    const std::string audio = sidecar.audio.value_or(script.audio);
    const library::AnalyzerVersions reported = sidecar.versions.value_or(versions);
    const std::uint64_t seed = scanner::test::fnv1a(audio);

    analysis::Analysis found;
    found.frames = script.frames;
    const std::uint64_t first = seed % 1'000;
    const std::uint64_t gap = std::max<std::uint64_t>(script.rate / 2, 1);
    for (std::uint64_t beat = first; beat < script.frames && found.beats.size() < sidecar.beats;
         beat += gap) {
        found.beats.push_back(beat);
    }
    if (sidecar.bpm) {
        found.grid = analysis::Grid{
            .bpm = *sidecar.bpm,
            .first_beat = found.beats.empty() ? 0.0 : static_cast<double>(found.beats.front())};
    }
    found.loudness = analysis::Loudness{
        .integrated = sidecar.integrated, .range = sidecar.range, .true_peak = sidecar.true_peak};
    found.waveform.frames_per_point = ipc::waveform_frames_per_point(script.rate);
    const std::uint64_t points =
        ipc::waveform_points(script.frames, found.waveform.frames_per_point);
    found.waveform.points.reserve(points);
    for (std::uint64_t i = 0; i < points; ++i) {
        found.waveform.points.push_back(ipc::WaveformPoint{
            .low = static_cast<std::uint8_t>((seed + i) & 0xFFU),
            .mid = static_cast<std::uint8_t>(((seed >> 8U) + (3 * i)) & 0xFFU),
            .high = static_cast<std::uint8_t>(((seed >> 16U) + (7 * i)) & 0xFFU)});
    }

    const ipc::msg::Analysis summary{
        .hash_low = scanner::test::hash_low(audio),
        .hash_high = scanner::test::hash_high(audio),
        .hash_version = 2,
        .beats_version = reported.beats,
        .loudness_version = reported.loudness,
        .waveform_version = reported.waveform,
        .sample_rate = script.rate,
        .frames = script.frames,
        .has_grid = found.grid.has_value(),
        .bpm = found.grid ? found.grid->bpm : 0.0,
        .first_beat = found.grid ? found.grid->first_beat : 0.0,
        .beats = found.beats.size(),
        .has_integrated = sidecar.integrated.has_value(),
        .integrated = sidecar.integrated.value_or(0.0),
        .range = sidecar.range,
        .has_true_peak = sidecar.true_peak.has_value(),
        .true_peak = sidecar.true_peak.value_or(0.0),
        .frames_per_point = found.waveform.frames_per_point,
        .points = points,
    };
    return library::AnalyzedFile{.summary = summary, .analysis = std::move(found)};
}

/// What the fake analysts that a FakeAnalystState makes share: the versions
/// they answer with, every ask, the answers owed, and the held ones.
class FakeAnalystState {
public:
    /// The versions answers carry, unless a sidecar names others: set it to
    /// the run's.
    void answer_with(const library::AnalyzerVersions& versions) {
        const std::scoped_lock lock{mutex_};
        versions_ = versions;
    }

    /// What an Analyst::start_analysis() does.
    std::uint32_t start(int file) {
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg): fcntl() is variadic
        const int flags = ::fcntl(file, F_GETFL);
        Ask ask{.path = scanner::test::path_of(file),
                .read_only = flags >= 0 && (flags & O_ACCMODE) == O_RDONLY,
                .nonblocking = flags >= 0 && (flags & O_NONBLOCK) != 0,
                .when = std::chrono::steady_clock::now()};
        const std::optional<Script> script =
            scanner::test::parse_script(scanner::test::read_all(file));
        const std::optional<Sidecar> sidecar = read_sidecar(ask.path);

        const std::scoped_lock lock{mutex_};
        const std::uint32_t id = next_id_++;
        library::AnalysisAnswer answer{.request_id = id, .result = {}};
        const auto error = [](ipc::ErrorCode code, std::string text) {
            return std::unexpected{ipc::msg::Error{.code = code, .text = std::move(text)}};
        };
        if (!script) {
            answer.result = error(ipc::ErrorCode::Refused, "not a script");
        } else if (!sidecar) {
            answer.result = error(ipc::ErrorCode::Refused, "not a sidecar");
        } else if (unavailable_given_[ask.path] < sidecar->unavailable) {
            ++unavailable_given_[ask.path];
            answer.result = error(ipc::ErrorCode::Unavailable, "busy");
        } else if (sidecar->not_supported) {
            answer.result = error(ipc::ErrorCode::NotSupported, "stopping");
        } else if (sidecar->refuse) {
            answer.result = error(ipc::ErrorCode::Refused, *sidecar->refuse);
        } else if (sidecar->invalid) {
            answer.result =
                error(ipc::ErrorCode::Refused, "invalid analysis: " + *sidecar->invalid);
        } else {
            answer.result = fake_analysis(*script, *sidecar, versions_);
        }
        if (sidecar && sidecar->hold && !released_) {
            held_.push_back(std::move(answer));
        } else {
            ready_.push_back(std::move(answer));
        }
        asks_.push_back(std::move(ask));
        changed_.notify_all();
        return id;
    }

    /// What an Analyst::next_analysis() does.
    std::expected<library::AnalysisAnswer, library::ReaderFailure>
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
        library::AnalysisAnswer answer = std::move(ready_.front());
        ready_.pop_front();
        return answer;
    }

    /// Lets every held answer go, and holds none from now on.
    void release() {
        const std::scoped_lock lock{mutex_};
        released_ = true;
        for (library::AnalysisAnswer& answer : held_) {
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

    /// How many times a ConnectAnalyst from fake_connect() has been called.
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
    library::AnalyzerVersions versions_;
    std::uint32_t next_id_ = 1;
    std::deque<library::AnalysisAnswer> ready_;
    std::vector<library::AnalysisAnswer> held_;
    bool released_ = false;
    std::map<std::string, int> unavailable_given_;
    std::vector<Ask> asks_;
    int connects_ = 0;
};

/// An analyst that answers from a FakeAnalystState.
class FakeAnalyst final : public library::Analyst {
public:
    explicit FakeAnalyst(std::shared_ptr<FakeAnalystState> state) : state_{std::move(state)} {}

    std::expected<std::uint32_t, library::ReaderFailure> start_analysis(int file) override {
        return state_->start(file);
    }

    std::expected<library::AnalysisAnswer, library::ReaderFailure>
    next_analysis(std::chrono::milliseconds timeout) override {
        return state_->next(timeout);
    }

private:
    std::shared_ptr<FakeAnalystState> state_;
};

/// A ConnectAnalyst that counts its calls in `state`, and gives a
/// FakeAnalyst.
inline library::ConnectAnalyst fake_connect(const std::shared_ptr<FakeAnalystState>& state) {
    return [state]() -> std::expected<std::unique_ptr<library::Analyst>, std::string> {
        state->count_connect();
        return std::make_unique<FakeAnalyst>(state);
    };
}

/// A ConnectAnalyst that counts its calls in `state`, and fails, as one does
/// when kool_spin isn't running.
inline library::ConnectAnalyst failing_connect(const std::shared_ptr<FakeAnalystState>& state) {
    return [state]() -> std::expected<std::unique_ptr<library::Analyst>, std::string> {
        state->count_connect();
        return std::unexpected{std::string{"can't reach kool_spin: no such file"}};
    };
}

} // namespace ks::analysis_storage::test
