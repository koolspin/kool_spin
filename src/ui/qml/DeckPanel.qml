// SPDX-License-Identifier: GPL-3.0-or-later

import QtQuick
import QtQuick.Controls.Basic

// One deck's panel: what's on it, and its controls. Every text has a width of
// its own, and is cut short rather than drawn over its neighbour.
Rectangle {
    id: panel

    required property Deck modelData
    required property int index
    readonly property string prefix: "deck" + (index + 1)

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

    Button {
        objectName: panel.prefix + "Play"
        anchors.left: parent.left
        anchors.bottom: parent.bottom
        anchors.margins: 8
        width: 72
        height: 36
        text: panel.modelData.play_lit ? "Pause" : "Play"
        // On macOS, a click would otherwise leave the keys to a field.
        focusPolicy: Qt.StrongFocus
        enabled: panel.modelData.can_play
        onClicked: panel.modelData.press_play()
    }
}
