// SPDX-License-Identifier: GPL-3.0-or-later
#include "read.h"

#include <ks/client/session.h>
#include <ks/ipc/fd.h>
#include <ks/ipc/messages.h>
#include <ks/library_app/run.h>

#include "text.h"
#include <fcntl.h>
#include <sys/stat.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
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

/// How long without an answer before kool_spin is asked whether it's still
/// there, and how long it has to say so (requirement 21).
constexpr std::chrono::seconds kQuietTime{10};
constexpr std::chrono::seconds kPongTime{5};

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

/// One run: asks for the files in order, at most ipc::kMaxClientLibraryJobs at
/// once, and prints their outcomes in the same order.
class Reader {
public:
    Reader(client::Session session, const std::vector<std::string>& files, std::ostream& out,
           std::ostream& err)
        : session_{std::move(session)}, files_{files}, outcomes_(files.size()), out_{&out},
          err_{&err} {}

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
            const client::Result<std::uint32_t> id = session_.start_read(file->get());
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
        client::Result<client::ReadAnswer> answer = session_.next_read(kQuietTime);
        if (answer) {
            const auto found = waiting_.find(answer->request_id);
            if (found != waiting_.end()) {
                const std::size_t index = found->second;
                waiting_.erase(found);
                outcomes_[index] =
                    answer->result ? Outcome{describe(files_[index], *answer->result)}
                                   : Outcome{std::unexpect, std::move(answer->result.error().text)};
            }
            return std::nullopt;
        }
        if (answer.error().kind != client::ErrorKind::Timeout) {
            return "lost the connection to kool_spin: " + answer.error().text;
        }
        // Its queue can take as long as it likes, but not its Pong.
        const client::Result<void> pong = session_.ping(kPongTime);
        if (pong) {
            return std::nullopt;
        }
        return pong.error().kind == client::ErrorKind::Timeout
                   ? std::string{"kool_spin has stopped answering"}
                   : "lost the connection to kool_spin: " + pong.error().text;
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
    std::span<const std::string> files_;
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
    return Reader{std::move(*session), request.files, out, err}.run();
}

} // namespace ks::library_app
