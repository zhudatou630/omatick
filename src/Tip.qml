import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material

// Material's own colors can't be read with a custom window color.
ToolTip {
    id: tip
    required property color paper
    required property color line
    required property color ink
    delay: 600
    y: parent.height + 6
    padding: 8
    background: Rectangle {
        color: tip.paper
        border.color: tip.line
        radius: Math.min(4, theme.radius)
    }
    contentItem: Label { text: tip.text; textFormat: Text.PlainText; color: tip.ink }
}
