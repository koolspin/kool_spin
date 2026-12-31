// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// A session's command ring and its mapping of the engine's state, apart from
/// its connection (specs/ui-process/spec.md requirement 22): what a UI's main
/// thread uses, while another thread owns the session. Neither ever waits.

#include <ks/client/command.h>
#include <ks/client/snapshot.h>
#include <ks/ipc/region.h>
#include <ks/ipc/state.h>

#include <cstdint>
#include <expected>
#include <memory>
#include <optional>

namespace ks::client {

struct Error;

/// Comes from Session::take_controls(). Used from one thread at a time, which
/// needn't be the session's. The engine plays on, and takes commands, whether
/// or not the session or kool_spin is still there.
class Controls {
public:
    Controls(const Controls&) = delete;
    Controls& operator=(const Controls&) = delete;
    Controls(Controls&&) noexcept;
    Controls& operator=(Controls&&) noexcept;
    ~Controls();

    /// True if the session had a ring.
    [[nodiscard]] bool has_ring() const noexcept;

    /// The ring's client slot, below ipc::kStateClients: whose ClientInfo says
    /// which commands the engine has read. Nothing without a ring.
    [[nodiscard]] std::optional<std::uint32_t> slot() const noexcept;

    /// As Session::send(): writes `command` into the ring, and returns its
    /// sequence number. NoRing without one, and RingUnavailable if it's full
    /// or corrupt.
    [[nodiscard]] std::expected<std::uint64_t, Error> send(const Command& command);

    /// As read_state(), of the engine's state.
    [[nodiscard]] bool read(Snapshot& snapshot);

private:
    friend class Session;
    friend Controls make_controls(ipc::Region state, ipc::Region ring, std::uint32_t slot);
    struct Impl;
    explicit Controls(std::unique_ptr<Impl> impl) noexcept;

    std::unique_ptr<Impl> impl_;
};

/// Controls over an engine-state segment, `state`, and a command-ring segment,
/// `ring`, that a test has made and mapped, with the ring's `slot`
/// (specs/deck-views/spec.md requirement 29). Without a ring if `ring` is too
/// small for one or `slot` is ipc::kStateClients or more. `state` must be of
/// ipc::kEngineStateSegmentSize.
[[nodiscard]] Controls make_controls(ipc::Region state, ipc::Region ring, std::uint32_t slot);

/// Reads each block of `state` into `snapshot`, trying each one once. A block
/// that is being written, or that holds an invalid value, leaves its part of
/// `snapshot` as it was. True if it read every block. (`state` isn't const
/// because a seqlock's reader needs a reference it can load atomically
/// through; it never writes.)
[[nodiscard]] bool read_state(ipc::EngineState& state, Snapshot& snapshot);

} // namespace ks::client
