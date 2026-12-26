// SPDX-License-Identifier: GPL-3.0-or-later
// Who is at the other end of a socket (specs/ui-process/spec.md requirement 3).

#include <ks/ipc/fd.h>
#include <ks/ipc/listener.h>

#include <catch2/catch_test_macros.hpp>
#include <unistd.h>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <optional>
#include <string>
#include <system_error>
#include <thread>
#include <utility>

TEST_CASE("Peer: its process ID", "[ipc]") {
    std::string name = (std::filesystem::temp_directory_path() / "ks-peer-XXXXXX").string();
    REQUIRE(::mkdtemp(name.data()) != nullptr);
    const std::filesystem::path dir = std::filesystem::canonical(name);
    {
        auto listener = ks::ipc::Listener::open(dir);
        REQUIRE(listener.has_value());
        const auto client = ks::ipc::connect_to_supervisor(dir, ::geteuid());
        REQUIRE(client.has_value());
        std::optional<ks::ipc::Fd> server;
        for (int i = 0; i < 30'000 && !server; ++i) {
            auto accepted = listener->accept(::geteuid());
            REQUIRE(accepted.has_value());
            if (*accepted) {
                server = std::move(**accepted);
            } else {
                std::this_thread::sleep_for(std::chrono::milliseconds{1});
            }
        }
        const int socket = server ? server->get() : -1;
        CHECK(ks::ipc::peer_process_id(socket).value_or(0) == ::getpid());
    }
    std::error_code ignored;
    std::filesystem::remove_all(dir, ignored);
    CHECK_FALSE(ks::ipc::peer_process_id(-1).has_value());
}
