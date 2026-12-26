import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

// Finds a security by code, name or pinyin initials, and opens it (or Ctrl+Enter to add).
Popup {
    id: popup
    required property bool rightToLeft
    required property color faint
    required property color highlight
    required property color paper
    required property color ink
    required property color accentInk
    required property var tags
    required property var periods // Their names, by omatick::ChartPeriod.
    signal periodPicked(int period)

    // Until the lookup answers, the list may not hold what was typed yet, so
    // Enter then means the text, unless the user has picked a row.
    property bool moved: false
    property string pickedSymbol: "" // The row they picked, wherever a later answer puts it.
    function pickRow() {
        moved = true
        pickedSymbol = backend.searchCandidates[results.currentIndex]?.symbol ?? ""
    }
    function forgetRow() {
        moved = false
        pickedSymbol = ""
    }

    // The period that what was typed stands for, or -1. A month is a big M, as a
    // small one is minutes.
    readonly property int period: [["0"], ["5", "5m"], ["15", "15m"], ["60", "60m", "1h"], ["1d"], ["1w"], ["1M"]]
                                  .findIndex(names => names.includes(field.text.trim()))
    property bool passed: false // The user went on from the period to the securities.
    readonly property bool commanding: period >= 0 && !passed

    property string initial: ""
    function openWith(text) {
        initial = text
        open()
    }
    function pickPeriod() {
        periodPicked(period)
        close()
    }

    function accept(addToWatchlist) {
        if (commanding) {
            pickPeriod()
            return
        }
        const found = backend.searchCandidates
        const input = found.length > 0 && (moved || backend.searchHint === "")
                    ? found[Math.max(0, results.currentIndex)].symbol
                    : field.text
        if (addToWatchlist)
            backend.addAndSelectSymbol(input)
        else
            backend.openSymbolInput(input)
    }

    parent: Overlay.overlay
    x: Math.round((parent.width - width) / 2)
    y: Math.round(parent.height * 0.14)
    width: Math.min(440, parent.width - 32)
    modal: true
    focus: true
    padding: 0
    // Material's animations would compete with the first keys for frames.
    enter: null
    exit: null
    // Material dims a dark window with a light gray.
    Overlay.modal: Rectangle { color: Qt.rgba(0, 0, 0, 0.45) }

    background: Rectangle {
        color: popup.paper
        border.color: popup.highlight
        radius: theme.radius
    }

    // All of it before the popup has come in, or the next keys would be lost.
    onAboutToShow: {
        forgetRow()
        field.text = initial
        initial = ""
        field.forceActiveFocus()
        backend.openSearch()
        if (field.text !== "")
            backend.querySymbolInput(field.text)
    }
    onClosed: backend.closeSearch()

    Connections {
        target: backend
        function onSymbolOpened() { popup.close() }
        function onSearchChanged() {
            const row = popup.moved && popup.pickedSymbol !== ""
                      ? backend.searchCandidates.findIndex(c => c.symbol === popup.pickedSymbol) : -1
            if (row < 0) {
                popup.forgetRow()
                results.positionViewAtBeginning()
            }
            results.currentIndex = Math.max(0, row)
        }
    }

    contentItem: ColumnLayout {
        spacing: 0
        LayoutMirroring.enabled: popup.rightToLeft
        LayoutMirroring.childrenInherit: true

        TextInput {
            id: field
            objectName: "searchField"
            Layout.fillWidth: true
            Layout.margins: 16
            color: popup.ink
            selectionColor: theme.accent
            selectedTextColor: theme.accentForeground
            font.pixelSize: theme.textSize + 4
            horizontalAlignment: TextInput.AlignLeft
            clip: true
            maximumLength: 40
            Accessible.name: placeholder.text

            onTextChanged: {
                popup.passed = false
                popup.forgetRow()
                if (popup.visible)
                    backend.querySymbolInput(text)
            }
            onAccepted: popup.accept(false)
            Keys.onReturnPressed: event => {
                popup.accept(Boolean(event.modifiers & Qt.ControlModifier))
                event.accepted = true
            }
            Keys.onEnterPressed: event => {
                popup.accept(Boolean(event.modifiers & Qt.ControlModifier))
                event.accepted = true
            }
            Keys.onUpPressed: {
                if (popup.period >= 0 && results.currentIndex <= 0) {
                    popup.passed = false
                    return
                }
                results.decrementCurrentIndex()
                popup.pickRow()
            }
            Keys.onDownPressed: {
                if (results.count === 0)
                    return
                if (popup.commanding) {
                    popup.passed = true
                    results.currentIndex = 0
                } else {
                    results.incrementCurrentIndex()
                }
                popup.pickRow()
            }

            Label {
                id: placeholder
                anchors.fill: parent
                visible: field.text === "" && field.preeditText === ""
                text: qsTr("Code, name or pinyin initials")
                color: popup.faint
                font: field.font
                elide: Text.ElideRight
                horizontalAlignment: Text.AlignLeft
            }
        }

        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 1
            color: popup.highlight
        }

        Rectangle {
            objectName: "periodCommand"
            Layout.fillWidth: true
            Layout.margins: 6
            Layout.bottomMargin: 0
            Layout.preferredHeight: theme.textSize + 24
            visible: popup.period >= 0
            radius: Math.min(4, theme.radius)
            color: popup.commanding ? popup.highlight : "transparent"
            Accessible.role: Accessible.Button
            Accessible.name: periodText.text
            Accessible.onPressAction: popup.pickPeriod()

            Label {
                id: periodText
                anchors.fill: parent
                anchors.leftMargin: 10
                anchors.rightMargin: 10
                text: qsTr("Switch to %1").arg(popup.periods[popup.period] ?? "")
                elide: Text.ElideRight
                verticalAlignment: Text.AlignVCenter
                horizontalAlignment: Text.AlignLeft
                font.pixelSize: theme.textSize + 1
            }
            MouseArea {
                anchors.fill: parent
                onClicked: popup.pickPeriod()
            }
        }

        ListView {
            id: results
            objectName: "searchResults"
            Layout.fillWidth: true
            Layout.margins: 6
            Layout.preferredHeight: Math.min(contentHeight, 6 * (theme.textSize + 24))
            visible: count > 0
            clip: true
            // Only the count, so the rows stay and just change their texts.
            model: backend.searchCandidates.length

            delegate: Rectangle {
                id: result
                required property int index
                readonly property var found: backend.searchCandidates[index] ?? ({ symbol: "", name: "", board: "", isIndex: false, listed: false, inActiveGroup: false })
                width: ListView.view.width
                height: theme.textSize + 24
                radius: Math.min(4, theme.radius)
                color: ListView.isCurrentItem && !popup.commanding ? popup.highlight : "transparent"

                MouseArea {
                    anchors.fill: parent
                    onClicked: backend.openSymbolInput(result.found.symbol)
                }

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 10
                    anchors.rightMargin: 6
                    spacing: 10

                    Label {
                        Layout.preferredWidth: theme.textSize * 2
                        text: popup.tags(result.found.symbol)
                        color: popup.faint
                        font.pixelSize: theme.textSize - 2
                        font.bold: true
                        horizontalAlignment: Text.AlignLeft
                    }
                    Label {
                        text: result.found.symbol.replace(/\.[A-Z]+$/, "")
                        font.pixelSize: theme.textSize + 1
                        font.features: ({ "tnum": 1 })
                    }
                    Label {
                        Layout.fillWidth: true
                        text: result.found.name
                        color: popup.faint
                        elide: Text.ElideRight
                        font.pixelSize: theme.textSize + 1
                        horizontalAlignment: Text.AlignLeft
                    }
                    Label {
                        visible: Boolean(result.found.isIndex)
                        text: qsTr("Index")
                        color: popup.faint
                        font.pixelSize: theme.textSize - 1
                    }
                    Item {
                        id: starBtn
                        objectName: "searchStar-" + result.index
                        Layout.preferredWidth: theme.textSize + 14
                        Layout.fillHeight: true
                        Accessible.role: Accessible.Button
                        Accessible.name: (result.found.inActiveGroup ? qsTr("Remove from %1") : qsTr("Add to %1")).arg(backend.watchlists.activeGroupName)
                        Accessible.checked: Boolean(result.found.inActiveGroup)
                        Accessible.onPressAction: backend.toggleSymbolInActiveGroup(
                            result.found.symbol, result.found.name, result.found.board ?? "", Boolean(result.found.isIndex))

                        Label {
                            anchors.centerIn: parent
                            text: result.found.inActiveGroup || result.found.listed ? "★" : "☆"
                            color: result.found.inActiveGroup ? popup.accentInk : popup.faint
                            font.pixelSize: theme.textSize + 2
                        }
                        HoverHandler { id: starHover }
                        MouseArea {
                            anchors.fill: parent
                            onClicked: backend.toggleSymbolInActiveGroup(
                                result.found.symbol, result.found.name, result.found.board ?? "", Boolean(result.found.isIndex))
                        }
                        Tip {
                            visible: starHover.hovered && !result.found.inActiveGroup && Boolean(result.found.listed)
                            text: qsTr("In another group")
                            paper: popup.paper
                            line: popup.highlight
                            ink: popup.ink
                        }
                    }
                }
            }
        }

        Label {
            objectName: "searchHint"
            Layout.fillWidth: true
            Layout.margins: 16
            Layout.topMargin: results.visible ? 4 : 16
            visible: text !== ""
            text: backend.searchHint !== "" ? backend.searchHint
                : field.text === "" ? qsTr("Try 700, 600519 or AAPL") : ""
            color: popup.faint
            wrapMode: Text.Wrap
            font.pixelSize: theme.textSize
            horizontalAlignment: Text.AlignLeft
        }
    }
}
