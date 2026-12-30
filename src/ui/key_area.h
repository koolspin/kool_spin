// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// Private to ks::ui: the keyboard (specs/deck-views/spec.md requirements 26 to
/// 28). On the main thread.

#include <ks/ui_model/controls.h>

#include "deck.h"
#include "mixer.h"
#include <QtQmlIntegration/qqmlintegration.h>

#include <QList>
#include <QQuickItem>

class QKeyEvent;

namespace ks::ui {

/// Works the decks and the mixer with the keys that nothing in it has taken, so
/// it's around every control. It's in C++ because QML's key events don't have the
/// native virtual key, which is all that tells keys apart on macOS.
class KeyArea : public QQuickItem {
    Q_OBJECT
    QML_ELEMENT

    /// What the keys work.
    Q_PROPERTY(QList<ks::ui::Deck*> decks READ decks WRITE set_decks NOTIFY decks_changed REQUIRED)
    Q_PROPERTY(ks::ui::Mixer* mixer READ mixer WRITE set_mixer NOTIFY mixer_changed REQUIRED)
    /// How many decks are shown, from the first one. The others have no keys.
    Q_PROPERTY(int shown READ shown WRITE set_shown NOTIFY shown_changed REQUIRED)

public:
    explicit KeyArea(QQuickItem* parent = nullptr);

    [[nodiscard]] QList<Deck*> decks() const { return decks_; }
    void set_decks(const QList<Deck*>& decks);
    [[nodiscard]] Mixer* mixer() const noexcept { return mixer_; }
    void set_mixer(Mixer* mixer);
    [[nodiscard]] int shown() const noexcept { return shown_; }
    void set_shown(int shown);

Q_SIGNALS:
    void decks_changed();
    void mixer_changed();
    void shown_changed();
    /// The keys that zoom the waveforms.
    void zoomed_in();
    void zoomed_out();

protected:
    void keyPressEvent(QKeyEvent* event) override;
    void keyReleaseEvent(QKeyEvent* event) override;

private:
    void press(const ui_model::KeyPress& press);
    void release(const ui_model::KeyPress& press);
    /// Text is being written in a field.
    [[nodiscard]] bool is_writing() const;

    ui_model::Keys keys_;
    QList<Deck*> decks_;
    Mixer* mixer_ = nullptr;
    int shown_ = 0;
};

} // namespace ks::ui
