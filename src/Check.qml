import QtQuick
import QtQuick.Controls

// The box of something that is on or off. Its row takes the press.
Rectangle {
    id: check
    required property bool on
    required property color accentInk
    required property color faint
    required property color paper
    implicitWidth: 14
    implicitHeight: 14
    radius: Math.min(3, theme.radius)
    color: on ? accentInk : "transparent"
    border.color: on ? accentInk : faint
    Label {
        anchors.centerIn: parent
        visible: check.on
        text: "✓"
        color: check.paper
        font.pixelSize: 11
        font.bold: true
    }
}
