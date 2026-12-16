// SPDX-License-Identifier: GPL-3.0-or-later
#include "read.h"

#include <ks/analysis/grid.h>
#include <ks/analysis/results.h>
#include <ks/client/analysis.h>
#include <ks/client/session.h>
#include <ks/ipc/analysis_segment.h>
#include <ks/ipc/fd.h>
#include <ks/ipc/messages.h>
#include <ks/library_app/run.h>

#include "answering.h"
#include "text.h"
#include <fcntl.h>
#include <sys/stat.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <format>
#include <map>
#include <optional>
#include <ostream>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace ks::library_app {

namespace {

/// What each tag is called, in TagField's order.
constexpr std::array<std::string_view, ipc::kTagFieldCount> kTagNames{
    "title",   "artist", "album",    "album artist", "genre",        "comment", "composer",
    "remixer", "label",  "grouping", "year",         "track number", "bpm",     "key",
};

/// What became of a file: what to print on standard output, or why it wasn't
/// read.
using Outcome = std::expected<std::string, std::string>;

std::string errno_text(int error) {
    return std::error_code{error, std::generic_category()}.message();
}

/// Opens the regular file `name` for reading only, or says why not.
std::expected<ipc::Fd, std::string> open_file(const std::string& name) {
    // Without O_NONBLOCK, opening a FIFO waits for a writer.
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg): open() is variadic
    ipc::Fd file{::open(name.c_str(), O_RDONLY | O_NONBLOCK | O_NOCTTY | O_CLOEXEC)};
    if (file.get() < 0) {
        return std::unexpected{errno_text(errno)};
    }
    struct stat status{};
    if (::fstat(file.get(), &status) != 0) {
        return std::unexpected{errno_text(errno)};
    }
    if (!S_ISREG(status.st_mode)) {
        return std::unexpected{std::string{"it isn't a regular file"}};
    }
    return file;
}

/// Reading files: start_read() and next_read(), and what `read` prints.
struct ReadJobs {
    static client::Result<std::uint32_t> start(client::Session& session, int file) {
        return session.start_read(file);
    }
    static client::Result<client::ReadAnswer> next(client::Session& session,
                                                   client::Milliseconds timeout) {
        return session.next_read(timeout);
    }
    [[nodiscard]] static Outcome outcome(const std::string& name, const ipc::msg::FileRead& read) {
        return describe(name, read);
    }
};

/// Analyzing files: start_analysis() and next_analysis(), and what
/// `analyze-file` prints (specs/analysis-job/spec.md requirements 27 and 28).
struct AnalysisJobs {
    bool beats = false;
    bool waveform = false;

    static client::Result<std::uint32_t> start(client::Session& session, int file) {
        return session.start_analysis(file);
    }
    static client::Result<client::AnalysisAnswer> next(client::Session& session,
                                                       client::Milliseconds timeout) {
        return session.next_analysis(timeout);
    }
    [[nodiscard]] Outcome outcome(const std::string& name,
                                  const client::AnalyzedFile& analyzed) const {
        const std::expected<analysis::Analysis, std::string> found =
            client::read_analysis(analyzed.segment.get(), analyzed.analysis);
        if (!found) {
            return std::unexpected{"invalid analysis: " + found.error()};
        }
        return describe_analysis(name, analyzed.analysis, *found, beats, waveform);
    }
};

/// One run: asks for the files in order, at most ipc::kMaxClientLibraryJobs at
/// once, and prints their outcomes in the same order. `Jobs` says how to ask,
/// and what to print.
template <typename Jobs>
class Reader {
public:
    Reader(client::Session session, const std::vector<std::string>& files, Jobs jobs,
           std::ostream& out, std::ostream& err)
        : session_{std::move(session)}, files_{files}, jobs_{jobs}, outcomes_(files.size()),
          out_{&out}, err_{&err} {}

