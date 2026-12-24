import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material

// A word to pick, underlined while it is on.
Label {
    id: pick
    required property color ink
    required property color faint
    required property color accentInk
    required property bool chosen
    property alias gesturePolicy: tap.gesturePolicy
    signal picked()
    color: chosen ? ink : faint
    bottomPadding: 4
    Accessible.role: Accessible.Button
    Accessible.checked: chosen
    Accessible.onPressAction: picked()

    Rectangle {
        anchors { left: parent.left; right: parent.right; bottom: parent.bottom }
        height: 1
        color: pick.accentInk
        visible: pick.chosen
    }
    // Its own from the press on, or what is under it would be told as well.
    TapHandler { id: tap; margin: 5; gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: pick.picked() }
}
