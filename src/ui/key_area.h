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
#include <QPointer>
#include <QQuickItem>
#include <QQuickWindow>

class QEvent;
class QKeyEvent;
class QPointerEvent;

namespace ks::ui {

/// Works the decks and the mixer with the keys that nothing in it has taken, so
/// it's around every control. It's in C++ because QML's key events don't have the
/// native virtual key, which is all that tells keys apart on macOS.
///
/// It takes the focus at every press of the mouse, but for one in the field that
/// has it, and when whatever had it can't have it any more. When the window stops
/// being the active one, everything in it that's held is let go.
class KeyArea : public QQuickItem {
    Q_OBJECT
    QML_ELEMENT

    /// What the keys work.
    Q_PROPERTY(QList<ks::ui::Deck*> decks READ decks WRITE set_decks NOTIFY decks_changed REQUIRED)
    Q_PROPERTY(ks::ui::Mixer* mixer READ mixer WRITE set_mixer NOTIFY mixer_changed REQUIRED)
    /// How many decks are shown, from the first one. The others have no keys.
    Q_PROPERTY(int shown READ shown WRITE set_shown NOTIFY shown_changed REQUIRED)
    /// The question about closing is open. Everything held is let go as it opens,
    /// and it has the keys for as long as it is.
    Q_PROPERTY(bool asking READ asking WRITE set_asking NOTIFY asking_changed)

public:
    explicit KeyArea(QQuickItem* parent = nullptr);
    KeyArea(const KeyArea&) = delete;
    KeyArea& operator=(const KeyArea&) = delete;
    KeyArea(KeyArea&&) = delete;
    KeyArea& operator=(KeyArea&&) = delete;
    ~KeyArea() override;

    [[nodiscard]] QList<Deck*> decks() const { return decks_; }
    void set_decks(const QList<Deck*>& decks);
    [[nodiscard]] Mixer* mixer() const noexcept { return mixer_; }
    void set_mixer(Mixer* mixer);
    [[nodiscard]] int shown() const noexcept { return shown_; }
    void set_shown(int shown);
    [[nodiscard]] bool asking() const noexcept { return asking_; }
    void set_asking(bool asking);

    /// Sees the window's presses before anything in it does.
    bool eventFilter(QObject* watched, QEvent* event) override;

Q_SIGNALS:
    void decks_changed();
    void mixer_changed();
    void shown_changed();
    void asking_changed();
    /// The keys that zoom the waveforms.
    void zoomed_in();
    void zoomed_out();

protected:
    void keyPressEvent(QKeyEvent* event) override;
    void keyReleaseEvent(QKeyEvent* event) override;

private:
    void press(const ui_model::KeyPress& press);
    void release(const ui_model::KeyPress& press);
    /// What has the focus, if text is written in it; null otherwise.
    [[nodiscard]] const QQuickItem* field() const;

    /// Follows `window` from now on, and no other one; none if it's null.
    void watch(QQuickWindow* window);
    /// Takes the focus from what's in here, unless `press` is in the field that
    /// has it, which would lose its selection.
    void take_focus(const QPointerEvent& press);
    /// Takes the focus if nothing has it, as when a control is disabled or hidden
    /// that had it: no key would arrive here.
    void take_lost_focus();
    /// Lets go of what the keys hold, and of what the mouse does.
    void let_go();
    void on_active_changed();

    QPointer<QQuickWindow> watched_;
    ui_model::Keys keys_;
    QList<Deck*> decks_;
    Mixer* mixer_ = nullptr;
    int shown_ = 0;
    bool asking_ = false;
};

} // namespace ks::ui
