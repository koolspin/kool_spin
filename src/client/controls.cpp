// SPDX-License-Identifier: GPL-3.0-or-later

#include <ks/client/controls.h>

#include <ks/client/command.h>
#include <ks/client/session.h>
#include <ks/client/snapshot.h>
#include <ks/ipc/messages.h>
#include <ks/ipc/state.h>

#include <cstdint>
#include <expected>
#include <memory>
#include <string>
#include <utility>

// Stubs, until specs/ui-process/spec.md is built.

namespace ks::client {

struct Controls::Impl {};

namespace {

Error not_yet() {
    return Error{.kind = ErrorKind::Closed,
                 .code = ipc::ErrorCode::NotSupported,
                 .text = "not implemented yet"};
}

} // namespace

Controls::Controls(std::unique_ptr<Impl> impl) noexcept : impl_{std::move(impl)} {}
Controls::Controls(Controls&&) noexcept = default;
Controls& Controls::operator=(Controls&&) noexcept = default;
Controls::~Controls() = default;

bool Controls::has_ring() const noexcept {
    return false;
}

std::expected<std::uint64_t, Error> Controls::send(const Command& /*command*/) {
    return std::unexpected{not_yet()};
}

bool Controls::read(Snapshot& /*snapshot*/) {
    return false;
}

bool read_state(ipc::EngineState& /*state*/, Snapshot& /*snapshot*/) {
    return false;
}

Result<std::uint32_t> Session::start_attach_ui() {
    return std::unexpected{not_yet()};
}

Result<std::uint32_t> Session::start_watch_decks() {
    return std::unexpected{not_yet()};
}

Result<std::uint32_t> Session::start_load(std::uint32_t /*deck*/, const std::string& /*path*/) {
    return std::unexpected{not_yet()};
}

Result<std::uint32_t> Session::start_unload(std::uint32_t /*deck*/) {
    return std::unexpected{not_yet()};
}

Result<std::uint32_t> Session::start_stop() {
    return std::unexpected{not_yet()};
}

Result<ipc::Message> Session::next_event(Milliseconds /*timeout*/) {
    return std::unexpected{not_yet()};
}

Result<void> Session::answer_ping(std::uint32_t /*request_id*/) {
    return std::unexpected{not_yet()};
}

Result<void> Session::answer_show(std::uint32_t /*request_id*/) {
    return std::unexpected{not_yet()};
}

Result<void> Session::answer_stop(std::uint32_t /*request_id*/) {
    return std::unexpected{not_yet()};
}

int Session::socket() const noexcept {
    return -1;
}

Result<Controls> Session::take_controls() {
    return std::unexpected{not_yet()};
}

} // namespace ks::client
