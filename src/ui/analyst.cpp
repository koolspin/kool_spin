// SPDX-License-Identifier: GPL-3.0-or-later

#include "analyst.h"

#include <ks/analysis/results.h>
#include <ks/client/analysis.h>
#include <ks/client/session.h>
#include <ks/ipc/fd.h>
#include <ks/ipc/messages.h>
#include <ks/ui_model/waveform.h>

#include <fcntl.h>
#include <sys/stat.h>

#include <QObject>
#include <QSocketNotifier>
#include <QString>
#include <QTimer>
#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <ctime>
#include <expected>
#include <memory>
#include <optional>
#include <string>
#include <system_error>
#include <utility>

namespace ks::ui {

namespace {

/// How long until a file is asked for again: the first time, and then
/// (requirement 8).
constexpr std::chrono::seconds kFirstRetry{1};
constexpr std::chrono::seconds kRetry{5};
/// How often it tries to connect.
constexpr std::chrono::seconds kReconnect{1};
/// How long kool_spin has to answer while it connects.
constexpr client::Milliseconds kAnswer{5'000};

QString last_error() {
    return QString::fromStdString(std::error_code{errno, std::generic_category()}.message());
}

} // namespace

std::expected<Analyst::FileId, QString> Analyst::identify(const std::string& path) {
    struct stat status{};
    if (::stat(path.c_str(), &status) != 0) {
        return std::unexpected{last_error()};
    }
#ifdef __APPLE__
    const timespec modified = status.st_mtimespec;
#else
    const timespec modified = status.st_mtim;
#endif
    return FileId{.device = static_cast<std::uint64_t>(status.st_dev),
                  .inode = static_cast<std::uint64_t>(status.st_ino),
                  .size = static_cast<std::uint64_t>(status.st_size),
                  .modified = std::chrono::seconds{modified.tv_sec} +
                              std::chrono::nanoseconds{modified.tv_nsec}};
}

void Analyst::set_files(const ipc::msg::DeckFiles& files) {
    const ipc::msg::DeckFiles before = std::exchange(files_, files);
    for (Job& job : jobs_) {
        std::erase_if(job.tracks, [&files](std::uint64_t track_id) {
            return std::ranges::none_of(files.decks, [track_id](const ipc::msg::DeckFile& file) {
                return file.track_id == track_id;
            });
        });
    }
    for (const ipc::msg::DeckFile& file : files.decks) {
        if (file.track_id == 0 || std::ranges::find(before.decks, file) != before.decks.end()) {
            continue;
        }
        // The path may lead to another file than when it was last loaded.
        const std::expected<FileId, QString> id = identify(file.path);
        if (!id) {
            Q_EMIT failed(file.track_id, id.error());
            continue;
        }
        const auto known = std::ranges::find(jobs_, *id, &Job::file);
        if (known == jobs_.end()) {
            jobs_.push_back({.file = *id,
                             .path = file.path,
                             .tracks = {file.track_id},
                             .request = {},
                             .due = Clock::now(),
                             .again = false,
                             .result = {}});
            continue;
        }
        known->tracks.push_back(file.track_id);
        if (known->result) {
            tell(*known, file.track_id);
        }
    }
    std::erase_if(jobs_, [](const Job& job) { return job.tracks.empty(); });
    work();
}

void Analyst::work() {
    if (!timer_) {
        // Made here, so that it runs on this thread.
        timer_ = std::make_unique<QTimer>();
        timer_->setSingleShot(true);
        QObject::connect(timer_.get(), &QTimer::timeout, this, &Analyst::work);
    }
    const Clock::time_point now = Clock::now();
    std::optional<Clock::time_point> next;
    for (Job& job : jobs_) {
        if (job.result || job.request) {
            continue;
        }
        if (job.due <= now) {
            if (!session_) {
                client::Result<client::Session> session =
                    client::Session::connect("ks-ui-analysis", runtime_dir_, kAnswer);
                if (!session) {
                    timer_->start(kReconnect);
                    return;
                }
                session_ = std::move(*session);
                notifier_ =
                    std::make_unique<QSocketNotifier>(session_->socket(), QSocketNotifier::Read);
                QObject::connect(notifier_.get(), &QSocketNotifier::activated, this,
                                 &Analyst::drain);
            }
            ask(*session_, job);
        }
        if (!job.result && !job.request) {
            next = next ? std::min(*next, job.due) : job.due;
        }
    }
    if (next) {
        timer_->start(std::max(std::chrono::ceil<std::chrono::milliseconds>(*next - now),
                               std::chrono::milliseconds{0}));
    }
    if (session_ && !session_->connected()) {
        lose();
    }
}

void Analyst::ask(client::Session& session, Job& job) {
    // Never waits for a pipe's other end.
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg): open() is variadic
    const ipc::Fd file{::open(job.path.c_str(), O_RDONLY | O_CLOEXEC | O_NONBLOCK)};
    if (file.get() < 0) {
        finish(job, std::unexpected{last_error()});
        return;
    }
    if (const client::Result<std::uint32_t> id = session.start_analysis(file.get())) {
        job.request = *id;
        ++owed_;
    } else {
        put_off(job);
    }
}

void Analyst::put_off(Job& job) {
    job.request.reset();
    job.due = Clock::now() + (job.again ? kRetry : kFirstRetry);
    job.again = true;
}

void Analyst::drain() {
    while (session_) {
        // With nothing owed, all that can come is the connection's end.
        client::ErrorKind kind{};
        if (owed_ > 0) {
            client::Result<client::AnalysisAnswer> answer =
                session_->next_analysis(client::Milliseconds{0});
            if (answer) {
                --owed_;
                handle(std::move(*answer));
                continue;
            }
            kind = answer.error().kind;
        } else {
            const client::Result<ipc::Message> event = session_->next_event();
            if (event) {
                continue;
            }
            kind = event.error().kind;
        }
        if (kind != client::ErrorKind::Timeout) {
            lose();
        }
        break;
    }
    work();
}

void Analyst::handle(client::AnalysisAnswer answer) {
    const auto asked = std::ranges::find(jobs_, std::optional{answer.request_id}, &Job::request);
    if (asked == jobs_.end()) {
        return; // Its file has left.
    }
    if (!answer.result) {
        if (answer.result.error().code == ipc::ErrorCode::Refused) {
            finish(*asked, std::unexpected{QString::fromStdString(answer.result.error().text)});
        } else {
            put_off(*asked);
        }
        return;
    }
    const ipc::msg::Analysis& summary = answer.result->analysis;
    const std::expected<analysis::Analysis, std::string> analysis =
        client::read_analysis(answer.result->segment.get(), summary);
    if (!analysis) {
        finish(*asked, std::unexpected{QString::fromStdString(analysis.error())});
        return;
    }
    finish(*asked, std::make_shared<const ui_model::TrackWaveform>(
                       ui_model::make_waveform(*analysis, summary.sample_rate)));
}

void Analyst::finish(Job& job, std::expected<Waveform, QString> result) {
    job.request.reset();
    job.result = std::move(result);
    for (const std::uint64_t track_id : job.tracks) {
        tell(job, track_id);
    }
}

void Analyst::tell(const Job& job, std::uint64_t track_id) {
    if (!job.result) {
        return;
    }
    if (const std::expected<Waveform, QString>& result = *job.result) {
        Q_EMIT found(track_id, *result);
    } else {
        Q_EMIT failed(track_id, result.error());
    }
}

void Analyst::lose() {
    notifier_.reset();
    session_.reset();
    owed_ = 0;
    for (Job& job : jobs_) {
        if (job.request) {
            put_off(job);
        }
    }
    timer_->start(kReconnect);
}

} // namespace ks::ui
