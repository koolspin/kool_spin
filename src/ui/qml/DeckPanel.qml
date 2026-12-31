// SPDX-License-Identifier: GPL-3.0-or-later

import QtQuick

// One deck's panel: what's on it, and its controls. Every text has a width of
// its own, and is cut short rather than drawn over its neighbour.
Rectangle {
    id: panel

    required property Deck modelData
    required property int index
    readonly property string prefix: "deck" + (index + 1)
    readonly property Channel channel: Backend.mixer.channels[index]
    /// The mixer's channel is at the right, below the title.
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

        // As high as the title, whatever it says: a character from another font
        // would make it higher, and lay it over the texts below.
        PlainLabel {
            objectName: panel.prefix + "Name"
            anchors.left: number.right
            anchors.right: rate.left
            anchors.rightMargin: 8
            height: parent.height
            verticalAlignment: Text.AlignVCenter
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

    // The whole track, beside the mixer's channel.
    Overview {
        id: overview

        objectName: panel.prefix + "Overview"
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: transport.top
        anchors.leftMargin: 8
        anchors.rightMargin: panel.channel_width + 16
        anchors.bottomMargin: 4
        height: 48
        deck: panel.modelData
        enabled: panel.modelData.can_play

        // Dims what has been played.
        Rectangle {
            visible: overview.has_picture && overview.has_position
            width: overview.position_x
            height: parent.height
            color: Colors.row
            opacity: 0.55
        }

        Rectangle {
            objectName: panel.prefix + "OverviewCue"
            visible: overview.has_cue
            x: overview.cue_x - width / 2
            width: 2
            height: parent.height
            color: Colors.cue_point
        }

        Rectangle {
            objectName: panel.prefix + "OverviewPosition"
            visible: overview.has_position
            x: overview.position_x - width / 2
            width: 2
            height: parent.height
            color: Colors.playhead
        }

        // The position's line follows the hand, and letting go seeks there.
        MouseArea {
            anchors.fill: parent
            onPressed: mouse => panel.modelData.grab_overview(mouse.x, width)
            onPositionChanged: mouse => panel.modelData.move_overview(mouse.x, width)
            onReleased: mouse => {
                panel.modelData.move_overview(mouse.x, width);
                panel.modelData.let_go_overview();
            }
            onCanceled: panel.modelData.cancel_seek()
            onDoubleClicked: {}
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

    HandSlider {
        id: fader

        objectName: panel.prefix + "Fader"
        anchors.right: parent.right
        anchors.top: title.bottom
        anchors.bottom: parent.bottom
        anchors.margins: 8
        anchors.topMargin: 4
        width: 24
        label: "Fader"
        value: panel.channel.fader
        enabled: panel.channel.can_work
    }

    // In the smallest window, there's only room for it beside the length.
    PlainLabel {
        objectName: panel.prefix + "TrimText"
        anchors.right: fader.left
        anchors.top: title.bottom
        anchors.rightMargin: 6
        anchors.topMargin: 2
        width: 54
        horizontalAlignment: Text.AlignRight
        elide: Text.ElideRight
        font.pixelSize: 12
        text: panel.channel.trim.text
    }

    Column {
        anchors.right: fader.left
        anchors.bottom: parent.bottom
        anchors.rightMargin: 6
        anchors.bottomMargin: 8
        width: panel.channel_width - fader.width - 6
        spacing: 6

        Row {
            spacing: 4

            PlainLabel {
                id: trim_label

                height: trim.height
                verticalAlignment: Text.AlignVCenter
                font.pixelSize: 12
                color: Colors.dim_text
                text: "Trim"
            }

            HandSlider {
                id: trim

                objectName: panel.prefix + "Trim"
                width: panel.channel_width - fader.width - 6 - trim_label.width - parent.spacing
                height: 20
                label: "Trim"
                centred: true
                value: panel.channel.trim
                enabled: panel.channel.can_work
            }
        }

        DeckButton {
            objectName: panel.prefix + "Phones"
            width: parent.width
            height: 24
            font_size: 12
            text: "PHONES"
            lit: panel.channel.phones
            enabled: panel.channel.can_work
            onPressed: panel.channel.press_phones()
        }

        // The crossfader's side.
        Row {
            spacing: 4

            DeckButton {
                objectName: panel.prefix + "SideA"
                width: 26
                height: 24
                font_size: 12
                text: "A"
                lit: panel.channel.side === Channel.A
                enabled: panel.channel.can_work
                onPressed: panel.channel.press_side(Channel.A)
            }

            DeckButton {
                objectName: panel.prefix + "SideThru"
                width: 42
                height: 24
                font_size: 12
                text: "THRU"
                lit: panel.channel.side === Channel.Thru
                enabled: panel.channel.can_work
                onPressed: panel.channel.press_side(Channel.Thru)
            }

            DeckButton {
                objectName: panel.prefix + "SideB"
                width: 26
                height: 24
                font_size: 12
                text: "B"
                lit: panel.channel.side === Channel.B
                enabled: panel.channel.can_work
                onPressed: panel.channel.press_side(Channel.B)
            }
        }
    }
}
