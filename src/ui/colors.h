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

    /// Behind the waveforms.
    Q_PROPERTY(QColor row READ row CONSTANT)
    Q_PROPERTY(QColor playhead READ playhead CONSTANT)
    Q_PROPERTY(QColor cue_point READ cue_point CONSTANT)
    Q_PROPERTY(QColor window READ window CONSTANT)
    Q_PROPERTY(QColor panel READ panel CONSTANT)
    Q_PROPERTY(QColor text READ text CONSTANT)
    Q_PROPERTY(QColor dim_text READ dim_text CONSTANT)
    Q_PROPERTY(QColor warning_text READ warning_text CONSTANT)
    Q_PROPERTY(QColor button READ button CONSTANT)
    Q_PROPERTY(QColor held_button READ held_button CONSTANT)
    Q_PROPERTY(QColor lit_button READ lit_button CONSTANT)
    Q_PROPERTY(QColor lit_button_text READ lit_button_text CONSTANT)
    Q_PROPERTY(QColor groove READ groove CONSTANT)
    Q_PROPERTY(QColor handle READ handle CONSTANT)
    Q_PROPERTY(QColor held_handle READ held_handle CONSTANT)
    Q_PROPERTY(QColor focus READ focus CONSTANT)
    /// The main output's meter.
    Q_PROPERTY(QColor meter READ meter CONSTANT)
    Q_PROPERTY(QColor meter_loud READ meter_loud CONSTANT)
    Q_PROPERTY(QColor meter_over READ meter_over CONSTANT)
    Q_PROPERTY(QColor meter_empty READ meter_empty CONSTANT)
    Q_PROPERTY(QColor meter_ceiling READ meter_ceiling CONSTANT)

public:
    using QObject::QObject;

    [[nodiscard]] static QColor row() { return color(ui_model::kRowColor); }
    [[nodiscard]] static QColor playhead() { return color(ui_model::kPlayheadColor); }
    [[nodiscard]] static QColor cue_point() { return color(ui_model::kCuePointColor); }
    [[nodiscard]] static QColor window() { return color(ui_model::kWindowColor); }
    [[nodiscard]] static QColor panel() { return color(ui_model::kPanelColor); }
    [[nodiscard]] static QColor text() { return color(ui_model::kTextColor); }
    [[nodiscard]] static QColor dim_text() { return color(ui_model::kDimTextColor); }
    [[nodiscard]] static QColor warning_text() { return color(ui_model::kWarningTextColor); }
    [[nodiscard]] static QColor button() { return color(ui_model::kButtonColor); }
    [[nodiscard]] static QColor held_button() { return color(ui_model::kHeldButtonColor); }
    [[nodiscard]] static QColor lit_button() { return color(ui_model::kLitButtonColor); }
    [[nodiscard]] static QColor lit_button_text() { return color(ui_model::kLitButtonTextColor); }
    [[nodiscard]] static QColor groove() { return color(ui_model::kGrooveColor); }
    [[nodiscard]] static QColor handle() { return color(ui_model::kHandleColor); }
    [[nodiscard]] static QColor held_handle() { return color(ui_model::kHeldHandleColor); }
    [[nodiscard]] static QColor focus() { return color(ui_model::kFocusColor); }
    [[nodiscard]] static QColor meter() { return color(ui_model::kMeterColor); }
    [[nodiscard]] static QColor meter_loud() { return color(ui_model::kMeterLoudColor); }
    [[nodiscard]] static QColor meter_over() { return color(ui_model::kMeterOverColor); }
    [[nodiscard]] static QColor meter_empty() { return color(ui_model::kMeterEmptyColor); }
    [[nodiscard]] static QColor meter_ceiling() { return color(ui_model::kMeterCeilingColor); }

private:
    static QColor color(ui_model::Color color) {
        return QColor{color.red, color.green, color.blue};
    }
};

} // namespace ks::ui
