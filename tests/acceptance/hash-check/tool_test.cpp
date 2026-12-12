// SPDX-License-Identifier: GPL-3.0-or-later
// Acceptance tests for specs/hash-check/spec.md: ks-hash-check, run as a
// program (requirements 3 to 15).

#include "decode_support.h"
#include "hash_check_support.h"
#include "library_support.h"
#include "read_support.h"
#include "segments_support.h"
#include "shape_files.h"
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <functional>
#include <map>
#include <optional>
#include <regex>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace {

namespace fs = std::filesystem;
using namespace std::chrono_literals;
using ks::decode::test::append_le;
using ks::decode::test::to_s16;
using ks::decode::test::tone;
using ks::decode::test::wav_header;
using ks::hash_check::test::ape_tag;
using ks::hash_check::test::Bytes;
using ks::hash_check::test::id3v1_tag;
using ks::hash_check::test::id3v2_tag;
using ks::hash_check::test::joined;
using ks::hash_check::test::kAllFixtures;
using ks::hash_check::test::kHashCheckPath;
using ks::hash_check::test::lines_starting;
using ks::hash_check::test::lyrics3_tag;
using ks::hash_check::test::read_all;
using ks::hash_check::test::repeated;
using ks::hash_check::test::run_check;
using ks::hash_check::test::shape_counts;
using ks::hash_check::test::Snapshot;
using ks::hash_check::test::snapshot_of;
using ks::hash_check::test::summary_value;
using ks::hash_check::test::write_all;
using ks::ipc::test::TempDir;
using ks::library_core::test::Finished;
using ks::library_core::test::lines_of;
using ks::library_core::test::make_folder;
using ks::library_core::test::Process;
using ks::library_core::test::skip_as_root;
using ks::library_core::test::write_file;
using ks::read_job::test::fixture;

/// A test's folders: `music` for the files, `temp` for --temp-dir, and
/// `scratch` for the program's output.
struct Folders {
    TempDir dir;
    fs::path music = dir.path() / "music";
    fs::path temp = dir.path() / "temp";
    fs::path scratch = dir.path() / "scratch";

    Folders() {
        make_folder(music);
        make_folder(temp);
        make_folder(scratch);
    }
};

/// The size of the ID3v2 tag at the start of `bytes`, with its header.
std::size_t id3v2_size(const Bytes& bytes) {
    REQUIRE(bytes.size() > 10);
    std::size_t size = 0;
    for (const std::byte b : std::span{bytes}.subspan(6, 4)) {
        size = (size << 7U) | std::to_integer<std::size_t>(b);
    }
    return 10 + size;
}

/// Writes a 16-bit stereo WAV of the 1-second tone, with `change` applied to
/// its samples, and a LIST chunk holding `info` after its data if `info`
/// isn't empty.
void write_wav(const fs::path& path, std::string_view info = {},
               const std::function<void(std::vector<std::int16_t>&)>& change = {}) {
    std::vector<std::int16_t> samples = to_s16(tone(44'100, 2, 44'100));
    if (change) {
        change(samples);
    }
    std::vector<char> data = wav_header(44'100, 2, 1, 16, samples.size() / 2);
    for (const std::int16_t sample : samples) {
        append_le(data, static_cast<std::uint16_t>(sample), 2);
    }
    if (!info.empty()) {
        std::string name{info};
        name.push_back('\0');
        if (name.size() % 2 != 0) {
            name.push_back('\0');
        }
        data.insert(data.end(), {'L', 'I', 'S', 'T'});
        append_le(data, 4 + 8 + name.size(), 4);
        data.insert(data.end(), {'I', 'N', 'F', 'O', 'I', 'N', 'A', 'M'});
        append_le(data, name.size(), 4);
        data.insert(data.end(), name.begin(), name.end());
        const std::uint64_t riff = data.size() - 8;
        for (std::size_t i = 0; i < 4; ++i) {
            data[4 + i] = static_cast<char>((riff >> (8U * i)) & 0xFFU);
        }
    }
    write_file(path, std::string_view{data.data(), data.size()});
}

/// True if `out` has a line matching `pattern`.
bool has_line(const std::string& out, const std::string& pattern) {
    const std::regex re{pattern};
    return std::ranges::any_of(
        lines_of(out), [&re](const std::string& line) { return std::regex_match(line, re); });
}

} // namespace

