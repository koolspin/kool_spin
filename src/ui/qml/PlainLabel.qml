// SPDX-License-Identifier: GPL-3.0-or-later

import QtQuick

// Text that comes from outside, such as a file's name: never read as markup.
Text {
    color: Colors.text
    font.pixelSize: 16
    textFormat: Text.PlainText
}
