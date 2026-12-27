// SPDX-License-Identifier: GPL-3.0-or-later

import QtQuick
import QtQuick.Controls.Basic

// One deck: what's on it, and the controls that step 5 of ADR 0005 §11
// replaces.
Column {
    id: view

    required property Deck modelData
    required property int index
    readonly property string prefix: "deck" + (index + 1)

    width: 520
    spacing: 8

    PlainLabel {
        text: "Deck " + (view.index + 1)
        color: Colors.dim_text
    }

    PlainLabel {
        objectName: view.prefix + "Name"
        width: parent.width
        elide: Text.ElideMiddle
        font.pixelSize: 22
        text: view.modelData.name
    }

    Row {
        spacing: 16

        PlainLabel {
            objectName: view.prefix + "State"
            width: 72
            text: view.modelData.state
        }

        PlainLabel {
            objectName: view.prefix + "Position"
            width: 88
            text: view.modelData.position
        }

        PlainLabel {
            objectName: view.prefix + "Length"
            width: 88
            text: view.modelData.length
        }

        PlainLabel {
            objectName: view.prefix + "Rate"
            text: view.modelData.rate
        }
    }

    Row {
        spacing: 8

        TextField {
            id: path

            objectName: view.prefix + "Path"
            width: 320
            placeholderText: "/path/to/a/track"
            onAccepted: Backend.load(view.index, text)
        }

        Button {
            objectName: view.prefix + "Load"
            text: "Load"
            enabled: view.modelData.can_load
            onClicked: Backend.load(view.index, path.text)
        }

        Button {
            objectName: view.prefix + "Play"
            text: view.modelData.playing ? "Pause" : "Play"
            enabled: view.modelData.can_play
            onClicked: Backend.play_or_pause(view.index)
        }
    }
}
