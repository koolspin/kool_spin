// SPDX-License-Identifier: GPL-3.0-or-later
#include <ks/hash_check_app/report.h>

#include <ks/decode/decoder.h>

#include <xxhash.h>

#include <cstddef>
#include <format>
#include <span>
#include <string>
#include <string_view>

namespace ks::hash_check_app {

PacketDigest digest_of(std::span<const std::byte> payload) {
    return PacketDigest{.size = payload.size(),
                        .hash = XXH3_64bits(payload.data(), payload.size())};
}

std::string where_differ(std::span<const PacketDigest> before,
                         std::span<const PacketDigest> after) {
    if (before.size() != after.size()) {
        return "count";
    }
    const std::size_t count = before.size();
    std::size_t differ = 0;
    bool first = false;
    bool last = false;
    bool middle = false;
    for (std::size_t i = 0; i < count; ++i) {
        if (before[i] == after[i]) {
            continue;
        }
        ++differ;
        first = first || i == 0;
        last = last || i + 1 == count;
        middle = middle || (i != 0 && i + 1 != count);
    }
    std::string where;
    for (const auto& [applies, word] :
         {std::pair{first, "first"}, std::pair{last, "last"}, std::pair{middle, "middle"}}) {
        if (applies) {
            where += where.empty() ? "" : " ";
            where += word;
        }
    }
    return std::format("{} ({} of {})", where.empty() ? "none" : where, differ, count);
}

std::string_view reason_name(decode::RefusalReason reason) {
    switch (reason) {
    case decode::RefusalReason::Unreadable:
        return "unreadable";
    case decode::RefusalReason::NoAudio:
        return "no-audio";
    case decode::RefusalReason::Unsupported:
        return "unsupported";
    case decode::RefusalReason::BadRate:
        return "bad-rate";
    case decode::RefusalReason::BadChannels:
        return "bad-channels";
    case decode::RefusalReason::TooLong:
        return "too-long";
    }
    return "unknown";
}

} // namespace ks::hash_check_app
