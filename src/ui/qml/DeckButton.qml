// SPDX-License-Identifier: GPL-3.0-or-later

import QtQuick

// A button that acts when it goes down, and can be held. The mouse's left
// button holds it, or Space does while it has the focus; whichever came first
// lets it go. It isn't a Button of Qt Quick Controls, which doesn't say which
// modifiers came with a press.
Rectangle {
    id: button

    property string text
    property int font_size: 16
    /// What it turns on is on.
    property bool lit: false
    /// The hand is on it.
    readonly property bool held: holder !== DeckButton.Nobody

    enum Holder {
        Nobody,
        Mouse,
        Space
    }
    property int holder: DeckButton.Nobody

    /// It went down, with Shift or without.
    signal pressed(bool shift)
    /// The hand has let it go, or can't hold it any longer.
    signal released

    function hold(by: int, shift: bool): void {
        if (!held) {
            holder = by;
            pressed(shift);
        }
    }

    function let_go(by: int): void {
        if (holder === by) {
            holder = DeckButton.Nobody;
            released();
        }
    }

    width: 72
    height: 36
    radius: 4
    color: lit ? Colors.lit_button : held ? Colors.held_button : Colors.button
    border.width: activeFocus ? 2 : 0
    border.color: Colors.focus
    opacity: enabled ? 1 : 0.4

    activeFocusOnTab: true
    Accessible.role: Accessible.Button
    Accessible.name: text
    Accessible.onPressAction: {
        hold(DeckButton.Space, false);
        let_go(DeckButton.Space);
    }

    // Without the focus, which it also loses when it's disabled or hidden, it
    // wouldn't hear Space being let go.
    onActiveFocusChanged: {
        if (!activeFocus)
            let_go(DeckButton.Space);
    }
    Keys.onPressed: event => {
        const others = Qt.ControlModifier | Qt.AltModifier | Qt.MetaModifier;
        if (event.key === Qt.Key_Space && !(event.modifiers & others)) {
            event.accepted = true;
            if (!event.isAutoRepeat)
                hold(DeckButton.Space, (event.modifiers & Qt.ShiftModifier) !== 0);
        }
    }
    Keys.onReleased: event => {
        if (event.key === Qt.Key_Space) {
            event.accepted = true;
            if (!event.isAutoRepeat)
                let_go(DeckButton.Space);
        }
    }

    PlainLabel {
        anchors.fill: parent
        horizontalAlignment: Text.AlignHCenter
        verticalAlignment: Text.AlignVCenter
        elide: Text.ElideRight
        font.pixelSize: button.font_size
        color: button.lit ? Colors.lit_button_text : Colors.text
        text: button.text
    }

    MouseArea {
        anchors.fill: parent
        onPressed: mouse => {
            // Takes the keys from a field.
            button.forceActiveFocus(Qt.MouseFocusReason);
            button.hold(DeckButton.Mouse, (mouse.modifiers & Qt.ShiftModifier) !== 0);
        }
        onReleased: button.let_go(DeckButton.Mouse)
        onCanceled: button.let_go(DeckButton.Mouse)
        // A quick second press is reported as a press, and then as this too. It's
        // taken here, or it would go to what's beneath.
        onDoubleClicked: {}
    }
}
