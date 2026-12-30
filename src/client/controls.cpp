// SPDX-License-Identifier: GPL-3.0-or-later

#include <ks/client/controls.h>

#include <ks/client/command.h>
#include <ks/client/session.h>
#include <ks/client/snapshot.h>
#include <ks/ipc/command.h>
#include <ks/ipc/messages.h>
#include <ks/ipc/region.h>
#include <ks/ipc/state.h>

#include "controls_impl.h"

#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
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

std::optional<std::uint32_t> Controls::slot() const noexcept {
    return has_ring() ? std::optional{impl_->slot} : std::nullopt;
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
    return impl_ && impl_->state != nullptr && read_state(*impl_->state, snapshot);
}

Controls make_controls(ipc::Region state, ipc::Region ring, std::uint32_t slot) {
    auto impl = std::make_unique<Controls::Impl>(Controls::Impl{.state_region = std::move(state),
                                                                .state = nullptr,
                                                                .ring_region = std::nullopt,
                                                                .producer = std::nullopt,
                                                                .next_sequence = 1,
                                                                .slot = slot});
    impl->state = impl->state_region.at<ipc::EngineState>(ipc::kSegmentHeaderSize);
    if (auto* const commands = ring.at<ipc::CommandRing>(ipc::kSegmentHeaderSize);
        commands != nullptr && slot < ipc::kStateClients) {
        impl->ring_region = std::move(ring);
        impl->producer.emplace(*commands);
    }
    return Controls{std::move(impl)};
}

} // namespace ks::client
