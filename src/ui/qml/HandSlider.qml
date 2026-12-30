// SPDX-License-Identifier: GPL-3.0-or-later

import QtQuick

// A slider that moves by as much as the hand does, wherever it's taken. What the
// hand does is passed on to its value, which decides what that means. It's
// upright if it's taller than it's wide.
Item {
    id: slider

    required property SliderValue value
    /// What it's for, for a screen reader.
    required property string label
    /// It has a centre to go back to, which is marked.
    property bool centred: false

    readonly property bool upright: height > width
    /// From 0 at its left or its bottom to 1.
    readonly property real position: value.position
    /// How many pixels take it from one end to the other.
    readonly property real travel: (upright ? height : width) - thickness
    /// The handle's, along the travel.
    readonly property int thickness: 14

    opacity: enabled ? 1 : 0.4
    activeFocusOnTab: true
    Accessible.role: Accessible.Slider
    Accessible.name: label
    Accessible.description: value.text

    // Its groove, its centre, and its handle.
    Rectangle {
        anchors.centerIn: parent
        width: slider.upright ? 4 : slider.travel
        height: slider.upright ? slider.travel : 4
        radius: 2
        color: Colors.groove
    }

    Rectangle {
        anchors.centerIn: parent
        visible: slider.centred
        width: slider.upright ? Math.min(16, slider.width) : 2
        height: slider.upright ? 2 : Math.min(16, slider.height)
        color: Colors.groove
    }

    Rectangle {
        /// From its left or its top.
        readonly property real part: slider.upright ? 1 - slider.position : slider.position
        readonly property int along: Math.round(part * slider.travel)

        x: slider.upright ? Math.round((slider.width - width) / 2) : along
        y: slider.upright ? along : Math.round((slider.height - height) / 2)
        width: slider.upright ? Math.min(24, slider.width) : slider.thickness
        height: slider.upright ? slider.thickness : Math.min(24, slider.height)
        radius: 3
        color: hand.pressed ? Colors.held_handle : Colors.handle
        border.width: slider.activeFocus ? 2 : 0
        border.color: Colors.focus
    }

    MouseArea {
        id: hand

        /// Where the hand was last, along the travel.
        property real last: 0

        function along(mouse: MouseEvent): real {
            return slider.upright ? -mouse.y : mouse.x;
        }

        function follow(mouse: MouseEvent): void {
            const at = along(mouse);
            const moved = at - last;
            last = at;
            slider.value.drag(moved / slider.travel, (mouse.modifiers & Qt.ShiftModifier) !== 0);
        }

        anchors.fill: parent
        onPressed: mouse => {
            // Takes the keys from a field.
            slider.forceActiveFocus(Qt.MouseFocusReason);
            last = along(mouse);
            slider.value.grab();
        }
        onPositionChanged: mouse => follow(mouse)
        onReleased: mouse => {
            follow(mouse);
            slider.value.let_go();
        }
        onCanceled: slider.value.let_go()
        onDoubleClicked: slider.value.reset()
        onWheel: wheel => {
            // With Shift, some platforms turn it sideways. Touchpads turn it by
            // a part of a click.
            const turned = wheel.angleDelta.y !== 0 ? wheel.angleDelta.y : wheel.angleDelta.x;
            slider.value.wheel(turned / 120, (wheel.modifiers & Qt.ShiftModifier) !== 0);
        }
    }
}
