import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

// The sign says what is chosen, and a click sets that: a checkable item
// would lose its own at the second click.
MenuItem {
    id: entry
    required property color ink
    required property color faint
    required property color accentInk
    required property color highlight
    required property bool rightToLeft
    property bool choice: false // One of several, which leaves room for the sign.
    property bool chosen: false
    property string keys: ""
    property bool shown: true // Its visible also says whether the menu is open.
    visible: shown
    implicitHeight: theme.textSize + 18
    height: shown ? implicitHeight : 0
    topPadding: 0
    bottomPadding: 0
    leftPadding: 10
    rightPadding: 12
    indicator: null
    arrow: null
    Accessible.checked: chosen
    contentItem: RowLayout {
        spacing: 6
        opacity: entry.enabled ? 1 : 0.4
        LayoutMirroring.enabled: entry.rightToLeft
        LayoutMirroring.childrenInherit: true
        Label {
            Layout.preferredWidth: theme.textSize
            visible: entry.choice
            text: entry.chosen ? "✓" : ""
            color: entry.accentInk
        }
        Label {
            Layout.fillWidth: true
            text: entry.text
            textFormat: Text.PlainText
            color: entry.ink
            elide: Text.ElideRight
            horizontalAlignment: Text.AlignLeft
        }
        Label {
            Layout.leftMargin: 12
            visible: text !== ""
            text: entry.keys
            color: entry.faint
            font.pixelSize: theme.textSize - 2
        }
    }
    background: Rectangle { color: entry.highlighted && entry.enabled ? entry.highlight : "transparent" }
}
