// SPDX-License-Identifier: GPL-3.0-or-later
// The analysis cache (specs/analysis-storage/spec.md requirements 5 to 9).
// Stubs: the build loop writes them.

#include <ks/library/analysis_cache.h>

#include <array>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace ks::library {

namespace {

constexpr std::string_view kNotBuilt = "not built yet";

} // namespace

std::optional<std::filesystem::path>
cache_directory_path(std::optional<std::string_view> /*home*/,
                     std::optional<std::string_view> /*xdg_cache_home*/,
                     std::optional<std::string_view> /*account_home*/) {
    return std::nullopt;
}

std::optional<std::filesystem::path> default_cache_directory_path() {
    return std::nullopt;
}

std::expected<void, std::string> prepare_cache_folder(const std::filesystem::path& /*folder*/,
                                                      bool /*named*/) {
    return std::unexpected{std::string{kNotBuilt}};
}

CacheHeader header_of(const CacheContents& /*contents*/) noexcept {
    return CacheHeader{};
}

std::filesystem::path cache_file_path(const std::filesystem::path& /*folder*/,
                                      const std::array<std::uint8_t, 16>& /*hash*/,
                                      std::uint32_t /*hash_version*/) {
    return {};
}

std::expected<void, std::string> write_cache_file(const std::filesystem::path& /*folder*/,
                                                  const CacheContents& /*contents*/) {
    return std::unexpected{std::string{kNotBuilt}};
}

std::expected<void, std::string> check_cache_file(const std::filesystem::path& /*folder*/,
                                                  const CacheHeader& /*expected*/) {
    return std::unexpected{std::string{kNotBuilt}};
}

std::expected<CacheContents, std::string> read_cache_file(const std::filesystem::path& /*folder*/,
                                                          const CacheHeader& /*expected*/) {
    return std::unexpected{std::string{kNotBuilt}};
}

} // namespace ks::library
