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
    required property bool selected

    signal picked()
    signal removed()

    implicitHeight: lines.implicitHeight + 14
    radius: Math.min(4, theme.radius)
    color: selected ? highlight : hover.hovered ? Qt.alpha(highlight, highlight.a / 2) : "transparent"

    Accessible.role: Accessible.ListItem
    Accessible.name: [title, code, price, percent].join(" ")
    Accessible.selected: selected

    HoverHandler { id: hover }
    MouseArea {
        anchors.fill: parent
        onClicked: row.picked()
    }

    ColumnLayout {
        id: lines
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.verticalCenter: parent.verticalCenter
        anchors.leftMargin: 10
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
                objectName: "removeButton"
                // Always there and only seen on hover, so the row never moves.
                opacity: hover.hovered ? 1 : 0
                text: "×"
                color: row.faint
                font.pixelSize: theme.textSize + 3
                Layout.preferredHeight: priceLabel.implicitHeight
                verticalAlignment: Text.AlignVCenter
                Accessible.role: Accessible.Button
                Accessible.name: qsTr("Remove from the list")
                Accessible.onPressAction: row.removed()

                MouseArea {
                    anchors.fill: parent
                    anchors.margins: -5
                    enabled: hover.hovered
                    onClicked: row.removed()
                }
            }
            Label {
                id: priceLabel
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
