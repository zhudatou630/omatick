pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

// What is set once and left alone, for every chart. It applies at once, with the
// charts in plain sight behind it.
Popup {
    id: popup
    required property bool rightToLeft
    required property color faint
    required property color highlight
    required property color paper
    required property color ink
    required property color accentInk

    modal: true
    focus: true
    padding: 16
    // Not dimmed, to see on the chart what a change does.
    Overlay.modal: Item {}

    background: Rectangle {
        color: popup.paper
        border.color: popup.highlight
        radius: theme.radius
    }

    component Heading: Label {
        Layout.fillWidth: true
        color: popup.faint
        font.pixelSize: theme.textSize - 1
        horizontalAlignment: Text.AlignLeft
    }

    contentItem: Flickable {
        implicitHeight: column.implicitHeight
        contentWidth: width
        contentHeight: column.implicitHeight
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        ScrollIndicator.vertical: ScrollIndicator {}
        LayoutMirroring.enabled: popup.rightToLeft
        LayoutMirroring.childrenInherit: true

        // A press beside a field is done with it, which takes what was typed.
        PointHandler { onActiveChanged: if (active) popup.contentItem.forceActiveFocus() }

        // The window's own doesn't reach it past a modal popup.
        Shortcut { sequence: "Ctrl+,"; enabled: popup.opened; onActivated: popup.close() }

        ColumnLayout {
            id: column
            width: parent.width
            spacing: 12

            Heading { text: qsTr("Appearance") }
            Row {
                spacing: 16
                Repeater {
                    model: [
                        { name: "lightPick", text: qsTr("Light"), mode: 1 },
                        { name: "darkPick", text: qsTr("Dark"), mode: 2 },
                        { name: "systemPick", text: qsTr("Follow the system"), mode: 0 }
                    ]
                    delegate: Pick {
                        required property var modelData
                        objectName: modelData.name
                        ink: popup.ink
                        faint: popup.faint
                        accentInk: popup.accentInk
                        gesturePolicy: TapHandler.DragThreshold // A popup takes the press from any that holds on to it.
                        text: modelData.text
                        chosen: backend.appearanceMode === modelData.mode
                        onPicked: backend.setAppearance(modelData.mode)
                    }
                }
            }
            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: 1
                color: popup.highlight
            }
            Heading { text: qsTr("Chart") }
            component Switch: RowLayout {
                id: row
                required property string text
                property string keys: ""
                required property bool on
                signal toggled()
                Layout.fillWidth: true
                spacing: 8
                Accessible.role: Accessible.CheckBox
                Accessible.name: text
                Accessible.checked: on
                Accessible.onPressAction: toggled()
                TapHandler { margin: 5; onTapped: row.toggled() }

                Check { on: row.on; accentInk: popup.accentInk; faint: popup.faint; paper: popup.paper }
                Label {
                    Layout.fillWidth: true
                    text: row.text
                    color: row.on ? popup.ink : popup.faint
                    elide: Text.ElideRight
                    horizontalAlignment: Text.AlignLeft
                }
                Label {
                    text: row.keys
                    color: popup.faint
                    font.pixelSize: theme.textSize - 2
                }
            }
            Switch { objectName: "volumeSwitch"; text: qsTr("Volume"); keys: "Alt+V"; on: backend.showVolume; onToggled: backend.toggleShowVolume() }
            Switch { objectName: "ohlcSwitch"; text: qsTr("Candle's prices"); keys: "Alt+O"; on: backend.showOhlc; onToggled: backend.toggleShowOhlc() }
            Switch { objectName: "lastPriceLineSwitch"; text: qsTr("Last price line"); on: backend.showLastPriceLine; onToggled: backend.toggleShowLastPriceLine() }
            Switch { objectName: "crosshairSwitch"; text: qsTr("Crosshair"); on: backend.showCrosshair; onToggled: backend.toggleShowCrosshair() }
            Switch { objectName: "watermarkSwitch"; text: qsTr("Watermark"); on: backend.showWatermark; onToggled: backend.toggleShowWatermark() }
            Switch { objectName: "toolsSwitch"; text: qsTr("Drawing tools"); keys: "]"; on: backend.showDrawingTools; onToggled: backend.toggleShowDrawingTools() }

            component Percent: RowLayout {
                id: percent
                required property string text
                required property int value
                property alias field: entry.objectName
                signal entered(int value)
                Layout.fillWidth: true
                spacing: 4
                Label {
                    Layout.fillWidth: true
                    text: percent.text
                    color: popup.ink
                    elide: Text.ElideRight
                    horizontalAlignment: Text.AlignLeft
                }
                TextEntry {
                    id: entry
                    Layout.preferredWidth: 36
                    ink: popup.ink
                    line: popup.highlight
                    accentInk: popup.accentInk
                    home: popup.contentItem
                    shown: String(percent.value)
                    horizontalAlignment: Text.AlignRight
                    Accessible.name: percent.text
                    onEntered: value => {
                        const number = parseFloat(value)
                        if (isFinite(number))
                            percent.entered(Math.round(Math.max(0, Math.min(100, number))))
                    }
                }
                Label { text: "%"; color: popup.faint; bottomPadding: 2 }
            }
            Percent { field: "rightMargin"; text: qsTr("Room on the right"); value: backend.rightMargin; onEntered: value => backend.rightMargin = value }
            Percent { field: "verticalMargin"; text: qsTr("Room above and below"); value: backend.verticalMargin; onEntered: value => backend.verticalMargin = value }
        }
    }
}
