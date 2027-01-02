// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// Private to ks::ui: the main output's meter, for MainMeter.qml
/// (specs/level-meter/spec.md requirements 11 to 16). On the main thread.

#include <ks/client/snapshot.h>
#include <ks/ipc/state.h>
#include <ks/ui_model/meter.h>
#include <ks/ui_model/session_line.h>

#include <QtQmlIntegration/qqmlintegration.h>

#include <QObject>

namespace ks::ui {

class LevelMeter : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("the Backend has it")

    /// How much of each bar is filled, from 0 to 1.
    Q_PROPERTY(double left READ left NOTIFY changed)
    Q_PROPERTY(double right READ right NOTIFY changed)
    /// The limiter turns the main output down, or has just let go.
    Q_PROPERTY(bool limiting READ limiting NOTIFY changed)
    /// Where on the bars their colours change; at the ceiling, there's a line too.
    Q_PROPERTY(double loud READ loud CONSTANT)
    Q_PROPERTY(double ceiling READ ceiling CONSTANT)

public:
    using QObject::QObject;

    [[nodiscard]] double left() const noexcept { return left_; }
    [[nodiscard]] double right() const noexcept { return right_; }
    [[nodiscard]] bool limiting() const noexcept { return limiting_; }
    [[nodiscard]] static double loud() noexcept {
        return ui_model::meter_part_of_db(ui_model::kMeterLoudDb);
    }
    [[nodiscard]] static double ceiling() noexcept {
        return ui_model::meter_part_of_db(ipc::kOutputCeilingDb);
    }

    /// As for ui_model::Meter; update() shows it.
    void follow(const client::MeterInfo& meters, ui_model::Clock::time_point now) noexcept;
    void lose() noexcept;
    void update(ui_model::Clock::time_point now);

Q_SIGNALS:
    void changed();

private:
    ui_model::Meter meter_;
    /// What's shown.
    double left_ = 0.0;
    double right_ = 0.0;
    bool limiting_ = false;
};

} // namespace ks::ui
