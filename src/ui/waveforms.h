// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// Private to ks::ui: the waveform area (specs/waveforms/spec.md requirements
/// 12, 18, 19, and 22).

#include <ks/ui/waveform_renderer.h>
#include <ks/ui_model/waveform.h>

#include <QtQmlIntegration/qqmlintegration.h>

#include <QQuickRhiItem>
#include <QSGNode>
#include <QString>
#include <QWheelEvent>

namespace ks::ui {

/// Draws every deck's row. The Backend says what's in them, once per frame.
class Waveforms : public QQuickRhiItem {
    Q_OBJECT
    QML_ELEMENT

    /// The seconds from its left edge to its right one.
    Q_PROPERTY(int span READ span NOTIFY span_changed)

public:
    explicit Waveforms(QQuickItem* parent = nullptr);

    [[nodiscard]] int span() const noexcept { return zoom_.span(); }
    /// Its width in the pixels that the rows' views are in.
    [[nodiscard]] double pixels() const;
    [[nodiscard]] const WaveformRows& rows() const noexcept { return rows_; }
    /// Draws them in the next frame, if they aren't what it shows already.
    void set_rows(WaveformRows rows);

    Q_INVOKABLE void zoom_in();
    Q_INVOKABLE void zoom_out();

Q_SIGNALS:
    void span_changed();
    /// Drawing went wrong. Emitted on the thread that draws.
    void failed(const QString& why);

protected:
    QQuickRhiItemRenderer* createRenderer() override;
    /// Nothing where Qt draws in software, which can't draw this, and warns.
    QSGNode* updatePaintNode(QSGNode* node, UpdatePaintNodeData* data) override;
    void wheelEvent(QWheelEvent* event) override;

private:
    ui_model::Zoom zoom_;
    WaveformRows rows_;
    /// How far the wheel has turned towards its next click.
    int turned_ = 0;
};

} // namespace ks::ui
