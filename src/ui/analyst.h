// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// Private to ks::ui: the thread that has the loaded tracks analyzed
/// (specs/waveforms/spec.md requirements 6 to 9).

#include <ks/client/session.h>
#include <ks/ipc/messages.h>
#include <ks/ui_model/waveform.h>

#include <QObject>
#include <QSocketNotifier>
#include <QString>
#include <QTimer>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace ks::ui {

/// Keeps an analysis of the file on each deck, through a session of its own
/// with kool_spin. Lives on a thread of its own, as Connector does, where it
/// may wait: every function is called through a queued connection, and every
/// signal is received through one.
class Analyst : public QObject {
    Q_OBJECT

public:
    using Waveform = std::shared_ptr<const ui_model::TrackWaveform>;

    explicit Analyst(std::filesystem::path runtime_dir) : runtime_dir_{std::move(runtime_dir)} {}

    /// These are the tracks on the decks, and no others: has the new ones
    /// analyzed, and forgets the rest. found() or failed() follows, once, for
    /// each new one.
    void set_files(const ks::ipc::msg::DeckFiles& files);

Q_SIGNALS:
    void found(quint64 track_id, std::shared_ptr<const ks::ui_model::TrackWaveform> waveform);
    /// It won't be asked for again, while it stays on a deck.
    void failed(quint64 track_id, const QString& why);

private:
    using Clock = std::chrono::steady_clock;

    /// Which file a path led to, and which version of it.
    struct FileId {
        std::uint64_t device = 0;
        std::uint64_t inode = 0;
        std::uint64_t size = 0;
        std::chrono::nanoseconds modified{0};

        friend bool operator==(const FileId&, const FileId&) = default;
    };

    /// One file's analysis, for every track that came from it.
    struct Job {
        FileId file;
        std::string path;
        std::vector<std::uint64_t> tracks;
        /// The request that's waiting for its answer.
        std::optional<std::uint32_t> request;
        /// When to ask, without a request.
        Clock::time_point due;
        /// It has been asked for before.
        bool again = false;
        /// Once it's over: what was found, or why nothing was.
        std::optional<std::expected<Waveform, QString>> result;
    };

    /// Which file `path` leads to now, or why it can't be read.
    static std::expected<FileId, QString> identify(const std::string& path);

    /// Asks for whatever is due, connecting first if need be, and sets the
    /// timer for the rest.
    void work();
    void ask(client::Session& session, Job& job);
    /// Takes every answer there is.
    void drain();
    void handle(client::AnalysisAnswer answer);
    void finish(Job& job, std::expected<Waveform, QString> result);
    /// Says what `job`, which is over, found for `track_id`.
    void tell(const Job& job, std::uint64_t track_id);
    /// Asks for it later.
    static void put_off(Job& job);
    void lose();

    std::filesystem::path runtime_dir_;
    std::optional<client::Session> session_;
    std::unique_ptr<QSocketNotifier> notifier_;
    std::unique_ptr<QTimer> timer_;
    /// The tracks on the decks, each in one job, unless its file couldn't be
    /// read at all.
    ipc::msg::DeckFiles files_;
    std::vector<Job> jobs_;
    /// Requests without an answer, those for files that have left included.
    std::size_t owed_ = 0;
};

} // namespace ks::ui
