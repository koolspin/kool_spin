// SPDX-License-Identifier: GPL-3.0-or-later
// Acceptance tests for specs/scanner/spec.md: scanning with the fake reader
// (fake_reader.h), in this process: the first scan, the fast path, changed,
// missing, moved, refused, and unavailable files, offline folders, batches,
// and connecting only when a file needs reading (requirements 2 to 4 and 9
// to 23).

#include <ks/library/scan.h>

#include <ks/library/database.h>
#include <ks/library/files.h>

#include "scanner_support.h"
#include <SQLiteCpp/SQLiteCpp.h>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <format>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

namespace {

using namespace ks::scanner::test;

/// A scan running on a thread of its own, with the fake reader, so the test
/// can watch the database while the fake holds an answer. The fake lets go
/// of its answers when the scan is finished or destroyed.
class BackgroundScan {
public:
    BackgroundScan(Library& lib, ks::library::ScanOptions options) : lib_{&lib} {
        thread_ = std::thread{[this, options = std::move(options)] {
            run(options);
            done_ = true;
        }};
    }
    BackgroundScan(const BackgroundScan&) = delete;
    BackgroundScan& operator=(const BackgroundScan&) = delete;
    BackgroundScan(BackgroundScan&&) = delete;
    BackgroundScan& operator=(BackgroundScan&&) = delete;
    ~BackgroundScan() { join(); }

    /// True once the scan has ended.
    [[nodiscard]] bool done() const noexcept { return done_; }

    /// Lets the held answers go, waits for the scan, and returns its report.
    ks::library::ScanReport finish() {
        join();
        CAPTURE(failure_);
        REQUIRE(report_.has_value());
        return std::move(report_).value_or(ks::library::ScanReport{});
    }

private:
    void run(const ks::library::ScanOptions& options) {
        std::expected<ks::library::Database, ks::library::OpenFailure> db =
            ks::library::open_writer(lib_->library(), true, options.start);
        if (!db) {
            failure_ = db.error().message;
            return;
        }
        std::expected<ks::library::ScanReport, ks::library::ScanFailure> report =
            ks::library::scan(*db, options, fake_connect(lib_->state()));
        if (report) {
            report_ = std::move(*report);
        } else {
            failure_ = report.error().message;
        }
    }

    void join() {
        lib_->fake().release();
        if (thread_.joinable()) {
            thread_.join();
        }
    }

    Library* lib_;
    std::thread thread_;
    std::optional<ks::library::ScanReport> report_;
    std::string failure_;
    std::atomic<bool> done_ = false;
};

/// How many files a separate, read-only connection sees.
std::int64_t files_seen(const fs::path& database) {
    SQLite::Database db{database.string(), SQLite::OPEN_READONLY};
    return db.execAndGet("SELECT count(*) FROM files").getInt64();
}

} // namespace

