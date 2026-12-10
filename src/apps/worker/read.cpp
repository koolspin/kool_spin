// SPDX-License-Identifier: GPL-3.0-or-later
#include <ks/worker_app/read.h>

#include <ks/decode/decoder.h>
#include <ks/decode/identity.h>
#include <ks/ipc/messages.h>
#include <ks/tags/tags.h>

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <system_error>
#include <utility>
#include <variant>

namespace ks::worker_app {

namespace {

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

/// The text of a read_identity() failure.
std::string text_of(const decode::IdentityFailure& failure) {
    if (const auto* const refusal = std::get_if<decode::Refusal>(&failure)) {
        return refusal->text;
    }
    return std::get<decode::ReadError>(failure).text;
}

} // namespace

ReadFailure cant_read_now(int error) {
    return ReadFailure{.code = ipc::ErrorCode::Unavailable,
                       .text = "can't read the file now: " +
                               std::error_code{error, std::generic_category()}.message()};
}

std::expected<ReadResult, ReadFailure> read_file(std::unique_ptr<decode::Source> audio,
                                                 std::unique_ptr<decode::Source> tags,
                                                 const std::function<bool()>& stopping) {
    std::optional<int> failed;
    const std::expected<decode::AudioIdentity, decode::IdentityFailure> identity =
        decode::read_identity(std::make_unique<WatchedSource>(std::move(audio), failed), stopping);
    if (failed) {
        return std::unexpected{cant_read_now(*failed)};
    }
    if (!identity) {
        return std::unexpected{
            ReadFailure{.code = ipc::ErrorCode::Refused, .text = text_of(identity.error())}};
    }

    WatchedSource tag_source{std::move(tags), failed};
    const tags::Tags found = tags::read_tags(tag_source, identity->container, identity->codec);
    if (failed) {
        return std::unexpected{cant_read_now(*failed)};
    }

    ReadResult result{.file = {.hash_low = identity->hash.low,
                               .hash_high = identity->hash.high,
                               .hash_version = decode::kAudioHashVersion,
                               .sample_rate = identity->sample_rate,
                               .channels = identity->channels,
                               .frames = identity->frames,
                               .codec = identity->codec.substr(0, ipc::kMaxCodecNameSize),
                               .tags = {}},
                      .packets = identity->packets};
    std::size_t index = 0;
    for (std::string& tag : result.file.tags) {
        tag = tags::field(found, static_cast<ipc::TagField>(index));
        ++index;
    }
    return result;
}

} // namespace ks::worker_app
