import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

// Turns the indicators on and off and sets their parameters, with the chart in
// plain sight behind it.
Popup {
    id: popup
    required property bool rightToLeft
    required property color faint
    required property color highlight
    required property color paper
    required property color ink
    required property color accentInk
    required property var chartPalette
    // The chart's, for what goes wrong only once a script runs.
    required property var legend

    // Reading them loads the scripts, so not before they are shown.
    readonly property var items: visible ? backend.indicators.items : []
    property string expanded: "" // The indicator whose parameters are shown.
    function openExpanded(id) {
        expanded = id
        open()
    }

    // Those of the built-in scripts; a user's are shown as written.
    readonly property var labels: ({
        "Method": qsTr("Method"), "Periods": qsTr("Periods"), "Period": qsTr("Period"), "Multiplier": qsTr("Multiplier"),
        "Width": qsTr("Width"), "Color": qsTr("Color"), "Colors": qsTr("Colors")
    })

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

    // A word or sign to press, underlined while it is on.
    component Press: Label {
        id: press
        property bool chosen: false
        property string hint: ""
        signal picked()
        color: chosen || pressHover.hovered ? popup.ink : popup.faint
        bottomPadding: 2
        Accessible.role: Accessible.Button
        Accessible.name: hint !== "" ? hint : text
        Accessible.checked: chosen
        Accessible.onPressAction: picked()

        Rectangle {
            anchors { left: parent.left; right: parent.right; bottom: parent.bottom }
            height: 1
            color: popup.accentInk
            visible: press.chosen
        }
        HoverHandler { id: pressHover }
        TapHandler { margin: 4; onTapped: press.picked() }
        ToolTip {
            id: tip
            visible: press.hint !== "" && pressHover.hovered
            delay: 600
            y: parent.height + 6
            padding: 8
            text: press.hint
            background: Rectangle {
                color: popup.paper
                border.color: popup.highlight
                radius: Math.min(4, theme.radius)
            }
            contentItem: Label { text: tip.text; color: popup.ink }
        }
    }

    component Field: TextEntry {
        ink: popup.ink
        line: popup.highlight
        accentInk: popup.accentInk
        home: popup.contentItem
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
        Shortcut { sequence: "Alt+I"; enabled: popup.opened; onActivated: popup.close() }

        ColumnLayout {
            id: column
            width: parent.width
            spacing: 12

            // Every model here is just how many there are, so that a change
            // doesn't replace what is being clicked or typed in.
            Repeater {
                model: popup.items.length
                delegate: ColumnLayout {
                    id: entry
                    required property int index
                    readonly property var item: popup.items[index] ?? ({ id: "", name: "", error: "", enabled: false, custom: false, overridden: false, timeframes: [], params: [] })
                    readonly property string error: item.error || (popup.legend.find(l => l.id === item.id)?.error ?? "")
                    readonly property bool open: popup.expanded === item.id
                    objectName: "indicator-" + item.id
                    Layout.fillWidth: true
                    spacing: 8

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 14

                        RowLayout {
                            objectName: "toggle"
                            Layout.fillWidth: true
                            spacing: 8
                            Accessible.role: Accessible.CheckBox
                            Accessible.name: entry.item.name
                            Accessible.checked: entry.item.enabled
                            Accessible.onPressAction: backend.indicators.toggle(entry.item.id)
                            TapHandler { margin: 4; onTapped: backend.indicators.toggle(entry.item.id) }

                            Check {
                                on: entry.item.enabled
                                accentInk: popup.accentInk
                                faint: popup.faint
                                paper: popup.paper
                            }
                            Label {
                                Layout.fillWidth: true
                                text: entry.item.name + (entry.item.custom ? " · " + qsTr("Custom") : "") + (entry.error !== "" ? "  ⚠\ufe0e" : "")
                                textFormat: Text.PlainText
                                color: entry.item.enabled ? popup.ink : popup.faint
                                elide: Text.ElideRight
                                horizontalAlignment: Text.AlignLeft
                            }
                        }
                        Press {
                            objectName: "restore"
                            visible: entry.item.overridden
                            text: "↺"
                            hint: qsTr("Back to the built-in script, yours goes to the trash")
                            onPicked: backend.indicators.resetScript(entry.item.id)
                        }
                        Press {
                            objectName: "edit"
                            text: "</>"
                            textFormat: Text.PlainText
                            hint: qsTr("Edit the script")
                            onPicked: backend.indicators.editScript(entry.item.id)
                        }
                        Press {
                            objectName: "expand"
                            text: "⛭" // The usual gear comes out as a colored emoji.
                            hint: qsTr("Parameters")
                            chosen: entry.open
                            onPicked: popup.expanded = entry.open ? "" : entry.item.id
                        }
                    }

                    Label {
                        objectName: "error"
                        Layout.fillWidth: true
                        visible: entry.error !== ""
                        text: entry.error
                        textFormat: Text.PlainText
                        color: popup.faint
                        wrapMode: Text.Wrap
                        horizontalAlignment: Text.AlignLeft
                    }

                    ColumnLayout {
                        Layout.fillWidth: true
                        Layout.leftMargin: 22
                        visible: entry.open
                        spacing: 10

                        Label { text: qsTr("Timeframes"); color: popup.faint }
                        Flow {
                            Layout.fillWidth: true
                            spacing: 12
                            Repeater {
                                model: ["5m", "15m", "60m", qsTr("Day"), qsTr("Week"), qsTr("Month")]
                                delegate: Press {
                                    required property int index
                                    required property string modelData
                                    objectName: "timeframe" + (index + 1)
                                    text: modelData
                                    chosen: entry.item.timeframes.includes(index + 1)
                                    onPicked: backend.indicators.toggleTimeframe(entry.item.id, index + 1)
                                }
                            }
                        }

                        Repeater {
                            model: entry.open ? entry.item.params.length : 0
                            delegate: ColumnLayout {
                                id: row
                                required property int index
                                readonly property var param: entry.item.params[index] ?? ({ key: "", type: "", value: 0 })
                                readonly property string label: popup.labels[param.label] ?? param.label ?? param.key
                                // Its colors, and which of them is being picked, if any.
                                readonly property var colors: param.type === "color" ? [param.value] : param.type === "colors" ? each(param.value) : []
                                property int picking: -1
                                // As many as the entries of the parameter they are of, starting over where there are fewer.
                                function each(list) {
                                    const of = entry.item.params.find(other => other.key === param.of && other.type === "string")
                                    if (!of)
                                        return list
                                    const count = Math.max(1, of.value.split(/[\s,，]+/).filter(text => text !== "").length)
                                    return Array.from({ length: count }, (_, i) => list[i % list.length])
                                }
                                function setColor(value) {
                                    // Those out of sight are kept for when there are as many again.
                                    const all = colors.concat(param.type === "colors" ? param.value.slice(colors.length) : [])
                                    all[picking] = value
                                    set(param.type === "color" ? value : all)
                                }
                                function set(value) { backend.indicators.setParam(entry.item.id, param.key, value) }
                                // Kept within its limits, and free of what adding 0.1 leaves behind.
                                function setNumber(value) {
                                    if (Number.isFinite(value))
                                        set(Number(Math.max(param.min ?? -Infinity, Math.min(param.max ?? Infinity, value)).toFixed(6)))
                                }
                                objectName: "param-" + param.key
                                Layout.fillWidth: true
                                spacing: 6

                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: 10

                                    Label {
                                        Layout.fillWidth: row.param.type !== "string"
                                        text: row.label
                                        textFormat: Text.PlainText
                                        color: popup.faint
                                        elide: Text.ElideRight
                                        horizontalAlignment: Text.AlignLeft
                                    }
                                    Repeater {
                                        model: row.param.type === "enum" ? row.param.options.length : 0
                                        delegate: Press {
                                            required property int index
                                            readonly property string option: row.param.options?.[index] ?? ""
                                            objectName: "option" + index
                                            text: option
                                            textFormat: Text.PlainText
                                            chosen: row.param.value === option
                                            onPicked: row.set(option)
                                        }
                                    }
                                    Field {
                                        objectName: "text"
                                        Layout.fillWidth: true
                                        visible: row.param.type === "string"
                                        shown: visible ? row.param.value : ""
                                        Accessible.name: row.label
                                        onEntered: value => row.set(value)
                                    }
                                    Press {
                                        objectName: "less"
                                        visible: number.visible
                                        text: "−"
                                        onPicked: row.setNumber(Number(number.text) - (row.param.step ?? 1))
                                    }
                                    Field {
                                        id: number
                                        objectName: "number"
                                        Layout.preferredWidth: theme.textSize * 3.5
                                        visible: row.param.type === "number"
                                        shown: visible ? String(row.param.value) : ""
                                        horizontalAlignment: TextInput.AlignHCenter
                                        Accessible.name: row.label
                                        onEntered: value => { if (value.trim() !== "") row.setNumber(Number(value)) }
                                    }
                                    Press {
                                        objectName: "more"
                                        visible: number.visible
                                        text: "+"
                                        onPicked: row.setNumber(Number(number.text) + (row.param.step ?? 1))
                                    }
                                    GridLayout {
                                        visible: row.colors.length > 0
                                        columns: 8
                                        columnSpacing: 6
                                        rowSpacing: 4
                                        Repeater {
                                            model: row.colors.length
                                            delegate: Swatch {
                                                required property int index
                                                readonly property var value: row.colors[index] ?? 0
                                                objectName: "color" + index
                                                tone: typeof value === "number" ? popup.chartPalette[value] : value
                                                ink: popup.ink
                                                chosen: row.picking === index
                                                Accessible.role: Accessible.Button
                                                Accessible.name: row.colors.length === 1 ? row.label : row.label + " " + (index + 1)
                                                onPicked: row.picking = chosen ? -1 : index
                                            }
                                        }
                                    }
                                }
                                ColorPick {
                                    Layout.fillWidth: true
                                    visible: row.picking >= 0 && row.picking < row.colors.length
                                    name: "pick"
                                    text: row.label
                                    colors: popup.chartPalette
                                    value: row.colors[row.picking] ?? 0
                                    own: 0 // There is always one of its own.
                                    paper: popup.paper
                                    faint: popup.faint
                                    ink: popup.ink
                                    line: popup.highlight
                                    accentInk: popup.accentInk
                                    home: popup.contentItem
                                    onPicked: value => row.setColor(value)
                                }
                            }
                        }

                        Press {
                            objectName: "reset"
                            text: qsTr("Reset")
                            hint: qsTr("Default parameters and all timeframes")
                            onPicked: backend.indicators.resetParams(entry.item.id)
                        }
                    }
                }
            }

            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: 1
                color: popup.highlight
            }
            Press {
                objectName: "newScript"
                text: "+ " + qsTr("New script")
                onPicked: backend.indicators.newScript()
            }
        }
    }
}