    int run() {
        while (printed_ < files_.size()) {
            ask();
            print();
            if (!*out_) {
                say("can't write to standard output");
                return kExitFailed;
            }
            if (waiting_.empty() && session_.connected()) {
                continue;
            }
            if (const std::optional<std::string> lost = take_answer()) {
                // What has been read is worth printing, gaps or not.
                print_rest();
                say(*lost);
                return kExitFailed;
            }
        }
        return failed_ ? kExitFailed : kExitOk;
    }

private:
    void say(std::string_view line) { *err_ << "ks-library: " << one_line(line) << '\n'; }

    /// Opens and asks for the next files, as many as may be. If the connection
    /// is lost, take_answer() says so.
    void ask() {
        while (asked_ < files_.size() && waiting_.size() < ipc::kMaxClientLibraryJobs &&
               session_.connected()) {
            const std::size_t index = asked_++;
            const std::expected<ipc::Fd, std::string> file = open_file(files_[index]);
            if (!file) {
                outcomes_[index] = std::unexpected{file.error()};
                continue;
            }
            const client::Result<std::uint32_t> id = Jobs::start(session_, file->get());
            if (id) {
                waiting_.emplace(*id, index);
            } else if (session_.connected()) {
                outcomes_[index] = std::unexpected{id.error().text};
            }
        }
    }

    /// Waits for the next answer. Returns why there won't be one, if
    /// kool_spin has gone or doesn't answer.
    std::optional<std::string> take_answer() {
        auto answer = Jobs::next(session_, kQuietTime);
        if (answer) {
            answering_.heard(Answering::Clock::now());
            const auto found = waiting_.find(answer->request_id);
            if (found != waiting_.end()) {
                const std::size_t index = found->second;
                waiting_.erase(found);
                outcomes_[index] =
                    answer->result ? jobs_.outcome(files_[index], *answer->result)
                                   : Outcome{std::unexpect, std::move(answer->result.error().text)};
            }
            return std::nullopt;
        }
        if (answer.error().kind != client::ErrorKind::Timeout) {
            return lost_line(answer.error());
        }
        // The wait was kQuietTime, so this asks for a Pong.
        return answering_.check(session_, Answering::Clock::now());
    }

    /// Prints the outcomes that come next.
    void print() {
        while (printed_ < files_.size() && outcomes_[printed_]) {
            print_one(printed_++);
        }
        out_->flush();
    }

    /// Prints every outcome there is.
    void print_rest() {
        for (; printed_ < files_.size(); ++printed_) {
            if (outcomes_[printed_]) {
                print_one(printed_);
            }
        }
        out_->flush();
    }

    void print_one(std::size_t index) {
        const Outcome outcome = std::exchange(outcomes_[index], std::nullopt).value_or(Outcome{});
        if (outcome) {
            *out_ << *outcome;
        } else {
            failed_ = true;
            say(std::format("{}: {}", files_[index], outcome.error()));
        }
    }

    client::Session session_;
    Answering answering_{Answering::Clock::now()};
    std::span<const std::string> files_;
    Jobs jobs_;
    /// Each file's outcome, from when it's known until it's printed.
    std::vector<std::optional<Outcome>> outcomes_;
    /// The files asked for and not yet answered, by request ID.
    std::map<std::uint32_t, std::size_t> waiting_;
    std::size_t asked_ = 0;
    std::size_t printed_ = 0;
    bool failed_ = false;
    std::ostream* out_;
    std::ostream* err_;
};

} // namespace

