// SPDX-License-Identifier: GPL-3.0-or-later

import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

// The main window: the four decks as text, until step 4 of ADR 0005 §11 draws
// them.
Window {
    id: window

    title: "kool_spin"
    width: 1280
    height: 800
    visible: true
    color: "#101014"

    onClosing: close => {
        // The Backend hides the window, and ends the program in its own time.
        close.accepted = false;
        if (Backend.close())
            question.open();
    }

    // Reads the engine's state once per displayed frame.
    FrameAnimation {
        running: Backend.active && window.visible
        onTriggered: Backend.refresh()
    }

    Column {
        anchors.top: parent.top
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.topMargin: 32
        spacing: 12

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
            color: "#ffb454"
            text: Backend.session_line
        }
    }

    GridLayout {
        anchors.centerIn: parent
        columns: 2
        rowSpacing: 48
        columnSpacing: 48

        Repeater {
            model: Backend.decks

            DeckView {}
        }
    }

    CloseQuestion {
        id: question
    }
}
