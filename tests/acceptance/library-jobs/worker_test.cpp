// SPDX-License-Identifier: GPL-3.0-or-later
// Acceptance tests for specs/library-jobs/spec.md: the worker's answer when
// its file's drive fails (requirement 12).

#include <ks/decode/decoder.h>
#include <ks/ipc/connection.h>
#include <ks/ipc/fd.h>
#include <ks/ipc/fd_passing.h>
#include <ks/ipc/log.h>
#include <ks/ipc/messages.h>
#include <ks/ipc/region.h>
#include <ks/supervisor/spawn.h>
#include <ks/worker_app/read.h>

#include "decode_support.h"
#include "jobs_support.h"
#include "processes_support.h"
#include "read_support.h"
#include "segments_support.h"
#include "tracks_support.h"
#include <catch2/catch_test_macros.hpp>
#include <fcntl.h>

#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace {

namespace fs = std::filesystem;
namespace msg = ks::ipc::msg;
using ks::decode::Source;
using ks::decode::test::FailingSource;
using ks::decode::test::source_for;
using ks::ipc::ErrorCode;
using ks::ipc::Fd;
using ks::read_job::test::fixture;
using ks::read_job::test::never;

constexpr std::string_view kCantRead = "can't read the file now: ";

/// A source whose every call fails with `error`.
class BrokenSource final : public Source {
public:
    explicit BrokenSource(int error) noexcept : error_{error} {}

    std::expected<std::size_t, int> read_at(std::uint64_t /*offset*/,
                                            std::span<std::byte> /*buffer*/) override {
        return std::unexpected{error_};
    }

    std::expected<std::uint64_t, int> size() override { return std::unexpected{error_}; }

private:
    int error_;
};

/// The failure of reading `audio` and `tags`, which must fail.
ks::worker_app::ReadFailure failure_of(std::unique_ptr<Source> audio,
                                       std::unique_ptr<Source> tags) {
    const std::expected<ks::worker_app::ReadResult, ks::worker_app::ReadFailure> result =
        ks::worker_app::read_file(std::move(audio), std::move(tags), never);
    REQUIRE_FALSE(result.has_value());
    return result.error();
}

/// `path`'s source, failing with EIO from byte `at` on.
std::unique_ptr<Source> failing_at(const fs::path& path, std::uint64_t at) {
    return std::make_unique<FailingSource>(source_for(path), at);
}

} // namespace

TEST_CASE("Worker: a drive that fails", "[worker][library-jobs]") {
    const ks::ipc::test::TempDir dir;
    REQUIRE(!dir.path().empty());

    SECTION("in the job's own function") {
        for (const std::string_view name : {"tone.flac", "tone.mp3", "tone_aac.m4a", "tone.wav"}) {
            const fs::path file = fixture(name);
            CAPTURE(name);

            // Both sources work.
            const std::expected<ks::worker_app::ReadResult, ks::worker_app::ReadFailure> good =
                ks::worker_app::read_file(source_for(file), source_for(file), never);
            CHECK(good.has_value());

            std::vector<std::pair<std::unique_ptr<Source>, std::unique_ptr<Source>>> failing;
            // While it's opened: its size, and its first read.
            failing.emplace_back(std::make_unique<BrokenSource>(EIO), source_for(file));
            failing.emplace_back(failing_at(file, 0), source_for(file));
            // Halfway through the hash.
            failing.emplace_back(failing_at(file, fs::file_size(file) / 2), source_for(file));
            // Only while the tags are read.
            failing.emplace_back(source_for(file), std::make_unique<BrokenSource>(EIO));
            failing.emplace_back(source_for(file), failing_at(file, 0));
            std::size_t index = 0;
            for (auto& [audio, tags] : failing) {
                CAPTURE(index);
                ++index;
                const ks::worker_app::ReadFailure failure =
                    failure_of(std::move(audio), std::move(tags));
                CAPTURE(failure.text);
                CHECK(failure.code == ErrorCode::Unavailable);
                CHECK(failure.text.starts_with(kCantRead));
            }
        }
    }

    SECTION("what is the file's own fault") {
        const fs::path text = dir.path() / "notes.txt";
        ks::logs::test::write_file(text, "not music\n");
        CHECK(failure_of(source_for(text), source_for(text)).code == ErrorCode::Refused);
        CHECK(failure_of(std::make_unique<BrokenSource>(EINVAL),
                         std::make_unique<BrokenSource>(EINVAL))
                  .code == ErrorCode::Refused);
    }
    SECTION("in the worker process") {
        // Nothing can be read through a descriptor open only for writing, as
        // nothing can from a drive that has gone.
        const fs::path file = ks::read_job::test::copy_fixture(dir.path(), "tone.flac");
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg): open() is variadic
        const Fd unreadable{::open(file.c_str(), O_WRONLY | O_CLOEXEC)};
        REQUIRE(unreadable.get() >= 0);

        std::expected<std::pair<Fd, Fd>, std::error_code> pair = ks::ipc::socket_pair();
        REQUIRE(pair.has_value());
        const std::unique_ptr<ks::decode::test::Segment> log = ks::decode::test::make_segment(
            ks::ipc::SegmentKind::Log, ks::ipc::kLogLayoutVersion, ks::ipc::kLogSegmentSize);
        const std::vector<ks::supervisor::Inherit> inherit{
            {.parent = pair->second.get(), .child = 3}, {.parent = log->fd.get(), .child = 4}};
        ks::processes::test::Process worker = ks::processes::test::start(
            ks::track_loading::test::kWorkerPath,
            {"--supervisor-fd", "3", "--log-fd", "4", "--library"}, inherit);
        REQUIRE(worker.pid() > 0);
        pair->second.reset();
        REQUIRE(ks::ipc::test::set_nonblocking(pair->first.get()));
        ks::ipc::Connection connection{std::move(pair->first)};

        const std::array<int, 1> fds{unreadable.get()};
        REQUIRE(ks::processes::test::send(
            connection, ks::ipc::Message{.request_id = 7, .body = msg::ReadFile{}}, fds));
        const std::optional<ks::processes::test::Received> answer =
            ks::processes::test::receive(connection);
        CHECK(ks::processes::test::is<msg::Error>(answer, 7));
        CHECK(ks::processes::test::error_code(answer) == ErrorCode::Unavailable);
        CHECK(worker.wait() == 0);

        auto* const segment = log->region->at<ks::ipc::LogSegment>(ks::ipc::kSegmentHeaderSize);
        REQUIRE(segment != nullptr);
        ks::track_loading::test::EngineLog lines{*segment};
        CAPTURE(lines.all());
        CHECK(lines.count(ks::ipc::LogLevel::Warning, kCantRead) == 1);
    }
}