std::string describe(const std::string& name, const ipc::msg::FileRead& read) {
    // decode() checked the ranges: the rate isn't 0, and the frames times
    // 1,000 fit.
    const std::uint64_t ms =
        ((read.frames * 1'000) + (read.sample_rate / 2)) / std::max(read.sample_rate, 1U);
    std::string text = std::format(
        "{}\n  hash: {:016x}{:016x}\n  audio: {}, {} Hz, {} {}, {} frames ({}:{:02}.{:03})\n",
        one_line(name), read.hash_high, read.hash_low, one_line(read.codec), read.sample_rate,
        read.channels, read.channels == 1 ? "channel" : "channels", read.frames, ms / 60'000,
        ms / 1'000 % 60, ms % 1'000);
    std::size_t index = 0;
    for (const std::string& tag : read.tags) {
        if (!tag.empty()) {
            text += std::format("  {}: {}\n", std::span{kTagNames}[index], one_line(tag));
        }
        ++index;
    }
    return text;
}

int read_files(const std::filesystem::path& runtime_dir, const ReadFiles& request,
               std::ostream& out, std::ostream& err) {
    client::Result<client::Session> session = client::Session::connect("ks-library", runtime_dir);
    if (!session) {
        err << "ks-library: "
            << one_line(std::format("can't reach kool_spin in {}: {}", runtime_dir.string(),
                                    session.error().text))
            << '\n';
        return kExitFailed;
    }
    return Reader<ReadJobs>{std::move(*session), request.files, ReadJobs{}, out, err}.run();
}

namespace {

/// `ms` milliseconds as minutes, seconds, and milliseconds, as 5:00.000.
std::string duration(std::uint64_t ms) {
    return std::format("{}:{:02}.{:03}", ms / 60'000, ms / 1'000 % 60, ms % 1'000);
}

} // namespace

std::string describe_analysis(const std::string& name, const ipc::msg::Analysis& summary,
                              const analysis::Analysis& found, bool beats, bool waveform) {
    // decode() checked the ranges: the rate isn't 0, and the frames times
    // 1,000 fit.
    const std::uint32_t rate = std::max(summary.sample_rate, 1U);
    std::string text =
        std::format("{}\n  hash: {:016x}{:016x}\n  audio: {} Hz, {} frames ({})\n", one_line(name),
                    summary.hash_high, summary.hash_low, summary.sample_rate, summary.frames,
                    duration(((summary.frames * 1'000) + (rate / 2)) / rate));
    if (found.grid) {
        const analysis::Grid folded = analysis::fold(*found.grid, analysis::kDefaultBpmRange);
        const auto frame = static_cast<std::uint64_t>(std::llround(folded.first_beat));
        const auto ms =
            static_cast<std::uint64_t>(std::llround(folded.first_beat * 1'000.0 / rate));
        text += std::format("  grid: {:.2f} BPM, first beat at frame {} ({})", folded.bpm, frame,
                            duration(ms));
        if (folded.bpm != found.grid->bpm) {
            text += std::format("; as found {:.2f} BPM", found.grid->bpm);
        }
        text += "\n";
    } else {
        text += "  grid: none\n";
    }
    text += std::format("  beats: {}\n  loudness: ", found.beats.size());
    std::string loudness;
    if (found.loudness.integrated) {
        loudness = std::format("{:.1f} LUFS, range {:.1f} LU", *found.loudness.integrated,
                               found.loudness.range);
    }
    if (found.loudness.true_peak) {
        loudness += std::format("{}true peak {:.1f} dBTP", loudness.empty() ? "" : ", ",
                                *found.loudness.true_peak);
    }
    text += loudness.empty() ? std::string{"none"} : loudness;
    text += std::format("\n  waveform: {} points of {} frames\n", found.waveform.points.size(),
                        found.waveform.frames_per_point);
    if (beats) {
        std::size_t n = 1;
        for (const std::uint64_t beat : found.beats) {
            text += std::format("  beat {}: {}\n", n++, beat);
        }
    }
    if (waveform) {
        std::size_t n = 1;
        for (const ipc::WaveformPoint& point : found.waveform.points) {
            text += std::format("  point {}: {} {} {}\n", n++, point.low, point.mid, point.high);
        }
    }
    return text;
}

int analyze_files(const std::filesystem::path& runtime_dir, const AnalyzeFiles& request,
                  std::ostream& out, std::ostream& err) {
    client::Result<client::Session> session = client::Session::connect("ks-library", runtime_dir);
    if (!session) {
        err << "ks-library: "
            << one_line(std::format("can't reach kool_spin in {}: {}", runtime_dir.string(),
                                    session.error().text))
            << '\n';
        return kExitFailed;
    }
    return Reader<AnalysisJobs>{std::move(*session), request.files,
                                AnalysisJobs{.beats = request.beats, .waveform = request.waveform},
                                out, err}
        .run();
}

} // namespace ks::library_app
