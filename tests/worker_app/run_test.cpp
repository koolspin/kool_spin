// SPDX-License-Identifier: GPL-3.0-or-later
// ks-worker as a process: a reply larger than its socket's buffer, which on
// macOS is only a few KiB, arrives whole.

#include <ks/ipc/connection.h>
#include <ks/ipc/fd.h>
#include <ks/ipc/fd_passing.h>
#include <ks/ipc/messages.h>
#include <ks/supervisor/spawn.h>

#include "processes_support.h"
#include "protocol_support.h"
#include "read_support.h"
#include "segments_support.h"
#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstddef>
#include <expected>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <system_error>
#include <utility>
#include <variant>
#include <vector>

namespace {

namespace msg = ks::ipc::msg;
using ks::ipc::Fd;

} // namespace

TEST_CASE("Worker: a reply larger than the socket's buffer", "[worker_app]") {
    const ks::ipc::test::TempDir dir;
    REQUIRE(!dir.path().empty());
    const std::filesystem::path file = ks::read_job::test::copy_fixture(dir.path(), "tone.flac");
    ks::tags::Tags tags;
    for (const ks::ipc::TagField field : ks::read_job::test::kTagFields) {
        ks::tags::field(tags, field) = std::string(ks::ipc::max_tag_size(field), 'x');
    }
    ks::read_job::test::tag_file(file, tags);

    std::expected<std::pair<Fd, Fd>, std::error_code> pair = ks::ipc::socket_pair();
    REQUIRE(pair.has_value());
    REQUIRE(ks::ipc::test::set_buffer_sizes(pair->first.get(), 4'096));
    REQUIRE(ks::ipc::test::set_buffer_sizes(pair->second.get(), 4'096));
    const std::vector<ks::supervisor::Inherit> inherit{{.parent = pair->second.get(), .child = 3}};
    ks::processes::test::Process worker =
        ks::processes::test::start(KS_WORKER_PATH, {"--supervisor-fd", "3", "--library"}, inherit);
    REQUIRE(worker.pid() > 0);
    pair->second.reset();
    REQUIRE(ks::ipc::test::set_nonblocking(pair->first.get()));
    ks::ipc::Connection connection{std::move(pair->first)};

    const Fd opened = ks::decode::test::open_file(file);
    const std::array<int, 1> fds{opened.get()};
    REQUIRE(ks::processes::test::send(
        connection, ks::ipc::Message{.request_id = 7, .body = msg::ReadFile{}}, fds));

    // Nothing is read yet, so the reply can't all have been written: the
    // worker waits to write the rest, rather than exiting without it.
    CHECK_FALSE(worker.wait(ks::processes::test::Milliseconds{500}).has_value());
    const std::optional<ks::processes::test::Received> answer =
        ks::processes::test::receive(connection);
    REQUIRE(ks::processes::test::is<msg::FileRead>(answer, 7));
    if (answer) {
        const auto& read = std::get<msg::FileRead>(answer->message.body);
        CHECK(read.tags.front().size() == ks::ipc::kMaxTagSize);
        CHECK(read.tags.back().size() == ks::ipc::kMaxTagSize);
    }
    CHECK(worker.wait() == 0);
}
