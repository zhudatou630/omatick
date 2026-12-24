import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material

// The drawing tools beside the chart, each one press away, and under them what
// goes for all drawings and then for the selected one.
Flickable {
    id: rail
    required property bool rightToLeft
    required property color ink
    required property color faint
    required property color paper
    required property color line
    required property color accentInk
    // {tool, name, keys, icon, apart}, the last to keep some room above it.
    required property var tools
    required property string tool // The one in use, or "".
    required property bool magnet
    required property bool staying
    required property bool hiding
    required property bool holding // A drawing is selected.
    required property bool styling // Its style is open.

    signal picked(string tool)
    signal magnetToggled()
    signal stayingToggled()
    signal hidingToggled()
    signal styled()
    signal deleted()

    implicitWidth: theme.textSize + 20
    contentHeight: buttons.height
    interactive: contentHeight > height
    boundsBehavior: Flickable.StopAtBounds
    clip: true
    opacity: enabled ? 1 : 0.35

    // A sign, underlined while it is on.
    component Press: Item {
        id: press
        required property string icon
        required property string hint
        property string keys: ""
        property bool chosen: false
        property bool apart: false
        signal picked()
        width: rail.width
        height: theme.textSize + 18 + (apart ? 11 : 0)
        Accessible.role: Accessible.Button
        Accessible.name: hint
        Accessible.checked: chosen
        Accessible.onPressAction: picked()

        Rectangle {
            visible: press.apart
            anchors.horizontalCenter: parent.horizontalCenter
            y: 5
            width: 14
            height: 1
            color: rail.line
        }
        Item {
            id: face
            anchors { left: parent.left; right: parent.right; bottom: parent.bottom }
            height: theme.textSize + 18
            Sign {
                anchors.centerIn: parent
                icon: press.icon
                tone: press.chosen || hover.hovered ? rail.ink : rail.faint
            }
            Rectangle {
                visible: press.chosen
                anchors { horizontalCenter: parent.horizontalCenter; bottom: parent.bottom }
                width: 14
                height: 1
                color: rail.accentInk
            }
            HoverHandler { id: hover }
            TapHandler { gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: press.picked() }
            ToolTip {
                id: tip
                visible: hover.hovered
                delay: 400
                x: rail.rightToLeft ? -width - 4 : parent.width + 4
                y: (parent.height - height) / 2
                padding: 8
                text: press.keys ? press.hint + "  " + press.keys : press.hint
                background: Rectangle {
                    color: rail.paper
                    border.color: rail.line
                    radius: Math.min(4, theme.radius)
                }
                contentItem: Label { text: tip.text; color: rail.ink }
            }
        }
    }

    Column {
        id: buttons
        bottomPadding: 6

        Repeater {
            model: rail.tools
            delegate: Press {
                required property var modelData
                objectName: modelData.tool + "Pick"
                icon: modelData.icon
                hint: modelData.name
                keys: modelData.keys
                apart: modelData.apart ?? false
                chosen: rail.tool === modelData.tool
                onPicked: rail.picked(modelData.tool)
            }
        }
        Press {
            objectName: "magnetPick"
            apart: true
            icon: "M4 3V9A5 5 0 0 0 14 9V3H11V9A2 2 0 0 1 7 9V3ZM4 6H7M11 6H14"
            hint: qsTr("Magnet: snap to a candle's prices, Ctrl for the opposite")
            chosen: rail.magnet
            onPicked: rail.magnetToggled()
        }
        Press {
            objectName: "stayPick"
            icon: "M3 15L4 11L12 3L15 6L7 14ZM10 5L13 8"
            hint: qsTr("Keep the tool after drawing")
            chosen: rail.staying
            onPicked: rail.stayingToggled()
        }
        Press {
            objectName: "hidePick"
            icon: "M2 9C5 4.2 13 4.2 16 9C13 13.8 5 13.8 2 9ZM7 9A2 2 0 1 0 11 9A2 2 0 1 0 7 9" + (rail.hiding ? "M3 15L15 3" : "")
            hint: rail.hiding ? qsTr("Show the drawings") : qsTr("Hide the drawings")
            chosen: rail.hiding
            onPicked: rail.hidingToggled()
        }
        Press {
            objectName: "stylePick"
            apart: true
            enabled: rail.holding
            opacity: enabled ? 1 : 0.4
            icon: "M2 5.5H9M13 5.5H16M2 12.5H5M9 12.5H16M9 5.5A2 2 0 1 0 13 5.5A2 2 0 1 0 9 5.5M5 12.5A2 2 0 1 0 9 12.5A2 2 0 1 0 5 12.5"
            hint: qsTr("Style of the selected drawing, or double-click it")
            chosen: rail.styling
            onPicked: rail.styled()
        }
        Press {
            objectName: "deletePick"
            enabled: rail.holding
            opacity: enabled ? 1 : 0.4
            icon: "M3 5H15M7 5V3H11V5M4.5 5L5.5 15H12.5L13.5 5"
            hint: qsTr("Delete selected drawing")
            keys: "Delete"
            onPicked: rail.deleted()
        }
    }
}
