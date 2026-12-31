// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// Private to ks::ui: a slider's value, for HandSlider.qml
/// (specs/deck-views/spec.md requirements 22 to 24). On the main thread.

#include <ks/ui_model/controls.h>
#include <ks/ui_model/session_line.h>

#include <QtQmlIntegration/qqmlintegration.h>

#include <QObject>
#include <QString>
#include <cstdint>
#include <optional>

namespace ks::ui {

/// What the hand does counts at once. Whoever owns it sends it, once per frame.
class SliderValue : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("the Backend has them")

    /// From 0, at its left or its bottom, to 1.
    Q_PROPERTY(double position READ position NOTIFY changed)
    /// The tempo as a difference in %, the levels in dB; empty for the rest.
    Q_PROPERTY(QString text READ text NOTIFY changed)

public:
    /// Shows `unknown` until the engine has said something.
    SliderValue(ui_model::Slider slider, double unknown, QObject* parent);

    [[nodiscard]] double position() const noexcept { return position_; }
    [[nodiscard]] QString text() const { return text_; }

    // What the hand does: see ui_model::SliderControl.
    Q_INVOKABLE void grab();
    Q_INVOKABLE void drag(double travel, bool fine);
    Q_INVOKABLE void let_go();
    Q_INVOKABLE void wheel(double clicks, bool fine);
    Q_INVOKABLE void reset();
    /// A key moves it.
    void move(double travel);

    // These show nothing until show() is called.

    /// The engine's value, and the last sequence number that it has read from
    /// our ring, both from a state that was read whole at `now`.
    void follow(double value, std::uint64_t read, ui_model::Clock::time_point now) noexcept;
    /// The value to send with this frame, if there's one.
    [[nodiscard]] std::optional<double> to_send() const noexcept { return control_.to_send(); }
    void sent(std::uint64_t sequence, ui_model::Clock::time_point now) noexcept;
    /// It can't be sent any more: nothing is held, and nothing is awaited.
    void lose() noexcept;
    /// Another session: forgets the last one's value too.
    void start_over() noexcept;

    void show();

Q_SIGNALS:
    void changed();

private:
    ui_model::Slider slider_;
    double unknown_;
    ui_model::SliderControl control_;
    double position_ = 0.0;
    QString text_;
};

} // namespace ks::ui
