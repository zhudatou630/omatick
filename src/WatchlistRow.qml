import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

// One security in the watchlist. The texts arrive formatted.
Rectangle {
    id: row
    required property string tag
    required property string code
    required property string title
    required property string price
    required property string percent
    // The pre-market, after hours or overnight change, or a note, or empty.
    required property string extended
    required property color changeColor
    required property color faint
    required property color highlight
    required property color accentInk
    required property color paper
    required property bool selected
    required property bool selecting // Several rows are being picked, each with a box to check.
    required property bool checked
    property bool dragging: false

    signal picked(int modifiers)
    signal contextMenuRequested(point position)
    signal dragStarted()
    signal dragMoved(real sceneY)
    signal dragFinished()
    signal dragCanceled()

    implicitHeight: lines.implicitHeight + 14
    radius: Math.min(4, theme.radius)
    color: selected ? highlight : hover.hovered ? Qt.alpha(highlight, highlight.a / 2) : "transparent"
    opacity: dragging ? 0.5 : 1

    Accessible.role: Accessible.ListItem
    Accessible.name: [title, code, price, percent].join(" ")
    Accessible.selected: selected
    Accessible.checkable: selecting
    Accessible.checked: checked
    Accessible.onPressAction: picked(Qt.NoModifier)

    HoverHandler { id: hover }
    MouseArea {
        id: area
        anchors.fill: parent
        acceptedButtons: Qt.LeftButton | Qt.RightButton
        property real pressY: 0
        property bool leftHeld: false

        onPressed: mouse => {
            if (mouse.button === Qt.RightButton) {
                leftHeld = false
                preventStealing = false
                if (!row.selecting)
                    row.contextMenuRequested(Qt.point(mouse.x, mouse.y))
                return
            }
            if (mouse.button === Qt.LeftButton) {
                leftHeld = true
                pressY = mouse.y
                row.dragging = false
                preventStealing = false
            }
        }
        onPositionChanged: mouse => {
            if (!leftHeld)
                return
            const scene = mapToItem(null, mouse.x, mouse.y)
            if (!row.dragging) {
                if (row.selecting || mouse.modifiers & (Qt.ControlModifier | Qt.ShiftModifier))
                    return
                if (Math.abs(mouse.y - pressY) >= 6) {
                    row.dragging = true
                    preventStealing = true
                    row.dragStarted()
                    row.dragMoved(scene.y)
                }
            } else {
                row.dragMoved(scene.y)
            }
        }
        onReleased: mouse => {
            if (mouse.button !== Qt.LeftButton)
                return
            const wasDragging = row.dragging
            leftHeld = false
            row.dragging = false
            preventStealing = false
            if (wasDragging) {
                row.dragFinished()
            } else if (mouse.x >= 0 && mouse.x <= width && mouse.y >= 0 && mouse.y <= height) {
                row.picked(mouse.modifiers)
            }
        }
        onCanceled: {
            const wasDragging = row.dragging
            leftHeld = false
            row.dragging = false
            preventStealing = false
            if (wasDragging)
                row.dragCanceled()
        }
    }

    Check {
        objectName: "rowCheck"
        visible: row.selecting
        anchors { left: parent.left; leftMargin: 6; verticalCenter: parent.verticalCenter }
        on: row.checked
        accentInk: row.accentInk
        faint: row.faint
        paper: row.paper
    }

    ColumnLayout {
        id: lines
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.verticalCenter: parent.verticalCenter
        anchors.leftMargin: row.selecting ? 30 : 10
        anchors.rightMargin: 10
        spacing: 2

        RowLayout {
            Layout.fillWidth: true
            spacing: 8

            Label {
                Layout.fillWidth: true
                text: row.title
                elide: Text.ElideRight
                horizontalAlignment: Text.AlignLeft
                font.pixelSize: theme.textSize + 1
            }
            Label {
                text: row.price
                font.pixelSize: theme.textSize + 1
                font.features: ({ "tnum": 1 })
            }
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: 6

            Label {
                text: row.tag
                color: row.faint
                font.pixelSize: theme.textSize - 3
                font.bold: true
            }
            Label {
                text: row.code
                color: row.faint
                font.pixelSize: theme.textSize - 1
                font.features: ({ "tnum": 1 })
            }
            Label {
                Layout.fillWidth: true
                text: row.extended
                color: row.faint
                elide: Text.ElideRight
                horizontalAlignment: Text.AlignRight
                font.pixelSize: theme.textSize - 2
                font.features: ({ "tnum": 1 })
            }
            Label {
                text: row.percent
                color: row.changeColor
                font.pixelSize: theme.textSize - 1
                font.features: ({ "tnum": 1 })
            }
        }
    }
}
