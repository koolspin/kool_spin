// SPDX-License-Identifier: GPL-3.0-or-later

import QtQuick

// What's over the waveform in a deck's row: what it says, and the cue point. While
// the deck is paused, the hand drags the track under the playhead.
Item {
    id: label

    required property Deck modelData
    required property int index
    required property Waveforms area
    readonly property string prefix: "deck" + (index + 1)

    y: index * height
    width: area.width
    height: area.height / area.decks
    visible: index < area.decks

    // It has no wheel, which goes on to the waveforms, and zooms.
    MouseArea {
        /// Where the hand took the row.
        property real from: 0

        function follow(mouse: MouseEvent): void {
            label.modelData.drag_row(mouse.x - from, label.area.span, width);
        }

        anchors.fill: parent
        enabled: label.modelData.can_play
        onPressed: mouse => {
            from = mouse.x;
            label.modelData.grab_row();
        }
        onPositionChanged: mouse => follow(mouse)
        onReleased: mouse => {
            follow(mouse);
            label.modelData.let_go_row();
        }
        onCanceled: label.modelData.cancel_seek()
        onDoubleClicked: {}
    }

    // Between two pixels of the screen, like the waveform.
    Rectangle {
        objectName: label.prefix + "RowCue"
        visible: label.modelData.has_row_cue
        x: label.modelData.row_cue_x - width / 2
        width: 2
        height: parent.height
        antialiasing: true
        color: Colors.cue_point
    }

    Column {
        x: 12
        anchors.verticalCenter: parent.verticalCenter

        PlainLabel {
            font.bold: true
            text: label.index + 1
        }

        PlainLabel {
            objectName: label.prefix + "Tempo"
            text: label.modelData.tempo
        }
    }

    PlainLabel {
        objectName: label.prefix + "Waveform"
        x: 96
        width: Math.min(implicitWidth, label.width / 2 - 112)
        anchors.verticalCenter: parent.verticalCenter
        elide: Text.ElideRight
        color: Colors.dim_text
        text: label.modelData.waveform
    }
}
