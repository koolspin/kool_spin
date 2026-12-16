// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// Private to ks::worker_app: a source that remembers why a read failed, so
/// that a library job can tell a drive that failed from a file at fault
/// (specs/library-jobs/spec.md requirement 12).

#include <ks/decode/decoder.h>

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <span>
#include <utility>

namespace ks::worker_app {

/// Passes another source's answers on, and keeps the first error that isn't
/// the file's own fault: FFmpeg and TagLib can make do without what they
/// couldn't read, and give a result that's wrong.
class WatchedSource final : public decode::Source {
public:
    /// `failed` outlives this.
    WatchedSource(std::unique_ptr<decode::Source> inner, std::optional<int>& failed) noexcept
        : inner_{std::move(inner)}, failed_{&failed} {}

    std::expected<std::size_t, int> read_at(std::uint64_t offset,
                                            std::span<std::byte> buffer) override {
        return watched(inner_->read_at(offset, buffer));
    }

    std::expected<std::uint64_t, int> size() override { return watched(inner_->size()); }

private:
    template <typename T>
    std::expected<T, int> watched(std::expected<T, int> result) {
        // EINVAL is FdSource's for something that isn't a regular file.
        if (!result && result.error() != EINVAL && !*failed_) {
            *failed_ = result.error();
        }
        return result;
    }

    std::unique_ptr<decode::Source> inner_;
    std::optional<int>* failed_;
};

} // namespace ks::worker_app
