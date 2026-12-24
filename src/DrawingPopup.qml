pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

// How the selected drawing looks, and with it the next one of its kind. It
// applies at once, with the chart in plain sight behind it.
Popup {
    id: popup
    required property bool rightToLeft
    required property color faint
    required property color highlight
    required property color paper
    required property color ink
    required property color accentInk
    required property var colors // By number, as the style has them.
    required property string title
    required property var controller
    required property var picked // The drawing, or null.

    readonly property string kind: picked?.kind ?? ""
    readonly property var look: picked?.style ?? ({ color: -1, color2: -1, width: 1, dashed: false, border: true, fill: true, ratios: true, percents: false, prices: true, joined: true, levels: [] })
    readonly property bool area: kind === "rect" || kind === "channel"
    function set(changes) {
        if (picked)
            controller.styleDrawing(picked.index, changes)
    }
    function setLevel(index, changes) {
        set({ levels: look.levels.map((level, i) => i === index ? Object.assign({}, level, changes) : level) })
    }
    onPickedChanged: if (!picked) close()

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
        elide: Text.ElideRight
        horizontalAlignment: Text.AlignLeft
    }
    // Back to how it was, for what it stands beside.
    component Restore: Item {
        id: restore
        required property string hint
        signal picked()
        implicitWidth: 18
        implicitHeight: 18
        Accessible.role: Accessible.Button
        Accessible.name: hint
        Accessible.onPressAction: picked()
        Sign {
            anchors.centerIn: parent
            scale: theme.textSize / 14
            icon: "M4 9.5A5 5 0 1 0 5.7 5.7M5.7 2.6V5.7H8.8"
            tone: restoreHover.hovered ? popup.ink : popup.faint
        }
        HoverHandler { id: restoreHover }
        TapHandler { margin: 4; onTapped: restore.picked() }
        Tip { visible: restoreHover.hovered; text: restore.hint; paper: popup.paper; line: popup.highlight; ink: popup.ink }
    }
    // One of a row, with a frame around it while it is on, as the colors have.
    component Choice: Rectangle {
        id: choice
        required property string text
        required property bool chosen
        default property alias face: inside.data
        signal picked()
        implicitWidth: 30
        implicitHeight: 20
        radius: Math.min(5, theme.radius)
        color: "transparent"
        border.color: chosen ? popup.ink : "transparent"
        Accessible.role: Accessible.CheckBox
        Accessible.name: text
        Accessible.checked: chosen
        Accessible.onPressAction: picked()
        Item { id: inside; anchors.fill: parent }
        TapHandler { margin: 2; onTapped: choice.picked() }
    }
    // The palette's colors, and before them the kind's own where that is none of them.
    component Colors: RowLayout {
        id: colors
        required property string name
        required property string text
        required property int value
        property int own: -1
        signal picked(int value)
        Layout.fillWidth: true
        spacing: 8
        Heading { text: colors.text }
        Repeater {
            model: popup.colors.length + 1
            delegate: Rectangle {
                id: swatch
                required property int index
                readonly property int value: index - 1
                readonly property bool chosen: (colors.value < 0 ? colors.own : colors.value) === value
                objectName: colors.name + index
                visible: value >= 0 || colors.own < 0
                implicitWidth: 18
                implicitHeight: 18
                radius: Math.min(5, theme.radius)
                color: "transparent"
                border.color: chosen ? popup.ink : "transparent"
                Accessible.role: Accessible.RadioButton
                Accessible.name: colors.text + " " + (index + 1)
                Accessible.checked: chosen
                Accessible.onPressAction: colors.picked(value)
                Rectangle {
                    anchors { fill: parent; margins: 3 }
                    radius: Math.min(3, theme.radius)
                    color: swatch.value < 0 ? popup.ink : popup.colors[swatch.value]
                }
                TapHandler { margin: 3; onTapped: colors.picked(swatch.value) }
            }
        }
    }
    // A line as it would be drawn.
    component Sample: Choice {
        id: sample
        required property int thick
        required property bool dashed
        Row {
            anchors.centerIn: parent
            spacing: 3
            Repeater {
                model: sample.dashed ? 3 : 1
                delegate: Rectangle {
                    width: sample.dashed ? 4 : 18
                    height: sample.thick
                    color: sample.chosen ? popup.ink : popup.faint
                }
            }
        }
    }
    component Word: Choice {
        id: word
        implicitWidth: wordText.implicitWidth + 12
        Label {
            id: wordText
            anchors.centerIn: parent
            text: word.text
            color: word.chosen ? popup.ink : popup.faint
            font.pixelSize: theme.textSize - 1
        }
    }
    component Switch: RowLayout {
        id: row
        required property string text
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
    }

    contentItem: Flickable {
        id: content
        implicitHeight: column.implicitHeight
        contentWidth: width
        contentHeight: column.implicitHeight
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        ScrollIndicator.vertical: ScrollIndicator {}
        LayoutMirroring.enabled: popup.rightToLeft
        LayoutMirroring.childrenInherit: true

        ColumnLayout {
            id: column
            width: parent.width
            spacing: 12

            RowLayout {
                Layout.fillWidth: true
                Label {
                    Layout.fillWidth: true
                    text: popup.title
                    color: popup.ink
                    elide: Text.ElideRight
                    horizontalAlignment: Text.AlignLeft
                }
                Restore {
                    objectName: "resetStyle"
                    hint: qsTr("Restore the usual style")
                    onPicked: popup.controller.resetDrawingStyle(popup.picked.index)
                }
            }
            Colors {
                name: "color"
                text: popup.kind === "ratio" ? qsTr("Above entry") : qsTr("Color")
                value: popup.look.color
                own: popup.kind === "ratio" ? 4 : -1
                onPicked: value => popup.set({ color: value })
            }
            Colors {
                name: "lossColor"
                visible: popup.kind === "ratio"
                text: qsTr("Below entry")
                value: popup.look.color2
                own: 6
                onPicked: value => popup.set({ color2: value })
            }
            RowLayout {
                Layout.fillWidth: true
                spacing: 4
                Heading { text: qsTr("Line") }
                Repeater {
                    model: 3
                    delegate: Sample {
                        required property int index
                        objectName: "width" + (index + 1)
                        text: qsTr("Width") + " " + (index + 1)
                        thick: index + 1
                        dashed: false
                        chosen: popup.look.width === index + 1
                        onPicked: popup.set({ width: index + 1 })
                    }
                }
                Rectangle {
                    implicitWidth: 1
                    implicitHeight: 14
                    color: popup.highlight
                }
                Sample {
                    objectName: "dashedPick"
                    text: qsTr("Dashed")
                    thick: 1
                    dashed: true
                    chosen: popup.look.dashed
                    onPicked: popup.set({ dashed: !popup.look.dashed })
                }
            }
            // One of the two stays, or there would be nothing to see.
            Switch {
                objectName: "borderSwitch"
                visible: popup.area
                text: qsTr("Border")
                on: popup.look.border
                onToggled: popup.set(on ? { border: false, fill: true } : { border: true })
            }
            Switch {
                objectName: "fillSwitch"
                visible: popup.area
                text: qsTr("Fill")
                on: popup.look.fill
                onToggled: popup.set(on ? { fill: false, border: true } : { fill: true })
            }
            Switch {
                objectName: "extendSwitch"
                visible: ["trend", "channel", "fib"].includes(popup.kind)
                text: qsTr("Go on to the right edge")
                on: popup.picked?.extendRight ?? false
                onToggled: popup.set({ extendRight: !on })
            }

            Switch {
                objectName: "joinedSwitch"
                visible: popup.kind === "fib"
                text: qsTr("Line between the two points")
                on: popup.look.joined
                onToggled: popup.set({ joined: !on })
            }
            RowLayout {
                Layout.fillWidth: true
                visible: popup.kind === "fib"
                spacing: 4
                Heading { text: qsTr("Labels") }
                Word { objectName: "ratiosPick"; text: "0.618"; chosen: popup.look.ratios; onPicked: popup.set({ ratios: !chosen }) }
                Word { objectName: "percentsPick"; text: "61.8%"; chosen: popup.look.percents; onPicked: popup.set({ percents: !chosen }) }
                Word { objectName: "pricesPick"; text: qsTr("Price"); chosen: popup.look.prices; onPicked: popup.set({ prices: !chosen }) }
            }
            RowLayout {
                Layout.fillWidth: true
                visible: popup.kind === "fib"
                Heading { text: qsTr("Levels") }
                Restore {
                    objectName: "resetLevels"
                    hint: qsTr("Restore the usual levels")
                    onPicked: popup.set({ levels: [] })
                }
            }
            // The model is just how many there are, so that a change doesn't
            // replace what is being typed in.
            GridLayout {
                Layout.fillWidth: true
                visible: popup.kind === "fib"
                columns: 2
                columnSpacing: 24
                rowSpacing: 10
                Repeater {
                    model: popup.look.levels.length
                    delegate: RowLayout {
                        id: level
                        required property int index
                        readonly property var entry: popup.look.levels[index] ?? ({ ratio: 0, shown: false })
                        objectName: "level" + index
                        Layout.fillWidth: true
                        spacing: 8
                        Check {
                            objectName: "shown"
                            on: level.entry.shown
                            accentInk: popup.accentInk
                            faint: popup.faint
                            paper: popup.paper
                            Accessible.role: Accessible.CheckBox
                            Accessible.name: String(level.entry.ratio)
                            Accessible.checked: on
                            Accessible.onPressAction: popup.setLevel(level.index, { shown: !on })
                            TapHandler { margin: 5; onTapped: popup.setLevel(level.index, { shown: !level.entry.shown }) }
                        }
                        TextEntry {
                            objectName: "ratio"
                            Layout.fillWidth: true
                            ink: level.entry.shown ? popup.ink : popup.faint
                            line: popup.highlight
                            accentInk: popup.accentInk
                            home: content
                            shown: String(level.entry.ratio)
                            Accessible.name: qsTr("Levels") + " " + (level.index + 1)
                            // One that is typed in is wanted.
                            onEntered: value => {
                                const ratio = Number(value)
                                if (value.trim() !== "" && Math.abs(ratio) <= 20)
                                    popup.setLevel(level.index, { ratio: ratio, shown: true })
                            }
                        }
                    }
                }
            }
        }
    }
}
