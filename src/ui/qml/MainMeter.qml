// SPDX-License-Identifier: GPL-3.0-or-later

pragma ComponentBehavior: Bound

import QtQuick

// How loud the main output is, left above right, and whether the limiter is
// turning it down. The levels come from the engine once per displayed frame, and
// aren't smoothed here.
Item {
    id: area

    required property LevelMeter meter

    readonly property real left_level: meter.left
    readonly property real right_level: meter.right
    /// A bar's, full.
    readonly property int length: 336

    // One of the two: each part keeps its colour as the bar grows over it.
    component Bar: Rectangle {
        id: bar

        /// How much of it is filled, from 0 to 1.
        required property real level

        readonly property int filled: Math.round(level * width)
        readonly property int loud: Math.round(area.meter.loud * width)
        readonly property int over: Math.round(area.meter.ceiling * width)

        width: area.length
        height: 9
        color: Colors.meter_empty

        Rectangle {
            width: Math.min(bar.filled, bar.loud)
            height: parent.height
            color: Colors.meter
        }

        Rectangle {
            x: bar.loud
            width: Math.max(0, Math.min(bar.filled, bar.over) - x)
            height: parent.height
            color: Colors.meter_loud
        }

        Rectangle {
            x: bar.over
            width: Math.max(0, bar.filled - x)
            height: parent.height
            color: Colors.meter_over
        }
    }

    // As much on either side of the bars, so that they're in the middle.
    width: length + 2 * 56
    Accessible.role: Accessible.Indicator
    Accessible.name: "Main output level"

    PlainLabel {
        objectName: "mainMeterText"
        anchors.right: bars.left
        anchors.rightMargin: 8
        anchors.verticalCenter: parent.verticalCenter
        font.pixelSize: 12
        color: Colors.dim_text
        text: "MAIN"
    }

    Item {
        id: bars

        anchors.centerIn: parent
        width: area.length
        height: 20

        Bar {
            objectName: "mainMeterLeft"
            level: area.left_level
        }

        Bar {
            objectName: "mainMeterRight"
            anchors.bottom: parent.bottom
            level: area.right_level
        }

        // The limiter's ceiling.
        Rectangle {
            x: Math.round(area.meter.ceiling * parent.width) - 1
            width: 2
            height: parent.height
            color: Colors.meter_ceiling
        }
    }

    Rectangle {
        id: light

        readonly property bool lit: area.meter.limiting

        objectName: "mainLimit"
        anchors.left: bars.right
        anchors.leftMargin: 8
        anchors.verticalCenter: parent.verticalCenter
        width: 48
        height: 20
        radius: 3
        color: lit ? Colors.meter_over : Colors.meter_empty

        PlainLabel {
            anchors.centerIn: parent
            font.pixelSize: 12
            color: light.lit ? Colors.lit_button_text : Colors.dim_text
            text: "LIMIT"
        }
    }
}
