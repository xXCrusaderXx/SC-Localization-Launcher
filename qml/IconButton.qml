import QtQuick
import QtQuick.Controls.Basic

// Small round button showing a text glyph. `text` names it for screen readers and the tooltip, the glyph alone says
// nothing to them.
AbstractButton {
    id: control

    property string glyph
    property color hoverColor: Theme.hover

    implicitWidth: 30
    implicitHeight: 30
    padding: 0
    hoverEnabled: true
    focusPolicy: Qt.StrongFocus
    Keys.onReturnPressed: click()
    Keys.onEnterPressed: click()

    ToolTip.visible: hovered && text !== ""
    ToolTip.text: text
    ToolTip.delay: 600

    HoverHandler {
        cursorShape: Qt.PointingHandCursor
    }

    background: Rectangle {
        radius: 8
        color: control.hovered ? control.hoverColor : "transparent"

        Behavior on color {
            ColorAnimation {
                duration: 120
            }
        }
    }

    contentItem: Text {
        text: control.glyph
        color: Theme.text
        font.pixelSize: 15
        horizontalAlignment: Text.AlignHCenter
        verticalAlignment: Text.AlignVCenter
    }

    FocusRing {
        radius: 11
    }
}