TEST_CASE("Hash check: clean fixtures hold", "[hash-check][tool]") {
    const Folders folders;
    for (const std::string_view name : kAllFixtures) {
        fs::copy_file(fixture(name), folders.music / name);
    }
    const Snapshot before = snapshot_of(folders.music);

    const Finished run = run_check(
        folders.scratch, {"--temp-dir", folders.temp.string(), "retag", folders.music.string()});
    CAPTURE(run.out, run.err);
    CHECK(run.status == 0);
    CHECK(lines_starting(run.out, "changed ").empty());
    CHECK(lines_starting(run.out, "failed ").empty());
    CHECK(summary_value(run.out, "files") == std::to_string(kAllFixtures.size()));
    CHECK(summary_value(run.out, "audio") == std::to_string(kAllFixtures.size()));
    CHECK(summary_value(run.out, "not audio") == "0 (none)");
    CHECK(summary_value(run.out, "failed") == "0");
    CHECK(summary_value(run.out, "changed") == "0 (none)");
    // ffmpeg wrote an ID3v2 tag at the start of the MP3; no other shape.
    CHECK(summary_value(run.out, "shapes") == "id3v2 1/0");

    CHECK(snapshot_of(folders.music) == before);
    CHECK(fs::is_empty(folders.temp));
}

