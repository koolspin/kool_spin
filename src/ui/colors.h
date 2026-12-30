// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// Private to ks::ui: <ks/ui_model/colors.h>, for the QML.

#include <ks/ui_model/colors.h>

#include <QtQmlIntegration/qqmlintegration.h>

#include <QColor>
#include <QObject>

namespace ks::ui {

class Colors : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON

    Q_PROPERTY(QColor window READ window CONSTANT)
    Q_PROPERTY(QColor panel READ panel CONSTANT)
    Q_PROPERTY(QColor text READ text CONSTANT)
    Q_PROPERTY(QColor dim_text READ dim_text CONSTANT)
    Q_PROPERTY(QColor warning_text READ warning_text CONSTANT)

public:
    using QObject::QObject;

    [[nodiscard]] static QColor window() { return color(ui_model::kWindowColor); }
    [[nodiscard]] static QColor panel() { return color(ui_model::kPanelColor); }
    [[nodiscard]] static QColor text() { return color(ui_model::kTextColor); }
    [[nodiscard]] static QColor dim_text() { return color(ui_model::kDimTextColor); }
    [[nodiscard]] static QColor warning_text() { return color(ui_model::kWarningTextColor); }

private:
    static QColor color(ui_model::Color color) {
        return QColor{color.red, color.green, color.blue};
    }
};

} // namespace ks::ui
