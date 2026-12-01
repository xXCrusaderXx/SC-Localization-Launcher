import QtQuick

// Text with one link (StyledText). Tab reaches it while it has a link, and Enter or Space opens the link, as a click
// on it does. Screen readers get the text without markup.
Text {
    id: control

    // The first href in the text, "" without a link
    readonly property string link: {
        const match = /<a href="([^"]*)"/.exec(text);
        return match ? match[1].replace(/&quot;/g, "\"").replace(/&gt;/g, ">").replace(/&lt;/g, "<").replace(/&amp;/g, "&") : "";
    }

    textFormat: Text.StyledText
    linkColor: Theme.accent
    activeFocusOnTab: link !== ""
    Accessible.role: link !== "" ? Accessible.Link : Accessible.StaticText
    Accessible.name: text.replace(/<[^>]*>/g, "").replace(/&quot;/g, "\"").replace(/&gt;/g, ">").replace(/&lt;/g, "<").replace(/&amp;/g, "&")
    Keys.onReturnPressed: linkActivated(link)
    Keys.onEnterPressed: linkActivated(link)
    Keys.onSpacePressed: linkActivated(link)

    HoverHandler {
        cursorShape: control.hoveredLink !== "" ? Qt.PointingHandCursor : Qt.ArrowCursor
    }

    FocusRing {
        radius: 4
    }
}
