// SPDX-License-Identifier: GPL-3.0-or-later

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls.Basic

// The main window, from top to bottom (specs/deck-views/spec.md requirement 1):
// a header, the waveforms, the decks' panels around the mixer, the session's
// line, and the library's place.
Window {
    id: window

    title: "kool_spin"
    width: 1280
    height: 800
    minimumWidth: 1152
    minimumHeight: 720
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

        Item {
            id: header

            anchors.left: parent.left
            anchors.right: parent.right
            height: 36

            PlainLabel {
                objectName: "outputText"
                anchors.left: parent.left
                anchors.right: counts.left
                anchors.leftMargin: 12
                anchors.rightMargin: 12
                anchors.verticalCenter: parent.verticalCenter
                elide: Text.ElideRight
                text: Backend.output
            }

            Row {
                id: counts

                anchors.right: parent.right
                anchors.rightMargin: 8
                anchors.verticalCenter: parent.verticalCenter
                spacing: 4

                Button {
                    readonly property bool lit: Backend.decks_shown === 2

                    objectName: "showTwo"
                    width: 80
                    height: 28
                    text: "2 decks"
                    highlighted: lit
                    // On macOS, a click would otherwise leave the keys to a field.
                    focusPolicy: Qt.StrongFocus
                    enabled: Backend.can_show_two
                    onClicked: Backend.show_decks(2)
                }

                Button {
                    readonly property bool lit: Backend.decks_shown === 4

                    objectName: "showFour"
                    width: 80
                    height: 28
                    text: "4 decks"
                    highlighted: lit
                    focusPolicy: Qt.StrongFocus
                    onClicked: Backend.show_decks(4)
                }
            }
        }

        Waveforms {
            id: waveforms

            /// What the rows and the library's place have between them, less the
            /// least that the library's place needs: the rows give way first.
            readonly property real room: keys.height - header.height - panels.height
                                         - session.height - 120

            objectName: "waveforms"
            anchors.top: header.bottom
            anchors.left: parent.left
            anchors.right: parent.right
            height: Math.min(decks * Math.round(keys.height * 0.11), room)
            decks: Backend.decks_shown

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

        // Decks 1 and 3 on the left, 2 and 4 on the right, and the mixer
        // between them.
        Item {
            id: panels

            /// Around each panel.
            readonly property int gap: 8
            readonly property int row_height: 200

            anchors.top: waveforms.bottom
            anchors.left: parent.left
            anchors.right: parent.right
            height: row_height * Backend.decks_shown / 2

            Repeater {
                model: Backend.decks

                DeckPanel {
                    x: index % 2 === 0 ? panels.gap : strip.x + strip.width + panels.gap
                    y: Math.floor(index / 2) * panels.row_height + panels.gap
                    width: strip.x - 2 * panels.gap
                    height: panels.row_height - panels.gap
                    // Hidden, not unloaded: what's on it stays up to date.
                    visible: index < Backend.decks_shown
                }
            }

            Rectangle {
                id: strip

                x: Math.round((parent.width - width) / 2)
                y: panels.gap
                width: 176
                height: parent.height - panels.gap
                color: Colors.panel
            }
        }

        // Its place is kept while it has nothing to say, so that a message
        // doesn't move the controls in the middle of a mix.
        PlainLabel {
            id: session

            objectName: "sessionLine"
            anchors.top: panels.bottom
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.leftMargin: 32
            anchors.rightMargin: 32
            height: 36
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
            font.pixelSize: 13
            wrapMode: Text.Wrap
            maximumLineCount: 2
            elide: Text.ElideRight
            color: Colors.warning_text
            text: Backend.session_line
        }

        LibraryPlace {
            objectName: "library"
            anchors.top: session.bottom
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            onPath_entered: keys.forceActiveFocus()
        }
    }

    CloseQuestion {
        id: question
    }
}
