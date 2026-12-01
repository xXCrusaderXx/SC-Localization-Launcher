import QtQuick
import QtQuick.Controls.Basic

// Rounded button with an accent outline; `primary` fills it with the accent colour
AbstractButton {
    id: control

    property bool primary: false

    implicitWidth: label.implicitWidth + 28
    implicitHeight: 32
    padding: 0
    hoverEnabled: true
    focusPolicy: Qt.StrongFocus
    // Set, not implied: Qt 6.4 does not name controls that existed before a screen reader started
    Accessible.name: text
    opacity: enabled ? 1 : 0.5
    Keys.onReturnPressed: clicked()
    Keys.onEnterPressed: clicked()

    HoverHandler {
        cursorShape: Qt.PointingHandCursor
    }

    background: Rectangle {
        radius: height / 2
        color: control.primary ? Theme.accent : control.hovered ? Theme.hover : "transparent"
        border.color: Theme.accent
    }

    contentItem: Text {
        id: label

        text: control.text
        color: control.primary ? Theme.background : Theme.accent
        font.pixelSize: 12
        font.bold: true
        horizontalAlignment: Text.AlignHCenter
        verticalAlignment: Text.AlignVCenter
    }

    FocusRing {
        radius: control.height / 2 + 3
    }
}
