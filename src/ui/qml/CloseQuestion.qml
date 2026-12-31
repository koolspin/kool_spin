// SPDX-License-Identifier: GPL-3.0-or-later

import QtQuick
import QtQuick.Controls.Basic

// What closing the window asks while music is playing. Escape keeps playing.
Popup {
    id: question

    anchors.centerIn: Overlay.overlay
    modal: true
    focus: true
    padding: 24
    popupType: Popup.Item
    closePolicy: Popup.CloseOnEscape
    onOpened: keep.forceActiveFocus()

    // Its buttons', whose style has colours of its own otherwise.
    palette.button: Colors.button
    palette.buttonText: Colors.text
    palette.dark: Colors.lit_button
    palette.brightText: Colors.lit_button_text
    palette.mid: Colors.held_button
    palette.highlight: Colors.focus

    background: Rectangle {
        color: Colors.panel
        border.color: Colors.groove
    }

    Column {
        spacing: 24

        PlainLabel {
            font.pixelSize: 18
            text: "Music is playing. Stop it and quit?"
        }

        Row {
            anchors.right: parent.right
            spacing: 12

            Button {
                id: keep

                objectName: "closeKeep"
                text: "Keep playing"
                focus: true
                highlighted: true
                Keys.onReturnPressed: clicked()
                Keys.onEnterPressed: clicked()
                onClicked: question.close()
            }

            Button {
                objectName: "closeStop"
                text: "Stop and quit"
                Keys.onReturnPressed: clicked()
                Keys.onEnterPressed: clicked()
                onClicked: {
                    question.close();
                    Backend.close_confirmed();
                }
            }
        }
    }
}
