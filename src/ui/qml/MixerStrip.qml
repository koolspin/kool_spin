// SPDX-License-Identifier: GPL-3.0-or-later

pragma ComponentBehavior: Bound

import QtQuick

// The mixer's controls that are for all of the decks, between their panels: the
// levels, the headphones' mix, and the crossfader. With 2 decks, it's only as
// high as one panel.
Rectangle {
    id: strip

    required property Mixer mixer

    /// What its rows are high together, and the space between them.
    readonly property int content: 2 * (16 + 20) + 20 + 24
    readonly property int gap: Math.min(28, Math.floor((height - 16 - content) / 3))

    component Caption: PlainLabel {
        verticalAlignment: Text.AlignVCenter
        elide: Text.ElideRight
        font.pixelSize: 12
        color: Colors.dim_text
    }

    // What a level is for, its value, and its slider.
    component Level: Item {
        id: level

        required property SliderValue value
        required property string label
        required property string slider_name

        width: parent.width
        height: 36

        Caption {
            anchors.left: parent.left
            anchors.right: number.left
            height: 16
            text: level.label
        }

        PlainLabel {
            id: number

            objectName: level.slider_name + "Text"
            anchors.right: parent.right
            width: 64
            height: 16
            horizontalAlignment: Text.AlignRight
            verticalAlignment: Text.AlignVCenter
            elide: Text.ElideRight
            font.pixelSize: 12
            text: level.value.text
        }

        HandSlider {
            objectName: level.slider_name
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            height: 20
            label: level.label
            value: level.value
            enabled: strip.mixer.can_work
        }
    }

    // A slider between the names of its ends.
    component Between: Item {
        id: between

        required property SliderValue value
        required property string label
        required property string slider_name
        required property string from
        required property string to
        property bool centred: false

        width: parent.width

        Caption {
            id: from_caption

            anchors.left: parent.left
            height: parent.height
            text: between.from
        }

        Caption {
            id: to_caption

            anchors.right: parent.right
            height: parent.height
            text: between.to
        }

        HandSlider {
            objectName: between.slider_name
            anchors.left: from_caption.right
            anchors.right: to_caption.left
            anchors.leftMargin: 6
            anchors.rightMargin: 6
            height: parent.height
            label: between.label
            centred: between.centred
            value: between.value
            enabled: strip.mixer.can_work
        }
    }

    color: Colors.panel

    Column {
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.leftMargin: 10
        anchors.rightMargin: 10
        anchors.verticalCenter: parent.verticalCenter
        spacing: strip.gap

        Level {
            label: "Main"
            slider_name: "mainLevel"
            value: strip.mixer.main_level
        }

        Level {
            label: "Headphones"
            slider_name: "headphoneLevel"
            value: strip.mixer.headphone_level
        }

        Between {
            height: 20
            label: "Headphones: cue to main"
            slider_name: "cueMix"
            from: "Cue"
            to: "Main"
            value: strip.mixer.cue_mix
        }

        Between {
            height: 24
            label: "Crossfader"
            slider_name: "crossfader"
            from: "A"
            to: "B"
            centred: true
            value: strip.mixer.crossfader
        }
    }
}
