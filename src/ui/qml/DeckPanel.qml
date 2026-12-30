// SPDX-License-Identifier: GPL-3.0-or-later

import QtQuick

// One deck's panel: what's on it, and its controls. Every text has a width of
// its own, and is cut short rather than drawn over its neighbour.
Rectangle {
    id: panel

    required property Deck modelData
    required property int index
    readonly property string prefix: "deck" + (index + 1)
    /// Kept free at the right, below the title, for the mixer's channel.
    readonly property int channel_width: 132

    objectName: prefix + "Panel"
    color: Colors.panel

    Item {
        id: title

        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.margins: 8
        height: 24

        PlainLabel {
            id: number

            anchors.verticalCenter: parent.verticalCenter
            width: 20
            font.bold: true
            color: Colors.dim_text
            text: panel.index + 1
        }

        PlainLabel {
            objectName: panel.prefix + "Name"
            anchors.left: number.right
            anchors.right: rate.left
            anchors.rightMargin: 8
            anchors.verticalCenter: parent.verticalCenter
            elide: Text.ElideMiddle
            font.pixelSize: 18
            text: panel.modelData.name
        }

        PlainLabel {
            id: rate

            objectName: panel.prefix + "Rate"
            anchors.right: tempo.left
            anchors.rightMargin: 8
            anchors.verticalCenter: parent.verticalCenter
            width: 76
            horizontalAlignment: Text.AlignRight
            elide: Text.ElideRight
            text: panel.modelData.rate
        }

        PlainLabel {
            id: tempo

            objectName: panel.prefix + "PanelTempo"
            anchors.right: parent.right
            anchors.verticalCenter: parent.verticalCenter
            width: 60
            horizontalAlignment: Text.AlignRight
            elide: Text.ElideRight
            font.bold: true
            text: panel.modelData.tempo
        }
    }

    Row {
        id: times

        anchors.left: parent.left
        anchors.top: title.bottom
        anchors.leftMargin: 8
        spacing: 8

        PlainLabel {
            objectName: panel.prefix + "State"
            width: 72
            elide: Text.ElideRight
            color: Colors.dim_text
            text: panel.modelData.state
        }

        PlainLabel {
            objectName: panel.prefix + "Position"
            width: 88
            elide: Text.ElideRight
            text: panel.modelData.position
        }

        PlainLabel {
            objectName: panel.prefix + "Left"
            width: 96
            elide: Text.ElideRight
            text: panel.modelData.time_left
        }

        PlainLabel {
            objectName: panel.prefix + "Length"
            width: 88
            elide: Text.ElideRight
            color: Colors.dim_text
            text: panel.modelData.length
        }
    }

    // Narrow, so that the tempo's slider can be long.
    Row {
        id: transport

        anchors.left: parent.left
        anchors.bottom: parent.bottom
        anchors.margins: 8
        spacing: 6

        DeckButton {
            objectName: panel.prefix + "Cue"
            width: 64
            text: "Cue"
            lit: panel.modelData.cue_lit
            enabled: panel.modelData.can_play
            onPressed: panel.modelData.press_cue()
            onReleased: panel.modelData.release_cue()
        }

        DeckButton {
            objectName: panel.prefix + "Play"
            width: 64
            text: lit ? "Pause" : "Play"
            lit: panel.modelData.play_lit
            enabled: panel.modelData.can_play
            onPressed: panel.modelData.press_play()
        }

        DeckButton {
            objectName: panel.prefix + "Slower"
            width: 32
            text: "\u2212"
            enabled: panel.modelData.can_play
            onPressed: shift => panel.modelData.press_slower(shift)
            onReleased: panel.modelData.release_slower()
        }

        DeckButton {
            objectName: panel.prefix + "Faster"
            width: 32
            text: "+"
            enabled: panel.modelData.can_play
            onPressed: shift => panel.modelData.press_faster(shift)
            onReleased: panel.modelData.release_faster()
        }
    }

    HandSlider {
        objectName: panel.prefix + "TempoSlider"
        anchors.left: transport.right
        anchors.right: parent.right
        anchors.leftMargin: 6
        anchors.rightMargin: panel.channel_width + 16
        anchors.verticalCenter: transport.verticalCenter
        height: transport.height
        label: "Tempo"
        centred: true
        value: panel.modelData.tempo_slider
        enabled: panel.modelData.can_play
    }
}