TEST_CASE("Scanner: a first scan", "[scanner]") {
    Library lib;
    const fs::path music = lib.add_folder("music");
    Script odd = tagged("d", "audio d");
    odd.codec = "pcm_s24le";
    odd.rate = 96'000;
    odd.channels = 1;
    odd.frames = 1'234'567;
    write_script(music / "a.mp3", tagged("a", "audio one"));
    write_script(music / "sub" / "b.flac", tagged("b", "audio two"));
    write_script(music / "sub" / "deeper" / "c.ogg", tagged("c", "audio one"));
    write_script(music / "d.wav", odd);

    std::vector<std::string> lines;
    ks::library::ScanOptions options = Library::options(kT1);
    options.on_message = [&lines](std::string_view line) { lines.emplace_back(line); };
    const ks::library::ScanReport report = lib.scan(options);
    CHECK(report.whole);
    CHECK(report.messages.empty());
    CHECK(lines.empty());
    REQUIRE(report.folders.size() == 1);
    const ks::library::FolderReport& folder = report.folders.front();
    CHECK(folder.path == music.string());
    CHECK_FALSE(folder.offline);
    CHECK(folder.counts == counts(4, 4, 0, 0, 0, 0, 0, 0, 0));
    CHECK(ks::library::describe(folder) ==
          music.string() + ": 4 found, 4 new, 0 moved, 0 changed, 0 unchanged, 0 refused, "
                           "0 unavailable, 0 missing, 0 skipped");
    CHECK(lib.scanned_at(music) == kT1);

    const ks::library::Listing listing = lib.listing();
    CHECK(paths_in(listing, music) ==
          std::vector<std::string>{"a.mp3", "d.wav", "sub/b.flac", "sub/deeper/c.ogg"});
    CHECK(listing.tracks.size() == 3);
    for (const auto& [path, script] :
         std::vector<std::pair<std::string, Script>>{{"a.mp3", tagged("a", "audio one")},
                                                     {"sub/b.flac", tagged("b", "audio two")},
                                                     {"sub/deeper/c.ogg", tagged("c", "audio one")},
                                                     {"d.wav", odd}}) {
        CAPTURE(path);
        const ks::library::File file = file_at(listing, music, path);
        CHECK(status_of(file) == status_of(music / path));
        CHECK(file.tags == script.tags);
        CHECK(file.added_at == kT1);
        CHECK_FALSE(file.missing_since.has_value());
        CHECK_FALSE(file.refused.has_value());
        const ks::library::Track track = track_of(listing, music, path);
        CHECK(track.hash == stored_hash(script.audio));
        CHECK(track.hash_version == 2);
        CHECK(track.codec == script.codec);
        CHECK(track.sample_rate == script.rate);
        CHECK(track.channels == script.channels);
        CHECK(track.frames == script.frames);
    }
    // The same audio is one track.
    CHECK(file_at(listing, music, "a.mp3").track_id ==
          file_at(listing, music, "sub/deeper/c.ogg").track_id);
}

