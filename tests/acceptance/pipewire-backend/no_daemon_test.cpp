// SPDX-License-Identifier: GPL-3.0-or-later
// Acceptance tests for specs/pipewire-backend/spec.md: a system with no
// PipeWire daemon to connect to, which every macOS is (requirements 1 and 3).

#include <ks/engine/audio_backend.h>
#include <ks/engine/pipewire_backend.h>

#include <catch2/catch_test_macros.hpp>
#include <stdlib.h> // NOLINT(modernize-deprecated-headers): mkdtemp() and setenv() are POSIX's
#include <unistd.h>

#include <expected>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace {

using ks::engine::BackendError;
using ks::engine::list_pipewire_devices;
using ks::engine::PipeWireDevice;
using ks::engine::PipeWireDeviceSource;

} // namespace

TEST_CASE("PipeWire: no daemon", "[pipewire-backend]") {
    // An empty runtime directory, so that it can't find the machine's own.
    std::string dir = (std::filesystem::temp_directory_path() / "ks-no-pipewire-XXXXXX").string();
    REQUIRE(::mkdtemp(dir.data()) != nullptr);
    // NOLINTBEGIN(concurrency-mt-unsafe): the test has no other thread yet
    REQUIRE(::setenv("PIPEWIRE_RUNTIME_DIR", dir.c_str(), 1) == 0);
    REQUIRE(::setenv("XDG_RUNTIME_DIR", dir.c_str(), 1) == 0);
    REQUIRE(::unsetenv("PIPEWIRE_REMOTE") == 0);
    // NOLINTEND(concurrency-mt-unsafe)

    const std::expected<std::vector<PipeWireDevice>, BackendError> listed = list_pipewire_devices();
    REQUIRE_FALSE(listed.has_value());
    CHECK(listed.error().kind == BackendError::Kind::NoBackend);
    CHECK_FALSE(listed.error().message.empty());

    const std::expected<std::unique_ptr<PipeWireDeviceSource>, BackendError> created =
        PipeWireDeviceSource::create({.node_name = "sink"});
    REQUIRE_FALSE(created.has_value());
    CHECK(created.error().kind == BackendError::Kind::NoBackend);
    CHECK_FALSE(created.error().message.empty());

    static_cast<void>(::rmdir(dir.c_str()));
}