TEST_CASE("Hash check: shapes are found", "[hash-check][tool]") {
    const Folders folders;
    const Bytes mp3 = read_all(fixture("tone.mp3"));
    const Bytes flac = read_all(fixture("tone.flac"));
    REQUIRE(mp3.size() > 1'000);
    REQUIRE(!flac.empty());
    const std::span<const std::byte> mp3_tag = std::span{mp3}.first(id3v2_size(mp3));
    const std::span<const std::byte> mp3_audio = std::span{mp3}.subspan(id3v2_size(mp3));
    const Bytes junk = repeated('J', 100);
    const Bytes ape = ape_tag({{"Title", "APE title"}});

    const std::vector<std::pair<std::string_view, Bytes>> files{
        {"id3v2-twice.mp3", joined({id3v2_tag("first"), mp3})},
        {"junk-before-audio.mp3", joined({mp3_tag, junk, mp3_audio})},
        {"id3v1.mp3", joined({mp3, id3v1_tag("ID3v1 title")})},
        {"apev2-end.mp3", joined({mp3, ape})},
        {"lyrics3.mp3", joined({mp3, lyrics3_tag("la la la"), id3v1_tag("ID3v1 title")})},
        {"id3v2-end.mp3", joined({mp3, id3v2_tag("at the end", true)})},
        {"cut-last-frame.mp3", Bytes{mp3.begin(), mp3.end() - 100}},
        {"bytes-after-last-frame.mp3", joined({mp3, junk})},
        {"mp3gain.mp3",
         joined({mp3, ape_tag({{"MP3GAIN_UNDO", "+003,+003,N"}, {"MP3GAIN_MINMAX", "120,180"}})})},
        {"id3v2.flac", joined({id3v2_tag("FLAC title"), flac})},
        {"id3v1.flac", joined({flac, id3v1_tag("ID3v1 title")})},
        {"apev2-end.flac", joined({flac, ape})},
    };
    for (const auto& [name, data] : files) {
        REQUIRE(write_all(folders.music / name, data));
    }

    const Finished run = run_check(
        folders.scratch, {"--temp-dir", folders.temp.string(), "retag", folders.music.string()});
    CAPTURE(run.out, run.err);
    CHECK((run.status == 0 || run.status == 1));
    CHECK(lines_starting(run.out, "failed ").empty());
    CHECK(summary_value(run.out, "audio") == std::to_string(files.size()));
    const std::map<std::string, std::pair<int, int>> counts = shape_counts(run.out);
    for (const std::string_view shape :
         {"id3v2", "id3v2-twice", "junk-before-audio", "id3v1", "apev2-end", "lyrics3", "id3v2-end",
          "cut-last-frame", "bytes-after-last-frame", "mp3gain"}) {
        CAPTURE(shape);
        const auto found = counts.find(std::string{shape});
        REQUIRE(found != counts.end());
        CHECK(found->second.first >= 1);
        CHECK(found->second.second <= found->second.first);
    }
    CHECK(fs::is_empty(folders.temp));
}

TEST_CASE("Hash check: compare finds a change", "[hash-check][tool]") {
    const Folders folders;
    const fs::path before = folders.music / "before";
    const fs::path after = folders.music / "after";
    make_folder(before);
    make_folder(after);
    const auto last_sample_up = [](std::vector<std::int16_t>& samples) {
        samples.back() = static_cast<std::int16_t>(samples.back() + 1);
    };
    write_wav(before / "a.wav");
    write_wav(after / "a.wav", {}, last_sample_up);
    write_wav(before / "b.wav");
    write_wav(after / "b.wav");
    write_wav(before / "c.wav", "one");
    write_wav(after / "c.wav", "another one");
    write_wav(before / "d.wav");
    const Snapshot files = snapshot_of(folders.music);

    const Finished run = run_check(folders.scratch, {"compare", before.string(), after.string()});
    CAPTURE(run.out, run.err);
    CHECK(run.status == 1);
    CHECK(lines_starting(run.out, "changed ") ==
          std::vector<std::string>{"changed compare " + (before / "a.wav").string()});
    CHECK(has_line(run.out, R"(  differ: last \(1 of [0-9]+\))"));
    CHECK(lines_starting(run.out, "missing ") ==
          std::vector<std::string>{"missing " + (before / "d.wav").string()});
    CHECK(lines_starting(run.out, "failed ").empty());
    CHECK(summary_value(run.out, "missing") == "1");
    CHECK(summary_value(run.out, "changed") == "1 (compare 1)");
    CHECK(snapshot_of(folders.music) == files);
}

TEST_CASE("Hash check: not audio and failures", "[hash-check][tool]") {
    skip_as_root();
    const Folders folders;
    const fs::path elsewhere = folders.dir.path() / "elsewhere";
    make_folder(elsewhere);
    fs::copy_file(fixture("tone.flac"), elsewhere / "tone.flac");

    // In path order: the unreadable file comes first.
    const fs::path locked = folders.music / "a-locked.wav";
    fs::copy_file(fixture("tone.wav"), locked);
    fs::permissions(locked, fs::perms::none);
    fs::copy_file(fixture("tone.mp3"), folders.music / "tone.mp3");
    fs::copy_file(fixture("tone.wav"), folders.music / "tone.wav");
    fs::copy_file(fixture("picture.png"), folders.music / "picture.png");
    write_file(folders.music / "notes.txt", "Not music.\n");
    fs::copy_file(fixture("tone.mp3"), folders.music / ".hidden.mp3");
    make_folder(folders.music / ".cache");
    fs::copy_file(fixture("tone.wav"), folders.music / ".cache" / "tone.wav");
    fs::create_directory_symlink(elsewhere, folders.music / "linked");

    const Finished run = run_check(
        folders.scratch, {"--temp-dir", folders.temp.string(), "retag", folders.music.string()});
    fs::permissions(locked, fs::perms::owner_read | fs::perms::owner_write);
    CAPTURE(run.out, run.err);
    CHECK(run.status == 1);
    const std::vector<std::string> failed = lines_starting(run.out, "failed ");
    REQUIRE(failed.size() == 1);
    CHECK(failed.front().starts_with("failed " + locked.string() + ": "));
    CHECK(summary_value(run.out, "files") == "5");
    CHECK(summary_value(run.out, "audio") == "2");
    CHECK(summary_value(run.out, "not audio") == "2 (no-audio 1, unreadable 1)");
    CHECK(summary_value(run.out, "failed") == "1");
    CHECK(fs::is_empty(folders.temp));
}

TEST_CASE("Hash check: stopping cleans up", "[hash-check][tool]") {
    const Folders folders;
    // Links to one file: many files to check, without the disk space.
    const fs::path original = folders.dir.path() / "tone.wav";
    fs::copy_file(fixture("tone.wav"), original);
    for (int i = 0; i < 1'000; ++i) {
        fs::create_hard_link(original, folders.music / std::format("{:04}.wav", i));
    }

    Process check{folders.scratch,
                  kHashCheckPath,
                  {"--temp-dir", folders.temp.string(), "retag", folders.music.string()}};
    // Once it has made its folder for the copies.
    const auto deadline = std::chrono::steady_clock::now() + 30s;
    while (fs::is_empty(folders.temp) && !check.wait(0ms) &&
           std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(2ms);
    }
    REQUIRE(!fs::is_empty(folders.temp));
    REQUIRE(!check.ended());

    check.signal(SIGTERM);
    const std::optional<int> status = check.wait(2s);
    CAPTURE(check.out(), check.err());
    CHECK(status.has_value());
    CHECK(fs::is_empty(folders.temp));
}

TEST_CASE("Hash check: usage", "[hash-check][tool]") {
    const Folders folders;
    const std::string music = folders.music.string();
    const std::string temp = folders.temp.string();
    const fs::path file = folders.dir.path() / "file.txt";
    write_file(file, "a file\n");
    const std::string missing = (folders.dir.path() / "missing").string();

    const std::vector<std::vector<std::string>> errors{
        {},
        {"frobnicate"},
        {"--frob", "retag", music},
        {"--temp-dir"},
        {"--temp-dir", temp, "--temp-dir", temp, "retag", music},
        {"retag"},
        {"compare", music},
        {"compare", music, music, music},
        {"retag", file.string()},
        {"retag", missing},
        {"compare", music, file.string()},
        {"--temp-dir", missing, "retag", music},
        {"--temp-dir", file.string(), "retag", music},
    };
    for (const std::vector<std::string>& args : errors) {
        CAPTURE(args);
        const Finished run = run_check(folders.scratch, args);
        CAPTURE(run.out, run.err);
        CHECK(run.status == 2);
        CHECK(run.out.empty());
        const std::vector<std::string> lines = lines_of(run.err);
        CHECK(lines.size() == 1);
        CHECK((!lines.empty() && lines.front().starts_with("ks-hash-check: ")));
    }

    const Finished help = run_check(folders.scratch, {"--help"});
    CAPTURE(help.out, help.err);
    CHECK(help.status == 0);
    CHECK(help.out.find("retag") != std::string::npos);
    CHECK(help.out.find("compare") != std::string::npos);
    CHECK(help.err.empty());
}
