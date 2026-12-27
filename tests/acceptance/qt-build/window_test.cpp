// SPDX-License-Identifier: GPL-3.0-or-later

// The main window, offscreen (specs/qt-build/spec.md requirements 11 to 14).

#include <ks/ui/window.h>

#include <ks/ui/run.h>

#include <catch2/catch_test_macros.hpp>

#include <QColor>
#include <QCoreApplication>
#include <QGuiApplication>
#include <QImage>
#include <QQmlApplicationEngine>
#include <QQuickWindow>
#include <QSize>
#include <QString>
#include <QTimer>
#include <QWindow>
#include <QtGlobal>
#include <array>
#include <atomic>
#include <chrono>
#include <expected>
#include <memory>
#include <sstream>
#include <string>

namespace {

/// ks-ui's arguments, with a runtime directory in which no kool_spin runs: the
/// default is the developer's own session, which closing the window would stop
/// (specs/ui-process/spec.md requirement 27). Asks Qt for its offscreen
/// platform, whatever the environment says, so no test opens a window on the
/// developer's desktop.
class Arguments {
public:
    Arguments() { qputenv("QT_QPA_PLATFORM", "offscreen"); }

    int& argc() noexcept { return argc_; }
    char** argv() noexcept { return argv_.data(); }

private:
    std::string name_ = "ks-ui";
    std::string option_ = "--runtime-dir";
    std::string dir_ = "/nonexistent/kool_spin";
    std::array<char*, 4> argv_{name_.data(), option_.data(), dir_.data(), nullptr};
    int argc_ = 3;
};

/// The windows that close_when_shown() closed.
std::atomic<int>& closed() {
    static std::atomic<int> count{0};
    return count;
}

/// True in the test that wants its window closed.
std::atomic<bool>& closing() {
    static std::atomic<bool> wanted{false};
    return wanted;
}

/// Closes the program's window once it's on the screen, as a user would. Qt
/// calls it whenever an application is created, main_entry()'s included.
void close_when_shown() {
    if (!closing()) {
        return;
    }
    // The application, its parent, deletes it.
    QTimer* const timer = std::make_unique<QTimer>(QCoreApplication::instance()).release();
    QObject::connect(timer, &QTimer::timeout, timer, [] {
        for (QWindow* const window : QGuiApplication::topLevelWindows()) {
            if (window->isExposed()) {
                ++closed();
                window->close();
            }
        }
    });
    timer->start(std::chrono::milliseconds{10});
}

} // namespace

TEST_CASE("UI: the main window") {
    Arguments arguments;
    const QGuiApplication application{arguments.argc(), arguments.argv()};
    REQUIRE(QGuiApplication::platformName() == QStringLiteral("offscreen"));
    QQmlApplicationEngine engine;

    const std::expected<QQuickWindow*, std::string> loaded = ks::ui::load_window(engine);
    CAPTURE(loaded.error_or(std::string{}));
    REQUIRE(loaded.has_value());
    QQuickWindow* const window = *loaded;
    REQUIRE(window != nullptr);

    CHECK(window->title() == QStringLiteral("kool_spin"));
    CHECK(window->size() == QSize{1280, 800});
    CHECK(window->isVisible());

    // Dark, and empty: the same colour everywhere.
    const QColor background = window->color();
    CHECK(background.lightness() < 64);
    const QImage image = window->grabWindow();
    REQUIRE_FALSE(image.isNull());
    CHECK(image.pixelColor(0, 0) == background);
    CHECK(image.pixelColor(image.width() / 2, image.height() / 2) == background);
    CHECK(image.pixelColor(image.width() - 1, image.height() - 1) == background);
}

TEST_CASE("UI: QML that doesn't load") {
    Arguments arguments;
    const QGuiApplication application{arguments.argc(), arguments.argv()};
    QQmlApplicationEngine engine;

    const std::expected<QQuickWindow*, std::string> loaded =
        ks::ui::load_window(engine, "NoSuchWindow");
    REQUIRE_FALSE(loaded.has_value());
    CAPTURE(loaded.error());
    CHECK(loaded.error().contains("NoSuchWindow"));
}

TEST_CASE("UI: closing the window ends the program") {
    Arguments arguments;
    closing() = true;
    qAddPreRoutine(close_when_shown);
    std::ostringstream out;
    std::ostringstream err;

    const int status = ks::ui::main_entry(arguments.argc(), arguments.argv(), out, err);
    closing() = false;
    CAPTURE(err.str());
    CHECK(status == ks::ui::kExitOk);
    CHECK(closed() == 1);
    CHECK(out.str().empty());
}
