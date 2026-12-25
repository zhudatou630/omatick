pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// The palette's colors, which follow light and dark, and the code of any other,
// which stays as it is. Below them those the user has kept.
ColumnLayout {
    id: pick
    required property string name // What its parts' objectNames begin with.
    required property string text
    required property var colors // By number.
    required property var value // One of those numbers, or "#RRGGBB". Below zero it is the usual one:
    property int own: -1 // a number too, or below zero the ink, which then can be picked as well.
    required property color paper
    required property color ink
    required property color faint
    required property color line
    required property color accentInk
    required property Item home // What has the keys once a code is entered.
    signal picked(var value)

    readonly property int number: typeof value !== "number" ? -2 : value < 0 ? own : value // -2 for a code.
    readonly property var kept: backend.ownColors
    function codeIn(text) {
        const code = text.trim().match(/^#?([0-9a-f]{6})$/i)
        return code ? "#" + code[1].toUpperCase() : ""
    }
    spacing: 4

    component Hint: Tip { paper: pick.paper; line: pick.line; ink: pick.ink }

    RowLayout {
        Layout.fillWidth: true
        spacing: 4
        Repeater {
            model: pick.colors.length + 1
            delegate: Swatch {
                required property int index
                readonly property int value: index - 1
                objectName: pick.name + index
                visible: value >= 0 || pick.own < 0
                tone: value < 0 ? pick.ink : pick.colors[value]
                ink: pick.ink
                chosen: pick.number === value
                Accessible.name: pick.text + " " + (index + 1)
                onPicked: pick.picked(value)
            }
        }
        Item { Layout.fillWidth: true }
        TextEntry {
            id: entry
            objectName: pick.name + "Code"
            Layout.preferredWidth: theme.textSize * 5
            ink: pick.ink
            line: pick.line
            accentInk: pick.accentInk
            home: pick.home
            horizontalAlignment: TextInput.AlignRight
            // A color as text may have its alpha in front.
            shown: "#" + String(pick.number === -2 ? pick.value : pick.number < 0 ? pick.ink : pick.colors[pick.number]).slice(-6).toUpperCase()
            Accessible.name: pick.text + " #RRGGBB"
            onEntered: value => {
                const code = pick.codeIn(value)
                if (code !== "")
                    pick.picked(code)
            }
        }
    }
    RowLayout {
        spacing: 4
        // Just how many, so that a change doesn't replace what is being pressed.
        Repeater {
            model: pick.kept.length
            delegate: Swatch {
                id: slot
                required property int index
                readonly property string code: pick.kept[index] ?? "#000000"
                objectName: pick.name + "Own" + index
                tone: code
                ink: pick.ink
                chosen: pick.number === -2 && String(pick.value).toUpperCase() === code
                Accessible.name: code
                onPicked: pick.picked(code)
                HoverHandler { id: slotHover }
                TapHandler { margin: 2; acceptedButtons: Qt.RightButton; onTapped: backend.removeOwnColor(slot.index) }
                Hint { visible: slotHover.hovered; text: slot.code + "  " + qsTr("Right-click to remove") }
            }
        }
        Label {
            id: add
            objectName: pick.name + "Keep"
            // What is in the entry, unless it is one of the palette's or kept already.
            readonly property string code: pick.number !== -2 && entry.text === entry.shown ? "" : pick.codeIn(entry.text)
            readonly property bool ready: code !== "" && !pick.kept.includes(code)
            function keep() {
                if (!ready)
                    return
                const wanted = code
                entry.submit()
                backend.addOwnColor(wanted)
            }
            visible: pick.kept.length < backend.maximumOwnColors
            Layout.preferredWidth: 18
            Layout.preferredHeight: 18
            text: "+"
            color: ready ? pick.ink : pick.faint
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
            Accessible.role: Accessible.Button
            Accessible.name: qsTr("Keep this color")
            Accessible.onPressAction: keep()
            HoverHandler { id: addHover }
            TapHandler { margin: 2; onTapped: add.keep() }
            Hint { visible: addHover.hovered; text: add.ready ? qsTr("Keep this color") : qsTr("Enter a color's code to keep it here") }
        }
    }
}
