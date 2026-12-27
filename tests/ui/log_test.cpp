// SPDX-License-Identifier: GPL-3.0-or-later
// Where ks-ui's lines and Qt's go (specs/ui-process/spec.md requirement 19).

#include "log.h"

#include <ks/ipc/fd.h>
#include <ks/ipc/log.h>
#include <ks/ipc/region.h>
#include <ks/ipc/segment.h>

#include <catch2/catch_test_macros.hpp>
#include <unistd.h>

#include <QtLogging>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <optional>
#include <span>
#include <sstream>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace {

namespace ipc = ks::ipc;
using ks::ui::Log;
using ks::ui::QtMessages;

ipc::Fd segment(ipc::SegmentKind kind) {
    std::expected<ipc::SegmentFactory, std::error_code> factory =
        ipc::SegmentFactory::open(std::filesystem::temp_directory_path());
    REQUIRE(factory.has_value());
    std::expected<ipc::Fd, std::error_code> fd =
        factory->create(kind, ipc::kLogLayoutVersion, ipc::kLogSegmentSize);
    REQUIRE(fd.has_value());
    return std::move(fd).value_or(ipc::Fd{});
}

} // namespace

TEST_CASE("UI log: a stream", "[ui]") {
    std::ostringstream err;
    Log log{err};
    log.write(ipc::LogLevel::Info, "one");
    {
        const QtMessages messages{log};
        qWarning("two\nlines");
    }
    CHECK(err.str() == "ks-ui: one\nks-ui: two lines\n");
}

TEST_CASE("UI log: a segment", "[ui]") {
    std::ostringstream err;
    Log log{err};
    CHECK_FALSE(log.open(-1).has_value());
    CHECK_FALSE(log.open(segment(ipc::SegmentKind::EngineState).get()).has_value());

    const ipc::Fd fd = segment(ipc::SegmentKind::Log);
    REQUIRE(log.open(fd.get()).has_value());
    log.write(ipc::LogLevel::Info, "one");
    {
        const QtMessages messages{log};
        qCritical("two");
    }
    CHECK(err.str().empty());

    const std::expected<ipc::Region, ipc::MapFailure> region = ipc::Region::map(
        fd.get(), ipc::SegmentKind::Log, ipc::kLogLayoutVersion, ipc::Access::ReadWrite);
    REQUIRE(region.has_value());
    auto* const ring = region->at<ipc::LogSegment>(ipc::kSegmentHeaderSize);
    REQUIRE(ring != nullptr);
    ipc::LogReader reader{*ring};
    std::vector<std::pair<ipc::LogLevel, std::string>> lines;
    while (const std::optional<ipc::LogRecord> record = reader.next()) {
        REQUIRE(record->length <= ipc::kLogTextSize);
        std::string text;
        for (const std::uint8_t byte : std::span{record->text}.first(record->length)) {
            text.push_back(static_cast<char>(byte));
        }
        lines.emplace_back(static_cast<ipc::LogLevel>(record->level), std::move(text));
    }
    CHECK(lines == std::vector<std::pair<ipc::LogLevel, std::string>>{
                       {ipc::LogLevel::Info, "one"}, {ipc::LogLevel::Error, "two"}});
}
