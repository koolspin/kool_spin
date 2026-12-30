// SPDX-License-Identifier: GPL-3.0-or-later

#include "key_area.h"

#include <ks/ui_model/controls.h>

#include "deck.h"
#include "mixer.h"
#include "slider_value.h"

#include <QEvent>
#include <QKeyEvent>
#include <QList>
#include <QObject>
#include <QPointerEvent>
#include <QQuickItem>
#include <QQuickWindow>
#include <QWindow>
#include <Qt>
#include <cstdint>
#include <optional>

namespace ks::ui {

namespace {

/// The first of Qt's keys that aren't characters, such as Tab and Shift.
constexpr int kFirstNamedKey = 0x01000000;

/// What tells the key from every other one, whatever Shift does to its
/// character. macOS has no scan codes, but its virtual keys are places.
std::uint32_t place_of(const QKeyEvent& event) {
    return event.nativeScanCode() != 0 ? event.nativeScanCode() : event.nativeVirtualKey();
}

} // namespace

KeyArea::KeyArea(QQuickItem* parent) : QQuickItem{parent} {
    QObject::connect(this, &QQuickItem::windowChanged, this, &KeyArea::watch);
    watch(window());
}

// Its items change the window's focus as they go, which mustn't be heard here any
// more.
KeyArea::~KeyArea() {
    QObject::disconnect(this, &QQuickItem::windowChanged, this, &KeyArea::watch);
    watch(nullptr);
}

void KeyArea::set_decks(const QList<Deck*>& decks) {
    if (decks != decks_) {
        decks_ = decks;
        Q_EMIT decks_changed();
    }
}

void KeyArea::set_mixer(Mixer* mixer) {
    if (mixer != mixer_) {
        mixer_ = mixer;
        Q_EMIT mixer_changed();
    }
}

void KeyArea::set_shown(int shown) {
    if (shown != shown_) {
        shown_ = shown;
        Q_EMIT shown_changed();
    }
}

void KeyArea::set_asking(bool asking) {
    if (asking == asking_) {
        return;
    }
    asking_ = asking;
    if (asking) {
        let_go();
    } else {
        // What it gives the focus back to may have been disabled meanwhile.
        take_lost_focus();
    }
    Q_EMIT asking_changed();
}

void KeyArea::watch(QQuickWindow* window) {
    if (watched_ != nullptr) {
        watched_->removeEventFilter(this);
        QObject::disconnect(watched_, nullptr, this, nullptr);
    }
    watched_ = window;
    if (window != nullptr) {
        window->installEventFilter(this);
        QObject::connect(window, &QQuickWindow::activeFocusItemChanged, this,
                         &KeyArea::take_lost_focus);
        QObject::connect(window, &QWindow::activeChanged, this, &KeyArea::on_active_changed);
    }
}

bool KeyArea::eventFilter(QObject* watched, QEvent* event) {
    if (watched == watched_ &&
        (event->type() == QEvent::MouseButtonPress || event->type() == QEvent::TouchBegin)) {
        if (const auto* const press = dynamic_cast<const QPointerEvent*>(event)) {
            take_focus(*press);
        }
    }
    return QQuickItem::eventFilter(watched, event);
}

void KeyArea::take_focus(const QPointerEvent& press) {
    const QQuickItem* const has = watched_->activeFocusItem();
    // The question about closing isn't in here.
    if (has == nullptr || !isAncestorOf(has)) {
        return;
    }
    const QQuickItem* const written_in = field();
    if (written_in != nullptr && press.pointCount() > 0 &&
        written_in->contains(
            written_in->mapFromScene(press.points().constFirst().scenePosition()))) {
        return;
    }
    forceActiveFocus(Qt::MouseFocusReason);
}

void KeyArea::take_lost_focus() {
    // While the window isn't the active one, nothing has the focus, but Qt
    // remembers what had it.
    if (watched_ == nullptr || !watched_->isActive() || asking_) {
        return;
    }
    const QQuickItem* const has = watched_->activeFocusItem();
    if (has == nullptr || has == watched_->contentItem()) {
        forceActiveFocus(Qt::OtherFocusReason);
    }
}

void KeyArea::on_active_changed() {
    if (watched_->isActive()) {
        take_lost_focus();
    } else {
        let_go();
    }
}

void KeyArea::let_go() {
    for (const ui_model::KeyPress& held : keys_.release_all()) {
        release(held);
    }
    // A control that loses the mouse lets go by itself, as one that Space holds
    // does when it loses the focus.
    if (watched_ != nullptr) {
        if (QQuickItem* const in_hand = watched_->mouseGrabberItem();
            in_hand != nullptr && isAncestorOf(in_hand)) {
            in_hand->ungrabMouse();
        }
    }
}

const QQuickItem* KeyArea::field() const {
    const QQuickItem* const has = window() == nullptr ? nullptr : window()->activeFocusItem();
    return has != nullptr && has->flags().testFlag(QQuickItem::ItemAcceptsInputMethod) ? has
                                                                                       : nullptr;
}

void KeyArea::keyPressEvent(QKeyEvent* event) {
    event->ignore();
    const int character = event->key();
    const bool with_others =
        (event->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier)) != 0;
    // A field lets some keys through, which still aren't ours.
    if (with_others || character <= 0 || character >= kFirstNamedKey || field() != nullptr) {
        return;
    }
    const std::optional<ui_model::KeyPress> pressed =
        keys_.press(static_cast<char32_t>(character), place_of(*event),
                    event->modifiers().testFlag(Qt::ShiftModifier), event->isAutoRepeat(), shown_);
    if (pressed) {
        event->accept();
        press(*pressed);
    }
}

