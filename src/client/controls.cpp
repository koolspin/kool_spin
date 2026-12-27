// SPDX-License-Identifier: GPL-3.0-or-later

#include <ks/client/controls.h>

#include <ks/client/command.h>
#include <ks/client/session.h>
#include <ks/client/snapshot.h>
#include <ks/ipc/command.h>
#include <ks/ipc/messages.h>

#include "controls_impl.h"

#include <cstdint>
#include <expected>
#include <memory>
#include <utility>

namespace ks::client {

Result<std::uint64_t> push_command(Producer& producer, std::uint64_t& next,
                                   const Command& command) {
    const std::uint64_t sequence = next;
    const ipc::CommandSlot slot{.sequence = sequence,
                                .type = static_cast<std::uint32_t>(command.type),
                                .target = command.target,
                                .payload = command.payload};
    // A corrupt ring takes nothing either.
    if (!producer.try_push(slot)) {
        return std::unexpected{
            Error{.kind = ErrorKind::RingUnavailable,
                  .code = ipc::ErrorCode::BadMessage,
                  .text = producer.corrupt() ? "the ring is corrupt" : "the ring is full"}};
    }
    ++next;
    return sequence;
}

Controls::Controls(std::unique_ptr<Impl> impl) noexcept : impl_{std::move(impl)} {}
Controls::Controls(Controls&&) noexcept = default;
Controls& Controls::operator=(Controls&&) noexcept = default;
Controls::~Controls() = default;

bool Controls::has_ring() const noexcept {
    return impl_ && impl_->producer.has_value();
}

std::expected<std::uint64_t, Error> Controls::send(const Command& command) {
    if (!impl_ || !impl_->producer) {
        return std::unexpected{Error{.kind = ErrorKind::NoRing,
                                     .code = ipc::ErrorCode::BadMessage,
                                     .text = "the session has no ring"}};
    }
    return push_command(*impl_->producer, impl_->next_sequence, command);
}

bool Controls::read(Snapshot& snapshot) {
    return impl_ && read_state(*impl_->state, snapshot);
}

} // namespace ks::client
