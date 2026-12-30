// SPDX-License-Identifier: GPL-3.0-or-later

import QtQuick

// What a deck's row in the waveform area says, over the waveform.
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
