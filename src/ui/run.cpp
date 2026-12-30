// SPDX-License-Identifier: GPL-3.0-or-later

#include <ks/ui/run.h>

#include <ks/ipc/log.h>
#include <ks/ipc/runtime_dir.h>
#include <ks/ui/window.h>

#include "log.h"

#include <QGuiApplication>
#include <QObject>
#include <QQmlApplicationEngine>
#include <QQuickWindow>
#include <QSGRendererInterface>
#include <QString>
#include <QtGlobal>
#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cstddef>
#include <expected>
#include <filesystem>
#include <format>
#include <limits>
#include <memory>
#include <optional>
#include <ostream>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace ks::ui {

namespace {

constexpr std::string_view kUsage =
    "Usage: ks-ui [options] [Qt's options]\n"
    "       ks-ui --help\n"
    "\n"
    "kool_spin's desktop UI: a window that shows the decks, and loads and plays\n"
    "them. kool_spin --ui starts it. Started by hand, it connects to the kool_spin\n"
    "that is running, or waits for one.\n"
    "\n"
    "  --runtime-dir <path>  kool_spin's runtime directory (default:\n"
    "                        $XDG_RUNTIME_DIR/kool_spin on Linux, $TMPDIR/kool_spin\n"
    "                        on macOS)\n"
    "  --log-fd <n>          write log lines to this log segment, which kool_spin\n"
    "                        passes, rather than to standard error\n"
    "  --display-delay <ms>  how long after a frame is drawn it's on the screen,\n"
    "                        from 0 to 200, for measuring (default: 2 of the\n"
    "                        display's refresh intervals, or 6 on macOS)\n"
    "  --frame-stats         log the frames drawn, and how many were late, for every\n"
    "                        10 s in which a deck plays\n"
    "  -platform <name>      Qt's: the display to use, such as wayland, xcb, cocoa,\n"
    "                        or offscreen. Qt takes its other options too.\n"
    "  --help                print this and exit\n";

std::string_view name_of(QSGRendererInterface::GraphicsApi api) {
    switch (api) {
    case QSGRendererInterface::Software:
        return "software";
    case QSGRendererInterface::OpenVG:
        return "OpenVG";
    case QSGRendererInterface::OpenGL:
        return "OpenGL";
    case QSGRendererInterface::Direct3D11:
        return "Direct3D 11";
    case QSGRendererInterface::Direct3D12:
        return "Direct3D 12";
    case QSGRendererInterface::Vulkan:
        return "Vulkan";
    case QSGRendererInterface::Metal:
        return "Metal";
    case QSGRendererInterface::Null:
        return "no graphics";
    case QSGRendererInterface::Unknown:
        break;
    }
    return "unknown graphics";
}

/// ks-ui's own options.
struct Options {
    std::filesystem::path runtime_dir;
    std::optional<int> log_fd;
    WindowOptions window;
};

/// Those of ks-ui's options that have a value.
constexpr std::array<std::string_view, 3> kWithValues{"--runtime-dir", "--log-fd",
                                                      "--display-delay"};

/// The longest --display-delay, in milliseconds.
constexpr int kMaxDisplayDelay = 200;

/// `text` as a whole number, from 0 to `most`.
std::optional<int> parse_number(std::string_view text, int most) {
    int number = -1;
    const char* const last = std::to_address(text.end());
    const auto [end, error] = std::from_chars(std::to_address(text.begin()), last, number);
    if (error != std::errc{} || end != last || number < 0 || number > most) {
        return std::nullopt;
    }
    return number;
}

/// Sets the option `name`, which has a value. Says what's wrong with it.
std::expected<void, std::string> set_option(Options& options, std::string_view name,
                                            std::string_view value) {
    if (name == "--runtime-dir") {
        if (value.empty()) {
            return std::unexpected{std::string{"--runtime-dir needs a path"}};
        }
        options.runtime_dir = value;
    } else if (name == "--log-fd") {
        options.log_fd = parse_number(value, std::numeric_limits<int>::max());
        if (!options.log_fd) {
            return std::unexpected{std::format("--log-fd takes a descriptor, not '{}'", value)};
        }
    } else {
        const std::optional<int> delay = parse_number(value, kMaxDisplayDelay);
        if (!delay) {
            return std::unexpected{
                std::format("--display-delay takes milliseconds, from 0 to {}, not '{}'",
                            kMaxDisplayDelay, value)};
        }
        options.window.display_delay = std::chrono::milliseconds{*delay};
    }
    return {};
}

/// Takes ks-ui's own options out of `argc` and `argv`, and leaves the rest to
/// Qt. Says what's wrong with one.
std::expected<Options, std::string> take_options(int& argc, char** argv) {
    const std::span<char*> all{argv, static_cast<std::size_t>(argc)};
    Options options;
    std::vector<char*> rest;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const std::string_view name = all[i];
        if (i > 0 && name == "--frame-stats") {
            options.window.frame_stats = true;
            continue;
        }
        if (i == 0 || std::ranges::find(kWithValues, name) == kWithValues.end()) {
            rest.push_back(all[i]);
            continue;
        }
        if (++i == all.size()) {
            return std::unexpected{std::format("{} needs a value", name)};
        }
        if (auto set = set_option(options, name, all[i]); !set) {
            return std::unexpected{std::move(set.error())};
        }
    }
    std::ranges::copy(rest, all.begin());
    if (rest.size() < all.size()) {
        all[rest.size()] = nullptr;
    }
    argc = static_cast<int>(rest.size());
    if (options.runtime_dir.empty()) {
        options.runtime_dir = ipc::default_runtime_directory_path();
    }
    return options;
}

} // namespace

