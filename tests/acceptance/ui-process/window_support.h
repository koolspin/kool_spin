// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Helpers for the ui-process acceptance tests that open the real window, in
// this process and offscreen, or that run the real ks-ui.

#include <ks/ui/window.h>

#include "logs_support.h"
#include "ui_support.h"
#include <catch2/catch_test_macros.hpp>
#include <signal.h>
#include <sys/types.h>

#include <QCoreApplication>
#include <QEvent>
#include <QEventLoop>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPointF>
#include <QQmlApplicationEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QString>
#include <QVariant>
#include <Qt>
#include <QtGlobal>
#include <csignal>
#include <expected>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace ks::ui_process::test {

/// The arguments of ks-ui, with `more`. Asks Qt for its offscreen platform,
/// here and in whatever the test starts, so that no test opens a window on the
/// developer's desktop.
class Arguments {
public:
    explicit Arguments(std::vector<std::string> more = {}) : text_{std::move(more)} {
        qputenv("QT_QPA_PLATFORM", "offscreen");
        text_.insert(text_.begin(), "ks-ui");
        for (std::string& argument : text_) {
            argv_.push_back(argument.data());
        }
        argv_.push_back(nullptr);
    }

    int& argc() noexcept { return argc_; }
    char** argv() noexcept { return argv_.data(); }

private:
    std::vector<std::string> text_;
    std::vector<char*> argv_;
    /// Without the null pointer at the end: `text_` has no "ks-ui" yet.
    int argc_ = static_cast<int>(text_.size()) + 1;
};

/// The item called `name` in `item` or below it, if it's there. Goes by what
/// is drawn in what, so it also finds what a Repeater or a popup made.
// NOLINTNEXTLINE(misc-no-recursion): as deep as the window's items
inline QQuickItem* find_item(QQuickItem* item, const QString& name) {
    if (item == nullptr || item->objectName() == name) {
        return item;
    }
    QQuickItem* found = nullptr;
    for (QQuickItem* const child : item->childItems()) {
        found = found == nullptr ? find_item(child, name) : found;
    }
    return found;
}

/// The window, connected to the session in `runtime_dir`, on this thread. The
/// supervisor sees a UI that was started by hand. Without a `runtime_dir`, it
/// shows a session that the test makes up (specs/deck-views/spec.md requirement
/// 29).
class Window {
public:
    explicit Window(const std::filesystem::path& runtime_dir) {
        load();
        ui::connect_window(engine_, runtime_dir, events());
        REQUIRE(until([this] { return window_->isExposed(); }));
    }
    Window() {
        load();
        made_up_ = std::make_unique<ui::MadeUpSession>(engine_, events());
        REQUIRE(until([this] { return window_->isExposed(); }));
    }
    Window(const Window&) = delete;
    Window& operator=(const Window&) = delete;
    Window(Window&&) = delete;
    Window& operator=(Window&&) = delete;
    /// Deletes what Qt has put off deleting, such as the shade behind a popup
    /// that has just closed: no event loop runs after this, so it would leak.
    ~Window() { QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete); }

    /// Runs the event loop until `done()` is true, or kLong has passed. What
    /// `done()` last returned.
    template <typename Done>
    bool until(Done done) {
        return run(done, kLong);
    }

    /// Runs the event loop for `time`.
    void pump(Milliseconds time) {
        static_cast<void>(run([] { return false; }, time));
    }

    [[nodiscard]] QQuickItem* item(std::string_view name) const {
        return find_item(window_->contentItem(),
                         QString::fromUtf8(name.data(), static_cast<qsizetype>(name.size())));
    }

    /// The text of the item called `name`, or `(none)`.
    [[nodiscard]] std::string text(std::string_view name) const {
        const QQuickItem* const found = item(name);
        return found == nullptr ? "(none)" : found->property("text").toString().toStdString();
    }

    /// Runs the event loop until the item called `name` says `text`.
    bool says(std::string_view name, std::string_view expected) {
        const bool said = until([&] { return text(name) == expected; });
        UNSCOPED_INFO(name << ": " << text(name));
        return said;
    }

    [[nodiscard]] bool visible(std::string_view name) const {
        const QQuickItem* const found = item(name);
        return found != nullptr && found->isVisible();
    }
    [[nodiscard]] bool enabled(std::string_view name) const {
        const QQuickItem* const found = item(name);
        return found != nullptr && found->isEnabled();
    }

    /// Clicks in the middle of the item called `name`, once it can be clicked.
    void click(std::string_view name) {
        CAPTURE(name);
        REQUIRE(until([&] { return visible(name) && enabled(name) && item(name)->width() > 0; }));
        // A popup may still be growing into its place.
        pump(Milliseconds{50});
        const QQuickItem* const target = item(name);
        REQUIRE(target != nullptr);
        const QPointF at =
            target->mapToScene(QPointF{target->width() / 2.0, target->height() / 2.0});
        const QPointF global = window_->mapToGlobal(at);
        QMouseEvent press{
            QEvent::MouseButtonPress, at, global, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier};
        QCoreApplication::sendEvent(window_, &press);
        QMouseEvent release{
            QEvent::MouseButtonRelease, at, global, Qt::LeftButton, Qt::NoButton, Qt::NoModifier};
        QCoreApplication::sendEvent(window_, &release);
    }

    void press(Qt::Key key) {
        QKeyEvent down{QEvent::KeyPress, key, Qt::NoModifier};
        QCoreApplication::sendEvent(window_, &down);
        QKeyEvent up{QEvent::KeyRelease, key, Qt::NoModifier};
        QCoreApplication::sendEvent(window_, &up);
    }

    /// Writes `path` into the field called `name`.
    void fill(std::string_view name, const std::filesystem::path& path) const {
        QQuickItem* const field = item(name);
        REQUIRE(field != nullptr);
        field->setProperty("text", QString::fromStdString(path.string()));
    }

    /// Closes it, as the user would.
    void close() { window_->close(); }

    [[nodiscard]] QQuickWindow& window() const noexcept { return *window_; }
    /// The session that the test makes up.
    [[nodiscard]] ui::MadeUpSession& made_up() {
        REQUIRE(made_up_ != nullptr);
        return *made_up_;
    }
    [[nodiscard]] int finished() const noexcept { return finished_; }
    [[nodiscard]] const std::vector<std::string>& log() const noexcept { return log_; }

