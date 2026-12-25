// SPDX-License-Identifier: GPL-3.0-or-later

#include <ks/ui/run.h>

#include <ks/ui/window.h>

#include <QGuiApplication>
#include <QObject>
#include <QQmlApplicationEngine>
#include <QQuickWindow>
#include <QSGRendererInterface>
#include <QString>
#include <QtGlobal>
#include <algorithm>
#include <cstddef>
#include <expected>
#include <format>
#include <ostream>
#include <span>
#include <string>
#include <string_view>

namespace ks::ui {

namespace {

constexpr std::string_view kUsage =
    "Usage: ks-ui [Qt's options]\n"
    "       ks-ui --help\n"
    "\n"
    "kool_spin's desktop UI. For now, it opens an empty window.\n"
    "\n"
    "  -platform <name>   Qt's: the display to use, such as wayland, xcb, cocoa,\n"
    "                     or offscreen. Qt takes its other options too.\n"
    "  --help             print this and exit\n";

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

    // Takes Qt's own options out of argc and argv.
    const QGuiApplication application{argc, argv};
    if (!arguments().empty()) {
        err << "ks-ui: unexpected argument '" << arguments().front() << "' (see ks-ui --help)\n";
        return kExitUsage;
    }

    QQmlApplicationEngine engine;
    const std::expected<QQuickWindow*, std::string> loaded = load_window(engine);
    if (!loaded) {
        err << "ks-ui: can't open the window: " << loaded.error() << '\n';
        return kExitFailed;
    }

    // The window may draw on a thread of its own. `application`, the receiver,
    // lives on this one, so that's where the line is written.
    QObject::connect(
        *loaded, &QQuickWindow::frameSwapped, &application,
        [&err, window = *loaded] {
            err << std::format("ks-ui: window open (Qt {}, {}, {})\n", qVersion(),
                               QGuiApplication::platformName().toStdString(),
                               name_of(window->rendererInterface()->graphicsApi()))
                << std::flush;
        },
        Qt::SingleShotConnection);
    return QGuiApplication::exec();
}

} // namespace ks::ui
