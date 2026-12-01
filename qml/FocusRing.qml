import QtQuick

// Outline around the control that has the keyboard focus. Controls show it only for focus that came from the keyboard
// (visualFocus), so a mouse click does not leave a ring behind; other items show it while they have the focus.
Rectangle {
    property Item target: parent

    anchors.fill: target
    anchors.margins: -3
    radius: 8
    z: 10
    color: "transparent"
    border.color: Theme.accent
    border.width: 2
    visible: target !== null && (target.visualFocus !== undefined ? target.visualFocus : target.activeFocus)
}
