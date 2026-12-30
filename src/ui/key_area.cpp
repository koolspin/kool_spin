// SPDX-License-Identifier: GPL-3.0-or-later

#include "key_area.h"

#include <ks/ui_model/controls.h>

#include "deck.h"
#include "mixer.h"
#include "slider_value.h"

#include <QKeyEvent>
#include <QList>
#include <QQuickItem>
#include <QQuickWindow>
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

KeyArea::KeyArea(QQuickItem* parent) : QQuickItem{parent} {}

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

bool KeyArea::is_writing() const {
    const QQuickItem* const has = window() == nullptr ? nullptr : window()->activeFocusItem();
    return has != nullptr && has->flags().testFlag(QQuickItem::ItemAcceptsInputMethod);
}

void KeyArea::keyPressEvent(QKeyEvent* event) {
    event->ignore();
    const int character = event->key();
    const bool with_others =
        (event->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier)) != 0;
    // A field lets some keys through, which still aren't ours.
    if (with_others || character <= 0 || character >= kFirstNamedKey || is_writing()) {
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