int main_entry(int& argc, char** argv, std::ostream& out, std::ostream& err) {
    const auto arguments = [&argc, argv] {
        return std::span{argv, static_cast<std::size_t>(argc)}.subspan(argc > 0 ? 1 : 0);
    };
    // Before Qt starts, so that it works without a display.
    if (std::ranges::any_of(arguments(),
                            [](std::string_view argument) { return argument == "--help"; })) {
        out << kUsage;
        return kExitOk;
    }

    const std::expected<Options, std::string> options = take_options(argc, argv);
    if (!options) {
        err << "ks-ui: " << options.error() << " (see ks-ui --help)\n";
        return kExitUsage;
    }
    // Before Qt starts, so that its messages, such as that there's no display,
    // are in the log (specs/ui-process/spec.md requirement 19).
    Log log{err};
    if (options->log_fd) {
        if (const auto opened = log.open(*options->log_fd); !opened) {
            err << "ks-ui: can't use descriptor " << *options->log_fd
                << " as the log: " << opened.error() << '\n';
            return kExitUsage;
        }
    }
    const QtMessages messages{log};

    // Takes Qt's own options out of argc and argv.
    const QGuiApplication application{argc, argv};
    // The Backend decides when the program ends, which can be some time after
    // the window has closed.
    QGuiApplication::setQuitOnLastWindowClosed(false);
    if (!arguments().empty()) {
        err << "ks-ui: unexpected argument '" << arguments().front() << "' (see ks-ui --help)\n";
        return kExitUsage;
    }

    QQmlApplicationEngine engine;
    const std::expected<QQuickWindow*, std::string> loaded = load_window(engine);
    if (!loaded) {
        log.write(ipc::LogLevel::Error, "can't open the window: " + loaded.error());
        return kExitFailed;
    }

    // The window may draw on a thread of its own. `application`, the receiver,
    // lives on this one, so that's where the line is written.
    QObject::connect(
        *loaded, &QQuickWindow::frameSwapped, &application,
        [&log, window = *loaded] {
            log.write(ipc::LogLevel::Info,
                      std::format("window open (Qt {}, {}, {})", qVersion(),
                                  QGuiApplication::platformName().toStdString(),
                                  name_of(window->rendererInterface()->graphicsApi())));
        },
        Qt::SingleShotConnection);
    connect_window(engine, options->runtime_dir,
                   {.log = [&log](std::string_view line) { log.write(ipc::LogLevel::Info, line); },
                    .finished = [] { QGuiApplication::exit(kExitOk); }},
                   options->window);
    return QGuiApplication::exec();
}

} // namespace ks::ui
