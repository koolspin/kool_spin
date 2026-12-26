// SPDX-License-Identifier: GPL-3.0-or-later

#include "log.h"

#include <ks/ipc/log.h>
#include <ks/ipc/region.h>
#include <ks/ipc/segment.h>

#include <QMessageLogContext>
#include <QString>
#include <QtLogging>
#include <atomic>
#include <expected>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>

namespace ks::ui {

namespace {

/// Where Qt's messages go. Qt's handler can reach only a global.
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables): see above
std::atomic<Log*> qt_log{nullptr};

ipc::LogLevel level_of(QtMsgType type) {
    switch (type) {
    case QtDebugMsg:
    case QtInfoMsg:
        return ipc::LogLevel::Info;
    case QtWarningMsg:
        return ipc::LogLevel::Warning;
    case QtCriticalMsg:
    case QtFatalMsg:
        break;
    }
    return ipc::LogLevel::Error;
}

void handle(QtMsgType type, const QMessageLogContext& context, const QString& message) {
    if (Log* const log = qt_log.load()) {
        log->write(level_of(type),
                   qFormatLogMessage(type, context, message).simplified().toStdString());
    }
}

} // namespace

std::expected<void, std::string> Log::open(int fd) {
    std::expected<ipc::Region, ipc::MapFailure> region =
        ipc::Region::map(fd, ipc::SegmentKind::Log, ipc::kLogLayoutVersion, ipc::Access::ReadWrite);
    auto* const segment = region ? region->at<ipc::LogSegment>(ipc::kSegmentHeaderSize) : nullptr;
    if (segment == nullptr) {
        return std::unexpected{std::string{"it isn't a log segment"}};
    }
    const std::scoped_lock lock{mutex_};
    region_ = std::move(*region);
    writer_ = std::make_unique<ipc::LogWriter>(*segment);
    return {};
}

void Log::write(ipc::LogLevel level, std::string_view line) {
    const std::scoped_lock lock{mutex_};
    if (writer_) {
        writer_->write(level, line);
    } else {
        *err_ << "ks-ui: " << line << '\n' << std::flush;
    }
}

QtMessages::QtMessages(Log& log) {
    qt_log = &log;
    qInstallMessageHandler(handle);
}

QtMessages::~QtMessages() {
    qInstallMessageHandler(nullptr);
    qt_log = nullptr;
}

} // namespace ks::ui
