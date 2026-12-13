// SPDX-License-Identifier: GPL-3.0-or-later
// A scan's second phase (specs/scanner/spec.md requirements 2, 3, 15 to 18,
// 20, 23, and 26's progress line): asking for each file that needs reading,
// asking again for those that are unavailable, and storing the answers, a
// batch to a transaction.

#include "reading.h"

#include <ks/ipc/messages.h>
#include <ks/library/scan.h>

#include "lookup.h"
#include "walk.h"
#include <SQLiteCpp/Database.h>
#include <SQLiteCpp/Statement.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <format>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

namespace ks::library::detail {

namespace {

using Clock = std::chrono::steady_clock;

/// How long to wait for an answer while no batch is open.
constexpr std::chrono::milliseconds kIdleWait{1'000};

std::string error_text(int error) {
    return std::error_code{error, std::system_category()}.message();
}

/// Closes a descriptor when it goes.
class Descriptor {
public:
    explicit Descriptor(int fd) noexcept : fd_{fd} {}
    Descriptor(const Descriptor&) = delete;
    Descriptor& operator=(const Descriptor&) = delete;
    Descriptor(Descriptor&&) = delete;
    Descriptor& operator=(Descriptor&&) = delete;
    ~Descriptor() {
        if (fd_ >= 0) {
            ::close(fd_);
        }
    }

    [[nodiscard]] int get() const noexcept { return fd_; }

private:
    int fd_;
};

/// What a file's row is given: its status, and its track or its refusal.
struct RowValues {
    FileStatus status;
    std::optional<std::int64_t> track;
    std::optional<std::string> refused;
    const std::array<std::string, ipc::kTagFieldCount>* tags = nullptr;
};

/// The columns that both writing statements set, as parameters 1 to 19.
constexpr std::string_view kRowColumns =
    "size, mtime_ns, ctime_ns, track_id, refused, title, artist, album, album_artist, genre, "
    "comment, composer, remixer, label, grouping, year, track_number, bpm, initial_key";
constexpr int kRowParameters = 19;

/// The statements and the transaction that the answers are written with.
class Writer {
public:
    Writer(SQLite::Database& db, const ScanOptions& options, std::int64_t start,
           std::set<std::int64_t> named)
        : db_{&db}, options_{&options}, start_{start}, named_{std::move(named)},
          find_track_{db, "SELECT id FROM tracks WHERE hash_version = ? AND hash = ?"},
          add_track_{db, "INSERT INTO tracks (hash, hash_version, codec, sample_rate, channels, "
                         "frames) VALUES (?, ?, ?, ?, ?, ?)"},
          update_{db, std::format("UPDATE files SET ({}) = ({}), missing_since = NULL "
                                  "WHERE id = ?",
                                  kRowColumns, placeholders(kRowParameters))},
          insert_{db, std::format("INSERT INTO files ({}, folder_id, path, added_at) "
                                  "VALUES ({})",
                                  kRowColumns, placeholders(kRowParameters + 3))},
          find_missing_{db, "SELECT id, path FROM files WHERE track_id = ? AND missing_since "
                            "IS NOT NULL ORDER BY missing_since, id"},
          move_{db, std::format("UPDATE files SET ({}) = ({}), folder_id = ?, path = ?, "
                                "missing_since = NULL WHERE id = ?",
                                kRowColumns, placeholders(kRowParameters))} {}

    /// What a FileRead became, and for a move, the row that moved.
    struct Stored {
        ReadOutcome outcome = ReadOutcome::Added;
        std::int64_t row = 0;
    };

    /// Stores a FileRead for `request`, with the status taken when it was
    /// opened: Added, Changed, or Moved.
    Stored read(const ReadRequest& request, const FileStatus& status,
                const ipc::msg::FileRead& found) {
        begin();
        const std::int64_t track = track_of(found);
        const RowValues values{
            .status = status, .track = track, .refused = std::nullopt, .tags = &found.tags};
        if (!request.row) {
            if (const auto from = missing_file_of(track, request.path)) {
                bind_row(move_, values);
                move_.bind(kRowParameters + 1, request.folder_id);
                move_.bind(kRowParameters + 2, request.path);
                move_.bind(kRowParameters + 3, *from);
                move_.exec();
                move_.reset();
                return {.outcome = ReadOutcome::Moved, .row = *from};
            }
        }
        write(request, values);
        return {.outcome = request.row ? ReadOutcome::Changed : ReadOutcome::Added,
                .row = request.row.value_or(0)};
    }

    /// Stores a refusal for `request`.
    void refuse(const ReadRequest& request, const FileStatus& status, const std::string& why) {
        begin();
        static const std::array<std::string, ipc::kTagFieldCount> kNoTags{};
        write(request, {.status = status, .track = std::nullopt, .refused = why, .tags = &kNoTags});
    }

    /// Commits the open batch, if any.
    void commit() {
        if (!open_) {
            return;
        }
        db_->exec("COMMIT");
        open_ = false;
        if (options_->on_commit) {
            options_->on_commit(count_);
        }
        count_ = 0;
    }

    /// Whether the open batch is due: full, or open for `batch_time`.
    [[nodiscard]] bool due(Clock::time_point now) const noexcept {
        return open_ && (count_ >= options_->batch_files || now >= deadline_);
    }

    /// How long next_read() may wait: no longer than the open batch has left.
    [[nodiscard]] std::chrono::milliseconds wait(Clock::time_point now) const noexcept {
        if (!open_) {
            return kIdleWait;
        }
        if (now >= deadline_) {
            return std::chrono::milliseconds{0};
        }
        return std::min(kIdleWait, std::chrono::ceil<std::chrono::milliseconds>(deadline_ - now));
    }

private:
    static std::string placeholders(int count) {
        std::string text = "?";
        for (int i = 1; i < count; ++i) {
            text += ", ?";
        }
        return text;
    }

    void begin() {
        if (!open_) {
            db_->exec("BEGIN IMMEDIATE");
            open_ = true;
            count_ = 0;
            deadline_ = Clock::now() + options_->batch_time;
        }
        ++count_;
    }

    /// The track with `found`'s hash, added if there's none (requirement 2).
    std::int64_t track_of(const ipc::msg::FileRead& found) {
        const std::array<std::uint8_t, 16> hash = hash_bytes(found.hash_high, found.hash_low);
        find_track_.bind(1, static_cast<std::int64_t>(found.hash_version));
        find_track_.bind(2, hash.data(), static_cast<int>(hash.size()));
        std::optional<std::int64_t> id;
        if (find_track_.executeStep()) {
            id = find_track_.getColumn(0).getInt64();
        }
        find_track_.reset();
        if (id) {
            return *id;
        }
        add_track_.bind(1, hash.data(), static_cast<int>(hash.size()));
        add_track_.bind(2, static_cast<std::int64_t>(found.hash_version));
        add_track_.bind(3, found.codec);
        add_track_.bind(4, static_cast<std::int64_t>(found.sample_rate));
        add_track_.bind(5, static_cast<std::int64_t>(found.channels));
        add_track_.bind(6, static_cast<std::int64_t>(found.frames));
        add_track_.exec();
        add_track_.reset();
        return db_->getLastInsertRowid();
    }

    static void bind_row(SQLite::Statement& statement, const RowValues& values) {
        statement.bind(1, values.status.size);
        statement.bind(2, values.status.mtime_ns);
        statement.bind(3, values.status.ctime_ns);
        if (values.track) {
            statement.bind(4, *values.track);
        } else {
            statement.bind(4);
        }
        if (values.refused) {
            statement.bind(5, *values.refused);
        } else {
            statement.bind(5);
        }
        int parameter = 6;
        for (const std::string& tag : *values.tags) {
            statement.bind(parameter, tag);
            ++parameter;
        }
    }

    /// The missing file of `track` that a new file at `path` takes the place
    /// of (requirement 17): the one with the same file name, then the one
    /// missing longest, then the lowest `id`. A row that a request names is
    /// back at its own path, so it's never chosen.
    std::optional<std::int64_t> missing_file_of(std::int64_t track, std::string_view path) {
        const std::string_view name = file_name(path);
        std::optional<std::int64_t> first;
        std::optional<std::int64_t> same_name;
        find_missing_.bind(1, track);
        while (find_missing_.executeStep()) {
            const std::int64_t id = find_missing_.getColumn(0).getInt64();
            if (named_.contains(id)) {
                continue;
            }
            if (!first) {
                first = id;
            }
            const std::string other = find_missing_.getColumn(1).getString();
            if (file_name(other) == name) {
                same_name = id;
                break;
            }
        }
        find_missing_.reset();
        return same_name ? same_name : first;
    }

    static std::string_view file_name(std::string_view path) noexcept {
        const auto slash = path.rfind('/');
        return slash == std::string_view::npos ? path : path.substr(slash + 1);
    }

    /// Updates `request`'s row, keeping its `id` and `added_at`, or adds one
    /// (requirement 16).
    void write(const ReadRequest& request, const RowValues& values) {
        if (request.row) {
            bind_row(update_, values);
            update_.bind(kRowParameters + 1, *request.row);
            update_.exec();
            update_.reset();
        } else {
            bind_row(insert_, values);
            insert_.bind(kRowParameters + 1, request.folder_id);
            insert_.bind(kRowParameters + 2, request.path);
            insert_.bind(kRowParameters + 3, start_);
            insert_.exec();
            insert_.reset();
        }
    }

    SQLite::Database* db_;
    const ScanOptions* options_;
    std::int64_t start_ = 0;
    /// The rows that requests name.
    std::set<std::int64_t> named_;
    SQLite::Statement find_track_;
    SQLite::Statement add_track_;
    SQLite::Statement update_;
    SQLite::Statement insert_;
    SQLite::Statement find_missing_;
    SQLite::Statement move_;
    bool open_ = false;
    std::size_t count_ = 0;
    Clock::time_point deadline_;
};

/// One run of read_files().
class Reading {
public:
    Reading(SQLite::Database& db, const ScanOptions& options, std::int64_t start,
            std::span<const ReadRequest> requests, const ReadSink& sink)
        : writer_{db, options, start, named_rows(requests)}, options_{&options},
          requests_{requests}, sink_{&sink}, tries_(requests.size(), 0) {}

    void run(const Connect& connect) {
        auto made = connect ? connect()
                            : std::expected<std::unique_ptr<Reader>, std::string>{
                                  std::unexpected{std::string{"no way to reach kool_spin"}}};
        if (!made || *made == nullptr) {
            sink_->say(made ? std::string{"no way to reach kool_spin"} : printable(made.error()));
            give_up(0);
            return;
        }
        reader_ = std::move(*made);
        next_progress_ = Clock::now() + options_->progress_every;
        for (;;) {
            ask_what_is_due();
            if (writer_.due(Clock::now())) {
                writer_.commit();
            }
            report_progress();
            if (waiting_.empty()) {
                if (retries_.empty()) {
                    break;
                }
                // Never wait for an answer that isn't owed: with only retries
                // left, sleep until the next is due (or a batch or progress
                // line is).
                std::this_thread::sleep_for(wait_for(Clock::now()));
                continue;
            }
            auto answer = reader_->next_read(wait_for(Clock::now()));
            if (!answer) {
                if (answer.error().error == ReaderError::Timeout) {
                    continue;
                }
                lose(answer.error().message);
                break;
            }
            take(*answer);
        }
        writer_.commit();
    }

private:
    struct Waiting {
        std::size_t index = 0;
        FileStatus status;
    };

    /// How many answers a file may have that are Unavailable (requirement
    /// 20): the third is the last.
    static constexpr std::uint8_t kMostUnavailable = 3;

    /// Asks for the retries that are due, then for files not yet asked for,
    /// while fewer than kMaxClientLibraryJobs are waiting.
    void ask_what_is_due() {
        while (!stopped_ && waiting_.size() < ipc::kMaxClientLibraryJobs) {
            if (!retries_.empty() && retries_.begin()->first <= Clock::now()) {
                const std::size_t index = retries_.begin()->second;
                retries_.erase(retries_.begin());
                ask(index);
            } else if (next_ < requests_.size()) {
                ask(next_++);
            } else {
                break;
            }
        }
    }

    /// How long to wait for an answer, or sleep: until the open batch is
    /// due, the next retry (if it could be asked for), or the next progress
    /// line, whichever comes first.
    [[nodiscard]] std::chrono::milliseconds wait_for(Clock::time_point now) const {
        std::chrono::milliseconds wait = writer_.wait(now);
        const auto until = [now](Clock::time_point when) {
            return when <= now ? std::chrono::milliseconds{0}
                               : std::chrono::ceil<std::chrono::milliseconds>(when - now);
        };
        if (!retries_.empty() && waiting_.size() < ipc::kMaxClientLibraryJobs) {
            wait = std::min(wait, until(retries_.begin()->first));
        }
        if (progress_on()) {
            wait = std::min(wait, until(next_progress_));
        }
        return wait;
    }

    /// A non-positive progress_every gives no progress lines.
    [[nodiscard]] bool progress_on() const noexcept {
        return options_->progress_every > std::chrono::milliseconds{0};
    }

    /// Requirement 26: `read <n> of <m> files`, every progress_every.
    void report_progress() {
        if (!progress_on()) {
            return;
        }
        const Clock::time_point now = Clock::now();
        if (now < next_progress_) {
            return;
        }
        sink_->say(std::format("read {} of {} files", finished_, requests_.size()));
        while (next_progress_ <= now) {
            next_progress_ += options_->progress_every;
        }
    }

    /// Passes the outcome of the request at `index` on, and counts it.
    void finish(std::size_t index, ReadOutcome outcome) {
        ++finished_;
        sink_->done(index, outcome);
    }

    static std::set<std::int64_t> named_rows(std::span<const ReadRequest> requests) {
        std::set<std::int64_t> rows;
        for (const ReadRequest& request : requests) {
            if (request.row) {
                rows.insert(*request.row);
            }
        }
        return rows;
    }

    const ReadRequest& request(std::size_t index) const { return requests_[index]; }

    void unavailable(std::size_t index, std::string_view why) {
        sink_->say(std::format("{}: unavailable: {}", printable(request(index).full_path),
                               printable(why)));
        finish(index, ReadOutcome::Unavailable);
    }

    /// Opens the request at `index` and sends it (requirement 15).
    void ask(std::size_t index) {
        const std::string& path = request(index).full_path;
        int fd = -1;
        for (;;) {
            // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg): open() is variadic
            fd = ::open(path.c_str(), O_RDONLY | O_NONBLOCK | O_NOCTTY | O_CLOEXEC);
            if (fd >= 0 || errno != EINTR) {
                break;
            }
        }
        if (fd < 0) {
            unavailable(index, error_text(errno));
            return;
        }
        const Descriptor file{fd};
        struct stat info{};
        if (::fstat(file.get(), &info) != 0) {
            unavailable(index, error_text(errno));
            return;
        }
        if (!S_ISREG(info.st_mode)) {
            unavailable(index, "it isn't a regular file");
            return;
        }
        auto sent = reader_->start_read(file.get());
        if (!sent) {
            if (sent.error().error == ReaderError::Lost) {
                lose(sent.error().message);
                finish(index, ReadOutcome::Unavailable);
                return;
            }
            unavailable(index, sent.error().message);
            return;
        }
        waiting_.insert_or_assign(*sent, Waiting{.index = index, .status = status_of(info)});
    }

    /// Stores an answer (requirement 16).
    void take(const ReadAnswer& answer) {
        const auto at = waiting_.find(answer.request_id);
        if (at == waiting_.end()) {
            return;
        }
        const Waiting asked = at->second;
        waiting_.erase(at);
        const ReadRequest& file = request(asked.index);
        if (answer.result) {
            const Writer::Stored stored = writer_.read(file, asked.status, *answer.result);
            if (stored.outcome == ReadOutcome::Moved && sink_->moved) {
                sink_->moved(asked.index, stored.row);
            }
            finish(asked.index, stored.outcome);
            return;
        }
        const ipc::msg::Error& error = answer.result.error();
        if (error.code == ipc::ErrorCode::Refused) {
            writer_.refuse(file, asked.status, error.text);
            sink_->say(std::format("warning: {}: refused: {}", printable(file.full_path),
                                   printable(error.text)));
            finish(asked.index, ReadOutcome::Refused);
            return;
        }
        if (error.code == ipc::ErrorCode::NotSupported) {
            // kool_spin is stopping (requirement 16): this file's line, and
            // nothing more is asked for.
            unavailable(asked.index, error.text);
            stop();
            return;
        }
        if (error.code == ipc::ErrorCode::Unavailable) {
            // Requirement 20: asked again after first_retry, then after
            // second_retry, counted from the answer.
            std::uint8_t& tries = tries_[asked.index];
            ++tries;
            if (tries < kMostUnavailable) {
                const std::chrono::milliseconds after =
                    tries == 1 ? options_->first_retry : options_->second_retry;
                retries_.emplace(Clock::now() + after, asked.index);
                return;
            }
        }
        unavailable(asked.index, error.text);
    }

    /// The reader is lost (requirement 23): one line, and every file waiting
    /// or not yet asked for is unavailable.
    void lose(const std::string& message) {
        sink_->say(printable(message));
        stop();
    }

    /// Nothing more is asked for: every file waiting, waiting to be asked
    /// again, or not yet asked for is unavailable, without a line of its own.
    void stop() {
        stopped_ = true;
        for (const auto& [id, asked] : waiting_) {
            finish(asked.index, ReadOutcome::Unavailable);
        }
        waiting_.clear();
        for (const auto& [when, index] : retries_) {
            finish(index, ReadOutcome::Unavailable);
        }
        retries_.clear();
        give_up(next_);
    }

    /// Every request from `first` on that wasn't asked for is unavailable.
    void give_up(std::size_t first) {
        for (std::size_t i = first; i < requests_.size(); ++i) {
            finish(i, ReadOutcome::Unavailable);
        }
        next_ = requests_.size();
    }

    Writer writer_;
    const ScanOptions* options_;
    std::span<const ReadRequest> requests_;
    const ReadSink* sink_;
    std::unique_ptr<Reader> reader_;
    /// The requests sent and not yet answered, by request ID.
    std::map<std::uint32_t, Waiting> waiting_;
    /// The files to ask for again, by when they're due (requirement 20).
    std::multimap<Clock::time_point, std::size_t> retries_;
    /// How many Unavailable answers each request has had.
    std::vector<std::uint8_t> tries_;
    std::size_t next_ = 0;
    /// How many requests have an outcome.
    std::size_t finished_ = 0;
    Clock::time_point next_progress_;
    bool stopped_ = false;
};

} // namespace

std::array<std::uint8_t, 16> hash_bytes(std::uint64_t high, std::uint64_t low) noexcept {
    std::array<std::uint8_t, 16> bytes{};
    std::size_t i = 0;
    for (const std::uint64_t half : {high, low}) {
        for (int shift = 56; shift >= 0; shift -= 8) {
            std::span{bytes}[i] = static_cast<std::uint8_t>((half >> shift) & 0xFFU);
            ++i;
        }
    }
    return bytes;
}

void read_files(SQLite::Database& db, const ScanOptions& options, std::int64_t start,
                std::span<const ReadRequest> requests, const Connect& connect,
                const ReadSink& sink) {
    if (requests.empty()) {
        return;
    }
    Reading{db, options, start, requests, sink}.run(connect);
}

} // namespace ks::library::detail