private:
    void load() {
        const std::expected<QQuickWindow*, std::string> loaded = ui::load_window(engine_);
        CAPTURE(loaded.error_or(std::string{}));
        REQUIRE(loaded.has_value());
        window_ = *loaded;
    }

    [[nodiscard]] ui::WindowEvents events() {
        return {.log = [this](std::string_view line) { log_.emplace_back(line); },
                .finished = [this] { ++finished_; }};
    }

    template <typename Done>
    bool run(Done done, Milliseconds timeout) {
        const Clock::time_point deadline = Clock::now() + timeout;
        while (!done()) {
            if (Clock::now() >= deadline) {
                return false;
            }
            QCoreApplication::processEvents(QEventLoop::WaitForMoreEvents | QEventLoop::AllEvents,
                                            5);
            std::this_thread::sleep_for(Milliseconds{1});
        }
        return true;
    }

    Arguments arguments_;
    /// Null if the test has one already.
    std::unique_ptr<QGuiApplication> application_ =
        QCoreApplication::instance() == nullptr
            ? std::make_unique<QGuiApplication>(arguments_.argc(), arguments_.argv())
            : nullptr;
    std::vector<std::string> log_;
    int finished_ = 0;
    QQmlApplicationEngine engine_;
    QQuickWindow* window_ = nullptr;
    std::unique_ptr<ui::MadeUpSession> made_up_;
};

/// Kills whatever ks-ui a kool_spin that logs in `logs` has started, and that
/// a failed test has left.
class UiReaper {
public:
    explicit UiReaper(std::filesystem::path logs) : logs_{std::move(logs)} {}
    UiReaper(const UiReaper&) = delete;
    UiReaper& operator=(const UiReaper&) = delete;
    UiReaper(UiReaper&&) = delete;
    UiReaper& operator=(UiReaper&&) = delete;
    ~UiReaper() {
        try {
            for (const std::filesystem::path& folder : logs::test::session_folders(logs_)) {
                for (const pid_t pid : started_uis(folder / "kool_spin.log")) {
                    if (!ended(pid)) {
                        ::kill(pid, SIGKILL);
                    }
                }
            }
        } catch (...) {
            WARN("couldn't look for a ks-ui that a failed test has left");
        }
    }

private:
    std::filesystem::path logs_;
};

} // namespace ks::ui_process::test