// Whatever the modifiers are by now, and whoever has the keys.
void KeyArea::keyReleaseEvent(QKeyEvent* event) {
    event->ignore();
    // X11 has one before each repeat.
    if (event->isAutoRepeat()) {
        return;
    }
    if (const std::optional<ui_model::KeyPress> released = keys_.release(place_of(*event))) {
        event->accept();
        release(*released);
    }
}

void KeyArea::press(const ui_model::KeyPress& press) {
    Deck* const deck = decks_.value(press.deck);
    if (deck == nullptr || mixer_ == nullptr) {
        return;
    }
    // A deck and a channel check for themselves whether they can work, but a
    // slider doesn't.
    SliderValue* const crossfader = mixer_->can_work() ? mixer_->crossfader() : nullptr;
    switch (press.action) {
    case ui_model::KeyAction::Cue:
        deck->press_cue();
        break;
    case ui_model::KeyAction::Play:
        deck->press_play();
        break;
    case ui_model::KeyAction::Phones:
        mixer_->channels().at(press.deck)->press_phones();
        break;
    case ui_model::KeyAction::Slower:
        deck->press_slower(press.fast);
        break;
    case ui_model::KeyAction::Faster:
        deck->press_faster(press.fast);
        break;
    case ui_model::KeyAction::CrossfaderToA:
        if (crossfader != nullptr) {
            crossfader->move(-ui_model::kKeyStep);
        }
        break;
    case ui_model::KeyAction::CrossfaderToB:
        if (crossfader != nullptr) {
            crossfader->move(ui_model::kKeyStep);
        }
        break;
    case ui_model::KeyAction::CrossfaderCentre:
        if (crossfader != nullptr) {
            crossfader->reset();
        }
        break;
    case ui_model::KeyAction::ZoomIn:
        Q_EMIT zoomed_in();
        break;
    case ui_model::KeyAction::ZoomOut:
        Q_EMIT zoomed_out();
        break;
    }
}

void KeyArea::release(const ui_model::KeyPress& press) {
    Deck* const deck = decks_.value(press.deck);
    if (deck == nullptr) {
        return;
    }
    switch (press.action) {
    case ui_model::KeyAction::Cue:
        deck->release_cue();
        break;
    case ui_model::KeyAction::Slower:
        deck->release_slower();
        break;
    case ui_model::KeyAction::Faster:
        deck->release_faster();
        break;
    default:
        // The rest aren't held.
        break;
    }
}

} // namespace ks::ui
