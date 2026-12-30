// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// Private to ks::ui: the whole track, in a deck's panel
/// (specs/deck-views/spec.md requirements 7 and 8). On the main thread, but for
/// updatePaintNode().

#include <ks/ui_model/waveform.h>

#include "deck.h"
#include <QtQmlIntegration/qqmlintegration.h>

#include <QImage>
#include <QPointer>
#include <QQuickItem>
#include <QRectF>
#include <QSize>
#include <memory>
#include <optional>

class QSGNode;

namespace ks::ui {

/// Draws the track's bands, once for each track, size, and screen scale. The
/// lines over them, and the dimming of what has been played, are the QML's: this
/// says where they go. It draws an image, without a shader of its own, so that
/// Qt's software renderer can too.
class Overview : public QQuickItem {
    Q_OBJECT
    QML_ELEMENT

    Q_PROPERTY(ks::ui::Deck* deck READ deck WRITE set_deck NOTIFY deck_changed REQUIRED)
    /// How many pictures it has made.
    Q_PROPERTY(int pictures READ pictures NOTIFY pictures_changed)
    /// It shows the track's bands, not only the lines.
    Q_PROPERTY(bool has_picture READ has_picture NOTIFY moved)
    /// Whether there's a line for the position and for the cue point, and the
    /// places of their middles, on a whole pixel of the screen.
    Q_PROPERTY(bool has_position READ has_position NOTIFY moved)
    Q_PROPERTY(double position_x READ position_x NOTIFY moved)
    Q_PROPERTY(bool has_cue READ has_cue NOTIFY moved)
    Q_PROPERTY(double cue_x READ cue_x NOTIFY moved)

public:
    explicit Overview(QQuickItem* parent = nullptr);

    [[nodiscard]] Deck* deck() const noexcept { return deck_; }
    void set_deck(Deck* deck);
    [[nodiscard]] int pictures() const noexcept { return pictures_; }
    [[nodiscard]] bool has_picture() const noexcept { return marks_.picture; }
    [[nodiscard]] bool has_position() const noexcept { return marks_.position.has_value(); }
    [[nodiscard]] double position_x() const noexcept { return marks_.position.value_or(0.0); }
    [[nodiscard]] bool has_cue() const noexcept { return marks_.cue.has_value(); }
    [[nodiscard]] double cue_x() const noexcept { return marks_.cue.value_or(0.0); }

Q_SIGNALS:
    void deck_changed();
    void pictures_changed();
    /// By a pixel at least.
    void moved();

protected:
    void geometryChange(const QRectF& now, const QRectF& before) override;
    void itemChange(ItemChange change, const ItemChangeData& data) override;
    void updatePolish() override;
    /// On the thread that draws, while the main one waits.
    QSGNode* updatePaintNode(QSGNode* node, UpdatePaintNodeData* data) override;

private:
    /// What's over the picture, and whether there is one.
    struct Marks {
        bool picture = false;
        std::optional<double> position;
        std::optional<double> cue;

        friend bool operator==(const Marks&, const Marks&) = default;
    };

    /// The deck, the size, or the screen may have changed.
    void follow();
    /// The pixels of the screen in one of the window's.
    [[nodiscard]] double scale() const;
    /// Its size in the screen's pixels.
    [[nodiscard]] QSize pixels() const;

    QPointer<Deck> deck_;
    Marks marks_;

    /// What picture_ shows: the waveform, which is kept so that no other one has
    /// its address, and its size. Null while there's no picture.
    std::shared_ptr<const ui_model::TrackWaveform> drawn_;
    QSize drawn_size_;
    QImage picture_;
    int pictures_ = 0;
    /// The scene graph doesn't have picture_ yet.
    bool is_new_ = false;
};

} // namespace ks::ui
