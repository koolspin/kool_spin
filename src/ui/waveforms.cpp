// SPDX-License-Identifier: GPL-3.0-or-later

#include "waveforms.h"

#include <ks/ui/waveform_renderer.h>

#include <rhi/qrhi.h>

#include <QQuickRhiItem>
#include <QQuickWindow>
#include <QSGNode>
#include <QSGRendererInterface>
#include <QString>
#include <QWheelEvent>
#include <Qt>
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <expected>
#include <memory>
#include <string>
#include <utility>

namespace ks::ui {

namespace {

/// WaveformRenderer, where Qt Quick draws. It lives on the thread that draws,
/// and synchronize() runs while the main thread waits.
class Renderer : public QQuickRhiItemRenderer {
protected:
    void initialize(QRhiCommandBuffer* /*commands*/) override {}

    void synchronize(QQuickRhiItem* item) override {
        item_ = qobject_cast<Waveforms*>(item);
        rows_ = item_->rows();
        shown_ = static_cast<std::size_t>(item_->decks());
    }

    void render(QRhiCommandBuffer* commands) override {
        if (!failed_) {
            const std::expected<void, std::string> drawn =
                renderer_.draw(*rhi(), *commands, *renderTarget(), rows_, shown_);
            if (drawn) {
                return;
            }
            failed_ = true;
            Q_EMIT item_->failed(QString::fromStdString(drawn.error()));
        }
        commands->beginPass(renderTarget(), Qt::black, {1.0F, 0});
        commands->endPass();
    }

private:
    WaveformRenderer renderer_;
    WaveformRows rows_;
    std::size_t shown_ = kWaveformRows;
    /// Outlives this.
    Waveforms* item_ = nullptr;
    /// It stays so until Qt has a new graphics device, and makes a new Renderer.
    bool failed_ = false;
};

} // namespace

Waveforms::Waveforms(QQuickItem* parent) : QQuickRhiItem{parent} {
    setAcceptedMouseButtons(Qt::NoButton);
}

double Waveforms::pixels() const {
    // Rounded, as Qt rounds the size of what it has the renderer draw into.
    return std::round(width() *
                      (window() == nullptr ? 1.0 : window()->effectiveDevicePixelRatio()));
}

void Waveforms::set_rows(WaveformRows rows) {
    if (std::ranges::equal(rows, rows_, [](const WaveformRow& a, const WaveformRow& b) {
            return a.view == b.view && a.waveform == b.waveform;
        })) {
        return;
    }
    rows_ = std::move(rows);
    update();
}

void Waveforms::set_decks(int decks) {
    if (decks == decks_ || (decks != 2 && decks != 4)) {
        return;
    }
    decks_ = decks;
    Q_EMIT decks_changed();
    update();
}

void Waveforms::zoom_in() {
    zoom_.in();
    Q_EMIT span_changed();
}

void Waveforms::zoom_out() {
    zoom_.out();
    Q_EMIT span_changed();
}

QSGNode* Waveforms::updatePaintNode(QSGNode* node, UpdatePaintNodeData* data) {
    if (window()->rendererInterface()->graphicsApi() == QSGRendererInterface::Software) {
        return nullptr;
    }
    return QQuickRhiItem::updatePaintNode(node, data);
}

void Waveforms::wheelEvent(QWheelEvent* event) {
    // Touchpads turn it by a little at a time.
    turned_ += event->angleDelta().y();
    for (; turned_ >= QWheelEvent::DefaultDeltasPerStep;
         turned_ -= QWheelEvent::DefaultDeltasPerStep) {
        zoom_in();
    }
    for (; turned_ <= -QWheelEvent::DefaultDeltasPerStep;
         turned_ += QWheelEvent::DefaultDeltasPerStep) {
        zoom_out();
    }
    event->accept();
}

QQuickRhiItemRenderer* Waveforms::createRenderer() {
    // Qt Quick deletes it.
    return std::make_unique<Renderer>().release();
}

} // namespace ks::ui
