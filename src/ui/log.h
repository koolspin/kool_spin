// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// Private to ks::ui: where ks-ui's lines and Qt's go (specs/ui-process/spec.md
/// requirement 19).

#include <ks/ipc/log.h>
#include <ks/ipc/region.h>

#include <expected>
#include <memory>
#include <mutex>
#include <optional>
#include <ostream>
#include <string>
#include <string_view>

namespace ks::ui {

/// ks-ui's log: the log segment that kool_spin gave it, or a stream. Any
/// thread may write.
class Log {
public:
    /// Lines go to `err`, each after `ks-ui: `.
    explicit Log(std::ostream& err) : err_{&err} {}

    /// Lines go to the log segment `fd` from now on. Says why not if it isn't
    /// one.
    [[nodiscard]] std::expected<void, std::string> open(int fd);

    void write(ipc::LogLevel level, std::string_view line);

private:
    std::mutex mutex_;
    std::ostream* err_;
    std::optional<ipc::Region> region_;
    /// Writes into region_'s own mapping.
    std::unique_ptr<ipc::LogWriter> writer_;
};

/// Sends Qt's messages to `log` for as long as it lives. One at a time.
class QtMessages {
public:
    explicit QtMessages(Log& log);
    QtMessages(const QtMessages&) = delete;
    QtMessages& operator=(const QtMessages&) = delete;
    QtMessages(QtMessages&&) = delete;
    QtMessages& operator=(QtMessages&&) = delete;
    ~QtMessages();
};

} // namespace ks::ui
