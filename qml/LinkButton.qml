import QtQuick
import QtQuick.Controls.Basic

// Small accent-coloured text that acts like a button, e.g. "Search automatically"
AbstractButton {
    id: control

    property int pixelSize: 11

    padding: 0
    hoverEnabled: true
    focusPolicy: Qt.StrongFocus
    // Set, not implied: Qt 6.4 does not name controls that existed before a screen reader started
    Accessible.name: text
    opacity: enabled ? 1 : 0.5
    Keys.onReturnPressed: clicked()
    Keys.onEnterPressed: clicked()
    // Clicks a little around the short text count too
    containmentMask: Item {
        x: -6
        y: -6
        width: control.width + 12
        height: control.height + 12
    }

    HoverHandler {
        cursorShape: Qt.PointingHandCursor
    }

    contentItem: Text {
        text: control.text
        textFormat: Text.PlainText
        color: control.hovered ? Theme.text : Theme.accent
        font.pixelSize: control.pixelSize
        font.bold: true
    }

    FocusRing {
        radius: 4
    }
}
