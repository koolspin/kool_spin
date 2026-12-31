// SPDX-License-Identifier: GPL-3.0-or-later

#include "overview.h"

#include <ks/client/snapshot.h>
#include <ks/ipc/analysis_segment.h>
#include <ks/ui_model/colors.h>
#include <ks/ui_model/overview.h>
#include <ks/ui_model/waveform.h>

#include "deck.h"

#include <QImage>
#include <QPointF>
#include <QQuickItem>
#include <QQuickWindow>
#include <QRectF>
#include <QRgb>
#include <QSGImageNode>
#include <QSGNode>
#include <QSGTexture>
#include <QSize>
#include <QSizeF>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

namespace ks::ui {

namespace {

/// Each band's height, as a part of the whole: kHeights in shaders/waveform.frag.
constexpr double kLowHeight = 1.0;
constexpr double kMidHeight = 0.8;
constexpr double kHighHeight = 0.55;

/// A colour being mixed.
struct Mix {
    double red = 0.0;
    double green = 0.0;
    double blue = 0.0;

    /// Has `cover` of the pixel, from 0 to 1, in `color`.
    void add(ui_model::Color color, double cover) noexcept {
        red += (color.red - red) * cover;
        green += (color.green - green) * cover;
        blue += (color.blue - blue) * cover;
    }
};

/// How much of a pixel, `away` from the middle, a band of `value` covers: at most
/// `height` to each side of it. None for silence.
double band_cover(std::uint8_t value, double height, double away) noexcept {
    if (value == 0) {
        return 0.0;
    }
    return std::clamp((std::sqrt(value / 255.0) * height) - away + 0.5, 0.0, 1.0);
}

/// `waveform` in `size` pixels, its bands drawn as in a deck's row
/// (shaders/waveform.frag). Null without points, or if it doesn't fit into
/// memory.
QImage draw(const ui_model::TrackWaveform& waveform, QSize size) {
    const std::vector<ipc::WaveformPoint> columns =
        ui_model::overview_columns(waveform, size.width());
    QImage image{size, QImage::Format_RGB32};
    if (columns.empty() || image.isNull()) {
        return {};
    }
    const double middle = size.height() / 2.0;
    for (int y = 0; y < size.height(); ++y) {
        const double away = std::abs(y + 0.5 - middle);
        int x = 0;
        for (const ipc::WaveformPoint& column : columns) {
            Mix mix;
            mix.add(ui_model::kRowColor, 1.0);
            mix.add(ui_model::kLowBandColor, band_cover(column.low, kLowHeight * middle, away));
            mix.add(ui_model::kMidBandColor, band_cover(column.mid, kMidHeight * middle, away));
            mix.add(ui_model::kHighBandColor, band_cover(column.high, kHighHeight * middle, away));
            image.setPixel(x, y,
                           qRgb(static_cast<int>(std::lround(mix.red)),
                                static_cast<int>(std::lround(mix.green)),
                                static_cast<int>(std::lround(mix.blue))));
            ++x;
        }
    }
    return image;
}

} // namespace

Overview::Overview(QQuickItem* parent) : QQuickItem{parent} {
    setFlag(ItemHasContents);
}

void Overview::set_deck(Deck* deck) {
    if (deck == deck_) {
        return;
    }
    if (deck_ != nullptr) {
        deck_->disconnect(this);
    }
    deck_ = deck;
    if (deck_ != nullptr) {
        QObject::connect(deck_, &Deck::track_changed, this, &Overview::follow);
    }
    Q_EMIT deck_changed();
    follow();
}

double Overview::scale() const {
    return window() == nullptr ? 1.0 : window()->effectiveDevicePixelRatio();
}

QSize Overview::pixels() const {
    return QSize{static_cast<int>(std::lround(width() * scale())),
                 static_cast<int>(std::lround(height() * scale()))};
}

void Overview::follow() {
    Marks marks;
    if (deck_ != nullptr) {
        const client::DeckInfo& track = deck_->track();
        const auto place = [this, &track](double frame) {
            std::optional<double> x = ui_model::overview_x(track, frame, width());
            if (x) {
                *x = std::round(*x * scale()) / scale();
            }
            return x;
        };
        marks = {.picture = deck_->track_waveform() != nullptr && place(0.0).has_value(),
                 .position = place(track.position),
                 .cue = place(track.cue)};
        if (marks.picture && (deck_->track_waveform() != drawn_ || pixels() != drawn_size_)) {
            // Once, before the next frame is drawn, however often the size
            // changes until then.
            polish();
        }
    }
    if (!marks.picture) {
        drawn_.reset();
        picture_ = {};
    }
    if (marks == marks_) {
        return;
    }
    if (marks.picture != marks_.picture) {
        update();
    }
    marks_ = marks;
    Q_EMIT moved();
}

void Overview::geometryChange(const QRectF& now, const QRectF& before) {
    QQuickItem::geometryChange(now, before);
    follow();
}

void Overview::itemChange(ItemChange change, const ItemChangeData& data) {
    QQuickItem::itemChange(change, data);
    if (change == ItemDevicePixelRatioHasChanged || change == ItemSceneChange) {
        follow();
    }
}

void Overview::updatePolish() {
    const std::shared_ptr<const ui_model::TrackWaveform> waveform =
        deck_ == nullptr ? nullptr : deck_->track_waveform();
    const QSize size = pixels();
    if (!marks_.picture || size.isEmpty() || (waveform == drawn_ && size == drawn_size_)) {
        return;
    }
    picture_ = draw(*waveform, size);
    drawn_ = waveform;
    drawn_size_ = size;
    is_new_ = true;
    ++pictures_;
    update();
    Q_EMIT pictures_changed();
}

QSGNode* Overview::updatePaintNode(QSGNode* node, UpdatePaintNodeData* /*data*/) {
    std::unique_ptr<QSGNode> before{node};
    if (!marks_.picture || picture_.isNull()) {
        return nullptr;
    }
    auto* image = dynamic_cast<QSGImageNode*>(before.get());
    const bool is_first = image == nullptr;
    if (is_first) {
        before.reset(window()->createImageNode());
        image = dynamic_cast<QSGImageNode*>(before.get());
        image->setOwnsTexture(true);
        image->setFiltering(QSGTexture::Nearest);
    }
    if (is_first || is_new_) {
        // The node deletes the one that it had.
        image->setTexture(
            window()->createTextureFromImage(picture_, QQuickWindow::TextureIsOpaque));
        is_new_ = false;
    }
    // A pixel of the picture for each of the screen's.
    image->setSourceRect(QRectF{QPointF{}, QSizeF{picture_.size()}});
    image->setRect(QRectF{QPointF{}, QSizeF{picture_.size()} / scale()});
    return before.release();
}

} // namespace ks::ui