TEST_CASE("Scanner: the fast path", "[scanner]") {
    Library lib;
    const fs::path music = lib.add_folder("music");
    for (const std::string name : {"a", "b", "c", "d", "e"}) {
        Script script = tagged(name, "audio " + name);
        script.pad = "x";
        write_script(music / (name + ".mp3"), script);
    }
    CHECK(lib.scan(kT1).whole);
    lib.fake().clear_asks();

    // Nothing changed: nothing is opened.
    const ks::library::ScanReport same = lib.scan(kT2);
    CHECK(same.whole);
    CHECK(report_for(same, music).counts == counts(5, 0, 0, 0, 5, 0, 0, 0, 0));
    CHECK(lib.fake().asks().empty());

    // a: a new modification time.
    const fs::path a = music / "a.mp3";
    set_mtime(a, status_of(a).mtime_ns + 1'000'000'000);
    // b: new contents of the same size, with its modification time set back,
    // so only its status-change time differs.
    const fs::path b = music / "b.mp3";
    const Status b_before = status_of(b);
    until_ctime_changes(b, b_before, [&] {
        Script script = tagged("b", "audio b");
        script.pad = "y";
        write_script(b, script);
        set_mtime(b, b_before.mtime_ns);
    });
    REQUIRE(status_of(b).size == b_before.size);
    REQUIRE(status_of(b).mtime_ns == b_before.mtime_ns);
    // c: replaced, through a rename, by a file of the same size and times.
    const fs::path c = music / "c.mp3";
    const Status c_before = status_of(c);
    until_ctime_changes(c, c_before, [&] {
        const fs::path replacement = lib.dir() / "c.tmp";
        Script script = tagged("c", "audio c");
        script.pad = "y";
        write_script(replacement, script);
        set_mtime(replacement, c_before.mtime_ns);
        fs::rename(replacement, c);
    });
    REQUIRE(status_of(c).size == c_before.size);
    REQUIRE(status_of(c).mtime_ns == c_before.mtime_ns);

    const ks::library::ScanReport changed = lib.scan(kT3);
    CHECK(changed.whole);
    CHECK(report_for(changed, music).counts == counts(5, 0, 0, 3, 2, 0, 0, 0, 0));
    CHECK(asked_paths(lib.fake().asks()) ==
          std::vector<std::string>{a.string(), b.string(), c.string()});
    const ks::library::Listing listing = lib.listing();
    for (const fs::path& path : {a, b, c}) {
        CAPTURE(path);
        CHECK(status_of(file_at(listing, music, path.filename().string())) == status_of(path));
    }

    // --full reads every file.
    lib.fake().clear_asks();
    ks::library::ScanOptions full = Library::options(kT4);
    full.full = true;
    const ks::library::ScanReport everything = lib.scan(full);
    CHECK(everything.whole);
    CHECK(lib.fake().asks().size() == 5);
}

TEST_CASE("Scanner: changed files", "[scanner]") {
    Library lib;
    const fs::path music = lib.add_folder("music");
    const fs::path retagged = music / "retagged.mp3";
    const fs::path reencoded = music / "reencoded.mp3";
    write_script(retagged, tagged("old", "audio x"));
    write_script(reencoded, tagged("same", "audio y"));
    static_cast<void>(lib.scan(kT1));
    const ks::library::Listing before = lib.listing();

    rewrite(retagged, tagged("new", "audio x"));
    rewrite(reencoded, tagged("same", "audio z"));
    const ks::library::ScanReport report = lib.scan(kT2);
    CHECK(report.whole);
    CHECK(report_for(report, music).counts == counts(2, 0, 0, 2, 0, 0, 0, 0, 0));

    const ks::library::Listing after = lib.listing();
    const ks::library::File old_tags = file_at(before, music, "retagged.mp3");
    const ks::library::File new_tags = file_at(after, music, "retagged.mp3");
    CHECK(new_tags.id == old_tags.id);
    CHECK(new_tags.added_at == kT1);
    CHECK(new_tags.track_id == old_tags.track_id);
    CHECK(new_tags.tags == tagged("new", "audio x").tags);
    CHECK(status_of(new_tags) == status_of(retagged));

    const ks::library::File old_audio = file_at(before, music, "reencoded.mp3");
    const ks::library::File new_audio = file_at(after, music, "reencoded.mp3");
    CHECK(new_audio.id == old_audio.id);
    CHECK(new_audio.added_at == kT1);
    CHECK(new_audio.track_id != old_audio.track_id);
    CHECK(track_of(after, music, "reencoded.mp3").hash == stored_hash("audio z"));
    // The old track stays.
    CHECK(track_with(after, old_audio.track_id.value_or(0)).hash == stored_hash("audio y"));
    CHECK(after.tracks.size() == 3);
}

TEST_CASE("Scanner: missing files", "[scanner]") {
    Library lib;
    const fs::path music = lib.add_folder("music");
    write_script(music / "sub" / "gone.mp3", tagged("gone", "audio gone"));
    write_script(music / "kept.mp3", tagged("kept", "audio kept"));
    static_cast<void>(lib.scan(kT1));
    const ks::library::File before = file_at(lib.listing(), music, "sub/gone.mp3");

    // Its folder is moved out of the music folder, which leaves the file's
    // own status as it was.
    const fs::path away = lib.dir() / "away";
    fs::rename(music / "sub", away);
    const ks::library::ScanReport first = lib.scan(kT2);
    CHECK(first.whole);
    CHECK(report_for(first, music).counts == counts(1, 0, 0, 0, 1, 0, 0, 1, 0));
    const ks::library::File missing = file_at(lib.listing(), music, "sub/gone.mp3");
    CHECK(missing.missing_since == kT2);
    CHECK(missing.id == before.id);
    CHECK(missing.tags == before.tags);
    CHECK(missing.track_id == before.track_id);
    CHECK(status_of(missing) == status_of(before));

    // Counted once.
    const ks::library::ScanReport second = lib.scan(kT3);
    CHECK(report_for(second, music).counts == counts(1, 0, 0, 0, 1, 0, 0, 0, 0));
    CHECK(file_at(lib.listing(), music, "sub/gone.mp3").missing_since == kT2);

    // Back, with the same status: present again, and not opened.
    fs::rename(away, music / "sub");
    lib.fake().clear_asks();
    const ks::library::ScanReport back = lib.scan(kT4);
    CHECK(back.whole);
    CHECK(report_for(back, music).counts == counts(2, 0, 0, 0, 2, 0, 0, 0, 0));
    CHECK(lib.fake().asks().empty());
    const ks::library::File present = file_at(lib.listing(), music, "sub/gone.mp3");
    CHECK_FALSE(present.missing_since.has_value());
    CHECK(present.id == before.id);
    CHECK(present.added_at == kT1);
}

TEST_CASE("Scanner: moved files", "[scanner]") {
    Library lib;
    const fs::path one = lib.add_folder("one");
    const fs::path two = lib.add_folder("two");

    SECTION("renamed, into a subfolder, to another folder, and copied") {
        write_script(one / "renamed.mp3", tagged("renamed", "audio r"));
        write_script(one / "nested.mp3", tagged("nested", "audio s"));
        write_script(one / "crossed.mp3", tagged("crossed", "audio t"));
        write_script(one / "original.mp3", tagged("original", "audio c"));
        static_cast<void>(lib.scan(kT1));
        const ks::library::Listing before = lib.listing();

        // Renamed, with new tags: a new file of the same audio.
        fs::remove(one / "renamed.mp3");
        write_script(one / "new name.mp3", tagged("retagged", "audio r"));
        fs::create_directories(one / "sub");
        fs::rename(one / "nested.mp3", one / "sub" / "nested.mp3");
        fs::rename(one / "crossed.mp3", two / "crossed.mp3");
        fs::copy_file(one / "original.mp3", one / "copy.mp3");

        const ks::library::ScanReport report = lib.scan(kT2);
        CHECK(report.whole);
        // Every file that left a folder is missing there, as requirement 12
        // marks it, and moved where it went.
        CHECK(report_for(report, one).counts == counts(4, 1, 2, 0, 1, 0, 0, 3, 0));
        CHECK(report_for(report, two).counts == counts(1, 0, 1, 0, 0, 0, 0, 0, 0));

        const ks::library::Listing after = lib.listing();
        CHECK(paths_in(after, one) == std::vector<std::string>{"copy.mp3", "new name.mp3",
                                                               "original.mp3", "sub/nested.mp3"});
        CHECK(paths_in(after, two) == std::vector<std::string>{"crossed.mp3"});
        for (const auto& [old_path, new_folder, new_path, tags] :
             std::vector<std::tuple<std::string, fs::path, std::string, Script>>{
                 {"renamed.mp3", one, "new name.mp3", tagged("retagged", "audio r")},
                 {"nested.mp3", one, "sub/nested.mp3", tagged("nested", "audio s")},
                 {"crossed.mp3", two, "crossed.mp3", tagged("crossed", "audio t")}}) {
            CAPTURE(old_path, new_path);
            const ks::library::File was = file_at(before, one, old_path);
            const ks::library::File now = file_at(after, new_folder, new_path);
            CHECK(now.id == was.id);
            CHECK(now.added_at == kT1);
            CHECK(now.track_id == was.track_id);
            CHECK(now.tags == tags.tags);
            CHECK_FALSE(now.missing_since.has_value());
            CHECK(status_of(now) == status_of(new_folder / new_path));
        }
        // A copy of a present file is a new file of the same track.
        const ks::library::File copy = file_at(after, one, "copy.mp3");
        const ks::library::File original = file_at(after, one, "original.mp3");
        CHECK(copy.id != original.id);
        CHECK(copy.added_at == kT2);
        CHECK(copy.track_id == original.track_id);
        CHECK(after.tracks.size() == before.tracks.size());
    }

    SECTION("with two missing files of the track, the same name wins") {
        // Something stays, so that the folder isn't offline once the two go.
        write_script(one / "keep.mp3", tagged("keep", "audio keep"));
        write_script(one / "x" / "other.mp3", tagged("other", "audio d"));
        write_script(one / "y" / "song.mp3", tagged("song", "audio d"));
        static_cast<void>(lib.scan(kT1));
        const ks::library::Listing before = lib.listing();
        fs::remove_all(one / "x");
        fs::remove_all(one / "y");
        static_cast<void>(lib.scan(kT2));

        write_script(two / "z" / "song.mp3", tagged("song", "audio d"));
        const ks::library::ScanReport report = lib.scan(kT3);
        CHECK(report_for(report, two).counts == counts(1, 0, 1, 0, 0, 0, 0, 0, 0));
        const ks::library::Listing after = lib.listing();
        CHECK(file_at(after, two, "z/song.mp3").id == file_at(before, one, "y/song.mp3").id);
        const ks::library::File other = file_at(after, one, "x/other.mp3");
        CHECK(other.missing_since == kT2);
        CHECK(other.id == file_at(before, one, "x/other.mp3").id);
    }
}

TEST_CASE("Scanner: refused files are flagged", "[scanner]") {
    Library lib;
    const fs::path music = lib.add_folder("music");
    const fs::path bad = music / "bad.mp3";
    Script refused = tagged("bad", "audio bad");
    refused.refuse = "not music at all";
    write_script(bad, refused);

    const ks::library::ScanReport first = lib.scan(kT1);
    CHECK(first.whole);
    CHECK(report_for(first, music).counts == counts(1, 0, 0, 0, 0, 1, 0, 0, 0));
    CAPTURE(first.messages);
    CHECK(lines_with(first.messages,
                     {"warning: ", bad.string(), "refused: ", "not music at all"}) == 1);
    const ks::library::File flagged = file_at(lib.listing(), music, "bad.mp3");
    CHECK(flagged.refused == "not music at all");
    CHECK_FALSE(flagged.track_id.has_value());
    CHECK(flagged.tags == no_tags());
    CHECK(flagged.added_at == kT1);
    CHECK(status_of(flagged) == status_of(bad));

    // Not asked for again while it's the same.
    lib.fake().clear_asks();
    const ks::library::ScanReport second = lib.scan(kT2);
    CHECK(report_for(second, music).counts == counts(1, 0, 0, 0, 1, 0, 0, 0, 0));
    CHECK(lib.fake().asks().empty());

    // Once it changes, it's read, and the flag goes.
    rewrite(bad, tagged("fixed", "audio fixed"));
    const ks::library::ScanReport third = lib.scan(kT3);
    CHECK(report_for(third, music).counts == counts(1, 0, 0, 1, 0, 0, 0, 0, 0));
    const ks::library::File fixed = file_at(lib.listing(), music, "bad.mp3");
    CHECK(fixed.id == flagged.id);
    CHECK_FALSE(fixed.refused.has_value());
    CHECK(fixed.tags == tagged("fixed", "audio fixed").tags);
    CHECK(track_of(lib.listing(), music, "bad.mp3").hash == stored_hash("audio fixed"));

    // A file that was read, and is refused once it changes, loses its track
    // and tags; the track stays.
    const std::int64_t track = fixed.track_id.value_or(0);
    Script broken = tagged("broken", "audio fixed");
    broken.refuse = "broken now";
    rewrite(bad, broken);
    const ks::library::ScanReport fourth = lib.scan(kT4);
    CHECK(fourth.whole);
    CHECK(report_for(fourth, music).counts == counts(1, 0, 0, 0, 0, 1, 0, 0, 0));
    const ks::library::Listing listing = lib.listing();
    const ks::library::File now = file_at(listing, music, "bad.mp3");
    CHECK(now.refused == "broken now");
    CHECK_FALSE(now.track_id.has_value());
    CHECK(now.tags == no_tags());
    CHECK(now.added_at == kT1);
    CHECK(track_with(listing, track).hash == stored_hash("audio fixed"));
}

TEST_CASE("Scanner: unavailable files", "[scanner]") {
    Library lib;
    const fs::path music = lib.add_folder("music");
    ks::library::ScanOptions options = Library::options(kT1);
    options.first_retry = 300ms;
    options.second_retry = 600ms;

    SECTION("asked again, and left") {
        const fs::path once = music / "once.mp3";
        const fs::path thrice = music / "thrice.mp3";
        const fs::path changed = music / "changed.mp3";
        Script one = tagged("once", "audio once");
        one.unavailable = 1;
        write_script(once, one);
        Script three = tagged("thrice", "audio thrice");
        three.unavailable = 3;
        write_script(thrice, three);
        write_script(changed, tagged("before", "audio changed"));

        const ks::library::ScanReport first = lib.scan(options);
        CHECK_FALSE(first.whole);
        CHECK(report_for(first, music).counts == counts(3, 2, 0, 0, 0, 0, 1, 0, 0));
        CAPTURE(first.messages);
        CHECK(lines_with(first.messages, {thrice.string(), "unavailable: "}) == 1);
        const std::vector<Ask> asks = lib.fake().asks();
        CHECK(asks_for(asks, once) == 2);
        CHECK(asks_for(asks, thrice) == 3);
        CHECK(asks_for(asks, changed) == 1);
        // Each ask again comes no sooner than its wait.
        std::vector<std::chrono::steady_clock::time_point> times;
        for (const Ask& ask : asks) {
            if (ask.path == thrice.string()) {
                times.push_back(ask.when);
            }
        }
        REQUIRE(times.size() == 3);
        CHECK(times[1] - times[0] >= options.first_retry);
        CHECK(times[2] - times[1] >= options.second_retry);

        const ks::library::Listing listing = lib.listing();
        CHECK(file_at(listing, music, "once.mp3").tags == one.tags);
        CHECK_FALSE(find_file(listing, music, "thrice.mp3").has_value());
        const ks::library::File kept = file_at(listing, music, "changed.mp3");

        // A changed file that stays unavailable keeps its old row; the next
        // scan reads the file that was left.
        Script after = tagged("after", "audio changed");
        after.unavailable = 3;
        rewrite(changed, after);
        const ks::library::ScanReport second = lib.scan(Library::options(kT2));
        CHECK_FALSE(second.whole);
        CHECK(report_for(second, music).counts == counts(3, 1, 0, 0, 1, 0, 1, 0, 0));
        const ks::library::Listing later = lib.listing();
        CHECK(file_at(later, music, "thrice.mp3").tags == three.tags);
        CHECK(file_at(later, music, "changed.mp3") == kept);

        const ks::library::ScanReport third = lib.scan(Library::options(kT3));
        CHECK(third.whole);
        CHECK(report_for(third, music).counts == counts(3, 0, 0, 1, 2, 0, 0, 0, 0));
        CHECK(file_at(lib.listing(), music, "changed.mp3").tags == after.tags);
    }

    SECTION("NotSupported: nothing more is asked for") {
        constexpr std::size_t kFiles = 40;
        for (std::size_t i = 0; i < kFiles; ++i) {
            const std::string name = std::format("f{:02}", i);
            Script script = tagged(name, "audio " + name);
            script.not_supported = i == 2;
            write_script(music / (name + ".mp3"), script);
        }
        const ks::library::ScanReport report = lib.scan(options);
        CHECK_FALSE(report.whole);
        CHECK(report_for(report, music).counts == counts(kFiles, 2, 0, 0, 0, 0, kFiles - 2, 0, 0));
        CHECK(paths_in(lib.listing(), music) == std::vector<std::string>{"f00.mp3", "f01.mp3"});
        // None was asked for twice, and some never were.
        const std::vector<Ask> asks = lib.fake().asks();
        for (std::size_t i = 0; i < kFiles; ++i) {
            CHECK(asks_for(asks, music / std::format("f{:02}.mp3", i)) <= 1);
        }
        CHECK(asks.size() < kFiles);
    }
}

TEST_CASE("Scanner: offline folders", "[scanner]") {
    Library lib;
    const fs::path present = lib.add_folder("present");
    write_script(present / "a.mp3", tagged("a", "audio a"));

    SECTION("a folder that's gone, and one that's empty") {
        const fs::path gone = lib.add_folder("gone");
        const fs::path emptied = lib.add_folder("emptied");
        const fs::path empty = lib.add_folder("empty");
        write_script(gone / "g1.mp3", tagged("g1", "audio g1"));
        write_script(gone / "g2.mp3", tagged("g2", "audio g2"));
        write_script(emptied / "e1.mp3", tagged("e1", "audio e1"));
        write_script(emptied / "e2.mp3", tagged("e2", "audio e2"));
        CHECK(lib.scan(kT1).whole);
        const ks::library::Listing before = lib.listing();

        fs::remove_all(gone);
        fs::remove(emptied / "e1.mp3");
        fs::remove(emptied / "e2.mp3");
        write_script(present / "b.mp3", tagged("b", "audio b"));
        const ks::library::ScanReport report = lib.scan(kT2);
        CHECK_FALSE(report.whole);
        CAPTURE(report.messages);
        CHECK(report_for(report, gone).offline);
        CHECK(report_for(report, emptied).offline);
        CHECK(lines_with(report.messages, {gone.string() + ": offline: "}) == 1);
        CHECK(lines_with(report.messages, {emptied.string() + ": offline: ", "2"}) == 1);
        CHECK_FALSE(report_for(report, present).offline);
        CHECK(report_for(report, present).counts == counts(2, 1, 0, 0, 1, 0, 0, 0, 0));
        // An empty folder with no files in the library isn't offline.
        CHECK_FALSE(report_for(report, empty).offline);
        CHECK(report_for(report, empty).counts == counts(0, 0, 0, 0, 0, 0, 0, 0, 0));

        // The offline folders' files are as they were.
        const ks::library::Listing after = lib.listing();
        for (const auto& [folder, path] : std::vector<std::pair<fs::path, std::string>>{
                 {gone, "g1.mp3"}, {gone, "g2.mp3"}, {emptied, "e1.mp3"}, {emptied, "e2.mp3"}}) {
            CAPTURE(folder, path);
            CHECK(file_at(after, folder, path) == file_at(before, folder, path));
        }
        CHECK(lib.scanned_at(present) == kT2);
        CHECK(lib.scanned_at(empty) == kT2);
        CHECK(lib.scanned_at(gone) == kT1);
        CHECK(lib.scanned_at(emptied) == kT1);
    }

    SECTION("a subfolder that can't be listed") {
        ks::library_core::test::skip_as_root();
        write_script(present / "locked" / "b.mp3", tagged("b", "audio b"));
        CHECK(lib.scan(kT1).whole);
        const ks::library::File before = file_at(lib.listing(), present, "locked/b.mp3");

        fs::permissions(present / "locked", fs::perms::none);
        write_script(present / "c.mp3", tagged("c", "audio c"));
        const ks::library::ScanReport report = lib.scan(kT2);
        fs::permissions(present / "locked", fs::perms::owner_all);
        CHECK_FALSE(report.whole);
        CAPTURE(report.messages);
        CHECK(lines_with(report.messages, {(present / "locked").string(), "can't list: "}) == 1);
        CHECK_FALSE(report_for(report, present).offline);
        CHECK(report_for(report, present).counts == counts(2, 1, 0, 0, 1, 0, 0, 0, 0));
        const ks::library::Listing after = lib.listing();
        CHECK(file_at(after, present, "locked/b.mp3") == before);
        CHECK(find_file(after, present, "c.mp3").has_value());
        // Not walked whole.
        CHECK(lib.scanned_at(present) == kT1);
    }
}

TEST_CASE("Scanner: written in batches", "[scanner]") {
    Library lib;
    const fs::path music = lib.add_folder("music");

    SECTION("at most 500 files a transaction") {
        constexpr std::size_t kFiles = 1'300;
        for (std::size_t i = 0; i < kFiles; ++i) {
            const std::string name = std::format("f{:04}", i);
            Script script = tagged(name, "audio " + name);
            // The 1,201st asked for, in the order of their paths.
            script.hold = i == 1'200;
            write_script(music / (name + ".mp3"), script);
        }
        ks::library::ScanOptions options = Library::options(kT1);
        // Only the count commits.
        options.batch_time = std::chrono::hours{1};
        BackgroundScan scan{lib, options};
        REQUIRE(eventually([&] { return lib.fake().holding() == 1 || scan.done(); }, 60s));
        REQUIRE(lib.fake().holding() == 1);
        CHECK(eventually([&] { return files_seen(lib.database()) >= 1'000; }, 10s));
        CHECK(lib.fake().holding() == 1);
        const ks::library::ScanReport report = scan.finish();
        CHECK(report.whole);
        CHECK(files_seen(lib.database()) == static_cast<std::int64_t>(kFiles));
    }

    SECTION("and at least every so often") {
        constexpr std::size_t kFiles = 50;
        for (std::size_t i = 0; i < kFiles; ++i) {
            const std::string name = std::format("f{:02}", i);
            Script script = tagged(name, "audio " + name);
            script.hold = i == 10;
            write_script(music / (name + ".mp3"), script);
        }
        ks::library::ScanOptions options = Library::options(kT1);
        options.batch_time = 100ms;
        BackgroundScan scan{lib, options};
        REQUIRE(eventually([&] { return lib.fake().holding() == 1 || scan.done(); }, 60s));
        REQUIRE(lib.fake().holding() == 1);
        // Every file but the held one is answered, and committed while the
        // fake still holds it.
        CHECK(eventually([&] { return files_seen(lib.database()) == kFiles - 1; }, 10s));
        CHECK(lib.fake().holding() == 1);
        CHECK(scan.finish().whole);
        CHECK(files_seen(lib.database()) == static_cast<std::int64_t>(kFiles));
    }
}

TEST_CASE("Scanner: connecting only when needed", "[scanner]") {
    Library lib;
    const fs::path music = lib.add_folder("music");

    SECTION("nothing to read, no connection") {
        CHECK(lib.scan(kT1).whole);
        CHECK(lib.fake().connects() == 0);
        write_script(music / "a.mp3", tagged("a", "audio a"));
        write_script(music / "b.mp3", tagged("b", "audio b"));
        CHECK(lib.scan(kT2).whole);
        CHECK(lib.fake().connects() == 1);
        const ks::library::ScanReport again = lib.scan(kT3);
        CHECK(again.whole);
        CHECK(report_for(again, music).counts == counts(2, 0, 0, 0, 2, 0, 0, 0, 0));
        CHECK(lib.fake().connects() == 1);
    }

    SECTION("a connection that fails") {
        write_script(music / "kept.mp3", tagged("kept", "audio kept"));
        write_script(music / "gone.mp3", tagged("gone", "audio gone"));
        CHECK(lib.scan(kT1).whole);
        fs::remove(music / "gone.mp3");
        write_script(music / "new1.mp3", tagged("new1", "audio new1"));
        write_script(music / "new2.mp3", tagged("new2", "audio new2"));

        int calls = 0;
        const ks::library::Connect refuse =
            [&calls]() -> std::expected<std::unique_ptr<ks::library::Reader>, std::string> {
            ++calls;
            return std::unexpected{std::string{"no kool_spin here"}};
        };
        std::expected<ks::library::ScanReport, ks::library::ScanFailure> report;
        {
            std::expected<ks::library::Database, ks::library::OpenFailure> db = lib.writer(kT2);
            report = ks::library::scan(*db, Library::options(kT2), refuse);
        }
        REQUIRE(report.has_value());
        CHECK(calls == 1);
        CHECK_FALSE(report->whole);
        CHECK(report_for(*report, music).counts == counts(3, 0, 0, 0, 1, 0, 2, 1, 0));
        CAPTURE(report->messages);
        // One line says why; the files' own lines, if they give the reason
        // too, say that they're unavailable.
        CHECK(std::ranges::count_if(report->messages, [](const std::string& line) {
                  return line.contains("no kool_spin here") && !line.contains("unavailable: ");
              }) == 1);
        const ks::library::Listing listing = lib.listing();
        CHECK_FALSE(find_file(listing, music, "new1.mp3").has_value());
        CHECK_FALSE(find_file(listing, music, "new2.mp3").has_value());
        CHECK(file_at(listing, music, "gone.mp3").missing_since == kT2);
    }
}
