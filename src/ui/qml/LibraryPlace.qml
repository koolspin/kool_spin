// SPDX-License-Identifier: GPL-3.0-or-later

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls.Basic

// Where the library will be (step 6 of ADR 0005 §11). Until then, a path to
// load for each deck, shown or not, in the same places as the panels.
Item {
    id: place

    /// Enter was pressed in a path's field, which has no more use for the keys.
    signal path_entered

    Grid {
        id: grid

        anchors.fill: parent
        anchors.margins: 8
        columns: 2
        columnSpacing: 32
        rowSpacing: 8

        Repeater {
            model: Backend.decks

            Item {
                id: deck

                required property Deck modelData
                required property int index
                readonly property string prefix: "deck" + (index + 1)

                width: (grid.width - grid.columnSpacing) / 2
                height: load.height

                PlainLabel {
                    id: label

                    anchors.verticalCenter: parent.verticalCenter
                    width: 64
                    elide: Text.ElideRight
                    color: Colors.dim_text
                    text: "Deck " + (deck.index + 1)
                }

                TextField {
                    id: path

                    objectName: deck.prefix + "Path"
                    anchors.left: label.right
                    anchors.right: load.left
                    anchors.rightMargin: 8
                    height: load.height
                    placeholderText: "/path/to/a/track"
                    color: Colors.text
                    placeholderTextColor: Colors.dim_text
                    selectionColor: Colors.lit_button
                    selectedTextColor: Colors.lit_button_text
                    background: Rectangle {
                        color: Colors.panel
                        border.width: path.activeFocus ? 2 : 1
                        border.color: path.activeFocus ? Colors.focus : Colors.groove
                    }
                    onAccepted: {
                        Backend.load(deck.index, text);
                        place.path_entered();
                    }
                }

                DeckButton {
                    id: load

                    objectName: deck.prefix + "Load"
                    anchors.right: parent.right
                    width: 80
                    height: 40
                    text: "Load"
                    enabled: deck.modelData.can_load
                    onPressed: Backend.load(deck.index, path.text)
                }
            }
        }
    }
}
