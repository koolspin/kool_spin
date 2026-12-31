// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// Private to ks::client: writing into a command ring, for Session and
/// Controls, and what Controls holds.

#include <ks/client/command.h>
#include <ks/client/controls.h>
#include <ks/client/session.h>
#include <ks/ipc/command.h>
#include <ks/ipc/region.h>
#include <ks/ipc/spsc_ring.h>
#include <ks/ipc/state.h>

#include <cstdint>
#include <optional>

namespace ks::client {

using Producer = ipc::RingProducer<ipc::CommandSlot, ipc::kCommandRingCapacity>;

/// Writes `command` with the sequence number `next`, and moves that on.
/// RingUnavailable, and nothing changed, if the ring is full or corrupt.
[[nodiscard]] Result<std::uint64_t> push_command(Producer& producer, std::uint64_t& next,
                                                 const Command& command);

struct Controls::Impl {
    /// The engine-state segment, mapped read-only, and the state inside it.
    ipc::Region state_region;
    ipc::EngineState* state = nullptr;
    /// The command ring, mapped read-write, if there is one.
    std::optional<ipc::Region> ring_region;
    std::optional<Producer> producer;
    std::uint64_t next_sequence = 1;
    /// The ring's client slot.
    std::uint32_t slot = 0;
};

} // namespace ks::client
