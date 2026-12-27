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

    Column {
        spacing: 24

        Text {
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
