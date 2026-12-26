import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material

// A menu as wide as what is in it, so that nothing but a very long name is cut off.
Menu {
    required property color paper
    required property color line
    topPadding: 4
    bottomPadding: 4
    width: {
        let widest = theme.textSize * 9
        for (let i = 0; i < count; ++i)
            widest = Math.max(widest, itemAt(i)?.implicitWidth ?? 0)
        return Math.ceil(Math.min(widest, theme.textSize * 24))
    }
    background: Rectangle {
        color: paper
        border.color: line
        radius: Math.min(8, theme.radius)
    }
}
