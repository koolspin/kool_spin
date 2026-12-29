// SPDX-License-Identifier: GPL-3.0-or-later

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

// The main window: the waveforms, over the four decks as text and controls,
// which step 5 of ADR 0005 §11 replaces.
Window {
    id: window

    title: "kool_spin"
    width: 1280
    height: 800
    visible: true
    color: Colors.window

    onClosing: close => {
        // The Backend hides the window, and ends the program in its own time.
        close.accepted = false;
        if (Backend.close())
            question.open();
    }

    // Reads the engine's state, and moves the waveforms, once per displayed frame.
    FrameAnimation {
        running: Backend.active && window.visible
        onTriggered: Backend.draw_frame(waveforms)
    }

    Item {
        id: keys

        anchors.fill: parent
        focus: true
        // Not while text is being written: a field takes these for itself.
        Keys.onPressed: event => {
            if (event.key === Qt.Key_Plus) {
                waveforms.zoom_in();
                event.accepted = true;
            } else if (event.key === Qt.Key_Minus) {
                waveforms.zoom_out();
                event.accepted = true;
            }
        }

        // Behind everything else: a click on nothing in particular takes the
        // keys back from a field.
        MouseArea {
            anchors.fill: parent
            onPressed: keys.forceActiveFocus()
        }

        Waveforms {
            id: waveforms

            objectName: "waveforms"
            anchors.left: parent.left
            anchors.right: parent.right
            height: Math.round(parent.height * 0.45)

            Repeater {
                model: Backend.decks

                RowLabel {
                    area: waveforms
                }
            }

            PlainLabel {
                objectName: "waveformsText"
                anchors.centerIn: parent
                visible: text !== ""
                color: Colors.dim_text
                text: Backend.waveforms_text
            }
        }

        Column {
            anchors.top: waveforms.bottom
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.topMargin: 16
            spacing: 8

            PlainLabel {
                objectName: "outputText"
                anchors.horizontalCenter: parent.horizontalCenter
                text: Backend.output
            }

            PlainLabel {
                objectName: "sessionLine"
                width: Math.min(implicitWidth, window.width - 64)
                anchors.horizontalCenter: parent.horizontalCenter
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.Wrap
                color: Colors.warning_text
                text: Backend.session_line
            }
        }

        GridLayout {
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.bottom: parent.bottom
            anchors.bottomMargin: 24
            columns: 2
            rowSpacing: 24
            columnSpacing: 48

            Repeater {
                model: Backend.decks

                DeckView {
                    onPath_entered: keys.forceActiveFocus()
                }
            }
        }
    }

    CloseQuestion {
        id: question
    }
}
