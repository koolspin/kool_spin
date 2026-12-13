// SPDX-License-Identifier: GPL-3.0-or-later
// scan()'s reads (specs/scanner/spec.md requirements 2, 3, 15 to 18, 20, 23,
// and 26's progress line), with a small reader of the test's own: what's
// stored for a file read or refused, the hash's byte order, the batches,
// asking again, NotSupported, and progress.

#include "reading.h"

#include <ks/ipc/messages.h>
#include <ks/library/database.h>
#include <ks/library/files.h>
#include <ks/library/folders.h>
#include <ks/library/scan.h>

#include <catch2/catch_test_macros.hpp>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <expected>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace {

namespace fs = std::filesystem;
using std::chrono::seconds;
using std::chrono::sys_seconds;

const sys_seconds kStart{seconds{1'800'000'000}};
const sys_seconds kLater{seconds{1'800'000'100}};

class TempDir {
public:
    TempDir() {
        std::string name = (fs::temp_directory_path() / "ks-read-XXXXXX").string();
        if (::mkdtemp(name.data()) != nullptr) {
            path_ = fs::canonical(name);
        }
    }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;
    TempDir(TempDir&&) = delete;
    TempDir& operator=(TempDir&&) = delete;
    ~TempDir() {
        if (!path_.empty()) {
            std::error_code ignored;
            fs::permissions(path_ / "music" / "locked.mp3", fs::perms::owner_all, ignored);
            fs::remove_all(path_, ignored);
        }
    }

    [[nodiscard]] const fs::path& path() const noexcept { return path_; }

private:
    fs::path path_;
};

/// Writes `text` to `path`, and gives it a modification time of its own, so
/// that a rewrite is always a change.
void write(const fs::path& path, const std::string& text) {
    static int tick = 0;
    fs::create_directories(path.parent_path());
    std::ofstream{path} << text;
    ++tick;
    fs::last_write_time(path, fs::file_time_type{} + std::chrono::hours{tick});
}

/// The text of a file that the test's reader answers: `read <audio> <title>`,
/// or `refuse <why>`.
std::string read_all(int file) {
    std::string text;
    std::array<char, 256> buffer{};
    off_t offset = 0;
    for (;;) {
        const ssize_t got = ::pread(file, buffer.data(), buffer.size(), offset);
        if (got <= 0) {
            return text;
        }
        text.append(buffer.data(), static_cast<std::size_t>(got));
        offset += got;
    }
}

/// Each ask a TestReader had, by the file's text, and when.
using Asks = std::vector<std::pair<std::string, std::chrono::steady_clock::time_point>>;

/// Answers at once, from the file: `read <high> <low> <title>`, the hash's
/// halves in hexadecimal; `refuse <why>`; `stop`, for NotSupported; or
/// `flaky <n> <high> <low> <title>`, Unavailable for the first `n` asks, then
/// as `read`. After `lose_after` answers, next_read() says it's lost.
class TestReader final : public ks::library::Reader {
public:
    TestReader(std::size_t lose_after, Asks& asks) : lose_after_{lose_after}, asks_{&asks} {}

    std::expected<std::uint32_t, ks::library::ReaderFailure> start_read(int file) override {
        const std::string text = read_all(file);
        const auto before = std::ranges::count(*asks_, text, &Asks::value_type::first);
        asks_->emplace_back(text, std::chrono::steady_clock::now());
        std::istringstream in{text};
        std::string verb;
        in >> verb;
        ks::library::ReadAnswer answer{.request_id = next_id_++, .result = {}};
        if (verb == "flaky") {
            int unavailable = 0;
            in >> unavailable;
            verb = before < unavailable ? "unavailable" : "read";
        }
        if (verb == "unavailable" || verb == "stop") {
            answer.result = std::unexpected{ks::ipc::msg::Error{
                .code = verb == "stop" ? ks::ipc::ErrorCode::NotSupported
                                       : ks::ipc::ErrorCode::Unavailable,
                .text = verb == "stop" ? "kool_spin is stopping" : "no worker"}};
        } else if (verb == "read") {
            ks::ipc::msg::FileRead found{.hash_low = 0,
                                         .hash_high = 0,
                                         .hash_version = 2,
                                         .sample_rate = 48'000,
                                         .channels = 2,
                                         .frames = 1'000,
                                         .codec = "flac",
                                         .tags = {}};
            in >> std::hex >> found.hash_high >> found.hash_low >> std::dec >> found.tags.front();
            answer.result = std::move(found);
        } else {
            std::string why;
            std::getline(in >> std::ws, why);
            answer.result = std::unexpected{
                ks::ipc::msg::Error{.code = ks::ipc::ErrorCode::Refused, .text = why}};
        }
        ready_.push_back(std::move(answer));
        return ready_.back().request_id;
    }

    std::expected<ks::library::ReadAnswer, ks::library::ReaderFailure>
    next_read(std::chrono::milliseconds /*timeout*/) override {
        if (answered_ == lose_after_) {
            return std::unexpected{ks::library::ReaderFailure{
                .error = ks::library::ReaderError::Lost, .message = "the reader is lost"}};
        }
        if (ready_.empty()) {
            return std::unexpected{ks::library::ReaderFailure{
                .error = ks::library::ReaderError::Other, .message = "no answer is owed"}};
        }
        ks::library::ReadAnswer answer = std::move(ready_.front());
        ready_.pop_front();
        ++answered_;
        return answer;
    }

private:
    std::size_t lose_after_;
    Asks* asks_;
    std::uint32_t next_id_ = 1;
    std::size_t answered_ = 0;
    std::deque<ks::library::ReadAnswer> ready_;
};

struct Fixture {
    TempDir dir;
    fs::path music = dir.path() / "music";
    std::vector<std::size_t> commits;
    int connects = 0;
    std::size_t lose_after = SIZE_MAX;
    Asks asks;

    Fixture() { fs::create_directories(music); }

    /// How many times the file with `text` was asked for.
    [[nodiscard]] std::size_t asks_for(const std::string& text) const {
        return static_cast<std::size_t>(std::ranges::count(asks, text, &Asks::value_type::first));
    }

    ks::library::ScanOptions options(sys_seconds start) {
        ks::library::ScanOptions options;
        options.start = start;
        options.on_commit = [this](std::size_t files) { commits.push_back(files); };
        return options;
    }

    ks::library::Connect connect() {
        return [this]() -> std::expected<std::unique_ptr<ks::library::Reader>, std::string> {
            ++connects;
            return std::make_unique<TestReader>(lose_after, asks);
        };
    }

    ks::library::ScanReport scan(ks::library::Database& db, const ks::library::ScanOptions& given) {
        auto report = ks::library::scan(db, given, connect());
        REQUIRE(report.has_value());
        return std::move(*report);
    }
};

const ks::library::File& file_at(const ks::library::Listing& listing, const std::string& path) {
    const auto at = std::ranges::find(listing.files, path, &ks::library::File::path);
    REQUIRE(at != listing.files.end());
    return *at;
}

const ks::library::Track& track_of(const ks::library::Listing& listing,
                                   const ks::library::File& file) {
    REQUIRE(file.track_id.has_value());
    const auto at =
        std::ranges::find(listing.tracks, file.track_id.value_or(-1), &ks::library::Track::id);
    REQUIRE(at != listing.tracks.end());
    return *at;
}

ks::library::Listing listing_of(const ks::library::Database& db) {
    auto listing = ks::library::list_files(db);
    REQUIRE(listing.has_value());
    return std::move(*listing);
}

} // namespace

TEST_CASE("reading: the hash is stored high half first, each big-endian", "[library]") {
    const std::array<std::uint8_t, 16> expected{0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08,
                                                0xF1, 0xF2, 0xF3, 0xF4, 0xF5, 0xF6, 0xF7, 0xF8};
    CHECK(ks::library::detail::hash_bytes(0x0102030405060708ULL, 0xF1F2F3F4F5F6F7F8ULL) ==
          expected);
}

TEST_CASE("reading: new, changed, and refused files", "[library]") {
    Fixture fx;
    REQUIRE(!fx.dir.path().empty());
    auto db = ks::library::open_writer(fx.dir.path() / "library", true);
    REQUIRE(db.has_value());
    REQUIRE(ks::library::add_music_folder(*db, fx.music, kStart).has_value());
    write(fx.music / "a.mp3", "read 0102030405060708 f1f2f3f4f5f6f7f8 A");
    write(fx.music / "sub" / "b.flac", "read 0102030405060708 f1f2f3f4f5f6f7f8 B");
    write(fx.music / "c.mp3", "refuse not music");

    const ks::library::ScanReport first = fx.scan(*db, fx.options(kStart));
    CAPTURE(first.messages);
    CHECK(first.whole);
    CHECK(fx.connects == 1);
    CHECK(first.folders.front().counts == ks::library::FolderCounts{.found = 3,
                                                                    .added = 2,
                                                                    .moved = 0,
                                                                    .changed = 0,
                                                                    .unchanged = 0,
                                                                    .refused = 1,
                                                                    .unavailable = 0,
                                                                    .missing = 0,
                                                                    .skipped = 0});
    CHECK(first.messages == std::vector<std::string>{"warning: " + (fx.music / "c.mp3").string() +
                                                     ": refused: not music"});

    ks::library::Listing listing = listing_of(*db);
    REQUIRE(listing.files.size() == 3);
    REQUIRE(listing.tracks.size() == 1);
    const ks::library::File a = file_at(listing, "a.mp3");
    const ks::library::File& b = file_at(listing, "sub/b.flac");
    const ks::library::File& c = file_at(listing, "c.mp3");
    CHECK(a.added_at == kStart);
    CHECK(a.tags.front() == "A");
    CHECK(b.tags.front() == "B");
    CHECK(a.track_id == b.track_id);
    CHECK(a.size == static_cast<std::int64_t>(fs::file_size(fx.music / "a.mp3")));
    const ks::library::Track& track = track_of(listing, a);
    CHECK(track.hash ==
          ks::library::detail::hash_bytes(0x0102030405060708ULL, 0xF1F2F3F4F5F6F7F8ULL));
    CHECK(track.hash_version == 2);
    CHECK(track.codec == "flac");
    CHECK(track.sample_rate == 48'000);
    CHECK(track.channels == 2);
    CHECK(track.frames == 1'000);
    CHECK(c.refused == "not music");
    CHECK_FALSE(c.track_id.has_value());
    CHECK(std::ranges::all_of(c.tags, [](const std::string& tag) { return tag.empty(); }));

    SECTION("read again, they keep their rows; the old track stays") {
        write(fx.music / "a.mp3", "read 1 2 A2");
        write(fx.music / "c.mp3", "read 0102030405060708 f1f2f3f4f5f6f7f8 C");
        write(fx.music / "sub" / "b.flac", "refuse broken now");
        const ks::library::ScanReport second = fx.scan(*db, fx.options(kLater));
        CAPTURE(second.messages);
        CHECK(second.whole);
        CHECK(second.folders.front().counts.changed == 2);
        CHECK(second.folders.front().counts.refused == 1);

        listing = listing_of(*db);
        REQUIRE(listing.files.size() == 3);
        CHECK(listing.tracks.size() == 2);
        const ks::library::File& a2 = file_at(listing, "a.mp3");
        CHECK(a2.id == a.id);
        CHECK(a2.added_at == kStart);
        CHECK(a2.tags.front() == "A2");
        CHECK(a2.track_id != a.track_id);
        const ks::library::File& c2 = file_at(listing, "c.mp3");
        CHECK_FALSE(c2.refused.has_value());
        CHECK(c2.track_id == a.track_id);
        const ks::library::File& b2 = file_at(listing, "sub/b.flac");
        CHECK(b2.refused == "broken now");
        CHECK_FALSE(b2.track_id.has_value());
        CHECK(b2.tags.front().empty());
    }

    SECTION("a missing file back and changed is present once it's read") {
        const std::string text = "read 5 6 Back";
        fs::remove(fx.music / "a.mp3");
        CHECK(fx.scan(*db, fx.options(kLater)).folders.front().counts.missing == 1);
        write(fx.music / "a.mp3", text);
        const ks::library::ScanReport back = fx.scan(*db, fx.options(kLater));
        CHECK(back.folders.front().counts.changed == 1);
        const ks::library::Listing after = listing_of(*db);
        const ks::library::File& again = file_at(after, "a.mp3");
        CHECK(again.id == a.id);
        CHECK_FALSE(again.missing_since.has_value());
        CHECK(again.tags.front() == "Back");
    }
}

TEST_CASE("reading: moves", "[library]") {
    Fixture fx;
    REQUIRE(!fx.dir.path().empty());
    auto db = ks::library::open_writer(fx.dir.path() / "library", true);
    REQUIRE(db.has_value());
    REQUIRE(ks::library::add_music_folder(*db, fx.music, kStart).has_value());
    // Something stays, so that the folder is never offline.
    write(fx.music / "keep.mp3", "read 9 9 Keep");
    const sys_seconds later2 = kLater + seconds{100};
    const sys_seconds later3 = kLater + seconds{200};

    SECTION("renamed within the folder: moved, not missing") {
        write(fx.music / "a.mp3", "read 1 1 A");
        static_cast<void>(fx.scan(*db, fx.options(kStart)));
        const ks::library::File was = file_at(listing_of(*db), "a.mp3");
        fs::remove(fx.music / "a.mp3");
        write(fx.music / "sub" / "b.mp3", "read 1 1 B");
        const ks::library::ScanReport report = fx.scan(*db, fx.options(kLater));
        CAPTURE(report.messages);
        CHECK(report.whole);
        CHECK(report.folders.front().counts == ks::library::FolderCounts{.found = 2,
                                                                         .added = 0,
                                                                         .moved = 1,
                                                                         .changed = 0,
                                                                         .unchanged = 1,
                                                                         .refused = 0,
                                                                         .unavailable = 0,
                                                                         .missing = 0,
                                                                         .skipped = 0});
        const ks::library::Listing after = listing_of(*db);
        CHECK(after.files.size() == 2);
        const ks::library::File& now = file_at(after, "sub/b.mp3");
        CHECK(now.id == was.id);
        CHECK(now.added_at == kStart);
        CHECK(now.track_id == was.track_id);
        CHECK(now.tags.front() == "B");
        CHECK_FALSE(now.missing_since.has_value());
    }

    SECTION("missing in an earlier scan: moved, and not this scan's missing") {
        write(fx.music / "a.mp3", "read 1 1 A");
        static_cast<void>(fx.scan(*db, fx.options(kStart)));
        fs::remove(fx.music / "a.mp3");
        CHECK(fx.scan(*db, fx.options(kLater)).folders.front().counts.missing == 1);
        write(fx.music / "b.mp3", "read 1 1 B");
        const ks::library::FolderCounts counts =
            fx.scan(*db, fx.options(later2)).folders.front().counts;
        CHECK(counts.moved == 1);
        CHECK(counts.missing == 0);
    }

    SECTION("the same file name first, then the one missing longest") {
        write(fx.music / "x" / "one.mp3", "read 3 3 X");
        write(fx.music / "y" / "two.mp3", "read 3 3 Y");
        write(fx.music / "w" / "song.mp3", "read 3 3 W");
        static_cast<void>(fx.scan(*db, fx.options(kStart)));
        const ks::library::Listing before = listing_of(*db);
        fs::remove_all(fx.music / "y");
        static_cast<void>(fx.scan(*db, fx.options(kLater)));
        fs::remove_all(fx.music / "x");
        fs::remove_all(fx.music / "w");
        static_cast<void>(fx.scan(*db, fx.options(later2)));

        // Three missing: w/song.mp3 has the name; y/two.mp3 went first.
        write(fx.music / "z" / "song.mp3", "read 3 3 Z");
        write(fx.music / "z" / "three.mp3", "read 3 3 Z3");
        const ks::library::ScanReport report = fx.scan(*db, fx.options(later3));
        CAPTURE(report.messages);
        CHECK(report.folders.front().counts.moved == 2);
        CHECK(report.folders.front().counts.added == 0);
        const ks::library::Listing after = listing_of(*db);
        CHECK(file_at(after, "z/song.mp3").id == file_at(before, "w/song.mp3").id);
        CHECK(file_at(after, "z/three.mp3").id == file_at(before, "y/two.mp3").id);
        const ks::library::File& left = file_at(after, "x/one.mp3");
        CHECK(left.id == file_at(before, "x/one.mp3").id);
        CHECK(left.missing_since == later2);
    }

    SECTION("a missing file back at its path isn't taken by a new one") {
        write(fx.music / "a.mp3", "read 4 4 A");
        static_cast<void>(fx.scan(*db, fx.options(kStart)));
        const ks::library::File was = file_at(listing_of(*db), "a.mp3");
        fs::remove(fx.music / "a.mp3");
        static_cast<void>(fx.scan(*db, fx.options(kLater)));
        // "0.mp3" is read first, while a.mp3's row is still missing.
        write(fx.music / "0.mp3", "read 4 4 Zero");
        write(fx.music / "a.mp3", "read 4 4 A, changed");
        const ks::library::ScanReport report = fx.scan(*db, fx.options(later2));
        CAPTURE(report.messages);
        CHECK(report.folders.front().counts.added == 1);
        CHECK(report.folders.front().counts.changed == 1);
        CHECK(report.folders.front().counts.moved == 0);
        const ks::library::Listing after = listing_of(*db);
        CHECK(file_at(after, "a.mp3").id == was.id);
        CHECK(file_at(after, "0.mp3").id != was.id);
        CHECK(file_at(after, "0.mp3").track_id == was.track_id);
    }

    SECTION("a copy of a present file is a new row of its track") {
        write(fx.music / "a.mp3", "read 5 5 A");
        static_cast<void>(fx.scan(*db, fx.options(kStart)));
        write(fx.music / "copy.mp3", "read 5 5 A");
        const ks::library::ScanReport report = fx.scan(*db, fx.options(kLater));
        CHECK(report.folders.front().counts.added == 1);
        CHECK(report.folders.front().counts.moved == 0);
        const ks::library::Listing after = listing_of(*db);
        CHECK(file_at(after, "copy.mp3").added_at == kLater);
        CHECK(file_at(after, "copy.mp3").track_id == file_at(after, "a.mp3").track_id);
    }
}

TEST_CASE("reading: batches", "[library]") {
    Fixture fx;
    REQUIRE(!fx.dir.path().empty());
    auto db = ks::library::open_writer(fx.dir.path() / "library", true);
    REQUIRE(db.has_value());
    REQUIRE(ks::library::add_music_folder(*db, fx.music, kStart).has_value());
    for (int i = 0; i < 5; ++i) {
        write(fx.music / ("f" + std::to_string(i) + ".mp3"),
              "read " + std::to_string(i) + " 0 T" + std::to_string(i));
    }

    SECTION("at most batch_files answers in each") {
        ks::library::ScanOptions given = fx.options(kStart);
        given.batch_files = 2;
        CHECK(fx.scan(*db, given).whole);
        CHECK(fx.commits == std::vector<std::size_t>{2, 2, 1});
    }

    SECTION("committed once batch_time has passed") {
        ks::library::ScanOptions given = fx.options(kStart);
        given.batch_time = std::chrono::milliseconds{0};
        CHECK(fx.scan(*db, given).whole);
        CHECK(fx.commits == std::vector<std::size_t>{1, 1, 1, 1, 1});
    }
    CHECK(listing_of(*db).files.size() == 5);
}

TEST_CASE("reading: a lost reader", "[library]") {
    Fixture fx;
    REQUIRE(!fx.dir.path().empty());
    auto db = ks::library::open_writer(fx.dir.path() / "library", true);
    REQUIRE(db.has_value());
    REQUIRE(ks::library::add_music_folder(*db, fx.music, kStart).has_value());
    for (int i = 0; i < 4; ++i) {
        write(fx.music / ("f" + std::to_string(i) + ".mp3"),
              "read " + std::to_string(i) + " 0 T" + std::to_string(i));
    }
    fx.lose_after = 1;
    const ks::library::ScanReport report = fx.scan(*db, fx.options(kStart));
    CAPTURE(report.messages);
    CHECK_FALSE(report.whole);
    CHECK(report.messages == std::vector<std::string>{"the reader is lost"});
    CHECK(report.folders.front().counts.added == 1);
    CHECK(report.folders.front().counts.unavailable == 3);
    CHECK(listing_of(*db).files.size() == 1);
    const auto folders = ks::library::music_folders(*db);
    REQUIRE(folders.has_value());
    CHECK_FALSE(folders->front().scanned_at.has_value());
}

TEST_CASE("reading: a file that can't be opened is unavailable", "[library]") {
    if (::geteuid() == 0) {
        SKIP("root can open a file of mode 000");
    }
    Fixture fx;
    REQUIRE(!fx.dir.path().empty());
    auto db = ks::library::open_writer(fx.dir.path() / "library", true);
    REQUIRE(db.has_value());
    REQUIRE(ks::library::add_music_folder(*db, fx.music, kStart).has_value());
    write(fx.music / "locked.mp3", "read 1 1 L");
    write(fx.music / "open.mp3", "read 2 2 O");
    fs::permissions(fx.music / "locked.mp3", fs::perms::none);

    const ks::library::ScanReport report = fx.scan(*db, fx.options(kStart));
    CAPTURE(report.messages);
    CHECK_FALSE(report.whole);
    REQUIRE(report.messages.size() == 1);
    CHECK(report.messages.front().starts_with((fx.music / "locked.mp3").string() +
                                              ": unavailable: "));
    CHECK(report.folders.front().counts.unavailable == 1);
    CHECK(report.folders.front().counts.added == 1);
    const ks::library::Listing listing = listing_of(*db);
    REQUIRE(listing.files.size() == 1);
    CHECK(listing.files.front().path == "open.mp3");
}

TEST_CASE("reading: unavailable files are asked again, then left", "[library]") {
    using std::chrono::milliseconds;
    Fixture fx;
    REQUIRE(!fx.dir.path().empty());
    auto db = ks::library::open_writer(fx.dir.path() / "library", true);
    REQUIRE(db.has_value());
    REQUIRE(ks::library::add_music_folder(*db, fx.music, kStart).has_value());
    const std::string once = "flaky 1 1 1 Once";
    const std::string thrice = "flaky 3 2 2 Thrice";
    write(fx.music / "once.mp3", once);
    write(fx.music / "thrice.mp3", thrice);
    write(fx.music / "plain.mp3", "read 3 3 Plain");

    ks::library::ScanOptions options = fx.options(kStart);
    options.first_retry = milliseconds{40};
    options.second_retry = milliseconds{80};
    const ks::library::ScanReport report = fx.scan(*db, options);
    CAPTURE(report.messages);
    CHECK_FALSE(report.whole);
    // The reader says "no answer is owed" if it's asked for one while none
    // is: that would be a lost reader's line.
    REQUIRE(report.messages.size() == 1);
    CHECK(report.messages.front() ==
          (fx.music / "thrice.mp3").string() + ": unavailable: no worker");
    CHECK(report.folders.front().counts.added == 2);
    CHECK(report.folders.front().counts.unavailable == 1);
    CHECK(fx.asks_for(once) == 2);
    CHECK(fx.asks_for(thrice) == 3);
    CHECK(fx.asks_for("read 3 3 Plain") == 1);

    std::vector<std::chrono::steady_clock::time_point> times;
    for (const auto& [text, when] : fx.asks) {
        if (text == thrice) {
            times.push_back(when);
        }
    }
    REQUIRE(times.size() == 3);
    CHECK(times.at(1) - times.at(0) >= options.first_retry);
    CHECK(times.at(2) - times.at(1) >= options.second_retry);

    const ks::library::Listing listing = listing_of(*db);
    CHECK(listing.files.size() == 2);
    CHECK(std::ranges::find(listing.files, "thrice.mp3", &ks::library::File::path) ==
          listing.files.end());
}

TEST_CASE("reading: NotSupported stops the asking", "[library]") {
    Fixture fx;
    REQUIRE(!fx.dir.path().empty());
    auto db = ks::library::open_writer(fx.dir.path() / "library", true);
    REQUIRE(db.has_value());
    REQUIRE(ks::library::add_music_folder(*db, fx.music, kStart).has_value());
    constexpr std::size_t kFiles = 30;
    for (std::size_t i = 0; i < kFiles; ++i) {
        const std::string name = "f" + std::to_string(10 + i);
        write(fx.music / (name + ".mp3"),
              i == 2 ? std::string{"stop"} : "read " + std::to_string(i + 1) + " 0 " + name);
    }
    const ks::library::ScanReport report = fx.scan(*db, fx.options(kStart));
    CAPTURE(report.messages);
    CHECK_FALSE(report.whole);
    REQUIRE(report.messages.size() == 1);
    CHECK(report.messages.front() ==
          (fx.music / "f12.mp3").string() + ": unavailable: kool_spin is stopping");
    CHECK(report.folders.front().counts.added == 2);
    CHECK(report.folders.front().counts.unavailable == kFiles - 2);
    CHECK(fx.asks.size() < kFiles);
    for (const auto& [text, when] : fx.asks) {
        CHECK(fx.asks_for(text) == 1);
    }
    CHECK(listing_of(*db).files.size() == 2);
}

TEST_CASE("reading: a progress line while files are read", "[library]") {
    using std::chrono::milliseconds;
    Fixture fx;
    REQUIRE(!fx.dir.path().empty());
    auto db = ks::library::open_writer(fx.dir.path() / "library", true);
    REQUIRE(db.has_value());
    REQUIRE(ks::library::add_music_folder(*db, fx.music, kStart).has_value());
    write(fx.music / "a.mp3", "read 1 1 A");
    write(fx.music / "b.mp3", "flaky 1 2 2 B");

    ks::library::ScanOptions options = fx.options(kStart);
    options.first_retry = milliseconds{100};
    options.progress_every = milliseconds{20};
    const ks::library::ScanReport report = fx.scan(*db, options);
    CAPTURE(report.messages);
    CHECK(report.whole);
    REQUIRE_FALSE(report.messages.empty());
    // While b waits to be asked again, a has been read.
    CHECK(std::ranges::count(report.messages, std::string{"read 1 of 2 files"}) >= 1);
    for (const std::string& line : report.messages) {
        CHECK((line == "read 1 of 2 files" || line == "read 2 of 2 files"));
    }
}
