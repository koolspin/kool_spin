// SPDX-License-Identifier: GPL-3.0-or-later
// Who gets the keys (specs/waveforms/spec.md requirement 18): a field, while
// text is written in it, and then the window again, which zooms with + and -.

#include "fake_kool_spin.h"
#include "window_support.h"
#include "xvfb_support.h"
#include <catch2/catch_test_macros.hpp>

#include <QCoreApplication>
#include <QEvent>
#include <QKeyEvent>
#include <QQuickItem>
#include <QString>
#include <QVariant>
#include <Qt>

namespace {

using ks::ui_process::test::Window;
using ks::waveforms::test::Environment;
using ks::waveforms::test::FakeKoolSpin;

/// Types a +, with its text, which a field needs in order to take it.
void type_plus(const Window& window) {
    const QString text = QStringLiteral("+");
    QKeyEvent down{QEvent::KeyPress, Qt::Key_Plus, Qt::ShiftModifier, text};
    QCoreApplication::sendEvent(&window.window(), &down);
    QKeyEvent up{QEvent::KeyRelease, Qt::Key_Plus, Qt::ShiftModifier, text};
    QCoreApplication::sendEvent(&window.window(), &up);
}

int span(const Window& window) {
    const QQuickItem* const area = window.item("waveforms");
    REQUIRE(area != nullptr);
    return area->property("span").toInt();
}

} // namespace

TEST_CASE("Keys: back from a field", "[ui]") {
    Environment environment;
    environment.set("QT_QPA_PLATFORM", "offscreen");
    FakeKoolSpin kool_spin;
    Window window{kool_spin.dir()};
    kool_spin.attach(window);
    REQUIRE(span(window) == 8);

    // While the field has them, a + is text.
    window.click("deck1Path");
    type_plus(window);
    CHECK(window.text("deck1Path") == "+");
    CHECK(span(window) == 8);

    SECTION("a click on the waveforms") {
        window.click("waveforms");
    }
    SECTION("a click on a label") {
        window.click("deck2Name");
    }
    SECTION("Enter") {
        window.press(Qt::Key_Return);
    }
    SECTION("a click on a button") {
        window.click("deck1Load");
    }
    type_plus(window);
    CHECK(window.text("deck1Path") == "+");
    CHECK(span(window) == 4);

    // The field can have them again.
    window.click("deck1Path");
    type_plus(window);
    CHECK(window.text("deck1Path").size() == 2);
    CHECK(span(window) == 4);
}
